#pragma once

#include <windows.h>
#include <wrl.h>
#include <WebView2.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "config.hpp"
#include "dib_buffer.hpp"
#include "core_logic.hpp"
#include "internal_pages.hpp"
#include "ui_popups.hpp"
#include "mru_strip_popup.hpp"

namespace browsebai {

struct ExtensionInfo {
    std::wstring id;
    std::wstring name;
    bool enabled = true;
};

enum class DownloadStatus {
    InProgress,
    Paused,
    Completed,
    Interrupted,
};

struct DownloadItem {
    int id = 0;
    std::wstring filename;
    std::wstring url;
    std::wstring save_path;
    int64_t bytes_received = 0;
    int64_t total_bytes = 0;
    DownloadStatus status = DownloadStatus::InProgress;
    uint64_t last_ui_update_ms = 0;
    uint64_t completed_at_ms = 0;
    uint64_t speed_sample_ms = 0;
    int64_t speed_sample_bytes = 0;
    double speed_bps = 0.0;
    int64_t eta_seconds = -1;
    Microsoft::WRL::ComPtr<ICoreWebView2DownloadOperation> op;
    EventRegistrationToken bytes_token{};
    EventRegistrationToken state_token{};
};

struct TabFavicon {
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t generation = 0;
    std::vector<uint8_t> bgra; // 32bpp PBGRA for direct ID2D1Bitmap upload
};

struct TabTokens {
    EventRegistrationToken accel{};
    EventRegistrationToken zoom{};
    EventRegistrationToken web_msg{};
    EventRegistrationToken audio{};
    EventRegistrationToken muted{};
    EventRegistrationToken download{};
    EventRegistrationToken dl_dialog{};
    EventRegistrationToken fullscreen{};
    EventRegistrationToken nav_start{};
    EventRegistrationToken nav_done{};
    EventRegistrationToken source_changed{};
    EventRegistrationToken history_changed{};
    EventRegistrationToken title{};
    EventRegistrationToken new_win{};
    EventRegistrationToken win_close{};
    EventRegistrationToken proc_failed{};
    EventRegistrationToken favicon{};
    EventRegistrationToken status_bar{};
    EventRegistrationToken permission{};
    EventRegistrationToken web_res{};
    EventRegistrationToken ctx_menu{};
    EventRegistrationToken find_idx{};
    EventRegistrationToken find_cnt{};
};

struct PendingPermissionPrompt {
    std::string host;
    std::string kind;
    std::wstring display_label;
    Microsoft::WRL::ComPtr<ICoreWebView2PermissionRequestedEventArgs> args;
    Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
};

struct BrowserTab;
std::string TabHostUtf8(const BrowserTab& tab);

struct BrowserTab {
    int id = 0;
    int parent_tab_id = -1;
    std::wstring title = L"New Tab";
    std::wstring url = L"browsebai://newtab";
    bool is_loading = false;
    bool can_go_back = false;
    bool can_go_forward = false;
    bool is_suspended = false;
    bool is_discarded = false;
    bool is_internal_page = false;
    bool is_native_start = false;
    bool ad_filter_attached = false;
    bool find_events_wired = false;
    bool dark_css_injected = false;
    bool copy_unlock_injected = false;
    bool low_mem_target = false;
    bool snapshot_dirty = false;
    RECT last_bounds{};
    bool has_last_bounds = false;
    int last_visible = -1;
    bool is_pinned = false;
    bool is_private = false;
    bool contains_fullscreen = false;
    bool is_playing_audio = false;
    bool is_muted = false;
    double zoom_factor = 1.0;
    bool is_navigating = false;
    uint64_t suppress_zoom_until_ms = 0;
    uint64_t last_active_ms = 0;
    std::string cached_page_host;
    std::wstring helper_script_id;
    bool favicon_pending = false;
    int auto_refresh_sec = 0;
    double media_speed = 1.0;
    int media_boost_pct = 100;
    uint64_t next_refresh_ms = 0;
    std::wstring group_name;
    uint32_t group_color = 0;
    TabFavicon favicon{};

    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview;
    TabTokens tokens{};
};

class TabManager {
public:
    TabManager(HWND parent_hwnd, AppConfig& config, const std::string& profile_name = {});
    ~TabManager();

