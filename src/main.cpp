#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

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

constexpr int kTabBarHeight = 38;
constexpr int kNavBarHeight = 42;
constexpr int kChromeHeight = kTabBarHeight + kNavBarHeight;
constexpr int kPromptBarHeight = 36;
constexpr int kFindBarHeight = 36;
constexpr int kDownloadBarHeight = 38;
constexpr int kWinBtnWidth = 46;
constexpr int kTabMaxWidth = 220;
constexpr int kTabMinWidth = 104;
constexpr UINT_PTR kSuspendTimerId = 1;
constexpr int kUrlEditId = 2001;
constexpr int kFindEditId = 2002;
constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 10;
constexpr UINT WM_APP_STORE_RESULT = WM_APP + 12;
constexpr UINT WM_APP_DETECT_RESULT = WM_APP + 13;
constexpr UINT WM_APP_INTERNAL_ACTION = WM_APP + 14;

struct PendingInternalAction {
    std::string action;
    std::string value;
};

enum class HitKind {
    None,
    Tab,
    TabClose,
    TabMute,
    NewTab,
    Minimize,
    Maximize,
    Close,
    Back,
    Forward,
    Reload,
    Home,
    ZoomReset,
    Bookmark,
    HistoryBtn,
    Downloads,
    Extensions,
    Settings,
    PromptEnable,
    PromptDisable,
    PromptReview,
    FindPrev,
    FindNext,
    FindClose,
    DlPauseResume,
    DlOpenFolder,
    DlDismiss,
};

struct HitRegion {
    HitKind kind = HitKind::None;
    int index = -1;
    D2D1_RECT_F rect{};
};

struct OffscreenStrip {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old_bmp = nullptr;
    int width = 0;
    int height = 0;

