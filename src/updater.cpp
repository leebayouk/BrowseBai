#include "updater.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "version.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <fstream>
#include <vector>

namespace browsebai {

namespace {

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

struct ParsedUrl {
    std::wstring host;
    std::wstring path_and_query;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    bool valid = false;
};

ParsedUrl CrackUrl(const std::wstring& url) {
    ParsedUrl out;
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

    if (WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
        out.path_and_query.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
        if (uc.dwExtraInfoLength > 0) {
            out.path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        }
        if (out.path_and_query.empty()) {
            out.path_and_query = L"/";
        }
        out.port = uc.nPort;
        out.is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
        out.valid = true;
    }
    return out;
}

bool HttpGetUrl(const std::wstring& full_url,
                bool is_github_api,
                std::string& body_out,
                DWORD& http_status_out,
                DWORD& win_err_out,
                const std::function<void(int64_t received, int64_t total)>& on_chunk = nullptr) {
    body_out.clear();
    http_status_out = 0;
    win_err_out = 0;

    const auto parsed = CrackUrl(full_url);
    if (!parsed.valid) {
        win_err_out = ERROR_WINHTTP_INVALID_URL;
        return false;
    }

    ScopedWinHttp hSession(WinHttpOpen(L"BrowseBai-Updater/3.9", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!hSession) {
        hSession.h = WinHttpOpen(L"BrowseBai-Updater/3.9", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) {
        win_err_out = GetLastError();
        return false;
    }

    WinHttpSetTimeouts(hSession.get(), 10000, 10000, 15000, 30000);

    ScopedWinHttp hConnect(WinHttpConnect(hSession.get(), parsed.host.c_str(), parsed.port, 0));
    if (!hConnect) {
        win_err_out = GetLastError();
        return false;
    }

    const DWORD flags = parsed.is_https ? WINHTTP_FLAG_SECURE : 0;
    ScopedWinHttp hRequest(WinHttpOpenRequest(hConnect.get(), L"GET", parsed.path_and_query.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!hRequest) {
        win_err_out = GetLastError();
        return false;
    }

    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
    if (is_github_api) {
        WinHttpAddRequestHeaders(
            hRequest.get(),
            L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
            static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    }

    if (!WinHttpSendRequest(hRequest.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest.get(), nullptr)) {
        win_err_out = GetLastError();
        return false;
    }

    DWORD sz = sizeof(http_status_out);
    WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &http_status_out, &sz, WINHTTP_NO_HEADER_INDEX);

    int64_t total_len = 0;
    wchar_t cl_buf[64]{};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        try { total_len = std::stoll(cl_buf); } catch (...) {}
    }

    if (http_status_out != 200) return false;

    constexpr size_t kMaxUpdateBytes = 200ULL * 1024ULL * 1024ULL;
    if (total_len > 0) {
        if (static_cast<size_t>(total_len) > kMaxUpdateBytes) {
            win_err_out = ERROR_FILE_TOO_LARGE;
            return false;
        }
        body_out.reserve(static_cast<size_t>(total_len));
    }

    bool read_ok = true;
    int64_t last_reported = 0;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest.get(), &avail)) {
            win_err_out = GetLastError();
            read_ok = false;
            break;
        }
        if (avail == 0) break;
        if (body_out.size() + avail > kMaxUpdateBytes) {
            win_err_out = ERROR_FILE_TOO_LARGE;
            read_ok = false;
            break;
        }
        const size_t prev = body_out.size();
        body_out.resize(prev + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest.get(), body_out.data() + prev, avail, &read)) {
            win_err_out = GetLastError();
            body_out.resize(prev);
            read_ok = false;
            break;
        }
        body_out.resize(prev + read);
        if (read == 0) break;
        const int64_t rec = static_cast<int64_t>(body_out.size());
        if (on_chunk && (rec - last_reported >= 32768 || (total_len > 0 && rec >= total_len))) {
            last_reported = rec;
            on_chunk(rec, total_len);
        }
    }
    if (!read_ok || !IsDownloadedBodyComplete(body_out.size(), total_len)) {
        body_out.clear();
        if (win_err_out == 0) win_err_out = ERROR_WINHTTP_CONNECTION_ERROR;
        return false;
    }
    if (on_chunk) {
        on_chunk(static_cast<int64_t>(body_out.size()), total_len);
    }
    return true;
}