    void Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                    std::function<void(bool is_fullscreen)> on_fullscreen_changed,
                    std::function<bool(UINT vk, bool ctrl, bool shift)> on_accelerator,
                    std::function<void(const std::string& action, const std::string& value)> on_internal_action,
                    std::function<UiPageSnapshot()> snapshot_provider,
                    std::function<void()> on_profile_ready,
                    std::function<void(const std::wstring& status_url)> on_hover_url,
                    std::function<void(int tab_id)> on_tab_closed,
                    std::function<void()> on_config_dirty,
                    std::function<void(const std::string& ext_id, ExtensionStoreKind store)> on_crx_download,
                    const std::wstring& startup_url = L"",
                    bool initial_private = false,
                    std::unique_ptr<BrowserTab> adopted_tab = nullptr,
                    std::function<void(int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra)> on_favicon_ready = nullptr);

    int CreateTab(const std::wstring& initial_url, bool activate = true, bool is_private = false, bool lazy = false);
    int OpenOrFocusInternalTab(const std::wstring& internal_url);
    void CloseTab(int index);
    bool ReopenClosedTab();
    void ActivateTab(int index);
    bool CycleMruTab(bool reverse);
    std::vector<MruTabEntry> BuildMruTabList() const;
    void MoveTab(int from_index, int to_index, bool notify = true);
    std::unique_ptr<BrowserTab> DetachTab(int index);
    int AdoptTab(std::unique_ptr<BrowserTab> tab, int insert_index = -1);
    void ApplyDecodedFavicon(int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra);
    void SetWebContextMenuHandler(std::function<void(std::vector<DarkContextMenuItem>, std::function<void(int)>, std::function<void()>)> cb) {
        m_onWebContextMenu = std::move(cb);
    }
    bool HasProtectedOrAudibleLiveTab() const;
    std::vector<UiProcessEntry> CollectProcessList() const;
    bool TerminateProcessByPid(uint32_t pid);
    static void ReleaseSharedEnvironment();
    void NavigateActive(const std::wstring& raw_input);
    void GoBack();
    void GoForward();
    void ReloadOrStop();
    void ForceReloadWebTabs();
    void ResizeViewport(const RECT& bounds);
    void CheckIdleSuspension();
    void SetWindowMinimized(bool minimized);
    void ApplyBackgroundEcoQoS(bool enable_eco);
    void ApplyBoostMode();
    void ApplyChromeTheme();
    void PreconnectOrigin(const std::string& origin);
    size_t DiscardAllBackgroundTabs();
    void FlushDirtyConfig();
    const std::string& ProfileName() const { return m_profileName; }
    bool DeleteCurrentProfile();
    static constexpr UINT_PTR kSnapshotFlushTimerId = 14;
    void PushSnapshotToInternalTabs(bool force = false);
    void FlushPendingSnapshot();
    void ApplyProfilePreferences();
    void EnsureEnvironmentInitialized();
    void SyncAdShieldFilters();
    bool IsActiveTabNativeStart() const;

    // Audio, Pinning & Tab Actions
    void ToggleTabMute(int index);
    bool HasAnyAudibleTab() const;
    void TriggerActivePictureInPicture();
    void ShowPrintDialog();
    void ViewPageSource();
    bool FindInActiveTab(const std::wstring& term, bool match_case);
    void FindNextInActiveTab();
    void FindPrevInActiveTab();
    void StopFindInActiveTab();
    void StopFindInTabById(int tab_id);
    void SetFindMatchesHandler(std::function<void(int active_idx, int match_count)> cb) { m_onFindMatches = std::move(cb); }
    const PendingPermissionPrompt* ActivePermissionPrompt() const;
    void ResolvePendingPermission(bool allow, bool remember);
    void ToggleTabPin(int index);
    void DuplicateTab(int index);
    void CloseOtherTabs(int index);
    void CloseTabsToRight(int index);
    size_t CloseDuplicateTabs();

