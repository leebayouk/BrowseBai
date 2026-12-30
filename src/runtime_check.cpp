#include "runtime_check.hpp"
#include "core_logic.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#endif

namespace browsebai {

namespace {
constexpr const char* kWebView2BootstrapperUrl = "https://go.microsoft.com/fwlink/p/?LinkId=2124703";
constexpr const char* kWebView2DownloadPageUrl = "https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section";
constexpr const char* kVcRedistX64Url = "https://aka.ms/vc14/vc_redist.x64.exe";
constexpr const char* kVcRedistPageUrl = "https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist";
} // namespace

RuntimeScanReport BuildRuntimeScanReport(std::vector<RuntimeDependencyItem> items) {
    RuntimeScanReport report;
    report.items = std::move(items);
    report.missing_count = 0;
    report.missing_critical_count = 0;
    for (const auto& it : report.items) {
        if (!it.installed) {
            ++report.missing_count;
            if (it.critical) ++report.missing_critical_count;
        }
    }
    report.all_ok = (report.missing_count == 0);
    return report;
}

std::string FormatMissingRuntimePrompt(const RuntimeScanReport& report) {
    std::ostringstream oss;
    oss << "BrowseBai scanned your PC and found missing runtime files needed to run smoothly:\n\n";
    bool has_auto_installer = false;
    for (const auto& it : report.items) {
        if (it.installed) continue;
        oss << "- " << it.name;
        if (!it.detail.empty()) oss << " (" << it.detail << ")";
        oss << "\n";
        if (!it.installer_url.empty()) has_auto_installer = true;
    }
    oss << "\n";
    if (has_auto_installer) {
        oss << "Download and run the official Microsoft installer(s) now?";
    } else {
        oss << "Open the official troubleshooting page for instructions?";
    }
    return oss.str();
}

std::string FormatRuntimeVersionTag(std::string_view raw_ver) {
    std::string trimmed = Trim(raw_ver);
    while (!trimmed.empty() && (trimmed.front() == 'v' || trimmed.front() == 'V')) {
        trimmed.erase(trimmed.begin());
    }
    if (trimmed.empty() || trimmed == "0.0.0.0") return {};
    return "v" + trimmed;
}

bool IsValidPeExecutablePrefix(const uint8_t* data, size_t len) {
    return data != nullptr && len >= 2 && data[0] == 'M' && data[1] == 'Z';
}

bool IsAcceptableInstallerExitCode(uint32_t exit_code) {
    return exit_code == 0u || exit_code == 3010u || exit_code == 1641u;
}

std::string FormatRuntimeDiagnosticsText(const RuntimeScanReport& report,
                                         std::string_view app_version,
                                         uint64_t total_ram_mb) {
    std::ostringstream oss;
    oss << "BrowseBai " << FormatRuntimeVersionTag(app_version) << " - PC Runtime & Dependency Health\n";
    oss << "Status: " << (report.all_ok ? "All Checks Passed" : (std::to_string(report.missing_count) + " issue(s) found"))
        << " | Working Set: " << total_ram_mb << " MB\n";
    for (const auto& it : report.items) {
        oss << " - [" << (it.installed ? "OK" : (it.critical ? "MISSING" : "WARN")) << "] "
            << it.name << ": " << it.detail << "\n";
    }
    return oss.str();
}

#ifdef _WIN32
namespace {

std::string RtWideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring RtUtf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

bool FileExistsInSearchPath(const wchar_t* filename) {
    wchar_t buf[MAX_PATH]{};
    return SearchPathW(nullptr, filename, nullptr, MAX_PATH, buf, nullptr) != 0;
}

std::string ReadPeFileVersion(const std::filesystem::path& file_path) {
    DWORD handle = 0;
    const DWORD sz = GetFileVersionInfoSizeW(file_path.c_str(), &handle);
    if (sz == 0 || sz > 262144u) return {};
    std::vector<uint8_t> buf(sz);
    if (!GetFileVersionInfoW(file_path.c_str(), 0, sz, buf.data())) return {};
    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&ffi), &len) || !ffi || len < sizeof(VS_FIXEDFILEINFO)) {
        return {};
    }
    char out[64];
    std::snprintf(out, sizeof(out), "%u.%u.%u.%u",
                  static_cast<unsigned>(HIWORD(ffi->dwFileVersionMS)),
                  static_cast<unsigned>(LOWORD(ffi->dwFileVersionMS)),
                  static_cast<unsigned>(HIWORD(ffi->dwFileVersionLS)),
                  static_cast<unsigned>(LOWORD(ffi->dwFileVersionLS)));
    return FormatRuntimeVersionTag(out);
}

