#include "extension_store.hpp"
#include "config.hpp"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_set>

namespace browsebai {

namespace {

constexpr const wchar_t* kBrowserUserAgent =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36";

struct ScopedWinHttp {
    HINTERNET h = nullptr;
    ScopedWinHttp() = default;
    explicit ScopedWinHttp(HINTERNET handle) : h(handle) {}
    ~ScopedWinHttp() { if (h) WinHttpCloseHandle(h); }
    ScopedWinHttp(const ScopedWinHttp&) = delete;
    ScopedWinHttp& operator=(const ScopedWinHttp&) = delete;
    operator bool() const { return h != nullptr; }
    HINTERNET get() const { return h; }
};

HINTERNET GetSharedHttpSession() {
    static std::mutex s_mu;
    static HINTERNET s_session = nullptr;
    std::lock_guard<std::mutex> lock(s_mu);
    if (!s_session) {
        s_session = WinHttpOpen(kBrowserUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s_session) {
            s_session = WinHttpOpen(kBrowserUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (s_session) {
            WinHttpSetTimeouts(s_session, 6000, 6000, 12000, 30000);
        }
    }
    return s_session;
}

std::wstring EscapePsQuoteW(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\'') out += L"''";
        else out.push_back(c);
    }
    return out;
}

bool DownloadBinaryHttps(const std::wstring& full_url, std::vector<uint8_t>& out_bytes, DWORD& http_status, DWORD& win_err) {
    out_bytes.clear();
    http_status = 0;
    win_err = 0;

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[4096]{};
    wchar_t extra_buf[4096]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 4096;
    uc.lpszExtraInfo = extra_buf;
    uc.dwExtraInfoLength = 4096;

    if (!WinHttpCrackUrl(full_url.c_str(), 0, 0, &uc)) {
        win_err = ERROR_WINHTTP_INVALID_URL;
        return false;
    }

    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    HINTERNET hSession = GetSharedHttpSession();
    if (!hSession) {
        win_err = GetLastError();
        return false;
    }

    ScopedWinHttp hConnect(WinHttpConnect(hSession, host.c_str(), uc.nPort, 0));
    if (!hConnect) {
        win_err = GetLastError();
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    ScopedWinHttp hRequest(WinHttpOpenRequest(hConnect.get(), L"GET", path.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!hRequest) {
        win_err = GetLastError();
        return false;
    }

    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
    WinHttpSetTimeouts(hRequest.get(), 10000, 10000, 20000, 45000);

    if (!WinHttpSendRequest(hRequest.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest.get(), nullptr)) {
        win_err = GetLastError();
        return false;
    }

    DWORD sz = sizeof(http_status);
    WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &http_status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (http_status != 200) return false;

    constexpr size_t kMaxDownloadBytes = 64ULL * 1024ULL * 1024ULL;
    int64_t expected_cl = 0;
    wchar_t cl_buf[64]{};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        try {
            const long long cl = std::stoll(cl_buf);
            if (cl > 0) {
                if (static_cast<size_t>(cl) > kMaxDownloadBytes) {
                    win_err = ERROR_FILE_TOO_LARGE;
                    return false;
                }
                expected_cl = cl;
                out_bytes.reserve(static_cast<size_t>(cl));
            }
        } catch (...) {}
    }

    bool read_ok = true;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest.get(), &avail)) {
            win_err = GetLastError();
            read_ok = false;
            break;
        }
        if (avail == 0) break;
        if (out_bytes.size() + avail > kMaxDownloadBytes) {
            win_err = ERROR_FILE_TOO_LARGE;
            read_ok = false;
            break;
        }
        const size_t prev = out_bytes.size();
        out_bytes.resize(prev + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest.get(), out_bytes.data() + prev, avail, &read)) {
            win_err = GetLastError();
            out_bytes.resize(prev);
            read_ok = false;
            break;
        }
        out_bytes.resize(prev + read);
        if (read == 0) break;
    }
    if (!read_ok || !IsDownloadedBodyComplete(out_bytes.size(), expected_cl)) {
        out_bytes.clear();
        if (win_err == 0) win_err = ERROR_WINHTTP_CONNECTION_ERROR;
        return false;
    }
    return true;
}

bool ExtractZipArchive(const std::filesystem::path& zip_path, const std::filesystem::path& dest_dir) {
    if (!ValidateZipFilePaths(zip_path)) {
        return false;
    }
    std::error_code ec;
    std::filesystem::remove_all(dest_dir, ec);
    std::filesystem::create_directories(dest_dir, ec);

    auto run_wait = [](std::wstring& cmd, DWORD timeout_ms) -> bool {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            return false;
        }
        const DWORD wait_res = WaitForSingleObject(pi.hProcess, timeout_ms);
        DWORD exit_code = 1;
        if (wait_res == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &exit_code);
        } else {
            TerminateProcess(pi.hProcess, 1);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return wait_res == WAIT_OBJECT_0 && exit_code == 0;
    };

    // Fast path: Windows built-in bsdtar (avoids PowerShell startup overhead)
    std::wstring tar_cmd = L"tar.exe -xf \"" + zip_path.wstring() + L"\" -C \"" + dest_dir.wstring() + L"\"";
    if (run_wait(tar_cmd, 20000)) {
        return true;
    }

    // Fallback: PowerShell Expand-Archive
    std::wstring ps_cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                          EscapePsQuoteW(zip_path.wstring()) + L"' -DestinationPath '" +
                          EscapePsQuoteW(dest_dir.wstring()) + L"' -Force\"";
    return run_wait(ps_cmd, 25000);
}

