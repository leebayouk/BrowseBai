#pragma once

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
#include "win_msg_util.hpp"
#include "d2d_shared.hpp"
#include "gdi_raii.hpp"
#include "drop_target.hpp"
#include "window_dialogs.hpp"
#include "app_menu.hpp"
#include "ui_popups.hpp"
#include "ui_sounds.hpp"
#include "chrome_renderer.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "extension_store.hpp"
#include "internal_pages.hpp"
#include "tab_manager.hpp"
#include "updater.hpp"
#include "version.hpp"

namespace browsebai {

inline constexpr ULONG_PTR kCopyDataUrlMagic = 0x42425552u;       // "BBUR"
inline constexpr ULONG_PTR kCopyDataNewWindowMagic = 0x42424E57u; // "BBNW"
inline constexpr ULONG_PTR kCopyDataPrivateTabMagic = 0x42425054u; // "BBPT"
void ApplyWindowTaskbarIdentity(HWND hwnd);
void ClearWindowTaskbarIdentity(HWND hwnd);
constexpr UINT_PTR kSuspendTimerId = 1;
constexpr UINT_PTR kLoadAnimTimerId = 2;
constexpr UINT_PTR kTabAnimTimerId = 3;
constexpr UINT_PTR kConfigSaveTimerId = 4;
constexpr UINT_PTR kSuggestTimerId = 5;
constexpr UINT_PTR kHoverWakeTimerId = 8;
constexpr UINT_PTR kDownloadBadgeTimerId = 10;
constexpr UINT_PTR kRamPollTimerId = 11;
constexpr UINT_PTR kRamBurstTimerId = 12;
constexpr UINT_PTR kRamFlashTimerId = 13;
constexpr int kUrlEditId = 2001;
constexpr int kVertFilterEditId = 2004;
constexpr int kStartSearchEditId = 2005;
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
constexpr UINT WM_APP_BM_ICONS_READY = WM_APP + 21;
constexpr UINT WM_APP_WALLPAPER_READY = WM_APP + 22;
constexpr UINT WM_APP_SOUNDS_READY = WM_APP + 23;
constexpr UINT WM_APP_EXT_FOLDERS_SYNC = WM_APP + 24;
constexpr UINT WM_APP_TRANSLATE_RESULT = WM_APP + 25;
constexpr UINT WM_APP_RAM_READY = WM_APP + 26;
constexpr UINT WM_APP_NETWORK_CHANGED = WM_APP + 27;
constexpr UINT WM_APP_TAB_RAM_READY = WM_APP + 28;


struct TranslateResultPayload {
    int tab_id = 0;
    int req_id = 0;
    std::string translated;
    bool ok = false;
};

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

struct DecodedWallpaperPayload {
    std::wstring path;
    uint32_t w = 0;
    uint32_t h = 0;
    std::vector<uint8_t> pbgra;
};

struct PrewarmedSoundsPayload {
    std::array<std::vector<uint8_t>, static_cast<std::size_t>(UiSoundKind::Count)> wavs;
};

struct ExtFolderSyncPayload {
    std::vector<std::filesystem::path> folders_to_remember;
};


void ReleaseSingleInstanceMutex();
void DisableJobKillOnCloseForUpdate();
void CleanupOldUpdateFiles();
int64_t QueryCombinedJobRamBytes();
inline bool IsClickableHit(HitKind k) { return k != HitKind::None; }

class BrowserWindow;
BrowserWindow* OpenInProcessWindow(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
                                   bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                                   const POINT* spawn_screen_pt = nullptr, const std::string& profile_name = {});
void RetireBrowserWindow(BrowserWindow* win);
void CloseAllWindowsForUpdate();
size_t GetOpenWindowCount();
bool AllOtherWindowsClosed(const BrowserWindow* self);
bool FocusProfileWindow(const std::string& profile_name);
struct OpenWindowTabRef {
    HWND hwnd = nullptr;
    int tab_index = 0;
    std::string profile_name;
    std::wstring title;
    std::wstring url;
    bool is_active = false;
    bool is_playing_audio = false;
    bool is_muted = false;
    bool is_suspended = false;
    bool is_discarded = false;
};
std::vector<OpenWindowTabRef> CollectAllOpenWindowTabs(HWND exclude_hwnd = nullptr);
bool FocusWindowAndTab(HWND target_hwnd, int tab_index);
BrowserWindow* FindTabDropTargetWindow(const BrowserWindow* source, POINT screen_pt);

class BrowserWindow {
public:
    explicit BrowserWindow(AppConfig& shared_config) : m_config(shared_config) {}