std::wstring ReadRegStringValue(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS || !hKey) return {};
    wchar_t buf[256]{};
    DWORD cb = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(hKey, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
        buf[std::min<size_t>(cb / sizeof(wchar_t), 255u)] = L'\0';
        out = buf;
    }
    RegCloseKey(hKey);
    return out;
}

DWORD ReadRegDwordValue(HKEY root, const wchar_t* subkey, const wchar_t* value_name, DWORD fallback = 0) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS || !hKey) return fallback;
    DWORD val = fallback;
    DWORD cb = sizeof(val);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &cb) != ERROR_SUCCESS ||
        type != REG_DWORD) {
        val = fallback;
    }
    RegCloseKey(hKey);
    return val;
}

std::wstring DetectWebView2EvergreenVersion() {
    // Method 1: Prefer already-loaded WebView2Loader.dll to avoid LoadLibrary/FreeLibrary churn
    HMODULE hLoader = GetModuleHandleW(L"WebView2Loader.dll");
    bool loaded_here = false;
    if (!hLoader) {
        hLoader = LoadLibraryW(L"WebView2Loader.dll");
        loaded_here = (hLoader != nullptr);
    }
    if (hLoader) {
        using GetVerFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, LPWSTR*);
        auto fn = reinterpret_cast<GetVerFn>(GetProcAddress(hLoader, "GetAvailableCoreWebView2BrowserVersionString"));
        std::wstring ver_found;
        if (fn) {
            LPWSTR ver_raw = nullptr;
            if (SUCCEEDED(fn(nullptr, &ver_raw)) && ver_raw && ver_raw[0]) {
                std::wstring ver(ver_raw);
                if (ver != L"0.0.0.0") ver_found = std::move(ver);
            }
            if (ver_raw) CoTaskMemFree(ver_raw);
        }
        if (loaded_here) FreeLibrary(hLoader);
        if (!ver_found.empty()) return ver_found;
    }

    // Method 2: Check standard EdgeUpdate Evergreen Runtime registry keys (HKLM WOW6432Node, HKLM, HKCU)
    static constexpr const wchar_t* kWv2Keys[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
    };
    for (const wchar_t* key : kWv2Keys) {
        std::wstring v = ReadRegStringValue(HKEY_LOCAL_MACHINE, key, L"pv");
        if (!v.empty() && v != L"0.0.0.0") return v;
    }
    std::wstring user_v = ReadRegStringValue(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"pv");
    if (!user_v.empty() && user_v != L"0.0.0.0") return user_v;
    return {};
}

bool CheckProfileStorageWritable(std::string& detail_out) {
    PWSTR local_app = nullptr;
    std::filesystem::path base_dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        base_dir = std::filesystem::path(local_app) / L"BrowseBai";
        CoTaskMemFree(local_app);
    } else {
        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        base_dir = std::filesystem::path(tmp) / L"BrowseBai";
    }
    std::error_code ec;
    std::filesystem::create_directories(base_dir, ec);
    if (ec) {
        detail_out = "Cannot create %LocalAppData%\\BrowseBai (check folder permissions / antivirus)";
        return false;
    }
    const auto probe = base_dir / (L".rw_probe_" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    bool ok = false;
    {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out.write("ok", 2);
            out.flush();
            ok = out.good();
        }
    }
    std::filesystem::remove(probe, ec);
    if (ok) {
        detail_out = "Writable (%LocalAppData%\\BrowseBai)";
        return true;
    }
    detail_out = "Write access blocked on %LocalAppData%\\BrowseBai (Controlled Folder Access?)";
    return false;
}