std::string ReadSmallFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string ResolveLocalizedExtensionName(const std::filesystem::path& manifest_dir,
                                          const std::string& manifest_json) {
    std::string direct = ExtractManifestName(manifest_json);
    if (!direct.empty()) return direct;

    const std::string msg_key = ExtractManifestMessageKey(manifest_json);
    if (msg_key.empty()) return {};

    const auto locales_dir = manifest_dir / L"_locales";
    std::error_code ec;
    if (!std::filesystem::exists(locales_dir, ec)) return {};

    std::vector<std::wstring> candidates;
    const std::string def_loc = ExtractManifestDefaultLocale(manifest_json);
    if (!def_loc.empty()) candidates.push_back(Utf8ToWide(def_loc));
    candidates.push_back(L"en");
    candidates.push_back(L"en_US");
    candidates.push_back(L"en_GB");

    for (const auto& loc : candidates) {
        const auto msg_file = locales_dir / loc / L"messages.json";
        if (std::filesystem::exists(msg_file, ec)) {
            std::string resolved = LookupLocaleMessage(ReadSmallFile(msg_file), msg_key);
            if (!resolved.empty()) return resolved;
        }
    }

    // Fallback: first available locale folder
    for (const auto& entry : std::filesystem::directory_iterator(locales_dir, ec)) {
        if (!entry.is_directory()) continue;
        const auto msg_file = entry.path() / L"messages.json";
        if (std::filesystem::exists(msg_file, ec)) {
            std::string resolved = LookupLocaleMessage(ReadSmallFile(msg_file), msg_key);
            if (!resolved.empty()) return resolved;
        }
    }
    return {};
}