bool HttpGetRedirectLocation(const std::wstring& full_url,
                             std::wstring& location_out,
                             DWORD& http_status_out,
                             DWORD& win_err_out) {
    location_out.clear();
    http_status_out = 0;
    win_err_out = 0;

    const auto parsed = CrackUrl(full_url);
    if (!parsed.valid) {
        win_err_out = ERROR_WINHTTP_INVALID_URL;
        return false;
    }

    ScopedWinHttp hSession(WinHttpOpen(L"BrowseBai-Updater/3.9", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!hSession) {
        hSession.h = WinHttpOpen(L"BrowseBai-Updater/3.9", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession) {
        win_err_out = GetLastError();
        return false;
    }

    WinHttpSetTimeouts(hSession.get(), 8000, 8000, 12000, 15000);

    ScopedWinHttp hConnect(WinHttpConnect(hSession.get(), parsed.host.c_str(), parsed.port, 0));
    if (!hConnect) {
        win_err_out = GetLastError();
        return false;
    }

    const DWORD flags = parsed.is_https ? WINHTTP_FLAG_SECURE : 0;
    for (const wchar_t* verb : {L"HEAD", L"GET"}) {
        ScopedWinHttp hRequest(WinHttpOpenRequest(hConnect.get(), verb, parsed.path_and_query.c_str(), nullptr,
                                                  WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!hRequest) {
            win_err_out = GetLastError();
            continue;
        }
        DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(hRequest.get(), WINHTTP_OPTION_REDIRECT_POLICY, &no_redirect, sizeof(no_redirect));

        if (WinHttpSendRequest(hRequest.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest.get(), nullptr)) {
            DWORD sz = sizeof(http_status_out);
            WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &http_status_out, &sz, WINHTTP_NO_HEADER_INDEX);
            if (http_status_out >= 300 && http_status_out < 400) {
                DWORD loc_bytes = 0;
                WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                    WINHTTP_NO_OUTPUT_BUFFER, &loc_bytes, WINHTTP_NO_HEADER_INDEX);
                if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && loc_bytes >= sizeof(wchar_t)) {
                    std::wstring buf(loc_bytes / sizeof(wchar_t), L'\0');
                    if (WinHttpQueryHeaders(hRequest.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                            buf.data(), &loc_bytes, WINHTTP_NO_HEADER_INDEX)) {
                        while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
                        location_out = std::move(buf);
                        if (!location_out.empty()) return true;
                    }
                }
            }
        } else {
            win_err_out = GetLastError();
        }
    }
    return false;
}

bool IsDirectoryWritable(const std::filesystem::path& dir) {
    const auto probe = dir / (L".bb_write_test_" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

HANDLE OpenFileSharedWithRetry(const std::filesystem::path& path, DWORD& last_err_out, int max_attempts = 5) {
    last_err_out = 0;
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
        last_err_out = GetLastError();
        if (last_err_out != ERROR_SHARING_VIOLATION && last_err_out != ERROR_LOCK_VIOLATION &&
            last_err_out != ERROR_ACCESS_DENIED) {
            break;
        }
        Sleep(60u * static_cast<DWORD>(attempt + 1));
    }
    return INVALID_HANDLE_VALUE;
}

bool CopyFileWithRetry(const std::filesystem::path& src, const std::filesystem::path& dst, DWORD& last_err_out) {
    last_err_out = 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
        last_err_out = GetLastError();
        if (last_err_out != ERROR_SHARING_VIOLATION && last_err_out != ERROR_LOCK_VIOLATION &&
            last_err_out != ERROR_ACCESS_DENIED) {
            break;
        }
        Sleep(70u * static_cast<DWORD>(attempt + 1));
    }
    return false;
}

bool ValidateExeFile(const std::filesystem::path& exe_path, DWORD* win_err_out = nullptr) {
    DWORD err = 0;
    HANDLE h = OpenFileSharedWithRetry(exe_path, err);
    if (h == INVALID_HANDLE_VALUE) {
        if (win_err_out) *win_err_out = err ? err : ERROR_OPEN_FAILED;
        return false;
    }
    LARGE_INTEGER fsz{};
    uint8_t hdr[64]{};
    DWORD got = 0;
    const bool ok = GetFileSizeEx(h, &fsz) && fsz.QuadPart >= 65536 &&
                    ReadFile(h, hdr, static_cast<DWORD>(sizeof(hdr)), &got, nullptr) &&
                    got == sizeof(hdr) && IsValidPeHeader(hdr, sizeof(hdr));
    if (!ok && win_err_out) *win_err_out = ERROR_INVALID_DATA;
    CloseHandle(h);
    return ok;
}