    HWND Hwnd() const { return m_hwnd; }
    bool IsVerticalTabsEnabled() const { return m_config.vertical_tabs_enabled; }
    int TabDropStripExtentPx() const;
    bool AcceptDroppedTab(std::unique_ptr<BrowserTab> tab, POINT screen_pt);

    bool Create(HINSTANCE hInst, const std::wstring& startup_url = L"", bool skip_auto_update = false,
                bool initial_private = false, std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                const POINT* spawn_screen_pt = nullptr, const std::string& profile_name = {});
    const std::string& ProfileName() const { return m_profileName; }
    const TabManager* Tabs() const { return m_tabs.get(); }
    void FocusTabByIndex(int tab_index);



private:
    bool HasUpdateBanner() const;

    bool HasPermissionBanner() const;

    static double QueryNowSec();

    void UpdateMonitorRefreshHz();

    void SyncAnimTimerPrecision();

    void SetDragTimerPrecision(bool enable);

    void StartTabAnimTimer(UINT interval_ms = 0);

    void StartUpdateDownloadAsync();

    bool HasExtensionPromptBar() const;

    static std::wstring MakeMonogram(const std::wstring& name);

    void StartStoreExtensionInstall(const std::string& url_or_id, ExtensionStoreKind store, bool auto_pin);

    void RememberSavedExtensionFolder(const std::filesystem::path& folder_path);

    void ForgetSavedExtensionFolder(const std::string& ext_id, const std::string& ext_name);

    void DeduplicateInstalledExtensions(const std::string& preferred_id = "");

    void RebuildPinnedExtensionBadges();

    void RebuildQuickLinkIcons();


    void RebuildBookmarkIcons();

    void ClearDismissedForExtension(const std::string& ext_id, const std::string& ext_name);

    double ActiveTabBaselineZoom() const;

    int MeasureEditTextHeight() const;

    void FocusUrlEdit();

    void FocusStartSearchEdit();

    void FocusNewTabSearch();

    void OpenFindBar();

    void CloseFindBar();

    void RepositionFindBar();

    HWND ActiveSearchEdit() const;

    void SyncUrlEditVisibility();

    void SyncStartSearchEditVisibility();

    bool ShowZoomPill() const;

    ChromeRenderState BuildRenderState() const;

    void ToggleVerticalTabs();

    void ToggleSidebarCollapsed();

    void ClearVertTabFilter();

    void ActivateFirstFilteredTab();

    void ShowToast(const std::wstring& message);

    std::string ActiveAccentId() const;
    uint32_t ActiveAccentRgb() const;
    std::vector<BookmarkItem>& ActiveBookmarks();
    const std::vector<BookmarkItem>& ActiveBookmarks() const;
    void SaveActiveBookmarks();
    std::vector<HistoryItem>& ActiveHistory();
    const std::vector<HistoryItem>& ActiveHistory() const;
    std::wstring& ActiveDownloadDir();
    const std::wstring& ActiveDownloadDir() const;
    void SaveActiveProfileData();
    ExtensionLaunchInfo GetCachedExtensionLaunchInfo(const std::wstring& ext_id, const std::wstring& ext_name);
    void SyncTaskbarDownloadProgress();
    void RefreshDefaultBrowserStatusCache() const;
    void ApplyAccentColor();
    void ApplyChromeTheme();

    void ScheduleConfigSave();

    void FlushConfigSave(bool sync = false, bool force = false);

    void LaunchNewWindow(const std::wstring& initial_url = L"", bool initial_private = false,
                         std::unique_ptr<BrowserTab> adopted_tab = nullptr, const POINT* spawn_pt = nullptr,
                         const std::string* profile_override = nullptr);
    void ShowProfileSwitcherAt(const D2D1_RECT_F& btn_rect);

    void ShowAppMenuAt(const D2D1_RECT_F& btn_rect);

    void HandleAppMenuCommand(AppMenuCommand cmd);

    void HideAddQuickLinkPopup();

    void ShowAddQuickLinkPopup();

    void SaveQuickLinkFromPopup();

    void UpdateLoadingTimer();
    void SyncRamPollTimer();
    bool EffectiveBookmarksBarVisible() const;
    bool ShouldShowDownloadsButton() const;


    void StartNetworkChangeMonitor();

    void StopNetworkChangeMonitor();

    void HandleDownloadEvent(int dl_id, DownloadStatus status, const std::wstring& filename);

    void PeekDownloadsFlyout(uint64_t auto_hide_ms);

    void OpenAnchoredToolbarFlyout(const std::string& flyout_kind);