struct ScopedWinHttpHandle {
    HINTERNET h = nullptr;
    explicit ScopedWinHttpHandle(HINTERNET handle = nullptr) : h(handle) {}
    ~ScopedWinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    ScopedWinHttpHandle(const ScopedWinHttpHandle&) = delete;
    ScopedWinHttpHandle& operator=(const ScopedWinHttpHandle&) = delete;
};

bool DownloadUrlToFile(const std::wstring& url, const std::filesystem::path& dest_path) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return false;

    ScopedWinHttpHandle hSession(WinHttpOpen(L"BrowseBai-RuntimeCheck/3.9", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!hSession.h) {
        hSession.h = WinHttpOpen(L"BrowseBai-RuntimeCheck/3.9", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession.h) return false;
    WinHttpSetTimeouts(hSession.h, 10000, 10000, 15000, 30000);

    ScopedWinHttpHandle hConnect(WinHttpConnect(hSession.h, host, uc.nPort, 0));
    if (!hConnect.h) return false;

    ScopedWinHttpHandle hRequest(WinHttpOpenRequest(hConnect.h, L"GET", path[0] ? path : L"/", nullptr,
                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!hRequest.h) return false;

    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(hRequest.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));

    if (!WinHttpSendRequest(hRequest.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest.h, nullptr)) {
        return false;
    }

    DWORD status = 0;
    DWORD sz = sizeof(status);
    WinHttpQueryHeaders(hRequest.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) return false;

    constexpr size_t kMaxInstallerBytes = 256ULL * 1024ULL * 1024ULL;
    int64_t expected_cl = 0;
    wchar_t cl_buf[64]{};
    DWORD cl_sz = sizeof(cl_buf);
    if (WinHttpQueryHeaders(hRequest.h, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        try {
            const long long cl = std::stoll(cl_buf);
            if (cl > 0) {
                if (static_cast<size_t>(cl) > kMaxInstallerBytes) return false;
                expected_cl = cl;
            }
        } catch (...) {}
    }

    std::error_code ec;
    std::filesystem::create_directories(dest_path.parent_path(), ec);
    const auto part_path = dest_path.wstring() + L".part";
    uint8_t magic[2]{0, 0};
    size_t total = 0;
    bool read_ok = true;
    bool write_ok = false;
    {
        std::ofstream out(part_path, std::ios::binary | std::ios::trunc);
        if (!out) return false;

        char buf[32768];
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest.h, &avail)) {
                read_ok = false;
                break;
            }
            if (avail == 0) break;
            if (total + avail > kMaxInstallerBytes) {
                read_ok = false;
                break;
            }
            DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
            DWORD got = 0;
            if (!WinHttpReadData(hRequest.h, buf, to_read, &got)) {
                read_ok = false;
                break;
            }
            if (got == 0) break;
            for (DWORD i = 0; i < got && (total + i) < 2u; ++i) {
                magic[total + i] = static_cast<uint8_t>(buf[i]);
            }
            out.write(buf, static_cast<std::streamsize>(got));
            total += got;
        }
        out.flush();
        write_ok = out.good();
    }
    if (!read_ok || !write_ok || total <= 10240u || !IsDownloadedBodyComplete(total, expected_cl) || !IsValidPeExecutablePrefix(magic, 2)) {
        std::filesystem::remove(part_path, ec);
        return false;
    }
    if (!MoveFileExW(part_path.c_str(), dest_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        std::filesystem::remove(part_path, ec);
        return false;
    }
    return true;
}

