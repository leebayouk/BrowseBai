#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "app_menu.hpp"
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

constexpr ULONG_PTR kCopyDataUrlMagic = 0x42425552u; // "BBUR"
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
constexpr int kUrlEditId = 2001;
constexpr int kFindEditId = 2002;
constexpr int kAutoCompleteId = 2003;
constexpr int kTabSwitchEditId = 2004;
constexpr int kTabSwitchListId = 2005;
constexpr int kQlTitleEditId = 2006;
constexpr int kQlUrlEditId = 2007;
constexpr int kQlSaveBtnId = 2008;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_STORE_RESULT = WM_APP + 12;
constexpr UINT WM_APP_DETECT_RESULT = WM_APP + 13;
constexpr UINT WM_APP_INTERNAL_ACTION = WM_APP + 14;
constexpr UINT WM_APP_UPDATE_PROGRESS = WM_APP + 15;
constexpr UINT WM_APP_EXT_ICONS_READY = WM_APP + 16;
constexpr UINT WM_APP_QL_ICONS_READY = WM_APP + 17;
constexpr UINT WM_APP_SUGGEST_READY = WM_APP + 18;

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


void SetHostEcoQoS(bool enable) {
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pts.StateMask = enable ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pts, sizeof(pts));
}

void TrimHostWorkingSet() {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

bool IsClickableHit(HitKind k) {
    return k != HitKind::None;
}

} // namespace