    // Native Ad Shield
    bool IsActiveSiteDarkModeEnabled() const;
    void ToggleActiveSiteDarkMode();
    bool IsActiveSiteCopyUnlockEnabled() const;
    bool ToggleActiveSiteCopyUnlock();
    void ClearActiveSiteData(std::function<void(bool ok)> on_done = nullptr);
    void SetTabAutoRefresh(int index, int seconds);
    bool HasAutoRefreshTabs() const;
    void TickAutoRefresh();
    void SyncMetaSeenBlockerToTabs();
    void SyncYouTubeAdGuardToTabs();
    void RecoverAfterNetworkChange();
    bool IsTabProtectedFromSleep(const BrowserTab* tab) const;
    bool IsActiveSiteProtected() const;
    bool ToggleSiteProtectedForTab(int index);
    bool SleepTab(int index);
    const std::vector<std::wstring>& ClosedTabs() const { return m_closedTabs; }

    // Side-by-Side Split View
    bool HasSplitView() const;
    int SplitTabIndex() const;
    int SplitDividerX() const;
    void ToggleSplitViewWithTab(int index);
    void OpenLinkInSplitView(const std::wstring& url, bool is_private = false);
    void CloseSplitView();
    void SetSplitRatio(float ratio);

    // Colored Collapsible Tab Groups
    void SetTabGroup(int index, const std::wstring& name, uint32_t color_rgb);
    void ClearTabGroup(int index);
    void ToggleGroupCollapse(const std::wstring& group_name);
    bool IsGroupCollapsed(const std::wstring& group_name) const;
    void RenameTabGroup(const std::wstring& old_name, const std::wstring& new_name);
    void SetTabGroupColor(const std::wstring& group_name, uint32_t color_rgb);
    void UngroupTabs(const std::wstring& group_name);
    void CloseTabGroup(const std::wstring& group_name);

    // Floating Extension Popup UI
    void OpenExtensionPopup(HINSTANCE hInst, int anchor_right_x, int anchor_top_y,
                            const std::wstring& ext_id, const std::wstring& ext_name,
                            bool ext_enabled, const std::wstring& url, float dpi_scale);
    void OpenToolbarFlyout(HINSTANCE hInst, int anchor_right_x, int anchor_top_y,
                           const std::string& flyout_kind, float dpi_scale,
                           bool auto_peek = false, uint64_t auto_hide_ms = 0);
    void NotifyActiveStorePageInstalled(const std::string& ext_id, const std::wstring& ext_name);
    void CloseExtensionPopup();
    void DestroyPooledFlyout();
    void EvictStalePooledController(bool force);
    void OpenLinkPreviewModal(const std::wstring& url, bool is_private = false);
    void CloseLinkPreviewModal();
    bool IsLinkPreviewOpen() const;
    bool IsExtensionPopupOpenFor(const std::wstring& ext_id) const;
    bool WasPopupClosedRecentlyFor(const std::wstring& popup_id, uint64_t within_ms = 260) const;
    std::wstring_view ActiveExtensionPopupId() const { return (m_extPopupHwnd && IsWindowVisible(m_extPopupHwnd)) ? std::wstring_view(m_extPopupId) : std::wstring_view{}; }
    bool PreResumeTabById(int tab_id);

    // Zoom
    void AdjustZoom(double delta);
    void ResetZoom();
    double ActiveZoomFactor() const;
    void SetDefaultZoom(double factor);
    void ClearSiteZoom(const std::string& host);


    // Bookmarks
    bool IsActiveTabBookmarked() const;
    bool ToggleActiveTabBookmark();

    // Downloads
    const std::vector<std::unique_ptr<DownloadItem>>& Downloads() const { return m_downloads; }
    const DownloadItem* LatestDownload() const;
    void ToggleDownloadPauseById(int dl_id);
    bool RetryDownloadById(int dl_id);
    void OpenDownloadFileById(int dl_id);
    void OpenDownloadFolderById(int dl_id);
    void DismissDownloadById(int dl_id);

