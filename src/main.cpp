#include <windows.h>
#include <windowsx.h>
#include <timeapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <atomic>
#include "bg_worker.hpp"
#include "d2d_shared.hpp"
#include "app_menu.hpp"
#include "ui_popups.hpp"
#include "ui_sounds.hpp"
#include "runtime_check.hpp"
#include "chrome_renderer.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"
#include "internal_pages.hpp"
#include "tab_manager.hpp"
#include "updater.hpp"
#include "version.hpp"

using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {

constexpr ULONG_PTR kCopyDataUrlMagic = 0x42425552u;       // "BBUR"
constexpr ULONG_PTR kCopyDataNewWindowMagic = 0x42424E57u; // "BBNW"
HANDLE g_appJob = nullptr;
HANDLE g_singleInstanceMutex = nullptr;

void ReleaseSingleInstanceMutex() {
    if (g_singleInstanceMutex) {
        CloseHandle(g_singleInstanceMutex);
        g_singleInstanceMutex = nullptr;
    }
}

void DisableJobKillOnCloseForUpdate() {
    if (!g_appJob) return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    DWORD ret = 0;
    if (QueryInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info), &ret)) {
        info.BasicLimitInformation.LimitFlags &= ~JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info));
    } else {
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
        SetInformationJobObject(g_appJob, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
}

void CleanupOldUpdateFiles() {
    std::error_code ec;
    const auto dir = GetExeDir();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == L".old") {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

int64_t QueryCombinedJobRamBytes() {
    auto read_proc_ws = [](HANDLE hProc) -> int64_t {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (K32GetProcessMemoryInfo(hProc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            return static_cast<int64_t>(pmc.WorkingSetSize);
        }
        return 0;
    };

    if (!g_appJob) {
        return read_proc_ws(GetCurrentProcess());
    }

    std::vector<uint8_t> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + sizeof(ULONG_PTR) * 64);
    DWORD ret_len = 0;
    if (!QueryInformationJobObject(g_appJob, JobObjectBasicProcessIdList, buf.data(),
                                   static_cast<DWORD>(buf.size()), &ret_len)) {
        return read_proc_ws(GetCurrentProcess());
    }
    const auto* list = reinterpret_cast<const JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
    int64_t total = 0;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        const DWORD pid = static_cast<DWORD>(list->ProcessIdList[i]);
        if (pid == GetCurrentProcessId()) {
            total += read_proc_ws(GetCurrentProcess());
            continue;
        }
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (hp) {
            total += read_proc_ws(hp);
            CloseHandle(hp);
        }
    }
    return total > 0 ? total : read_proc_ws(GetCurrentProcess());
}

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

bool IsClickableHit(HitKind k) {
    return k != HitKind::None;
}

} // namespace


class BrowserWindow;
BrowserWindow* OpenInProcessWindow(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
                                   bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                                   const POINT* spawn_screen_pt = nullptr);
void RetireBrowserWindow(BrowserWindow* win);
size_t GetOpenWindowCount();
bool AllOtherWindowsClosed(const BrowserWindow* self);

class BrowserWindow {
public:
    explicit BrowserWindow(AppConfig& shared_config) : m_config(shared_config) {}

    HWND Hwnd() const { return m_hwnd; }

    bool Create(HINSTANCE hInst, const std::wstring& startup_url = L"", bool skip_auto_update = false,
                bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                const POINT* spawn_screen_pt = nullptr) {
        m_skipAutoUpdate = skip_auto_update;
        m_hInst = hInst;

        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&icc);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"BrowseBaiMainWindow";
        RegisterClassExW(&wc);

        WNDCLASSEXW hwc{};
        hwc.cbSize = sizeof(hwc);
        hwc.lpfnWndProc = HoverPreviewWndProc;
        hwc.hInstance = hInst;
        hwc.lpszClassName = L"BrowseBaiHoverPreview";
        RegisterClassExW(&hwc);

        WNDCLASSEXW qlwc{};
        qlwc.cbSize = sizeof(qlwc);
        qlwc.lpfnWndProc = QuickLinkAddWndProc;
        qlwc.hInstance = hInst;
        qlwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        qlwc.lpszClassName = L"BrowseBaiQuickLinkAdd";
        RegisterClassExW(&qlwc);

        const int init_x = spawn_screen_pt ? std::max<int>(0, spawn_screen_pt->x - 160) : CW_USEDEFAULT;
        const int init_y = spawn_screen_pt ? std::max<int>(0, spawn_screen_pt->y - 24) : CW_USEDEFAULT;
        m_hwnd = CreateWindowExW(
            0, wc.lpszClassName, L"BrowseBai",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            init_x, init_y, 1280, 820,
            nullptr, nullptr, hInst, this);
        if (!m_hwnd) return false;

        m_dpi = GetDpiForWindow(m_hwnd);
        if (m_dpi == 0) m_dpi = 96;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(m_hwnd, &margins);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        DragAcceptFiles(m_hwnd, TRUE);

        m_renderer.Initialize(m_hwnd, m_dpi);
        m_sounds.SetEnabled(m_config.ui_sounds_enabled);
        m_runtimeReport = ScanPcRuntimeDependencies();
        m_sidebarAnimW = static_cast<float>(m_renderer.LeftChromeWidth(false, m_config.vertical_tabs_enabled, m_config.sidebar_collapsed, m_config.compact_mode));
        ApplyAccentColor();
        CreateChildControls();
        CreateTooltipControl();
        CreateHoverPreviewWindow();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config);
        m_tabs->Initialize(
            [this](bool sync_url) {
                const bool perm_now = (m_tabs->ActivePermissionPrompt() != nullptr);
                const bool aud_now = m_tabs->HasAnyAudibleTab();
                const size_t tab_n = m_tabs->Tabs().size();
                const bool blk_pos = (m_tabs->ActiveTabBlockedCount() > 0);
                const bool zoom_now = ShowZoomPill();
                if (perm_now != m_lastPermBannerVisible ||
                    aud_now != m_lastAudibleVisible || tab_n != m_lastTabCount ||
                    blk_pos != m_lastBlockedBadge || zoom_now != m_lastShowZoomPill) {
                    m_lastPermBannerVisible = perm_now;
                    m_lastAudibleVisible = aud_now;
                    m_lastTabCount = tab_n;
                    m_lastBlockedBadge = blk_pos;
                    m_lastShowZoomPill = zoom_now;
                    LayoutControls();
                    StartTabAnimTimer();
                } else {
                    m_renderer.MarkHitsDirty();
                }
                UpdateLoadingTimer();
                UpdateAutoRefreshTimer();
                if (sync_url) SyncUrlBarFromActiveTab();
                InvalidateAllChrome();
            },
            [this](bool is_fs) {
                SetFullscreenMode(is_fs);
            },
            [this](UINT vk, bool ctrl, bool shift) -> bool {
                return HandleAccelerator(vk, ctrl, shift);
            },
            [this](const std::string& action, const std::string& value) {
                auto* payload = new PendingInternalAction{action, value};
                if (!PostMessageW(m_hwnd, WM_APP_INTERNAL_ACTION, 0, reinterpret_cast<LPARAM>(payload))) {
                    delete payload;
                }
            },
            [this]() -> UiPageSnapshot {
                return BuildSnapshot();
            },
            [this]() {
                RefreshExtensionsAndMaybeDetect(m_config.auto_detect_extensions);
            },
            [this](const std::wstring& status_url) {
                UpdateHoverPreview(status_url);
            },
            [this](int closed_tab_id) {
                m_renderer.PruneTab(closed_tab_id);
                TrimHostWorkingSet();
            },
            [this]() {
                ScheduleConfigSave();
            },
            [this](const std::string& ext_id, ExtensionStoreKind store) {
                StartStoreExtensionInstall(ext_id, store, true);
            },
            startup_url,
            initial_private,
            std::move(adopted_tab),
            [alive = m_alive, hwnd = m_hwnd](int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra) {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* p = new DecodedTabFaviconPayload{tab_id, w, h, std::move(bgra)};
                if (!PostMessageW(hwnd, WM_APP_FAVICON_READY, 0, reinterpret_cast<LPARAM>(p))) {
                    delete p;
                }
            });

        SyncNativeMessagingHostsToEdge();
        RebuildPinnedExtensionBadges();
        RebuildQuickLinkIcons();
        m_updateErrorText = ConsumeLastUpdateErrorLog();
        if (!m_updateErrorText.empty()) {
            m_bannerNotice = L"Previous update failed: " + m_updateErrorText;
        }
        if (!m_skipAutoUpdate) StartUpdateCheckAsync(false);

        SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
        ShowWindow(m_hwnd, spawn_screen_pt ? SW_SHOWNORMAL : SW_SHOWMAXIMIZED);
        UpdateWindow(m_hwnd);
        LayoutControls();
        return true;
    }