std::string ReadExeFileVersionUtf8(const std::filesystem::path& exe_path) {
    DWORD err = 0;
    HANDLE h = OpenFileSharedWithRetry(exe_path, err);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER fsz{};
    std::string out;
    if (GetFileSizeEx(h, &fsz) && fsz.QuadPart >= 65536 && fsz.QuadPart <= 64LL * 1024LL * 1024LL) {
        std::vector<uint8_t> bytes(static_cast<size_t>(fsz.QuadPart));
        size_t total = 0;
        while (total < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - total, 1024u * 1024u));
            DWORD got = 0;
            if (!ReadFile(h, bytes.data() + total, chunk, &got, nullptr) || got == 0) break;
            total += got;
        }
        if (total == bytes.size()) {
            out = ExtractPeFileVersionFromBytes(bytes.data(), bytes.size());
        }
    }
    CloseHandle(h);
    return out;
}

bool RunHiddenProcessAndWait(std::wstring cmd, DWORD timeout_ms, DWORD& exit_code_out) {
    exit_code_out = 1;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    const DWORD wait_res = WaitForSingleObject(pi.hProcess, timeout_ms);
    if (wait_res == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exit_code_out);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return wait_res == WAIT_OBJECT_0 && exit_code_out == 0;
}

bool ExtractUpdateZipNative(const std::filesystem::path& zip_path, const std::filesystem::path& extract_dir) {
    if (!ValidateZipFilePaths(zip_path)) {
        return false;
    }
    std::error_code ec;
    std::filesystem::remove_all(extract_dir, ec);
    std::filesystem::create_directories(extract_dir, ec);

    // 1. Primary: Windows built-in native bsdtar (tar.exe) — fast, zero PowerShell, no script policy issues
    DWORD code = 1;
    std::wstring tar_cmd = L"tar.exe -xf \"" + zip_path.wstring() + L"\" -C \"" + extract_dir.wstring() + L"\"";
    if (RunHiddenProcessAndWait(tar_cmd, 25000, code)) {
        return true;
    }

    // 2. Fallback: PowerShell Expand-Archive
    auto esc_ps = [](const std::wstring& s) {
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t c : s) {
            if (c == L'\'') out += L"''";
            else out.push_back(c);
        }
        return out;
    };
    std::wstring ps_cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                          esc_ps(zip_path.wstring()) + L"' -DestinationPath '" +
                          esc_ps(extract_dir.wstring()) + L"' -Force\"";
    return RunHiddenProcessAndWait(ps_cmd, 30000, code);
}

std::filesystem::path LocatePayloadDir(const std::filesystem::path& extract_dir) {
    std::error_code ec;
    if (std::filesystem::exists(extract_dir / L"BrowseBai.exe", ec)) {
        return extract_dir;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             extract_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (entry.is_regular_file() && entry.path().filename() == L"BrowseBai.exe") {
            return entry.path().parent_path();
        }
    }
    return {};
}

std::string EscapePsSingleQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    return out;
}

} // namespace

std::wstring ConsumeLastUpdateErrorLog() {
    const auto log_path = GetAppDataDir() / L"update_stage" / L"update.log";
    std::error_code ec;
    if (!std::filesystem::exists(log_path, ec)) return {};
    std::string raw;
    {
        std::ifstream in(log_path, std::ios::binary);
        if (in.is_open()) {
            raw.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    std::filesystem::remove(log_path, ec);
    const std::string summary = FormatUpdateErrorSummary(raw);
    return summary.empty() ? std::wstring{} : Utf8ToWide(summary);
}

bool ComputeFileSha256Hex(const std::filesystem::path& file_path, std::string& hex_out) {
    hex_out.clear();
    DWORD open_err = 0;
    HANDLE hFile = OpenFileSharedWithRetry(file_path, open_err);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        CloseHandle(hFile);
        return false;
    }

    DWORD hash_obj_size = 0, data_len = 0, hash_len = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hash_obj_size), sizeof(DWORD), &data_len, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_len), sizeof(DWORD), &data_len, 0);

    std::vector<UCHAR> hash_obj(hash_obj_size);
    std::vector<UCHAR> hash_val(hash_len);

    bool ok = false;
    if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, hash_obj.data(), hash_obj_size, nullptr, 0, 0))) {
        std::vector<char> buf(65536);
        bool stream_ok = true;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
                stream_ok = false;
                break;
            }
            if (got == 0) break;
            if (!BCRYPT_SUCCESS(BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()),
                                               static_cast<ULONG>(got), 0))) {
                stream_ok = false;
                break;
            }
        }
        if (stream_ok && BCRYPT_SUCCESS(BCryptFinishHash(hHash, hash_val.data(), hash_len, 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            hex_out.reserve(hash_len * 2);
            for (UCHAR b : hash_val) {
                hex_out.push_back(kHex[(b >> 4) & 0xF]);
                hex_out.push_back(kHex[b & 0xF]);
            }
            ok = true;
        }
        BCryptDestroyHash(hHash);
    }

    BCryptCloseAlgorithmProvider(hAlg, 0);
    CloseHandle(hFile);
    return ok;
}