bool LaunchInstallerElevated(const std::filesystem::path& exe_path, const wchar_t* args, HWND owner, DWORD& out_exit_code) {
    out_exit_code = ERROR_GEN_FAILURE;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe_path.c_str();
    sei.lpParameters = args;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        out_exit_code = GetLastError();
        return false;
    }
    if (sei.hProcess) {
        const DWORD wait_rc = WaitForSingleObject(sei.hProcess, 180000);
        if (wait_rc == WAIT_OBJECT_0) {
            GetExitCodeProcess(sei.hProcess, &out_exit_code);
        } else {
            out_exit_code = WAIT_TIMEOUT;
        }
        CloseHandle(sei.hProcess);
        return IsAcceptableInstallerExitCode(out_exit_code);
    }
    out_exit_code = 0;
    return true;
}

} // namespace

bool HasLocalWebView2LoaderDll() {
    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        const auto beside = std::filesystem::path(exe_buf).parent_path() / L"WebView2Loader.dll";
        std::error_code ec;
        if (std::filesystem::exists(beside, ec) && !ec &&
            std::filesystem::file_size(beside, ec) > 16384u && !ec) {
            return true;
        }
    }
    wchar_t path_buf[MAX_PATH]{};
    return SearchPathW(nullptr, L"WebView2Loader.dll", nullptr, MAX_PATH, path_buf, nullptr) != 0;
}