class BrowserWindow {
public:
    bool Create(HINSTANCE hInst, const std::wstring& startup_url = L"", bool skip_auto_update = false) {
        m_skipAutoUpdate = skip_auto_update;
        m_hInst = hInst;
        m_config = LoadConfig();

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

        WNDCLASSEXW tswc{};
        tswc.cbSize = sizeof(tswc);
        tswc.lpfnWndProc = TabSwitchWndProc;
        tswc.hInstance = hInst;
        tswc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        tswc.lpszClassName = L"BrowseBaiTabSwitcher";
        RegisterClassExW(&tswc);

        WNDCLASSEXW qlwc{};
        qlwc.cbSize = sizeof(qlwc);
        qlwc.lpfnWndProc = QuickLinkAddWndProc;
        qlwc.hInstance = hInst;
        qlwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        qlwc.lpszClassName = L"BrowseBaiQuickLinkAdd";
        RegisterClassExW(&qlwc);

        m_hwnd = CreateWindowExW(
            0, wc.lpszClassName, L"BrowseBai",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1280, 820,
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

        m_renderer.Initialize(m_hwnd, m_dpi);
        ApplyAccentColor();
        CreateChildControls();
        CreateTooltipControl();
        CreateHoverPreviewWindow();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config);
        m_tabs->Initialize(
            [this](bool sync_url) {
                const bool dl_now = m_tabs->HasActiveDownloadBar();
                const bool perm_now = (m_tabs->ActivePermissionPrompt() != nullptr);
                const bool aud_now = m_tabs->HasAnyAudibleTab();
                const size_t tab_n = m_tabs->Tabs().size();
                const bool blk_pos = (m_tabs->ActiveTabBlockedCount() > 0);
                if (dl_now != m_lastDownloadBarVisible || perm_now != m_lastPermBannerVisible ||
                    aud_now != m_lastAudibleVisible || tab_n != m_lastTabCount || blk_pos != m_lastBlockedBadge) {
                    m_lastDownloadBarVisible = dl_now;
                    m_lastPermBannerVisible = perm_now;
                    m_lastAudibleVisible = aud_now;
                    m_lastTabCount = tab_n;
                    m_lastBlockedBadge = blk_pos;
                    LayoutControls();
                    StartTabAnimTimer();
                } else {
                    m_renderer.MarkHitsDirty();
                }
                UpdateLoadingTimer();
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
            [this](int cur, int tot) {
                m_findCurrent = cur;
                m_findTotal = tot;
                InvalidateAllChrome();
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
            startup_url);

        SyncNativeMessagingHostsToEdge();
        RebuildPinnedExtensionBadges();
        RebuildQuickLinkIcons();
        m_updateErrorText = ConsumeLastUpdateErrorLog();
        if (!m_updateErrorText.empty()) {
            m_bannerNotice = L"Previous update failed: " + m_updateErrorText;
        }
        StartUpdateCheckAsync(false);

        SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
        ShowWindow(m_hwnd, SW_SHOWMAXIMIZED);
        UpdateWindow(m_hwnd);
        LayoutControls();
        return true;
    }

    int RunLoop() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN) {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (HandleAccelerator(static_cast<UINT>(msg.wParam), ctrl, shift)) {
                    continue;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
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

    void StartTabAnimTimer() {
        if (!m_tabAnimActive && !m_isMinimized && m_hwnd) {
            m_lastTabAnimSec = QueryNowSec();
            SetTimer(m_hwnd, kTabAnimTimerId, 16, nullptr);
            m_tabAnimActive = true;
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
        m_updateStageText = L"Starting BrowseBai " + Utf8ToWide(m_lastUpdate.latest_tag) + L" update...";
        LayoutControls();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();

        auto info = m_lastUpdate;
        std::thread([hwnd = m_hwnd, info]() {
            std::wstring status;
            DownloadAndApplyUpdate(info, status, [hwnd](const UpdateProgressInfo& p) {
                auto* copy = new UpdateProgressInfo(p);
                if (!PostMessageW(hwnd, WM_APP_UPDATE_PROGRESS, 0, reinterpret_cast<LPARAM>(copy))) {
                    delete copy;
                }
            });
        }).detach();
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

        std::thread([hwnd = m_hwnd, url_or_id, store]() {
            auto* res = new StoreDownloadResult(DownloadExtensionFromStore(url_or_id, store));
            if (!PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        }).detach();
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
            std::thread([hwnd = m_hwnd, items = std::move(to_decode)]() {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                auto* decoded = new std::vector<DecodedExtIcon>();
                for (const auto& [id, name] : items) {
                    DecodedExtIcon d;
                    d.id = id;
                    if (LoadExtensionIconPbgra(id, name, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                CoUninitialize();
                if (!PostMessageW(hwnd, WM_APP_EXT_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            }).detach();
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
            std::thread([hwnd = m_hwnd, hosts = std::move(to_fetch)]() {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                auto* decoded = new std::vector<DecodedQuickLinkIcon>();
                for (const auto& host : hosts) {
                    DecodedQuickLinkIcon d;
                    d.host = host;
                    if (LoadQuickLinkFaviconPbgra(host, d.w, d.h, d.bgra)) {
                        decoded->push_back(std::move(d));
                    }
                }
                CoUninitialize();
                if (!PostMessageW(hwnd, WM_APP_QL_ICONS_READY, 0, reinterpret_cast<LPARAM>(decoded))) {
                    delete decoded;
                }
            }).detach();
        }
    }

    void ClearDismissedForExtension(const std::string& ext_id, const std::string& ext_name) {
        if (!ext_id.empty()) m_config.dismissed_extensions.erase("id:" + ToLowerAscii(ext_id));
        if (!ext_name.empty()) m_config.dismissed_extensions.erase("name:" + ToLowerAscii(ext_name));
    }

    bool ShowZoomPill() const {
        return m_tabs && std::abs(m_tabs->ActiveZoomFactor() - 1.0) > 0.01;
    }

    ChromeRenderState BuildRenderState() const {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        ChromeRenderState st;
        st.width = std::max<int>(320, rc.right - rc.left);
        st.height = std::max<int>(200, rc.bottom - rc.top);
        st.is_fullscreen = m_isFullscreen;
        st.find_visible = m_findVisible;
        st.show_bookmarks_bar = m_config.show_bookmarks_bar;
        st.bookmarks = &m_config.bookmarks;
        st.has_update_banner = HasUpdateBanner();
        st.update_in_progress = m_updateInProgress;
        st.update_percent = m_updatePercent;
        st.update_tag = Utf8ToWide(m_lastUpdate.latest_tag);
        st.update_stage_text = m_updateStageText;
        st.update_error_text = m_updateErrorText;
        st.has_perm_banner = HasPermissionBanner();
        if (const auto* perm = m_tabs ? m_tabs->ActivePermissionPrompt() : nullptr) {
            st.perm_prompt_text = perm->display_label;
        }
        st.has_audible_tab = (m_tabs && m_tabs->HasAnyAudibleTab());
        st.all_audible_muted = (m_tabs && m_tabs->AreAllAudibleMuted());
        st.has_prompt_bar = HasExtensionPromptBar();
        st.pinned_extensions = &m_pinnedBadges;
        st.has_download_bar = (m_tabs && m_tabs->HasActiveDownloadBar());
        st.update_available = m_lastUpdate.update_available;
        st.active_bookmarked = (m_tabs && m_tabs->IsActiveTabBookmarked());
        st.show_zoom_pill = ShowZoomPill();
        st.url_focused = (m_urlEdit && GetFocus() == m_urlEdit);
        st.active_zoom = m_tabs ? m_tabs->ActiveZoomFactor() : 1.0;
        st.tab_scroll_x = m_tabScrollX;
        st.nav_progress = m_navAnim.progress;
        st.nav_progress_alpha = m_navAnim.alpha;
        st.nav_progress_shimmer = m_navAnim.shimmer;
        st.active_ext_popup_id = m_tabs ? m_tabs->ActiveExtensionPopupId() : L"";
        st.find_current = m_findCurrent;
        st.find_total = m_findTotal;
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
            st.url_security = ClassifyUrlSecurity(WideToUtf8(tab->url));
        }
        st.shield_enabled = !m_tabs || m_tabs->IsActiveSiteShieldEnabled();
        st.blocked_count = m_tabs ? m_tabs->ActiveTabBlockedCount() : 0;
        st.has_split_view = (m_tabs && m_tabs->HasSplitView());
        st.split_divider_x = m_tabs ? m_tabs->SplitDividerX() : 0;
        st.show_native_start = (m_tabs && m_tabs->IsActiveTabNativeStart() && !st.has_split_view);
        st.search_engine_name = Utf8ToWide(std::string(GetSearchEngineName(m_config.search_engine)));
        st.quick_links = &m_config.quick_links;
        st.quick_link_icons = &m_quickLinkIcons;
        st.hover_url = m_hoverPreviewUrl;
        st.hover = m_hover;
        st.tabs = m_tabs.get();
        st.detected_extensions = &m_detectedExtensions;
        return st;
    }

    void ApplyAccentColor() {
        const auto pal = GetAccentPalette(m_config.accent_color);
        m_renderer.SetAccentRgb(pal.rgb);
        const BYTE r = static_cast<BYTE>((pal.rgb >> 16) & 0xFF);
        const BYTE g = static_cast<BYTE>((pal.rgb >> 8) & 0xFF);
        const BYTE b = static_cast<BYTE>(pal.rgb & 0xFF);
        if (m_acAccentBrush) DeleteObject(m_acAccentBrush);
        m_acAccentBrush = CreateSolidBrush(RGB(r, g, b));
    }

    void ScheduleConfigSave() {
        m_configDirty = true;
        if (m_hwnd) {
            SetTimer(m_hwnd, kConfigSaveTimerId, 500, nullptr);
        }
    }

    void FlushConfigSave() {
        if (m_hwnd) KillTimer(m_hwnd, kConfigSaveTimerId);
        if (m_configDirty) {
            m_configDirty = false;
            SaveConfig(m_config);
        }
    }

    void LaunchNewWindow() {
        wchar_t exe_buf[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            std::wstring cmd = L"\"" + std::wstring(exe_buf) + L"\" --new-window";
            if (CreateProcessW(exe_buf, cmd.data(), nullptr, nullptr, FALSE,
                               CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            } else {
                ShellExecuteW(nullptr, L"open", exe_buf, nullptr, nullptr, SW_SHOWNORMAL);
            }
        }
    }

    void SaveCurrentPageDialog() {
        if (!m_tabs) return;
        const auto* tab = m_tabs->ActiveTab();
        std::wstring def_name = (tab && !tab->title.empty()) ? (tab->title + L".html") : L"page.html";
        for (wchar_t& c : def_name) {
            if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') {
                c = L'_';
            }
        }
        const auto path = BrowseSaveHtml(m_hwnd, L"Save Page As HTML", def_name.c_str());
        if (path.empty()) return;
        m_tabs->SaveActivePageToFile(path, [this](bool ok) {
            m_bannerNotice = ok ? L"Page saved successfully." : L"Could not save page HTML.";
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        });
    }

    void ShowAppMenuAt(const D2D1_RECT_F& btn_rect) {
        if (m_appMenu.IsVisible()) {
            m_appMenu.Hide();
            return;
        }
        POINT pt{static_cast<LONG>(btn_rect.right), static_cast<LONG>(btn_rect.bottom + 4.0f)};
        ClientToScreen(m_hwnd, &pt);

        AppMenuState st;
        st.bookmarks_bar_visible = m_config.show_bookmarks_bar;
        st.update_available = m_lastUpdate.update_available;
        st.has_audible_tab = (m_tabs && m_tabs->HasAnyAudibleTab());
        st.all_audible_muted = (m_tabs && m_tabs->AreAllAudibleMuted());
        st.split_view_active = (m_tabs && m_tabs->HasSplitView());
        st.combined_ram_bytes = QueryCombinedJobRamBytes();
        st.zoom_percent = static_cast<int>(std::lround((m_tabs ? m_tabs->ActiveZoomFactor() : 1.0) * 100.0));
        st.dpi_scale = m_renderer.Metrics().scale;
        st.accent_rgb = GetAccentPalette(m_config.accent_color).rgb;

        m_appMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, st, [this](AppMenuCommand cmd) {
            HandleAppMenuCommand(cmd);
        });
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
            case AppMenuCommand::FindInPage:
                SetFindBarVisible(true);
                break;
            case AppMenuCommand::SavePage:
                SaveCurrentPageDialog();
                break;
            case AppMenuCommand::CaptureScreenshot:
                TriggerScreenshotCapture();
                break;
            case AppMenuCommand::ToggleReaderMode:
                m_tabs->ToggleActiveReaderMode();
                break;
            case AppMenuCommand::TabSwitcher:
                ShowTabSwitcher();
                break;
            case AppMenuCommand::SplitView:
                m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
                LayoutControls();
                InvalidateAllChrome();
                break;
            case AppMenuCommand::SleepBackgroundTabs:
                m_tabs->SleepAllBackgroundTabs();
                TrimHostWorkingSet();
                InvalidateAllChrome();
                break;
            case AppMenuCommand::PictureInPicture:
                m_tabs->TriggerActivePictureInPicture();
                break;
            case AppMenuCommand::ToggleMuteAll:
                m_tabs->ToggleMuteAllAudibleTabs();
                break;
            case AppMenuCommand::CheckUpdates:
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                StartUpdateCheckAsync(true);
                break;
            case AppMenuCommand::DevTools:
                m_tabs->OpenDevTools();
                break;
            case AppMenuCommand::ViewSource:
                m_tabs->ViewPageSource();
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
        const int pw = static_cast<int>(std::lround(360.0f * s));
        const int ph = static_cast<int>(std::lround(142.0f * s));
        if (!m_qlAddWnd) {
            m_qlAddWnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                L"BrowseBaiQuickLinkAdd", L"Add Quick Link",
                WS_POPUP | WS_BORDER,
                0, 0, pw, ph,
                m_hwnd, nullptr, m_hInst, this);
            if (!m_qlAddWnd) return;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(m_qlAddWnd, 20, &dark, sizeof(dark));
            DWORD corner = 2;
            DwmSetWindowAttribute(m_qlAddWnd, 33, &corner, sizeof(corner));

            m_qlTitleEdit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(14 * s), static_cast<int>(16 * s), pw - static_cast<int>(28 * s), static_cast<int>(26 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlTitleEditId)), m_hInst, nullptr);
            SendMessageW(m_qlTitleEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlTitleEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Site name (e.g. YouTube)"));
            SetWindowLongPtrW(m_qlTitleEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origQlEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_qlTitleEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc)));

            m_qlUrlEdit = CreateWindowExW(
                WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(14 * s), static_cast<int>(52 * s), pw - static_cast<int>(28 * s), static_cast<int>(26 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlUrlEditId)), m_hInst, nullptr);
            SendMessageW(m_qlUrlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_qlUrlEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"https://example.com"));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetWindowLongPtrW(m_qlUrlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuickLinkEditProc));

            HWND save_btn = CreateWindowExW(
                0, L"BUTTON", L"Save Quick Link",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                pw - static_cast<int>(134 * s), static_cast<int>(92 * s), static_cast<int>(120 * s), static_cast<int>(30 * s),
                m_qlAddWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQlSaveBtnId)), m_hInst, nullptr);
            SendMessageW(save_btn, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        }
        RECT rc{};
        GetWindowRect(m_hwnd, &rc);
        const int x = rc.left + std::max<int>(12, ((rc.right - rc.left) - pw) / 2);
        const int y = rc.top + std::max<int>(90, ((rc.bottom - rc.top) - ph) / 2);
        SetWindowTextW(m_qlTitleEdit, L"");
        SetWindowTextW(m_qlUrlEdit, L"");
        SetWindowPos(m_qlAddWnd, HWND_TOPMOST, x, y, pw, ph, SWP_SHOWWINDOW);
        SetForegroundWindow(m_qlAddWnd);
        SetFocus(m_qlTitleEdit);
    }

    void SaveQuickLinkFromPopup() {
        if (!m_qlTitleEdit || !m_qlUrlEdit) return;
        wchar_t tbuf[256]{}, ubuf[512]{};
        GetWindowTextW(m_qlTitleEdit, tbuf, 256);
        GetWindowTextW(m_qlUrlEdit, ubuf, 512);
        const std::string raw_url = WideToUtf8(ubuf);
        if (raw_url.empty()) {
            HideAddQuickLinkPopup();
            return;
        }
        const std::string url = NormalizeAddressInput(raw_url, GetSearchEngineTemplate(m_config.search_engine));
        const std::wstring title = tbuf[0] ? std::wstring(tbuf) : Utf8ToWide(url);
        m_config.quick_links.push_back({title, Utf8ToWide(url)});
        m_config.quick_links_customized = true;
        ScheduleConfigSave();
        RebuildQuickLinkIcons();
        HideAddQuickLinkPopup();
        m_renderer.MarkHitsDirty();
        InvalidateAllChrome();
    }

    void TriggerScreenshotCapture() {
        if (!m_tabs) return;
        m_tabs->CaptureActiveTabScreenshot([this](bool, const std::wstring& msg) {
            m_bannerNotice = msg;
            InvalidateAllChrome();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        });
    }

    void CheckAutoGamingMode() {
        if (!m_config.auto_gaming_mode) {
            if (m_gamingModeActive) {
                m_gamingModeActive = false;
                if (!m_isMinimized) SetHostEcoQoS(false);
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
        if (FAILED(SHQueryUserNotificationState(&quns))) return;
        const bool want_gaming = ShouldEngageGamingMode(static_cast<int>(quns), m_config.auto_gaming_mode);
        if (want_gaming && !m_gamingModeActive) {
            m_gamingModeActive = true;
            if (m_tabs) m_tabs->SleepAllBackgroundTabs();
            SetHostEcoQoS(true);
            TrimHostWorkingSet();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        } else if (!want_gaming && m_gamingModeActive) {
            m_gamingModeActive = false;
            if (!m_isMinimized) SetHostEcoQoS(false);
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        }
    }

    void HideTabSwitcher() {
        if (m_tabSwitchWnd && IsWindowVisible(m_tabSwitchWnd)) {
            ShowWindow(m_tabSwitchWnd, SW_HIDE);
        }
        m_tabSwitchIndices.clear();
    }

    void RefreshTabSwitcherList() {
        if (!m_tabSwitchList || !m_tabs) return;
        wchar_t qbuf[256]{};
        if (m_tabSwitchEdit) GetWindowTextW(m_tabSwitchEdit, qbuf, 256);
        std::string q = ToLowerAscii(WideToUtf8(qbuf));

        SendMessageW(m_tabSwitchList, LB_RESETCONTENT, 0, 0);
        m_tabSwitchIndices.clear();
        for (int i = 0; i < static_cast<int>(m_tabs->Tabs().size()); ++i) {
            const auto& t = m_tabs->Tabs()[static_cast<size_t>(i)];
            const std::string tl = ToLowerAscii(WideToUtf8(t->title));
            const std::string ul = ToLowerAscii(WideToUtf8(t->url));
            if (!q.empty() && tl.find(q) == std::string::npos && ul.find(q) == std::string::npos) {
                continue;
            }
            m_tabSwitchIndices.push_back(i);
            std::wstring row = (t->is_suspended ? L"[zZ] " : L"") + t->title + L"  -  " + t->url;
            SendMessageW(m_tabSwitchList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }

        struct QuickCmd {
            int code;
            const char* key;
            const wchar_t* label;
        };
        static constexpr QuickCmd kCmds[] = {
            {-1, "screenshot capture png", L"> Capture Screenshot (Ctrl+Shift+X)"},
            {-2, "reader mode article",    L"> Toggle Reader Mode (Ctrl+Alt+R)"},
            {-3, "sleep ram memory trim",  L"> Sleep Background Tabs & Trim RAM"},
            {-4, "shield ad block toggle", L"> Toggle Ad & Tracker Shield"},
            {-5, "settings preferences",   L"> Open Settings (Ctrl+,)"},
            {-6, "extensions store",       L"> Open Extensions"},
        };
        for (const auto& c : kCmds) {
            if (!q.empty() && std::string_view(c.key).find(q) == std::string_view::npos &&
                ToLowerAscii(WideToUtf8(c.label)).find(q) == std::string::npos) {
                continue;
            }
            m_tabSwitchIndices.push_back(c.code);
            SendMessageW(m_tabSwitchList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.label));
        }

        if (!m_tabSwitchIndices.empty()) {
            SendMessageW(m_tabSwitchList, LB_SETCURSEL, 0, 0);
        }
    }

    void ShowTabSwitcher() {
        if (!m_tabs) return;
        const float s = m_renderer.Metrics().scale;
        const int sw = static_cast<int>(std::lround(460.0f * s));
        const int sh = static_cast<int>(std::lround(310.0f * s));

        if (!m_tabSwitchWnd) {
            m_tabSwitchWnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                L"BrowseBaiTabSwitcher", L"Switch Tab",
                WS_POPUP | WS_BORDER,
                0, 0, sw, sh,
                m_hwnd, nullptr, m_hInst, this);
            if (!m_tabSwitchWnd) return;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(m_tabSwitchWnd, 20, &dark, sizeof(dark));
            DWORD corner = 2 /*DWMWCP_ROUND*/;
            DwmSetWindowAttribute(m_tabSwitchWnd, 33, &corner, sizeof(corner));

            m_tabSwitchEdit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                static_cast<int>(12.0f * s), static_cast<int>(10.0f * s),
                sw - static_cast<int>(24.0f * s), static_cast<int>(24.0f * s),
                m_tabSwitchWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTabSwitchEditId)), m_hInst, nullptr);
            SendMessageW(m_tabSwitchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SetWindowLongPtrW(m_tabSwitchEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origTabSwitchEditProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(m_tabSwitchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TabSwitchEditProc)));

            m_tabSwitchList = CreateWindowExW(
                0, L"LISTBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                static_cast<int>(8.0f * s), static_cast<int>(42.0f * s),
                sw - static_cast<int>(16.0f * s), sh - static_cast<int>(50.0f * s),
                m_tabSwitchWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTabSwitchListId)), m_hInst, nullptr);
            SendMessageW(m_tabSwitchList, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        }

        RECT rc{};
        GetWindowRect(m_hwnd, &rc);
        const int x = rc.left + std::max<int>(12, ((rc.right - rc.left) - sw) / 2);
        const int y = rc.top + static_cast<int>(std::lround(90.0f * s));
        SetWindowTextW(m_tabSwitchEdit, L"");
        RefreshTabSwitcherList();
        SetWindowPos(m_tabSwitchWnd, HWND_TOPMOST, x, y, sw, sh, SWP_SHOWWINDOW);
        SetForegroundWindow(m_tabSwitchWnd);
        SetFocus(m_tabSwitchEdit);
    }

    void ActivateSelectedSwitcherTab() {
        if (!m_tabSwitchList || !m_tabs) return;
        const int sel = static_cast<int>(SendMessageW(m_tabSwitchList, LB_GETCURSEL, 0, 0));
        if (sel >= 0 && static_cast<size_t>(sel) < m_tabSwitchIndices.size()) {
            const int target_idx = m_tabSwitchIndices[static_cast<size_t>(sel)];
            HideTabSwitcher();
            if (target_idx >= 0) {
                m_tabs->ActivateTab(target_idx);
            } else if (target_idx == -1) {
                TriggerScreenshotCapture();
            } else if (target_idx == -2) {
                m_tabs->ToggleActiveReaderMode();
            } else if (target_idx == -3) {
                HandleInternalUiAction("sleep_trim_ram", "");
            } else if (target_idx == -4) {
                m_tabs->ToggleActiveSiteShield();
                LayoutControls();
                InvalidateAllChrome();
            } else if (target_idx == -5) {
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
            } else if (target_idx == -6) {
                RefreshExtensionsAndMaybeDetect(false);
                m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
            }
        } else {
            HideTabSwitcher();
        }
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

    void CreateChildControls() {
        m_editBgBrush = CreateSolidBrush(RGB(23, 31, 46));
        m_hoverBgBrush = CreateSolidBrush(RGB(20, 26, 36));
        m_acSelBgBrush = CreateSolidBrush(RGB(30, 39, 56));
        m_acAccentBrush = CreateSolidBrush(RGB(56, 189, 248));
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

        m_findEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            100, 88, 220, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFindEditId)), m_hInst, nullptr);
        SendMessageW(m_findEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_findEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origFindProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_findEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(FindEditProc)));

        // Floating autocomplete dropdown popup above WebView2
        m_autoList = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"LISTBOX", L"",
            WS_POPUP | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            0, 0, 400, 140,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kAutoCompleteId)), m_hInst, nullptr);
        SendMessageW(m_autoList, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    }

    void RecreateEditFonts() {
        if (m_editFont) DeleteObject(m_editFont);
        const int font_h = -static_cast<int>(std::lround(15.0f * m_renderer.Metrics().scale));
        m_editFont = CreateFontW(font_h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (m_urlEdit) SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        if (m_findEdit) SendMessageW(m_findEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        if (m_autoList) SendMessageW(m_autoList, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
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
        const int bot_h = m_renderer.BottomChromeHeight(m_isFullscreen, m_tabs && m_tabs->HasActiveDownloadBar());
        const int pill_h = static_cast<int>(std::lround(24.0f * s));
        const int max_w = std::min<int>(static_cast<int>(std::lround(520.0f * s)), (rc.right - rc.left) - 24);
        const int est_w = std::clamp(static_cast<int>(status_url.size() * 7.2f * s) + 20, 80, std::max<int>(80, max_w));

        POINT pt{8, rc.bottom - bot_h - pill_h - 6};
        ClientToScreen(m_hwnd, &pt);
        SetWindowPos(m_hoverPreview, HWND_TOP, pt.x, pt.y, est_w, pill_h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(m_hoverPreview, nullptr, TRUE);
    }

    void HideAutocomplete() {
        if (m_autoList && IsWindowVisible(m_autoList)) {
            ShowWindow(m_autoList, SW_HIDE);
        }
        m_autoItems.clear();
    }

    void RenderAutocompleteList() {
        if (!m_urlEdit || !m_autoList) return;
        SendMessageW(m_autoList, LB_RESETCONTENT, 0, 0);
        if (m_autoItems.empty()) {
            HideAutocomplete();
            return;
        }

        for (const auto& item : m_autoItems) {
            std::wstring row;
            if (item.is_bookmark) {
                row = L"[*] " + Utf8ToWide(item.title.empty() ? item.url : (item.title + "  -  " + item.url));
            } else if (item.url.starts_with("http://") || item.url.starts_with("https://")) {
                row = L"    " + Utf8ToWide(item.title.empty() ? item.url : (item.title + "  -  " + item.url));
            } else {
                row = L"    " + Utf8ToWide(item.title);
            }
            SendMessageW(m_autoList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        }

        RECT edit_rc{};
        GetWindowRect(m_urlEdit, &edit_rc);
        const float s = m_renderer.Metrics().scale;
        const int row_h = static_cast<int>(std::lround(38.0f * s));
        SendMessageW(m_autoList, LB_SETITEMHEIGHT, 0, row_h);
        const int list_h = static_cast<int>(m_autoItems.size()) * row_h + 6;
        SetWindowPos(m_autoList, HWND_TOPMOST,
                     edit_rc.left - static_cast<int>(20.0f * s),
                     edit_rc.bottom + static_cast<int>(6.0f * s),
                     (edit_rc.right - edit_rc.left) + static_cast<int>(30.0f * s),
                     list_h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void UpdateAutocomplete() {
        if (!m_urlEdit || !m_autoList || GetFocus() != m_urlEdit || m_suppressAutoChange) {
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

        std::vector<AutocompleteCandidate> pool;
        pool.reserve(m_config.quick_links.size() + m_config.bookmarks.size() + m_config.history.size());
        for (const auto& ql : m_config.quick_links) {
            pool.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url), true});
        }
        for (const auto& bm : m_config.bookmarks) {
            pool.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url), true});
        }
        for (auto it = m_config.history.rbegin(); it != m_config.history.rend(); ++it) {
            pool.push_back({WideToUtf8(it->title), WideToUtf8(it->url), false});
        }

        m_autoItems = FilterAutocompleteSuggestions(query, pool, 4);

        // Append instant 0ms popular site suggestions (e.g. typing "facebook" -> https://www.facebook.com/)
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

        RenderAutocompleteList();

        // Schedule debounced live web search suggestions (140ms) for search queries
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

    bool AcceptAutocompleteSelection() {
        if (!m_autoList || !IsWindowVisible(m_autoList)) return false;
        const int sel = static_cast<int>(SendMessageW(m_autoList, LB_GETCURSEL, 0, 0));
        if (sel < 0 || static_cast<size_t>(sel) >= m_autoItems.size()) return false;
        const std::wstring url = Utf8ToWide(m_autoItems[static_cast<size_t>(sel)].url);
        HideAutocomplete();
        if (m_tabs) m_tabs->NavigateActive(url);
        SetFocus(m_hwnd);
        return true;
    }

    UiPageSnapshot BuildSnapshot() const {
        UiPageSnapshot s;
        s.app_version = kAppVersionUtf8;
        s.search_engine = m_config.search_engine;
        s.accent_color = m_config.accent_color;
        s.idle_suspend_minutes = m_config.idle_suspend_minutes;
        s.hard_discard_minutes = m_config.hard_discard_minutes;
        s.tracking_prevention_level = m_config.tracking_prevention_level;
        s.prefer_dark_web = m_config.prefer_dark_web;
        s.restore_session = m_config.restore_session;
        s.clear_on_exit = m_config.clear_on_exit;
        s.external_downloader_handoff = m_config.external_downloader_handoff;
        s.auto_detect_extensions = m_config.auto_detect_extensions;
        s.show_bookmarks_bar = m_config.show_bookmarks_bar;
        s.auto_install_updates = m_config.auto_install_updates;
        s.ad_shield_enabled = m_config.ad_shield_enabled;
        s.open_tabs = m_tabs ? m_tabs->Tabs().size() : 0;
        s.suspended_tabs = m_tabs ? m_tabs->SuspendedTabCount() : 0;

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
                                       d->bytes_received, d->total_bytes, st});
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
                                    if (*any_ok && m_tabs) {
                                        if (const auto* tab = m_tabs->ActiveTab();
                                            tab && !tab->is_internal_page && !tab->is_native_start) {
                                            m_tabs->ReloadOrStop();
                                        }
                                    }
                                }
                            });
                    }
                    return;
                }
            }

            // WebView2 unpacked extensions can stay dormant across restarts until soft-reloaded once
            if (!m_extensionsWokenOnStartup && !m_cachedExtensions.empty() && m_tabs) {
                m_extensionsWokenOnStartup = true;
                m_tabs->WakeEnabledExtensions([this](int woke) {
                    if (woke > 0 && m_tabs) {
                        if (const auto* tab = m_tabs->ActiveTab();
                            tab && !tab->is_internal_page && !tab->is_native_start) {
                            m_tabs->ReloadOrStop();
                        }
                    }
                });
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
            std::thread([hwnd = m_hwnd, installed_tokens = std::move(installed_tokens), dismissed = std::move(dismissed)]() {
                auto* found = new std::vector<DetectedExtension>(ScanLocalExtensions(installed_tokens, dismissed));
                if (!PostMessageW(hwnd, WM_APP_DETECT_RESULT, 0, reinterpret_cast<LPARAM>(found))) {
                    delete found;
                }
            }).detach();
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
        std::thread([hwnd = m_hwnd]() {
            auto* res = new UpdateCheckResult(CheckForGitHubUpdate());
            if (!PostMessageW(hwnd, WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                delete res;
            }
        }).detach();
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
            POINT anc{rc.right - static_cast<LONG>(std::lround(44.0f * m_renderer.Metrics().scale)),
                      m_renderer.Metrics().tab_bar_h + m_renderer.Metrics().nav_bar_h + 4};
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
                std::string url = NormalizeAddressInput(raw_url, GetSearchEngineTemplate(m_config.search_engine));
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
                        std::string url = NormalizeAddressInput(raw_url, GetSearchEngineTemplate(m_config.search_engine));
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
        if (action == "toggle_gaming") {
            m_config.auto_gaming_mode = (value == "1");
            ScheduleConfigSave();
            CheckAutoGamingMode();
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
        if (action == "sleep_trim_ram") {
            const size_t slept = m_tabs->SleepAllBackgroundTabs();
            TrimHostWorkingSet();
            m_bannerNotice = L"Slept " + std::to_wstring(slept) + L" background tab(s) and trimmed host RAM.";
            InvalidateAllChrome();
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
        if (action == "toggle_mute_all") {
            m_tabs->ToggleMuteAllAudibleTabs();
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
            try {
                const size_t idx = std::stoull(value);
                if (idx < m_config.bookmarks.size()) {
                    m_config.bookmarks.erase(m_config.bookmarks.begin() + static_cast<ptrdiff_t>(idx));
                    ScheduleConfigSave();
                    InvalidateAllChrome();
                    m_tabs->PushSnapshotToInternalTabs();
                }
            } catch (...) {}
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
                std::thread([hwnd = m_hwnd, zip_path]() {
                    auto* res = new StoreDownloadResult(UnpackExtensionZipFile(zip_path));
                    if (!PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                        delete res;
                    }
                }).detach();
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
        if (action == "dl_open") { try { m_tabs->OpenDownloadFileById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_pause") { try { m_tabs->ToggleDownloadPauseById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_folder") { try { m_tabs->OpenDownloadFolderById(std::stoi(value)); } catch (...) {} return; }
        if (action == "dl_dismiss") {
            try {
                m_tabs->DismissDownloadById(std::stoi(value));
                m_lastDownloadBarVisible = m_tabs->HasActiveDownloadBar();
                LayoutControls();
                InvalidateAllChrome();
            } catch (...) {}
            return;
        }
    }

    bool HandleAccelerator(UINT vk, bool ctrl, bool shift) {
        if (vk == VK_F11) { SetFullscreenMode(!m_isFullscreen); return true; }
        if (vk == VK_F5 && m_tabs) { m_tabs->ReloadOrStop(); return true; }
        if (vk == VK_F12 && m_tabs) { m_tabs->OpenDevTools(); return true; }
        if (vk == VK_F6 && !m_isFullscreen && m_urlEdit) {
            SetFocus(m_urlEdit);
            SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            return true;
        }
        if (!ctrl && (GetKeyState(VK_MENU) & 0x8000) && m_tabs) {
            if (vk == VK_LEFT) { m_tabs->GoBack(); return true; }
            if (vk == VK_RIGHT) { m_tabs->GoForward(); return true; }
            if (vk == VK_HOME) { m_tabs->NavigateActive(m_config.home_url); return true; }
        }
        if (vk == VK_ESCAPE && m_findVisible) { SetFindBarVisible(false); return true; }
        if (!ctrl || !m_tabs) return false;

        if (vk == 'N' && shift) {
            m_tabs->CreateTab(m_config.home_url, true, true);
            return true;
        }
        if (vk == 'N' && !shift) { LaunchNewWindow(); return true; }
        if (vk == 'P' && !shift) { m_tabs->ShowPrintDialog(); return true; }
        if (vk == 'S' && !shift) { SaveCurrentPageDialog(); return true; }
        if (vk == 'U' && !shift) { m_tabs->ViewPageSource(); return true; }
        if (vk == 'I' && shift) { m_tabs->OpenDevTools(); return true; }
        if ((vk == 'K' && !shift) || (vk == 'A' && shift)) { if (!m_isFullscreen) ShowTabSwitcher(); return true; }
        if (vk == 'X' && shift) { TriggerScreenshotCapture(); return true; }
        if (vk == 'R' && !shift && (GetKeyState(VK_MENU) & 0x8000)) { m_tabs->ToggleActiveReaderMode(); return true; }
        if (vk == 'V' && shift && !m_isFullscreen) {
            m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
            LayoutControls(); InvalidateAllChrome(); return true;
        }
        if (vk == 'S' && shift) {
            m_tabs->SleepAllBackgroundTabs(); TrimHostWorkingSet(); return true;
        }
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
        if (vk == 'L' && !m_isFullscreen && m_urlEdit) {
            SetFocus(m_urlEdit);
            SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
            return true;
        }
        if (vk == 'F' && !m_isFullscreen) { SetFindBarVisible(true); return true; }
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
        if (vk == 'M' && shift) { m_tabs->ToggleMuteAllAudibleTabs(); return true; }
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

    void SetFindBarVisible(bool visible) {
        if (m_findVisible == visible) {
            if (visible && m_findEdit) {
                SetFocus(m_findEdit);
                SendMessageW(m_findEdit, EM_SETSEL, 0, -1);
            }
            return;
        }
        m_findVisible = visible;
        if (m_findEdit) {
            ShowWindow(m_findEdit, visible ? SW_SHOW : SW_HIDE);
            if (visible) {
                SetFocus(m_findEdit);
                SendMessageW(m_findEdit, EM_SETSEL, 0, -1);
            } else if (m_tabs) {
                m_tabs->ClearFindInActivePage();
            }
        }
        LayoutControls();
        InvalidateAllChrome();
    }

    void TriggerFind(bool backwards) {
        if (!m_findEdit || !m_tabs) return;
        wchar_t buf[256]{};
        GetWindowTextW(m_findEdit, buf, 256);
        m_tabs->FindInActivePage(buf, backwards);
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
            if (m_findEdit) ShowWindow(m_findEdit, SW_HIDE);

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
            if (m_findEdit && m_findVisible) ShowWindow(m_findEdit, SW_SHOW);
        }

        LayoutControls();
        InvalidateAllChrome();
    }

    void InvalidateAllChrome() {
        if (!m_hwnd || m_isFullscreen) return;
        if (m_tabs && m_tabs->IsActiveTabNativeStart() && !m_tabs->HasSplitView()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int top_h = m_renderer.TopChromeTotalHeight(false, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_findVisible);
        RECT top_rc{0, 0, rc.right, top_h};
        InvalidateRect(m_hwnd, &top_rc, FALSE);
        const int bot_h = m_renderer.BottomChromeHeight(false, m_tabs && m_tabs->HasActiveDownloadBar());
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

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            m_suppressAutoChange = true;
            SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
            m_suppressAutoChange = false;
        }
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        m_tabScrollX = std::clamp(m_tabScrollX, 0.0f, m_renderer.MaxTabScrollX(w, m_tabs.get()));

        if (m_isFullscreen) {
            if (m_tabs) {
                RECT vp{0, 0, w, h};
                m_tabs->ResizeViewport(vp);
            }
            return;
        }

        const auto& m = m_renderer.Metrics();
        const float s = m.scale;
        const int left_controls = m.url_left;
        const int right_controls = m_renderer.RightToolbarWidth(ShowZoomPill(), m_tabs && m_tabs->HasAnyAudibleTab(), m_pinnedBadges.size());
        // Leave room on the left of the URL pill for the HTTPS lock + Ad Shield badge
        const int blk_cnt = m_tabs ? m_tabs->ActiveTabBlockedCount() : 0;
        const int edit_left = left_controls + m_renderer.UrlEditLeftInset(blk_cnt);
        const int edit_w = std::max<int>(100, w - edit_left - right_controls - static_cast<int>(std::lround(12.0f * s)));
        const int edit_h = static_cast<int>(std::lround(20.0f * s));
        if (m_urlEdit) {
            MoveWindow(m_urlEdit, edit_left, m.tab_bar_h + (m.nav_bar_h - edit_h) / 2, edit_w, edit_h, TRUE);
        }

        if (m_findEdit && m_findVisible) {
            const int fx = std::max<int>(16, w - static_cast<int>(std::lround(340.0f * s)));
            const int fy = m_renderer.FindBarTopY(m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar());
            MoveWindow(m_findEdit, fx + static_cast<int>(10.0f * s), fy + (m.find_bar_h - edit_h) / 2,
                       static_cast<int>(std::lround(210.0f * s)), edit_h, TRUE);
        }

        const int top_h = m_renderer.TopChromeTotalHeight(false, m_config.show_bookmarks_bar, HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_findVisible);
        const int bot_h = m_renderer.BottomChromeHeight(false, m_tabs && m_tabs->HasActiveDownloadBar());
        if (m_tabs) {
            RECT vp{0, top_h, w, std::max<int>(top_h + 1, h - bot_h)};
            m_tabs->ResizeViewport(vp);
        }
        m_renderer.RebuildHitRegions(BuildRenderState());
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_COPYDATA: {
                const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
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
                    const bool top = pt.y < border;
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
                if (pt.y < m_renderer.Metrics().tab_bar_h) {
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
                        if (m_tabAnimActive) {
                            KillTimer(m_hwnd, kTabAnimTimerId);
                            m_tabAnimActive = false;
                        }
                        m_appMenu.Hide();
                        if (m_tabs) m_tabs->CloseExtensionPopup();
                        HideTabSwitcher();
                        UpdateHoverPreview(L"");
                        m_renderer.ReleaseOffscreenStrips();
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
                if (pt.y >= 0 && pt.y < m_renderer.Metrics().tab_bar_h) {
                    RECT rc{};
                    GetClientRect(m_hwnd, &rc);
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
                if (m_isFullscreen) return 0;
                HideAutocomplete();
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                const auto hit = m_renderer.HitTestPoint(px, py);
                if (hit.kind == HitKind::SplitDivider && m_tabs && m_tabs->HasSplitView()) {
                    m_isDraggingSplit = true;
                    SetCapture(m_hwnd);
                } else if (hit.kind == HitKind::Tab && m_tabs) {
                    m_dragTabIndex = hit.index;
                    m_dragStartX = px;
                    m_isDraggingTab = false;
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
                    const float cw = std::max<float>(1.0f, static_cast<float>(rc.right - rc.left));
                    m_tabs->SetSplitRatio(px / cw);
                    m_renderer.MarkHitsDirty();
                    InvalidateAllChrome();
                    return 0;
                }
                if (m_dragTabIndex >= 0 && (wp & MK_LBUTTON) && m_tabs) {
                    if (!m_isDraggingTab && std::abs(px - m_dragStartX) > 6.0f * m_renderer.Metrics().scale) {
                        m_isDraggingTab = true;
                    }
                    if (m_isDraggingTab) {
                        const auto over = m_renderer.HitTestPoint(px, static_cast<float>(m_renderer.Metrics().tab_bar_h) * 0.5f);
                        if ((over.kind == HitKind::Tab || over.kind == HitKind::TabClose || over.kind == HitKind::TabMute) &&
                            over.index >= 0 && over.index != m_dragTabIndex) {
                            m_tabs->MoveTab(m_dragTabIndex, over.index);
                            m_dragTabIndex = over.index;
                            m_renderer.MarkHitsDirty();
                            StartTabAnimTimer();
                            InvalidateAllChrome();
                        }
                        return 0;
                    }
                }

                if (!m_trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingMouse = true;
                }
                const auto hit = m_renderer.HitTestPoint(px, py);
                if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                    m_hover = hit;
                    if (hit.kind == HitKind::Tab && m_tabs && hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                        const auto& t = m_tabs->Tabs()[static_cast<size_t>(hit.index)];
                        const std::string host = ExtractHost(WideToUtf8(t->url));
                        std::wstring tip = t->title;
                        if (!host.empty()) tip += L" \u2014 " + Utf8ToWide(host);
                        UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 && hit.index < static_cast<int>(m_config.bookmarks.size())) {
                        const auto& bm = m_config.bookmarks[static_cast<size_t>(hit.index)];
                        std::wstring tip = bm.title + L" (" + bm.url + L")";
                        UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                        std::wstring tip = m_pinnedBadges[static_cast<size_t>(hit.index)].name + L" (Click to open, Right-click for options)";
                        UpdateTooltipText(tip.c_str());
                    } else {
                        UpdateTooltipText(m_renderer.TooltipForHit(hit.kind));
                    }
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_CAPTURECHANGED:
                m_dragTabIndex = -1;
                m_isDraggingTab = false;
                m_isDraggingSplit = false;
                return 0;

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                UpdateTooltipText(L"");
                if (m_hover.kind != HitKind::None) {
                    m_hover = {};
                    InvalidateAllChrome();
                }
                return 0;

            case WM_RBUTTONUP: {
                if (m_isFullscreen || !m_tabs) return 0;
                const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
                    hit.index < static_cast<int>(m_config.quick_links.size())) {
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, 1, L"Open in New Tab");
                    AppendMenuW(menu, MF_STRING, 2, L"Remove Quick Link");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 3, L"Reset Default Quick Links");
                    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &pt);
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) {
                        m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(hit.index)].url, true, false);
                    } else if (cmd == 2) {
                        m_config.quick_links.erase(m_config.quick_links.begin() + hit.index);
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
                if (hit.kind == HitKind::MediaMuteAll) {
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, 1, m_tabs->AreAllAudibleMuted() ? L"Unmute All Audio Tabs (Ctrl+Shift+M)" : L"Mute All Audio Tabs (Ctrl+Shift+M)");
                    AppendMenuW(menu, MF_STRING, 2, L"Toggle Picture-in-Picture (Ctrl+Shift+P)");
                    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &pt);
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) m_tabs->ToggleMuteAllAudibleTabs();
                    else if (cmd == 2) m_tabs->TriggerActivePictureInPicture();
                    return 0;
                }
                if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                    const auto pe = m_pinnedBadges[static_cast<size_t>(hit.index)];
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, 1, L"Open Extension Popup");
                    AppendMenuW(menu, MF_STRING, 4, L"Open Extension in New Tab");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 2, pe.enabled ? L"Disable Extension" : L"Enable Extension");
                    if (IsValidExtensionId(WideToUtf8(pe.id))) {
                        AppendMenuW(menu, MF_STRING, 5, L"Repair / Reinstall from Store");
                    }
                    AppendMenuW(menu, MF_STRING, 3, L"Unpin from Toolbar");
                    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &pt);
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) {
                        auto info = FindExtensionLaunchInfo(pe.id, pe.name);
                        POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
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
                    return 0;
                }
                if ((hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) &&
                    hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hit.index];
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, 1, tab->is_pinned ? L"Unpin Tab" : L"Pin Tab");
                    AppendMenuW(menu, MF_STRING, 2, tab->is_muted ? L"Unmute Tab" : L"Mute Tab");
                    AppendMenuW(menu, MF_STRING, 3, L"Duplicate Tab");
                    AppendMenuW(menu, MF_STRING, 7, (m_tabs->SplitTabIndex() == hit.index) ? L"Exit Split View" : L"Open in Split View");
                    HMENU grp_menu = CreatePopupMenu();
                    AppendMenuW(grp_menu, MF_STRING, 10, L"Work (Indigo)");
                    AppendMenuW(grp_menu, MF_STRING, 11, L"Media (Rose)");
                    AppendMenuW(grp_menu, MF_STRING, 12, L"Dev (Emerald)");
                    AppendMenuW(grp_menu, MF_STRING, 13, L"Research (Amber)");
                    if (!tab->group_name.empty()) {
                        AppendMenuW(grp_menu, MF_SEPARATOR, 0, nullptr);
                        AppendMenuW(grp_menu, MF_STRING, 14, L"Toggle Group Collapse");
                        AppendMenuW(grp_menu, MF_STRING, 15, L"Remove from Group");
                    }
                    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(grp_menu), L"Tab Group");
                    AppendMenuW(menu, MF_STRING, 6, L"New InPrivate Tab (Ctrl+Shift+N)");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 4, L"Close Other Tabs");
                    AppendMenuW(menu, MF_STRING, 5, L"Close Tabs to the Right");
                    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &pt);
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) { m_tabs->ToggleTabPin(hit.index); LayoutControls(); }
                    else if (cmd == 2) m_tabs->ToggleTabMute(hit.index);
                    else if (cmd == 3) m_tabs->DuplicateTab(hit.index);
                    else if (cmd == 4) m_tabs->CloseOtherTabs(hit.index);
                    else if (cmd == 5) m_tabs->CloseTabsToRight(hit.index);
                    else if (cmd == 6) m_tabs->CreateTab(m_config.home_url, true, true);
                    else if (cmd == 7) { m_tabs->ToggleSplitViewWithTab(hit.index); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 10) { m_tabs->SetTabGroup(hit.index, L"Work", 0x818CF8u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 11) { m_tabs->SetTabGroup(hit.index, L"Media", 0xFB7185u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 12) { m_tabs->SetTabGroup(hit.index, L"Dev", 0x34D399u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 13) { m_tabs->SetTabGroup(hit.index, L"Research", 0xFBBF24u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 14 && !tab->group_name.empty()) { m_tabs->ToggleGroupCollapse(tab->group_name); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 15) { m_tabs->ClearTabGroup(hit.index); LayoutControls(); InvalidateAllChrome(); }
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
                const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) {
                    m_tabs->CloseTab(hit.index);
                } else if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    m_tabs->CreateTab(m_config.bookmarks[static_cast<size_t>(hit.index)].url, false, false);
                } else if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.quick_links.size())) {
                    m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(hit.index)].url, false, false);
                }
                return 0;
            }

            case WM_LBUTTONDBLCLK: {
                if (m_isFullscreen || !m_tabs) return 0;
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                if (py < m_renderer.Metrics().tab_bar_h && m_renderer.HitTestPoint(px, py).kind == HitKind::None) {
                    m_tabs->CreateTab(m_config.home_url, true, false);
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                if (GetCapture() == m_hwnd) ReleaseCapture();
                const bool was_dragging = m_isDraggingTab || m_isDraggingSplit;
                m_dragTabIndex = -1;
                m_isDraggingTab = false;
                m_isDraggingSplit = false;
                if (m_isFullscreen || was_dragging) return 0;

                const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                         static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Minimize) ShowWindow(m_hwnd, SW_MINIMIZE);
                else if (hit.kind == HitKind::Maximize) ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (hit.kind == HitKind::Close) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true, false);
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
                } else if (hit.kind == HitKind::HistoryBtn && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "history", m_renderer.Metrics().scale);
                } else if (hit.kind == HitKind::Downloads && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "downloads", m_renderer.Metrics().scale);
                } else if (hit.kind == HitKind::Extensions && m_tabs) {
                    RefreshExtensionsAndMaybeDetect(false);
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "extensions", m_renderer.Metrics().scale);
                } else if (hit.kind == HitKind::Settings && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                } else if (hit.kind == HitKind::AppMenu) {
                    ShowAppMenuAt(hit.rect);
                } else if (hit.kind == HitKind::StartSearch && m_urlEdit) {
                    SetFocus(m_urlEdit);
                    SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
                } else if (hit.kind == HitKind::StartNavTile && m_tabs) {
                    switch (hit.index) {
                        case 0: m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW); break;
                        case 1: m_tabs->OpenOrFocusInternalTab(kHistoryUrlW); break;
                        case 2: m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW); break;
                        case 3: RefreshExtensionsAndMaybeDetect(false); m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW); break;
                        case 4: m_tabs->OpenOrFocusInternalTab(kSettingsUrlW); break;
                        case 5: m_tabs->ReopenClosedTab(); break;
                        case 6: m_tabs->CreateTab(L"https://chromewebstore.google.com/", true, false); break;
                        case 7: m_tabs->CreateTab(L"https://microsoftedge.microsoft.com/addons/Microsoft-Edge-Extensions-Home", true, false); break;
                        case 8: m_tabs->OpenOrFocusInternalTab(kSettingsUrlW); StartUpdateCheckAsync(true); break;
                        case 9: m_tabs->CreateTab(m_config.home_url, true, true); break;
                        default: break;
                    }
                } else if (hit.kind == HitKind::StartQuickLink && m_tabs && hit.index >= 0 &&
                           hit.index < static_cast<int>(m_config.quick_links.size())) {
                    m_tabs->NavigateActive(m_config.quick_links[static_cast<size_t>(hit.index)].url);
                } else if (hit.kind == HitKind::StartAddQuickLink) {
                    ShowAddQuickLinkPopup();
                } else if (hit.kind == HitKind::ShieldToggle && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.left + 350.0f * m_renderer.Metrics().scale), static_cast<LONG>(hit.rect.bottom + 4.0f)};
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
                } else if (hit.kind == HitKind::MediaMuteAll && m_tabs) {
                    POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
                    ClientToScreen(m_hwnd, &anc);
                    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "media", m_renderer.Metrics().scale);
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
                else if (hit.kind == HitKind::FindPrev) TriggerFind(true);
                else if (hit.kind == HitKind::FindNext) TriggerFind(false);
                else if (hit.kind == HitKind::FindClose) SetFindBarVisible(false);
                else if (hit.kind == HitKind::DlPauseResume && m_tabs) m_tabs->ToggleLatestDownloadPause();
                else if (hit.kind == HitKind::DlOpenFolder && m_tabs) m_tabs->OpenLatestDownloadFolder();
                else if (hit.kind == HitKind::DlDismiss && m_tabs) {
                    m_tabs->CancelOrDismissLatestDownload();
                    m_lastDownloadBarVisible = m_tabs->HasActiveDownloadBar();
                    LayoutControls();
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_COMMAND: {
                const int cid = LOWORD(wp);
                const int code = HIWORD(wp);
                if (cid == kUrlEditId) {
                    if (code == EN_CHANGE) UpdateAutocomplete();
                    else if (code == EN_SETFOCUS) InvalidateAllChrome();
                    else if (code == EN_KILLFOCUS) { HideAutocomplete(); InvalidateAllChrome(); }
                } else if (cid == kAutoCompleteId && (code == LBN_SELCHANGE || code == LBN_DBLCLK)) {
                    AcceptAutocompleteSelection();
                }
                return 0;
            }

            case WM_CTLCOLOREDIT:
            case WM_CTLCOLORLISTBOX: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(226, 232, 240));
                SetBkColor(hdc, RGB(23, 31, 46));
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

            case WM_MEASUREITEM: {
                auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
                if (mis && mis->CtlID == kAutoCompleteId) {
                    mis->itemHeight = static_cast<UINT>(std::lround(38.0f * m_renderer.Metrics().scale));
                    return TRUE;
                }
                break;
            }

            case WM_DRAWITEM: {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
                if (dis && dis->CtlID == kAutoCompleteId && dis->itemID != static_cast<UINT>(-1) &&
                    dis->itemID < m_autoItems.size()) {
                    const auto& item = m_autoItems[dis->itemID];
                    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                    HDC dc = dis->hDC;
                    RECT r = dis->rcItem;
                    FillRect(dc, &r, selected ? m_acSelBgBrush : m_hoverBgBrush);
                    if (selected) {
                        RECT bar{r.left, r.top + 4, r.left + 3, r.bottom - 4};
                        FillRect(dc, &bar, m_acAccentBrush);
                    }
                    SetBkMode(dc, TRANSPARENT);
                    HGDIOBJ old_f = SelectObject(dc, m_editFont);
                    const int pad_x = static_cast<int>(12.0f * m_renderer.Metrics().scale);
                    const int mid_y = (r.top + r.bottom) / 2;
                    std::wstring title = Utf8ToWide(item.title.empty() ? item.url : item.title);
                    title = (item.is_bookmark ? L"\u2605  " : L"\u25F7  ") + title;
                    std::wstring url = Utf8ToWide(item.url);

                    RECT tr{r.left + pad_x, r.top + 2, r.right - pad_x, mid_y + 1};
                    SetTextColor(dc, item.is_bookmark ? RGB(125, 211, 252) : RGB(226, 232, 240));
                    DrawTextW(dc, title.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    RECT ur{r.left + pad_x, mid_y - 1, r.right - pad_x, r.bottom - 2};
                    SetTextColor(dc, RGB(148, 163, 184));
                    DrawTextW(dc, url.c_str(), -1, &ur, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(dc, old_f);
                    return TRUE;
                }
                break;
            }

            case WM_TIMER:
                if (wp == kSuspendTimerId && m_tabs) {
                    m_tabs->CheckIdleSuspension();
                    CheckAutoGamingMode();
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
                        std::thread([hwnd = m_hwnd, gen, q]() {
                            auto* p = new WebSuggestPayload{gen, q, FetchWebSearchSuggestions(q, 5)};
                            if (!PostMessageW(hwnd, WM_APP_SUGGEST_READY, 0, reinterpret_cast<LPARAM>(p))) {
                                delete p;
                            }
                        }).detach();
                    }
                } else if (wp == kTabAnimTimerId) {
                    const double now_s = QueryNowSec();
                    const float dt = static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.004, 0.05));
                    m_lastTabAnimSec = now_s;
                    if (!m_renderer.StepTabAnimations(BuildRenderState(), dt)) {
                        KillTimer(m_hwnd, kTabAnimTimerId);
                        m_tabAnimActive = false;
                    }
                    InvalidateAllChrome();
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
                            FlushConfigSave();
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
                    LayoutControls();
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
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
                    const auto search_tpl = GetSearchEngineTemplate(m_config.search_engine);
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
                        m_autoItems.push_back({"Search: " + sug, NormalizeAddressInput(sug, search_tpl), false});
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

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                HDC dc = BeginPaint(m_hwnd, &ps);
                m_renderer.Paint(dc, BuildRenderState());
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_CLOSE:
                if (m_tabs) {
                    m_tabs->SaveSessionTabs();
                    m_tabs->FlushDirtyConfig();
                    FlushConfigSave();
                    if (m_config.clear_on_exit && !m_clearingBeforeExit) {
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
                KillTimer(m_hwnd, kSuspendTimerId);
                KillTimer(m_hwnd, kSuggestTimerId);
                if (m_loadTimerActive) KillTimer(m_hwnd, kLoadAnimTimerId);
                if (m_tabAnimActive) KillTimer(m_hwnd, kTabAnimTimerId);
                if (m_hoverPreview) DestroyWindow(m_hoverPreview);
                if (m_autoList) DestroyWindow(m_autoList);
                if (m_tabSwitchWnd) DestroyWindow(m_tabSwitchWnd);
                if (m_qlAddWnd) DestroyWindow(m_qlAddWnd);
                m_appMenu.Hide();
                m_tabs.reset();
                m_renderer.ReleaseResources();
                ScheduleConfigSave();
                FlushConfigSave();
                if (m_editBgBrush) DeleteObject(m_editBgBrush);
                if (m_hoverBgBrush) DeleteObject(m_hoverBgBrush);
                if (m_acSelBgBrush) DeleteObject(m_acSelBgBrush);
                if (m_acAccentBrush) DeleteObject(m_acAccentBrush);
                if (m_editFont) DeleteObject(m_editFont);
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK QuickLinkEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) { self->SaveQuickLinkFromPopup(); return 0; }
            if (wp == VK_ESCAPE) { self->HideAddQuickLinkPopup(); return 0; }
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
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, self->m_hoverBgBrush ? self->m_hoverBgBrush : reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        if (msg == WM_CTLCOLOREDIT) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(226, 232, 240));
            SetBkColor(dc, RGB(23, 31, 46));
            return reinterpret_cast<LRESULT>(self->m_editBgBrush);
        }
        if (msg == WM_COMMAND && LOWORD(wp) == kQlSaveBtnId) {
            self->SaveQuickLinkFromPopup();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK TabSwitchEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;
        if (msg == WM_KEYDOWN) {
            if (wp == VK_ESCAPE) { self->HideTabSwitcher(); return 0; }
            if (wp == VK_RETURN) { self->ActivateSelectedSwitcherTab(); return 0; }
            if (self->m_tabSwitchList) {
                const int count = static_cast<int>(SendMessageW(self->m_tabSwitchList, LB_GETCOUNT, 0, 0));
                int cur = static_cast<int>(SendMessageW(self->m_tabSwitchList, LB_GETCURSEL, 0, 0));
                if (wp == VK_DOWN && count > 0) {
                    SendMessageW(self->m_tabSwitchList, LB_SETCURSEL, (cur + 1) % count, 0);
                    return 0;
                }
                if (wp == VK_UP && count > 0) {
                    SendMessageW(self->m_tabSwitchList, LB_SETCURSEL, (cur <= 0 ? count - 1 : cur - 1), 0);
                    return 0;
                }
            }
        }
        return CallWindowProcW(self->m_origTabSwitchEditProc, hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK TabSwitchWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
            self->HideTabSwitcher();
            return 0;
        }
        if (msg == WM_ERASEBKGND) {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, self->m_hoverBgBrush ? self->m_hoverBgBrush : reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(226, 232, 240));
            SetBkColor(dc, RGB(23, 31, 46));
            return reinterpret_cast<LRESULT>(self->m_editBgBrush);
        }
        if (msg == WM_COMMAND) {
            const int cid = LOWORD(wp);
            const int code = HIWORD(wp);
            if (cid == kTabSwitchEditId && code == EN_CHANGE) {
                self->RefreshTabSwitcherList();
            } else if (cid == kTabSwitchListId && (code == LBN_DBLCLK || code == LBN_SELCHANGE)) {
                if (code == LBN_DBLCLK) self->ActivateSelectedSwitcherTab();
            }
            return 0;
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
            FillRect(dc, &rc, self->m_hoverBgBrush ? self->m_hoverBgBrush : reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            HGDIOBJ old_f = SelectObject(dc, self->m_editFont);
            SetTextColor(dc, RGB(148, 163, 184));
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
            if (self->m_autoList && IsWindowVisible(self->m_autoList)) {
                const int count = static_cast<int>(SendMessageW(self->m_autoList, LB_GETCOUNT, 0, 0));
                int cur = static_cast<int>(SendMessageW(self->m_autoList, LB_GETCURSEL, 0, 0));
                if (wp == VK_DOWN && count > 0) {
                    SendMessageW(self->m_autoList, LB_SETCURSEL, (cur + 1) % count, 0);
                    return 0;
                }
                if (wp == VK_UP && count > 0) {
                    SendMessageW(self->m_autoList, LB_SETCURSEL, (cur <= 0 ? count - 1 : cur - 1), 0);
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

    static LRESULT CALLBACK FindEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1 /*Ctrl+A*/) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                self->TriggerFind(shift);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->SetFindBarVisible(false);
                return 0;
            }
            if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        return CallWindowProcW(self->m_origFindProc, hwnd, msg, wp, lp);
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
    HWND m_findEdit = nullptr;
    HWND m_autoList = nullptr;
    HWND m_tooltip = nullptr;
    HWND m_hoverPreview = nullptr;
    HWND m_tabSwitchWnd = nullptr;
    HWND m_tabSwitchEdit = nullptr;
    HWND m_tabSwitchList = nullptr;
    HWND m_qlAddWnd = nullptr;
    HWND m_qlTitleEdit = nullptr;
    HWND m_qlUrlEdit = nullptr;
    WNDPROC m_origTabSwitchEditProc = nullptr;
    WNDPROC m_origQlEditProc = nullptr;
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origFindProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HBRUSH m_hoverBgBrush = nullptr;
    HBRUSH m_acSelBgBrush = nullptr;
    HBRUSH m_acAccentBrush = nullptr;
    HFONT m_editFont = nullptr;
    UINT m_dpi = 96;

    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_isMinimized = false;
    bool m_findVisible = false;
    bool m_lastDownloadBarVisible = false;
    bool m_clearingBeforeExit = false;
    bool m_updateBannerDismissed = false;
    bool m_skipAutoUpdate = false;
    bool m_autoPinNextExt = false;
    bool m_savedExtsRestored = false;
    int m_savedExtsRestoring = 0;
    bool m_extensionsWokenOnStartup = false;
    bool m_gamingModeActive = false;
    bool m_updateInProgress = false;
    int m_updatePercent = 0;
    std::wstring m_updateStageText;
    std::wstring m_updateErrorText;
    bool m_tabAnimActive = false;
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
    float m_tabScrollX = 0.0f;
    NavProgressState m_navAnim{};
    double m_lastLoadAnimSec = 0.0;
    double m_lastTabAnimSec = 0.0;
    int m_findCurrent = 0;
    int m_findTotal = 0;

    LONG m_savedStyle = 0;
    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};

    ChromeRenderer m_renderer;
    AppMenuPopup m_appMenu;
    AppConfig m_config;
    std::unique_ptr<TabManager> m_tabs;
    HitRegion m_hover{};

    UpdateCheckResult m_lastUpdate;
    std::wstring m_bannerNotice;
    std::wstring m_lastTooltip;
    std::wstring m_hoverPreviewUrl;
    std::vector<ExtensionInfo> m_cachedExtensions;
    std::vector<DetectedExtension> m_detectedExtensions;
    std::vector<AutocompleteCandidate> m_autoItems;
    std::vector<PinnedExtBadge> m_pinnedBadges;
    std::vector<QuickLinkIconBadge> m_quickLinkIcons;
    std::vector<int> m_tabSwitchIndices;
    uint64_t m_extIconGen = 1;
    uint64_t m_qlIconGen = 1;
    uint64_t m_suggestGen = 0;
    std::string m_pendingSuggestQuery;
};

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

    // Single-instance handoff (unless --new-window was explicitly requested via Ctrl+N)
    if (!force_new_window) {
        HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\BrowseBaiSingleInstanceMutex");
        if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"BrowseBaiMainWindow", nullptr);
            if (existing) {
                if (!startup_url.empty()) {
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
    browsebai::BrowserWindow app;
    int code = 0;
    if (app.Create(hInst, startup_url, skip_auto_update)) {
        code = app.RunLoop();
    }
    CoUninitialize();
    browsebai::ReleaseSingleInstanceMutex();
    browsebai::g_appJob = nullptr;
    if (hJob) CloseHandle(hJob);
    return code;
}