UpdateCheckResult CheckForGitHubUpdate() {
    UpdateCheckResult res;
    const std::string owner_u8 = WideToUtf8(kGitHubOwner);
    const std::string repo_u8 = WideToUtf8(kGitHubRepo);

    // 1. Primary path: GitHub releases/latest redirect (zero REST API rate limit!)
    {
        const std::wstring web_latest =
            std::wstring(L"https://github.com/") + kGitHubOwner + L"/" + kGitHubRepo + L"/releases/latest";
        std::wstring location;
        DWORD r_status = 0, r_err = 0;
        if (HttpGetRedirectLocation(web_latest, location, r_status, r_err)) {
            const std::string tag = ExtractReleaseTagFromRedirectUrl(WideToUtf8(location));
            if (!tag.empty()) {
                res.checked = true;
                res.http_status = static_cast<int>(r_status);
                res.latest_tag = tag;
                res.zip_asset_name = "BrowseBai-" + tag + "-win64.zip";
                const std::string dl_base =
                    "https://github.com/" + owner_u8 + "/" + repo_u8 + "/releases/download/" + tag + "/";
                res.zip_download_url = dl_base + res.zip_asset_name;
                res.sums_download_url = dl_base + "SHA256SUMS.txt";
                res.update_available = IsNewerVersion(kAppVersionUtf8, res.latest_tag);
                if (res.update_available) {
                    res.message = L"Update available: " + Utf8ToWide(res.latest_tag) + L" (installed: v" + kAppVersion + L").";
                } else {
                    res.message = L"BrowseBai v" + std::wstring(kAppVersion) + L" is up to date (latest: " +
                                  Utf8ToWide(res.latest_tag) + L").";
                }
                return res;
            }
        }
    }

    // 2. Fallback path: GitHub REST API (handles pre-releases or custom asset names)
    const std::wstring base = std::wstring(L"https://api.github.com/repos/") + kGitHubOwner + L"/" + kGitHubRepo;
    std::string json;
    DWORD status = 0;
    DWORD win_err = 0;

    bool fetched = HttpGetUrl(base + L"/releases/latest", true, json, status, win_err);
    if (!fetched && status == 404) {
        fetched = HttpGetUrl(base + L"/releases?per_page=1", true, json, status, win_err);
    }

    res.http_status = static_cast<int>(status);
    if (!fetched) {
        if (status == 403 || status == 429) {
            res.message = L"GitHub API rate limit reached (HTTP " + std::to_wstring(status) + L"). Try again in a few minutes.";
        } else if (status == 404) {
            res.message = L"No published GitHub releases found yet (HTTP 404).";
        } else if (status != 0) {
            res.message = L"GitHub returned HTTP " + std::to_wstring(status) + L".";
        } else {
            res.message = L"Could not reach GitHub Releases (WinHTTP error " + std::to_wstring(win_err) + L").";
        }
        return res;
    }

    res.checked = true;
    const auto parsed = ParseGitHubReleaseJson(json);
    if (!parsed.valid) {
        res.message = L"No published release tag found on GitHub yet.";
        return res;
    }

    res.latest_tag = parsed.tag_name;
    res.zip_asset_name = parsed.zip_asset_name;
    res.zip_download_url = parsed.zip_download_url;
    res.sums_download_url = parsed.sums_download_url;
    res.update_available = IsNewerVersion(kAppVersionUtf8, res.latest_tag);

    if (res.update_available) {
        res.message = L"Update available: " + Utf8ToWide(res.latest_tag) + L" (installed: v" + kAppVersion + L").";
    } else {
        res.message = L"BrowseBai v" + std::wstring(kAppVersion) + L" is up to date (latest: " +
                      Utf8ToWide(res.latest_tag) + L").";
    }
    return res;
}

