#include <shellapi.h>
#include <vector>
#include "window_dialogs.hpp"
#include <shobjidl.h>
#include <wrl/client.h>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace browsebai {

void RegisterDefaultBrowserUser() {
    wchar_t exe_buf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) == 0) return;
    const std::wstring exe(exe_buf);
    const std::wstring open_cmd = L"\"" + exe + L"\" \"%1\"";
    const std::wstring icon_val = exe + L",0";

    auto set_reg_str = [](const wchar_t* subkey, const wchar_t* val_name, const std::wstring& val) {
        HKEY hk = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(hk, val_name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hk);
        }
    };

    set_reg_str(L"Software\\Classes\\BrowseBaiURL", nullptr, L"BrowseBai HTML Document");
    set_reg_str(L"Software\\Classes\\BrowseBaiURL\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Classes\\BrowseBaiURL\\shell\\open\\command", nullptr, open_cmd);

    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai", nullptr, L"BrowseBai");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities", L"ApplicationName", L"BrowseBai");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities", L"ApplicationDescription", L"Ultra-Light Windows Browser");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\URLAssociations", L"http", L"BrowseBaiURL");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities\\URLAssociations", L"https", L"BrowseBaiURL");
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\DefaultIcon", nullptr, icon_val);
    set_reg_str(L"Software\\Clients\\StartMenuInternet\\BrowseBai\\shell\\open\\command", nullptr, open_cmd);

    set_reg_str(L"Software\\RegisteredApplications", L"BrowseBai", L"Software\\Clients\\StartMenuInternet\\BrowseBai\\Capabilities");
    ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
}

constexpr UINT_PTR kSuspendTimerId = 1;
constexpr UINT_PTR kLoadAnimTimerId = 2;
constexpr UINT_PTR kTabAnimTimerId = 3;
constexpr UINT_PTR kConfigSaveTimerId = 4;
constexpr UINT_PTR kSuggestTimerId = 5;
constexpr UINT_PTR kAutoRefreshTimerId = 6;
constexpr int kUrlEditId = 2001;
constexpr int kVertFilterEditId = 2004;
constexpr int kQlTitleEditId = 2006;
constexpr int kQlUrlEditId = 2007;
constexpr int kQlSaveBtnId = 2008;
constexpr int kQlCancelBtnId = 2009;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_STORE_RESULT = WM_APP + 12;
constexpr UINT WM_APP_DETECT_RESULT = WM_APP + 13;
constexpr UINT WM_APP_INTERNAL_ACTION = WM_APP + 14;
constexpr UINT WM_APP_UPDATE_PROGRESS = WM_APP + 15;
constexpr UINT WM_APP_EXT_ICONS_READY = WM_APP + 16;
constexpr UINT WM_APP_QL_ICONS_READY = WM_APP + 17;
constexpr UINT WM_APP_SUGGEST_READY = WM_APP + 18;
constexpr UINT WM_APP_FAVICON_READY = WM_APP + 19;

struct DecodedTabFaviconPayload {
    int tab_id = 0;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct WebSuggestPayload {
    uint64_t gen = 0;
    std::string query;
    std::vector<std::string> suggestions;
};

struct DecodedQuickLinkIcon {
    std::string host;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct DecodedExtIcon {
    std::wstring id;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> bgra;
};

struct PendingInternalAction {
    std::string action;
    std::string value;
};

std::filesystem::path BrowseForPath(HWND owner, bool pick_folder) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    if (pick_folder) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Select Unpacked Extension Folder (containing manifest.json)");
    } else {
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
        dlg->SetTitle(L"Select Chromium Extension ZIP (e.g. Mister Download Manager)");
        static constexpr COMDLG_FILTERSPEC kFilters[] = {
            {L"Extension Archive (*.zip)", L"*.zip"},
            {L"All Files (*.*)", L"*.*"},
        };
        dlg->SetFileTypes(2, kFilters);
    }

    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}


std::filesystem::path BrowseSaveHtml(HWND owner, const wchar_t* title, const wchar_t* default_name) {
    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    dlg->SetTitle(title);
    dlg->SetFileName(default_name);
    dlg->SetDefaultExtension(L"html");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"HTML Document (*.html)", L"*.html;*.htm"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseSaveBackup(HWND owner) {
    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Export BrowseBai Settings Backup");
    dlg->SetFileName(L"BrowseBai-Backup.bbbackup");
    dlg->SetDefaultExtension(L"bbbackup");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"BrowseBai Backup (*.bbbackup;*.ini)", L"*.bbbackup;*.ini"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenBackup(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Import BrowseBai Settings Backup");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"BrowseBai Backup (*.bbbackup;*.ini)", L"*.bbbackup;*.ini"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenHtml(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dlg->SetTitle(L"Import Bookmarks HTML (Chrome / Edge / Brave / BrowseBai)");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"HTML Bookmarks (*.html;*.htm)", L"*.html;*.htm"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseOpenImage(HWND owner) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dlg->SetTitle(L"Select Start Page Wallpaper Image");
    static constexpr COMDLG_FILTERSPEC kFilters[] = {
        {L"Images (*.png;*.jpg;*.jpeg;*.webp;*.bmp)", L"*.png;*.jpg;*.jpeg;*.webp;*.bmp"},
        {L"All Files (*.*)", L"*.*"},
    };
    dlg->SetFileTypes(2, kFilters);
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}

std::filesystem::path BrowseSelectFolder(HWND owner, const wchar_t* title) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(title ? title : L"Select Folder");
    if (FAILED(dlg->Show(owner))) return {};
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return {};
    PWSTR path_raw = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_raw)) || !path_raw) return {};
    std::filesystem::path result(path_raw);
    CoTaskMemFree(path_raw);
    return result;
}


void SetHostEcoQoS(bool enable) {
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    const ULONG mask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    pts.ControlMask = mask;
    pts.StateMask = enable ? mask : 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pts, sizeof(pts));

    MEMORY_PRIORITY_INFORMATION mpi{};
    mpi.MemoryPriority = enable ? MEMORY_PRIORITY_VERY_LOW : MEMORY_PRIORITY_NORMAL;
    SetProcessInformation(GetCurrentProcess(), ProcessMemoryPriority, &mpi, sizeof(mpi));
}

void TrimHostWorkingSet() {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

void CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty() || !OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            std::memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

} // namespace browsebai