private:
    bool HasUpdateBanner() const {
        return !m_isFullscreen && (m_updateInProgress || (m_lastUpdate.update_available && !m_updateBannerDismissed));
    }

    bool HasPermissionBanner() const {
        return !m_isFullscreen && m_tabs && (m_tabs->ActivePermissionPrompt() != nullptr);
    }

    static double QueryNowSec() {
        static LARGE_INTEGER s_freq{};
        if (s_freq.QuadPart == 0) QueryPerformanceFrequency(&s_freq);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return (s_freq.QuadPart > 0) ? (static_cast<double>(now.QuadPart) / static_cast<double>(s_freq.QuadPart)) : 0.0;
    }

    void SetDragTimerPrecision(bool enable) {
        if (enable == m_dragTimerPrecisionActive) return;
        if (enable) timeBeginPeriod(1);
        else timeEndPeriod(1);
        m_dragTimerPrecisionActive = enable;
    }

    void StartTabAnimTimer(UINT interval_ms = 16) {
        if (!m_isMinimized && m_hwnd) {
            if (!m_tabAnimActive || m_tabAnimIntervalMs != interval_ms) {
                if (!m_tabAnimActive) m_lastTabAnimSec = QueryNowSec();
                SetTimer(m_hwnd, kTabAnimTimerId, interval_ms, nullptr);
                m_tabAnimActive = true;
                m_tabAnimIntervalMs = interval_ms;
            }
        }
    }

    void StartUpdateDownloadAsync() {
        if (m_updateInProgress || !m_lastUpdate.update_available) return;
        m_config.last_update_attempt_tag = m_lastUpdate.latest_tag;
        SaveConfig(m_config);
        m_updateInProgress = true;
        m_updateBannerDismissed = false;
        m_updateErrorText.clear();
        m_hover = {};
        m_updatePercent = 1;
        m_updateAnimPercent = 1.0f;
        m_updateStageText = L"Starting BrowseBai " + Utf8ToWide(m_lastUpdate.latest_tag) + L" update...";
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

        auto info = m_lastUpdate;
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, info]() {
            if (!alive->load(std::memory_order_acquire)) return;
            std::wstring status;
            DownloadAndApplyUpdate(info, status, [alive, hwnd](const UpdateProgressInfo& p) {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* copy = new UpdateProgressInfo(p);
                if (!PostMessageW(hwnd, WM_APP_UPDATE_PROGRESS, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                }
            });
        });
    }

    bool HasExtensionPromptBar() const {
        return !m_isFullscreen && !m_detectedExtensions.empty();
    }

    static std::wstring MakeMonogram(const std::wstring& name) {
        std::wstring out;
        bool take = true;
        for (wchar_t ch : name) {
            if (std::iswalnum(ch)) {
                if (take) {
                    out.push_back(static_cast<wchar_t>(std::towupper(ch)));
                    if (out.size() == 2) break;
                    take = false;
                }
            } else {
                take = true;
            }
        }
        if (out.empty()) out = L"EX";
        return out;
    }

    void StartStoreExtensionInstall(const std::string& url_or_id, ExtensionStoreKind store, bool auto_pin) {
        m_autoPinNextExt = auto_pin;
        m_bannerNotice = L"Installing extension from " +
            std::wstring(store == ExtensionStoreKind::EdgeAddons ? L"Microsoft Edge Add-ons..." : L"Chrome Web Store...");
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, url_or_id, store]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* res = new StoreDownloadResult(DownloadExtensionFromStore(url_or_id, store));
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void RememberSavedExtensionFolder(const std::filesystem::path& folder_path) {
        if (folder_path.empty()) return;
        const auto clean = PrepareCleanExtensionFolder(FindManifestFolder(folder_path));
        if (clean.empty()) return;
        const std::wstring w = clean.wstring();
        const std::string wl = ToLowerAscii(WideToUtf8(w));
        for (const auto& existing : m_config.saved_extension_folders) {
            if (ToLowerAscii(WideToUtf8(existing)) == wl) return;
        }
        m_config.saved_extension_folders.push_back(w);
        ScheduleConfigSave();
        FlushConfigSave();
    }

    void ForgetSavedExtensionFolder(const std::string& ext_id, const std::string& ext_name) {
        const std::string id_l = ToLowerAscii(ext_id);
        const std::string name_l = ToLowerAscii(ext_name);
        bool changed = false;
        std::vector<std::wstring> kept;
        for (const auto& f : m_config.saved_extension_folders) {
            const std::string fl = ToLowerAscii(WideToUtf8(f));
            bool match = (!id_l.empty() && fl.find(id_l) != std::string::npos);
            if (!match && !name_l.empty()) {
                const auto meta = ResolveFolderExtensionMeta(std::filesystem::path(f));
                if (meta.found && ToLowerAscii(WideToUtf8(meta.display_name)) == name_l) {
                    match = true;
                }
            }
            if (match) {
                changed = true;
            } else {
                kept.push_back(f);
            }
        }
        if (changed) {
            m_config.saved_extension_folders = std::move(kept);
            ScheduleConfigSave();
            FlushConfigSave();
        }
    }

    void DeduplicateInstalledExtensions(const std::string& preferred_id = "") {
        if (!m_tabs || m_cachedExtensions.empty() || m_savedExtsRestoring > 0) return;

        // 1. Collect identities with disk manifest "key" status so official Store copies always win over old unpacked copies
        std::unordered_set<std::string> valid_ids;
        std::vector<ExtensionIdentity> identities;
        identities.reserve(m_cachedExtensions.size());
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            valid_ids.insert(eid);
            const auto meta = ResolveExtensionDiskMetadata(e.id, e.name);
            identities.push_back({eid, WideToUtf8(e.name), meta.has_key});
        }

        const auto dup_ids = FindDuplicateExtensionIds(identities, preferred_id);
        std::unordered_set<std::string> dup_set(dup_ids.begin(), dup_ids.end());

        // 2. Prune stale, missing, or duplicate IDs from pinned_extensions and preserve pin on the surviving copy
        std::unordered_set<std::string> pinned_dup_names;
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            if (dup_set.contains(eid) &&
                std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid) != m_config.pinned_extensions.end()) {
                pinned_dup_names.insert(ToLowerAscii(WideToUtf8(e.name)));
            }
        }

        bool pins_changed = false;
        std::vector<std::string> clean_pins;
        clean_pins.reserve(m_config.pinned_extensions.size());
        std::unordered_set<std::string> seen_pin_ids;
        for (const auto& pid : m_config.pinned_extensions) {
            if (!valid_ids.contains(pid) || dup_set.contains(pid) || seen_pin_ids.contains(pid)) {
                pins_changed = true;
                continue;
            }
            seen_pin_ids.insert(pid);
            clean_pins.push_back(pid);
        }
        // If a duplicate copy was pinned and the surviving official copy wasn't pinned yet, pin the surviving copy
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            const std::string ename = ToLowerAscii(WideToUtf8(e.name));
            if (!dup_set.contains(eid) && pinned_dup_names.contains(ename) && !seen_pin_ids.contains(eid)) {
                seen_pin_ids.insert(eid);
                clean_pins.push_back(eid);
                pins_changed = true;
            }
        }
        if (pins_changed) {
            m_config.pinned_extensions = std::move(clean_pins);
            ScheduleConfigSave();
        }

        // 3. Immediately strip duplicates from m_cachedExtensions and remove them from WebView2 profile
        if (!dup_ids.empty()) {
            m_cachedExtensions.erase(
                std::remove_if(m_cachedExtensions.begin(), m_cachedExtensions.end(),
                               [&](const ExtensionInfo& e) { return dup_set.contains(WideToUtf8(e.id)); }),
                m_cachedExtensions.end());

            for (const auto& dup_id : dup_ids) {
                const std::wstring dup_w = Utf8ToWide(dup_id);
                m_renderer.PruneExtensionIcon(dup_w);
                m_tabs->RemoveExtensionById(dup_w, [this, dup_id](bool ok, const std::wstring&) {
                    if (ok) {
                        PurgeStagedExtensionFiles(dup_id, "");
                    }
                });
            }
        }
    }

    void RebuildPinnedExtensionBadges() {
        std::vector<std::pair<std::wstring, std::wstring>> to_decode;
        std::vector<PinnedExtBadge> next;
        std::unordered_set<std::string> seen_ids;
        std::unordered_set<std::string> seen_names;
        for (const auto& pid : m_config.pinned_extensions) {
            if (seen_ids.contains(pid)) continue;
            seen_ids.insert(pid);
            const std::wstring pid_w = Utf8ToWide(pid);
            std::wstring label;
            bool enabled = true;
            bool matched = false;
            for (const auto& e : m_cachedExtensions) {
                if (e.id == pid_w) {
                    label = e.name.empty() ? e.id : e.name;
                    enabled = e.enabled;
                    matched = true;
                    break;
                }
            }
            if (!matched && !m_cachedExtensions.empty()) continue;
            bool disk_has_key = false;
            if (!matched) {
                const auto meta = ResolveExtensionDiskMetadata(pid_w);
                label = !meta.display_name.empty() ? meta.display_name : pid_w;
                disk_has_key = meta.has_key;
            }
            const std::string name_key = ToLowerAscii(WideToUtf8(label));
            if (!name_key.empty() && seen_names.contains(name_key)) {
                // On cold start, if this later entry is the official keyed copy, replace the earlier unkeyed badge
                if (disk_has_key) {
                    for (auto& existing : next) {
                        if (ToLowerAscii(WideToUtf8(existing.name)) == name_key) {
                            existing.id = pid_w;
                            existing.name = label;
                            existing.monogram = MakeMonogram(label);
                            break;
                        }
                    }
                }
                continue;
            }
            if (!name_key.empty()) seen_names.insert(name_key);

            PinnedExtBadge badge{pid_w, label, MakeMonogram(label), enabled};
            bool found_prev = false;
            for (const auto& old_b : m_pinnedBadges) {
                if (old_b.id == pid_w && !old_b.icon_bgra.empty()) {
                    badge.icon_w = old_b.icon_w;
                    badge.icon_h = old_b.icon_h;
                    badge.icon_gen = old_b.icon_gen;
                    badge.icon_bgra = old_b.icon_bgra;
                    found_prev = true;
                    break;
                }
            }
            if (!found_prev) {
                to_decode.push_back({pid_w, label});
            }
            next.push_back(std::move(badge));
        }
        m_pinnedBadges = std::move(next);
        m_renderer.MarkHitsDirty();

        if (!to_decode.empty()) {
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, items = std::move(to_decode)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* decoded = new std::vector<DecodedExtIcon>();
                for (const auto& [id, name] : items) {
                    if (!alive->load(std::memory_order_acquire)) break;
                    DecodedExtIcon d;
                    d.id = id;
                    if (LoadExtensionIconPbgra(id, name, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_EXT_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            });
        }
    }

    void RebuildQuickLinkIcons() {
        std::vector<std::string> to_fetch;
        std::vector<QuickLinkIconBadge> next;
        next.reserve(m_config.quick_links.size());

        for (const auto& ql : m_config.quick_links) {
            const std::string host = ExtractHost(WideToUtf8(ql.url));
            QuickLinkIconBadge badge;
            badge.host = host;
            bool found_prev = false;
            if (!host.empty()) {
                for (const auto& old_b : m_quickLinkIcons) {
                    if (old_b.host == host && !old_b.icon_bgra.empty()) {
                        badge.icon_w = old_b.icon_w;
                        badge.icon_h = old_b.icon_h;
                        badge.icon_gen = old_b.icon_gen;
                        badge.icon_bgra = old_b.icon_bgra;
                        found_prev = true;
                        break;
                    }
                }
                if (!found_prev && std::find(to_fetch.begin(), to_fetch.end(), host) == to_fetch.end()) {
                    to_fetch.push_back(host);
                }
            }
            next.push_back(std::move(badge));
        }
        m_quickLinkIcons = std::move(next);

        if (!to_fetch.empty() && m_hwnd) {
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, hosts = std::move(to_fetch)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* decoded = new std::vector<DecodedQuickLinkIcon>();
                for (const auto& host : hosts) {
                    if (!alive->load(std::memory_order_acquire)) break;
                    DecodedQuickLinkIcon d;
                    d.host = host;
                    if (LoadQuickLinkFaviconPbgra(host, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_QL_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            });
        }
    }

    void ClearDismissedForExtension(const std::string& ext_id, const std::string& ext_name) {
        if (!ext_id.empty()) m_config.dismissed_extensions.erase("id:" + ToLowerAscii(ext_id));
        if (!ext_name.empty()) m_config.dismissed_extensions.erase("name:" + ToLowerAscii(ext_name));
    }

    double ActiveTabBaselineZoom() const {
        if (!m_tabs) return 1.0;
        const auto* tab = m_tabs->ActiveTab();
        if (!tab || tab->is_internal_page || tab->is_native_start) return 1.0;
        return ClampDefaultZoom(m_config.default_zoom);
    }

    int MeasureEditTextHeight() const {
        const int fallback = static_cast<int>(std::lround(19.0f * m_renderer.Metrics().scale));
        if (!m_hwnd || !m_editFont) return fallback;
        HDC dc = GetDC(m_hwnd);
        if (!dc) return fallback;
        HGDIOBJ old_f = SelectObject(dc, m_editFont);
        TEXTMETRICW tm{};
        const BOOL ok = GetTextMetricsW(dc, &tm);
        SelectObject(dc, old_f);
        ReleaseDC(m_hwnd, dc);
        return ok ? std::max<int>(14, static_cast<int>(tm.tmHeight) + 2) : fallback;
    }

    void FocusUrlEdit() {
        if (m_isFullscreen || !m_urlEdit) return;
        if (!IsWindowVisible(m_urlEdit)) ShowWindow(m_urlEdit, SW_SHOW);
        SetFocus(m_urlEdit);
        SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
        InvalidateAllChrome();
    }

    void SyncUrlEditVisibility() {
        if (!m_urlEdit || m_isFullscreen) return;
        const bool focused = (GetFocus() == m_urlEdit);
        const bool is_start = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_native_start);
        const bool want_show = focused || is_start;
        if (want_show && !IsWindowVisible(m_urlEdit)) {
            ShowWindow(m_urlEdit, SW_SHOW);
        } else if (!want_show && IsWindowVisible(m_urlEdit)) {
            ShowWindow(m_urlEdit, SW_HIDE);
        }
    }

    bool ShowZoomPill() const {
        return m_tabs && ShouldShowZoomPill(m_tabs->ActiveZoomFactor(), ActiveTabBaselineZoom());
    }

    ChromeRenderState BuildRenderState() const {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ChromeRenderState st;
        st.width = std::max<int>(320, rc.right - rc.left);
        st.height = std::max<int>(200, rc.bottom - rc.top);
        st.is_fullscreen = m_isFullscreen;
        st.show_bookmarks_bar = m_config.show_bookmarks_bar;
        st.bookmarks = &m_config.bookmarks;
        st.has_update_banner = HasUpdateBanner();
        st.update_in_progress = m_updateInProgress;
        st.update_percent = m_updatePercent;
        st.update_anim_percent = m_updateAnimPercent;
        if (m_cachedUpdateTagSrc != m_lastUpdate.latest_tag) {
            m_cachedUpdateTagSrc = m_lastUpdate.latest_tag;
            m_cachedUpdateTagW = Utf8ToWide(m_cachedUpdateTagSrc);
        }
        st.update_tag = m_cachedUpdateTagW;
        st.update_stage_text = m_updateStageText;
        st.update_error_text = m_updateErrorText;
        st.has_perm_banner = HasPermissionBanner();
        if (const auto* perm = m_tabs ? m_tabs->ActivePermissionPrompt() : nullptr) {
            st.perm_prompt_text = perm->display_label;
        }
        st.has_prompt_bar = HasExtensionPromptBar();
        st.pinned_extensions = &m_pinnedBadges;
        st.update_available = m_lastUpdate.update_available;
        st.active_bookmarked = (m_tabs && m_tabs->IsActiveTabBookmarked());
        st.show_zoom_pill = ShowZoomPill();
        st.url_focused = (m_urlEdit && GetFocus() == m_urlEdit);
        st.active_zoom = m_tabs ? m_tabs->ActiveZoomFactor() : 1.0;
        st.tab_scroll_x = m_tabScrollX;
        st.is_dragging_tab = m_isDraggingTab;
        st.drag_tab_index = m_dragTabIndex;
        st.drag_tab_x = m_isDraggingTab ? (m_dragPointerX - m_dragGrabOffsetX) : -1.0f;
        st.drag_tab_y = m_isDraggingTab ? (m_dragPointerY - m_dragGrabOffsetY) : -1.0f;
        st.vert_tab_scroll_y = m_vertTabScrollY;
        st.nav_progress = m_navAnim.progress;
        st.nav_progress_alpha = m_navAnim.alpha;
        st.nav_progress_shimmer = m_navAnim.shimmer;
        st.active_ext_popup_id = m_tabs ? m_tabs->ActiveExtensionPopupId() : L"";
        st.app_menu_open = m_appMenu.IsVisible();
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
            if (m_cachedSecUrlW != tab->url) {
                m_cachedSecUrlW = tab->url;
                m_cachedSecKind = ClassifyUrlSecurity(WideToUtf8(tab->url));
            }
            st.url_security = m_cachedSecKind;
        }
        st.shield_enabled = !m_tabs || m_tabs->IsActiveSiteShieldEnabled();
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && !tab->is_internal_page && !tab->is_native_start) {
            if (m_cachedPermUrlW != tab->url || m_cachedPermCount != m_config.site_permissions.size()) {
                m_cachedPermUrlW = tab->url;
                m_cachedPermCount = m_config.site_permissions.size();
                m_cachedSiteHasPerms = HasSavedPermissionsForHost(ExtractHost(WideToUtf8(tab->url)), m_config.site_permissions);
            }
            st.active_site_has_permissions = m_cachedSiteHasPerms;
        }
        st.blocked_count = m_tabs ? m_tabs->ActiveTabBlockedCount() : 0;
        st.has_split_view = (m_tabs && m_tabs->HasSplitView());
        st.split_divider_x = m_tabs ? m_tabs->SplitDividerX() : 0;
        st.show_native_start = (m_tabs && m_tabs->IsActiveTabNativeStart() && !st.has_split_view);
        if (m_cachedSearchEngineId != m_config.search_engine) {
            m_cachedSearchEngineId = m_config.search_engine;
            m_cachedSearchEngineNameW = Utf8ToWide(std::string(GetSearchEngineName(m_cachedSearchEngineId)));
        }
        st.search_engine_name = m_cachedSearchEngineNameW;
        st.quick_links = &m_config.quick_links;
        st.quick_link_icons = &m_quickLinkIcons;
        st.hover_url = m_hoverPreviewUrl;
        st.hover = m_hover;
        st.pressed_kind = m_pressedKind;
        st.pressed_index = m_pressedIndex;
        st.active_url_text = (m_tabs && m_tabs->ActiveTab() && !m_tabs->ActiveTab()->is_native_start) ? m_tabs->ActiveTab()->url : L"";
        st.tabs = m_tabs.get();
        st.detected_extensions = &m_detectedExtensions;
        return st;
    }

    void ToggleVerticalTabs() {
        m_config.vertical_tabs_enabled = !m_config.vertical_tabs_enabled;
        if (!m_config.vertical_tabs_enabled) ClearVertTabFilter();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
    }

    void ToggleSidebarCollapsed() {
        m_config.sidebar_collapsed = !m_config.sidebar_collapsed;
        if (m_config.sidebar_collapsed) ClearVertTabFilter();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
    }

    void ClearVertTabFilter() {
        m_vertTabFilter.clear();
        if (m_vertFilterEdit) SetWindowTextW(m_vertFilterEdit, L"");
    }

    void ActivateFirstFilteredTab() {
        if (!m_tabs) return;
        const std::string q = WideToUtf8(m_vertTabFilter);
        for (int i = 0; i < static_cast<int>(m_tabs->Tabs().size()); ++i) {
            const auto& tab = m_tabs->Tabs()[static_cast<size_t>(i)];
            if (tab && MatchesTabFilter(WideToUtf8(tab->title), WideToUtf8(tab->url), q)) {
                m_tabs->ActivateTab(i);
                SetFocus(m_hwnd);
                return;
            }
        }
    }

    void ShowToast(const std::wstring& message) {
        if (!m_hwnd || message.empty()) return;
        const float s = m_renderer.Metrics().scale;
        const int bot_h = 0;
        const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;
        m_toast.Show(m_hInst, m_hwnd, s, acc_rgb, message, bot_h + static_cast<int>(std::lround(16.0f * s)));
    }

    void ApplyAccentColor() {
        const auto pal = GetAccentPalette(m_config.accent_color);
        m_renderer.SetAccentRgb(pal.rgb);
        m_autoPopup.SetAccentRgb(pal.rgb);
    }

    void ScheduleConfigSave() {
        m_configDirty = true;
        m_autoPoolDirty = true;
        if (m_hwnd) {
            SetTimer(m_hwnd, kConfigSaveTimerId, 500, nullptr);
        }
    }

    void FlushConfigSave(bool sync = false) {
        if (m_hwnd) KillTimer(m_hwnd, kConfigSaveTimerId);
        if (m_configDirty) {
            m_configDirty = false;
            if (sync) {
                SaveConfig(m_config);
            } else {
                AppConfig snap = m_config;
                GlobalConfigWorker().Enqueue([snap = std::move(snap)]() {
                    SaveConfig(snap);
                });
            }
        }
    }

    void LaunchNewWindow(const std::wstring& initial_url = L"", bool initial_private = false,
                         std::unique_ptr<BrowserTab> adopted_tab = nullptr, const POINT* spawn_pt = nullptr) {
        OpenInProcessWindow(m_hInst, initial_url, true, initial_private, std::move(adopted_tab), spawn_pt);
    }

    void ShowAppMenuAt(const D2D1_RECT_F& btn_rect) {
        if (m_appMenu.IsVisible()) {
            m_appMenu.Hide();
            InvalidateAllChrome();
            return;
        }
        if (m_appMenu.WasHiddenRecently(260)) {
            return;
        }
        POINT pt{static_cast<LONG>(btn_rect.right), static_cast<LONG>(btn_rect.bottom + 4.0f)};
        ClientToScreen(m_hwnd, &pt);

        AppMenuState st;
        st.bookmarks_bar_visible = m_config.show_bookmarks_bar;
        st.update_available = m_lastUpdate.update_available;
        st.split_view_active = (m_tabs && m_tabs->HasSplitView());
        st.combined_ram_bytes = QueryCombinedJobRamBytes();
        st.zoom_percent = static_cast<int>(std::lround((m_tabs ? m_tabs->ActiveZoomFactor() : 1.0) * 100.0));
        st.default_zoom_percent = static_cast<int>(std::lround(ActiveTabBaselineZoom() * 100.0));
        st.dpi_scale = m_renderer.Metrics().scale;
        st.accent_rgb = GetAccentPalette(m_config.accent_color).rgb;

        m_appMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, st, [this](AppMenuCommand cmd) {
            HandleAppMenuCommand(cmd);
        });
        InvalidateAllChrome();
    }

    void HandleAppMenuCommand(AppMenuCommand cmd) {
        if (!m_tabs) return;
        switch (cmd) {
            case AppMenuCommand::NewTab:
                m_tabs->CreateTab(m_config.home_url, true, false);
                if (!m_isFullscreen && m_urlEdit) {
                    SetFocus(m_urlEdit);
                    SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
                }
                break;
            case AppMenuCommand::NewWindow:
                LaunchNewWindow();
                break;
            case AppMenuCommand::NewPrivateTab:
                m_tabs->CreateTab(m_config.home_url, true, true);
                break;
            case AppMenuCommand::ReopenClosedTab:
                m_tabs->ReopenClosedTab();
                break;
            case AppMenuCommand::ToggleBookmarksBarOn:
                m_config.show_bookmarks_bar = true;
                ScheduleConfigSave();
                LayoutControls();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::ToggleBookmarksBarOff:
                m_config.show_bookmarks_bar = false;
                ScheduleConfigSave();
                LayoutControls();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::History:
                m_tabs->OpenOrFocusInternalTab(kHistoryUrlW);
                break;
            case AppMenuCommand::Bookmarks:
                m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW);
                break;
            case AppMenuCommand::Downloads:
                m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
                break;
            case AppMenuCommand::Extensions:
                RefreshExtensionsAndMaybeDetect(false);
                m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                break;
            case AppMenuCommand::ClearBrowsingData:
                m_tabs->ClearBrowsingDataNow([this](bool ok) {
                    m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history."
                                        : L"Could not clear browsing data.";
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                });
                break;
            case AppMenuCommand::ZoomOut:
                m_tabs->AdjustZoom(-0.10);
                LayoutControls();
                break;
            case AppMenuCommand::ZoomReset:
                m_tabs->ResetZoom();
                LayoutControls();
                break;
            case AppMenuCommand::ZoomIn:
                m_tabs->AdjustZoom(0.10);
                LayoutControls();
                break;
            case AppMenuCommand::ToggleFullscreen:
                SetFullscreenMode(!m_isFullscreen);
                break;
            case AppMenuCommand::Print:
                m_tabs->ShowPrintDialog();
                break;
            case AppMenuCommand::ToggleVerticalTabs:
                ToggleVerticalTabs();
                break;
            case AppMenuCommand::ToggleCompactMode:
                m_config.compact_mode = !m_config.compact_mode;
                m_sounds.Play(UiSoundKind::Click);
                ScheduleConfigSave();
                StartTabAnimTimer();
                LayoutControls();
                InvalidateAllChrome();
                ShowToast(m_config.compact_mode ? L"Compact mode enabled." : L"Standard density restored.");
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::SplitView:
                m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
                LayoutControls();
                InvalidateAllChrome();
                break;
            case AppMenuCommand::CheckDependencies:
                m_runtimeReport = ScanPcRuntimeDependencies();
                if (m_runtimeReport.all_ok) {
                    m_bannerNotice = L"PC Runtime Check passed: all required files (WebView2 Evergreen, VC++ x64, Direct2D) are installed.";
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                } else {
                    std::wstring msg;
                    PromptAndInstallMissingRuntimes(m_runtimeReport, m_hwnd, msg);
                    m_runtimeReport = ScanPcRuntimeDependencies();
                    m_bannerNotice = msg;
                }
                m_tabs->PushSnapshotToInternalTabs();
                break;
            case AppMenuCommand::CheckUpdates:
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                StartUpdateCheckAsync(true);
                break;
            case AppMenuCommand::Settings:
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                break;
            case AppMenuCommand::Exit:
                PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                break;
            default:
                break;
        }
    }

    void HideAddQuickLinkPopup() {
        if (m_qlAddWnd && IsWindowVisible(m_qlAddWnd)) {
            ShowWindow(m_qlAddWnd, SW_HIDE);
        }
    }

    void ShowAddQuickLinkPopup() {
        const float s = m_renderer.Metrics().scale;
        const int pw = static_cast<int>(std::lround(388.0f * s));
        const int ph = static_cast<int>(std::lround(238.0f * s));
        if (!m_qlAddWnd) {
            m_qlAddWnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                L"BrowseBaiQuickLinkAdd", L"Add Start Page Shortcut",
                WS_POPUP,
                0, 0, pw, ph,
                m_hwnd, nullptr, m_hInst, this);
            if (!m_qlAddWnd) return;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(m_qlAddWnd, 20, &dark, sizeof(dark));
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_qlAddWnd, 33, &corner, sizeof(corner));

            m_qlTitleEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(26 * s), static_cast<int>(84 * s), pw - static_cast<int>(52 * s), static_cast<int>(22 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlTitleEditId)), m_hInst, nullptr);
            SendMessageW(m_qlTitleEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlTitleEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. YouTube"));
            SetWindowLongPtrW(m_qlTitleEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origQlEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_qlTitleEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc)));

            m_qlUrlEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(26 * s), static_cast<int>(142 * s), pw - static_cast<int>(52 * s), static_cast<int>(22 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlUrlEditId)), m_hInst, nullptr);
            SendMessageW(m_qlUrlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlUrlEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. https://youtube.com"));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc));

            HWND cancel_btn = CreateWindowExW(
                0, L"BUTTON", L"Cancel",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                pw - static_cast<int>(226 * s), static_cast<int>(188 * s), static_cast<int>(88 * s), static_cast<int>(32 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlCancelBtnId)), m_hInst, nullptr);
            SendMessageW(cancel_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);

            HWND save_btn = CreateWindowExW(
                0, L"BUTTON", L"Save Shortcut",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                pw - static_cast<int>(130 * s), static_cast<int>(188 * s), static_cast<int>(112 * s), static_cast<int>(32 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlSaveBtnId)), m_hInst, nullptr);
            SendMessageW(save_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        }
        RECT rc{};
        GetWindowRect(m_hwnd, &rc);
        const int x = rc.left + std::max<int>(12, ((rc.right - rc.left) - pw) / 2);
        const int y = rc.top + std::max<int>(90, ((rc.bottom - rc.top) - ph) / 2);
        if (!m_renamingGroupName.empty()) {
            SetWindowTextW(m_qlTitleEdit, m_renamingGroupName.c_str());
            SetWindowTextW(m_qlUrlEdit, L"");
            ShowWindow(m_qlUrlEdit, SW_HIDE);
        } else {
            ShowWindow(m_qlUrlEdit, SW_SHOW);
            if (m_editingBookmarkIndex >= 0 && m_editingBookmarkIndex < static_cast<int>(m_config.bookmarks.size())) {
                SetWindowTextW(m_qlTitleEdit, m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)].title.c_str());
                SetWindowTextW(m_qlUrlEdit, m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)].url.c_str());
            } else if (m_editingQuickLinkIndex >= 0 && m_editingQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
                SetWindowTextW(m_qlTitleEdit, m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)].title.c_str());
                SetWindowTextW(m_qlUrlEdit, m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)].url.c_str());
            } else {
                SetWindowTextW(m_qlTitleEdit, L"");
                SetWindowTextW(m_qlUrlEdit, L"");
            }
        }
        SetWindowPos(m_qlAddWnd, HWND_TOPMOST, x, y, pw, ph, SWP_SHOWWINDOW);
        InvalidateRect(m_qlAddWnd, nullptr, TRUE);
        SetForegroundWindow(m_qlAddWnd);
        SetFocus(m_qlTitleEdit);
    }

    void SaveQuickLinkFromPopup() {
        if (!m_qlTitleEdit || !m_qlUrlEdit) return;
        wchar_t tbuf[256]{}, ubuf[512]{};
        GetWindowTextW(m_qlTitleEdit, tbuf, 256);
        GetWindowTextW(m_qlUrlEdit, ubuf, 512);
        if (!m_renamingGroupName.empty()) {
            const std::string norm = NormalizeTabGroupName(WideToUtf8(tbuf));
            if (!norm.empty() && m_tabs) {
                m_tabs->RenameTabGroup(m_renamingGroupName, Utf8ToWide(norm));
                ShowToast(L"Renamed tab group.");
            }
            m_renamingGroupName.clear();
            HideAddQuickLinkPopup();
            m_renderer.MarkHitsDirty();
            InvalidateAllChrome();
            return;
        }
        const std::string raw_url = WideToUtf8(ubuf);
        if (raw_url.empty()) {
            HideAddQuickLinkPopup();
            return;
        }
        const std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
        const std::wstring title = tbuf[0] ? std::wstring(tbuf) : Utf8ToWide(url);
        if (m_editingBookmarkIndex >= 0 && m_editingBookmarkIndex < static_cast<int>(m_config.bookmarks.size())) {
            m_config.bookmarks[static_cast<size_t>(m_editingBookmarkIndex)] = {title, Utf8ToWide(url)};
            m_editingBookmarkIndex = -1;
        m_editingQuickLinkIndex = -1;
        m_renamingGroupName.clear();
            ScheduleConfigSave();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            ShowToast(L"Bookmark updated.");
        } else if (m_editingQuickLinkIndex >= 0 && m_editingQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
            m_config.quick_links[static_cast<size_t>(m_editingQuickLinkIndex)] = {title, Utf8ToWide(url)};
            m_editingQuickLinkIndex = -1;
            m_config.quick_links_customized = true;
            ScheduleConfigSave();
            RebuildQuickLinkIcons();
            ShowToast(L"Quick link updated.");
        } else {
            m_config.quick_links.push_back({title, Utf8ToWide(url)});
            m_config.quick_links_customized = true;
            ScheduleConfigSave();
            RebuildQuickLinkIcons();
        }
        HideAddQuickLinkPopup();
        m_renderer.MarkHitsDirty();
        InvalidateAllChrome();
    }

    void UpdateLoadingTimer() {
        const bool loading = (!m_isMinimized && m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
        const bool finishing = (!m_isMinimized && (m_navAnim.progress > 0.0f || m_navAnim.alpha > 0.0f));
        if ((loading || finishing) && !m_loadTimerActive && m_hwnd) {
            m_lastLoadAnimSec = QueryNowSec();
            SetTimer(m_hwnd, kLoadAnimTimerId, 16, nullptr);
            m_loadTimerActive = true;
        } else if (!loading && !finishing && m_loadTimerActive && m_hwnd) {
            KillTimer(m_hwnd, kLoadAnimTimerId);
            m_loadTimerActive = false;
            m_navAnim = {};
        }
    }

    void UpdateAutoRefreshTimer() {
        if (!m_hwnd) return;
        const bool need = (m_tabs && m_tabs->HasAutoRefreshTabs());
        if (need && !m_autoRefreshTimerActive) {
            m_autoRefreshTimerActive = true;
            SetTimer(m_hwnd, kAutoRefreshTimerId, 1000, nullptr);
        } else if (!need && m_autoRefreshTimerActive) {
            m_autoRefreshTimerActive = false;
            KillTimer(m_hwnd, kAutoRefreshTimerId);
        }
    }

    void CreateChildControls() {
        m_editBgBrush = CreateSolidBrush(RGB(34, 48, 71));
        m_filterBgBrush = CreateSolidBrush(RGB(30, 41, 59));
        m_hoverBgBrush = CreateSolidBrush(RGB(20, 26, 36));
        RecreateEditFonts();

        m_urlEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            180, 49, 600, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));

        m_vertFilterEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            0, 0, 160, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kVertFilterEditId)), m_hInst, nullptr);
        SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_vertFilterEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origVertFilterProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_vertFilterEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(VertFilterEditProc)));

        // Floating autocomplete dropdown popup above WebView2

    }

    void RecreateEditFonts() {
        if (m_editFont) DeleteObject(m_editFont);
        const int font_h = -static_cast<int>(std::lround(15.0f * m_renderer.Metrics().scale));
        m_editFont = CreateFontW(font_h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (m_qlTitleFont) DeleteObject(m_qlTitleFont);
        if (m_qlLabelFont) DeleteObject(m_qlLabelFont);
        const float s = m_renderer.Metrics().scale;
        m_qlTitleFont = CreateFontW(-static_cast<int>(std::lround(16.0f * s)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        m_qlLabelFont = CreateFontW(-static_cast<int>(std::lround(12.5f * s)), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (!m_qlBgBrush) m_qlBgBrush = CreateSolidBrush(RGB(22, 30, 44));
        if (!m_qlFieldBrush) m_qlFieldBrush = CreateSolidBrush(RGB(35, 47, 68));
        if (!m_qlBorderPen) m_qlBorderPen = CreatePen(PS_SOLID, 1, RGB(58, 76, 104));
        if (m_urlEdit) SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        if (m_vertFilterEdit) SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    }

    void CreateTooltipControl() {
        m_tooltip = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            m_hwnd, nullptr, m_hInst, nullptr);
        if (!m_tooltip) return;
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(m_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        SendMessageW(m_tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 450);
    }

    void UpdateTooltipText(const wchar_t* text) {
        if (!m_tooltip) return;
        if (m_lastTooltip == (text ? text : L"")) return;
        m_lastTooltip = text ? text : L"";
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = m_lastTooltip.data();
        SendMessageW(m_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    void CreateHoverPreviewWindow() {
        m_hoverPreview = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
            L"BrowseBaiHoverPreview", L"",
            WS_POPUP,
            0, 0, 10, 10,
            m_hwnd, nullptr, m_hInst, this);
        if (m_hoverPreview) {
            SetLayeredWindowAttributes(m_hoverPreview, 0, 238, LWA_ALPHA);
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_hoverPreview, 33, &corner, sizeof(corner));
        }
    }

    void UpdateHoverPreview(const std::wstring& status_url) {
        m_hoverPreviewUrl = status_url;
        if (!m_hoverPreview) return;
        if (status_url.empty() || m_isFullscreen || !IsWindowVisible(m_hwnd)) {
            ShowWindow(m_hoverPreview, SW_HIDE);
            return;
        }
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const float s = m_renderer.Metrics().scale;
        const int bot_h = 0;
        const int pill_h = static_cast<int>(std::lround(24.0f * s));
        const int max_w = std::min<int>(static_cast<int>(std::lround(520.0f * s)), (rc.right - rc.left) - 24);
        const int est_w = std::clamp(static_cast<int>(status_url.size() * 7.2f * s) + 20, 80, std::max<int>(80, max_w));

        POINT pt{8, rc.bottom - bot_h - pill_h - 6};
        ClientToScreen(m_hwnd, &pt);
        SetWindowPos(m_hoverPreview, HWND_TOP, pt.x, pt.y, est_w, pill_h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(m_hoverPreview, nullptr, TRUE);
    }

    void HideAutocomplete() {
        m_autoPopup.Hide();
        m_autoItems.clear();
    }

    void RenderAutocompleteList() {
        if (!m_urlEdit) return;
        if (m_autoItems.empty()) {
            HideAutocomplete();
            return;
        }

        std::vector<AutocompletePopupRow> rows;
        rows.reserve(m_autoItems.size());
        for (const auto& item : m_autoItems) {
            AutocompletePopupRow r;
            r.open_tab_index = item.open_tab_index;
            r.kind = (item.open_tab_index >= 0) ? "opentab" : ClassifyAutocompleteKind(item.is_bookmark, item.url);
            r.title = Utf8ToWide(item.title.empty() ? item.url : item.title);
            r.url = Utf8ToWide(item.url);
            rows.push_back(std::move(r));
        }

        RECT edit_rc{};
        GetWindowRect(m_urlEdit, &edit_rc);
        const float s = m_renderer.Metrics().scale;
        const int left_x = edit_rc.left - static_cast<int>(20.0f * s);
        const int top_y = edit_rc.bottom + static_cast<int>(6.0f * s);
        const int width = (edit_rc.right - edit_rc.left) + static_cast<int>(30.0f * s);
        const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;

        m_autoPopup.Show(m_hInst, m_hwnd, left_x, top_y, width, s, acc_rgb, std::move(rows),
                         [this](int idx) { AcceptAutocompleteAt(idx); });
    }

    void UpdateAutocomplete() {
        if (!m_urlEdit || GetFocus() != m_urlEdit || m_suppressAutoChange) {
            return;
        }
        wchar_t buf[512]{};
        GetWindowTextW(m_urlEdit, buf, 512);
        const std::string query = Trim(WideToUtf8(buf));

        if (query.empty()) {
            ++m_suggestGen;
            KillTimer(m_hwnd, kSuggestTimerId);
            m_autoItems.clear();
            HideAutocomplete();
            return;
        }

        if (m_autoPoolDirty ||
            m_autoPoolQlCount != m_config.quick_links.size() ||
            m_autoPoolBmCount != m_config.bookmarks.size() ||
            m_autoPoolHistCount != m_config.history.size()) {
            m_autoPoolCache.clear();
            m_autoPoolCache.reserve(m_config.quick_links.size() + m_config.bookmarks.size() + m_config.history.size());
            for (const auto& ql : m_config.quick_links) {
                m_autoPoolCache.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url), true});
            }
            for (const auto& bm : m_config.bookmarks) {
                m_autoPoolCache.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url), true});
            }
            for (auto it = m_config.history.rbegin(); it != m_config.history.rend(); ++it) {
                m_autoPoolCache.push_back({WideToUtf8(it->title), WideToUtf8(it->url), false});
            }
            m_autoPoolQlCount = m_config.quick_links.size();
            m_autoPoolBmCount = m_config.bookmarks.size();
            m_autoPoolHistCount = m_config.history.size();
            m_autoPoolDirty = false;
        }
        const auto& pool = m_autoPoolCache;

        m_autoItems.clear();
        if (m_tabs) {
            const int active_i = m_tabs->ActiveIndex();
            for (int ti = 0; ti < static_cast<int>(m_tabs->Tabs().size()) && m_autoItems.size() < 2; ++ti) {
                if (ti == active_i) continue;
                const auto& t = m_tabs->Tabs()[static_cast<size_t>(ti)];
                if (!t || t->is_native_start) continue;
                const std::string tu8 = WideToUtf8(t->title);
                const std::string uu8 = WideToUtf8(t->url);
                if (MatchesTabFilter(tu8, uu8, query)) {
                    m_autoItems.push_back({tu8, uu8, false, ti});
                }
            }
        }
        for (auto& cand : FilterAutocompleteSuggestions(query, pool, 4)) {
            if (m_autoItems.size() < 6) m_autoItems.push_back(std::move(cand));
        }

        std::unordered_set<std::string> seen_urls;
        for (const auto& it : m_autoItems) {
            seen_urls.insert(ToLowerAscii(it.url));
        }
        for (const auto& site : MatchTopSites(query, 4)) {
            const std::string ul = ToLowerAscii(site.url);
            if (!seen_urls.contains(ul) && m_autoItems.size() < 6) {
                seen_urls.insert(ul);
                m_autoItems.push_back(site);
            }
        }

        if (!m_urlSuppressInline && m_urlEdit) {
            DWORD sel_s = 0, sel_e = 0;
            SendMessageW(m_urlEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_s), reinterpret_cast<LPARAM>(&sel_e));
            const int cur_len = GetWindowTextLengthW(m_urlEdit);
            const std::string raw_typed = WideToUtf8(buf);
            if (sel_s == sel_e && static_cast<int>(sel_e) == cur_len) {
                const std::string inline_full = FindInlineAutocompleteUrl(raw_typed, m_autoItems);
                if (!inline_full.empty()) {
                    const std::wstring full_w = Utf8ToWide(inline_full);
                    if (full_w.size() > static_cast<size_t>(cur_len)) {
                        m_suppressAutoChange = true;
                        SetWindowTextW(m_urlEdit, full_w.c_str());
                        SendMessageW(m_urlEdit, EM_SETSEL, static_cast<WPARAM>(cur_len), static_cast<LPARAM>(full_w.size()));
                        m_suppressAutoChange = false;
                    }
                }
            }
        }
        m_urlSuppressInline = false;

        RenderAutocompleteList();

        const std::string ql = ToLowerAscii(query);
        const bool is_explicit_url = ql.starts_with("http://") || ql.starts_with("https://") ||
                                     ql.starts_with("browsebai://") || ql.starts_with("file://");
        ++m_suggestGen;
        if (!is_explicit_url && query.size() >= 2 && m_hwnd) {
            m_pendingSuggestQuery = query;
            SetTimer(m_hwnd, kSuggestTimerId, 260, nullptr);
        } else if (m_hwnd) {
            KillTimer(m_hwnd, kSuggestTimerId);
        }
    }

    bool AcceptAutocompleteAt(int sel) {
        if (sel < 0 || static_cast<size_t>(sel) >= m_autoItems.size()) return false;
        const int open_idx = m_autoItems[static_cast<size_t>(sel)].open_tab_index;
        const std::wstring url = Utf8ToWide(m_autoItems[static_cast<size_t>(sel)].url);
        HideAutocomplete();
        m_sounds.Play(UiSoundKind::Click);
        if (m_tabs) {
            if (open_idx >= 0 && open_idx < static_cast<int>(m_tabs->Tabs().size())) {
                m_tabs->ActivateTab(open_idx);
            } else {
                m_tabs->NavigateActive(url);
            }
        }
        SetFocus(m_hwnd);
        return true;
    }

    bool AcceptAutocompleteSelection() {
        if (!m_autoPopup.IsVisible()) return false;
        return AcceptAutocompleteAt(m_autoPopup.SelectedIndex());
    }

    UiPageSnapshot BuildSnapshot() const {
        UiPageSnapshot s;
        s.app_version = kAppVersionUtf8;
        s.search_engine = m_config.search_engine;
        s.custom_search_url = m_config.custom_search_url;
        s.accent_color = m_config.accent_color;
        s.memory_mode = NormalizeMemoryMode(m_config.memory_mode);
        s.start_bg_preset = NormalizeStartBgPreset(m_config.start_bg_preset);
        s.start_wallpaper_path = WideToUtf8(m_config.start_wallpaper_path);
        s.custom_download_dir = WideToUtf8(m_config.custom_download_dir);
        s.runtime_deps = m_runtimeReport.items;
        s.idle_suspend_minutes = m_config.idle_suspend_minutes;
        s.hard_discard_minutes = m_config.hard_discard_minutes;
        s.tracking_prevention_level = m_config.tracking_prevention_level;
        s.prefer_dark_web = m_config.prefer_dark_web;
        s.restore_session = m_config.restore_session;
        s.clear_on_exit = m_config.clear_on_exit;
        s.external_downloader_handoff = m_config.external_downloader_handoff;
        s.idm_min_size_mb = m_config.idm_min_size_mb;
        s.default_zoom = ClampDefaultZoom(m_config.default_zoom);
        for (const auto& [zh, zf] : m_config.zoom_by_host) {
            s.site_zooms.push_back({zh, zf});
        }
        std::sort(s.site_zooms.begin(), s.site_zooms.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        s.idm_extensions = NormalizeIdmExtensions(m_config.idm_extensions);
        s.auto_detect_extensions = m_config.auto_detect_extensions;
        s.show_bookmarks_bar = m_config.show_bookmarks_bar;
        s.ui_sounds_enabled = m_config.ui_sounds_enabled;
        s.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
        s.compact_mode = m_config.compact_mode;
        s.auto_install_updates = m_config.auto_install_updates;
        s.ad_shield_enabled = m_config.ad_shield_enabled;
        s.strip_tracking_params = m_config.strip_tracking_params;
        s.open_tabs = m_tabs ? m_tabs->Tabs().size() : 0;
        s.suspended_tabs = m_tabs ? m_tabs->SuspendedTabCount() : 0;
        s.open_windows = GetOpenWindowCount();
        if (m_tabs) {
            const auto& tabs = m_tabs->Tabs();
            const int ai = m_tabs->ActiveIndex();
            s.task_tabs.reserve(tabs.size());
            for (int ti = 0; ti < static_cast<int>(tabs.size()); ++ti) {
                const auto& t = tabs[static_cast<size_t>(ti)];
                if (!t) continue;
                UiTaskTabEntry te;
                te.tab_index = ti;
                te.tab_id = t->id;
                te.title = WideToUtf8(t->title.empty() ? L"New Tab" : t->title);
                te.host = (!t->is_internal_page && !t->is_native_start)
                    ? (!t->cached_page_host.empty() ? t->cached_page_host : ExtractHost(WideToUtf8(t->url)))
                    : std::string{};
                te.active = (ti == ai);
                te.is_protected = m_tabs->IsTabProtectedFromSleep(t.get());
                te.suspended = t->is_suspended;
                te.discarded = t->is_discarded;
                te.is_private = t->is_private;
                te.audible = t->is_playing_audio;
                s.task_tabs.push_back(std::move(te));
            }
            const auto* active_t = m_tabs->ActiveTab();
            if (active_t && active_t->url == kTasksUrlW) {
                s.processes = m_tabs->CollectProcessList();
            }
        }

        for (const auto& ql : m_config.quick_links) {
            s.quick_links.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url)});
        }
        for (const auto& bm : m_config.bookmarks) {
            s.bookmarks.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url)});
        }
        for (const auto& h : m_config.history) {
            s.history.push_back({WideToUtf8(h.title), WideToUtf8(h.url)});
        }
        for (const auto& e : m_cachedExtensions) {
            const std::string eid = WideToUtf8(e.id);
            const bool is_pinned = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid) != m_config.pinned_extensions.end();
            s.extensions.push_back({eid, WideToUtf8(e.name), e.enabled, is_pinned});
        }
        for (const auto& d : m_detectedExtensions) {
            s.detected_extensions.push_back({d.key, d.name, d.source, WideToUtf8(d.folder_path.wstring())});
        }
        if (m_tabs) {
            for (const auto& d : m_tabs->Downloads()) {
                std::string st = "in_progress";
                if (d->status == DownloadStatus::Paused) st = "paused";
                else if (d->status == DownloadStatus::Completed) st = "completed";
                else if (d->status == DownloadStatus::Interrupted) st = "interrupted";
                else if (d->status == DownloadStatus::HandedOff) st = "handed_off";
                s.downloads.push_back({d->id, WideToUtf8(d->filename), WideToUtf8(d->url),
                                       d->bytes_received, d->total_bytes, st, d->speed_bps, d->eta_seconds});
            }
        }
        if (m_tabs) {
            for (int ti = 0; ti < static_cast<int>(m_tabs->Tabs().size()); ++ti) {
                const auto& t = m_tabs->Tabs()[static_cast<size_t>(ti)];
                if (!t) continue;
            }
        }
        s.update_status = m_updateInProgress ? WideToUtf8(m_updateStageText) : WideToUtf8(m_lastUpdate.message);
        s.update_available = m_lastUpdate.update_available;
        s.update_in_progress = m_updateInProgress;
        s.update_percent = m_updatePercent;
        for (const auto& [pkey, allow] : m_config.site_permissions) {
            const size_t bar = pkey.find('|');
            std::string host = (bar == std::string::npos) ? pkey : pkey.substr(0, bar);
            std::string kind = (bar == std::string::npos) ? "" : std::string(PermissionKindDisplayName(pkey.substr(bar + 1)));
            s.permissions.push_back({pkey, host, kind, allow});
        }
        s.latest_tag = m_lastUpdate.latest_tag;
        s.banner_notice = WideToUtf8(m_bannerNotice);
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
            s.active_bookmarked = m_tabs->IsActiveTabBookmarked();
            s.active_bookmarkable = (!tab->is_internal_page && !tab->is_native_start && !tab->url.empty());
            s.active_title = WideToUtf8(tab->title);
            s.active_url = WideToUtf8(tab->url);
            s.active_host = ExtractHost(s.active_url);
            s.active_site_shield_enabled = m_tabs->IsActiveSiteShieldEnabled();
        s.active_site_dark_mode = m_tabs->IsActiveSiteDarkModeEnabled();
        s.active_blocked_domains = m_tabs->ActiveTabBlockedDomains();
            s.active_blocked_count = m_tabs->ActiveTabBlockedCount();
        }
        if (m_tabs) {
            for (int i = 0; i < static_cast<int>(m_tabs->Tabs().size()); ++i) {
                const auto& t = m_tabs->Tabs()[i];
                if (t && (t->is_playing_audio || t->is_muted)) {
                    s.media_tabs.push_back({i, WideToUtf8(t->title), WideToUtf8(t->url), t->is_playing_audio, t->is_muted});
                }
            }
        }
        s.shield_whitelist.assign(m_config.shield_whitelist.begin(), m_config.shield_whitelist.end());
        std::sort(s.shield_whitelist.begin(), s.shield_whitelist.end());
        s.custom_ad_domains.assign(m_config.custom_ad_domains.begin(), m_config.custom_ad_domains.end());
        s.never_sleep_sites.assign(m_config.never_sleep_sites.begin(), m_config.never_sleep_sites.end());
        std::sort(s.never_sleep_sites.begin(), s.never_sleep_sites.end());
        std::sort(s.custom_ad_domains.begin(), s.custom_ad_domains.end());
        return s;
    }

    void RefreshExtensionsAndMaybeDetect(bool run_detector) {
        if (!m_tabs) return;
        m_tabs->GetInstalledExtensions([this, run_detector](std::vector<ExtensionInfo> exts) {
            m_cachedExtensions = std::move(exts);
            SyncNativeMessagingHostsToEdge();

            // Sync any currently-loaded or pinned BrowseBai-staged extensions into saved_extension_folders
            {
                std::error_code ec;
                const auto bb_ext_root = GetAppDataDir() / L"Extensions";
                const std::string root_l = ToLowerAscii(WideToUtf8(bb_ext_root.wstring()));
                for (const auto& e : m_cachedExtensions) {
                    const auto dir = LocateExtensionManifestDir(e.id, e.name);
                    if (!dir.empty() && ToLowerAscii(WideToUtf8(dir.wstring())).starts_with(root_l)) {
                        RememberSavedExtensionFolder(dir);
                    }
                }
                for (const auto& pid : m_config.pinned_extensions) {
                    const auto cand = bb_ext_root / Utf8ToWide(pid);
                    if (std::filesystem::exists(cand / L"manifest.json", ec)) {
                        RememberSavedExtensionFolder(cand);
                    }
                }
            }

            // Auto-restore any user-enabled extensions that WebView2 dropped between sessions
            if (!m_savedExtsRestored && !m_config.saved_extension_folders.empty() && m_tabs) {
                m_savedExtsRestored = true;
                std::vector<ExtensionIdentity> installed_ids;
                installed_ids.reserve(m_cachedExtensions.size());
                for (const auto& e : m_cachedExtensions) {
                    installed_ids.push_back({WideToUtf8(e.id), WideToUtf8(e.name), false});
                }
                std::vector<SavedExtEntry> saved_entries;
                std::error_code ec;
                for (const auto& f : m_config.saved_extension_folders) {
                    const std::filesystem::path p(f);
                    if (!std::filesystem::exists(p, ec)) continue;
                    const auto meta = ResolveFolderExtensionMeta(p);
                    if (!meta.found) continue;
                    const std::string folder_name = WideToUtf8(p.filename().wstring());
                    const std::string guess_id = IsValidExtensionId(folder_name) ? folder_name : "";
                    saved_entries.push_back({WideToUtf8(f), guess_id, WideToUtf8(meta.display_name)});
                }
                const auto missing_folders = FindMissingSavedExtensionFolders(saved_entries, installed_ids);
                if (!missing_folders.empty()) {
                    m_savedExtsRestoring += static_cast<int>(missing_folders.size());
                    auto any_ok = std::make_shared<bool>(false);
                    for (const auto& mf : missing_folders) {
                        m_tabs->InstallExtensionFromFolder(std::filesystem::path(Utf8ToWide(mf)),
                            [this, run_detector, any_ok](bool ok, const std::wstring&) {
                                if (ok) *any_ok = true;
                                if (m_savedExtsRestoring > 0) --m_savedExtsRestoring;
                                if (m_savedExtsRestoring == 0) {
                                    if (*any_ok) m_extensionsWokenOnStartup = true;
                                    RefreshExtensionsAndMaybeDetect(run_detector);
                                    if (m_tabs) {
                                        m_tabs->MarkExtensionsStartupComplete();
                                        if (*any_ok) m_tabs->ForceReloadWebTabs();
                                    }
                                }
                            });
                    }
                    return;
                }
            }

            // Mark extension startup ready immediately for instant popup opens;
            // OpenExtensionPopup() soft-reloads a specific extension on demand only if navigation fails.
            m_extensionsWokenOnStartup = true;
            if (m_tabs) {
                m_tabs->MarkExtensionsStartupComplete();
            }

            DeduplicateInstalledExtensions();
            RebuildPinnedExtensionBadges();
            LayoutControls();
            InvalidateAllChrome();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            if (!run_detector) return;

            std::vector<std::wstring> installed_tokens;
            for (const auto& e : m_cachedExtensions) {
                if (!e.id.empty()) installed_tokens.push_back(e.id);
                if (!e.name.empty()) installed_tokens.push_back(e.name);
            }
            auto dismissed = m_config.dismissed_extensions;
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, installed_tokens = std::move(installed_tokens), dismissed = std::move(dismissed)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                auto* found = new std::vector<DetectedExtension>(ScanLocalExtensions(installed_tokens, dismissed));
                if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_DETECT_RESULT, 0, reinterpret_cast<LPARAM>(found))) {
                    delete found;
                }
            });
        });
    }

    void EnableDetectedAt(size_t idx) {
        if (!m_tabs || idx >= m_detectedExtensions.size()) return;
        const auto target = m_detectedExtensions[idx];
        m_config.dismissed_extensions.erase(target.key);
        ClearDismissedForExtension("", target.name);
        ScheduleConfigSave();
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        LayoutControls();
        InvalidateAllChrome();

        const auto target_folder = target.folder_path;
        m_tabs->InstallExtensionFromFolder(target_folder, [this, target_folder](bool ok, const std::wstring& msg) {
            m_bannerNotice = msg;
            if (ok) {
                RememberSavedExtensionFolder(target_folder);
            }
            RefreshExtensionsAndMaybeDetect(false);
        });
    }

    void DisableDetectedAt(size_t idx) {
        if (idx >= m_detectedExtensions.size()) return;
        m_config.dismissed_extensions.insert(m_detectedExtensions[idx].key);
        m_bannerNotice = L"Disabled auto-detected extension: " + Utf8ToWide(m_detectedExtensions[idx].name);
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
    }

    void StartUpdateCheckAsync(bool show_checking_status) {
        if (show_checking_status) {
            m_lastUpdate.message = L"Checking GitHub Releases...";
            m_bannerNotice.clear();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        }
        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd]() {
            if (!alive->load(std::memory_order_acquire)) return;
            auto* res = new UpdateCheckResult(CheckForGitHubUpdate());
            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        });
    }

    void HandleInternalUiAction(const std::string& action, const std::string& value) {
        if (!m_tabs) return;
        m_bannerNotice.clear();

        if (action == "open_internal") {
            const std::wstring target = Utf8ToWide(value);
            if (target == kExtensionsUrlW) RefreshExtensionsAndMaybeDetect(false);
            m_tabs->OpenOrFocusInternalTab(target);
            return;
        }
        if (action == "toggle_active_bookmark") {
            m_tabs->ToggleActiveTabBookmark();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "open_ext_popup") {
            const std::wstring eid = Utf8ToWide(value);
            std::wstring ename = eid;
            bool enabled = true;
            for (const auto& e : m_cachedExtensions) {
                if (e.id == eid) { ename = e.name; enabled = e.enabled; break; }
            }
            const auto info = FindExtensionLaunchInfo(eid, ename);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const auto ext_lay = m_renderer.ComputeLayout(BuildRenderState(), MeasureEditTextHeight());
            POINT anc{rc.right - static_cast<LONG>(std::lround(44.0f * m_renderer.Metrics().scale)),
                      ext_lay.nav_bar_y + ext_lay.nav_bar_h + 4};
            ClientToScreen(m_hwnd, &anc);
            m_tabs->OpenExtensionPopup(m_hInst, anc.x, anc.y, eid, ename, enabled, info.url, m_renderer.Metrics().scale);
            return;
        }
        if (action == "nav") {
            const std::wstring target = Utf8ToWide(value);
            if (target == kExtensionsUrlW) RefreshExtensionsAndMaybeDetect(false);
            m_tabs->NavigateActive(target);
            return;
        }
        if (action == "open_url") { m_tabs->CreateTab(Utf8ToWide(value), true, false); return; }
        if (action == "reopen_tab") { m_tabs->ReopenClosedTab(); return; }
        if (action == "new_tab") { m_tabs->CreateTab(m_config.home_url, true, false); return; }
        if (action == "new_private_tab") { m_tabs->CreateTab(m_config.home_url, true, true); return; }
        if (action == "open_updates") {
            m_tabs->NavigateActive(kSettingsUrlW);
            StartUpdateCheckAsync(true);
            return;
        }
        if (action == "add_quick_link") {
            const size_t tab = value.find('\t');
            if (tab != std::string::npos) {
                std::string title = value.substr(0, tab);
                std::string raw_url = value.substr(tab + 1);
                std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
                m_config.quick_links.push_back({Utf8ToWide(title), Utf8ToWide(url)});
                m_config.quick_links_customized = true;
                ScheduleConfigSave();
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "edit_quick_link") {
            const size_t t1 = value.find('\t');
            const size_t t2 = (t1 == std::string::npos) ? std::string::npos : value.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos) {
                try {
                    const size_t idx = std::stoull(value.substr(0, t1));
                    if (idx < m_config.quick_links.size()) {
                        std::string title = value.substr(t1 + 1, t2 - t1 - 1);
                        std::string raw_url = value.substr(t2 + 1);
                        std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
                        m_config.quick_links[idx] = {Utf8ToWide(title), Utf8ToWide(url)};
                        m_config.quick_links_customized = true;
                        ScheduleConfigSave();
                        m_tabs->PushSnapshotToInternalTabs();
                    }
                } catch (...) {}
            }
            return;
        }
        if (action == "delete_quick_link") {
            try {
                const size_t idx = std::stoull(value);
                if (idx < m_config.quick_links.size()) {
                    m_config.quick_links.erase(m_config.quick_links.begin() + static_cast<ptrdiff_t>(idx));
                    m_config.quick_links_customized = true;
                    ScheduleConfigSave();
                    m_tabs->PushSnapshotToInternalTabs();
                }
            } catch (...) {}
            return;
        }
        if (action == "reset_quick_links") {
            m_config.quick_links = DefaultQuickLinks();
            m_config.quick_links_customized = false;
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }

        if (action == "set_accent") {
            m_config.accent_color = NormalizeAccentId(value);
            ApplyAccentColor();
            ScheduleConfigSave();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_search") {
            m_config.search_engine = value;
            ScheduleConfigSave();
            m_bannerNotice = L"Search engine updated to " + Utf8ToWide(std::string(GetSearchEngineName(value))) + L".";
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }

        if (action == "set_custom_search") {
            const std::string norm = NormalizeCustomSearchUrl(value);
            if (norm.empty() && !Trim(value).empty()) {
                m_bannerNotice = L"Custom search URL must start with http(s):// and include %s.";
                ShowToast(m_bannerNotice);
            } else {
                m_config.custom_search_url = norm;
                if (!norm.empty()) m_config.search_engine = "custom";
                else if (m_config.search_engine == "custom") m_config.search_engine = "google";
                ScheduleConfigSave();
                m_bannerNotice = norm.empty() ? L"Custom search URL cleared." : L"Custom search engine saved and activated.";
                ShowToast(m_bannerNotice);
            }
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_strip_tracking") {
            m_config.strip_tracking_params = (value == "1" || value == "true");
            ScheduleConfigSave();
            m_bannerNotice = m_config.strip_tracking_params ? L"Automatic URL tracking parameter stripping enabled." : L"URL tracking parameter stripping disabled.";
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "export_backup") {
            const auto dest = BrowseSaveBackup(m_hwnd);
            if (!dest.empty()) {
                const bool ok = ExportConfigBackup(m_config, dest);
                m_bannerNotice = ok ? L"Settings backup exported successfully." : L"Failed to export settings backup.";
                ShowToast(m_bannerNotice);
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "import_backup") {
            const auto src = BrowseOpenBackup(m_hwnd);
            if (!src.empty()) {
                AppConfig restored;
                if (ImportConfigBackup(src, restored)) {
                    m_config = std::move(restored);
                    m_renderer.SetAccentRgb(GetAccentPalette(m_config.accent_color).rgb);
                    m_sounds.SetEnabled(m_config.ui_sounds_enabled);
                    RebuildQuickLinkIcons();
                    if (m_tabs) {
                        m_tabs->SyncAdShieldFilters();
                        m_tabs->ApplyProfilePreferences();
                    }
                    m_bannerNotice = L"Settings backup restored.";
                    ShowToast(m_bannerNotice);
                    LayoutControls();
                    InvalidateAllChrome();
                    m_tabs->PushSnapshotToInternalTabs();
                } else {
                    m_bannerNotice = L"Invalid BrowseBai backup file.";
                    ShowToast(m_bannerNotice);
                    m_tabs->PushSnapshotToInternalTabs();
                }
            }
            return;
        }
        if (action == "set_suspend") {
            try { m_config.idle_suspend_minutes = std::stoull(value); } catch (...) {}
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_discard") {
            try { m_config.hard_discard_minutes = std::stoull(value); } catch (...) {}
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_tracking") {
            try { m_config.tracking_prevention_level = NormalizeTrackingLevel(std::stoi(value)); } catch (...) {}
            ScheduleConfigSave();
            m_tabs->ApplyProfilePreferences();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_memory_mode") {
            m_config.memory_mode = NormalizeMemoryMode(value);
            ScheduleConfigSave();
            if (m_config.memory_mode == "ultralight") {
                m_tabs->DestroyPooledFlyout();
                TrimHostWorkingSet();
                m_bannerNotice = L"Memory Mode set to Ultra-Light (standby pools disabled).";
            } else {
                m_bannerNotice = L"Memory Mode set to Balanced.";
            }
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "discard_all_bg" || action == "trim_ram_now") {
            const size_t n = m_tabs->DiscardAllBackgroundTabs();
            TrimHostWorkingSet();
            m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
            m_bannerNotice = n > 0
                ? (L"Discarded " + std::to_wstring(n) + L" background tab(s) and trimmed host RAM.")
                : L"No eligible background tabs to discard; trimmed host RAM.";
            ShowToast(m_bannerNotice);
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "add_custom_block") {
            const std::string dom = NormalizeBlockDomain(value);
            if (!dom.empty()) {
                m_config.custom_ad_domains.insert(dom);
                ScheduleConfigSave();
                m_bannerNotice = L"Added custom blocked domain: " + Utf8ToWide(dom);
            } else {
                m_bannerNotice = L"Enter a valid domain name (for example: ads.example.com).";
            }
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "remove_custom_block") {
            const std::string dom = NormalizeBlockDomain(value);
            if (!dom.empty()) {
                m_config.custom_ad_domains.erase(dom);
                ScheduleConfigSave();
                m_bannerNotice = L"Removed custom blocked domain: " + Utf8ToWide(dom);
            }
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "unwhitelist_site") {
            const std::string host = ToLowerAscii(Trim(value));
            if (!host.empty()) {
                m_config.shield_whitelist.erase(host);
                ScheduleConfigSave();
                m_bannerNotice = L"Resumed Ad Shield on: " + Utf8ToWide(host);
            }
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_default_zoom") {
            try {
                const int pct = std::clamp(std::stoi(value), 50, 200);
                m_tabs->SetDefaultZoom(static_cast<double>(pct) / 100.0);
                LayoutControls();
                InvalidateAllChrome();
            } catch (...) {}
            return;
        }
        if (action == "clear_site_zoom") {
            m_tabs->ClearSiteZoom(value);
            LayoutControls();
            InvalidateAllChrome();
            return;
        }
        if (action == "clear_site_data") {
            m_tabs->ClearActiveSiteData([this](bool ok) {
                m_bannerNotice = ok ? L"Cleared cookies and storage for this site." : L"Cannot clear data on this page.";
                ShowToast(m_bannerNotice);
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            });
            return;
        }
        if (action == "refresh_tasks") {
            m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
            m_tabs->PushSnapshotToInternalTabs(true);
            return;
        }
        if (action == "sleep_tab") {
            try {
                if (m_tabs->SleepTab(std::stoi(value))) ShowToast(L"Tab put to sleep to free RAM.");
            } catch (...) {}
            return;
        }
        if (action == "toggle_tab_protect") {
            try {
                const bool prot = m_tabs->ToggleSiteProtectedForTab(std::stoi(value));
                ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management.");
            } catch (...) {}
            return;
        }
        if (action == "close_tab_idx") {
            try {
                m_tabs->CloseTab(std::stoi(value));
                m_tabs->PushSnapshotToInternalTabs(true);
            } catch (...) {}
            return;
        }
        if (action == "kill_process") {
            try {
                const uint32_t pid = static_cast<uint32_t>(std::stoul(value));
                if (m_tabs->TerminateProcessByPid(pid)) {
                    ShowToast(L"Ended WebView2 process " + std::to_wstring(pid) + L".");
                    m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
                    m_tabs->PushSnapshotToInternalTabs(true);
                }
            } catch (...) {}
            return;
        }
        if (action == "toggle_site_never_sleep") {
            if (m_tabs) {
                const bool prot = m_tabs->ToggleSiteProtectedForTab(m_tabs->ActiveIndex());
                m_sounds.Play(UiSoundKind::Click);
                ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management.");
            }
            return;
        }
        if (action == "add_never_sleep") {
            const std::string host = NormalizeProtectedHost(value);
            if (!host.empty()) {
                m_config.never_sleep_sites.insert(host);
                m_config.never_sleep_customized = true;
                ScheduleConfigSave();
                ShowToast(L"Protected " + Utf8ToWide(host) + L" from RAM trimming.");
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "remove_never_sleep") {
            const std::string host = NormalizeProtectedHost(value);
            if (!host.empty()) {
                m_config.never_sleep_sites.erase(host);
                m_config.never_sleep_customized = true;
                ScheduleConfigSave();
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "toggle_site_dark") {
            m_tabs->ToggleActiveSiteDarkMode();
            m_sounds.Play(UiSoundKind::Click);
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_site_shield") {
            m_tabs->ToggleActiveSiteShield();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_cosmetic") {
            m_config.cosmetic_hiding_enabled = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "jump_tab") {
            try { m_tabs->ActivateTab(std::stoi(value)); } catch (...) {}
            LayoutControls();
            InvalidateAllChrome();
            return;
        }
        if (action == "toggle_tab_mute") {
            try { m_tabs->ToggleTabMute(std::stoi(value)); } catch (...) {}
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_shield") {
            m_config.ad_shield_enabled = (value == "1");
            m_tabs->SyncAdShieldFilters();
            ScheduleConfigSave();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_default_browser") {
            RegisterDefaultBrowserUser();
            m_bannerNotice = L"Registered BrowseBai. Choose BrowseBai in Windows Default Apps.";
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_darkweb") {
            m_config.prefer_dark_web = (value == "1");
            ScheduleConfigSave();
            m_tabs->ApplyProfilePreferences();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_restore") {
            m_config.restore_session = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_autodetect") {
            m_config.auto_detect_extensions = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_clear_exit") {
            m_config.clear_on_exit = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_idm_min_mb") {
            try { m_config.idm_min_size_mb = std::clamp(std::stoi(value), 0, 1024); } catch (...) {}
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_idm_exts") {
            m_config.idm_extensions = NormalizeIdmExtensions(value);
            ScheduleConfigSave();
            m_bannerNotice = L"Updated IDM file types.";
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_idm") {
            m_config.external_downloader_handoff = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "clear_data_now") {
            m_tabs->ClearBrowsingDataNow([this](bool ok) {
                m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history."
                                    : L"Could not clear browsing data.";
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            });
            return;
        }
        if (action == "check_update") { StartUpdateCheckAsync(true); return; }
        if (action == "pick_start_wallpaper") {
            const auto img = BrowseOpenImage(m_hwnd);
            if (!img.empty()) {
                m_config.start_wallpaper_path = img.wstring();
                m_sounds.Play(UiSoundKind::Notify);
                m_bannerNotice = L"Start Page wallpaper updated: " + img.filename().wstring();
                ScheduleConfigSave();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "clear_start_wallpaper") {
            m_config.start_wallpaper_path.clear();
            m_sounds.Play(UiSoundKind::Click);
            m_bannerNotice = L"Cleared custom Start Page wallpaper.";
            ScheduleConfigSave();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "rescan_runtime_deps") {
            m_runtimeReport = ScanPcRuntimeDependencies();
            m_sounds.Play(UiSoundKind::Click);
            m_bannerNotice = m_runtimeReport.all_ok
                ? L"PC scan complete: all required runtime files are installed."
                : (L"PC scan found " + std::to_wstring(m_runtimeReport.missing_count) + L" missing runtime file(s).");
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "install_missing_deps") {
            m_runtimeReport = ScanPcRuntimeDependencies();
            std::wstring msg;
            PromptAndInstallMissingRuntimes(m_runtimeReport, m_hwnd, msg);
            m_runtimeReport = ScanPcRuntimeDependencies();
            m_bannerNotice = msg;
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "install_runtime_dep") {
            std::wstring msg;
            InstallRuntimeDependencyById(value, m_hwnd, msg);
            m_runtimeReport = ScanPcRuntimeDependencies();
            m_bannerNotice = msg;
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_compact_mode") {
            m_config.compact_mode = (value == "1" || value == "true");
            m_sounds.Play(UiSoundKind::Click);
            ScheduleConfigSave();
            StartTabAnimTimer();
            LayoutControls();
            InvalidateAllChrome();
            ShowToast(m_config.compact_mode ? L"Compact mode enabled." : L"Standard density restored.");
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_vertical_tabs") {
            m_config.vertical_tabs_enabled = (value == "1" || value == "true");
            if (!m_config.vertical_tabs_enabled) ClearVertTabFilter();
            m_sounds.Play(UiSoundKind::Click);
            ScheduleConfigSave();
            StartTabAnimTimer();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_start_bg") {
            m_config.start_bg_preset = NormalizeStartBgPreset(value);
            m_sounds.Play(UiSoundKind::Click);
            ScheduleConfigSave();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_ui_sounds") {
            m_config.ui_sounds_enabled = (value == "1" || value == "true");
            m_sounds.SetEnabled(m_config.ui_sounds_enabled);
            if (m_config.ui_sounds_enabled) m_sounds.Play(UiSoundKind::Notify);
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "test_ui_sound") {
            m_sounds.PlayForce(UiSoundKind::Notify);
            return;
        }
        if (action == "toggle_bmbar") {
            m_config.show_bookmarks_bar = (value == "1");
            ScheduleConfigSave();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_autoupdate") {
            m_config.auto_install_updates = (value == "1");
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "revoke_perm") {
            m_config.site_permissions.erase(value);
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "apply_update") {
            StartUpdateDownloadAsync();
            return;
        }
        if (action == "delete_bookmark") {
            std::vector<std::string> bm_urls;
            bm_urls.reserve(m_config.bookmarks.size());
            for (const auto& bm : m_config.bookmarks) {
                bm_urls.push_back(WideToUtf8(bm.url));
            }
            const int idx = ResolveBookmarkDeleteIndex(value, bm_urls);
            if (idx >= 0 && static_cast<size_t>(idx) < m_config.bookmarks.size()) {
                m_config.bookmarks.erase(m_config.bookmarks.begin() + idx);
                ScheduleConfigSave();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "clear_history") {
            m_config.history.clear();
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "refresh_extensions_quiet") {
            RefreshExtensionsAndMaybeDetect(false);
            return;
        }
        if (action == "scan_extensions") {
            m_bannerNotice = L"Scanning PC for extensions...";
            m_tabs->PushSnapshotToInternalTabs();
            RefreshExtensionsAndMaybeDetect(true);
            return;
        }
        if (action == "enable_detected") { try { EnableDetectedAt(std::stoull(value)); } catch (...) {} return; }
        if (action == "disable_detected") { try { DisableDetectedAt(std::stoull(value)); } catch (...) {} return; }
        if (action == "enable_all_detected") {
            auto all = std::move(m_detectedExtensions);
            m_detectedExtensions.clear();
            LayoutControls();
            InvalidateAllChrome();
            for (const auto& ext : all) {
                const auto folder = ext.folder_path;
                m_tabs->InstallExtensionFromFolder(folder, [this, folder](bool ok, const std::wstring& msg) {
                    m_bannerNotice = msg;
                    if (ok) RememberSavedExtensionFolder(folder);
                    RefreshExtensionsAndMaybeDetect(false);
                });
            }
            return;
        }
        if (action == "disable_all_detected") {
            for (const auto& ext : m_detectedExtensions) {
                m_config.dismissed_extensions.insert(ext.key);
            }
            m_detectedExtensions.clear();
            ScheduleConfigSave();
            m_bannerNotice = L"Dismissed all detected extensions.";
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "install_store") {
            const size_t sep = value.find("::");
            const std::string store_str = (sep == std::string::npos) ? "chrome" : value.substr(0, sep);
            const std::string url_or_id = (sep == std::string::npos) ? value : value.substr(sep + 2);
            const ExtensionStoreKind store = (store_str == "edge")
                ? ExtensionStoreKind::EdgeAddons
                : ExtensionStoreKind::ChromeWebStore;

            StartStoreExtensionInstall(url_or_id, store, true);
            return;
        }
        if (action == "install_ext_zip") {
            const auto zip_path = BrowseForPath(m_hwnd, false);
            if (!zip_path.empty()) {
                m_bannerNotice = L"Extracting extension archive in background...";
                m_tabs->PushSnapshotToInternalTabs();
                // Async ZIP extraction so the UI thread never freezes
                GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, zip_path]() {
                    if (!alive->load(std::memory_order_acquire)) return;
                    auto* res = new StoreDownloadResult(UnpackExtensionZipFile(zip_path));
                    if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                        delete res;
                    }
                });
            }
            return;
        }
        if (action == "install_ext_folder") {
            const auto folder_path = BrowseForPath(m_hwnd, true);
            if (!folder_path.empty()) {
                m_tabs->InstallExtensionFromFolder(folder_path, [this, folder_path](bool ok, const std::wstring& msg) {
                    m_bannerNotice = msg;
                    if (ok) RememberSavedExtensionFolder(folder_path);
                    RefreshExtensionsAndMaybeDetect(false);
                });
            }
            return;
        }
        if (action == "toggle_ext") {
            const size_t sep = value.find("::");
            if (sep != std::string::npos) {
                const std::wstring id = Utf8ToWide(value.substr(0, sep));
                const bool enable = (value.substr(sep + 2) == "1");
                m_tabs->SetExtensionEnabledById(id, enable, [this](bool, const std::wstring& msg) {
                    m_bannerNotice = msg;
                    RefreshExtensionsAndMaybeDetect(false);
                });
            }
            return;
        }
        if (action == "pin_ext") {
            const size_t sep = value.find("::");
            if (sep != std::string::npos) {
                const std::string eid = value.substr(0, sep);
                const bool pin = (value.substr(sep + 2) == "1");
                auto it = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid);
                if (pin && it == m_config.pinned_extensions.end()) {
                    m_config.pinned_extensions.push_back(eid);
                } else if (!pin && it != m_config.pinned_extensions.end()) {
                    m_config.pinned_extensions.erase(it);
                }
                ScheduleConfigSave();
                RebuildPinnedExtensionBadges();
                LayoutControls();
                InvalidateAllChrome();
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "remove_ext") {
            const std::wstring target_id_w = Utf8ToWide(value);
            std::string removed_name;
            for (const auto& e : m_cachedExtensions) {
                if (e.id == target_id_w) { removed_name = WideToUtf8(e.name); break; }
            }
            m_tabs->RemoveExtensionById(target_id_w, [this, value, target_id_w, removed_name](bool ok, const std::wstring& msg) {
                if (ok) {
                    m_config.dismissed_extensions.insert("id:" + ToLowerAscii(value));
                    if (!removed_name.empty()) {
                        m_config.dismissed_extensions.insert("name:" + ToLowerAscii(removed_name));
                    }
                    auto pit = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), value);
                    if (pit != m_config.pinned_extensions.end()) m_config.pinned_extensions.erase(pit);
                    ForgetSavedExtensionFolder(value, removed_name);
                    PurgeStagedExtensionFiles(value, removed_name);
                    m_renderer.PruneExtensionIcon(target_id_w);
                    ScheduleConfigSave();
                }
                m_bannerNotice = msg;
                RefreshExtensionsAndMaybeDetect(false);
            });
            return;
        }
        if (action == "import_bookmarks") {
            const auto path = BrowseOpenHtml(m_hwnd);
            if (!path.empty()) {
                std::ifstream in(path, std::ios::binary);
                if (in.is_open()) {
                    std::ostringstream ss;
                    ss << in.rdbuf();
                    const auto imported = ImportBookmarksNetscapeHtml(ss.str());
                    size_t added = 0;
                    for (const auto& item : imported) {
                        const std::wstring wurl = Utf8ToWide(item.url);
                        const bool dup = std::any_of(m_config.bookmarks.begin(), m_config.bookmarks.end(),
                                                     [&](const BookmarkItem& b) { return b.url == wurl; });
                        if (!dup) {
                            m_config.bookmarks.push_back({Utf8ToWide(item.title), wurl});
                            ++added;
                        }
                    }
                    ScheduleConfigSave();
                    LayoutControls();
                    InvalidateAllChrome();
                    m_bannerNotice = L"Imported " + std::to_wstring(added) + L" new bookmarks.";
                    m_tabs->PushSnapshotToInternalTabs();
                }
            }
            return;
        }
        if (action == "export_bookmarks") {
            const auto path = BrowseSaveHtml(m_hwnd, L"Export BrowseBai Bookmarks", L"BrowseBai-Bookmarks.html");
            if (!path.empty()) {
                std::vector<BookmarkExportItem> items;
                items.reserve(m_config.bookmarks.size());
                for (const auto& b : m_config.bookmarks) {
                    items.push_back({WideToUtf8(b.title), WideToUtf8(b.url)});
                }
                const std::string html = ExportBookmarksNetscapeHtml(items);
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                const bool ok = out.is_open();
                if (ok) out.write(html.data(), static_cast<std::streamsize>(html.size()));
                m_bannerNotice = ok ? (L"Exported " + std::to_wstring(items.size()) + L" bookmarks to HTML.")
                                    : L"Failed to export bookmarks file.";
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "dl_retry") {
            try {
                if (m_tabs->RetryDownloadById(std::stoi(value))) ShowToast(L"Retrying download...");
            } catch (...) {}
            return;
        }
        if (action == "pick_download_dir") {
            const auto dir = BrowseSelectFolder(m_hwnd, L"Select Default Download Folder");
            if (!dir.empty()) {
                m_config.custom_download_dir = dir.wstring();
                ScheduleConfigSave();
                m_bannerNotice = L"Download folder set to: " + dir.filename().wstring();
                ShowToast(m_bannerNotice);
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "reset_download_dir") {
            m_config.custom_download_dir.clear();
            ScheduleConfigSave();
            m_bannerNotice = L"Reset download folder to Windows default.";
            ShowToast(m_bannerNotice);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "dl_open") { try { m_tabs->OpenDownloadFileById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_pause") { try { m_tabs->ToggleDownloadPauseById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_folder") { try { m_tabs->OpenDownloadFolderById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_dismiss") {
            try {
                m_tabs->DismissDownloadById(std::stoi(value));
                LayoutControls();
                InvalidateAllChrome();
            } catch (...) {}
            return;
        }
    }

    void OpenQuickSwitcher() {
        if (!m_tabs || m_isFullscreen) return;
        if (m_quickSwitcher.IsVisible()) {
            m_quickSwitcher.Hide();
            return;
        }
        m_appMenu.Hide();
        m_ctxMenu.Hide();
        HideAutocomplete();
        const float sc = m_renderer.Metrics().scale;
        const uint32_t acc = GetAccentPalette(m_config.accent_color).rgb;

        m_quickSwitcher.Show(
            m_hInst, m_hwnd, sc, acc,
            [this](const std::wstring& q_w) -> std::vector<QuickSwitcherRow> {
                const std::string q = WideToUtf8(q_w);
                struct Scored { int score; QuickSwitcherRow row; };
                std::vector<Scored> items;
                if (m_tabs) {
                    const auto& tabs = m_tabs->Tabs();
                    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
                        const auto& t = tabs[static_cast<size_t>(i)];
                        if (!t) continue;
                        const std::string tu = WideToUtf8(t->title);
                        const std::string uu = WideToUtf8(t->url);
                        const int sc_v = ScoreQuickSwitcherMatch(q, tu, uu);
                        if (sc_v > 0) {
                            std::wstring bdg = (i == m_tabs->ActiveIndex()) ? L"Active" : (t->is_suspended ? L"Sleeping" : L"Tab");
                            items.push_back({sc_v + 40, {t->title.empty() ? L"New Tab" : t->title, t->url, bdg, i, 0}});
                        }
                    }
                    const auto& closed = m_tabs->ClosedTabs();
                    for (int i = static_cast<int>(closed.size()) - 1; i >= 0 && i >= static_cast<int>(closed.size()) - 5; --i) {
                        const std::string uu = WideToUtf8(closed[static_cast<size_t>(i)]);
                        const int sc_v = ScoreQuickSwitcherMatch(q, uu, "recently closed");
                        if (sc_v > 0 && !q.empty()) {
                            items.push_back({sc_v + 15, {L"Reopen: " + closed[static_cast<size_t>(i)], closed[static_cast<size_t>(i)], L"Closed", i, 1}});
                        }
                    }
                }
                for (int i = 0; i < static_cast<int>(m_config.bookmarks.size()); ++i) {
                    const auto& bm = m_config.bookmarks[static_cast<size_t>(i)];
                    const int sc_v = ScoreQuickSwitcherMatch(q, WideToUtf8(bm.title), WideToUtf8(bm.url));
                    if (sc_v > 0 && (!q.empty() || i < 3)) {
                        items.push_back({sc_v + 20, {bm.title.empty() ? bm.url : bm.title, bm.url, L"Bookmark", i, 2}});
                    }
                }
                static const std::pair<const wchar_t*, int> kCmds[] = {
                    {L"Toggle Vertical Tabs", 101},
                    {L"Toggle Compact Mode", 102},
                    {L"New InPrivate Tab", 103},
                    {L"Reopen Closed Tab", 104},
                    {L"Copy Clean Page Link", 105},
                    {L"Mute / Unmute Active Tab", 106},
                    {L"Protect Active Site (Never Sleep)", 107},
                    {L"Open Settings", 108},
                    {L"Open Downloads", 109},
                    {L"Trim Background Tab RAM Now", 110},
                    {L"Open Task Manager (Shift+Esc)", 111},
                };
                for (const auto& [lbl, cid] : kCmds) {
                    const int sc_v = ScoreQuickSwitcherMatch(q, WideToUtf8(lbl), "command action");
                    if (sc_v > 0 && (!q.empty() || cid <= 103)) {
                        items.push_back({sc_v + 10, {lbl, L"Quick Command", L"Command", cid, 3}});
                    }
                }
                std::stable_sort(items.begin(), items.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });
                std::vector<QuickSwitcherRow> out;
                out.reserve(std::min<size_t>(8, items.size()));
                for (size_t i = 0; i < items.size() && out.size() < 8; ++i) {
                    out.push_back(std::move(items[i].row));
                }
                return out;
            },
            [this](const QuickSwitcherRow& row) {
                if (!m_tabs) return;
                if (row.kind == 0) {
                    m_tabs->ActivateTab(row.payload_id);
                } else if (row.kind == 1) {
                    m_tabs->CreateTab(row.subtitle, true, false);
                } else if (row.kind == 2 && row.payload_id >= 0 && row.payload_id < static_cast<int>(m_config.bookmarks.size())) {
                    m_tabs->CreateTab(m_config.bookmarks[static_cast<size_t>(row.payload_id)].url, true, false);
                } else if (row.kind == 3) {
                    if (row.payload_id == 101) ToggleVerticalTabs();
                    else if (row.payload_id == 102) HandleInternalUiAction("toggle_compact", m_config.compact_mode ? "0" : "1");
                    else if (row.payload_id == 103) m_tabs->CreateTab(m_config.home_url, true, true);
                    else if (row.payload_id == 104) m_tabs->ReopenClosedTab();
                    else if (row.payload_id == 105 && m_tabs->ActiveTab()) {
                        CopyTextToClipboard(m_hwnd, Utf8ToWide(StripTrackingParams(WideToUtf8(m_tabs->ActiveTab()->url))));
                        ShowToast(L"Copied clean link to clipboard.");
                    } else if (row.payload_id == 106) {
                        if (m_tabs->ActiveIndex() >= 0) m_tabs->ToggleTabMute(m_tabs->ActiveIndex());
                    } else if (row.payload_id == 107) {
                        HandleInternalUiAction("toggle_site_never_sleep", "");
                    } else if (row.payload_id == 108) {
                        m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                    } else if (row.payload_id == 109) {
                        m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
                    } else if (row.payload_id == 110) {
                        HandleInternalUiAction("trim_ram_now", "");
                    } else if (row.payload_id == 111) {
                        m_tabs->OpenOrFocusInternalTab(kTasksUrlW);
                    }
                }
                SetFocus(m_hwnd);
            });
    }

public:
    bool HandleAccelerator(UINT vk, bool ctrl, bool shift) {
        if (vk == VK_F11) { SetFullscreenMode(!m_isFullscreen); return true; }
        if (vk == VK_F5 && m_tabs) { m_tabs->ReloadOrStop(); return true; }
        if (vk == VK_F6 && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
        if (vk == VK_ESCAPE && shift && !ctrl && !m_isFullscreen && m_tabs) { m_tabs->OpenOrFocusInternalTab(kTasksUrlW); return true; }
        if (!ctrl && (GetKeyState(VK_MENU) & 0x8000) && m_tabs) {
            if (vk == VK_LEFT) { m_tabs->GoBack(); return true; }
            if (vk == VK_RIGHT) { m_tabs->GoForward(); return true; }
            if (vk == VK_HOME) { m_tabs->NavigateActive(m_config.home_url); return true; }
            if (vk == 'M') {
                const int ai = m_tabs->ActiveIndex();
                if (ai >= 0) {
                    m_tabs->ToggleTabMute(ai);
                    const bool muted = m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_muted;
                    ShowToast(muted ? L"Tab muted." : L"Tab unmuted.");
                }
                return true;
            }
        }
        if (!ctrl || !m_tabs) return false;

        if (vk == 'N' && shift) {
            m_tabs->CreateTab(m_config.home_url, true, true);
            return true;
        }
        if (vk == 'N' && !shift) { LaunchNewWindow(); return true; }
        if (vk == 'P' && !shift) { m_tabs->ShowPrintDialog(); return true; }
        if (vk == 'U' && !shift) { m_tabs->ViewPageSource(); return true; }
        if (vk == 'V' && shift && !m_isFullscreen) {
            m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
            LayoutControls(); InvalidateAllChrome(); return true;
        }
        if (vk == 'Y' && shift && !m_isFullscreen) { ToggleVerticalTabs(); return true; }
        if (vk == VK_DELETE && shift) {
            m_tabs->ClearBrowsingDataNow([this](bool ok) {
                m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history." : L"Could not clear browsing data.";
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            });
            return true;
        }
        if (vk == 'T' && shift) return m_tabs->ReopenClosedTab();
        if (vk == 'T' && !shift) {
            m_tabs->CreateTab(m_config.home_url, true, false);
            if (!m_isFullscreen && m_urlEdit) {
                SetFocus(m_urlEdit);
                SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            }
            return true;
        }
        if (vk == 'W' && !shift) { m_tabs->CloseTab(m_tabs->ActiveIndex()); return true; }
        if (vk == 'L' && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
        if (((vk == 'K' && !shift) || (vk == 'A' && shift)) && !m_isFullscreen) { OpenQuickSwitcher(); return true; }
        if (vk == 'C' && shift && m_tabs->ActiveTab()) {
            const std::string clean = StripTrackingParams(WideToUtf8(m_tabs->ActiveTab()->url));
            CopyTextToClipboard(m_hwnd, Utf8ToWide(clean));
            ShowToast(L"Copied clean link to clipboard.");
            return true;
        }
        if (vk == 'H' && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kHistoryUrlW); return true; }
        if (vk == 'J' && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW); return true; }
        if (vk == 'B' && shift && !m_isFullscreen) {
            m_config.show_bookmarks_bar = !m_config.show_bookmarks_bar;
            ScheduleConfigSave();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return true;
        }
        if (vk == 'P' && shift) { m_tabs->TriggerActivePictureInPicture(); return true; }
        if (vk == 'B' && !shift && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW); return true; }
        if (vk == 'D' && !shift) { m_tabs->ToggleActiveTabBookmark(); return true; }
        if (vk == VK_OEM_COMMA && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kSettingsUrlW); return true; }
        if (vk == 'R') { m_tabs->ReloadOrStop(); return true; }
        if (vk == VK_OEM_PLUS || vk == VK_ADD) { m_tabs->AdjustZoom(0.10); LayoutControls(); return true; }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { m_tabs->AdjustZoom(-0.10); LayoutControls(); return true; }
        if (vk == '0' || vk == VK_NUMPAD0) { m_tabs->ResetZoom(); LayoutControls(); return true; }
        if (vk >= '1' && vk <= '9' && !shift) {
            const int idx = static_cast<int>(vk - '1');
            if (idx < static_cast<int>(m_tabs->Tabs().size())) {
                m_tabs->ActivateTab(idx);
                return true;
            }
        }
        if (vk == VK_TAB && m_tabs->Tabs().size() > 1) {
            m_tabs->CycleMruTab(shift);
            return true;
        }
        return false;
    }

    void SetFullscreenMode(bool fullscreen) {
        if (m_isFullscreen == fullscreen) return;
        m_isFullscreen = fullscreen;
        HideAutocomplete();
        UpdateHoverPreview(L"");

        if (m_isFullscreen) {
            m_savedStyle = GetWindowLongW(m_hwnd, GWL_STYLE);
            m_savedPlacement.length = sizeof(m_savedPlacement);
            GetWindowPlacement(m_hwnd, &m_savedPlacement);

            if (m_urlEdit) ShowWindow(m_urlEdit, SW_HIDE);
            if (m_vertFilterEdit) ShowWindow(m_vertFilterEdit, SW_HIDE);

            DWORD corner = 1 /*DWMWCP_DONOTROUND*/;
            DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

            SetWindowLongW(m_hwnd, GWL_STYLE, m_savedStyle & ~WS_OVERLAPPEDWINDOW);
            HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                SetWindowPos(
                    m_hwnd, HWND_TOP,
                    mi.rcMonitor.left, mi.rcMonitor.top,
                    mi.rcMonitor.right - mi.rcMonitor.left,
                    mi.rcMonitor.bottom - mi.rcMonitor.top,
                    SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            }
        } else {
            SetWindowLongW(m_hwnd, GWL_STYLE, m_savedStyle);
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
            SetWindowPlacement(m_hwnd, &m_savedPlacement);
            SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            if (m_urlEdit) ShowWindow(m_urlEdit, SW_SHOW);
        }

        LayoutControls();
        InvalidateAllChrome();
    }