RuntimeScanReport ScanPcRuntimeDependencies() {
    std::vector<RuntimeDependencyItem> items;
    items.reserve(6);

    // 1. Microsoft Edge WebView2 Evergreen Runtime
    {
        RuntimeDependencyItem it;
        it.id = "webview2";
        it.name = "Microsoft Edge WebView2 Evergreen Runtime";
        it.installer_url = kWebView2BootstrapperUrl;
        it.fallback_page_url = kWebView2DownloadPageUrl;
        it.critical = true;
        const std::wstring ver = DetectWebView2EvergreenVersion();
        const std::string tag = FormatRuntimeVersionTag(RtWideToUtf8(ver));
        if (!tag.empty()) {
            it.installed = true;
            it.detail = "Installed (" + tag + ")";
        } else {
            it.installed = false;
            it.detail = "Missing - required to render websites";
        }
        items.push_back(std::move(it));
    }

    // 2. WebView2Loader.dll beside BrowseBai.exe (with file size & PE version verification)
    {
        RuntimeDependencyItem it;
        it.id = "webview2_loader";
        it.name = "WebView2Loader.dll";
        it.fallback_page_url = "https://github.com/leebayouk/BrowseBai/releases";
        it.critical = true;
        wchar_t exe_buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
        const auto beside = std::filesystem::path(exe_buf).parent_path() / L"WebView2Loader.dll";
        std::error_code ec;
        const bool beside_ok = std::filesystem::exists(beside, ec) && !ec && std::filesystem::file_size(beside, ec) > 16384u && !ec;
        wchar_t path_buf[MAX_PATH]{};
        const bool path_ok = !beside_ok && (SearchPathW(nullptr, L"WebView2Loader.dll", nullptr, MAX_PATH, path_buf, nullptr) != 0);
        it.installed = beside_ok || path_ok;
        if (beside_ok) {
            const std::string ver_tag = ReadPeFileVersion(beside);
            it.detail = ver_tag.empty() ? "Found next to BrowseBai.exe"
                                        : ("Found next to BrowseBai.exe (" + ver_tag + ")");
        } else if (path_ok) {
            const std::string ver_tag = ReadPeFileVersion(path_buf);
            it.detail = ver_tag.empty() ? "Found in Windows PATH"
                                        : ("Found in Windows PATH (" + ver_tag + ")");
        } else {
            it.detail = "Missing or incomplete - re-extract the BrowseBai release ZIP";
        }
        items.push_back(std::move(it));
    }

    // 3. Visual C++ v14 Redistributable (x64)
    {
        RuntimeDependencyItem it;
        it.id = "vcpp_x64";
        it.name = "Visual C++ v14 Redistributable (x64)";
        it.installer_url = kVcRedistX64Url;
        it.fallback_page_url = kVcRedistPageUrl;
        it.critical = true;
        const bool dlls_ok = FileExistsInSearchPath(L"vcruntime140.dll") &&
                             FileExistsInSearchPath(L"vcruntime140_1.dll") &&
                             FileExistsInSearchPath(L"msvcp140.dll");
        DWORD reg_inst = ReadRegDwordValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Installed", 0);
        std::wstring reg_ver = ReadRegStringValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Version");
        if (reg_ver.empty()) {
            reg_inst = reg_inst ? reg_inst : ReadRegDwordValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Installed", 0);
            reg_ver = ReadRegStringValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Version");
        }
        const std::string ver_tag = FormatRuntimeVersionTag(RtWideToUtf8(reg_ver));
        it.installed = dlls_ok;
        if (dlls_ok) {
            it.detail = !ver_tag.empty() ? ("Installed (" + ver_tag + ")")
                                         : (reg_inst ? "Installed (x64)" : "Core x64 DLLs found in System32");
        } else {
            it.detail = "Missing vcruntime140 / msvcp140 x64 DLLs";
        }
        items.push_back(std::move(it));
    }

    // 4. Direct3D 11, DirectComposition, Direct2D, DirectWrite & WIC
    {
        RuntimeDependencyItem it;
        it.id = "d2d_dwrite";
        it.name = "Direct3D 11, DirectComposition & Direct2D";
        it.critical = true;
        const bool d2d_ok = FileExistsInSearchPath(L"d2d1.dll") &&
                            FileExistsInSearchPath(L"dwrite.dll") &&
                            FileExistsInSearchPath(L"windowscodecs.dll");
        const bool dcomp_ok = FileExistsInSearchPath(L"d3d11.dll") &&
                              FileExistsInSearchPath(L"dxgi.dll") &&
                              FileExistsInSearchPath(L"dcomp.dll");
        it.installed = d2d_ok;
        if (d2d_ok && dcomp_ok) {
            it.detail = "Hardware UI ready (D3D11 + DirectComposition Flip Model)";
        } else if (d2d_ok) {
            it.detail = "Hardware UI ready (Direct2D fallback; DirectComposition unavailable)";
        } else {
            it.detail = "Missing system graphics DLLs (d2d1 / dwrite / windowscodecs)";
        }
        items.push_back(std::move(it));
    }

    // 5. WinHTTP & BCrypt Security Runtime
    {
        RuntimeDependencyItem it;
        it.id = "winhttp_crypto";
        it.name = "WinHTTP & SHA-256 Crypto Runtime";
        it.critical = false;
        const bool ok = FileExistsInSearchPath(L"winhttp.dll") && FileExistsInSearchPath(L"bcrypt.dll");
        it.installed = ok;
        it.detail = ok ? "Available (Updater & Store ready)" : "Missing winhttp.dll or bcrypt.dll";
        items.push_back(std::move(it));
    }

    // 6. Profile & Local Cache Storage writability
    {
        RuntimeDependencyItem it;
        it.id = "profile_storage";
        it.name = "Profile & Local Cache Storage";
        it.critical = true;
        std::string detail;
        it.installed = CheckProfileStorageWritable(detail);
        it.detail = std::move(detail);
        items.push_back(std::move(it));
    }

    return BuildRuntimeScanReport(std::move(items));
}