    // Session & Privacy
    void SaveSessionTabs();
    void ClearBrowsingDataNow(std::function<void(bool ok)> on_done);
    void ClearCacheOnExit(std::function<void(bool ok)> on_done);
    void TranslateActiveTabToEnglish();
    void SyncAutoTranslateToTabs();
    void SyncMouseGesturesToTabs();
    void ToggleActiveTabReaderMode();
    void SetActiveTabMediaSpeed(double speed);
    void SetActiveTabVolumeBoost(int pct);
    bool TriggerActiveFbStoryDownload();
    void RecordCompletedNativeDownload(const std::wstring& filename, const std::wstring& url,
                                       const std::wstring& save_path, int64_t total_bytes);
    void SetFbStoryResultHandler(std::function<void(bool, std::wstring&&, std::wstring&&, std::wstring&&, int64_t, std::wstring&&)> cb) { m_onFbStoryResult = std::move(cb); }
    void CaptureActiveTabScreenshot(const std::filesystem::path& save_path, bool copy_to_clipboard,
                                    std::function<void(bool ok, const std::wstring& msg)> on_done);
    void SaveActiveTabAsPdf(const std::filesystem::path& save_path,
                            std::function<void(bool ok, const std::wstring& msg)> on_done);
    void DeliverTranslationResult(int tab_id, int req_id, const std::string& translated_utf8, bool ok);
    void SetTranslateReadyHandler(std::function<void(int tab_id, int req_id, std::string&& translated, bool ok)> cb) { m_onTranslateReady = std::move(cb); }
    void SetDownloadEventHandler(std::function<void(int dl_id, DownloadStatus status, const std::wstring& filename)> cb) { m_onDownloadEvent = std::move(cb); }

    // Extensions
    void InstallExtensionFromFolder(const std::filesystem::path& folder_path,
                                    std::function<void(bool ok, const std::wstring& message)> on_done);
    void GetInstalledExtensions(std::function<void(std::vector<ExtensionInfo>)> on_done);
    void SetExtensionEnabledById(const std::wstring& ext_id, bool enable,
                                 std::function<void(bool ok, const std::wstring& message)> on_done);
    void SoftReloadExtensionById(const std::wstring& ext_id,
                                 std::function<void(bool ok)> on_done);
    void WakeEnabledExtensions(std::function<void(int woke_count)> on_done);
    bool IsExtensionsWaking() const { return m_extensionsWaking || !m_extensionsStartupReady; }
    void MarkExtensionsStartupComplete();
    void WhenExtensionsReady(std::function<void()> cb);
    void RemoveExtensionById(const std::wstring& ext_id,
                             std::function<void(bool ok, const std::wstring& message)> on_done);