    void InvalidateStartPageArea();


    void CreateChildControls();

    void RecreateEditFonts();

    void CreateTooltipControl();

    void UpdateTooltipText(const wchar_t* text);

    void CreateHoverPreviewWindow();

    void UpdateHoverPreview(const std::wstring& status_url);

    void HideAutocomplete();

    void RenderAutocompleteList();

    void UpdateAutocomplete();

    bool AcceptAutocompleteAt(int sel);

    bool AcceptAutocompleteSelection();

    UiPageSnapshot BuildSnapshot() const;

    void RefreshExtensionsAndMaybeDetect(bool run_detector);

    void EnableDetectedAt(size_t idx);

    void DisableDetectedAt(size_t idx);


    void RefreshCachedRamMb();
    void RefreshCachedRamMbAsync();



    void StartUpdateCheckAsync(bool show_checking_status);
    void StartWallpaperDecodeAsync();
    void StartPrewarmSoundsAsync();

    void HandleInternalUiAction(const std::string& action, const std::string& value);

    void OpenQuickSwitcher();

public:
    bool HandleAccelerator(UINT vk, bool ctrl, bool shift);

    void SetFullscreenMode(bool fullscreen);

private:
    void InvalidateAllChrome();

    void InvalidateChromeRect(const D2D1_RECT_F& r, int pad = 10);

    void InvalidateHoverTransition(const HitRegion& prev_hit, const HitRegion& next_hit);

    void InvalidateTabStrip();
    void InvalidateNavBar();
    void InvalidateLoadingProgressBar();

    void SyncUrlBarFromActiveTab();

    void LayoutControls();
    void HandleOleDragOver(POINT screen_pt, bool can_accept);
    void HandleOleDragLeave();
    void HandleDroppedUrl(const std::wstring& url, POINT screen_pt);
    void HandleDroppedFiles(const std::vector<std::wstring>& paths, POINT screen_pt);

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    bool HandleAsyncAppMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& out_res);
    void HandleRightClickContextMenu(int px, int py);

    static LRESULT CALLBACK QuickLinkEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK QuickLinkAddWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK HoverPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK VertFilterEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK StartSearchEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_urlEdit = nullptr;
    HWND m_vertFilterEdit = nullptr;
    HWND m_startSearchEdit = nullptr;
    HWND m_tooltip = nullptr;
    HWND m_hoverPreview = nullptr;
    HWND m_qlAddWnd = nullptr;
    HWND m_qlTitleEdit = nullptr;
    HWND m_qlUrlEdit = nullptr;
    WNDPROC m_origQlEditProc = nullptr;
    WNDPROC m_origEditProc = nullptr;
    WNDPROC m_origVertFilterProc = nullptr;
    WNDPROC m_origStartSearchProc = nullptr;
    ScopedBrush m_editBgBrush;
    ScopedBrush m_filterBgBrush;
    ScopedBrush m_startSearchBgBrush;
    COLORREF m_editBgColor = RGB(13, 17, 23);
    COLORREF m_startSearchBgColor = RGB(17, 22, 30);
    COLORREF m_editTextColor = RGB(230, 237, 243);
    ScopedBrush m_hoverBgBrush;
    ScopedFont m_editFont;
    UINT m_dpi = 96;