void CopyExtensionCleanRecursive(const std::filesystem::path& src, const std::filesystem::path& dst, bool is_root) {
    std::error_code ec;
    std::filesystem::create_directories(dst, ec);
    for (const auto& entry : std::filesystem::directory_iterator(src, ec)) {
        const auto name = entry.path().filename().wstring();
        // Strip Chromium's reserved _metadata folder (causes AddBrowserExtension to fail)
        if (is_root && (name == L"_metadata" || name == L"_platform_specific")) {
            continue;
        }
        const auto target = dst / name;
        if (entry.is_directory()) {
            CopyExtensionCleanRecursive(entry.path(), target, false);
        } else if (entry.is_regular_file()) {
            std::filesystem::copy_file(entry.path(), target, std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
}

} // namespace

std::filesystem::path FindManifestFolder(const std::filesystem::path& root) {
    std::error_code ec;
    if (std::filesystem::exists(root / L"manifest.json", ec)) {
        return root;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (entry.is_regular_file() && entry.path().filename() == L"manifest.json") {
            return entry.path().parent_path();
        }
    }
    return {};
}

std::filesystem::path PrepareCleanExtensionFolder(const std::filesystem::path& source_manifest_dir) {
    std::error_code ec;
    if (source_manifest_dir.empty() || !std::filesystem::exists(source_manifest_dir / L"manifest.json", ec)) {
        return {};
    }
    const auto bb_ext_root = GetAppDataDir() / L"Extensions";
    std::filesystem::create_directories(bb_ext_root, ec);

    // If already inside BrowseBai\Extensions, strip reserved folders in place (strict path boundary check)
    const std::string src_lower = ToLowerAscii(WideToUtf8(source_manifest_dir.wstring()));
    const std::string root_lower = ToLowerAscii(WideToUtf8(bb_ext_root.wstring()));
    if (IsPathUnderDirectory(src_lower, root_lower)) {
        std::filesystem::remove_all(source_manifest_dir / L"_metadata", ec);
        std::filesystem::remove_all(source_manifest_dir / L"_platform_specific", ec);
        return source_manifest_dir;
    }

    // Otherwise copy cleanly into BrowseBai\Extensions\ext_<hash> without reserved folders
    const size_t h = std::hash<std::string>{}(src_lower);
    std::wstring folder_name = L"ext_" + std::to_wstring(h);
    const auto staged = bb_ext_root / folder_name;
    std::filesystem::remove_all(staged, ec);
    CopyExtensionCleanRecursive(source_manifest_dir, staged, true);
    return std::filesystem::exists(staged / L"manifest.json", ec) ? staged : std::filesystem::path{};
}


StoreDownloadResult UnpackExtensionZipFile(const std::filesystem::path& zip_path) {
    StoreDownloadResult res;
    std::error_code ec;
    const auto ext_root = GetAppDataDir() / L"Extensions" / zip_path.stem();
    if (!ExtractZipArchive(zip_path, ext_root)) {
        std::filesystem::remove_all(ext_root, ec);
        res.message = L"Failed to extract extension ZIP file.";
        return res;
    }
    const auto mf_dir = FindManifestFolder(ext_root);
    if (mf_dir.empty()) {
        std::filesystem::remove_all(ext_root, ec);
        res.message = L"Extension ZIP is missing manifest.json.";
        return res;
    }
    std::filesystem::remove_all(ext_root / L"_metadata", ec);
    std::filesystem::remove_all(ext_root / L"_platform_specific", ec);
    if (mf_dir != ext_root) {
        std::filesystem::remove_all(mf_dir / L"_metadata", ec);
        std::filesystem::remove_all(mf_dir / L"_platform_specific", ec);
    }
    res.ok = true;
    res.unpacked_dir = mf_dir;
    res.message = L"Extracted extension archive.";
    return res;
}

StoreDownloadResult DownloadExtensionFromStore(const std::string& url_or_id,
                                               ExtensionStoreKind default_store) {
    StoreDownloadResult res;
    const auto parsed = ParseExtensionStoreInput(url_or_id, default_store);
    if (!parsed.valid) {
        res.message = L"Invalid Chrome Web Store / Edge Add-ons URL or 32-character extension ID.";
        return res;
    }

    res.extension_id = parsed.extension_id;
    std::vector<uint8_t> crx_bytes;
    DWORD http_status = 0, win_err = 0;

    if (!DownloadBinaryHttps(Utf8ToWide(parsed.download_url), crx_bytes, http_status, win_err)) {
        bool recovered = false;
        if (http_status == 204 || http_status == 404) {
            const ExtensionStoreKind alt_store = (parsed.store == ExtensionStoreKind::EdgeAddons)
                ? ExtensionStoreKind::ChromeWebStore
                : ExtensionStoreKind::EdgeAddons;
            const auto alt = ParseExtensionStoreInput(parsed.extension_id, alt_store);
            DWORD alt_http = 0, alt_err = 0;
            if (alt.valid && DownloadBinaryHttps(Utf8ToWide(alt.download_url), crx_bytes, alt_http, alt_err)) {
                recovered = true;
            }
        }
        if (!recovered) {
            if (http_status == 204 || http_status == 404) {
                res.message = L"Extension not found on that store (HTTP " + std::to_wstring(http_status) +
                              L"). Try switching between Chrome Web Store and Edge Add-ons.";
            } else if (http_status != 0) {
                res.message = L"Store download failed with HTTP " + std::to_wstring(http_status) + L".";
            } else {
                res.message = L"Store download failed (WinHTTP error " + std::to_wstring(win_err) + L").";
            }
            return res;
        }
    }

    const auto zip_offset = FindCrxZipPayloadOffset(crx_bytes.data(), crx_bytes.size());
    if (!zip_offset) {
        res.message = L"Downloaded file is not a valid CRX3/CRX2/ZIP extension package.";
        return res;
    }

    const auto ext_base = GetAppDataDir() / L"Extensions";
    std::error_code ec;
    std::filesystem::create_directories(ext_base, ec);
    const auto tmp_zip = ext_base / (Utf8ToWide(parsed.extension_id) + L".zip");
    const auto target_dir = ext_base / Utf8ToWide(parsed.extension_id);

    {
        std::ofstream out(tmp_zip, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            res.message = L"Failed to write temporary extension archive.";
            return res;
        }
        out.write(reinterpret_cast<const char*>(crx_bytes.data() + *zip_offset),
                  static_cast<std::streamsize>(crx_bytes.size() - *zip_offset));
    }

    const bool extracted = ExtractZipArchive(tmp_zip, target_dir);
    std::filesystem::remove(tmp_zip, ec);
    std::filesystem::remove_all(target_dir / L"_metadata", ec);
    std::filesystem::remove_all(target_dir / L"_platform_specific", ec);

    const auto manifest_file = target_dir / L"manifest.json";
    if (!extracted || !std::filesystem::exists(manifest_file, ec)) {
        res.message = L"Failed to unpack extension archive or manifest.json is missing.";
        return res;
    }

    // Preserve the official Chrome Web Store / Edge Add-ons extension ID by injecting the CRX public key into manifest.json
    const std::string pub_key_b64 = ExtractCrxPublicKeyBase64(crx_bytes.data(), crx_bytes.size(), parsed.extension_id);
    if (!pub_key_b64.empty()) {
        const std::string orig_mf = ReadSmallFile(manifest_file);
        const std::string patched_mf = InjectManifestKey(orig_mf, pub_key_b64);
        if (!patched_mf.empty() && patched_mf != orig_mf) {
            std::ofstream mf_out(manifest_file, std::ios::binary | std::ios::trunc);
            if (mf_out.is_open()) {
                mf_out.write(patched_mf.data(), static_cast<std::streamsize>(patched_mf.size()));
            }
        }
    }
    SyncNativeMessagingHostsToEdge();

    res.ok = true;
    res.unpacked_dir = target_dir;
    res.message = L"Downloaded and unpacked extension " + Utf8ToWide(parsed.extension_id) + L".";
    return res;
}


void SyncNativeMessagingHostsToEdge() {
    static constexpr const wchar_t* kSrcRoots[] = {
        L"Software\\Google\\Chrome\\NativeMessagingHosts",
        L"Software\\BraveSoftware\\Brave-Browser\\NativeMessagingHosts",
    };
    static constexpr const wchar_t* kDstRoot = L"Software\\Microsoft\\Edge\\NativeMessagingHosts";

    HKEY dst_root = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kDstRoot, 0, nullptr, 0, KEY_WRITE | KEY_READ, nullptr, &dst_root, nullptr) != ERROR_SUCCESS) {
        return;
    }

    for (const wchar_t* src_root_path : kSrcRoots) {
        for (HKEY hive : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
            HKEY src_root = nullptr;
            if (RegOpenKeyExW(hive, src_root_path, 0, KEY_READ, &src_root) != ERROR_SUCCESS) continue;

            DWORD idx = 0;
            wchar_t sub_name[256]{};
            DWORD sub_len = 256;
            while (RegEnumKeyExW(src_root, idx++, sub_name, &sub_len, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
                HKEY src_sub = nullptr;
                if (RegOpenKeyExW(src_root, sub_name, 0, KEY_READ, &src_sub) == ERROR_SUCCESS) {
                    wchar_t manifest_path[MAX_PATH * 2]{};
                    DWORD cb = sizeof(manifest_path) - sizeof(wchar_t);
                    DWORD type = 0;
                    if (RegQueryValueExW(src_sub, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(manifest_path), &cb) == ERROR_SUCCESS &&
                        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
                        const size_t max_chars = (sizeof(manifest_path) / sizeof(wchar_t)) - 1;
                        manifest_path[std::min<size_t>(cb / sizeof(wchar_t), max_chars)] = L'\0';
                    }
                    if ((type == REG_SZ || type == REG_EXPAND_SZ) && manifest_path[0] != L'\0') {
                        // Only mirror if Edge doesn't already have this native messaging host registered
                        HKEY existing = nullptr;
                        const bool already_in_hkcu = (RegOpenKeyExW(dst_root, sub_name, 0, KEY_READ, &existing) == ERROR_SUCCESS);
                        if (existing) RegCloseKey(existing);
                        HKEY hklm_existing = nullptr;
                        const std::wstring hklm_sub = std::wstring(kDstRoot) + L"\\" + sub_name;
                        const bool already_in_hklm = (RegOpenKeyExW(HKEY_LOCAL_MACHINE, hklm_sub.c_str(), 0, KEY_READ, &hklm_existing) == ERROR_SUCCESS);
                        if (hklm_existing) RegCloseKey(hklm_existing);

                        if (!already_in_hkcu && !already_in_hklm) {
                            HKEY dst_sub = nullptr;
                            if (RegCreateKeyExW(dst_root, sub_name, 0, nullptr, 0, KEY_WRITE, nullptr, &dst_sub, nullptr) == ERROR_SUCCESS) {
                                const DWORD write_bytes = static_cast<DWORD>((wcslen(manifest_path) + 1) * sizeof(wchar_t));
                                RegSetValueExW(dst_sub, nullptr, 0, type, reinterpret_cast<const BYTE*>(manifest_path), write_bytes);
                                RegCloseKey(dst_sub);
                            }
                        }
                    }
                    RegCloseKey(src_sub);
                }
                sub_len = 256;
            }
            RegCloseKey(src_root);
        }
    }
    RegCloseKey(dst_root);
}

void PurgeStagedExtensionFiles(const std::string& ext_id, const std::string& ext_name) {
    const auto bb_ext = GetAppDataDir() / L"Extensions";
    std::error_code ec;
    if (!std::filesystem::exists(bb_ext, ec)) return;

    const std::string id_l = ToLowerAscii(ext_id);
    const std::string name_l = ToLowerAscii(ext_name);
    std::vector<std::filesystem::path> to_delete;

    for (const auto& entry : std::filesystem::directory_iterator(bb_ext, ec)) {
        if (!entry.is_directory()) continue;
        const std::string folder_l = ToLowerAscii(WideToUtf8(entry.path().filename().wstring()));
        if (!id_l.empty() && folder_l == id_l) {
            to_delete.push_back(entry.path());
            continue;
        }
        const auto mf = entry.path() / L"manifest.json";
        if (std::filesystem::exists(mf, ec)) {
            const std::string resolved = ToLowerAscii(ResolveLocalizedExtensionName(entry.path(), ReadSmallFile(mf)));
            if (!name_l.empty() && resolved == name_l) {
                to_delete.push_back(entry.path());
            }
        }
    }

    for (const auto& p : to_delete) {
        std::filesystem::remove_all(p, ec);
    }
}

namespace {

std::string NormalizeAlnumLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool DecodeImageFileToPbgra(const std::filesystem::path& file_path,
                            uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    std::error_code ec;
    if (!std::filesystem::exists(file_path, ec)) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(file_path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 512 || h > 512) return false;

    const auto scaled = ComputeScaledIconSize(w, h, 32);
    Microsoft::WRL::ComPtr<IWICBitmapSource> src_bmp = frame;
    if (scaled.width != w || scaled.height != h) {
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), scaled.width, scaled.height, WICBitmapInterpolationModeFant))) {
            src_bmp = scaler;
            w = scaled.width;
            h = scaled.height;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src_bmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = w * 4;
    out_bgra.resize(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out_bgra.size()), out_bgra.data()))) {
        out_bgra.clear();
        return false;
    }
    out_w = w;
    out_h = h;
    return true;
}

} // namespace

