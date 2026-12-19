#include "runtime_check.hpp"
#include "core_logic.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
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

#ifdef _WIN32
namespace {

std::string RtRtWideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring RtRtUtf8ToWide(const std::string& s) {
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

std::wstring ReadRegStringValue(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS || !hKey) return {};
    wchar_t buf[256]{};
    DWORD cb = sizeof(buf);
    DWORD type = 0;
    std::wstring out;
    if (RegQueryValueExW(hKey, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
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
    // Method 1: Query official WebView2Loader.dll dynamically if present
    HMODULE hLoader = LoadLibraryW(L"WebView2Loader.dll");
    if (hLoader) {
        using GetVerFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, LPWSTR*);
        auto fn = reinterpret_cast<GetVerFn>(GetProcAddress(hLoader, "GetAvailableCoreWebView2BrowserVersionString"));
        if (fn) {
            LPWSTR ver_raw = nullptr;
            if (SUCCEEDED(fn(nullptr, &ver_raw)) && ver_raw && ver_raw[0]) {
                std::wstring ver(ver_raw);
                CoTaskMemFree(ver_raw);
                FreeLibrary(hLoader);
                if (ver != L"0.0.0.0") return ver;
            }
            if (ver_raw) CoTaskMemFree(ver_raw);
        }
        FreeLibrary(hLoader);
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
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;

    ScopedWinHttpHandle hSession(WinHttpOpen(L"BrowseBai-RuntimeCheck/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!hSession.h) {
        hSession.h = WinHttpOpen(L"BrowseBai-RuntimeCheck/2.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!hSession.h) return false;
    WinHttpSetTimeouts(hSession.h, 10000, 10000, 15000, 30000);

    ScopedWinHttpHandle hConnect(WinHttpConnect(hSession.h, host, uc.nPort, 0));
    if (!hConnect.h) return false;

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    ScopedWinHttpHandle hRequest(WinHttpOpenRequest(hConnect.h, L"GET", path[0] ? path : L"/", nullptr,
                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!hRequest.h) return false;

    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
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

    std::error_code ec;
    std::filesystem::create_directories(dest_path.parent_path(), ec);
    std::ofstream out(dest_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    char buf[32768];
    DWORD avail = 0;
    size_t total = 0;
    while (WinHttpQueryDataAvailable(hRequest.h, &avail) && avail > 0) {
        DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
        DWORD got = 0;
        if (!WinHttpReadData(hRequest.h, buf, to_read, &got) || got == 0) break;
        out.write(buf, static_cast<std::streamsize>(got));
        total += got;
    }
    out.flush();
    out.close();
    return total > 10240;
}

bool LaunchInstallerElevated(const std::filesystem::path& exe_path, const wchar_t* args, HWND owner) {
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe_path.c_str();
    sei.lpParameters = args;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 180000);
        CloseHandle(sei.hProcess);
    }
    return true;
}

} // namespace

RuntimeScanReport ScanPcRuntimeDependencies() {
    std::vector<RuntimeDependencyItem> items;

    // 1. Microsoft Edge WebView2 Evergreen Runtime
    {
        RuntimeDependencyItem it;
        it.id = "webview2";
        it.name = "Microsoft Edge WebView2 Evergreen Runtime";
        it.installer_url = kWebView2BootstrapperUrl;
        it.fallback_page_url = kWebView2DownloadPageUrl;
        it.critical = true;
        const std::wstring ver = DetectWebView2EvergreenVersion();
        if (!ver.empty()) {
            it.installed = true;
            it.detail = "Installed (v" + RtWideToUtf8(ver) + ")";
        } else {
            it.installed = false;
            it.detail = "Missing - required to render websites";
        }
        items.push_back(std::move(it));
    }

    // 2. WebView2Loader.dll beside BrowseBai.exe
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
        const bool ok = std::filesystem::exists(beside, ec) || FileExistsInSearchPath(L"WebView2Loader.dll");
        it.installed = ok;
        it.detail = ok ? "Found next to BrowseBai.exe" : "Missing - re-extract the BrowseBai release ZIP";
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
        const DWORD reg_inst = ReadRegDwordValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Installed", 0);
        const std::wstring reg_ver = ReadRegStringValue(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64", L"Version");
        it.installed = dlls_ok;
        if (dlls_ok) {
            it.detail = !reg_ver.empty() ? ("Installed (" + RtWideToUtf8(reg_ver) + ")")
                                         : (reg_inst ? "Installed (x64)" : "Core DLLs found in System32");
        } else {
            it.detail = "Missing vcruntime140 / msvcp140 x64 DLLs";
        }
        items.push_back(std::move(it));
    }

    // 4. Direct2D, DirectWrite & Windows Imaging Component (WIC)
    {
        RuntimeDependencyItem it;
        it.id = "d2d_dwrite";
        it.name = "Direct2D, DirectWrite & WIC";
        it.critical = true;
        const bool ok = FileExistsInSearchPath(L"d2d1.dll") &&
                        FileExistsInSearchPath(L"dwrite.dll") &&
                        FileExistsInSearchPath(L"windowscodecs.dll");
        it.installed = ok;
        it.detail = ok ? "Available (Hardware UI ready)" : "Missing system graphics DLLs (d2d1 / dwrite / windowscodecs)";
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

    return BuildRuntimeScanReport(std::move(items));
}

bool InstallRuntimeDependencyById(const std::string& dep_id, HWND owner, std::wstring& status_out) {
    wchar_t tmp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp_dir);
    const auto deps_dir = std::filesystem::path(tmp_dir) / L"BrowseBaiDeps";

    if (dep_id == "webview2") {
        const auto installer = deps_dir / L"MicrosoftEdgeWebview2Setup.exe";
        if (DownloadUrlToFile(RtUtf8ToWide(kWebView2BootstrapperUrl), installer) &&
            LaunchInstallerElevated(installer, L"/install", owner)) {
            status_out = L"Ran Microsoft Edge WebView2 Evergreen installer. Re-scanning PC...";
            return true;
        }
        ShellExecuteW(owner, L"open", RtUtf8ToWide(kWebView2DownloadPageUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        status_out = L"Opened Microsoft Edge WebView2 Standalone download page in your browser.";
        return false;
    }

    if (dep_id == "vcpp_x64") {
        const auto installer = deps_dir / L"vc_redist.x64.exe";
        if (DownloadUrlToFile(RtUtf8ToWide(kVcRedistX64Url), installer) &&
            LaunchInstallerElevated(installer, L"/install /passive /norestart", owner)) {
            status_out = L"Ran Visual C++ v14 Redistributable (x64) installer. Re-scanning PC...";
            return true;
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
#endif

} // namespace browsebai