bool DownloadAndApplyUpdate(const UpdateCheckResult& info,
                            std::wstring& status_out,
                            const UpdateProgressCallback& on_progress,
                            bool stage_for_exit_only) {
    auto report = [&](int pct, int64_t rec, int64_t tot, const std::wstring& stage, bool fin = false, bool ok = false, bool relaunch = false) {
        if (on_progress) {
            on_progress({pct, rec, tot, stage, fin, ok, relaunch});
        }
    };

    if (info.zip_download_url.empty() || info.sums_download_url.empty()) {
        status_out = L"Release " + Utf8ToWide(info.latest_tag) + L" is missing the win64 .zip or SHA256SUMS.txt asset.";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const std::wstring tag_w = Utf8ToWide(info.latest_tag);
    report(2, 0, 0, L"Fetching SHA256SUMS.txt for " + tag_w + L"...");

    DWORD status = 0, win_err = 0;
    std::string sums_text;
    if (!HttpGetUrl(Utf8ToWide(info.sums_download_url), false, sums_text, status, win_err)) {
        status_out = L"Failed to download SHA256SUMS.txt (HTTP " + std::to_wstring(status) +
                     L", err " + std::to_wstring(win_err) + L").";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto expected_hash = ParseSha256SumsForFile(sums_text, info.zip_asset_name);
    if (!expected_hash) {
        status_out = L"SHA256SUMS.txt does not contain an entry for " + Utf8ToWide(info.zip_asset_name) + L".";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    report(5, 0, 0, L"Downloading BrowseBai " + tag_w + L"...");

    std::string zip_bytes;
    auto chunk_cb = [&](int64_t rec, int64_t tot) {
        const int dl_pct = (tot > 0) ? (5 + (ComputeProgressPercent(rec, tot) * 85) / 100) : 45;
        std::wstring msg = L"Downloading BrowseBai " + tag_w + L"  (" + Utf8ToWide(FormatBytes(rec));
        if (tot > 0) {
            msg += L" / " + Utf8ToWide(FormatBytes(tot)) + L" - " + std::to_wstring(ComputeProgressPercent(rec, tot)) + L"%";
        }
        msg += L")";
        report(dl_pct, rec, tot, msg);
    };

    if (!HttpGetUrl(Utf8ToWide(info.zip_download_url), false, zip_bytes, status, win_err, chunk_cb)) {
        status_out = L"Failed to download update package (HTTP " + std::to_wstring(status) +
                     L", err " + std::to_wstring(win_err) + L").";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto stage_dir = GetAppDataDir() / L"update_stage";
    std::error_code ec;
    std::filesystem::create_directories(stage_dir, ec);
    const auto zip_path = stage_dir / Utf8ToWide(info.zip_asset_name);

    {
        std::ofstream out(zip_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            status_out = L"Failed to write downloaded update zip to staging folder.";
            report(0, 0, 0, status_out, true, false);
            return false;
        }
        out.write(zip_bytes.data(), static_cast<std::streamsize>(zip_bytes.size()));
    }

    report(93, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           L"Verifying SHA-256 checksum for " + tag_w + L"...");

    std::string actual_hash;
    if (!ComputeFileSha256Hex(zip_path, actual_hash) || actual_hash != *expected_hash) {
        std::filesystem::remove(zip_path, ec);
        status_out = L"SHA-256 verification failed! Update aborted for safety.";
        report(0, 0, 0, status_out, true, false);
        return false;
    }

    const auto exe_dir = GetExeDir();
    const std::filesystem::path target_exe_path = exe_dir / L"BrowseBai.exe";
    const auto extract_dir = stage_dir / L"extracted";
    const auto log_path = stage_dir / L"update.log";
    std::filesystem::remove(log_path, ec);

    report(95, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           L"Extracting BrowseBai " + tag_w + L"...");

    if (!ExtractUpdateZipNative(zip_path, extract_dir)) {
        std::filesystem::remove(zip_path, ec);
        status_out = L"Failed to extract update ZIP archive.";
        report(0, 0, 0, status_out, true, false, false);
        return false;
    }

    const auto payload_dir = LocatePayloadDir(extract_dir);
    if (payload_dir.empty() || !ValidateExeFile(payload_dir / L"BrowseBai.exe")) {
        std::filesystem::remove_all(extract_dir, ec);
        std::filesystem::remove(zip_path, ec);
        status_out = L"Update archive is missing a valid BrowseBai.exe.";
        report(0, 0, 0, status_out, true, false, false);
        return false;
    }

    const std::string payload_ver = ReadExeFileVersionUtf8(payload_dir / L"BrowseBai.exe");
    if (!payload_ver.empty() && !DoesExeVersionSatisfyTag(payload_ver, info.latest_tag)) {
        std::filesystem::remove_all(extract_dir, ec);
        std::filesystem::remove(zip_path, ec);
        status_out = L"Release archive contains BrowseBai v" + Utf8ToWide(payload_ver) +
                     L" instead of " + tag_w + L". Update aborted to prevent loop.";
        report(0, 0, 0, status_out, true, false, false);
        return false;
    }

    if (stage_for_exit_only) {
        const auto ready_dir = stage_dir / L"ready_on_exit";
        std::filesystem::remove_all(ready_dir, ec);
        std::filesystem::create_directories(ready_dir, ec);
        std::error_code copy_ec;
        for (const auto& entry : std::filesystem::directory_iterator(payload_dir, copy_ec)) {
            if (entry.is_regular_file()) {
                std::filesystem::copy_file(entry.path(), ready_dir / entry.path().filename(),
                                           std::filesystem::copy_options::overwrite_existing, copy_ec);
            }
        }
        std::filesystem::remove_all(extract_dir, ec);
        std::filesystem::remove(zip_path, ec);
        if (!ValidateExeFile(ready_dir / L"BrowseBai.exe")) {
            std::filesystem::remove_all(ready_dir, ec);
            status_out = L"Failed to stage verified update for exit.";
            report(0, 0, 0, status_out, true, false, false);
            return false;
        }
        status_out = L"BrowseBai " + tag_w + L" verified & ready. Will install when you close BrowseBai.";
        report(100, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
               status_out, true, true, false);
        return true;
    }

    report(98, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           L"Installing BrowseBai " + tag_w + L"...");

    const bool dir_writable = IsDirectoryWritable(exe_dir);
    bool need_deferred_script = !dir_writable;

    std::string payload_exe_sha256;
    ComputeFileSha256Hex(payload_dir / L"BrowseBai.exe", payload_exe_sha256);

    // Primary path: Pure C++ in-process atomic rename-and-replace (skips unchanged DLLs, verifies by SHA-256!)
    if (dir_writable) {
        const std::wstring pid_suffix = L"." + std::to_wstring(GetCurrentProcessId()) + L".old";
        std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moved_backups;
        bool swap_ok = true;
        DWORD last_err = 0;
        std::wstring fail_stage = L"replacing files";

        std::error_code iter_ec;
        for (const auto& entry : std::filesystem::directory_iterator(payload_dir, iter_ec)) {
            if (!entry.is_regular_file()) continue;
            const auto src_file = entry.path();
            const auto dst_file = exe_dir / src_file.filename();

            // Skip unchanged files (e.g. WebView2Loader.dll) so locked identical DLLs never fail updates
            std::error_code f_ec;
            if (std::filesystem::exists(dst_file, f_ec) && !f_ec) {
                std::error_code sz_ec1, sz_ec2;
                const auto src_sz = std::filesystem::file_size(src_file, sz_ec1);
                const auto dst_sz = std::filesystem::file_size(dst_file, sz_ec2);
                if (!sz_ec1 && !sz_ec2 && src_sz == dst_sz) {
                    std::string src_hash, dst_hash;
                    if (ComputeFileSha256Hex(src_file, src_hash) &&
                        ComputeFileSha256Hex(dst_file, dst_hash) &&
                        src_hash == dst_hash) {
                        continue;
                    }
                }
            }

            std::error_code ex_ec;
            if (std::filesystem::exists(dst_file, ex_ec) && !ex_ec) {
                const auto backup_file = std::filesystem::path(dst_file.wstring() + pid_suffix);
                std::error_code rm_ec;
                std::filesystem::remove(backup_file, rm_ec);
                if (!MoveFileExW(dst_file.c_str(), backup_file.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    last_err = GetLastError();
                    fail_stage = L"moving " + dst_file.filename().wstring();
                    swap_ok = false;
                    break;
                }
                moved_backups.push_back({backup_file, dst_file});
            }

            if (!CopyFileWithRetry(src_file, dst_file, last_err)) {
                fail_stage = L"copying " + dst_file.filename().wstring();
                swap_ok = false;
                break;
            }

            std::error_code v_ec1, v_ec2;
            const auto src_sz = std::filesystem::file_size(src_file, v_ec1);
            const auto dst_sz = std::filesystem::file_size(dst_file, v_ec2);
            if (v_ec1 || v_ec2 || src_sz != dst_sz) {
                last_err = ERROR_WRITE_FAULT;
                fail_stage = L"sizing " + dst_file.filename().wstring();
                swap_ok = false;
                break;
            }
        }

        if (swap_ok) {
            DWORD val_err = 0;
            std::string installed_sha256;
            const bool pe_ok = ValidateExeFile(target_exe_path, &val_err);
            const bool hash_ok = payload_exe_sha256.empty() ||
                                 (ComputeFileSha256Hex(target_exe_path, installed_sha256) &&
                                  installed_sha256 == payload_exe_sha256);
            if (!pe_ok || !hash_ok) {
                last_err = val_err ? val_err : ERROR_INVALID_DATA;
                fail_stage = L"verifying BrowseBai.exe";
                swap_ok = false;
            }
        }

        if (swap_ok) {
            std::filesystem::remove_all(extract_dir, ec);
            std::filesystem::remove(zip_path, ec);

            status_out = L"Installed " + tag_w + L". Restarting BrowseBai...";
            report(100, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
                   status_out, true, true, true);
            return true;
        }

        // Roll back any partially renamed files before falling back or reporting error
        for (auto it = moved_backups.rbegin(); it != moved_backups.rend(); ++it) {
            MoveFileExW(it->first.c_str(), it->second.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }

        if (last_err == ERROR_ACCESS_DENIED || last_err == ERROR_SHARING_VIOLATION ||
            last_err == ERROR_LOCK_VIOLATION || last_err == ERROR_USER_MAPPED_FILE) {
            need_deferred_script = true;
        } else {
            std::filesystem::remove_all(extract_dir, ec);
            std::filesystem::remove(zip_path, ec);
            status_out = L"Could not update BrowseBai while " + fail_stage +
                         L" (Win32 error " + std::to_wstring(last_err) + L").";
            report(0, 0, 0, status_out, true, false, false);
            return false;
        }
    }

    if (!need_deferred_script) return false;

    // Deferred fallback: wait for BrowseBai.exe to exit, then replace files (only elevates when folder is not writable)
    const auto ps_path = stage_dir / L"apply_update_deferred.ps1";
    {
        std::ofstream ps(ps_path, std::ios::binary | std::ios::trunc);
        if (!ps.is_open()) {
            status_out = L"Failed to create deferred updater script.";
            report(0, 0, 0, status_out, true, false, false);
            return false;
        }
        ps.write("\xEF\xBB\xBF", 3);
        ps << "$ErrorActionPreference = 'Stop'\n"
           << "$pidToWait = " << GetCurrentProcessId() << "\n"
           << "$elevated = " << (dir_writable ? "$false" : "$true") << "\n"
           << "$src = '" << EscapePsSingleQuote(WideToUtf8(payload_dir.wstring())) << "'\n"
           << "$ext = '" << EscapePsSingleQuote(WideToUtf8(extract_dir.wstring())) << "'\n"
           << "$zip = '" << EscapePsSingleQuote(WideToUtf8(zip_path.wstring())) << "'\n"
           << "$dst = '" << EscapePsSingleQuote(WideToUtf8(exe_dir.wstring())) << "'\n"
           << "$exe = '" << EscapePsSingleQuote(WideToUtf8(target_exe_path.wstring())) << "'\n"
           << "$log = '" << EscapePsSingleQuote(WideToUtf8(log_path.wstring())) << "'\n"
           << "$applied = $false\n"
           << "$lastErr = ''\n"
           << "$backups = @()\n"
           << "try {\n"
           << "  try { Wait-Process -Id $pidToWait -Timeout 20 -ErrorAction SilentlyContinue } catch {}\n"
           << "  Start-Sleep -Milliseconds 500\n"
           << "  foreach ($it in (Get-ChildItem -LiteralPath $src -File)) {\n"
           << "    $target = Join-Path $dst $it.Name\n"
           << "    if (Test-Path -LiteralPath $target) {\n"
           << "      $bak = $target + '.old'\n"
           << "      Move-Item -LiteralPath $target -Destination $bak -Force -ErrorAction Stop\n"
           << "      $backups += ,@($bak, $target)\n"
           << "    }\n"
           << "    Copy-Item -LiteralPath $it.FullName -Destination $target -Force -ErrorAction Stop\n"
           << "  }\n"
           << "  $applied = $true\n"
           << "} catch {\n"
           << "  $lastErr = $_.Exception.Message\n"
           << "  for ($i = $backups.Count - 1; $i -ge 0; --$i) {\n"
           << "    try { Move-Item -LiteralPath $backups[$i][0] -Destination $backups[$i][1] -Force -ErrorAction SilentlyContinue } catch {}\n"
           << "  }\n"
           << "}\n"
           << "if (-not $applied) { Set-Content -LiteralPath $log -Value $lastErr -Encoding UTF8 -ErrorAction SilentlyContinue }\n"
           << "Remove-Item -LiteralPath $ext -Recurse -Force -ErrorAction SilentlyContinue\n"
           << "Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue\n"
           << "if ($elevated) {\n"
           << "  Start-Process -FilePath 'explorer.exe' -ArgumentList ('\"' + $exe + '\"')\n"
           << "} elseif ($applied) {\n"
           << "  Start-Process -FilePath $exe -WorkingDirectory $dst\n"
           << "} else {\n"
           << "  Start-Process -FilePath $exe -ArgumentList '--skip-auto-update' -WorkingDirectory $dst\n"
           << "}\n"
           << "Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue\n";
    }

    const std::wstring ps_args = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + ps_path.wstring() + L"\"";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = dir_writable ? L"open" : L"runas";
    sei.lpFile = L"powershell.exe";
    sei.lpParameters = ps_args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        std::filesystem::remove_all(extract_dir, ec);
        std::filesystem::remove(zip_path, ec);
        std::filesystem::remove(ps_path, ec);
        status_out = dir_writable
            ? L"Could not launch deferred updater script."
            : L"Administrator permission is required to update BrowseBai in this folder.";
        report(0, 0, 0, status_out, true, false, false);
        return false;
    }
    if (sei.hProcess) CloseHandle(sei.hProcess);

    status_out = L"Updater started. Restarting BrowseBai...";
    report(100, static_cast<int64_t>(zip_bytes.size()), static_cast<int64_t>(zip_bytes.size()),
           status_out, true, true, false);
    return true;
}


bool HasStagedUpdateForExit() {
    std::error_code ec;
    const auto ready_exe = GetAppDataDir() / L"update_stage" / L"ready_on_exit" / L"BrowseBai.exe";
    return std::filesystem::exists(ready_exe, ec) && !ec;
}

bool ApplyStagedUpdateOnExit() {
    std::error_code ec;
    const auto stage_dir = GetAppDataDir() / L"update_stage";
    const auto ready_dir = stage_dir / L"ready_on_exit";
    if (!ValidateExeFile(ready_dir / L"BrowseBai.exe")) {
        std::filesystem::remove_all(ready_dir, ec);
        return false;
    }
    const auto exe_dir = GetExeDir();
    if (IsDirectoryWritable(exe_dir)) {
        const std::wstring pid_suffix = L"." + std::to_wstring(GetCurrentProcessId()) + L".old";
        std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moved_backups;
        bool ok = true;
        DWORD last_err = 0;
        for (const auto& entry : std::filesystem::directory_iterator(ready_dir, ec)) {
            if (!entry.is_regular_file()) continue;
            const auto src_file = entry.path();
            const auto dst_file = exe_dir / src_file.filename();
            std::error_code f_ec;
            if (std::filesystem::exists(dst_file, f_ec) && !f_ec) {
                std::string sh, dh;
                if (ComputeFileSha256Hex(src_file, sh) && ComputeFileSha256Hex(dst_file, dh) && sh == dh) continue;
                const auto bak = std::filesystem::path(dst_file.wstring() + pid_suffix);
                std::filesystem::remove(bak, f_ec);
                if (!MoveFileExW(dst_file.c_str(), bak.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    ok = false; break;
                }
                moved_backups.push_back({bak, dst_file});
            }
            if (!CopyFileWithRetry(src_file, dst_file, last_err)) {
                ok = false; break;
            }
        }
        if (ok && ValidateExeFile(exe_dir / L"BrowseBai.exe")) {
            std::filesystem::remove_all(ready_dir, ec);
            return true;
        }
        for (auto it = moved_backups.rbegin(); it != moved_backups.rend(); ++it) {
            MoveFileExW(it->first.c_str(), it->second.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    }
    return false;
}

bool LaunchUpdatedBrowseBai(uint32_t old_pid) {
    const auto exe_dir = GetExeDir();
    const std::filesystem::path exe_path = exe_dir / L"BrowseBai.exe";

    std::wstring cmd = L"\"" + exe_path.wstring() + L"\" --updated-from-pid=" + std::to_wstring(old_pid);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    const DWORD flags_break = CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS;
    BOOL ok = CreateProcessW(exe_path.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags_break,
                             nullptr, exe_dir.c_str(), &si, &pi);
    if (!ok) {
        std::wstring cmd_retry = L"\"" + exe_path.wstring() + L"\" --updated-from-pid=" + std::to_wstring(old_pid);
        ok = CreateProcessW(exe_path.c_str(), cmd_retry.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS,
                            nullptr, exe_dir.c_str(), &si, &pi);
    }
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    return false;
}

} // namespace browsebai