std::filesystem::path LocateExtensionManifestDir(const std::wstring& ext_id, const std::wstring& ext_name) {
    const std::string id_utf8 = WideToUtf8(ext_id);
    const std::string name_l = ToLowerAscii(WideToUtf8(ext_name));
    const std::string name_alnum = NormalizeAlnumLower(name_l);
    std::error_code ec;

    // 1. Authoritative source: WebView2 Preferences / Secure Preferences JSON maps ext_id -> exact path
    const std::filesystem::path pref_files[] = {
        GetAppDataDir() / L"Profile" / L"EBWebView" / L"Default" / L"Preferences",
        GetAppDataDir() / L"Profile" / L"EBWebView" / L"Default" / L"Secure Preferences",
    };
    for (const auto& pf : pref_files) {
        if (!std::filesystem::exists(pf, ec)) continue;
        const std::string pref_json = ReadSmallFile(pf);
        const std::string raw_path = ExtractExtensionPathFromPreferences(pref_json, id_utf8);
        if (!raw_path.empty()) {
            std::filesystem::path p(Utf8ToWide(raw_path));
            if (p.is_relative()) {
                p = GetAppDataDir() / L"Profile" / L"EBWebView" / L"Default" / L"Extensions" / p;
            }
            if (std::filesystem::exists(p / L"manifest.json", ec)) {
                return p;
            }
        }
    }

    // 2. Direct & recursive scan inside %LOCALAPPDATA%\BrowseBai\Extensions
    const auto bb_ext = GetAppDataDir() / L"Extensions";
    if (std::filesystem::exists(bb_ext, ec)) {
        if (std::filesystem::exists(bb_ext / ext_id / L"manifest.json", ec)) {
            return bb_ext / ext_id;
        }
        std::filesystem::path fuzzy_match;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 bb_ext, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (!entry.is_regular_file() || entry.path().filename() != L"manifest.json") continue;
            const auto dir = entry.path().parent_path();
            const std::string resolved = ToLowerAscii(ResolveLocalizedExtensionName(dir, ReadSmallFile(entry.path())));
            if (!name_l.empty() && resolved == name_l) {
                return dir;
            }
            if (fuzzy_match.empty() && !name_alnum.empty() && !resolved.empty()) {
                const std::string res_alnum = NormalizeAlnumLower(resolved);
                if (res_alnum == name_alnum ||
                    (name_alnum.size() >= 6 && res_alnum.find(name_alnum) != std::string::npos) ||
                    (res_alnum.size() >= 6 && name_alnum.find(res_alnum) != std::string::npos)) {
                    fuzzy_match = dir;
                }
            }
        }
        if (!fuzzy_match.empty()) return fuzzy_match;
    }

    // 3. WebView2 Profile Extensions folder
    const auto prof_ext = GetAppDataDir() / L"Profile" / L"EBWebView" / L"Default" / L"Extensions" / ext_id;
    if (std::filesystem::exists(prof_ext, ec)) {
        for (const auto& ver : std::filesystem::directory_iterator(prof_ext, ec)) {
            if (ver.is_directory() && std::filesystem::exists(ver.path() / L"manifest.json", ec)) {
                return ver.path();
            }
        }
    }

    // 4. Fallback: check local Edge / Chrome / Brave extension folders by ID
    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        const std::filesystem::path base(local_app);
        CoTaskMemFree(local_app);
        const std::filesystem::path roots[] = {
            base / L"BraveSoftware" / L"Brave-Browser" / L"User Data" / L"Default" / L"Extensions" / ext_id,
            base / L"Google" / L"Chrome" / L"User Data" / L"Default" / L"Extensions" / ext_id,
            base / L"Microsoft" / L"Edge" / L"User Data" / L"Default" / L"Extensions" / ext_id,
        };
        for (const auto& r : roots) {
            if (!std::filesystem::exists(r, ec)) continue;
            for (const auto& ver : std::filesystem::directory_iterator(r, ec)) {
                if (ver.is_directory() && std::filesystem::exists(ver.path() / L"manifest.json", ec)) {
                    return ver.path();
                }
            }
        }
    }
    return {};
}