private:
    void InvalidateAllChrome() {
        if (!m_hwnd || m_isFullscreen) return;
        m_renderer.ForceFullRepaint();
        if (m_tabs && m_tabs->IsActiveTabNativeStart() && !m_tabs->HasSplitView()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int top_h = m_renderer.TopChromeTotalHeight(false, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
        RECT top_rc{0, 0, rc.right, top_h};
        InvalidateRect(m_hwnd, &top_rc, FALSE);
        const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
        if (left_w > 0) {
            const int rail_top = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale)) : static_cast<int>(std::lround((m_config.compact_mode ? 64.0f : 72.0f) * m_renderer.Metrics().scale));
            RECT left_rc{0, rail_top, left_w, rc.bottom};
            InvalidateRect(m_hwnd, &left_rc, FALSE);
        }
        const int bot_h = 0;
        if (bot_h > 0) {
            RECT bot_rc{0, rc.bottom - bot_h, rc.right, rc.bottom};
            InvalidateRect(m_hwnd, &bot_rc, FALSE);
        }
        if (m_tabs && m_tabs->HasSplitView()) {
            const int dx = m_tabs->SplitDividerX();
            RECT div_rc{dx - 4, top_h, dx + 4, rc.bottom - bot_h};
            InvalidateRect(m_hwnd, &div_rc, FALSE);
        }
    }

    void InvalidateTabStrip() {
        if (!m_hwnd || m_isFullscreen) return;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        if (m_config.vertical_tabs_enabled) {
            const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
            if (left_w > 0) {
                const int rail_top = static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale));
                RECT rail_rc{0, rail_top, left_w, rc.bottom};
                InvalidateRect(m_hwnd, &rail_rc, FALSE);
            }
        } else {
            const int tab_h = static_cast<int>(std::lround((m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale)) + 2;
            RECT strip_rc{0, 0, rc.right, tab_h};
            InvalidateRect(m_hwnd, &strip_rc, FALSE);
        }
    }

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            m_suppressAutoChange = true;
            SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
        SyncUrlEditVisibility();
            m_suppressAutoChange = false;
        }
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        m_tabScrollX = std::clamp(m_tabScrollX, 0.0f, m_renderer.MaxTabScrollX(w, m_tabs.get()));
        const int v_top_h = m_renderer.TopChromeTotalHeight(m_isFullscreen, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
        const int v_bot_h = 0;
        m_vertTabScrollY = std::clamp(m_vertTabScrollY, 0.0f, m_renderer.MaxVerticalTabScrollY(std::max<int>(1, h - v_top_h - v_bot_h), m_tabs.get()));

        if (m_isFullscreen) {
            if (m_tabs) {
                RECT vp{0, 0, w, h};
                m_tabs->ResizeViewport(vp);
            }
            return;
        }

        const float s = m_renderer.Metrics().scale;
        const int edit_h = MeasureEditTextHeight();
        const ChromeLayoutResult lay = m_renderer.ComputeLayout(BuildRenderState(), edit_h);
        if (m_urlEdit) {
            MoveWindow(m_urlEdit,
                       static_cast<int>(std::lround(lay.url_edit.left)),
                       static_cast<int>(std::lround(lay.url_edit.top)),
                       std::max<int>(60, static_cast<int>(std::lround(lay.url_edit.Width()))),
                       std::max<int>(14, static_cast<int>(std::lround(lay.url_edit.Height()))),
                       TRUE);
            SyncUrlEditVisibility();
        }
        const int left_w = lay.left_rail_w;
        if (m_vertFilterEdit) {
            const bool show_vf = m_config.vertical_tabs_enabled && !m_config.sidebar_collapsed &&
                                 left_w >= static_cast<int>(std::lround(140.0f * s));
            if (show_vf) {
                MoveWindow(m_vertFilterEdit,
                           static_cast<int>(std::lround(lay.vert_filter_edit.left)),
                           static_cast<int>(std::lround(lay.vert_filter_edit.top)),
                           std::max<int>(40, static_cast<int>(std::lround(lay.vert_filter_edit.Width()))),
                           std::max<int>(14, static_cast<int>(std::lround(lay.vert_filter_edit.Height()))),
                           TRUE);
                if (!IsWindowVisible(m_vertFilterEdit)) ShowWindow(m_vertFilterEdit, SW_SHOW);
            } else if (IsWindowVisible(m_vertFilterEdit)) {
                ShowWindow(m_vertFilterEdit, SW_HIDE);
            }
        }
        if (m_tabs) {
            RECT vp{
                static_cast<LONG>(std::lround(lay.viewport.left)),
                static_cast<LONG>(std::lround(lay.viewport.top)),
                static_cast<LONG>(std::lround(lay.viewport.right)),
                static_cast<LONG>(std::lround(lay.viewport.bottom))
            };
            m_tabs->ResizeViewport(vp);
        }
        m_renderer.RebuildHitRegions(BuildRenderState());
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_COPYDATA: {
                const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
                if (cds && cds->dwData == kCopyDataNewWindowMagic) {
                    std::wstring url;
                    if (cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                        const size_t chars = cds->cbData / sizeof(wchar_t);
                        url.assign(reinterpret_cast<const wchar_t*>(cds->lpData), chars);
                        while (!url.empty() && url.back() == L'\0') url.pop_back();
                    }
                    LaunchNewWindow(url);
                    return TRUE;
                }
                if (cds && cds->dwData == kCopyDataUrlMagic && cds->lpData && cds->cbData >= sizeof(wchar_t)) {
                    const size_t chars = cds->cbData / sizeof(wchar_t);
                    std::wstring url(reinterpret_cast<const wchar_t*>(cds->lpData), chars);
                    while (!url.empty() && url.back() == L'\0') url.pop_back();
                    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
                    SetForegroundWindow(m_hwnd);
                    if (!url.empty() && m_tabs) {
                        m_tabs->CreateTab(url, true, false);
                    }
                    return TRUE;
                }
                break;
            }

            case WM_ERASEBKGND:
                return 1;

            case WM_DPICHANGED: {
                m_dpi = HIWORD(wp);
                m_renderer.SetDpi(m_dpi);
                RecreateEditFonts();
                m_appMenu.Hide();
                m_autoPopup.Hide();
                m_tabHoverCard.Hide();
                m_ctxMenu.Hide();
                HideAutocomplete();
                if (m_tabs) m_tabs->DestroyPooledFlyout();
                if (m_qlAddWnd) {
                    DestroyWindow(m_qlAddWnd);
                    m_qlAddWnd = nullptr;
                    m_qlTitleEdit = nullptr;
                    m_qlUrlEdit = nullptr;
                }
                const auto* suggested = reinterpret_cast<const RECT*>(lp);
                if (suggested) {
                    SetWindowPos(m_hwnd, nullptr, suggested->left, suggested->top,
                                 suggested->right - suggested->left, suggested->bottom - suggested->top,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
                LayoutControls();
                InvalidateAllChrome();
                return 0;
            }

            case WM_SETCURSOR:
                if (LOWORD(lp) == HTCLIENT && !m_isFullscreen) {
                    if (m_isDraggingSplit || m_hover.kind == HitKind::SplitDivider) {
                        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                        return TRUE;
                    }
                    if (IsClickableHit(m_hover.kind)) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
                break;

            case WM_NCCALCSIZE:
                if (wp == TRUE) {
                    if (m_isFullscreen) return 0;
                    if (IsZoomed(m_hwnd)) {
                        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
                        MONITORINFO mi{};
                        mi.cbSize = sizeof(mi);
                        if (GetMonitorInfoW(mon, &mi)) {
                            params->rgrc[0] = mi.rcWork;
                        }
                    }
                    return 0;
                }
                break;

            case WM_NCHITTEST: {
                if (m_isFullscreen) return HTCLIENT;
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(m_hwnd, &pt);
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const int border = static_cast<int>(std::lround(6.0f * m_renderer.Metrics().scale));
                if (!IsZoomed(m_hwnd)) {
                    const bool left = pt.x < border;
                    const bool right = pt.x >= rc.right - border;
                    const int top_border = std::max<int>(2, static_cast<int>(std::lround(3.0f * m_renderer.Metrics().scale)));
                    const bool top = pt.y < top_border;
                    const bool bottom = pt.y >= rc.bottom - border;
                    if (top && left) return HTTOPLEFT;
                    if (top && right) return HTTOPRIGHT;
                    if (bottom && left) return HTBOTTOMLEFT;
                    if (bottom && right) return HTBOTTOMRIGHT;
                    if (left) return HTLEFT;
                    if (right) return HTRIGHT;
                    if (top) return HTTOP;
                    if (bottom) return HTBOTTOM;
                }
                const int cap_h = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale)) : static_cast<int>(std::lround((m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale));
                if (pt.y < cap_h) {
                    m_renderer.EnsureHitsFresh(BuildRenderState());
                    const auto hit = m_renderer.HitTestPoint(static_cast<float>(pt.x), static_cast<float>(pt.y));
                    if (hit.kind == HitKind::None) return HTCAPTION;
                }
                return HTCLIENT;
            }

            case WM_SIZE:
                HideAutocomplete();
                if (wp == SIZE_MINIMIZED) {
                    if (!m_isMinimized) {
                        m_isMinimized = true;
                        if (m_loadTimerActive) {
                            KillTimer(m_hwnd, kLoadAnimTimerId);
                            m_loadTimerActive = false;
                        }
                        SetDragTimerPrecision(false);
                        if (m_tabAnimActive) {
                            KillTimer(m_hwnd, kTabAnimTimerId);
                            m_tabAnimActive = false;
                            m_tabAnimIntervalMs = 0;
                        }
                        m_appMenu.Hide();
                        if (m_tabs) m_tabs->CloseExtensionPopup();
                        UpdateHoverPreview(L"");
                        m_renderer.ReleaseOffscreenStrips();
                        m_renderer.TrimCaches();
                        if (m_tabs) m_tabs->SetWindowMinimized(true);
                        SetHostEcoQoS(true);
                        TrimHostWorkingSet();
                    }
                    return 0;
                }
                if (m_isMinimized) {
                    m_isMinimized = false;
                    SetHostEcoQoS(false);
                    if (m_tabs) m_tabs->SetWindowMinimized(false);
                    UpdateLoadingTimer();
                }
                LayoutControls();
                InvalidateAllChrome();
                return 0;

            case WM_MOVE:
                HideAutocomplete();
                UpdateHoverPreview(L"");
                return 0;

            case WM_MOUSEWHEEL: {
                if (m_isFullscreen || !m_tabs) return 0;
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(m_hwnd, &pt);
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const int left_w = m_renderer.LeftChromeWidth(false, m_config.vertical_tabs_enabled, m_config.sidebar_collapsed, m_config.compact_mode);
                const int rail_top = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround((m_config.compact_mode ? 36.0f : 40.0f) * m_renderer.Metrics().scale)) : static_cast<int>(std::lround((m_config.compact_mode ? 64.0f : 72.0f) * m_renderer.Metrics().scale));
                const int bot_h = 0;
                if (left_w > 0 && pt.x >= 0 && pt.x < left_w && pt.y >= rail_top && pt.y < (rc.bottom - rc.top - bot_h)) {
                    const float max_v = m_renderer.MaxVerticalTabScrollY(std::max<int>(1, (rc.bottom - rc.top) - rail_top - bot_h), m_tabs.get());
                    const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    m_vertTabScrollY = std::clamp(m_vertTabScrollY - static_cast<float>(delta) * 0.45f, 0.0f, max_v);
                    m_renderer.RebuildHitRegions(BuildRenderState());
                    InvalidateAllChrome();
                    return 0;
                }
                const int h_tab_h = static_cast<int>(std::lround((m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale));
                if (!m_config.vertical_tabs_enabled && pt.y >= 0 && pt.y < h_tab_h) {
                    const float max_scroll = m_renderer.MaxTabScrollX(rc.right - rc.left, m_tabs.get());
                    const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    m_tabScrollX = std::clamp(m_tabScrollX - static_cast<float>(delta) * 0.5f, 0.0f, max_scroll);
                    m_renderer.RebuildHitRegions(BuildRenderState());
                    InvalidateAllChrome();
                    return 0;
                }
                break;
            }

            case WM_LBUTTONDOWN: {
                m_tabHoverCard.Hide();
                m_ctxMenu.Hide();
                m_quickSwitcher.Hide();
                if (m_isFullscreen) return 0;
                HideAutocomplete();
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                m_renderer.EnsureHitsFresh(BuildRenderState());
                const auto hit = m_renderer.HitTestPoint(px, py);
                m_pressedKind = hit.kind;
                m_pressedIndex = hit.index;
                m_suppressToggleKind = HitKind::None;
                m_suppressToggleIndex = -1;
                if (hit.kind == HitKind::AppMenu) {
                    if (m_appMenu.IsVisible() || m_appMenu.WasHiddenRecently(180)) {
                        m_suppressToggleKind = hit.kind;
                        m_suppressToggleIndex = hit.index;
                        m_appMenu.Hide();
                    }
                } else if (m_tabs) {
                    std::wstring pid;
                    if (hit.kind == HitKind::Bookmark) pid = L"__flyout:bookmarks";
                    else if (hit.kind == HitKind::Downloads) pid = L"__flyout:downloads";
                    else if (hit.kind == HitKind::Extensions || hit.kind == HitKind::ExtensionsOverflow) pid = L"__flyout:extensions";
                    else if (hit.kind == HitKind::ShieldToggle) pid = L"__flyout:shield";
                    else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                        pid = m_pinnedBadges[static_cast<size_t>(hit.index)].id;
                    }
                    if (!pid.empty() && (m_tabs->IsExtensionPopupOpenFor(pid) || m_tabs->WasPopupClosedRecentlyFor(pid, 180))) {
                        m_suppressToggleKind = hit.kind;
                        m_suppressToggleIndex = hit.index;
                        m_tabs->CloseExtensionPopup();
                    }
                }
                if (hit.kind != HitKind::None) InvalidateAllChrome();
                if (hit.kind == HitKind::SplitDivider && m_tabs && m_tabs->HasSplitView()) {
                    m_isDraggingSplit = true;
                    SetCapture(m_hwnd);
                } else if (hit.kind == HitKind::Tab && m_tabs) {
                    if (hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size()) &&
                        hit.index != m_tabs->ActiveIndex()) {
                        m_tabs->ActivateTab(hit.index);
                    }
                    m_dragTabIndex = hit.index;
                    m_dragStartX = px;
                    m_dragStartY = py;
                    m_dragPointerX = px;
                    m_dragPointerY = py;
                    m_dragGrabOffsetX = std::clamp(px - hit.rect.left, 0.0f, std::max<float>(1.0f, hit.rect.right - hit.rect.left));
                    m_dragGrabOffsetY = std::clamp(py - hit.rect.top, 0.0f, std::max<float>(1.0f, hit.rect.bottom - hit.rect.top));
                    m_isDraggingTab = false;
                    SetCapture(m_hwnd);
                } else if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 && hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    m_dragBookmarkIndex = hit.index;
                    m_dragStartX = px;
                    m_isDraggingBookmark = false;
                    SetCapture(m_hwnd);
                } else if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 && hit.index < static_cast<int>(m_config.quick_links.size())) {
                    m_dragQuickLinkIndex = hit.index;
                    m_dragStartX = px;
                    m_dragStartY = py;
                    m_isDraggingQuickLink = false;
                    SetCapture(m_hwnd);
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                if (m_isFullscreen) return 0;
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                const float py = static_cast<float>(GET_Y_LPARAM(lp));

                if (m_isDraggingSplit && (wp & MK_LBUTTON) && m_tabs) {
                    RECT rc{};
                    GetClientRect(m_hwnd, &rc);
                    const float vp_left = std::max<float>(0.0f, m_sidebarAnimW);
                    const float vp_w = std::max<float>(1.0f, static_cast<float>(rc.right - rc.left) - vp_left);
                    m_tabs->SetSplitRatio(ComputeSplitRatioFromPointer(px, vp_left, vp_w));
                    m_renderer.MarkHitsDirty();
                    InvalidateAllChrome();
                    return 0;
                }
                if (m_dragBookmarkIndex >= 0 && (wp & MK_LBUTTON)) {
                    if (!m_isDraggingBookmark && std::abs(px - m_dragStartX) > 6.0f * m_renderer.Metrics().scale) {
                        m_isDraggingBookmark = true;
                    }
                    if (m_isDraggingBookmark) {
                        const auto over = m_renderer.HitTestPoint(px, py);
                        if (over.kind == HitKind::BookmarkBarItem && over.index >= 0 &&
                            over.index != m_dragBookmarkIndex &&
                            over.index < static_cast<int>(m_config.bookmarks.size()) &&
                            m_dragBookmarkIndex < static_cast<int>(m_config.bookmarks.size())) {
                            auto item = std::move(m_config.bookmarks[static_cast<size_t>(m_dragBookmarkIndex)]);
                            m_config.bookmarks.erase(m_config.bookmarks.begin() + m_dragBookmarkIndex);
                            const int dest = ClampReorderIndex(m_config.bookmarks.size() + 1, over.index);
                            m_config.bookmarks.insert(m_config.bookmarks.begin() + dest, std::move(item));
                            m_dragBookmarkIndex = dest;
                            ScheduleConfigSave();
                            m_renderer.RebuildHitRegions(BuildRenderState());
                            InvalidateAllChrome();
                            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                        }
                        return 0;
                    }
                    return 0;
                }
                if (m_dragQuickLinkIndex >= 0 && (wp & MK_LBUTTON)) {
                    const float qd = std::hypot(px - m_dragStartX, py - m_dragStartY);
                    if (!m_isDraggingQuickLink && qd > 6.0f * m_renderer.Metrics().scale) {
                        m_isDraggingQuickLink = true;
                    }
                    if (m_isDraggingQuickLink) {
                        const auto over = m_renderer.HitTestPoint(px, py);
                        if (over.kind == HitKind::StartQuickLink && over.index >= 0 &&
                            over.index != m_dragQuickLinkIndex &&
                            over.index < static_cast<int>(m_config.quick_links.size()) &&
                            m_dragQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
                            auto item = std::move(m_config.quick_links[static_cast<size_t>(m_dragQuickLinkIndex)]);
                            m_config.quick_links.erase(m_config.quick_links.begin() + m_dragQuickLinkIndex);
                            const int dest = ClampReorderIndex(m_config.quick_links.size() + 1, over.index);
                            m_config.quick_links.insert(m_config.quick_links.begin() + dest, std::move(item));
                            m_dragQuickLinkIndex = dest;
                            m_config.quick_links_customized = true;
                            ScheduleConfigSave();
                            RebuildQuickLinkIcons();
                            m_renderer.RebuildHitRegions(BuildRenderState());
                            InvalidateAllChrome();
                        }
                        return 0;
                    }
                    return 0;
                }
                if (m_dragTabIndex >= 0 && (wp & MK_LBUTTON) && m_tabs) {
                    const float drag_delta = m_config.vertical_tabs_enabled ? std::abs(py - m_dragStartY) : std::abs(px - m_dragStartX);
                    if (!m_isDraggingTab && drag_delta >= 2.0f * m_renderer.Metrics().scale) {
                        m_isDraggingTab = true;
                        m_tabHoverCard.Hide();
                        m_lastDragPaintSec = 0.0;
                        m_lastTabAnimSec = QueryNowSec();
                        SetDragTimerPrecision(true);
                        StartTabAnimTimer(8);
                    }
                    if (m_isDraggingTab) {
                        m_dragPointerX = px;
                        m_dragPointerY = py;
                        const float tab_strip_bot = (m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale;
                        if (ShouldDetachDraggedTab(py, tab_strip_bot, m_renderer.Metrics().scale,
                                                   static_cast<int>(m_tabs->Tabs().size()), m_config.vertical_tabs_enabled)) {
                            const int detach_idx = m_dragTabIndex;
                            m_dragTabIndex = -1;
                            m_isDraggingTab = false;
                            m_dragNeedsFlush = false;
                            SetDragTimerPrecision(false);
                            if (GetCapture() == m_hwnd) ReleaseCapture();
                            POINT drop_pt{static_cast<LONG>(px), static_cast<LONG>(py)};
                            ClientToScreen(m_hwnd, &drop_pt);
                            if (auto detached = m_tabs->DetachTab(detach_idx)) {
                                const bool priv = detached->is_private;
                                LaunchNewWindow(L"", priv, std::move(detached), &drop_pt);
                                ShowToast(L"Moved tab to a new window.");
                            }
                            m_renderer.RebuildHitRegions(BuildRenderState());
                            InvalidateAllChrome();
                            return 0;
                        }
                        m_dragNeedsFlush = true;
                        const double now_s = QueryNowSec();
                        if (m_lastDragPaintSec > 0.0 && (now_s - m_lastDragPaintSec) < 0.008) {
                            StartTabAnimTimer(8);
                            return 0;
                        }
                        const float dt = (m_lastTabAnimSec > 0.0)
                            ? static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.001, 0.05))
                            : 0.008f;
                        m_lastDragPaintSec = now_s;
                        m_lastTabAnimSec = now_s;
                        m_dragNeedsFlush = false;
                        auto rs = BuildRenderState();
                        const int target_idx = m_renderer.TabDropIndexForPoint(rs, px, py);
                        if (target_idx >= 0 && target_idx < static_cast<int>(m_tabs->Tabs().size()) &&
                            target_idx != m_dragTabIndex) {
                            m_tabs->MoveTab(m_dragTabIndex, target_idx, false);
                            m_dragTabIndex = target_idx;
                            rs.drag_tab_index = target_idx;
                        }
                        m_renderer.StepTabAnimations(rs, dt);
                        m_renderer.RebuildHitRegions(rs);
                        InvalidateTabStrip();
                        UpdateWindow(m_hwnd);
                        return 0;
                    }
                    return 0;
                }

                if (!m_trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingMouse = true;
                }
                const double hover_now_s = QueryNowSec();
                if (ShouldSkipHoverHitTest(hover_now_s, m_lastHoverHitSec, 0.008)) {
                    return 0;
                }
                m_lastHoverHitSec = hover_now_s;
                const auto hit = m_renderer.HitTestPoint(px, py);
                if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                    m_hover = hit;
                    if (hit.kind == HitKind::Tab && !m_isDraggingTab && m_tabs && hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                        UpdateTooltipText(L"");
                        const auto& t = m_tabs->Tabs()[static_cast<size_t>(hit.index)];
                        const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;
                        const auto st_info = DescribeTabHoverStatus(
                            hit.index == m_tabs->ActiveIndex(), t->is_discarded, t->is_suspended,
                            t->is_pinned, t->is_private, t->is_playing_audio, t->is_muted, acc_rgb);
                        TabHoverCardData card;
                        card.title = t->title.empty() ? L"New Tab" : t->title;
                        const std::string host = ExtractHost(WideToUtf8(t->url));
                        card.host = host.empty() ? t->url : Utf8ToWide(host);
                        card.status_label = Utf8ToWide(st_info.label);
                        card.status_rgb = st_info.color_rgb;
                        card.is_private = t->is_private;
                        card.is_protected = m_tabs->IsTabProtectedFromSleep(t.get());
                        POINT pt = m_config.vertical_tabs_enabled
                            ? POINT{static_cast<LONG>(hit.rect.right + 8.0f), static_cast<LONG>(hit.rect.top)}
                            : POINT{static_cast<LONG>(hit.rect.left), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                        ClientToScreen(m_hwnd, &pt);
                        m_tabHoverCard.Show(m_hInst, m_hwnd, pt.x, pt.y, m_renderer.Metrics().scale, acc_rgb, card);
                    } else {
                        m_tabHoverCard.Hide();
                        if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 && hit.index < static_cast<int>(m_config.bookmarks.size())) {
                        const auto& bm = m_config.bookmarks[static_cast<size_t>(hit.index)];
                        std::wstring tip = bm.title + L" (" + bm.url + L")";
                        UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                        std::wstring tip = m_pinnedBadges[static_cast<size_t>(hit.index)].name + L" (Click to open, Right-click for options)";
                        UpdateTooltipText(tip.c_str());
                        } else if (hit.kind == HitKind::Downloads && m_tabs && m_tabs->LatestDownload()) {
                            const auto* dl = m_tabs->LatestDownload();
                            if (dl->status == DownloadStatus::InProgress || dl->status == DownloadStatus::Paused) {
                                const int pct = static_cast<int>(std::lround(ComputeDownloadProgressFraction(dl->bytes_received, dl->total_bytes, false) * 100.0f));
                                std::wstring tip = L"Downloads - " + dl->filename + (dl->total_bytes > 0 ? (L" (" + std::to_wstring(pct) + L"%)") : L"");
                                UpdateTooltipText(tip.c_str());
                            } else {
                                UpdateTooltipText(m_renderer.TooltipForHit(hit.kind));
                            }
                        } else {
                            UpdateTooltipText(m_renderer.TooltipForHit(hit.kind));
                        }
                    }
                    StartTabAnimTimer();
                    InvalidateAllChrome();
                } else if (wp == kAutoRefreshTimerId) {
                    if (m_tabs && m_tabs->HasAutoRefreshTabs()) {
                        m_tabs->TickAutoRefresh();
                    } else {
                        UpdateAutoRefreshTimer();
                    }
                }
                return 0;
            }

            case WM_CAPTURECHANGED:
                SetDragTimerPrecision(false);
                m_dragNeedsFlush = false;
                m_pressedKind = HitKind::None;
                m_pressedIndex = -1;
                m_dragTabIndex = -1;
                m_dragBookmarkIndex = -1;
                m_dragQuickLinkIndex = -1;
                m_isDraggingTab = false;
                m_isDraggingSplit = false;
                m_isDraggingBookmark = false;
                m_isDraggingQuickLink = false;
                m_dragQuickLinkIndex = -1;
                m_isDraggingQuickLink = false;
                return 0;

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                UpdateTooltipText(L"");
                m_tabHoverCard.Hide();
                if (m_hover.kind != HitKind::None) {
                    m_hover = {};
                    InvalidateAllChrome();
                }
                return 0;

            case WM_RBUTTONUP: {
                if (m_isFullscreen || !m_tabs) return 0;
                const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(m_hwnd, &pt);
                const float sc = m_renderer.Metrics().scale;
                const uint32_t acc = GetAccentPalette(m_config.accent_color).rgb;

                if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
                    hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    const int bm_idx = hit.index;
                    std::vector<DarkContextMenuItem> items = {
                        {1, L"Open in New Tab", L"", false, false, false, false},
                        {2, L"Edit Bookmark...", L"", false, false, false, false},
                        {3, L"Copy Link", L"", false, false, false, false},
                        {0, L"", L"", true, false, false, false},
                        {4, L"Remove Bookmark", L"", false, false, true, false},
                    };
                    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, bm_idx](int cmd) {
                        if (!m_tabs || bm_idx < 0 || bm_idx >= static_cast<int>(m_config.bookmarks.size())) return;
                        if (cmd == 1) {
                            m_tabs->CreateTab(m_config.bookmarks[static_cast<size_t>(bm_idx)].url, false, false);
                        } else if (cmd == 2) {
                            m_editingBookmarkIndex = bm_idx;
                            ShowAddQuickLinkPopup();
                        } else if (cmd == 3) {
                            CopyTextToClipboard(m_hwnd, m_config.bookmarks[static_cast<size_t>(bm_idx)].url);
                            ShowToast(L"Copied bookmark link.");
                        } else if (cmd == 4) {
                            m_config.bookmarks.erase(m_config.bookmarks.begin() + bm_idx);
                            ScheduleConfigSave();
                            m_renderer.MarkHitsDirty();
                            InvalidateAllChrome();
                            m_tabs->PushSnapshotToInternalTabs();
                        }
                    });
                    return 0;
                }
                if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
                    hit.index < static_cast<int>(m_config.quick_links.size())) {
                    const int ql_idx = hit.index;
                    std::vector<DarkContextMenuItem> items = {
                        {1, L"Open in New Tab", L"", false, false, false, false},
                        {4, L"Edit Quick Link...", L"", false, false, false, false},
                        {2, L"Remove Quick Link", L"", false, false, true, false},
                        {0, L"", L"", true, false, false, false},
                        {3, L"Reset Default Quick Links", L"", false, false, false, false},
                    };
                    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, ql_idx](int cmd) {
                        if (!m_tabs) return;
                        if (cmd == 1 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                            m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(ql_idx)].url, true, false);
                        } else if (cmd == 4 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                            m_editingQuickLinkIndex = ql_idx;
                            ShowAddQuickLinkPopup();
                        } else if (cmd == 2 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                            m_config.quick_links.erase(m_config.quick_links.begin() + ql_idx);
                            m_config.quick_links_customized = true;
                            ScheduleConfigSave();
                            RebuildQuickLinkIcons();
                            m_renderer.MarkHitsDirty();
                            InvalidateAllChrome();
                        } else if (cmd == 3) {
                            m_config.quick_links = DefaultQuickLinks();
                            m_config.quick_links_customized = false;
                            ScheduleConfigSave();
                            RebuildQuickLinkIcons();
                            m_renderer.MarkHitsDirty();
                            InvalidateAllChrome();
                        }
                    });
                    return 0;
                }
                if (hit.kind == HitKind::TabGroupPill && !hit.group_name.empty()) {
                    const std::wstring gname = hit.group_name;
                    const uint32_t cur_col = hit.color_rgb ? hit.color_rgb : 0x818CF8u;
                    std::vector<DarkContextMenuItem> items = {
                        {1, L"Rename Group...", L"", false, false, false, false},
                        {2, m_tabs->IsGroupCollapsed(gname) ? L"Expand Group" : L"Collapse Group", L"", false, false, false, false},
                        {0, L"", L"", true, false, false, false},
                        {0, L"GROUP COLOR", L"", false, false, false, true},
                        {10, L"Cyan", L"", false, cur_col == 0x38BDF8u, false, false},
                        {11, L"Indigo", L"", false, cur_col == 0x818CF8u, false, false},
                        {12, L"Emerald", L"", false, cur_col == 0x34D399u, false, false},
                        {13, L"Amber", L"", false, cur_col == 0xF59E0Bu, false, false},
                        {14, L"Rose", L"", false, cur_col == 0xF43F5Eu, false, false},
                        {15, L"Violet", L"", false, cur_col == 0xA855F7u, false, false},
                        {0, L"", L"", true, false, false, false},
                        {3, L"Ungroup Tabs", L"", false, false, false, false},
                        {4, L"Close Group", L"", false, false, true, false},
                    };
                    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, gname](int cmd) {
                        if (!m_tabs) return;
                        if (cmd == 1) {
                            m_renamingGroupName = gname;
                            ShowAddQuickLinkPopup();
                        } else if (cmd == 2) {
                            m_tabs->ToggleGroupCollapse(gname);
                            LayoutControls();
                            InvalidateAllChrome();
                        } else if (cmd == 10) m_tabs->SetTabGroupColor(gname, 0x38BDF8u);
                        else if (cmd == 11) m_tabs->SetTabGroupColor(gname, 0x818CF8u);
                        else if (cmd == 12) m_tabs->SetTabGroupColor(gname, 0x34D399u);
                        else if (cmd == 13) m_tabs->SetTabGroupColor(gname, 0xF59E0Bu);
                        else if (cmd == 14) m_tabs->SetTabGroupColor(gname, 0xF43F5Eu);
                        else if (cmd == 15) m_tabs->SetTabGroupColor(gname, 0xA855F7u);
                        else if (cmd == 3) { m_tabs->UngroupTabs(gname); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 4) { m_tabs->CloseTabGroup(gname); LayoutControls(); InvalidateAllChrome(); }
                    });
                    return 0;
                }
                if (hit.kind == HitKind::ShieldToggle && m_tabs) {
                    m_tabs->ToggleActiveSiteShield();
                    LayoutControls();
                    InvalidateAllChrome();
                    return 0;
                }
                if (hit.kind == HitKind::Bookmark && m_tabs) {
                    m_tabs->ToggleActiveTabBookmark();
                    InvalidateAllChrome();
                    return 0;
                }
                if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                    const auto pe = m_pinnedBadges[static_cast<size_t>(hit.index)];
                    const D2D1_RECT_F badge_rc = hit.rect;
                    std::vector<DarkContextMenuItem> items = {
                        {1, L"Open Extension Popup", L"", false, false, false, false},
                        {4, L"Open in New Tab", L"", false, false, false, false},
                        {0, L"", L"", true, false, false, false},
                        {2, pe.enabled ? L"Disable Extension" : L"Enable Extension", L"", false, false, false, false},
                    };
                    if (IsValidExtensionId(WideToUtf8(pe.id))) {
                        items.push_back({5, L"Repair / Reinstall", L"", false, false, false, false});
                    }
                    items.push_back({3, L"Unpin from Toolbar", L"", false, false, true, false});
                    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, true, sc, acc, std::move(items), [this, pe, badge_rc](int cmd) {
                        if (!m_tabs) return;
                        if (cmd == 1) {
                            auto info = FindExtensionLaunchInfo(pe.id, pe.name);
                            POINT anc{static_cast<LONG>(badge_rc.right), static_cast<LONG>(badge_rc.bottom + 4.0f)};
                            ClientToScreen(m_hwnd, &anc);
                            m_tabs->OpenExtensionPopup(m_hInst, anc.x, anc.y, pe.id, pe.name, pe.enabled, info.url, m_renderer.Metrics().scale);
                        } else if (cmd == 4) {
                            auto info = FindExtensionLaunchInfo(pe.id, pe.name);
                            if (!info.url.empty()) m_tabs->CreateTab(info.url, true, false);
                            else m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                        } else if (cmd == 2) {
                            HandleInternalUiAction("toggle_ext", WideToUtf8(pe.id) + (pe.enabled ? "::0" : "::1"));
                        } else if (cmd == 5) {
                            StartStoreExtensionInstall(WideToUtf8(pe.id), ExtensionStoreKind::ChromeWebStore, true);
                        } else if (cmd == 3) {
                            HandleInternalUiAction("pin_ext", WideToUtf8(pe.id) + "::0");
                        }
                    });
                    return 0;
                }
                if ((hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) &&
                    hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const int tidx = hit.index;
                    const auto& tab = m_tabs->Tabs()[static_cast<size_t>(tidx)];
                    const bool is_split = (m_tabs->SplitTabIndex() == tidx);
                    std::vector<DarkContextMenuItem> items = {
                        {1, tab->is_pinned ? L"Unpin Tab" : L"Pin Tab", L"", false, tab->is_pinned, false, false},
                        {2, tab->is_muted ? L"Unmute Tab" : L"Mute Tab", L"", false, tab->is_muted, false, false},
                        {3, L"Duplicate Tab", L"", false, false, false, false},
                        {8, L"Copy Clean Link", L"Ctrl+Shift+C", false, false, false, false},
                        {17, L"Keep Site Awake (RAM Guard)", L"", false, m_tabs->IsTabProtectedFromSleep(tab.get()), false, false},
                        {7, is_split ? L"Exit Split View" : L"Open in Split View", L"", false, is_split, false, false},
                        {6, L"New InPrivate Tab", L"Ctrl+Shift+N", false, false, false, false},
                        {0, L"", L"", true, false, false, false},
                        {0, L"AUTO-REFRESH", L"", false, false, false, true},
                        {20, L"Off", L"", false, tab->auto_refresh_sec == 0, false, false},
                        {21, L"Every 30 sec", L"", false, tab->auto_refresh_sec == 30, false, false},
                        {22, L"Every 1 min", L"", false, tab->auto_refresh_sec == 60, false, false},
                        {23, L"Every 5 min", L"", false, tab->auto_refresh_sec == 300, false, false},
                        {0, L"", L"", true, false, false, false},
                        {0, L"TAB GROUP", L"", false, false, false, true},
                        {10, L"Work", L"", false, tab->group_name == L"Work", false, false},
                        {11, L"Media", L"", false, tab->group_name == L"Media", false, false},
                        {12, L"Dev", L"", false, tab->group_name == L"Dev", false, false},
                        {13, L"Research", L"", false, tab->group_name == L"Research", false, false},
                    };
                    if (tidx != m_tabs->ActiveIndex() && !tab->is_suspended && !tab->is_internal_page && !tab->is_native_start) {
                        items.push_back({16, L"Put Tab to Sleep", L"", false, false, false, false});
                    }
                    if (!tab->group_name.empty()) {
                        items.push_back({14, L"Toggle Group Collapse", L"", false, false, false, false});
                        items.push_back({15, L"Remove from Group", L"", false, false, false, false});
                    }
                    items.push_back({0, L"", L"", true, false, false, false});
                    items.push_back({4, L"Close Other Tabs", L"", false, false, true, false});
                    items.push_back({5, L"Close Tabs to Right", L"", false, false, true, false});

                    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, tidx](int cmd) {
                        if (!m_tabs || tidx < 0 || tidx >= static_cast<int>(m_tabs->Tabs().size())) return;
                        const auto& t = m_tabs->Tabs()[static_cast<size_t>(tidx)];
                        if (cmd == 1) { m_tabs->ToggleTabPin(tidx); LayoutControls(); }
                        else if (cmd == 2) m_tabs->ToggleTabMute(tidx);
                        else if (cmd == 3) m_tabs->DuplicateTab(tidx);
                        else if (cmd == 4) m_tabs->CloseOtherTabs(tidx);
                        else if (cmd == 5) m_tabs->CloseTabsToRight(tidx);
                        else if (cmd == 6) m_tabs->CreateTab(m_config.home_url, true, true);
                        else if (cmd == 7) { m_tabs->ToggleSplitViewWithTab(tidx); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 8) { CopyTextToClipboard(m_hwnd, Utf8ToWide(StripTrackingParams(WideToUtf8(t->url)))); m_bannerNotice = L"Copied clean link to clipboard."; ShowToast(m_bannerNotice); }
                        else if (cmd == 16) { if (m_tabs->SleepTab(tidx)) ShowToast(L"Tab put to sleep to free RAM."); }
                        else if (cmd == 17) { const bool prot = m_tabs->ToggleSiteProtectedForTab(tidx); ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management."); }
                        else if (cmd == 20) { m_tabs->SetTabAutoRefresh(tidx, 0); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh disabled."); }
                        else if (cmd == 21) { m_tabs->SetTabAutoRefresh(tidx, 30); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 30 sec."); }
                        else if (cmd == 22) { m_tabs->SetTabAutoRefresh(tidx, 60); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 1 min."); }
                        else if (cmd == 23) { m_tabs->SetTabAutoRefresh(tidx, 300); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 5 min."); }
                        else if (cmd == 10) { m_tabs->SetTabGroup(tidx, L"Work", 0x818CF8u); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 11) { m_tabs->SetTabGroup(tidx, L"Media", 0xFB7185u); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 12) { m_tabs->SetTabGroup(tidx, L"Dev", 0x34D399u); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 13) { m_tabs->SetTabGroup(tidx, L"Research", 0xFBBF24u); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 14 && !t->group_name.empty()) { m_tabs->ToggleGroupCollapse(t->group_name); LayoutControls(); InvalidateAllChrome(); }
                        else if (cmd == 15) { m_tabs->ClearTabGroup(tidx); LayoutControls(); InvalidateAllChrome(); }
                    });
                }
                return 0;
            }

            case WM_XBUTTONDOWN: {
                if (m_tabs) {
                    const WORD xbtn = GET_XBUTTON_WPARAM(wp);
                    if (xbtn == XBUTTON1) { m_tabs->GoBack(); return TRUE; }
                    if (xbtn == XBUTTON2) { m_tabs->GoForward(); return TRUE; }
                }
                break;
            }

            case WM_MBUTTONUP: {
                if (m_isFullscreen || !m_tabs) return 0;
                const float mx = static_cast<float>(GET_X_LPARAM(lp));
                const float my = static_cast<float>(GET_Y_LPARAM(lp));
                const auto hit = m_renderer.HitTestPoint(mx, my);
                if (hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) {
                    m_tabs->CloseTab(hit.index);
                    TrimHostWorkingSet();
                } else if (hit.kind == HitKind::NewTab) {
                    m_tabs->ReopenClosedTab();
                } else if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    m_tabs->CreateTab(m_config.bookmarks[static_cast<size_t>(hit.index)].url, false, false);
                } else if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.quick_links.size())) {
                    m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(hit.index)].url, false, false);
                } else if (hit.kind == HitKind::Home) {
                    m_tabs->CreateTab(kNewTabUrlW, false, false);
                } else if (hit.kind == HitKind::Back || hit.kind == HitKind::Forward || hit.kind == HitKind::Reload) {
                    if (m_tabs->ActiveIndex() >= 0) m_tabs->DuplicateTab(m_tabs->ActiveIndex());
                } else if (!m_config.vertical_tabs_enabled && hit.kind == HitKind::None &&
                           my < (m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale) {
                    m_tabs->CreateTab(m_config.home_url, true, false);
                }
                return 0;
            }

            case WM_LBUTTONDBLCLK: {
                if (m_isFullscreen || !m_tabs) return 0;
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                const float dbl_tab_h = (m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale;
                if (!m_config.vertical_tabs_enabled && py < dbl_tab_h && m_renderer.HitTestPoint(px, py).kind == HitKind::None) {
                    m_tabs->CreateTab(m_config.home_url, true, false);
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                const bool was_dragging = m_isDraggingTab || m_isDraggingSplit || m_isDraggingBookmark || m_isDraggingQuickLink;
                m_pressedKind = HitKind::None;
                m_pressedIndex = -1;
                m_dragTabIndex = -1;
                m_dragBookmarkIndex = -1;
                m_isDraggingTab = false;
                m_isDraggingSplit = false;
                m_isDraggingBookmark = false;
                m_dragNeedsFlush = false;
                SetDragTimerPrecision(false);
                if (GetCapture() == m_hwnd) ReleaseCapture();
                if (was_dragging) {
                    m_renderer.RebuildHitRegions(BuildRenderState());
                    StartTabAnimTimer(16);
                    InvalidateTabStrip();
                    return 0;
                }
                if (m_isFullscreen) return 0;
                m_renderer.EnsureHitsFresh(BuildRenderState());

                const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                const bool suppress_toggle = (m_suppressToggleKind != HitKind::None &&
                                              hit.kind == m_suppressToggleKind &&
                                              hit.index == m_suppressToggleIndex);
                m_suppressToggleKind = HitKind::None;
                m_suppressToggleIndex = -1;
                if (suppress_toggle) {
                    InvalidateAllChrome();
                    return 0;
                }
                if (hit.kind == HitKind::Minimize) ShowWindow(m_hwnd, SW_MINIMIZE);
                else if (hit.kind == HitKind::Maximize) ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (hit.kind == HitKind::Close) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true, false);
                else if (hit.kind == HitKind::SidebarCollapse) ToggleSidebarCollapsed();
                else if ((hit.kind == HitKind::TabScrollLeft || hit.kind == HitKind::TabScrollRight) && m_tabs) {
                    RECT wrc{}; GetClientRect(m_hwnd, &wrc);
                    const float max_s = m_renderer.MaxTabScrollX(wrc.right - wrc.left, m_tabs.get());
                    const float step = (hit.kind == HitKind::TabScrollLeft ? -180.0f : 180.0f) * m_renderer.Metrics().scale;
                    m_tabScrollX = ComputeTabStripScrollStep(m_tabScrollX, step, max_s);
                    m_renderer.MarkHitsDirty(); InvalidateAllChrome();
                }
                else if (hit.kind == HitKind::TabClose && m_tabs) m_tabs->CloseTab(hit.index);
                else if (hit.kind == HitKind::TabMute && m_tabs) m_tabs->ToggleTabMute(hit.index);
                else if (hit.kind == HitKind::Tab && m_tabs) m_tabs->ActivateTab(hit.index);
                else if (hit.kind == HitKind::Back && m_tabs) m_tabs->GoBack();
                else if (hit.kind == HitKind::Forward && m_tabs) m_tabs->GoForward();
                else if (hit.kind == HitKind::Reload && m_tabs) m_tabs->ReloadOrStop();
                else if (hit.kind == HitKind::Home && m_tabs) m_tabs->NavigateActive(kNewTabUrlW);
                else if (hit.kind == HitKind::ZoomReset && m_tabs) { m_tabs->ResetZoom(); LayoutControls(); }
                else if (hit.kind == HitKind::Bookmark && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "bookmarks", m_renderer.Metrics().scale);

                } else if (hit.kind == HitKind::Downloads && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "downloads", m_renderer.Metrics().scale);
                } else if ((hit.kind == HitKind::Extensions || hit.kind == HitKind::ExtensionsOverflow) && m_tabs) {
                    RefreshExtensionsAndMaybeDetect(false);
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "extensions", m_renderer.Metrics().scale);

                } else if (hit.kind == HitKind::AppMenu) {
                    m_sounds.Play(UiSoundKind::Click);
                    ShowAppMenuAt(hit.rect);
                } else if ((hit.kind == HitKind::StartSearch || hit.kind == HitKind::UrlBar) && m_urlEdit) {
                    FocusUrlEdit();

                } else if (hit.kind == HitKind::StartQuickLink && m_tabs && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.quick_links.size())) {
                    m_tabs->NavigateActive(m_config.quick_links[static_cast<size_t>(hit.index)].url);
                } else if (hit.kind == HitKind::StartAddQuickLink) {
                    m_editingBookmarkIndex = -1;
                    ShowAddQuickLinkPopup();
                } else if (hit.kind == HitKind::ShieldToggle && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.left + 304.0f * m_renderer.Metrics().scale), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "shield", m_renderer.Metrics().scale);
                } else if (hit.kind == HitKind::TabGroupPill && m_tabs && !hit.group_name.empty()) {
                    m_tabs->ToggleGroupCollapse(hit.group_name);
                    LayoutControls();
                    InvalidateAllChrome();
                } else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_pinnedBadges.size()) && m_tabs) {
                    const auto& pe = m_pinnedBadges[static_cast<size_t>(hit.index)];
                    auto info = FindExtensionLaunchInfo(pe.id, pe.name);
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenExtensionPopup(m_hInst, anc.x, anc.y, pe.id, pe.name, pe.enabled, info.url, m_renderer.Metrics().scale);

                } else if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.bookmarks.size()) && m_tabs) {
                    m_tabs->NavigateActive(m_config.bookmarks[static_cast<size_t>(hit.index)].url);
                } else if (hit.kind == HitKind::UpdateInstall) {
                    StartUpdateDownloadAsync();
                } else if (hit.kind == HitKind::UpdateSettings && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                } else if (hit.kind == HitKind::UpdateDismiss) {
                    m_updateBannerDismissed = true;
                    LayoutControls();
                    InvalidateAllChrome();
                } else if (hit.kind == HitKind::PermAllow && m_tabs) {
                    m_tabs->ResolvePendingPermission(true, true);
                } else if (hit.kind == HitKind::PermOnce && m_tabs) {
                    m_tabs->ResolvePendingPermission(true, false);
                } else if (hit.kind == HitKind::PermBlock && m_tabs) {
                    m_tabs->ResolvePendingPermission(false, true);
                } else if (hit.kind == HitKind::PromptEnable) EnableDetectedAt(0);
                else if (hit.kind == HitKind::PromptDisable) DisableDetectedAt(0);
                else if (hit.kind == HitKind::PromptReview && m_tabs) m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                return 0;
            }

            case WM_COMMAND: {
                const int cid = LOWORD(wp);
                const int code = HIWORD(wp);
                if (cid == kUrlEditId) {
                    if (code == EN_CHANGE) UpdateAutocomplete();
                    else if (code == EN_SETFOCUS) { SyncUrlEditVisibility(); InvalidateAllChrome(); }
                    else if (code == EN_KILLFOCUS) { HideAutocomplete(); SyncUrlEditVisibility(); InvalidateAllChrome(); }
                } else if (cid == kVertFilterEditId) {
                    if (code == EN_CHANGE && m_vertFilterEdit) {
                        wchar_t buf[256]{};
                        GetWindowTextW(m_vertFilterEdit, buf, 256);
                        m_vertTabFilter = buf;
                        m_vertTabScrollY = 0.0f;
                        m_renderer.RebuildHitRegions(BuildRenderState());
                        InvalidateAllChrome();
                    } else if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                        InvalidateAllChrome();
                    }
                }
                return 0;
            }

            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                HWND ctrl = reinterpret_cast<HWND>(lp);
                SetTextColor(hdc, RGB(226, 232, 240));
                if (ctrl == m_vertFilterEdit && m_filterBgBrush) {
                    SetBkColor(hdc, RGB(30, 41, 59));
                    return reinterpret_cast<LRESULT>(m_filterBgBrush);
                }
                SetBkColor(hdc, RGB(34, 48, 71));
                return reinterpret_cast<LRESULT>(m_editBgBrush);
            }

            case WM_XBUTTONUP: {
                if (!m_tabs) return 0;
                const WORD btn = GET_XBUTTON_WPARAM(wp);
                if (btn == XBUTTON1) { m_tabs->GoBack(); return TRUE; }
                if (btn == XBUTTON2) { m_tabs->GoForward(); return TRUE; }
                break;
            }

            case WM_APPCOMMAND: {
                if (!m_tabs) break;
                const int cmd = GET_APPCOMMAND_LPARAM(lp);
                if (cmd == APPCOMMAND_BROWSER_BACKWARD) { m_tabs->GoBack(); return TRUE; }
                if (cmd == APPCOMMAND_BROWSER_FORWARD) { m_tabs->GoForward(); return TRUE; }
                break;
            }

            case WM_TIMER:
                if (wp == kSuspendTimerId && m_tabs) {
                    m_tabs->CheckIdleSuspension();
                    m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
                } else if (wp == kLoadAnimTimerId) {
                    const double now_s = QueryNowSec();
                    const float dt = static_cast<float>(std::clamp(now_s - m_lastLoadAnimSec, 0.004, 0.05));
                    m_lastLoadAnimSec = now_s;
                    const bool loading = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
                    if (!StepNavProgress(m_navAnim, loading, dt)) {
                        KillTimer(m_hwnd, kLoadAnimTimerId);
                        m_loadTimerActive = false;
                    }
                    InvalidateAllChrome();
                } else if (wp == kConfigSaveTimerId) {
                    FlushConfigSave();
                } else if (wp == kSuggestTimerId) {
                    KillTimer(m_hwnd, kSuggestTimerId);
                    const uint64_t gen = m_suggestGen;
                    const std::string q = m_pendingSuggestQuery;
                    if (q.size() >= 2 && m_urlEdit && GetFocus() == m_urlEdit) {
                        GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, gen, q]() {
                            if (!alive->load(std::memory_order_acquire)) return;
                            auto* p = new WebSuggestPayload{gen, q, FetchWebSearchSuggestions(q, 5)};
                            if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_SUGGEST_READY, 0, reinterpret_cast<LPARAM>(p))) {
                                delete p;
                            }
                        });
                    }
                } else if (wp == kTabAnimTimerId) {
                    const double now_s = QueryNowSec();
                    const float dt = static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.004, 0.05));
                    m_lastTabAnimSec = now_s;
                    const float target_sw = static_cast<float>(m_renderer.LeftChromeWidth(m_isFullscreen, m_config.vertical_tabs_enabled, m_config.sidebar_collapsed, m_config.compact_mode));
                    bool sidebar_moving = false;
                    const float prev_sw = m_sidebarAnimW;
                    m_sidebarAnimW = StepSidebarAnimWidth(m_sidebarAnimW, target_sw, dt, sidebar_moving);
                    const bool sw_changed = (std::abs(m_sidebarAnimW - prev_sw) > 0.25f);
                    if (sw_changed) {
                        LayoutControls();
                    }
                    bool update_moving = false;
                    if (m_updateInProgress) {
                        const float target_up = static_cast<float>(std::clamp(m_updatePercent, 0, 100));
                        const float next_up = StepSmoothPercent(m_updateAnimPercent, target_up, dt, 10.0f);
                        if (std::abs(next_up - m_updateAnimPercent) > 0.01f) {
                            m_updateAnimPercent = next_up;
                            update_moving = (std::abs(target_up - m_updateAnimPercent) > 0.15f);
                        }
                    }
                    auto rs_anim = BuildRenderState();
                    if (m_isDraggingTab && m_dragNeedsFlush && m_tabs) {
                        m_dragNeedsFlush = false;
                        m_lastDragPaintSec = now_s;
                        const int target_idx = m_renderer.TabDropIndexForPoint(rs_anim, m_dragPointerX, m_dragPointerY);
                        if (target_idx >= 0 && target_idx < static_cast<int>(m_tabs->Tabs().size()) &&
                            target_idx != m_dragTabIndex) {
                            m_tabs->MoveTab(m_dragTabIndex, target_idx, false);
                            m_dragTabIndex = target_idx;
                            rs_anim.drag_tab_index = target_idx;
                        }
                    }
                    const bool tabs_moving = m_renderer.StepTabAnimations(rs_anim, dt);
                    if (m_isDraggingTab) {
                        m_renderer.RebuildHitRegions(rs_anim);
                    }
                    if (!tabs_moving && !sidebar_moving && !update_moving && !m_isDraggingTab) {
                        KillTimer(m_hwnd, kTabAnimTimerId);
                        m_tabAnimActive = false;
                        m_tabAnimIntervalMs = 0;
                    }
                    if (sidebar_moving || update_moving) {
                        InvalidateAllChrome();
                    } else {
                        InvalidateTabStrip();
                    }
                }
                return 0;

            case WM_APP_INTERNAL_ACTION: {
                std::unique_ptr<PendingInternalAction> act(reinterpret_cast<PendingInternalAction*>(lp));
                if (act) HandleInternalUiAction(act->action, act->value);
                return 0;
            }

            case WM_APP_UPDATE_RESULT: {
                std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lp));
                if (res) {
                    m_lastUpdate = *res;
                    if (m_lastUpdate.update_available) {
                        m_updateBannerDismissed = false;
                        if (!m_updateInProgress) {
                            if (!m_skipAutoUpdate &&
                                ShouldAutoInstallUpdate(kAppVersionUtf8, m_lastUpdate.latest_tag,
                                                        m_config.last_update_attempt_tag,
                                                        m_config.auto_install_updates)) {
                                StartUpdateDownloadAsync();
                            } else if (!m_config.last_update_attempt_tag.empty() &&
                                       m_config.last_update_attempt_tag == m_lastUpdate.latest_tag) {
                                m_lastUpdate.message = L"Previous auto-update to " +
                                                       Utf8ToWide(m_lastUpdate.latest_tag) +
                                                       L" did not finish. Click Update Now to retry.";
                            }
                        }
                    } else if (m_lastUpdate.checked && !m_config.last_update_attempt_tag.empty()) {
                        m_config.last_update_attempt_tag.clear();
                        ScheduleConfigSave();
                    }
                    LayoutControls();
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                }
                return 0;
            }

            case WM_APP_UPDATE_PROGRESS: {
                std::unique_ptr<UpdateProgressInfo> info(reinterpret_cast<UpdateProgressInfo*>(lp));
                if (info) {
                    m_updatePercent = info->percent;
                    m_updateStageText = info->stage_text;
                    if (info->finished) {
                        m_updateInProgress = false;
                        if (info->success) {
                            if (m_tabs) {
                    m_tabs->SaveSessionTabs();
                                m_tabs->FlushDirtyConfig();
                            }
                            FlushConfigSave(true);
                            ReleaseSingleInstanceMutex();
                            DisableJobKillOnCloseForUpdate();
                            if (info->needs_relaunch) {
                                if (!LaunchUpdatedBrowseBai(GetCurrentProcessId())) {
                                    m_updateErrorText = L"Updated files installed, but could not auto-relaunch. Please reopen BrowseBai.";
                                    m_lastUpdate.message = m_updateErrorText;
                                    LayoutControls();
                                    InvalidateAllChrome();
                                    return 0;
                                }
                            }
                            DestroyWindow(m_hwnd);
                            return 0;
                        }
                        m_updateErrorText = info->stage_text;
                        m_lastUpdate.message = info->stage_text;
                        m_bannerNotice = info->stage_text;
                    }
                    if (info->finished) {
                        LayoutControls();
                        InvalidateAllChrome();
                        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                    } else {
                        StartTabAnimTimer();
                        InvalidateAllChrome();
                        const uint64_t now_ms = GetTickCount64();
                        if (m_tabs && (now_ms - m_lastUpdatePushMs) >= 250ULL) {
                            m_lastUpdatePushMs = now_ms;
                            m_tabs->PushSnapshotToInternalTabs();
                        }
                    }
                }
                return 0;
            }

            case WM_APP_EXT_ICONS_READY: {
                std::unique_ptr<std::vector<DecodedExtIcon>> decoded(reinterpret_cast<std::vector<DecodedExtIcon>*>(lp));
                if (decoded && !decoded->empty()) {
                    for (auto& d : *decoded) {
                        for (auto& b : m_pinnedBadges) {
                            if (b.id == d.id) {
                                b.icon_w = d.w;
                                b.icon_h = d.h;
                                b.icon_bgra = std::move(d.bgra);
                                b.icon_gen = ++m_extIconGen;
                                break;
                            }
                        }
                    }
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_APP_QL_ICONS_READY: {
                std::unique_ptr<std::vector<DecodedQuickLinkIcon>> decoded(reinterpret_cast<std::vector<DecodedQuickLinkIcon>*>(lp));
                if (decoded && !decoded->empty()) {
                    for (auto& d : *decoded) {
                        for (auto& b : m_quickLinkIcons) {
                            if (b.host == d.host) {
                                b.icon_w = d.w;
                                b.icon_h = d.h;
                                b.icon_bgra = d.bgra;
                                b.icon_gen = ++m_qlIconGen;
                            }
                        }
                    }
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_APP_SUGGEST_READY: {
                std::unique_ptr<WebSuggestPayload> payload(reinterpret_cast<WebSuggestPayload*>(lp));
                if (payload && payload->gen == m_suggestGen && m_urlEdit && GetFocus() == m_urlEdit && !payload->suggestions.empty()) {
                    const std::string search_tpl = ResolveSearchTemplate(m_config.search_engine, m_config.custom_search_url);
                    std::unordered_set<std::string> seen;
                    for (const auto& it : m_autoItems) {
                        seen.insert(ToLowerAscii(it.title));
                        seen.insert(ToLowerAscii(it.url));
                    }
                    for (const auto& sug : payload->suggestions) {
                        if (m_autoItems.size() >= 7) break;
                        const std::string sl = ToLowerAscii(sug);
                        if (seen.contains(sl)) continue;
                        seen.insert(sl);
                        m_autoItems.push_back({"Search: " + sug, FormatSearchQueryUrl(search_tpl, sug), false});
                    }
                    RenderAutocompleteList();
                }
                return 0;
            }

            case WM_APP_STORE_RESULT: {
                std::unique_ptr<StoreDownloadResult> res(reinterpret_cast<StoreDownloadResult*>(lp));
                if (res && m_tabs) {
                    if (res->ok) {
                        const std::string ext_id_copy = res->extension_id;
                        const auto unpacked_copy = res->unpacked_dir;
                        const bool should_pin = m_autoPinNextExt;
                        m_autoPinNextExt = false;
                        ClearDismissedForExtension(ext_id_copy, "");
                        RememberSavedExtensionFolder(unpacked_copy);
                        ScheduleConfigSave();
                        m_tabs->InstallExtensionFromFolder(unpacked_copy, [this, ext_id_copy, should_pin](bool ok, const std::wstring& msg) {
                            m_bannerNotice = msg;
                            if (ok && m_tabs) {
                                m_tabs->GetInstalledExtensions([this, ext_id_copy, should_pin](std::vector<ExtensionInfo> exts) {
                                    std::wstring installed_name;
                                    std::string installed_id = ext_id_copy;
                                    // Match newly installed extension (by ID or last added) to auto-pin its logo
                                    if (!exts.empty()) {
                                        for (const auto& e : exts) {
                                            if (WideToUtf8(e.id) == ext_id_copy) {
                                                installed_name = e.name;
                                                break;
                                            }
                                        }
                                        if (installed_name.empty()) {
                                            // Find any extension not in m_cachedExtensions
                                            for (const auto& e : exts) {
                                                const bool existed = std::any_of(m_cachedExtensions.begin(), m_cachedExtensions.end(),
                                                    [&](const ExtensionInfo& old_e) { return old_e.id == e.id; });
                                                if (!existed) {
                                                    installed_id = WideToUtf8(e.id);
                                                    installed_name = e.name;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                    m_cachedExtensions = std::move(exts);
                                    DeduplicateInstalledExtensions(installed_id);
                                    if (should_pin && !installed_id.empty() &&
                                        std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), installed_id) == m_config.pinned_extensions.end()) {
                                        m_config.pinned_extensions.push_back(installed_id);
                                        ScheduleConfigSave();
                                    }
                                    SyncNativeMessagingHostsToEdge();
        RebuildPinnedExtensionBadges();
                                    LayoutControls();
                                    InvalidateAllChrome();
                                    if (m_tabs) {
                                        m_tabs->NotifyActiveStorePageInstalled(installed_id, installed_name);
                                        m_tabs->PushSnapshotToInternalTabs();
                                    }
                                });
                            } else {
                                RefreshExtensionsAndMaybeDetect(false);
                            }
                        });
                    } else {
                        m_autoPinNextExt = false;
                        m_bannerNotice = res->message;
                        m_tabs->PushSnapshotToInternalTabs();
                    }
                }
                return 0;
            }

            case WM_APP_DETECT_RESULT: {
                std::unique_ptr<std::vector<DetectedExtension>> found(reinterpret_cast<std::vector<DetectedExtension>*>(lp));
                if (found) {
                    m_detectedExtensions = std::move(*found);
                    if (m_detectedExtensions.empty() && m_bannerNotice == L"Scanning PC for extensions...") {
                        m_bannerNotice = L"No new extensions detected on this PC.";
                    }
                    LayoutControls();
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                }
                return 0;
            }

            case WM_DROPFILES: {
                HDROP hDrop = reinterpret_cast<HDROP>(wp);
                if (hDrop && m_tabs) {
                    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
                    int opened = 0;
                    for (UINT i = 0; i < count && opened < 8; ++i) {
                        const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                        if (len == 0) continue;
                        std::wstring path(len, L'\0');
                        DragQueryFileW(hDrop, i, path.data(), len + 1);
                        const std::string path_u8 = WideToUtf8(path);
                        if (!IsSupportedDroppedFileExt(path_u8)) continue;
                        std::string target_url;
                        if (ToLowerAscii(path_u8).ends_with(".url")) {
                            std::error_code fsec;
                            const auto fsz = std::filesystem::file_size(std::filesystem::path(path), fsec);
                            const size_t to_read = fsec ? 16384u : ClampDroppedUrlFileBytes(static_cast<size_t>(fsz));
                            std::ifstream in(std::filesystem::path(path), std::ios::binary);
                            if (in && to_read > 0) {
                                std::string content(to_read, '\0');
                                in.read(content.data(), static_cast<std::streamsize>(to_read));
                                content.resize(static_cast<size_t>(in.gcount()));
                                target_url = ParseInternetShortcutUrl(content);
                            }
                        } else {
                            target_url = BuildFileUrlFromPath(path_u8);
                        }
                        if (!target_url.empty()) {
                            m_tabs->CreateTab(Utf8ToWide(target_url), opened == 0, false);
                            ++opened;
                        }
                    }
                    if (opened > 0) {
                        ShowToast(opened == 1 ? L"Opened dropped file in a new tab." : L"Opened dropped files in new tabs.");
                    }
                }
                if (hDrop) DragFinish(hDrop);
                return 0;
            }

            case WM_APP_FAVICON_READY: {
                std::unique_ptr<DecodedTabFaviconPayload> fav(reinterpret_cast<DecodedTabFaviconPayload*>(lp));
                if (fav && m_tabs) {
                    m_tabs->ApplyDecodedFavicon(fav->tab_id, fav->w, fav->h, std::move(fav->bgra));
                }
                return 0;
            }

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC dc = BeginPaint(m_hwnd, &ps);
                m_renderer.Paint(dc, BuildRenderState(), &ps.rcPaint);
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_CLOSE:
                if (m_tabs) {
                    m_tabs->SaveSessionTabs();
                    m_tabs->FlushDirtyConfig();
                    FlushConfigSave(true);
                    if (m_config.clear_on_exit && !m_clearingBeforeExit && AllOtherWindowsClosed(this)) {
                        m_clearingBeforeExit = true;
                        m_tabs->ClearBrowsingDataNow([hwnd = m_hwnd](bool) {
                            DestroyWindow(hwnd);
                        });
                        return 0;
                    }
                }
                DestroyWindow(m_hwnd);
                return 0;

            case WM_DESTROY:
                if (m_alive) m_alive->store(false, std::memory_order_release);
                KillTimer(m_hwnd, kSuspendTimerId);
                KillTimer(m_hwnd, kSuggestTimerId);
                if (m_loadTimerActive) KillTimer(m_hwnd, kLoadAnimTimerId);
                SetDragTimerPrecision(false);
                if (m_tabAnimActive) KillTimer(m_hwnd, kTabAnimTimerId);
                if (m_autoRefreshTimerActive) KillTimer(m_hwnd, kAutoRefreshTimerId);
                if (m_hoverPreview) DestroyWindow(m_hoverPreview);
                if (m_qlAddWnd) DestroyWindow(m_qlAddWnd);
                m_appMenu.Hide();
                m_autoPopup.Hide();
                m_tabHoverCard.Hide();
                m_toast.Hide();
                m_ctxMenu.Hide();
                m_quickSwitcher.Hide();
                m_tabs.reset();
                m_renderer.ReleaseResources();
                FlushConfigSave(AllOtherWindowsClosed(this));
                if (m_editBgBrush) { DeleteObject(m_editBgBrush); m_editBgBrush = nullptr; }
                if (m_filterBgBrush) { DeleteObject(m_filterBgBrush); m_filterBgBrush = nullptr; }
                if (m_hoverBgBrush) { DeleteObject(m_hoverBgBrush); m_hoverBgBrush = nullptr; }
                if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
                if (m_qlBgBrush) { DeleteObject(m_qlBgBrush); m_qlBgBrush = nullptr; }
                if (m_qlFieldBrush) { DeleteObject(m_qlFieldBrush); m_qlFieldBrush = nullptr; }
                if (m_qlBorderPen) { DeleteObject(m_qlBorderPen); m_qlBorderPen = nullptr; }
                if (m_qlTitleFont) { DeleteObject(m_qlTitleFont); m_qlTitleFont = nullptr; }
                if (m_qlLabelFont) { DeleteObject(m_qlLabelFont); m_qlLabelFont = nullptr; }
                return 0;

            case WM_NCDESTROY:
                SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
                m_hwnd = nullptr;
                RetireBrowserWindow(this);
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK QuickLinkEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) { self->SaveQuickLinkFromPopup(); return 0; }
            if (wp == VK_ESCAPE) { self->HideAddQuickLinkPopup(); return 0; }
            if (wp == VK_TAB) {
                SetFocus(hwnd == self->m_qlTitleEdit ? self->m_qlUrlEdit : self->m_qlTitleEdit);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origQlEditProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK QuickLinkAddWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
            self->HideAddQuickLinkPopup();
            return 0;
        }
        if (msg == WM_ERASEBKGND) {
            return 1;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float s = self->m_renderer.Metrics().scale;

            FillRect(dc, &rc, self->m_qlBgBrush ? self->m_qlBgBrush : self->m_editBgBrush);

            HGDIOBJ old_pen = SelectObject(dc, self->m_qlBorderPen ? static_cast<HGDIOBJ>(self->m_qlBorderPen) : GetStockObject(DC_PEN));
            HGDIOBJ old_br = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);

            SelectObject(dc, self->m_qlFieldBrush ? self->m_qlFieldBrush : self->m_editBgBrush);
            const int r_px = static_cast<int>(std::lround(10.0f * s));
            RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(78 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(112 * s), r_px, r_px);
            if (self->m_renamingGroupName.empty()) RoundRect(dc, static_cast<int>(18 * s), static_cast<int>(136 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(170 * s), r_px, r_px);
            SelectObject(dc, old_br);
            SelectObject(dc, old_pen);

            SetBkMode(dc, TRANSPARENT);
            HFONT title_font = self->m_qlTitleFont;
            HFONT lbl_font = self->m_qlLabelFont;

            HGDIOBJ old_f = SelectObject(dc, title_font ? title_font : self->m_editFont);
            SetTextColor(dc, RGB(241, 245, 249));
            RECT tr{static_cast<int>(18 * s), static_cast<int>(14 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(36 * s)};
            const wchar_t* hdr_t = !self->m_renamingGroupName.empty() ? L"Rename Tab Group"
                : (self->m_editingBookmarkIndex >= 0 ? L"Edit Bookmark"
                : (self->m_editingQuickLinkIndex >= 0 ? L"Edit Quick Link" : L"Add Start Page Shortcut"));
            DrawTextW(dc, hdr_t, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(dc, lbl_font ? lbl_font : self->m_editFont);
            SetTextColor(dc, RGB(148, 163, 184));
            RECT subr{static_cast<int>(18 * s), static_cast<int>(36 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(54 * s)};
            DrawTextW(dc, !self->m_renamingGroupName.empty() ? L"Update the tab group label  (Enter to save)" : L"Enter details below  (Enter to save)", -1, &subr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SetTextColor(dc, RGB(203, 213, 225));
            RECT l1{static_cast<int>(18 * s), static_cast<int>(58 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(76 * s)};
            DrawTextW(dc, !self->m_renamingGroupName.empty() ? L"Group Name" : L"Name", -1, &l1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            if (self->m_renamingGroupName.empty()) {
                RECT l2{static_cast<int>(18 * s), static_cast<int>(116 * s), rc.right - static_cast<int>(18 * s), static_cast<int>(134 * s)};
                DrawTextW(dc, L"Website URL", -1, &l2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }

            SelectObject(dc, old_f);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (msg == WM_CTLCOLOREDIT) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(226, 232, 240));
            SetBkColor(dc, RGB(35, 47, 68));
            return reinterpret_cast<LRESULT>(self->m_editBgBrush);
        }
        if (msg == WM_DRAWITEM) {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (dis && (dis->CtlID == kQlSaveBtnId || dis->CtlID == kQlCancelBtnId)) {
                HDC dc = dis->hDC;
                RECT r = dis->rcItem;
                const float s = self->m_renderer.Metrics().scale;
                const bool is_save = (dis->CtlID == kQlSaveBtnId);
                const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

                HBRUSH win_bg = CreateSolidBrush(RGB(22, 30, 44));
                FillRect(dc, &r, win_bg);
                DeleteObject(win_bg);

                const auto pal = GetAccentPalette(self->m_config.accent_color);
                const COLORREF acc_rgb = RGB((pal.rgb >> 16) & 0xFF, (pal.rgb >> 8) & 0xFF, pal.rgb & 0xFF);
                HBRUSH btn_br = CreateSolidBrush(is_save ? acc_rgb : (pressed ? RGB(45, 59, 84) : RGB(35, 47, 68)));
                HPEN btn_pen = CreatePen(PS_SOLID, 1, is_save ? acc_rgb : RGB(64, 83, 114));
                HGDIOBJ old_p = SelectObject(dc, btn_pen);
                HGDIOBJ old_b = SelectObject(dc, btn_br);
                const int rad = static_cast<int>(std::lround(10.0f * s));
                RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
                SelectObject(dc, old_b);
                SelectObject(dc, old_p);
                DeleteObject(btn_br);
                DeleteObject(btn_pen);

                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, is_save ? RGB(11, 15, 23) : RGB(226, 232, 240));
                HGDIOBJ old_f = SelectObject(dc, self->m_editFont);
                DrawTextW(dc, is_save ? (self->m_editingBookmarkIndex >= 0 ? L"Save Bookmark" : L"Save Shortcut") : L"Cancel", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, old_f);
                return TRUE;
            }
        }
        if (msg == WM_COMMAND) {
            if (LOWORD(wp) == kQlSaveBtnId) {
                self->SaveQuickLinkFromPopup();
                return 0;
            }
            if (LOWORD(wp) == kQlCancelBtnId) {
                self->HideAddQuickLinkPopup();
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK HoverPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (msg == WM_PAINT && self) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            SetDCBrushColor(dc, RGB(27, 36, 52));
            FillRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetDCBrushColor(dc, RGB(54, 71, 97));
            FrameRect(dc, &rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            HGDIOBJ old_f = SelectObject(dc, self->m_editFont);
            SetTextColor(dc, RGB(203, 213, 225));
            SetBkMode(dc, TRANSPARENT);
            RECT tr{rc.left + 8, rc.top, rc.right - 8, rc.bottom};
            DrawTextW(dc, self->m_hoverPreviewUrl.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, old_f);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_SETFOCUS) {
            const LRESULT res = CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            if ((GetKeyState(VK_LBUTTON) & 0x8000) != 0) {
                self->m_urlSelectAllOnMouseUp = true;
            }
            return res;
        }
        if (msg == WM_LBUTTONUP && self->m_urlSelectAllOnMouseUp) {
            self->m_urlSelectAllOnMouseUp = false;
            const LRESULT res = CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
            DWORD sel_start = 0, sel_end = 0;
            SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_start), reinterpret_cast<LPARAM>(&sel_end));
            // If user clicked without dragging a custom range, select the entire URL
            if (sel_start == sel_end) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
            }
            return res;
        }
        if (msg == WM_KILLFOCUS) {
            self->m_urlSelectAllOnMouseUp = false;
        }
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1 /*Ctrl+A*/) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            const bool ctrl_down = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wp == VK_BACK || wp == VK_DELETE || wp == VK_LEFT || wp == VK_RIGHT ||
                (ctrl_down && (wp == 'V' || wp == 'X' || wp == 'Z'))) {
                self->m_urlSuppressInline = true;
            }
            if (self->m_autoPopup.IsVisible() && self->m_autoPopup.Count() > 0) {
                if (wp == VK_DOWN) {
                    self->m_autoPopup.MoveSelection(+1);
                    return 0;
                }
                if (wp == VK_UP) {
                    self->m_autoPopup.MoveSelection(-1);
                    return 0;
                }
            }
            if (wp == VK_RETURN && self->m_tabs) {
                if (self->AcceptAutocompleteSelection()) return 0;
                self->HideAutocomplete();
                wchar_t buf[2048]{};
                GetWindowTextW(hwnd, buf, 2048);
                self->m_tabs->NavigateActive(buf);
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->HideAutocomplete();
                self->SyncUrlBarFromActiveTab();
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK VertFilterEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                self->ActivateFirstFilteredTab();
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->ClearVertTabFilter();
                self->m_renderer.RebuildHitRegions(self->BuildRenderState());
                self->InvalidateAllChrome();
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origVertFilterProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        BrowserWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<BrowserWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->m_hwnd = hwnd;
        } else {
            self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_urlEdit = nullptr;
    HWND m_vertFilterEdit = nullptr;
    HWND m_tooltip = nullptr;
    HWND m_hoverPreview = nullptr;
    HWND m_qlAddWnd = nullptr;
    HWND m_qlTitleEdit = nullptr;
    HWND m_qlUrlEdit = nullptr;
    WNDPROC m_origQlEditProc = nullptr;
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origFindProc = nullptr;
    WNDPROC m_origVertFilterProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HBRUSH m_filterBgBrush = nullptr;
    HBRUSH m_hoverBgBrush = nullptr;
    HFONT m_editFont = nullptr;
    UINT m_dpi = 96;

    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_isMinimized = false;
    bool m_clearingBeforeExit = false;
    bool m_updateBannerDismissed = false;
    bool m_skipAutoUpdate = false;
    bool m_autoPinNextExt = false;
    bool m_savedExtsRestored = false;
    int m_savedExtsRestoring = 0;
    bool m_extensionsWokenOnStartup = false;
    mutable uint64_t m_cachedRamMb = 0;
    bool m_updateInProgress = false;
    int m_updatePercent = 0;
    float m_updateAnimPercent = 0.0f;
    uint64_t m_lastUpdatePushMs = 0;
    std::wstring m_updateStageText;
    std::wstring m_updateErrorText;
    bool m_tabAnimActive = false;
    bool m_autoRefreshTimerActive = false;
    bool m_configDirty = false;
    bool m_lastPermBannerVisible = false;
    bool m_lastAudibleVisible = false;
    size_t m_lastTabCount = 0;
    bool m_loadTimerActive = false;
    bool m_suppressAutoChange = false;
    bool m_urlSelectAllOnMouseUp = false;
    bool m_isDraggingTab = false;
    bool m_isDraggingSplit = false;
    bool m_lastBlockedBadge = false;
    int m_dragTabIndex = -1;
    float m_dragStartX = 0.0f;
    float m_dragStartY = 0.0f;
    float m_dragPointerX = 0.0f;
    float m_dragPointerY = 0.0f;
    float m_dragGrabOffsetX = 0.0f;
    float m_dragGrabOffsetY = 0.0f;
    double m_lastDragPaintSec = 0.0;
    bool m_dragNeedsFlush = false;
    bool m_dragTimerPrecisionActive = false;
    UINT m_tabAnimIntervalMs = 0;
    double m_lastHoverHitSec = 0.0;
    mutable std::string m_cachedUpdateTagSrc;
    mutable std::wstring m_cachedUpdateTagW;
    mutable std::string m_cachedSearchEngineId;
    mutable std::wstring m_cachedSearchEngineNameW;
    mutable std::wstring m_cachedSecUrlW;
    mutable UrlSecurityKind m_cachedSecKind = UrlSecurityKind::Internal;
    float m_tabScrollX = 0.0f;
    float m_vertTabScrollY = 0.0f;
    float m_sidebarAnimW = 0.0f;
    std::wstring m_vertTabFilter;
    RuntimeScanReport m_runtimeReport;
    NavProgressState m_navAnim{};
    double m_lastLoadAnimSec = 0.0;
    double m_lastTabAnimSec = 0.0;

    LONG m_savedStyle = 0;
    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};

    ChromeRenderer m_renderer;
    AppMenuPopup m_appMenu;
    AutocompletePopup m_autoPopup;
    TabHoverCardPopup m_tabHoverCard;
    ToastPopup m_toast;
    DarkContextMenuPopup m_ctxMenu;
    QuickSwitcherPopup m_quickSwitcher;
    int m_dragBookmarkIndex = -1;
    bool m_isDraggingBookmark = false;
    int m_editingBookmarkIndex = -1;
    int m_editingQuickLinkIndex = -1;
    std::wstring m_renamingGroupName;
    int m_dragQuickLinkIndex = -1;
    bool m_isDraggingQuickLink = false;
    mutable std::wstring m_cachedPermUrlW;
    mutable size_t m_cachedPermCount = 0;
    mutable bool m_cachedSiteHasPerms = false;
    bool m_urlSuppressInline = false;
    bool m_lastShowZoomPill = false;
    UiSoundEngine m_sounds;
    AppConfig& m_config;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    HBRUSH m_qlBgBrush = nullptr;
    HBRUSH m_qlFieldBrush = nullptr;
    HPEN m_qlBorderPen = nullptr;
    HFONT m_qlTitleFont = nullptr;
    HFONT m_qlLabelFont = nullptr;
    mutable std::vector<AutocompleteCandidate> m_autoPoolCache;
    mutable size_t m_autoPoolQlCount = 0;
    mutable size_t m_autoPoolBmCount = 0;
    mutable size_t m_autoPoolHistCount = 0;
    mutable bool m_autoPoolDirty = true;
    std::unique_ptr<TabManager> m_tabs;
    HitRegion m_hover{};
    HitKind m_pressedKind = HitKind::None;
    int m_pressedIndex = -1;
    HitKind m_suppressToggleKind = HitKind::None;
    int m_suppressToggleIndex = -1;

    UpdateCheckResult m_lastUpdate;
    std::wstring m_bannerNotice;
    std::wstring m_lastTooltip;
    std::wstring m_hoverPreviewUrl;
    std::vector<ExtensionInfo> m_cachedExtensions;
    std::vector<DetectedExtension> m_detectedExtensions;
    std::vector<AutocompleteCandidate> m_autoItems;
    std::vector<PinnedExtBadge> m_pinnedBadges;
    std::vector<QuickLinkIconBadge> m_quickLinkIcons;
    uint64_t m_extIconGen = 1;
    uint64_t m_qlIconGen = 1;
    uint64_t m_suggestGen = 0;
    std::string m_pendingSuggestQuery;
};

namespace {

std::unique_ptr<AppConfig> g_sharedConfig;
std::vector<std::unique_ptr<BrowserWindow>> g_windows;
std::vector<std::unique_ptr<BrowserWindow>> g_retiredWindows;

BrowserWindow* FindBrowserWindowByHwnd(HWND hwnd) {
    if (!hwnd) return nullptr;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    for (auto& w : g_windows) {
        if (w && (w->Hwnd() == hwnd || w->Hwnd() == root)) return w.get();
    }
    return nullptr;
}

} // namespace

BrowserWindow* OpenInProcessWindow(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
                                   bool initial_private, std::unique_ptr<BrowserTab> adopted_tab,
                                   const POINT* spawn_screen_pt) {
    if (!g_sharedConfig) {
        g_sharedConfig = std::make_unique<AppConfig>(LoadConfig());
    }
    auto win = std::make_unique<BrowserWindow>(*g_sharedConfig);
    if (!win->Create(hInst, startup_url, skip_auto_update, initial_private, std::move(adopted_tab), spawn_screen_pt)) {
        return nullptr;
    }
    BrowserWindow* raw = win.get();
    g_windows.push_back(std::move(win));
    return raw;
}

void RetireBrowserWindow(BrowserWindow* win) {
    for (auto it = g_windows.begin(); it != g_windows.end(); ++it) {
        if (it->get() == win) {
            g_retiredWindows.push_back(std::move(*it));
            g_windows.erase(it);
            break;
        }
    }
    if (g_windows.empty()) {
        PostQuitMessage(0);
    }
}

size_t GetOpenWindowCount() {
    return std::max<size_t>(1, g_windows.size());
}

bool AllOtherWindowsClosed(const BrowserWindow* self) {
    size_t others = 0;
    for (const auto& w : g_windows) {
        if (w && w.get() != self) ++others;
    }
    return others == 0;
}

int RunAppMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (BrowserWindow* target = FindBrowserWindowByHwnd(msg.hwnd)) {
                if (target->HandleAccelerator(static_cast<UINT>(msg.wParam), ctrl, shift)) {
                    continue;
                }
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (!g_retiredWindows.empty()) {
            g_retiredWindows.clear();
        }
    }
    g_retiredWindows.clear();
    g_windows.clear();
    g_sharedConfig.reset();
    return static_cast<int>(msg.wParam);
}

} // namespace browsebai

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmd_line, int) {
    SetCurrentProcessExplicitAppUserModelID(L"leebayouk.BrowseBai");

    bool force_new_window = false;
    bool skip_auto_update = false;
    uint32_t updated_from_pid = 0;
    std::wstring startup_url;
    if (cmd_line && cmd_line[0]) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            for (int i = 1; i < argc; ++i) {
                std::wstring arg(argv[i]);
                if (arg == L"--new-window") {
                    force_new_window = true;
                } else if (arg == L"--skip-auto-update") {
                    skip_auto_update = true;
                } else if (arg.starts_with(L"--updated-from-pid=")) {
                    updated_from_pid = browsebai::ParseUpdatedFromPidArg(browsebai::WideToUtf8(arg));
                } else if (startup_url.empty() && !arg.starts_with(L"--")) {
                    startup_url = arg;
                }
            }
            LocalFree(argv);
        }
    }

    // If relaunched right after an in-process self-update, wait for the old instance to finish exiting
    if (updated_from_pid != 0 && updated_from_pid != GetCurrentProcessId()) {
        HANDLE hOld = OpenProcess(SYNCHRONIZE, FALSE, updated_from_pid);
        if (hOld) {
            WaitForSingleObject(hOld, 5000);
            CloseHandle(hOld);
        }
    }
    browsebai::CleanupOldUpdateFiles();

    // Single-instance handoff (even --new-window opens an in-process window sharing the WebView2 engine)
    {
        HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\BrowseBaiSingleInstanceMutex");
        if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"BrowseBaiMainWindow", nullptr);
            if (existing) {
                if (force_new_window) {
                    COPYDATASTRUCT cds{};
                    cds.dwData = browsebai::kCopyDataNewWindowMagic;
                    cds.cbData = startup_url.empty() ? 0u : static_cast<DWORD>((startup_url.size() + 1) * sizeof(wchar_t));
                    cds.lpData = startup_url.empty() ? nullptr : const_cast<wchar_t*>(startup_url.c_str());
                    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 1500, nullptr);
                } else if (!startup_url.empty()) {
                    COPYDATASTRUCT cds{};
                    cds.dwData = browsebai::kCopyDataUrlMagic;
                    cds.cbData = static_cast<DWORD>((startup_url.size() + 1) * sizeof(wchar_t));
                    cds.lpData = const_cast<wchar_t*>(startup_url.c_str());
                    SendMessageTimeoutW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 1500, nullptr);
                } else {
                    if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
                    SetForegroundWindow(existing);
                }
                CloseHandle(hMutex);
                return 0;
            }
        }
        browsebai::g_singleInstanceMutex = hMutex;
    }

    // Bind BrowseBai and all child WebView2 processes to a Job Object (with breakaway for updater & Ctrl+N)
    HANDLE hJob = CreateJobObjectW(nullptr, nullptr);
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        if (SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
            if (AssignProcessToJobObject(hJob, GetCurrentProcess())) {
                browsebai::g_appJob = hJob;
            }
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        const auto startup_scan = browsebai::ScanPcRuntimeDependencies();
        if (startup_scan.missing_critical_count > 0) {
            std::wstring rt_msg;
            browsebai::PromptAndInstallMissingRuntimes(startup_scan, nullptr, rt_msg);
        }
    }
    int code = 0;
    if (browsebai::OpenInProcessWindow(hInst, startup_url, skip_auto_update)) {
        code = browsebai::RunAppMessageLoop();
    }
    browsebai::ShutdownGlobalWorkers();
    browsebai::TabManager::ReleaseSharedEnvironment();
    browsebai::ReleaseSharedD2DFactories();
    CoUninitialize();
    browsebai::ReleaseSingleInstanceMutex();
    browsebai::g_appJob = nullptr;
    if (hJob) CloseHandle(hJob);
    return code;
}
