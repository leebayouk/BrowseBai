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
#include <vector>

#include "adblock_engine.hpp"
#include "config.hpp"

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
    HandedOff,
};

struct DownloadItem {
    int id = 0;
    std::wstring filename;
    std::wstring url;
    std::wstring save_path;
    int64_t bytes_received = 0;
    int64_t total_bytes = 0;
    DownloadStatus status = DownloadStatus::InProgress;
    Microsoft::WRL::ComPtr<ICoreWebView2DownloadOperation> op;
};

struct BrowserTab {
    int id = 0;
    std::wstring title = L"New Tab";
    std::wstring url = L"browsebai://newtab";
    bool is_loading = false;
    bool can_go_back = false;
    bool can_go_forward = false;
    bool is_suspended = false;
    bool contains_fullscreen = false;
    bool is_playing_audio = false;
    bool is_muted = false;
    double zoom_factor = 1.0;
    uint64_t last_active_ms = 0;
    std::atomic<uint32_t> blocked_count{0};

    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview;
};

class TabManager {
public:
    TabManager(HWND parent_hwnd, AppConfig& config, AdblockEngine& adblock);
    ~TabManager();

    void Initialize(std::function<void(bool sync_url_bar)> on_state_changed,
                    std::function<void(bool is_fullscreen)> on_fullscreen_changed,
                    std::function<bool(UINT vk, bool ctrl, bool shift)> on_accelerator);

    int CreateTab(const std::wstring& initial_url, bool activate = true);
    void CloseTab(int index);
    bool ReopenClosedTab();
    void ActivateTab(int index);
    void NavigateActive(const std::wstring& raw_input);
    void GoBack();
    void GoForward();
    void ReloadOrStop();
    void ResizeViewport(const RECT& bounds);
    void CheckIdleSuspension();

    // Audio & Mute
    void ToggleTabMute(int index);

    // Zoom
    void AdjustZoom(double delta);
    void ResetZoom();
    double ActiveZoomFactor() const;

    // Find in Page
    void FindInActivePage(const std::wstring& query, bool backwards);

    // Shield
    bool ToggleSiteShield();
    bool IsCurrentSiteShielded() const;

    // Downloads
    const DownloadItem* LatestDownload() const;
    void ToggleLatestDownloadPause();
    void CancelOrDismissLatestDownload();
    void OpenLatestDownloadFolder();
    bool HasActiveDownloadBar() const { return !m_downloads.empty(); }

    // Session & Privacy
    void SaveSessionTabs();
    void ClearBrowsingDataNow(std::function<void(bool ok)> on_done);

    // Extensions
    void InstallExtensionFromFolder(const std::filesystem::path& folder_path,
                                    std::function<void(bool ok, const std::wstring& message)> on_done);
    void InstallExtensionFromZip(const std::filesystem::path& zip_path,
                                 std::function<void(bool ok, const std::wstring& message)> on_done);
    void GetInstalledExtensions(std::function<void(std::vector<ExtensionInfo>)> on_done);
    void RemoveExtensionById(const std::wstring& ext_id,
                             std::function<void(bool ok, const std::wstring& message)> on_done);

    const std::vector<std::unique_ptr<BrowserTab>>& Tabs() const { return m_tabs; }
    int ActiveIndex() const { return m_activeIndex; }
    BrowserTab* ActiveTab();
    const BrowserTab* ActiveTab() const;
    size_t SuspendedTabCount() const;

private:
    Microsoft::WRL::ComPtr<ICoreWebView2Profile7> GetActiveProfile7() const;
    Microsoft::WRL::ComPtr<ICoreWebView2Profile2> GetActiveProfile2() const;
    void NavigateTabToCurrentUrl(BrowserTab* tab);
    void AttachWebViewToTab(int tab_id);
    BrowserTab* FindTabById(int tab_id);
    DownloadItem* FindDownloadById(int dl_id);
    void NotifyChanged(bool sync_url_bar);

    HWND m_hwnd = nullptr;
    AppConfig& m_config;
    AdblockEngine& m_adblock;
    RECT m_viewport{};
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_env;
    std::vector<std::unique_ptr<BrowserTab>> m_tabs;
    std::vector<std::wstring> m_closedTabs;
    std::vector<std::unique_ptr<DownloadItem>> m_downloads;
    int m_activeIndex = -1;
    int m_nextTabId = 1;
    int m_nextDownloadId = 1;
    bool m_envReady = false;
    std::shared_ptr<std::atomic<bool>> m_alive;
    std::function<void(bool)> m_onStateChanged;
    std::function<void(bool)> m_onFullscreenChanged;
    std::function<bool(UINT, bool, bool)> m_onAccelerator;
};

} // namespace browsebai