std::filesystem::path FindFallbackIconFile(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::path best;
    int best_score = -1;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string ext = ToLowerAscii(WideToUtf8(entry.path().extension().wstring()));
        if (ext != ".png" && ext != ".ico") continue;
        const std::string fn = ToLowerAscii(WideToUtf8(entry.path().filename().wstring()));
        int score = 1;
        if (fn.find("icon") != std::string::npos || fn.find("logo") != std::string::npos) score += 10;
        if (fn.find("32") != std::string::npos || fn.find("48") != std::string::npos || fn.find("64") != std::string::npos) score += 6;
        if (fn.find("128") != std::string::npos) score += 4;
        if (fn.find("disabled") != std::string::npos || fn.find("gray") != std::string::npos || fn.find("off") != std::string::npos) score -= 8;
        if (score > best_score) {
            best_score = score;
            best = entry.path();
        }
    }
    return best;
}


ExtensionLaunchInfo FindExtensionLaunchInfo(const std::wstring& ext_id, const std::wstring& ext_name) {
    const auto dir = LocateExtensionManifestDir(ext_id, ext_name);
    if (dir.empty()) return {};
    const auto target = ExtractManifestUiTarget(ReadSmallFile(dir / L"manifest.json"));
    if (!target.rel_path.empty()) {
        return {L"chrome-extension://" + ext_id + L"/" + Utf8ToWide(target.rel_path), target.is_popup};
    }

    // Fallback: check common HTML UI filenames inside the extension directory
    std::error_code ec;
    static constexpr const wchar_t* kFallbackPages[] = {
        L"popup.html",
        L"popup/popup.html",
        L"popup/index.html",
        L"pages/popup.html",
        L"ui/popup.html",
        L"options.html",
        L"options/options.html",
        L"options/index.html",
        L"dashboard.html",
        L"index.html",
    };
    for (const wchar_t* rel : kFallbackPages) {
        if (std::filesystem::exists(dir / rel, ec)) {
            return {L"chrome-extension://" + ext_id + L"/" + rel, true};
        }
    }
    return {};
}

