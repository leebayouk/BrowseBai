#pragma once

#include <windows.h>
#include <wrl.h>
#include <WebView2.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "adblock_engine.hpp"
#include "config.hpp"

namespace browsebai {

struct BrowserTab {
    int id = 0;
    std::wstring title = L"New Tab";
    std::wstring url = L"https://duckduckgo.com/";
    bool is_loading = false;
    bool can_go_back = false;
    bool can_go_forward = false;
    bool is_suspended = false;
    uint64_t last_active_ms = 0;
    std::atomic<uint32_t> blocked_count{0};

    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview;
};

class TabManager {
public:
    TabManager(HWND parent_hwnd, AppConfig& config, AdblockEngine& adblock);
    ~TabManager();

    void Initialize(std::function<void(bool sync_url_bar)> on_state_changed);
    int CreateTab(const std::wstring& initial_url, bool activate = true);
    void CloseTab(int index);
    void ActivateTab(int index);
    void NavigateActive(const std::wstring& raw_input);
    void GoBack();
    void GoForward();
    void ReloadOrStop();
    void ResizeViewport(const RECT& bounds);
    void CheckIdleSuspension();

    bool ToggleSiteShield();
    bool IsCurrentSiteShielded() const;

    const std::vector<std::unique_ptr<BrowserTab>>& Tabs() const { return m_tabs; }
    int ActiveIndex() const { return m_activeIndex; }
    BrowserTab* ActiveTab();
    const BrowserTab* ActiveTab() const;

private:
    void AttachWebViewToTab(int tab_id);
    BrowserTab* FindTabById(int tab_id);
    void NotifyChanged(bool sync_url_bar);

    HWND m_hwnd = nullptr;
    AppConfig& m_config;
    AdblockEngine& m_adblock;
    RECT m_viewport{};
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_env;
    std::vector<std::unique_ptr<BrowserTab>> m_tabs;
    int m_activeIndex = -1;
    int m_nextTabId = 1;
    bool m_envReady = false;
    std::shared_ptr<std::atomic<bool>> m_alive;
    std::function<void(bool)> m_onStateChanged;
};

} // namespace browsebai