    bool Ensure(HDC ref_dc, int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (dc && bmp && width == w && height == h) return true;
        Release();
        dc = CreateCompatibleDC(ref_dc);
        if (!dc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(ref_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) {
            DeleteDC(dc);
            dc = nullptr;
            return false;
        }
        old_bmp = SelectObject(dc, bmp);
        width = w;
        height = h;
        return true;
    }

    void Release() {
        if (dc) {
            if (old_bmp) SelectObject(dc, old_bmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = nullptr;
        bmp = nullptr;
        old_bmp = nullptr;
        width = 0;
        height = 0;
    }

    ~OffscreenStrip() { Release(); }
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

} // namespace

class BrowserWindow {
public:
    bool Create(HINSTANCE hInst) {
        m_hInst = hInst;
        m_config = LoadConfig();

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

        m_hwnd = CreateWindowExW(
            0, wc.lpszClassName, L"BrowseBai",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, 1280, 820,
            nullptr, nullptr, hInst, this);
        if (!m_hwnd) return false;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(m_hwnd, &margins);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

        InitD2D();
        CreateEditControls();

        m_tabs = std::make_unique<TabManager>(m_hwnd, m_config);
        m_tabs->Initialize(
            [this](bool sync_url) {
                const bool dl_now = m_tabs->HasActiveDownloadBar();
                if (dl_now != m_lastDownloadBarVisible) {
                    m_lastDownloadBarVisible = dl_now;
                    LayoutControls();
                }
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
            });

        StartUpdateCheckAsync(false);

        SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
        ShowWindow(m_hwnd, SW_SHOW);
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
    bool HasExtensionPromptBar() const {
        return !m_isFullscreen && !m_detectedExtensions.empty();
    }

    int TopChromeTotalHeight() const {
        if (m_isFullscreen) return 0;
        int h = kChromeHeight;
        if (HasExtensionPromptBar()) h += kPromptBarHeight;
        if (m_findVisible) h += kFindBarHeight;
        return h;
    }

    int FindBarTopY() const {
        return kChromeHeight + (HasExtensionPromptBar() ? kPromptBarHeight : 0);
    }

    int BottomChromeHeight() const {
        if (m_isFullscreen) return 0;
        return (m_tabs && m_tabs->HasActiveDownloadBar()) ? kDownloadBarHeight : 0;
    }

    UiPageSnapshot BuildSnapshot() const {
        UiPageSnapshot s;
        s.app_version = kAppVersionUtf8;
        s.search_engine = m_config.search_engine;
        s.idle_suspend_minutes = m_config.idle_suspend_minutes;
        s.restore_session = m_config.restore_session;
        s.clear_on_exit = m_config.clear_on_exit;
        s.external_downloader_handoff = m_config.external_downloader_handoff;
        s.auto_detect_extensions = m_config.auto_detect_extensions;
        s.open_tabs = m_tabs ? m_tabs->Tabs().size() : 0;
        s.suspended_tabs = m_tabs ? m_tabs->SuspendedTabCount() : 0;

        for (const auto& bm : m_config.bookmarks) {
            s.bookmarks.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url)});
        }
        for (const auto& h : m_config.history) {
            s.history.push_back({WideToUtf8(h.title), WideToUtf8(h.url)});
        }
        for (const auto& e : m_cachedExtensions) {
            s.extensions.push_back({WideToUtf8(e.id), WideToUtf8(e.name), e.enabled});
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
        s.update_status = WideToUtf8(m_lastUpdate.message);
        s.update_available = m_lastUpdate.update_available;
        s.latest_tag = m_lastUpdate.latest_tag;
        s.banner_notice = WideToUtf8(m_bannerNotice);
        return s;
    }

    void RefreshExtensionsAndMaybeDetect(bool run_detector) {
        if (!m_tabs) return;
        m_tabs->GetInstalledExtensions([this, run_detector](std::vector<ExtensionInfo> exts) {
            m_cachedExtensions = std::move(exts);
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
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        LayoutControls();
        InvalidateAllChrome();

        m_tabs->InstallExtensionFromFolder(target.folder_path, [this](bool, const std::wstring& msg) {
            m_bannerNotice = msg;
            RefreshExtensionsAndMaybeDetect(false);
        });
    }

    void DisableDetectedAt(size_t idx) {
        if (idx >= m_detectedExtensions.size()) return;
        m_config.dismissed_extensions.insert(m_detectedExtensions[idx].key);
        m_bannerNotice = L"Disabled auto-detected extension: " + Utf8ToWide(m_detectedExtensions[idx].name);
        m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
        SaveConfig(m_config);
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

        if (action == "nav") {
            const std::wstring target = Utf8ToWide(value);
            if (target == kExtensionsUrlW) RefreshExtensionsAndMaybeDetect(false);
            m_tabs->NavigateActive(target);
            return;
        }
        if (action == "open_url") {
            m_tabs->CreateTab(Utf8ToWide(value), true);
            return;
        }
        if (action == "reopen_tab") {
            m_tabs->ReopenClosedTab();
            return;
        }
        if (action == "new_tab") {
            m_tabs->CreateTab(m_config.home_url, true);
            return;
        }
        if (action == "enable_all_detected") {
            auto all = std::move(m_detectedExtensions);
            m_detectedExtensions.clear();
            LayoutControls();
            InvalidateAllChrome();
            for (const auto& ext : all) {
                m_tabs->InstallExtensionFromFolder(ext.folder_path, [this](bool, const std::wstring& msg) {
                    m_bannerNotice = msg;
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
            SaveConfig(m_config);
            m_bannerNotice = L"Dismissed all detected extensions.";
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_search") {
            m_config.search_engine = value;
            SaveConfig(m_config);
            m_bannerNotice = L"Search engine updated to " + Utf8ToWide(std::string(GetSearchEngineName(value))) + L".";
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "set_suspend") {
            try { m_config.idle_suspend_minutes = std::stoull(value); } catch (...) {}
            SaveConfig(m_config);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_restore") {
            m_config.restore_session = (value == "1");
            SaveConfig(m_config);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_autodetect") {
            m_config.auto_detect_extensions = (value == "1");
            SaveConfig(m_config);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_clear_exit") {
            m_config.clear_on_exit = (value == "1");
            SaveConfig(m_config);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "toggle_idm") {
            m_config.external_downloader_handoff = (value == "1");
            SaveConfig(m_config);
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
        if (action == "check_update") {
            StartUpdateCheckAsync(true);
            return;
        }
        if (action == "apply_update") {
            std::wstring status;
            if (DownloadAndApplyUpdate(m_lastUpdate, status)) {
                PostQuitMessage(0);
            } else {
                m_bannerNotice = status;
                m_tabs->PushSnapshotToInternalTabs();
            }
            return;
        }
        if (action == "delete_bookmark") {
            try {
                const size_t idx = std::stoull(value);
                if (idx < m_config.bookmarks.size()) {
                    m_config.bookmarks.erase(m_config.bookmarks.begin() + static_cast<ptrdiff_t>(idx));
                    SaveConfig(m_config);
                    InvalidateAllChrome();
                    m_tabs->PushSnapshotToInternalTabs();
                }
            } catch (...) {}
            return;
        }
        if (action == "clear_history") {
            m_config.history.clear();
            SaveConfig(m_config);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        if (action == "scan_extensions") {
            m_bannerNotice = L"Scanning PC for extensions...";
            m_tabs->PushSnapshotToInternalTabs();
            RefreshExtensionsAndMaybeDetect(true);
            return;
        }
        if (action == "enable_detected") {
            try { EnableDetectedAt(std::stoull(value)); } catch (...) {}
            return;
        }
        if (action == "disable_detected") {
            try { DisableDetectedAt(std::stoull(value)); } catch (...) {}
            return;
        }
        if (action == "install_store") {
            const size_t sep = value.find("::");
            const std::string store_str = (sep == std::string::npos) ? "chrome" : value.substr(0, sep);
            const std::string url_or_id = (sep == std::string::npos) ? value : value.substr(sep + 2);
            const ExtensionStoreKind store = (store_str == "edge")
                ? ExtensionStoreKind::EdgeAddons
                : ExtensionStoreKind::ChromeWebStore;

            m_bannerNotice = L"Downloading extension from " +
                std::wstring(store == ExtensionStoreKind::EdgeAddons ? L"Microsoft Edge Add-ons..." : L"Chrome Web Store...");
            m_tabs->PushSnapshotToInternalTabs();

            std::thread([hwnd = m_hwnd, url_or_id, store]() {
                auto* res = new StoreDownloadResult(DownloadExtensionFromStore(url_or_id, store));
                if (!PostMessageW(hwnd, WM_APP_STORE_RESULT, 0, reinterpret_cast<LPARAM>(res))) {
                    delete res;
                }
            }).detach();
            return;
        }
        if (action == "install_ext_zip") {
            const auto zip_path = BrowseForPath(m_hwnd, false);
            if (!zip_path.empty()) {
                m_tabs->InstallExtensionFromZip(zip_path, [this](bool, const std::wstring& msg) {
                    m_bannerNotice = msg;
                    RefreshExtensionsAndMaybeDetect(false);
                });
            }
            return;
        }
        if (action == "install_ext_folder") {
            const auto folder_path = BrowseForPath(m_hwnd, true);
            if (!folder_path.empty()) {
                m_tabs->InstallExtensionFromFolder(folder_path, [this](bool, const std::wstring& msg) {
                    m_bannerNotice = msg;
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
        if (action == "remove_ext") {
            m_tabs->RemoveExtensionById(Utf8ToWide(value), [this](bool, const std::wstring& msg) {
                m_bannerNotice = msg;
                RefreshExtensionsAndMaybeDetect(false);
            });
            return;
        }
        if (action == "dl_pause") {
            try { m_tabs->ToggleDownloadPauseById(std::stoi(value)); } catch (...) {}
            return;
        }
        if (action == "dl_folder") {
            try { m_tabs->OpenDownloadFolderById(std::stoi(value)); } catch (...) {}
            return;
        }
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
        if (vk == VK_F11) {
            SetFullscreenMode(!m_isFullscreen);
            return true;
        }
        if (vk == VK_F5 && m_tabs) {
            m_tabs->ReloadOrStop();
            return true;
        }
        if (!ctrl && (GetKeyState(VK_MENU) & 0x8000) && m_tabs) {
            if (vk == VK_LEFT) { m_tabs->GoBack(); return true; }
            if (vk == VK_RIGHT) { m_tabs->GoForward(); return true; }
        }
        if (vk == VK_ESCAPE && m_findVisible) {
            SetFindBarVisible(false);
            return true;
        }
        if (!ctrl || !m_tabs) return false;

        if (vk == 'T' && shift) return m_tabs->ReopenClosedTab();
        if (vk == 'T' && !shift) {
            m_tabs->CreateTab(m_config.home_url, true);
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
        if (vk == 'B' && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW); return true; }
        if (vk == VK_OEM_COMMA && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kSettingsUrlW); return true; }
        if (vk == 'R') { m_tabs->ReloadOrStop(); return true; }
        if (vk == 'D' && !shift) { m_tabs->ToggleActiveTabBookmark(); return true; }
        if (vk >= '1' && vk <= '9' && !shift) {
            const int idx = static_cast<int>(vk - '1');
            if (idx < static_cast<int>(m_tabs->Tabs().size())) {
                m_tabs->ActivateTab(idx);
                return true;
            }
        }
        if (vk == VK_OEM_PLUS || vk == VK_ADD) { m_tabs->AdjustZoom(0.10); LayoutControls(); return true; }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { m_tabs->AdjustZoom(-0.10); LayoutControls(); return true; }
        if (vk == '0' || vk == VK_NUMPAD0) { m_tabs->ResetZoom(); LayoutControls(); return true; }
        if (vk == VK_TAB && m_tabs->Tabs().size() > 1) {
            const int count = static_cast<int>(m_tabs->Tabs().size());
            int next = (m_tabs->ActiveIndex() + (shift ? count - 1 : 1)) % count;
            m_tabs->ActivateTab(next);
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
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        RECT top_rc{0, 0, rc.right, TopChromeTotalHeight()};
        InvalidateRect(m_hwnd, &top_rc, FALSE);
        const int bot_h = BottomChromeHeight();
        if (bot_h > 0) {
            RECT bot_rc{0, rc.bottom - bot_h, rc.right, rc.bottom};
            InvalidateRect(m_hwnd, &bot_rc, FALSE);
        }
    }

    void InitD2D() {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
        if (m_dwrite) {
            m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                       12.5f, L"en-us", m_textFormat.GetAddressOf());
            if (m_textFormat) {
                m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                m_textFormat->SetTrimming(&trim, nullptr);
            }
            m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                       11.0f, L"en-us", m_badgeFormat.GetAddressOf());
            if (m_badgeFormat) {
                m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    void ReleaseD2DResources() {
        m_brNav.Reset();
        m_brTabActive.Reset();
        m_brTabHover.Reset();
        m_brPill.Reset();
        m_brPillBorder.Reset();
        m_brAccent.Reset();
        m_brText.Reset();
        m_brMuted.Reset();
        m_brDanger.Reset();
        m_brOk.Reset();
        m_brPromptBg.Reset();
        m_dcTarget.Reset();
    }

    bool EnsureDCRenderTarget() {
        if (m_dcTarget) return true;
        if (!m_d2dFactory) return false;

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) || !m_dcTarget) {
            return false;
        }

        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x141A24), m_brNav.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1E2738), m_brTabActive.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x182030), m_brTabHover.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1C222E), m_brPill.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x2B3548), m_brPillBorder.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), m_brAccent.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), m_brDanger.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x122536), m_brPromptBg.GetAddressOf());
        return true;
    }

    void CreateEditControls() {
        m_editBgBrush = CreateSolidBrush(RGB(28, 34, 46));
        m_editFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        m_urlEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            160, kTabBarHeight + 11, 600, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
        SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));

        m_findEdit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL,
            100, kChromeHeight + 8, 220, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFindEditId)), m_hInst, nullptr);
        SendMessageW(m_findEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowLongPtrW(m_findEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        m_origFindProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(m_findEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(FindEditProc)));
    }

    void SyncUrlBarFromActiveTab() {
        if (!m_tabs || !m_urlEdit || GetFocus() == m_urlEdit) return;
        if (const auto* tab = m_tabs->ActiveTab()) {
            SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
        }
    }

    bool ShowZoomPill() const {
        return m_tabs && std::abs(m_tabs->ActiveZoomFactor() - 1.0) > 0.01;
    }

    void LayoutControls() {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);

        if (m_isFullscreen) {
            if (m_tabs) {
                RECT vp{0, 0, w, h};
                m_tabs->ResizeViewport(vp);
            }
            return;
        }

        const int left_controls = 152;
        const int right_controls = ShowZoomPill() ? 242 : 188;
        const int edit_w = std::max<int>(120, w - left_controls - right_controls);
        if (m_urlEdit) {
            MoveWindow(m_urlEdit, left_controls + 14, kTabBarHeight + 11, edit_w - 28, 20, TRUE);
        }

        if (m_findEdit && m_findVisible) {
            const int fx = std::max<int>(16, w - 340);
            MoveWindow(m_findEdit, fx + 10, FindBarTopY() + 8, 210, 20, TRUE);
        }

        const int top_h = TopChromeTotalHeight();
        const int bot_h = BottomChromeHeight();
        if (m_tabs) {
            RECT vp{0, top_h, w, std::max<int>(top_h + 1, h - bot_h)};
            m_tabs->ResizeViewport(vp);
        }
        RebuildHitRegions(w, h);
    }

    void RebuildHitRegions(int w, int h) {
        m_hits.clear();
        if (m_isFullscreen) return;

        // Window controls
        m_hits.push_back({HitKind::Close, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth), 0, static_cast<float>(w), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Maximize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 2), 0, static_cast<float>(w - kWinBtnWidth), static_cast<float>(kTabBarHeight))});
        m_hits.push_back({HitKind::Minimize, -1, D2D1::RectF(static_cast<float>(w - kWinBtnWidth * 3), 0, static_cast<float>(w - kWinBtnWidth * 2), static_cast<float>(kTabBarHeight))});

        // Horizontal tabs
        const int tab_count = m_tabs ? static_cast<int>(m_tabs->Tabs().size()) : 0;
        const int avail_w = std::max<int>(120, w - kWinBtnWidth * 3 - 48);
        const int tab_w = tab_count > 0
                              ? std::clamp(avail_w / tab_count, kTabMinWidth, kTabMaxWidth)
                              : kTabMaxWidth;
        float x = 8.0f;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = m_tabs->Tabs()[i];
            D2D1_RECT_F tr = D2D1::RectF(x, 6.0f, x + static_cast<float>(tab_w) - 4.0f, static_cast<float>(kTabBarHeight));
            D2D1_RECT_F cr = D2D1::RectF(tr.right - 22.0f, 13.0f, tr.right - 6.0f, 29.0f);
            m_hits.push_back({HitKind::TabClose, i, cr});
            if (tab->is_playing_audio || tab->is_muted) {
                D2D1_RECT_F mr = D2D1::RectF(tr.right - 48.0f, 11.0f, tr.right - 24.0f, 31.0f);
                m_hits.push_back({HitKind::TabMute, i, mr});
            }
            m_hits.push_back({HitKind::Tab, i, tr});
            x += static_cast<float>(tab_w);
        }
        m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(x + 4.0f, 8.0f, x + 32.0f, 34.0f)});

        // Left nav controls
        const float ny1 = static_cast<float>(kTabBarHeight + 6);
        const float ny2 = static_cast<float>(kChromeHeight - 6);
        m_hits.push_back({HitKind::Back, -1, D2D1::RectF(10, ny1, 42, ny2)});
        m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(44, ny1, 76, ny2)});
        m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(78, ny1, 110, ny2)});
        m_hits.push_back({HitKind::Home, -1, D2D1::RectF(112, ny1, 144, ny2)});

        // Right toolbar controls: [Zoom] [Bookmark] [History] [Downloads] [Extensions] [Settings]
        if (ShowZoomPill()) {
            m_hits.push_back({HitKind::ZoomReset, -1, D2D1::RectF(static_cast<float>(w - 234), ny1, static_cast<float>(w - 186), ny2)});
        }
        m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(static_cast<float>(w - 182), ny1, static_cast<float>(w - 150), ny2)});
        m_hits.push_back({HitKind::HistoryBtn, -1, D2D1::RectF(static_cast<float>(w - 146), ny1, static_cast<float>(w - 114), ny2)});
        m_hits.push_back({HitKind::Downloads, -1, D2D1::RectF(static_cast<float>(w - 110), ny1, static_cast<float>(w - 78), ny2)});
        m_hits.push_back({HitKind::Extensions, -1, D2D1::RectF(static_cast<float>(w - 74), ny1, static_cast<float>(w - 42), ny2)});
        m_hits.push_back({HitKind::Settings, -1, D2D1::RectF(static_cast<float>(w - 38), ny1, static_cast<float>(w - 6), ny2)});

        // Auto-Detected Extension Prompt Bar buttons
        if (HasExtensionPromptBar()) {
            const float py1 = static_cast<float>(kChromeHeight + 5);
            const float py2 = static_cast<float>(kChromeHeight + kPromptBarHeight - 5);
            m_hits.push_back({HitKind::PromptEnable, -1, D2D1::RectF(static_cast<float>(w - 236), py1, static_cast<float>(w - 166), py2)});
            m_hits.push_back({HitKind::PromptDisable, -1, D2D1::RectF(static_cast<float>(w - 160), py1, static_cast<float>(w - 90), py2)});
            m_hits.push_back({HitKind::PromptReview, -1, D2D1::RectF(static_cast<float>(w - 84), py1, static_cast<float>(w - 12), py2)});
        }

        // Find bar buttons
        if (m_findVisible) {
            const int fy = FindBarTopY();
            const float fy1 = static_cast<float>(fy + 5);
            const float fy2 = static_cast<float>(fy + kFindBarHeight - 5);
            m_hits.push_back({HitKind::FindPrev, -1, D2D1::RectF(static_cast<float>(w - 110), fy1, static_cast<float>(w - 80), fy2)});
            m_hits.push_back({HitKind::FindNext, -1, D2D1::RectF(static_cast<float>(w - 76), fy1, static_cast<float>(w - 46), fy2)});
            m_hits.push_back({HitKind::FindClose, -1, D2D1::RectF(static_cast<float>(w - 40), fy1, static_cast<float>(w - 12), fy2)});
        }

        // Bottom download bar buttons
        if (m_tabs && m_tabs->HasActiveDownloadBar()) {
            const float dy1 = static_cast<float>(h - kDownloadBarHeight + 6);
            const float dy2 = static_cast<float>(h - 6);
            m_hits.push_back({HitKind::DlPauseResume, -1, D2D1::RectF(static_cast<float>(w - 210), dy1, static_cast<float>(w - 134), dy2)});
            m_hits.push_back({HitKind::DlOpenFolder, -1, D2D1::RectF(static_cast<float>(w - 128), dy1, static_cast<float>(w - 48), dy2)});
            m_hits.push_back({HitKind::DlDismiss, -1, D2D1::RectF(static_cast<float>(w - 42), dy1, static_cast<float>(w - 12), dy2)});
        }
    }

    HitRegion HitTestPoint(float px, float py) const {
        for (const auto& h : m_hits) {
            if (px >= h.rect.left && px <= h.rect.right && py >= h.rect.top && py <= h.rect.bottom) {
                return h;
            }
        }
        return {};
    }

    void DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush, bool state_flag = false) {
        const float cx = (r.left + r.right) * 0.5f;
        const float cy = (r.top + r.bottom) * 0.5f;
        if (kind == HitKind::Back || kind == HitKind::FindPrev) {
            m_dcTarget->DrawLine({cx + 3.0f, cy - 5.0f}, {cx - 3.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx - 3.0f, cy}, {cx + 3.0f, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::Forward || kind == HitKind::FindNext) {
            m_dcTarget->DrawLine({cx - 3.0f, cy - 5.0f}, {cx + 3.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx + 3.0f, cy}, {cx - 3.0f, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::Reload) {
            const bool loading = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
            if (loading) {
                m_dcTarget->DrawLine({cx - 4.0f, cy - 4.0f}, {cx + 4.0f, cy + 4.0f}, brush, 1.6f);
                m_dcTarget->DrawLine({cx + 4.0f, cy - 4.0f}, {cx - 4.0f, cy + 4.0f}, brush, 1.6f);
            } else {
                m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.5f, 5.5f), brush, 1.5f);
                m_dcTarget->DrawLine({cx + 3.0f, cy - 6.0f}, {cx + 6.0f, cy - 2.0f}, brush, 1.5f);
            }
        } else if (kind == HitKind::Home) {
            m_dcTarget->DrawLine({cx, cy - 6.0f}, {cx - 6.0f, cy - 1.0f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx, cy - 6.0f}, {cx + 6.0f, cy - 1.0f}, brush, 1.5f);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 1.0f, cx + 4.5f, cy + 5.5f), brush, 1.4f);
        } else if (kind == HitKind::NewTab) {
            m_dcTarget->DrawLine({cx - 5.0f, cy}, {cx + 5.0f, cy}, brush, 1.6f);
            m_dcTarget->DrawLine({cx, cy - 5.0f}, {cx, cy + 5.0f}, brush, 1.6f);
        } else if (kind == HitKind::TabClose || kind == HitKind::FindClose || kind == HitKind::DlDismiss) {
            m_dcTarget->DrawLine({cx - 3.5f, cy - 3.5f}, {cx + 3.5f, cy + 3.5f}, brush, 1.4f);
            m_dcTarget->DrawLine({cx + 3.5f, cy - 3.5f}, {cx - 3.5f, cy + 3.5f}, brush, 1.4f);
        } else if (kind == HitKind::TabMute) {
            // Crisp modern speaker silhouette with curved acoustic arcs (bright cyan when playing, red slash when muted)
            ID2D1Brush* fg = state_flag ? m_brMuted.Get() : m_brAccent.Get();
            if (m_d2dFactory) {
                ComPtr<ID2D1PathGeometry> cone;
                if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&cone)) && cone) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(cone->Open(&sink)) && sink) {
                        sink->BeginFigure({cx - 6.5f, cy - 2.2f}, D2D1_FIGURE_BEGIN_FILLED);
                        sink->AddLine({cx - 3.6f, cy - 2.2f});
                        sink->AddLine({cx + 0.2f, cy - 5.4f});
                        sink->AddLine({cx + 0.2f, cy + 5.4f});
                        sink->AddLine({cx - 3.6f, cy + 2.2f});
                        sink->AddLine({cx - 6.5f, cy + 2.2f});
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        m_dcTarget->FillGeometry(cone.Get(), fg);
                    }
                }
                if (!state_flag) {
                    auto draw_arc = [&](float rx, float ry, float top_x, float top_y, float bot_y) {
                        ComPtr<ID2D1PathGeometry> arc;
                        if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&arc)) && arc) {
                            ComPtr<ID2D1GeometrySink> sink;
                            if (SUCCEEDED(arc->Open(&sink)) && sink) {
                                sink->BeginFigure({top_x, top_y}, D2D1_FIGURE_BEGIN_HOLLOW);
                                sink->AddArc(D2D1::ArcSegment(
                                    {top_x, bot_y}, D2D1::SizeF(rx, ry), 0.0f,
                                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                                sink->Close();
                                m_dcTarget->DrawGeometry(arc.Get(), fg, 1.5f);
                            }
                        }
                    };
                    draw_arc(3.0f, 3.2f, cx + 2.4f, cy - 2.7f, cy + 2.7f);
                    draw_arc(5.2f, 5.4f, cx + 4.4f, cy - 4.7f, cy + 4.7f);
                } else {
                    m_dcTarget->DrawLine({cx - 6.5f, cy - 5.5f}, {cx + 6.5f, cy + 5.5f}, m_brDanger.Get(), 1.8f);
                }
            }
        } else if (kind == HitKind::Minimize) {
            m_dcTarget->DrawLine({cx - 5.0f, cy}, {cx + 5.0f, cy}, brush, 1.4f);
        } else if (kind == HitKind::Maximize) {
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f), brush, 1.4f);
        } else if (kind == HitKind::Close) {
            m_dcTarget->DrawLine({cx - 4.5f, cy - 4.5f}, {cx + 4.5f, cy + 4.5f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx + 4.5f, cy - 4.5f}, {cx - 4.5f, cy + 4.5f}, brush, 1.5f);
        } else if (kind == HitKind::Bookmark) {
            if (state_flag) {
                m_dcTarget->FillRectangle(D2D1::RectF(cx - 4.5f, cy - 5.5f, cx + 4.5f, cy + 5.0f), m_brAccent.Get());
            } else {
                m_dcTarget->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), brush, 1.4f);
                m_dcTarget->DrawLine({cx - 4.5f, cy + 5.5f}, {cx, cy + 2.0f}, brush, 1.4f);
                m_dcTarget->DrawLine({cx, cy + 2.0f}, {cx + 4.5f, cy + 5.5f}, brush, 1.4f);
            }
        } else if (kind == HitKind::HistoryBtn) {
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.8f, 5.8f), brush, 1.4f);
            m_dcTarget->DrawLine({cx, cy - 3.5f}, {cx, cy}, brush, 1.4f);
            m_dcTarget->DrawLine({cx, cy}, {cx + 2.8f, cy + 2.0f}, brush, 1.4f);
        } else if (kind == HitKind::Downloads) {
            m_dcTarget->DrawLine({cx, cy - 5.5f}, {cx, cy + 2.5f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx - 3.5f, cy - 0.5f}, {cx, cy + 3.0f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx + 3.5f, cy - 0.5f}, {cx, cy + 3.0f}, brush, 1.5f);
            m_dcTarget->DrawLine({cx - 5.5f, cy + 5.5f}, {cx + 5.5f, cy + 5.5f}, brush, 1.5f);
        } else if (kind == HitKind::Extensions) {
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 5.5f, cy - 5.5f, cx - 1.0f, cy - 1.0f), brush, 1.3f);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx + 1.0f, cy - 5.5f, cx + 5.5f, cy - 1.0f), brush, 1.3f);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 5.5f, cy + 1.0f, cx - 1.0f, cy + 5.5f), brush, 1.3f);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx + 1.0f, cy + 1.0f, cx + 5.5f, cy + 5.5f), brush, 1.3f);
            if (!m_detectedExtensions.empty()) {
                m_dcTarget->FillEllipse(D2D1::Ellipse({r.right - 6.0f, r.top + 6.0f}, 3.5f, 3.5f), m_brAccent.Get());
            }
        } else if (kind == HitKind::Settings) {
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 3.2f, 3.2f), brush, 1.4f);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 6.0f, 6.0f), brush, 1.2f);
            m_dcTarget->DrawLine({cx, cy - 7.5f}, {cx, cy - 5.5f}, brush, 1.8f);
            m_dcTarget->DrawLine({cx, cy + 5.5f}, {cx, cy + 7.5f}, brush, 1.8f);
            m_dcTarget->DrawLine({cx - 7.5f, cy}, {cx - 5.5f, cy}, brush, 1.8f);
            m_dcTarget->DrawLine({cx + 5.5f, cy}, {cx + 7.5f, cy}, brush, 1.8f);
            if (m_lastUpdate.update_available) {
                m_dcTarget->FillEllipse(D2D1::Ellipse({r.right - 6.0f, r.top + 6.0f}, 3.5f, 3.5f), m_brOk.Get());
            }
        }
    }

    void PaintStripCached(HDC paint_dc, OffscreenStrip& strip, int dest_y, int w, int strip_h, std::function<void()> draw_fn) {
        if (strip_h <= 0 || !EnsureDCRenderTarget()) return;
        if (!strip.Ensure(paint_dc, w, strip_h)) return;

        RECT bind_rc{0, 0, w, strip_h};
        if (SUCCEEDED(m_dcTarget->BindDC(strip.dc, &bind_rc))) {
            m_dcTarget->BeginDraw();
            draw_fn();
            const HRESULT hr = m_dcTarget->EndDraw();
            if (hr == D2DERR_RECREATE_TARGET) {
                ReleaseD2DResources();
            }
        }
        BitBlt(paint_dc, 0, dest_y, w, strip_h, strip.dc, 0, 0, SRCCOPY);
    }

    void PaintAll(HDC paint_dc) {
        if (m_isFullscreen) return;

        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int w = std::max<int>(320, rc.right - rc.left);
        const int h = std::max<int>(200, rc.bottom - rc.top);
        RebuildHitRegions(w, h);

        const int top_h = TopChromeTotalHeight();
        PaintStripCached(paint_dc, m_topStrip, 0, w, top_h, [&]() {
            m_dcTarget->Clear(D2D1::ColorF(0x0E121A));
            const float wf = static_cast<float>(w);

            m_dcTarget->FillRectangle(
                D2D1::RectF(0, static_cast<float>(kTabBarHeight), wf, static_cast<float>(kChromeHeight)),
                m_brNav.Get());
            m_dcTarget->DrawLine(
                {0, static_cast<float>(kChromeHeight) - 0.5f},
                {wf, static_cast<float>(kChromeHeight) - 0.5f},
                m_brPillBorder.Get(), 1.0f);

            const float pill_right = ShowZoomPill() ? (wf - 242.0f) : (wf - 188.0f);
            const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                D2D1::RectF(152.0f, static_cast<float>(kTabBarHeight + 6), pill_right, static_cast<float>(kChromeHeight - 6)),
                14.0f, 14.0f);
            m_dcTarget->FillRoundedRectangle(pill, m_brPill.Get());
            m_dcTarget->DrawRoundedRectangle(pill, m_brPillBorder.Get(), 1.0f);

            // Auto-detected extension prompt banner
            if (HasExtensionPromptBar()) {
                const float py1 = static_cast<float>(kChromeHeight);
                const float py2 = static_cast<float>(kChromeHeight + kPromptBarHeight);
                m_dcTarget->FillRectangle(D2D1::RectF(0, py1, wf, py2), m_brPromptBg.Get());
                m_dcTarget->DrawLine({0, py2 - 0.5f}, {wf, py2 - 0.5f}, m_brAccent.Get(), 1.0f);
                const auto& first = m_detectedExtensions.front();
                std::wstring msg = L"Extension detected (" + Utf8ToWide(first.source) + L"): " +
                                   Utf8ToWide(first.name);
                if (m_detectedExtensions.size() > 1) {
                    msg += L"  (+" + std::to_wstring(m_detectedExtensions.size() - 1) + L" more)";
                }
                if (m_textFormat) {
                    D2D1_RECT_F tr{14.0f, py1, wf - 246.0f, py2};
                    m_dcTarget->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_textFormat.Get(), tr, m_brText.Get());
                }
            }

            // Find bar
            if (m_findVisible) {
                const float fy1 = static_cast<float>(FindBarTopY());
                const float fy2 = static_cast<float>(fy1 + kFindBarHeight);
                m_dcTarget->FillRectangle(D2D1::RectF(0, fy1, wf, fy2), m_brNav.Get());
                m_dcTarget->DrawLine({0, fy2 - 0.5f}, {wf, fy2 - 0.5f}, m_brPillBorder.Get(), 1.0f);
                const float fx = static_cast<float>(std::max<int>(16, w - 340));
                const D2D1_ROUNDED_RECT fpill = D2D1::RoundedRect(
                    D2D1::RectF(fx, fy1 + 5.0f, wf - 116.0f, fy2 - 5.0f), 8.0f, 8.0f);
                m_dcTarget->FillRoundedRectangle(fpill, m_brPill.Get());
                m_dcTarget->DrawRoundedRectangle(fpill, m_brAccent.Get(), 1.0f);
                if (m_textFormat) {
                    D2D1_RECT_F lbl{14.0f, fy1, fx - 12.0f, fy2};
                    m_dcTarget->DrawTextW(L"Find in page (Enter: next, Shift+Enter: prev, Esc: close)", 55,
                                          m_textFormat.Get(), lbl, m_brMuted.Get());
                }
            }

            const int active_idx = m_tabs ? m_tabs->ActiveIndex() : -1;
            const auto* active_tab = m_tabs ? m_tabs->ActiveTab() : nullptr;

            // Pass 1: tabs + toolbar + prompt + find controls
            for (const auto& hreg : m_hits) {
                if (hreg.kind == HitKind::TabClose || hreg.kind == HitKind::TabMute ||
                    hreg.kind == HitKind::DlPauseResume || hreg.kind == HitKind::DlOpenFolder ||
                    hreg.kind == HitKind::DlDismiss) continue;

                const bool hovered = (hreg.kind == m_hover.kind && hreg.index == m_hover.index);

                if (hreg.kind == HitKind::Tab && m_tabs && hreg.index >= 0 && hreg.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hreg.index];
                    const bool active = (hreg.index == active_idx);
                    const bool tab_hovered = hovered ||
                        ((m_hover.kind == HitKind::TabClose || m_hover.kind == HitKind::TabMute) && m_hover.index == hreg.index);
                    if (active || tab_hovered) {
                        m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                         active ? m_brTabActive.Get() : m_brTabHover.Get());
                    }
                    if (active) {
                        m_dcTarget->FillRectangle(
                            D2D1::RectF(hreg.rect.left + 12.0f, hreg.rect.top, hreg.rect.right - 12.0f, hreg.rect.top + 2.0f),
                            m_brAccent.Get());
                    }
                    const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 52.0f : 26.0f;
                    D2D1_RECT_F text_rc = D2D1::RectF(hreg.rect.left + 10.0f, hreg.rect.top, hreg.rect.right - right_pad, hreg.rect.bottom);
                    std::wstring label = (tab->is_pinned ? L"[P] " : L"") + (tab->is_suspended ? (L"[zZ] " + tab->title) : tab->title);
                    if (m_textFormat) {
                        m_dcTarget->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_textFormat.Get(),
                                              text_rc, active ? m_brText.Get() : m_brMuted.Get());
                    }
                } else if (hreg.kind == HitKind::NewTab) {
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f, 6.0f), m_brTabHover.Get());
                    DrawGlyph(hreg.kind, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::Minimize || hreg.kind == HitKind::Maximize || hreg.kind == HitKind::Close) {
                    if (hovered) {
                        m_dcTarget->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
                    }
                    DrawGlyph(hreg.kind, hreg.rect, m_brText.Get());
                } else if (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward || hreg.kind == HitKind::Reload ||
                           hreg.kind == HitKind::Home || hreg.kind == HitKind::Bookmark ||
                           hreg.kind == HitKind::HistoryBtn || hreg.kind == HitKind::Downloads ||
                           hreg.kind == HitKind::Extensions || hreg.kind == HitKind::Settings ||
                           hreg.kind == HitKind::FindPrev || hreg.kind == HitKind::FindNext || hreg.kind == HitKind::FindClose) {
                    const bool enabled = (hreg.kind == HitKind::Back) ? (active_tab && active_tab->can_go_back)
                                       : (hreg.kind == HitKind::Forward) ? (active_tab && active_tab->can_go_forward)
                                       : true;
                    if (hovered && enabled) {
                        m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f, 6.0f),
                                                         hreg.kind == HitKind::FindClose ? m_brDanger.Get() : m_brTabActive.Get());
                    }
                    const bool bm_filled = (hreg.kind == HitKind::Bookmark && m_tabs && m_tabs->IsActiveTabBookmarked());
                    DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get(), bm_filled);
                } else if (hreg.kind == HitKind::ZoomReset) {
                    m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f),
                                                     hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f, 8.0f), m_brPillBorder.Get(), 1.0f);
                    const int pct = static_cast<int>(std::lround(m_tabs->ActiveZoomFactor() * 100.0));
                    std::wstring zlbl = std::to_wstring(pct) + L"%";
                    if (m_badgeFormat) {
                        m_dcTarget->DrawTextW(zlbl.c_str(), static_cast<UINT32>(zlbl.size()), m_badgeFormat.Get(),
                                              hreg.rect, m_brAccent.Get());
                    }
                } else if (hreg.kind == HitKind::PromptEnable || hreg.kind == HitKind::PromptDisable || hreg.kind == HitKind::PromptReview) {
                    ID2D1Brush* fill = (hreg.kind == HitKind::PromptEnable)
                        ? m_brOk.Get()
                        : (hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f, 6.0f), fill);
                    const wchar_t* lbl = (hreg.kind == HitKind::PromptEnable)
                        ? L"Enable"
                        : (hreg.kind == HitKind::PromptDisable ? L"Disable" : L"Review");
                    if (m_badgeFormat) {
                        m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(),
                                              hreg.rect, hreg.kind == HitKind::PromptEnable ? m_brNav.Get() : m_brText.Get());
                    }
                }
            }

            // Pass 2: Tab close and revised speaker audio/mute badge
            for (const auto& hreg : m_hits) {
                const bool hovered = (hreg.kind == m_hover.kind && hreg.index == m_hover.index);
                if (hreg.kind == HitKind::TabClose) {
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 4.0f, 4.0f), m_brDanger.Get());
                    DrawGlyph(HitKind::TabClose, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::TabMute && m_tabs && hreg.index >= 0 && hreg.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hreg.index];
                    if (hovered) m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 5.0f, 5.0f), m_brTabHover.Get());
                    DrawGlyph(HitKind::TabMute, hreg.rect, m_brAccent.Get(), tab->is_muted);
                }
            }
        });

        // Bottom Download Bar strip
        const int bot_h = BottomChromeHeight();
        if (bot_h > 0 && m_tabs && m_tabs->LatestDownload()) {
            const auto* dl = m_tabs->LatestDownload();
            const int bot_y = h - bot_h;
            PaintStripCached(paint_dc, m_botStrip, bot_y, w, bot_h, [&]() {
                m_dcTarget->Clear(D2D1::ColorF(0x141A24));
                const float wf = static_cast<float>(w);
                m_dcTarget->DrawLine({0, 0.5f}, {wf, 0.5f}, m_brPillBorder.Get(), 1.0f);

                const float prog_w = std::max<float>(120.0f, wf - 230.0f);
                const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(
                    D2D1::RectF(12.0f, 6.0f, 12.0f + prog_w, static_cast<float>(bot_h - 6)), 6.0f, 6.0f);
                m_dcTarget->FillRoundedRectangle(track, m_brPill.Get());

                float frac = 0.0f;
                if (dl->status == DownloadStatus::Completed || dl->status == DownloadStatus::HandedOff) {
                    frac = 1.0f;
                } else if (dl->total_bytes > 0) {
                    frac = std::clamp(static_cast<float>(dl->bytes_received) / static_cast<float>(dl->total_bytes), 0.0f, 1.0f);
                }
                if (frac > 0.0f) {
                    const D2D1_ROUNDED_RECT fill = D2D1::RoundedRect(
                        D2D1::RectF(12.0f, 6.0f, 12.0f + prog_w * frac, static_cast<float>(bot_h - 6)), 6.0f, 6.0f);
                    m_dcTarget->FillRoundedRectangle(
                        fill, dl->status == DownloadStatus::Completed ? m_brOk.Get() : m_brTabActive.Get());
                }

                std::wstring status_txt = dl->filename + L"  -  ";
                if (dl->status == DownloadStatus::Completed) {
                    status_txt += L"Done (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
                } else if (dl->status == DownloadStatus::HandedOff) {
                    status_txt += L"Sent to External Download Manager";
                } else if (dl->status == DownloadStatus::Paused) {
                    status_txt += L"Paused (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
                } else if (dl->status == DownloadStatus::Interrupted) {
                    status_txt += L"Interrupted";
                } else {
                    status_txt += Utf8ToWide(FormatBytes(dl->bytes_received));
                    if (dl->total_bytes > 0) {
                        status_txt += L" / " + Utf8ToWide(FormatBytes(dl->total_bytes));
                    }
                }
                if (m_textFormat) {
                    D2D1_RECT_F tr{22.0f, 6.0f, 12.0f + prog_w - 10.0f, static_cast<float>(bot_h - 6)};
                    m_dcTarget->DrawTextW(status_txt.c_str(), static_cast<UINT32>(status_txt.size()),
                                          m_textFormat.Get(), tr, m_brText.Get());
                }

                for (const auto& hreg : m_hits) {
                    if (hreg.kind != HitKind::DlPauseResume && hreg.kind != HitKind::DlOpenFolder &&
                        hreg.kind != HitKind::DlDismiss) continue;
                    D2D1_RECT_F local = hreg.rect;
                    local.top -= static_cast<float>(bot_y);
                    local.bottom -= static_cast<float>(bot_y);
                    const bool hovered = (hreg.kind == m_hover.kind);
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(local, 6.0f, 6.0f),
                        hovered ? (hreg.kind == HitKind::DlDismiss ? m_brDanger.Get() : m_brTabActive.Get()) : m_brPill.Get());
                    if (hreg.kind == HitKind::DlDismiss) {
                        DrawGlyph(HitKind::DlDismiss, local, m_brText.Get());
                    } else if (m_badgeFormat) {
                        const wchar_t* lbl = (hreg.kind == HitKind::DlOpenFolder)
                            ? L"Folder"
                            : (dl->status == DownloadStatus::Paused ? L"Resume" : L"Pause");
                        m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(), local, m_brText.Get());
                    }
                }
            });
        }
    }

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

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
                const int border = 6;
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
                if (pt.y < kTabBarHeight) {
                    const auto hit = HitTestPoint(static_cast<float>(pt.x), static_cast<float>(pt.y));
                    if (hit.kind == HitKind::None) return HTCAPTION;
                }
                return HTCLIENT;
            }

            case WM_SIZE:
                LayoutControls();
                InvalidateAllChrome();
                return 0;

            case WM_MOUSEMOVE: {
                if (m_isFullscreen) return 0;
                if (!m_trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                    TrackMouseEvent(&tme);
                    m_trackingMouse = true;
                }
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                    m_hover = hit;
                    InvalidateAllChrome();
                }
                return 0;
            }

            case WM_MOUSELEAVE:
                m_trackingMouse = false;
                if (m_hover.kind != HitKind::None) {
                    m_hover = {};
                    InvalidateAllChrome();
                }
                return 0;

            case WM_RBUTTONUP: {
                if (m_isFullscreen || !m_tabs) return 0;
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if ((hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) &&
                    hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                    const auto& tab = m_tabs->Tabs()[hit.index];
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, 1, tab->is_pinned ? L"Unpin Tab" : L"Pin Tab");
                    AppendMenuW(menu, MF_STRING, 2, tab->is_muted ? L"Unmute Tab" : L"Mute Tab");
                    AppendMenuW(menu, MF_STRING, 3, L"Duplicate Tab");
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 4, L"Close Other Tabs");
                    AppendMenuW(menu, MF_STRING, 5, L"Close Tabs to the Right");
                    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &pt);
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) m_tabs->ToggleTabPin(hit.index);
                    else if (cmd == 2) m_tabs->ToggleTabMute(hit.index);
                    else if (cmd == 3) m_tabs->DuplicateTab(hit.index);
                    else if (cmd == 4) m_tabs->CloseOtherTabs(hit.index);
                    else if (cmd == 5) m_tabs->CloseTabsToRight(hit.index);
                }
                return 0;
            }

            case WM_APP_INTERNAL_ACTION: {
                std::unique_ptr<PendingInternalAction> act(reinterpret_cast<PendingInternalAction*>(lp));
                if (act) {
                    HandleInternalUiAction(act->action, act->value);
                }
                return 0;
            }

            case WM_MBUTTONUP: {
                if (m_isFullscreen || !m_tabs) return 0;
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) {
                    m_tabs->CloseTab(hit.index);
                }
                return 0;
            }

            case WM_LBUTTONDBLCLK: {
                if (m_isFullscreen || !m_tabs) return 0;
                const float py = static_cast<float>(GET_Y_LPARAM(lp));
                const float px = static_cast<float>(GET_X_LPARAM(lp));
                if (py < kTabBarHeight && HitTestPoint(px, py).kind == HitKind::None) {
                    m_tabs->CreateTab(m_config.home_url, true);
                }
                return 0;
            }

            case WM_LBUTTONUP: {
                if (m_isFullscreen) return 0;
                const auto hit = HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                              static_cast<float>(GET_Y_LPARAM(lp)));
                if (hit.kind == HitKind::Minimize) ShowWindow(m_hwnd, SW_MINIMIZE);
                else if (hit.kind == HitKind::Maximize) ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                else if (hit.kind == HitKind::Close) PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
                else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true);
                else if (hit.kind == HitKind::TabClose && m_tabs) m_tabs->CloseTab(hit.index);
                else if (hit.kind == HitKind::TabMute && m_tabs) m_tabs->ToggleTabMute(hit.index);
                else if (hit.kind == HitKind::Tab && m_tabs) m_tabs->ActivateTab(hit.index);
                else if (hit.kind == HitKind::Back && m_tabs) m_tabs->GoBack();
                else if (hit.kind == HitKind::Forward && m_tabs) m_tabs->GoForward();
                else if (hit.kind == HitKind::Reload && m_tabs) m_tabs->ReloadOrStop();
                else if (hit.kind == HitKind::Home && m_tabs) m_tabs->NavigateActive(kNewTabUrlW);
                else if (hit.kind == HitKind::ZoomReset && m_tabs) { m_tabs->ResetZoom(); LayoutControls(); }
                else if (hit.kind == HitKind::Bookmark && m_tabs) {
                    if (!m_tabs->ToggleActiveTabBookmark()) {
                        m_tabs->OpenOrFocusInternalTab(kBookmarksUrlW);
                    }
                } else if (hit.kind == HitKind::HistoryBtn && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kHistoryUrlW);
                } else if (hit.kind == HitKind::Downloads && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
                } else if (hit.kind == HitKind::Extensions && m_tabs) {
                    RefreshExtensionsAndMaybeDetect(false);
                    m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                } else if (hit.kind == HitKind::Settings && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                } else if (hit.kind == HitKind::PromptEnable) {
                    EnableDetectedAt(0);
                } else if (hit.kind == HitKind::PromptDisable) {
                    DisableDetectedAt(0);
                } else if (hit.kind == HitKind::PromptReview && m_tabs) {
                    m_tabs->OpenOrFocusInternalTab(kExtensionsUrlW);
                } else if (hit.kind == HitKind::FindPrev) TriggerFind(true);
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

            case WM_CTLCOLOREDIT: {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetTextColor(hdc, RGB(226, 232, 240));
                SetBkColor(hdc, RGB(28, 34, 46));
                return reinterpret_cast<LRESULT>(m_editBgBrush);
            }

            case WM_TIMER:
                if (wp == kSuspendTimerId && m_tabs) {
                    m_tabs->CheckIdleSuspension();
                }
                return 0;

            case WM_APP_UPDATE_RESULT: {
                std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lp));
                if (res) {
                    m_lastUpdate = *res;
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                }
                return 0;
            }

            case WM_APP_STORE_RESULT: {
                std::unique_ptr<StoreDownloadResult> res(reinterpret_cast<StoreDownloadResult*>(lp));
                if (res && m_tabs) {
                    if (res->ok) {
                        m_tabs->InstallExtensionFromFolder(res->unpacked_dir, [this](bool, const std::wstring& msg) {
                            m_bannerNotice = msg;
                            RefreshExtensionsAndMaybeDetect(false);
                        });
                    } else {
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
                PaintAll(dc);
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_CLOSE:
                if (m_tabs) {
                    m_tabs->SaveSessionTabs();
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
                m_tabs.reset();
                m_topStrip.Release();
                m_botStrip.Release();
                ReleaseD2DResources();
                SaveConfig(m_config);
                if (m_editBgBrush) DeleteObject(m_editBgBrush);
                if (m_editFont) DeleteObject(m_editFont);
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        // Suppress Windows single-line EDIT control ding/beep on Enter, Esc, Ctrl+A, and Tab
        if (msg == WM_CHAR) {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB || wp == 1 /*Ctrl+A*/) {
                return 0;
            }
        }
        if (msg == WM_KEYDOWN) {
            if (wp == VK_RETURN && self->m_tabs) {
                wchar_t buf[2048]{};
                GetWindowTextW(hwnd, buf, 2048);
                self->m_tabs->NavigateActive(buf);
                SetFocus(self->m_hwnd);
                return 0;
            }
            if (wp == VK_ESCAPE) {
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
        // Suppress Windows EDIT beep on Enter, Esc, Ctrl+A, and Tab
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
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origFindProc = nullptr;
    HBRUSH m_editBgBrush = nullptr;
    HFONT m_editFont = nullptr;
    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_findVisible = false;
    bool m_lastDownloadBarVisible = false;
    bool m_clearingBeforeExit = false;
    LONG m_savedStyle = 0;
    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};

    OffscreenStrip m_topStrip;
    OffscreenStrip m_botStrip;

    ComPtr<ID2D1Factory> m_d2dFactory;
    ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    ComPtr<IDWriteFactory> m_dwrite;
    ComPtr<IDWriteTextFormat> m_textFormat;
    ComPtr<IDWriteTextFormat> m_badgeFormat;

    ComPtr<ID2D1SolidColorBrush> m_brNav;
    ComPtr<ID2D1SolidColorBrush> m_brTabActive;
    ComPtr<ID2D1SolidColorBrush> m_brTabHover;
    ComPtr<ID2D1SolidColorBrush> m_brPill;
    ComPtr<ID2D1SolidColorBrush> m_brPillBorder;
    ComPtr<ID2D1SolidColorBrush> m_brAccent;
    ComPtr<ID2D1SolidColorBrush> m_brText;
    ComPtr<ID2D1SolidColorBrush> m_brMuted;
    ComPtr<ID2D1SolidColorBrush> m_brDanger;
    ComPtr<ID2D1SolidColorBrush> m_brOk;
    ComPtr<ID2D1SolidColorBrush> m_brPromptBg;

    AppConfig m_config;
    std::unique_ptr<TabManager> m_tabs;
    std::vector<HitRegion> m_hits;
    HitRegion m_hover{};

    UpdateCheckResult m_lastUpdate;
    std::wstring m_bannerNotice;
    std::vector<ExtensionInfo> m_cachedExtensions;
    std::vector<DetectedExtension> m_detectedExtensions;
};

} // namespace browsebai

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    browsebai::BrowserWindow app;
    int code = 0;
    if (app.Create(hInst)) {
        code = app.RunLoop();
    }
    CoUninitialize();
    return code;
}