std::wstring FindExtensionLaunchUrl(const std::wstring& ext_id, const std::wstring& ext_name) {
    return FindExtensionLaunchInfo(ext_id, ext_name).url;
}

ExtensionDiskMeta ResolveExtensionDiskMetadata(const std::wstring& ext_id, const std::wstring& fallback_name) {
    ExtensionDiskMeta out;
    const auto dir = LocateExtensionManifestDir(ext_id, fallback_name);
    if (dir.empty()) return out;
    const std::string json = ReadSmallFile(dir / L"manifest.json");
    if (json.empty()) return out;
    out.found = true;
    out.has_key = ManifestHasPublicKey(json);
    const std::string resolved = ResolveLocalizedExtensionName(dir, json);
    if (!resolved.empty()) {
        out.display_name = Utf8ToWide(resolved);
    }
    return out;
}

ExtensionDiskMeta ResolveFolderExtensionMeta(const std::filesystem::path& folder_path) {
    ExtensionDiskMeta out;
    std::error_code ec;
    const auto mf_dir = FindManifestFolder(folder_path);
    if (mf_dir.empty()) return out;
    const std::string json = ReadSmallFile(mf_dir / L"manifest.json");
    if (json.empty()) return out;
    out.found = true;
    out.has_key = ManifestHasPublicKey(json);
    const std::string resolved = ResolveLocalizedExtensionName(mf_dir, json);
    if (!resolved.empty()) {
        out.display_name = Utf8ToWide(resolved);
    }
    return out;
}

bool LoadExtensionIconPbgra(const std::wstring& ext_id, const std::wstring& ext_name,
                            uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    const auto dir = LocateExtensionManifestDir(ext_id, ext_name);
    if (dir.empty()) return false;
    const std::string json = ReadSmallFile(dir / L"manifest.json");
    const std::string rel = ExtractManifestIconPath(json);
    if (!rel.empty() && DecodeImageFileToPbgra(dir / Utf8ToWide(rel), out_w, out_h, out_bgra)) {
        return true;
    }
    // Fallback: locate the best PNG/ICO icon inside the extension folder
    const auto fb = FindFallbackIconFile(dir);
    if (!fb.empty()) {
        return DecodeImageFileToPbgra(fb, out_w, out_h, out_bgra);
    }
    return false;
}


bool LoadCachedFaviconPbgra(const std::string& host,
                            uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    const std::string safe_host = SanitizeCacheFilename(host);
    if (safe_host.empty()) return false;
    std::error_code ec;
    const auto bbic_file = GetAppDataDir() / L"favicon_cache" / (Utf8ToWide(safe_host) + L".bbic");
    const auto fsz = std::filesystem::file_size(bbic_file, ec);
    if (ec || fsz < 16 || fsz > 20000) return false;
    std::ifstream in(bbic_file, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> raw(static_cast<size_t>(fsz));
    in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    if (static_cast<size_t>(in.gcount()) != raw.size()) return false;
    if (!DeserializeFaviconBbic(raw, out_w, out_h, out_bgra)) {
        std::filesystem::remove(bbic_file, ec);
        return false;
    }
    return true;
}

void SaveCachedFaviconPbgra(const std::string& host,
                            uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra) {
    const std::string safe_host = SanitizeCacheFilename(host);
    if (safe_host.empty()) return;
    std::vector<uint8_t> encoded;
    if (!SerializeFaviconBbic(w, h, bgra, encoded)) return;
    std::error_code ec;
    const auto cache_dir = GetAppDataDir() / L"favicon_cache";
    std::filesystem::create_directories(cache_dir, ec);
    const auto tmp = cache_dir / (Utf8ToWide(safe_host) + L".bbic.tmp");
    const auto dst = cache_dir / (Utf8ToWide(safe_host) + L".bbic");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    }
    MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);

    static uint32_t s_saveOps = 0;
    if ((++s_saveOps & 31u) == 0u) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> entries;
        for (const auto& ent : std::filesystem::directory_iterator(cache_dir, ec)) {
            if (ec) break;
            if (!ent.is_regular_file(ec)) continue;
            entries.emplace_back(ent.last_write_time(ec), ent.path());
        }
        if (ShouldPruneFaviconCache(entries.size(), kMaxFaviconCacheFiles)) {
            const size_t remove_n = entries.size() - (kMaxFaviconCacheFiles * 3 / 4);
            std::nth_element(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(remove_n), entries.end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
            for (size_t i = 0; i < remove_n; ++i) {
                std::filesystem::remove(entries[i].second, ec);
            }
        }
    }
}