bool InstallRuntimeDependencyById(const std::string& dep_id, HWND owner, std::wstring& status_out) {
    wchar_t tmp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp_dir);
    const auto deps_dir = std::filesystem::path(tmp_dir) / L"BrowseBaiDeps";
    std::error_code ec;

    if (dep_id == "webview2") {
        const auto installer = deps_dir / L"MicrosoftEdgeWebview2Setup.exe";
        if (DownloadUrlToFile(RtUtf8ToWide(kWebView2BootstrapperUrl), installer)) {
            DWORD exit_code = 0;
            const bool ok = LaunchInstallerElevated(installer, L"/install", owner, exit_code);
            std::filesystem::remove(installer, ec);
            if (ok) {
                status_out = (exit_code == 3010u || exit_code == 1641u)
                    ? L"Microsoft Edge WebView2 installed (restart PC if prompted)."
                    : L"Microsoft Edge WebView2 Evergreen installed and verified.";
                return true;
            }
            if (exit_code == ERROR_CANCELLED) {
                status_out = L"WebView2 installation was cancelled at the UAC prompt.";
                return false;
            }
        }
        ShellExecuteW(owner, L"open", RtUtf8ToWide(kWebView2DownloadPageUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        status_out = L"Opened Microsoft Edge WebView2 official download page in your browser.";
        return false;
    }

    if (dep_id == "vcpp_x64") {
        const auto installer = deps_dir / L"vc_redist.x64.exe";
        if (DownloadUrlToFile(RtUtf8ToWide(kVcRedistX64Url), installer)) {
            DWORD exit_code = 0;
            const bool ok = LaunchInstallerElevated(installer, L"/install /passive /norestart", owner, exit_code);
            std::filesystem::remove(installer, ec);
            if (ok) {
                status_out = (exit_code == 3010u || exit_code == 1641u)
                    ? L"Visual C++ v14 (x64) installed (reboot recommended to finalize)."
                    : L"Visual C++ v14 Redistributable (x64) installed and verified.";
                return true;
            }
            if (exit_code == ERROR_CANCELLED) {
                status_out = L"Visual C++ installation was cancelled at the UAC prompt.";
                return false;
            }
        }
        ShellExecuteW(owner, L"open", RtUtf8ToWide(kVcRedistX64Url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        status_out = L"Opened official Visual C++ x64 Redistributable download link.";
        return false;
    }

    if (dep_id == "webview2_loader") {
        ShellExecuteW(owner, L"open", L"https://github.com/leebayouk/BrowseBai/releases", nullptr, nullptr, SW_SHOWNORMAL);
        status_out = L"Opened BrowseBai Releases page so you can re-extract WebView2Loader.dll.";
        return false;
    }

    status_out = L"No automatic installer available for this component.";
    return false;
}

bool InstallMissingRuntimesNow(const RuntimeScanReport& report, HWND owner, std::wstring& summary_out) {
    if (report.all_ok) {
        summary_out = L"All required PC runtime files are installed.";
        return true;
    }
    int attempted = 0;
    std::wstring last_msg;
    for (const auto& item : report.items) {
        if (item.installed) continue;
        if (!item.installer_url.empty() || item.id == "webview2_loader") {
            ++attempted;
            InstallRuntimeDependencyById(item.id, owner, last_msg);
        }
    }
    if (attempted == 0) {
        ShellExecuteW(owner, L"open", RtUtf8ToWide(kWebView2DownloadPageUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        summary_out = L"Opened official Microsoft runtime download page.";
        return false;
    }
    const auto after = ScanPcRuntimeDependencies();
    if (after.all_ok) {
        summary_out = L"All required PC runtimes are now installed and verified.";
        return true;
    }
    summary_out = last_msg.empty() ? L"Finished installer step. Restart BrowseBai if needed." : last_msg;
    return false;
}

bool PromptAndInstallMissingRuntimes(const RuntimeScanReport& report, HWND owner, std::wstring& summary_out) {
    if (report.all_ok) {
        summary_out = L"All required PC runtime files are installed.";
        return true;
    }
    const std::wstring prompt = RtUtf8ToWide(FormatMissingRuntimePrompt(report));
    const int choice = MessageBoxW(owner, prompt.c_str(), L"BrowseBai - Missing PC Runtime Files",
                                   MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND);
    if (choice != IDYES) {
        summary_out = L"Skipped runtime installation. You can install missing files anytime from Settings.";
        return false;
    }
    return InstallMissingRuntimesNow(report, owner, summary_out);
}
#endif

} // namespace browsebai