    bool m_trackingMouse = false;
    bool m_isFullscreen = false;
    bool m_isMinimized = false;
    bool m_isWindowActive = true;
    bool m_externalFullscreen = false;
    bool m_clearingBeforeExit = false;
    bool m_updateBannerDismissed = false;
    bool m_skipAutoUpdate = false;
    bool m_autoPinNextExt = false;
    bool m_savedExtsRestored = false;
    int m_savedExtsRestoring = 0;
    bool m_extensionsWokenOnStartup = false;
    mutable uint64_t m_cachedRamMb = 0;
    bool m_ramTrimFlash = false;
    uint64_t m_lastAutoTrimMs = 0;
    std::string m_lastPreconnectOrigin;
    uint64_t m_lastPreconnectMs = 0;
    bool m_updateInProgress = false;
    int m_updatePercent = 0;
    float m_updateAnimPercent = 0.0f;
    uint64_t m_lastUpdatePushMs = 0;
    std::wstring m_updateStageText;
    std::wstring m_updateErrorText;
    bool m_tabAnimActive = false;
    bool m_configDirty = false;
    bool m_lastPermBannerVisible = false;
    bool m_lastAudibleVisible = false;
    size_t m_lastTabCount = 0;
    bool m_loadTimerActive = false;
    bool m_dlBadgeTimerActive = false;
    HMODULE m_iphlpMod = nullptr;
    HANDLE m_netNotifyHandle = nullptr;
    uint64_t m_lastNetRecoveryMs = 0;
    float m_loadSpinDeg = 0.0f;
    bool m_suppressAutoChange = false;
    bool m_urlSelectAllOnMouseUp = false;
    bool m_urlCtxMenuOpen = false;
    bool m_updateStagedForExit = false;
    mutable DefaultBrowserStatus m_cachedDefaultBrowser{};
    mutable bool m_defaultBrowserQueried = false;
    bool m_isDraggingTab = false;
    int m_dragTabIndex = -1;
    float m_dragStartX = 0.0f;
    float m_dragStartY = 0.0f;
    float m_dragPointerX = 0.0f;
    float m_dragPointerY = 0.0f;
    float m_dragGrabOffsetX = 0.0f;
    float m_dragGrabOffsetY = 0.0f;
    double m_lastDragPaintSec = 0.0;
    bool m_dragNeedsFlush = false;
    bool m_lastShowDetachCue = false;
    bool m_dragTimerPrecisionActive = false;
    UINT m_tabAnimIntervalMs = 0;
    int m_monitorHz = 60;
    double m_lastHoverHitSec = 0.0;
    mutable std::string m_cachedUpdateTagSrc;
    mutable std::wstring m_cachedUpdateTagW;
    mutable std::string m_cachedSearchEngineId;
    mutable std::wstring m_cachedSearchEngineNameW;
    mutable std::wstring m_cachedSecUrlW;
    mutable UrlSecurityKind m_cachedSecKind = UrlSecurityKind::Internal;
    float m_tabScrollX = 0.0f;
    float m_tabScrollTargetX = 0.0f;
    float m_vertTabScrollY = 0.0f;
    float m_vertTabScrollTargetY = 0.0f;
    float m_sidebarAnimW = 0.0f;
    std::wstring m_vertTabFilter;
    std::string m_settingsCatTarget;
    uint64_t m_settingsCatSeq = 0;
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
    FindBarPopup m_findBar;
    int m_lastFindTabId = -1;
    int m_dragBookmarkIndex = -1;
    bool m_isDraggingBookmark = false;
    int m_editingBookmarkIndex = -1;
    int m_editingQuickLinkIndex = -1;
    int m_dragQuickLinkIndex = -1;
    bool m_isDraggingQuickLink = false;
    float m_dragQlPointerX = 0.0f;
    float m_dragQlPointerY = 0.0f;
    float m_dragQlGrabOffsetX = 0.0f;
    float m_dragQlGrabOffsetY = 0.0f;
    mutable std::wstring m_cachedPermUrlW;
    mutable size_t m_cachedPermCount = 0;
    mutable bool m_cachedSiteHasPerms = false;
    bool m_urlSuppressInline = false;
    bool m_lastShowZoomPill = false;
    bool m_lastNativeStartVisible = false;
    bool m_lastCanGoForward = false;
    bool m_lastBookmarksBarVisible = false;
    bool m_lastDownloadsBtnVisible = true;
    uint32_t m_ramPollIntervalMs = 0;
    UiSoundEngine m_sounds;
    AppConfig& m_config;
    std::string m_profileName;
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    Microsoft::WRL::ComPtr<BrowserDropTarget> m_dropTarget;
    ScopedBrush m_qlBgBrush;
    ScopedBrush m_qlFieldBrush;
    ScopedPen m_qlBorderPen;
    ScopedFont m_qlTitleFont;
    ScopedFont m_qlLabelFont;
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
    std::vector<QuickLinkIconBadge> m_bookmarkIcons;
    std::unordered_map<std::wstring, ExtensionLaunchInfo> m_extLaunchCache;
    Microsoft::WRL::ComPtr<ITaskbarList3> m_taskbarList;
    uint64_t m_extIconGen = 1;
    uint64_t m_qlIconGen = 1;
    uint64_t m_bmIconGen = 1;
    uint64_t m_suggestGen = 0;
    std::string m_pendingSuggestQuery;
    int m_cachedNavBarY = 34;
    int m_cachedNavBarH = 38;
    RECT m_lastUrlEditRect{};
    bool m_hasLastUrlEditRect = false;
    RECT m_lastVertFilterRect{};
    bool m_hasLastVertFilterRect = false;
    RECT m_lastStartSearchRect{};
    bool m_hasLastStartSearchRect = false;
    int m_hoverWakeTabId = -1;
};

int RunAppMessageLoop();

} // namespace browsebai