    const std::vector<std::unique_ptr<BrowserTab>>& Tabs() const { return m_tabs; }
    int ActiveIndex() const { return m_activeIndex; }
    BrowserTab* ActiveTab();
    const BrowserTab* ActiveTab() const;
    size_t SuspendedTabCount() const;
    size_t DiscardedTabCount() const;

private:
    Microsoft::WRL::ComPtr<ICoreWebView2Profile> GetActiveProfile() const;
    Microsoft::WRL::ComPtr<ICoreWebView2Profile7> GetActiveProfile7() const;
    Microsoft::WRL::ComPtr<ICoreWebView2Profile2> GetActiveProfile2() const;
    void UnregisterTabTokens(BrowserTab& tab);
    void UnregisterDownloadTokens(DownloadItem& item);
    void ApplyProfileSettingsToTab(ICoreWebView2* webview);
    void FetchFaviconForTab(int tab_id);
    void NavigateTabToCurrentUrl(BrowserTab* tab);
    HRESULT CreateControllerForProfile(HWND target_hwnd, bool is_private,
                                       ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler);
    void AttachWebViewToTab(int tab_id);
    void ConfigureAttachedController(int tab_id, ICoreWebView2Controller* controller, bool skip_initial_navigate = false, bool already_preconfigured = false);
    ICoreWebView2WebResourceResponse* GetOrCreateSeenOkResponse();
    void WireResourceShieldEvents(BrowserTab& tab, int tab_id);
    void WireContextMenuEvents(BrowserTab& tab);
    void WireDownloadEvents(BrowserTab& tab);
    void WireNavigationEvents(BrowserTab& tab, int tab_id);
    void WireTabLifecycleEvents(BrowserTab& tab, int tab_id);
    void PrewarmPooledController();
    void OpenTabForNewWindowRequest(ICoreWebView2NewWindowRequestedEventArgs* args, bool is_private, const std::wstring& target_url, int parent_tab_id = -1);
    void ApplyAdShieldFilters(BrowserTab& tab, bool enable);
    void SyncAdShieldForTab(BrowserTab& tab);
    void HandleBrowserProcessCrash();
    void ApplySiteDarkMode(BrowserTab& tab);
    void ApplySiteCopyUnlock(BrowserTab& tab);
    void InjectHostSpecificScriptsOnTab(BrowserTab& tab);
    void EnsureTranslatorScriptOnTab(BrowserTab& tab, bool run_immediately = false, bool manual = false);
    void EnsureFbStoryScriptOnTab(BrowserTab& tab, bool trigger_save = false);
    static LRESULT CALLBACK LinkPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void RecycleOrCloseController(BrowserTab& tab);
    void DiscardTabController(BrowserTab& tab);
    void EnforceLiveTabCap();
    BrowserTab* FindTabById(int tab_id);
    DownloadItem* FindDownloadById(int dl_id);
    void NotifyChanged(bool sync_url_bar);
    void LayoutVisibleControllers();
    void ResizeExtPopupToContent();
    static LRESULT CALLBACK ExtPopupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND m_hwnd = nullptr;
    AppConfig& m_config;
    std::string m_profileName;
    RECT m_viewport{};
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_env;
    std::vector<std::unique_ptr<BrowserTab>> m_tabs;
    std::unordered_map<int, BrowserTab*> m_tabsById;
    std::vector<std::wstring> m_closedTabs;
    std::vector<int> m_mruTabIds;
    std::vector<std::unique_ptr<DownloadItem>> m_downloads;
    std::vector<PendingPermissionPrompt> m_permQueue;
    std::unordered_set<std::wstring> m_collapsedGroups;
    std::wstring m_startupUrl;
    int m_splitTabId = -1;
    float m_splitRatio = 0.5f;
    HWND m_extPopupHwnd = nullptr;
    std::wstring m_extPopupId;
    int m_extPopupAnchorX = 0;
    int m_extPopupAnchorY = 0;
    float m_extPopupScale = 1.0f;
    uint64_t m_extPopupOpenedMs = 0;
    std::wstring m_lastClosedPopupId;
    uint64_t m_lastClosedPopupMs = 0;
    bool m_extPopupIsFlyout = false;
    bool m_flyoutHidden = false;
    bool m_flyoutLoaded = false;
    bool m_flyoutAutoPeek = false;
    uint64_t m_flyoutAutoHideMs = 0;
    uint64_t m_flyoutHiddenAtMs = 0;
    uint64_t m_lastSnapshotPushMs = 0;
    bool m_snapshotPending = false;
    struct PendingExtPopup {
        bool active = false;
        HINSTANCE hInst = nullptr;
        int anchor_x = 0;
        int anchor_y = 0;
        std::wstring ext_id;
        std::wstring ext_name;
        bool ext_enabled = true;
        std::wstring url;
        std::string flyout_kind;
        float dpi_scale = 1.0f;
    } m_pendingExtPopup;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_extPopupCtrl;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_extPopupWebView;
    EventRegistrationToken m_popupMsgTok{};
    EventRegistrationToken m_popupAccelTok{};
    EventRegistrationToken m_popupNewWinTok{};
    EventRegistrationToken m_popupNavTok{};
    std::string m_previewNonce;
    HWND m_previewHwnd = nullptr;
    HFONT m_previewFont = nullptr;
    HFONT m_previewSubFont = nullptr;
    std::wstring m_previewUrl;
    std::wstring m_previewTitle;
    bool m_previewPrivate = false;
    float m_previewScale = 1.0f;
    int m_previewHeaderH = 38;
    int m_previewHoverBtn = 0; // 0=none, 1=split, 2=open, 3=close, 4=back, 5=fwd, 6=copy
    bool m_previewTrackingMouse = false;
    bool m_previewCanGoBack = false;
    bool m_previewCanGoForward = false;
    uint64_t m_previewOpenedMs = 0;
    uint64_t m_previewCopiedUntilMs = 0;
    std::wstring m_previewPendingOpenUrl;
    RECT m_previewBtnBack{};
    RECT m_previewBtnFwd{};
    RECT m_previewBtnCopy{};
    RECT m_previewBtnSplit{};
    RECT m_previewBtnOpen{};
    RECT m_previewBtnClose{};
    DibBackBuffer m_previewHeaderBuf;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_previewCtrl;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_previewWebView;
    EventRegistrationToken m_previewAccelTok{};
    EventRegistrationToken m_previewTitleTok{};
    EventRegistrationToken m_previewSrcTok{};
    EventRegistrationToken m_previewHistTok{};
    EventRegistrationToken m_previewNewWinTok{};
    EventRegistrationToken m_previewWebResTok{};
    int m_activeIndex = -1;
    int m_nextTabId = 1;
    int m_nextDownloadId = 1;
    uint64_t m_faviconGen = 1;
    bool m_envReady = false;
    bool m_envInitializing = false;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_pooledCtrl;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_pooledWebView;
    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> m_cachedSeenOkResp;
    uint64_t m_pooledAtMs = 0;
    bool m_pooledPreconfigured = false;
    bool m_profilePrefsApplied = false;
    UINT32 m_browserPid = 0;
    bool m_profileNotified = false;
    bool m_extensionsWaking = false;
    bool m_extensionsStartupReady = false;
    std::wstring m_extPopupRetryUrl;
    std::wstring m_extPopupPendingOpenUrl;
    std::vector<std::function<void()>> m_onExtensionsReady;
    bool m_historyDirty = false;
    bool m_applyingZoom = false;
    mutable std::wstring m_bmCacheUrl;
    mutable uint64_t m_bmCacheGen = 0;
    mutable bool m_bmCacheResult = false;
    std::shared_ptr<std::atomic<bool>> m_alive;
    std::function<void(bool)> m_onStateChanged;
    std::function<void(bool)> m_onFullscreenChanged;
    std::function<bool(UINT, bool, bool)> m_onAccelerator;
    std::function<void(const std::string&, const std::string&)> m_onInternalAction;
    std::function<UiPageSnapshot()> m_snapshotProvider;
    std::function<void()> m_onProfileReady;
    std::function<void(const std::wstring&)> m_onHoverUrl;
    std::function<void(int)> m_onTabClosed;
    std::function<void()> m_onConfigDirty;
    std::function<void(const std::string&, ExtensionStoreKind)> m_onCrxDownload;
    void CloseTabEntryUnnotified(int idx);
    std::function<void(int, uint32_t, uint32_t, std::vector<uint8_t>&&)> m_onFaviconReady;
    std::function<void(std::vector<DarkContextMenuItem>, std::function<void(int)>, std::function<void()>)> m_onWebContextMenu;
    std::function<void(int, int)> m_onFindMatches;
    std::function<void(int, int, std::string&&, bool)> m_onTranslateReady;
    std::function<void(int, DownloadStatus, const std::wstring&)> m_onDownloadEvent;
    std::function<void(bool, std::wstring&&, std::wstring&&, std::wstring&&, int64_t, std::wstring&&)> m_onFbStoryResult;
};

} // namespace browsebai