bool LoadQuickLinkFaviconPbgra(const std::string& host,
                               uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    const std::string safe_host = SanitizeCacheFilename(host);
    if (safe_host.empty()) return false;

    std::error_code ec;
    const auto cache_dir = GetAppDataDir() / L"favicon_cache";
    std::filesystem::create_directories(cache_dir, ec);
    const auto cache_file = cache_dir / (Utf8ToWide(safe_host) + L".png");

    // 0. Instant binary PBGRA cache (zero network, zero WIC decode)
    if (LoadCachedFaviconPbgra(host, out_w, out_h, out_bgra)) {
        return true;
    }
    // 1. Legacy PNG disk cache (auto-migrates to .bbic)
    if (std::filesystem::exists(cache_file, ec) && std::filesystem::file_size(cache_file, ec) > 32) {
        if (DecodeImageFileToPbgra(cache_file, out_w, out_h, out_bgra)) {
            SaveCachedFaviconPbgra(host, out_w, out_h, out_bgra);
            return true;
        }
        std::filesystem::remove(cache_file, ec);
    }

    // 2. Network fetch via WinHTTP (Google S2 high-res PNG favicon service, fallback to site /favicon.ico)
    auto fetch_bytes = [](const std::wstring& host_w, const std::wstring& path_w, std::string& out_bytes) -> bool {
        out_bytes.clear();
        HINTERNET hSession = GetSharedHttpSession();
        if (!hSession) return false;
        ScopedWinHttp hConnect(WinHttpConnect(hSession, host_w.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
        if (!hConnect) return false;
        ScopedWinHttp hReq(WinHttpOpenRequest(hConnect.get(), L"GET", path_w.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!hReq) return false;

        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hReq.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        WinHttpSetTimeouts(hReq.get(), 4000, 4000, 5000, 6000);
        if (!WinHttpSendRequest(hReq.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(hReq.get(), nullptr)) {
            return false;
        }
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(hReq.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status != 200) return false;

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq.get(), &avail) && avail > 0 && out_bytes.size() < 512 * 1024) {
            const size_t prev = out_bytes.size();
            out_bytes.resize(prev + avail);
            DWORD read = 0;
            if (!WinHttpReadData(hReq.get(), out_bytes.data() + prev, avail, &read)) {
                out_bytes.resize(prev);
                break;
            }
            out_bytes.resize(prev + read);
        }
        return out_bytes.size() > 32;
    };

    std::string raw;
    const std::wstring s2_path = L"/s2/favicons?domain=" + Utf8ToWide(safe_host) + L"&sz=64";
    bool got = fetch_bytes(L"www.google.com", s2_path, raw);
    if (!got) {
        got = fetch_bytes(Utf8ToWide(safe_host), L"/favicon.ico", raw);
    }
    if (!got) return false;

    {
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    }
    if (DecodeImageFileToPbgra(cache_file, out_w, out_h, out_bgra)) {
        return true;
    }
    std::filesystem::remove(cache_file, ec);
    return false;
}

std::vector<std::string> FetchWebSearchSuggestions(const std::string& query, size_t max_results) {
    const std::string trimmed = Trim(query);
    if (trimmed.size() < 2 || max_results == 0) return {};
    const std::string cache_key = ToLowerAscii(trimmed);

    static std::mutex s_sugMu;
    static std::vector<std::pair<std::string, std::vector<std::string>>> s_cache;
    static ULONGLONG s_backoffUntil = 0;

    const ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(s_sugMu);
        for (const auto& [k, vals] : s_cache) {
            if (k == cache_key) {
                if (vals.size() <= max_results) return vals;
                return std::vector<std::string>(vals.begin(), vals.begin() + static_cast<ptrdiff_t>(max_results));
            }
        }
        if (now < s_backoffUntil) {
            return {};
        }
    }

    const std::wstring path = L"/complete/search?client=chrome&q=" + Utf8ToWide(UrlEncodeQueryComponent(trimmed));
    std::string body;
    DWORD status = 0;

    HINTERNET hSession = GetSharedHttpSession();
    if (!hSession) return {};
    ScopedWinHttp hConnect(WinHttpConnect(hSession, L"suggestqueries.google.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!hConnect) return {};
    ScopedWinHttp hReq(WinHttpOpenRequest(hConnect.get(), L"GET", path.c_str(), nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!hReq) return {};

    WinHttpSetTimeouts(hReq.get(), 1500, 1500, 1500, 2000);
    if (WinHttpSendRequest(hReq.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq.get(), nullptr)) {
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(hReq.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq.get(), &avail) && avail > 0 && body.size() < 32768) {
                const size_t prev = body.size();
                body.resize(prev + avail);
                DWORD read = 0;
                if (!WinHttpReadData(hReq.get(), body.data() + prev, avail, &read)) {
                    body.resize(prev);
                    break;
                }
                body.resize(prev + read);
            }
        }
    }

    if (status == 429 || status == 503) {
        std::lock_guard<std::mutex> lock(s_sugMu);
        s_backoffUntil = GetTickCount64() + 300000ULL; // Pause live suggest for 5 min on rate-limit
        return {};
    }

    auto parsed = ParseGoogleSuggestJson(body, max_results);
    if (!parsed.empty()) {
        std::lock_guard<std::mutex> lock(s_sugMu);
        if (s_cache.size() >= 64) s_cache.erase(s_cache.begin());
        s_cache.push_back({cache_key, parsed});
    }
    return parsed;
}

std::vector<DetectedExtension> ScanLocalExtensions(
    const std::vector<std::wstring>& installed_names_or_ids,
    const std::unordered_set<std::string>& dismissed_keys) {
    std::vector<DetectedExtension> found;
    std::unordered_set<std::string> installed_lower;
    for (const auto& s : installed_names_or_ids) {
        installed_lower.insert(ToLowerAscii(WideToUtf8(s)));
    }
    std::unordered_set<std::string> seen_names;

    auto try_register = [&](const std::filesystem::path& manifest_dir, const std::string& source, const std::string& fallback_id) {
        std::error_code ec;
        const auto manifest_path = manifest_dir / L"manifest.json";
        if (!std::filesystem::exists(manifest_path, ec)) return;

        const std::string key = ToLowerAscii(WideToUtf8(manifest_dir.wstring()));
        const std::string id_lower = ToLowerAscii(fallback_id);
        if (dismissed_keys.contains(key) || dismissed_keys.contains("id:" + id_lower)) return;

        std::string name = ResolveLocalizedExtensionName(manifest_dir, ReadSmallFile(manifest_path));
        if (name.empty()) name = fallback_id;
        const std::string name_lower = ToLowerAscii(name);

        if (dismissed_keys.contains("name:" + name_lower)) return;
        if (installed_lower.contains(name_lower) || installed_lower.contains(id_lower)) return;
        if (seen_names.contains(name_lower)) return;
        seen_names.insert(name_lower);

        found.push_back({key, name, source, manifest_dir});
    };

    std::error_code ec;

    const auto bb_ext = GetAppDataDir() / L"Extensions";
    if (std::filesystem::exists(bb_ext, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(bb_ext, ec)) {
            if (!entry.is_directory()) continue;
            if (std::filesystem::exists(entry.path() / L"manifest.json", ec)) {
                try_register(entry.path(), "BrowseBai", WideToUtf8(entry.path().filename().wstring()));
            } else {
                for (const auto& sub : std::filesystem::directory_iterator(entry.path(), ec)) {
                    if (sub.is_directory() && std::filesystem::exists(sub.path() / L"manifest.json", ec)) {
                        try_register(sub.path(), "BrowseBai", WideToUtf8(entry.path().filename().wstring()));
                        break;
                    }
                }
            }
        }
    }

    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        const std::filesystem::path base(local_app);
        CoTaskMemFree(local_app);

        struct BrowserExtDir {
            const char* label;
            std::filesystem::path dir;
        };
        const BrowserExtDir sources[] = {
            {"Edge", base / L"Microsoft" / L"Edge" / L"User Data" / L"Default" / L"Extensions"},
            {"Chrome", base / L"Google" / L"Chrome" / L"User Data" / L"Default" / L"Extensions"},
            {"Brave", base / L"BraveSoftware" / L"Brave-Browser" / L"User Data" / L"Default" / L"Extensions"},
        };

        for (const auto& src : sources) {
            if (!std::filesystem::exists(src.dir, ec)) continue;
            for (const auto& id_dir : std::filesystem::directory_iterator(src.dir, ec)) {
                if (!id_dir.is_directory()) continue;
                const std::string ext_id = WideToUtf8(id_dir.path().filename().wstring());
                if (!IsValidExtensionId(ext_id)) continue;
                std::filesystem::path best_ver;
                for (const auto& ver_dir : std::filesystem::directory_iterator(id_dir.path(), ec)) {
                    if (ver_dir.is_directory() && std::filesystem::exists(ver_dir.path() / L"manifest.json", ec)) {
                        if (best_ver.empty() || ver_dir.path().filename() > best_ver.filename()) {
                            best_ver = ver_dir.path();
                        }
                    }
                }
                if (!best_ver.empty()) {
                    try_register(best_ver, src.label, ext_id);
                }
            }
        }
    }

    return found;
}

} // namespace browsebai
