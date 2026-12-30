#include "tab_manager.hpp"
#include "core_logic.hpp"
#include "bg_worker.hpp"
#include "extension_store.hpp"
#include <psapi.h>
#include <algorithm>
#include <cmath>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace browsebai {

void TabManager::CheckIdleSuspension() {
    FlushDirtyConfig();
    MEMORYSTATUSEX mem_st{};
    mem_st.dwLength = sizeof(mem_st);
    const uint32_t mem_load_pct = GlobalMemoryStatusEx(&mem_st) ? static_cast<uint32_t>(mem_st.dwMemoryLoad) : 0u;
    const bool ram_pressure = ShouldEvictIdlePoolsUnderRamPressure(mem_load_pct);
    const bool is_ultralight = (NormalizeMemoryMode(m_config.memory_mode) == "ultralight");
    EvictStalePooledController(is_ultralight || ram_pressure);
    const uint64_t now = GetTickCount64();
    if (m_extPopupIsFlyout && m_flyoutHidden &&
        (ram_pressure || ShouldEvictHiddenFlyout(now, m_flyoutHiddenAtMs, is_ultralight))) {
        DestroyPooledFlyout();
    }
    const uint64_t base_suspend_ms = m_config.idle_suspend_minutes * 60ULL * 1000ULL;
    const uint64_t suspend_ms = ComputeEffectiveSuspendThresholdMs(base_suspend_ms, mem_load_pct);
    const uint64_t discard_ms = m_config.hard_discard_minutes * 60ULL * 1000ULL;
    auto alive = m_alive;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || tab->is_native_start) continue;

        TabSuspendState st{};
        st.is_active = (i == m_activeIndex) || (m_splitTabId != -1 && tab->id == m_splitTabId);
        const bool is_prot = IsTabProtectedFromSleep(tab.get());
        if (tab->webview && !tab->low_mem_target &&
            ShouldApplyLowMemTargetToBgTab(st.is_active, tab->is_suspended, tab->is_discarded,
                                           tab->is_playing_audio, tab->is_pinned, is_prot)) {
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19 &&
                SUCCEEDED(wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW))) {
                tab->low_mem_target = true;
            }
        }
        if (is_prot) continue;
        st.is_pinned = tab->is_pinned;
        st.is_audible = tab->is_playing_audio;
        st.is_suspended = tab->is_suspended;
        st.last_active_ms = tab->last_active_ms;

        // Stage 2: Hard Discard long-sleeping background tabs to reclaim 100% renderer & host tab RAM
        if (tab->controller && ShouldHardDiscardTab(st, now, discard_ms)) {
            DiscardTabController(*tab);
            NotifyChanged(false);
            PushSnapshotToInternalTabs();
            continue;
        }

        // Stage 1: Soft Suspend via WebView2 TrySuspend() (automatically drops MemoryUsageTargetLevel to LOW)
        if (!ShouldSuspendTab(st, now, suspend_ms) || !tab->webview) continue;

        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
            const int tid = tab->id;
            wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [this, alive, tid](HRESULT err, BOOL is_successful) -> HRESULT {
                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                    if (SUCCEEDED(err) && is_successful) {
                        if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t && t->id != m_splitTabId) {
                            t->is_suspended = true;
                            t->low_mem_target = true;
                            NotifyChanged(false);
                            PushSnapshotToInternalTabs();
                        }
                    }
                    return S_OK;
                }).Get());
        }
    }
}

void TabManager::ApplyBackgroundEcoQoS(bool enable_eco) {
#ifdef PROCESS_POWER_THROTTLING_EXECUTION_SPEED
    if (!m_env) return;
    if (enable_eco && HasProtectedOrAudibleLiveTab()) return;
    ComPtr<ICoreWebView2Environment8> env8;
    if (FAILED(m_env.As(&env8)) || !env8) return;
    ComPtr<ICoreWebView2ProcessInfoCollection> infos;
    if (FAILED(env8->GetProcessInfos(&infos)) || !infos) return;
    UINT32 count = 0;
    if (FAILED(infos->get_Count(&count))) return;
    PROCESS_POWER_THROTTLING_STATE pts{};
    pts.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pts.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pts.StateMask = enable_eco ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<ICoreWebView2ProcessInfo> info;
        if (FAILED(infos->GetValueAtIndex(i, &info)) || !info) continue;
        COREWEBVIEW2_PROCESS_KIND kind{};
        INT32 pid = 0;
        if (FAILED(info->get_Kind(&kind)) || FAILED(info->get_ProcessId(&pid)) || pid <= 0) continue;
        const bool target_proc = enable_eco
            ? (kind == COREWEBVIEW2_PROCESS_KIND_RENDERER)
            : (kind == COREWEBVIEW2_PROCESS_KIND_RENDERER ||
               kind == COREWEBVIEW2_PROCESS_KIND_BROWSER ||
               kind == COREWEBVIEW2_PROCESS_KIND_GPU);
        if (target_proc) {
            HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION, FALSE, static_cast<DWORD>(pid));
            if (hp) {
                SetProcessInformation(hp, ProcessPowerThrottling, &pts, sizeof(pts));
                CloseHandle(hp);
            }
        }
    }
#else
    (void)enable_eco;
#endif
}

void TabManager::ApplyBoostMode() {
    ApplyBackgroundEcoQoS(false);
    if (m_config.boost_mode) {
        PrewarmPooledController();
    }
}

void TabManager::SetWindowMinimized(bool minimized) {
    ApplyBackgroundEcoQoS(minimized && !m_config.boost_mode);
    if (minimized) {
        if (m_snapshotPending) {
            m_snapshotPending = false;
            if (m_hwnd) KillTimer(m_hwnd, kSnapshotFlushTimerId);
            if (auto* act = ActiveTab(); act && act->is_internal_page) act->snapshot_dirty = true;
            if (m_splitTabId != -1) {
                if (auto* sp = FindTabById(m_splitTabId); sp && sp->is_internal_page) sp->snapshot_dirty = true;
            }
        }
        CloseLinkPreviewModal();
        DestroyPooledFlyout();
        EvictStalePooledController(true);
    }
    auto apply_mem_level = [this, minimized](BrowserTab* tab) {
        if (!tab || !tab->webview || tab->is_suspended) return;
        const bool want_low = minimized && !tab->is_playing_audio && !IsTabProtectedFromSleep(tab);
        if (tab->low_mem_target == want_low) return;
        ComPtr<ICoreWebView2_19> wv19;
        if (SUCCEEDED(tab->webview.As(&wv19)) && wv19 &&
            SUCCEEDED(wv19->put_MemoryUsageTargetLevel(
                want_low ? COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW
                         : COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL))) {
            tab->low_mem_target = want_low;
        }
    };
    apply_mem_level(ActiveTab());
    if (m_splitTabId != -1) {
        apply_mem_level(FindTabById(m_splitTabId));
    }
    if (!minimized) {
        if (auto* act = ActiveTab(); act && act->is_internal_page && act->snapshot_dirty) {
            PushSnapshotToInternalTabs(true);
        }
    }
}

void TabManager::EnforceLiveTabCap() {
    const size_t cap = ClampMaxLiveTabs(m_config.max_live_tabs);
    if (cap == 0) return;
    std::vector<LiveTabCandidate> cands;
    cands.reserve(m_tabs.size());
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        const auto& t = m_tabs[static_cast<size_t>(i)];
        LiveTabCandidate c{};
        if (t) {
            c.has_controller = (t->controller != nullptr);
            c.is_native_start = t->is_native_start;
            c.is_active_or_split = (i == m_activeIndex) || (m_splitTabId != -1 && t->id == m_splitTabId);
            c.is_pinned = t->is_pinned;
            c.is_audible = t->is_playing_audio;
            c.is_protected = IsTabProtectedFromSleep(t.get());
            c.last_active_ms = t->last_active_ms;
        }
        cands.push_back(c);
    }
    const int victim = SelectLruDiscardCandidateIndex(cands, cap);
    if (victim >= 0 && victim < static_cast<int>(m_tabs.size()) && m_tabs[static_cast<size_t>(victim)]) {
        DiscardTabController(*m_tabs[static_cast<size_t>(victim)]);
        NotifyChanged(false);
        PushSnapshotToInternalTabs();
    }
}

void TabManager::DiscardTabController(BrowserTab& tab) {
    ApplyAdShieldFilters(tab, false);
    UnregisterTabTokens(tab);
    if (tab.controller) {
        tab.controller->Close();
        tab.controller.Reset();
    }
    tab.webview.Reset();
    tab.has_last_bounds = false;
    tab.last_visible = -1;
    tab.is_suspended = true;
    tab.is_discarded = true;
    tab.is_loading = false;
    tab.is_navigating = false;
    tab.is_playing_audio = false;
    tab.find_events_wired = false;
    tab.dark_css_injected = false;
    tab.copy_unlock_injected = false;
    tab.low_mem_target = false;
    tab.helper_script_id.clear();
    tab.media_speed = 1.0;
    tab.media_boost_pct = 100;
}

size_t TabManager::DiscardAllBackgroundTabs() {
    size_t count = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || !tab->controller || tab->is_native_start) continue;
        if (i == m_activeIndex || tab->is_pinned || tab->is_playing_audio || tab->id == m_splitTabId || IsTabProtectedFromSleep(tab.get())) continue;
        DiscardTabController(*tab);
        ++count;
    }
    EvictStalePooledController(true);
    if (m_extPopupIsFlyout && m_flyoutHidden) {
        DestroyPooledFlyout();
    }
    if (count > 0) {
        NotifyChanged(false);
        PushSnapshotToInternalTabs();
    }
    return count;
}

void TabManager::ApplySiteDarkMode(BrowserTab& tab) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    bool want_dark = false;
    if (!m_config.dark_mode_sites.empty()) {
        const std::string host = TabHostUtf8(tab);
        want_dark = !host.empty() && m_config.dark_mode_sites.contains(host);
    }
    if (want_dark) {
        static constexpr const wchar_t* kDarkCssJs =
            L"(() => {"
            L"  if (document.getElementById('bb-site-dark')) return;"
            L"  const s = document.createElement('style');"
            L"  s.id = 'bb-site-dark';"
            L"  s.textContent = 'html{filter:invert(0.92) hue-rotate(180deg)!important;background:#111!important;color-scheme:dark!important}"
            L"img,video,picture,canvas,svg,iframe,[style*=\"background-image\"]{filter:invert(1) hue-rotate(180deg)!important}';"
            L"  (document.head || document.documentElement).appendChild(s);"
            L"})();";
        tab.dark_css_injected = true;
        tab.webview->ExecuteScript(kDarkCssJs, nullptr);
    } else if (tab.dark_css_injected) {
        tab.dark_css_injected = false;
        static constexpr const wchar_t* kRemoveDarkJs =
            L"(() => { const el = document.getElementById('bb-site-dark'); if (el) el.remove(); })();";
        tab.webview->ExecuteScript(kRemoveDarkJs, nullptr);
    }
}

bool TabManager::IsActiveSiteDarkModeEnabled() const {
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = TabHostUtf8(*tab);
    return !host.empty() && m_config.dark_mode_sites.contains(host);
}

void TabManager::ToggleActiveSiteDarkMode() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return;
    const std::string host = TabHostUtf8(*tab);
    if (host.empty()) return;
    if (m_config.dark_mode_sites.contains(host)) {
        m_config.dark_mode_sites.erase(host);
    } else {
        m_config.dark_mode_sites.insert(host);
    }
    if (m_onConfigDirty) m_onConfigDirty();
    ApplySiteDarkMode(*tab);
}

void TabManager::ApplySiteCopyUnlock(BrowserTab& tab) {
    if (!tab.webview || tab.is_internal_page || tab.is_native_start) return;
    bool want_unlock = false;
    if (!m_config.copy_unlock_sites.empty()) {
        const std::string host = TabHostUtf8(tab);
        want_unlock = !host.empty() && m_config.copy_unlock_sites.contains(host);
    }
    if (want_unlock) {
        static constexpr const wchar_t* kCopyUnlockJs =
            L"(() => {"
            L"  window.__bbCopyUnlockOn = true;"
            L"  if (!document.getElementById('bb-copy-unlock')) {"
            L"    const s = document.createElement('style');"
            L"    s.id = 'bb-copy-unlock';"
            L"    s.textContent = '*{user-select:text!important;-webkit-user-select:text!important;-moz-user-select:text!important}';"
            L"    (document.head || document.documentElement).appendChild(s);"
            L"  }"
            L"  const clearInline = (el) => {"
            L"    if (!el) return;"
            L"    try { el.oncontextmenu = null; el.oncopy = null; el.oncut = null; el.onpaste = null; el.onselectstart = null; el.ondragstart = null; } catch {}"
            L"  };"
            L"  clearInline(document); clearInline(document.documentElement); clearInline(document.body);"
            L"  if (!window.__bbCopyUnlockBound) {"
            L"    window.__bbCopyUnlockBound = true;"
            L"    const evts = ['contextmenu','copy','cut','paste','selectstart','dragstart'];"
            L"    const stop = (e) => { if (!window.__bbCopyUnlockOn) return; if (e.type === 'paste' && e.clipboardData && e.clipboardData.files && e.clipboardData.files.length > 0) return; e.stopImmediatePropagation(); };"
            L"    for (const ev of evts) {"
            L"      window.addEventListener(ev, stop, true);"
            L"      document.addEventListener(ev, stop, true);"
            L"    }"
            L"    window.addEventListener('keydown', (e) => {"
            L"      if (!window.__bbCopyUnlockOn) return;"
            L"      if ((e.ctrlKey || e.metaKey) && !e.altKey) {"
            L"        const k = (e.key || '').toLowerCase();"
            L"        if (k === 'c' || k === 'v' || k === 'x' || k === 'a' || k === 'insert') e.stopImmediatePropagation();"
            L"      }"
            L"    }, true);"
            L"  }"
            L"})();";
        tab.copy_unlock_injected = true;
        tab.webview->ExecuteScript(kCopyUnlockJs, nullptr);
    } else if (tab.copy_unlock_injected) {
        tab.copy_unlock_injected = false;
        static constexpr const wchar_t* kRemoveUnlockJs =
            L"(() => { window.__bbCopyUnlockOn = false; const el = document.getElementById('bb-copy-unlock'); if (el) el.remove(); })();";
        tab.webview->ExecuteScript(kRemoveUnlockJs, nullptr);
    }
}

bool TabManager::IsActiveSiteCopyUnlockEnabled() const {
    const auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = TabHostUtf8(*tab);
    return !host.empty() && m_config.copy_unlock_sites.contains(host);
}

bool TabManager::ToggleActiveSiteCopyUnlock() {
    auto* tab = ActiveTab();
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = TabHostUtf8(*tab);
    if (host.empty()) return false;
    bool now_enabled = false;
    if (m_config.copy_unlock_sites.contains(host)) {
        m_config.copy_unlock_sites.erase(host);
    } else {
        m_config.copy_unlock_sites.insert(host);
        now_enabled = true;
    }
    if (m_onConfigDirty) m_onConfigDirty();
    ApplySiteCopyUnlock(*tab);
    return now_enabled;
}

void TabManager::ClearActiveSiteData(std::function<void(bool ok)> on_done) {
    auto* tab = ActiveTab();
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start) {
        if (on_done) on_done(false);
        return;
    }
    const std::string host = TabHostUtf8(*tab);
    if (host.empty()) {
        if (on_done) on_done(false);
        return;
    }
    const int tid = tab->id;
    const std::wstring target_uri = tab->url;
    auto finish_clear = [this, tid, host, on_done]() {
        if (BrowserTab* t = FindTabById(tid); t && t->webview && !t->is_internal_page && !t->is_native_start &&
            TabHostUtf8(*t) == host) {
            static constexpr const wchar_t* kClearStorageJs =
                L"(() => { try { localStorage.clear(); sessionStorage.clear(); if (window.caches) caches.keys().then(ks => ks.forEach(k => caches.delete(k))); } catch(e) {} })();";
            t->webview->ExecuteScript(kClearStorageJs, nullptr);
            t->webview->Reload();
        }
        if (on_done) on_done(true);
    };

    ComPtr<ICoreWebView2_2> wv2;
    if (SUCCEEDED(tab->webview.As(&wv2)) && wv2) {
        ComPtr<ICoreWebView2CookieManager> cm;
        if (SUCCEEDED(wv2->get_CookieManager(&cm)) && cm) {
            auto alive = m_alive;
            const HRESULT hr = cm->GetCookies(
                target_uri.c_str(),
                Callback<ICoreWebView2GetCookiesCompletedHandler>(
                    [alive, cm, finish_clear](HRESULT err, ICoreWebView2CookieList* list) -> HRESULT {
                        if (!alive->load(std::memory_order_acquire)) return S_OK;
                        if (SUCCEEDED(err) && list) {
                            UINT count = 0;
                            list->get_Count(&count);
                            for (UINT i = 0; i < count; ++i) {
                                ComPtr<ICoreWebView2Cookie> cookie;
                                if (SUCCEEDED(list->GetValueAtIndex(i, &cookie)) && cookie) {
                                    cm->DeleteCookie(cookie.Get());
                                }
                            }
                        }
                        finish_clear();
                        return S_OK;
                    }).Get());
            if (SUCCEEDED(hr)) return;
        }
    }
    finish_clear();
}

void TabManager::SetTabAutoRefresh(int index, int seconds) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    auto& tab = m_tabs[static_cast<size_t>(index)];
    tab->auto_refresh_sec = std::max(0, seconds);
    tab->next_refresh_ms = (tab->auto_refresh_sec > 0)
        ? (GetTickCount64() + static_cast<uint64_t>(tab->auto_refresh_sec) * 1000ULL)
        : 0;
}

bool TabManager::HasAutoRefreshTabs() const {
    for (const auto& tab : m_tabs) {
        if (tab && tab->auto_refresh_sec > 0) return true;
    }
    return false;
}

void TabManager::TickAutoRefresh() {
    const uint64_t now = GetTickCount64();
    for (auto& tab : m_tabs) {
        if (!tab || tab->auto_refresh_sec <= 0 || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) {
            continue;
        }
        if (tab->next_refresh_ms > 0 && now >= tab->next_refresh_ms) {
            tab->next_refresh_ms = now + static_cast<uint64_t>(tab->auto_refresh_sec) * 1000ULL;
            tab->webview->Reload();
        }
    }
}

bool TabManager::HasSplitView() const {
    return SplitTabIndex() >= 0;
}

int TabManager::SplitTabIndex() const {
    if (m_splitTabId == -1 || m_activeIndex < 0) return -1;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->id == m_splitTabId && i != m_activeIndex) return i;
    }
    return -1;
}

int TabManager::SplitDividerX() const {
    const int w = std::max<int>(1, m_viewport.right - m_viewport.left);
    return m_viewport.left + static_cast<int>(std::lround(static_cast<float>(w) * ClampSplitRatio(m_splitRatio)));
}

void TabManager::ToggleSplitViewWithTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    const int target_id = m_tabs[index]->id;
    if (m_splitTabId == target_id) {
        CloseSplitView();
        return;
    }
    if (index == m_activeIndex) {
        if (HasSplitView()) {
            CloseSplitView();
            return;
        }
        // Pick an adjacent web tab or create a live search tab (never a blank native Start Page) for the right split pane
        int picked = -1;
        if (m_tabs.size() > 1) {
            const int cand = (m_activeIndex + 1 < static_cast<int>(m_tabs.size())) ? (m_activeIndex + 1) : (m_activeIndex - 1);
            if (m_tabs[static_cast<size_t>(cand)] && !m_tabs[static_cast<size_t>(cand)]->is_native_start) {
                picked = cand;
            } else {
                for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
                    if (i != m_activeIndex && m_tabs[static_cast<size_t>(i)] && !m_tabs[static_cast<size_t>(i)]->is_native_start) {
                        picked = i;
                        break;
                    }
                }
            }
        }
        if (picked >= 0) {
            m_splitTabId = m_tabs[static_cast<size_t>(picked)]->id;
        } else {
            const std::wstring split_url = Utf8ToWide(ResolveSplitPaneUrl(m_config.search_engine, m_config.custom_search_url));
            const int new_idx = CreateTab(split_url, false, false);
            if (new_idx >= 0 && new_idx < static_cast<int>(m_tabs.size()) && m_tabs[static_cast<size_t>(new_idx)]) {
                m_splitTabId = m_tabs[static_cast<size_t>(new_idx)]->id;
            }
        }
    } else {
        m_splitTabId = target_id;
    }
    ActivateTab(m_activeIndex);
}

void TabManager::OpenLinkInSplitView(const std::wstring& url, bool is_private) {
    if (url.empty()) return;
    BrowserTab* cur = ActiveTab();
    if (!cur || cur->is_native_start) {
        CreateTab(url, true, is_private);
        return;
    }
    const int left_idx = m_activeIndex;
    const int left_id = cur->id;
    const int new_idx = CreateTab(url, false, is_private);
    if (new_idx >= 0 && new_idx < static_cast<int>(m_tabs.size()) && m_tabs[static_cast<size_t>(new_idx)]) {
        m_tabs[static_cast<size_t>(new_idx)]->parent_tab_id = left_id;
        m_splitTabId = m_tabs[static_cast<size_t>(new_idx)]->id;
        ActivateTab(left_idx);
    }
}

void TabManager::CloseSplitView() {
    if (m_splitTabId == -1) return;
    m_splitTabId = -1;
    ActivateTab(m_activeIndex);
}

void TabManager::SetSplitRatio(float ratio) {
    m_splitRatio = ClampSplitRatio(ratio);
    LayoutVisibleControllers();
    NotifyChanged(false);
}

void TabManager::SetTabGroup(int index, const std::wstring& name, uint32_t color_rgb) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->group_name = name;
    m_tabs[index]->group_color = color_rgb;
    m_collapsedGroups.erase(name);
    NotifyChanged(false);
}

void TabManager::ClearTabGroup(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
    m_tabs[index]->group_name.clear();
    m_tabs[index]->group_color = 0;
    NotifyChanged(false);
}

void TabManager::ToggleGroupCollapse(const std::wstring& group_name) {
    if (group_name.empty()) return;
    if (m_collapsedGroups.contains(group_name)) {
        m_collapsedGroups.erase(group_name);
    } else {
        m_collapsedGroups.insert(group_name);
    }
    NotifyChanged(false);
}

bool TabManager::IsGroupCollapsed(const std::wstring& group_name) const {
    return !group_name.empty() && m_collapsedGroups.contains(group_name);
}

void TabManager::RenameTabGroup(const std::wstring& old_name, const std::wstring& new_name) {
    if (old_name.empty() || new_name.empty() || old_name == new_name) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == old_name) {
            t->group_name = new_name;
            changed = true;
        }
    }
    if (m_collapsedGroups.erase(old_name) > 0) {
        m_collapsedGroups.insert(new_name);
    }
    if (changed) NotifyChanged(false);
}

void TabManager::SetTabGroupColor(const std::wstring& group_name, uint32_t color_rgb) {
    if (group_name.empty()) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == group_name) {
            t->group_color = color_rgb;
            changed = true;
        }
    }
    if (changed) NotifyChanged(false);
}

void TabManager::UngroupTabs(const std::wstring& group_name) {
    if (group_name.empty()) return;
    bool changed = false;
    for (auto& t : m_tabs) {
        if (t && t->group_name == group_name) {
            t->group_name.clear();
            t->group_color = 0;
            changed = true;
        }
    }
    m_collapsedGroups.erase(group_name);
    if (changed) NotifyChanged(false);
}

void TabManager::CloseTabGroup(const std::wstring& group_name) {
    if (group_name.empty()) return;
    m_collapsedGroups.erase(group_name);
    const int active_id = ActiveTab() ? ActiveTab()->id : -1;
    bool removed_any = false;
    bool had_fs = false;
    for (int i = static_cast<int>(m_tabs.size()) - 1; i >= 0; --i) {
        if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->group_name == group_name) {
            if (m_tabs[static_cast<size_t>(i)]->contains_fullscreen) had_fs = true;
            CloseTabEntryUnnotified(i);
            removed_any = true;
        }
    }
    if (!removed_any) return;
    if (had_fs && m_onFullscreenChanged) m_onFullscreenChanged(false);
    if (m_tabs.empty()) {
        m_activeIndex = -1;
        CreateTab(m_config.home_url, true, false);
        return;
    }
    int new_active = std::clamp(m_activeIndex, 0, static_cast<int>(m_tabs.size()) - 1);
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->id == active_id) {
            new_active = i;
            break;
        }
    }
    ActivateTab(new_active);
}



bool TabManager::IsTabProtectedFromSleep(const BrowserTab* tab) const {
    if (m_config.never_sleep_sites.empty() || !tab || tab->is_internal_page || tab->is_native_start) return false;
    if (!tab->cached_page_host.empty()) {
        return IsHostProtectedFromSleep(tab->cached_page_host, m_config.never_sleep_sites);
    }
    const std::string host = TabHostUtf8(*tab);
    return IsHostProtectedFromSleep(host, m_config.never_sleep_sites);
}

bool TabManager::IsActiveSiteProtected() const {
    return IsTabProtectedFromSleep(ActiveTab());
}

bool TabManager::ToggleSiteProtectedForTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return false;
    const auto& tab = m_tabs[static_cast<size_t>(index)];
    if (!tab || tab->is_internal_page || tab->is_native_start) return false;
    const std::string host = NormalizeProtectedHost(WideToUtf8(tab->url));
    if (host.empty()) return false;
    m_config.never_sleep_customized = true;
    bool now_protected = false;
    if (m_config.never_sleep_sites.contains(host)) {
        m_config.never_sleep_sites.erase(host);
        now_protected = false;
    } else {
        m_config.never_sleep_sites.insert(host);
        now_protected = true;
        if (tab->webview) {
            tab->low_mem_target = false;
            ComPtr<ICoreWebView2_19> wv19;
            if (SUCCEEDED(tab->webview.As(&wv19)) && wv19) {
                wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
            }
        }
    }
    if (m_onConfigDirty) m_onConfigDirty();
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    return now_protected;
}

bool TabManager::SleepTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return false;
    if (index == m_activeIndex) return false;
    auto& tab = m_tabs[static_cast<size_t>(index)];
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded ||
        (m_splitTabId != -1 && tab->id == m_splitTabId)) return false;
    // WebView2 TrySuspend() lowers memory target internally; avoid a redundant COM call.
    ComPtr<ICoreWebView2_3> wv3;
    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
        auto alive = m_alive;
        const int tid = tab->id;
        wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
            [this, alive, tid](HRESULT err, BOOL ok) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ok) {
                    if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t && t->id != m_splitTabId) {
                        t->is_suspended = true;
                        t->low_mem_target = true;
                        NotifyChanged(false);
                        PushSnapshotToInternalTabs();
                    }
                }
                return S_OK;
            }).Get());
        return true;
    }
    return false;
}


void TabManager::SyncAdShieldForTab(BrowserTab& tab) {
    const bool seen_any = m_config.seen_block_stories || m_config.seen_block_messages || m_config.seen_block_typing;
    const bool want = seen_any && !tab.is_internal_page && !tab.is_native_start && IsMetaSocialHost(tab.cached_page_host);
    ApplyAdShieldFilters(tab, want);
}

void TabManager::SyncMetaSeenBlockerToTabs() {
    const std::wstring js =
        L"(() => { window.__bbSeenCfg = {stories:" +
        std::wstring(m_config.seen_block_stories ? L"true" : L"false") +
        L",messages:" + std::wstring(m_config.seen_block_messages ? L"true" : L"false") +
        L",typing:" + std::wstring(m_config.seen_block_typing ? L"true" : L"false") +
        L"}; })();";
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) continue;
        SyncAdShieldForTab(*tab);
        if (IsMetaSocialHost(TabHostUtf8(*tab))) {
            tab->webview->ExecuteScript(js.c_str(), nullptr);
        }
    }
}

void TabManager::SyncYouTubeAdGuardToTabs() {
    const std::wstring js = m_config.youtube_ad_guard
        ? L"(() => { window.__bbYtAdGuard = true; if (window.__bbYtSync) window.__bbYtSync(); })();"
        : L"(() => { if (window.__bbYtDisable) window.__bbYtDisable(); else { window.__bbYtAdGuard = false; const el = document.getElementById('bb-yt-ad-guard'); if (el) el.remove(); } })();";
    for (auto& tab : m_tabs) {
        if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) continue;
        if (IsYouTubeHost(TabHostUtf8(*tab))) {
            tab->webview->ExecuteScript(js.c_str(), nullptr);
        }
    }
}

void TabManager::RecoverAfterNetworkChange() {
    if (!m_envReady) return;
    // Re-arm MV3 adblocker extension service workers that can stall after Wi-Fi / WLAN switches,
    // and re-sync native YouTube Ad Guard + HighQoS across open tabs.
    if (!m_extensionsWaking) {
        WakeEnabledExtensions([alive = m_alive](int) {
            if (!alive->load(std::memory_order_acquire)) return;
        });
    }
    SyncYouTubeAdGuardToTabs();
    if (m_config.boost_mode) {
        ApplyBackgroundEcoQoS(false);
    }
}

void TabManager::HandleBrowserProcessCrash() {
    ReleaseSharedEnvironment();
    m_env.Reset();
    m_envReady = false;
    m_envInitializing = false;
    m_browserPid = 0;
    CloseLinkPreviewModal();
    DestroyPooledFlyout();
    EvictStalePooledController(true);
    m_cachedSeenOkResp.Reset();
    m_profilePrefsApplied = false;
    for (auto& tab : m_tabs) {
        if (!tab) continue;
        tab->tokens = {};
        tab->ad_filter_attached = false;
        tab->find_events_wired = false;
        tab->helper_script_id.clear();
        tab->controller.Reset();
        tab->webview.Reset();
        if (!tab->is_native_start) {
            tab->is_discarded = true;
            tab->is_suspended = false;
        }
    }
    if (auto* act = ActiveTab(); act && !act->is_native_start) {
        act->is_discarded = false;
        EnsureEnvironmentInitialized();
    }
    NotifyChanged(true);
    PushSnapshotToInternalTabs();
}

std::unique_ptr<BrowserTab> TabManager::DetachTab(int index) {
    if (m_tabs.size() <= 1 || index < 0 || index >= static_cast<int>(m_tabs.size())) return nullptr;
    auto tab = std::move(m_tabs[static_cast<size_t>(index)]);
    if (!tab) return nullptr;
    const int old_id = tab->id;
    const bool was_fs = tab->contains_fullscreen;
    if (old_id == m_splitTabId) m_splitTabId = -1;
    ApplyAdShieldFilters(*tab, false);
    UnregisterTabTokens(*tab);
    if (tab->controller) {
        tab->controller->put_IsVisible(FALSE);
        tab->has_last_bounds = false;
        tab->last_visible = -1;
    }
    std::erase(m_mruTabIds, old_id);
    m_tabsById.erase(old_id);
    m_tabs.erase(m_tabs.begin() + index);
    if (m_onTabClosed) m_onTabClosed(old_id);
    if (was_fs && m_onFullscreenChanged) m_onFullscreenChanged(false);
    m_activeIndex = ComputeActiveIndexAfterClose(m_activeIndex, index, static_cast<int>(m_tabs.size()));
    if (m_activeIndex >= 0 && m_activeIndex < static_cast<int>(m_tabs.size())) {
        ActivateTab(m_activeIndex);
    }
    return tab;
}

int TabManager::AdoptTab(std::unique_ptr<BrowserTab> tab, int insert_index) {
    if (!tab) return -1;
    if (auto* prev = ActiveTab(); prev && prev->controller && prev->id != m_splitTabId) {
        prev->controller->put_IsVisible(FALSE);
        prev->last_visible = 0;
    }
    tab->id = m_nextTabId++;
    tab->parent_tab_id = -1;
    tab->last_active_ms = GetTickCount64();
    const int new_id = tab->id;
    ComPtr<ICoreWebView2Controller> live_ctrl = tab->controller;
    m_tabsById[new_id] = tab.get();
    int idx = static_cast<int>(m_tabs.size());
    if (insert_index >= 0 && insert_index <= static_cast<int>(m_tabs.size())) {
        m_tabs.insert(m_tabs.begin() + insert_index, std::move(tab));
        idx = insert_index;
    } else {
        m_tabs.push_back(std::move(tab));
    }
    m_activeIndex = idx;
    m_mruTabIds.push_back(new_id);
    if (live_ctrl) {
        live_ctrl->put_ParentWindow(m_hwnd);
        ConfigureAttachedController(new_id, live_ctrl.Get(), true);
        live_ctrl->put_IsVisible(TRUE);
        m_tabs[static_cast<size_t>(idx)]->last_visible = 1;
        LayoutVisibleControllers();
    } else if (!m_tabs[static_cast<size_t>(idx)]->is_native_start) {
        if (m_envReady) AttachWebViewToTab(new_id);
        else EnsureEnvironmentInitialized();
    }
    NotifyChanged(true);
    return new_id;
}

void TabManager::ApplyDecodedFavicon(int tab_id, uint32_t w, uint32_t h, std::vector<uint8_t>&& bgra) {
    BrowserTab* t = FindTabById(tab_id);
    if (!t || w == 0 || h == 0 || bgra.empty()) return;
    const std::string host = (!t->is_internal_page && !t->is_native_start)
        ? (!t->cached_page_host.empty() ? t->cached_page_host : ExtractHost(WideToUtf8(t->url)))
        : std::string{};
    if (!host.empty()) {
        std::vector<uint8_t> disk_copy = bgra;
        GlobalBgWorker().Enqueue([host, w, h, pixels = std::move(disk_copy)]() {
            SaveCachedFaviconPbgra(host, w, h, pixels);
        });
    }
    t->favicon.width = w;
    t->favicon.height = h;
    t->favicon.bgra = std::move(bgra);
    t->favicon.generation = ++m_faviconGen;
    NotifyChanged(false);
}

bool TabManager::HasProtectedOrAudibleLiveTab() const {
    for (const auto& t : m_tabs) {
        if (!t || t->is_suspended || t->is_discarded || !t->webview) continue;
        if (t->is_playing_audio || IsTabProtectedFromSleep(t.get())) return true;
    }
    return false;
}

std::vector<UiProcessEntry> TabManager::CollectProcessList() const {
    std::vector<UiProcessEntry> out;
    auto read_mb = [](DWORD pid) -> uint64_t {
        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) return 0;
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        uint64_t mb = 0;
        if (K32GetProcessMemoryInfo(hp, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            mb = static_cast<uint64_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
        }
        CloseHandle(hp);
        return mb;
    };
    {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        uint64_t host_mb = 0;
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            host_mb = static_cast<uint64_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
        }
        out.push_back({static_cast<uint32_t>(GetCurrentProcessId()), "BrowseBai Host", host_mb, false});
    }
    if (!m_env) return out;
    ComPtr<ICoreWebView2Environment8> env8;
    if (FAILED(m_env.As(&env8)) || !env8) return out;
    ComPtr<ICoreWebView2ProcessInfoCollection> infos;
    if (FAILED(env8->GetProcessInfos(&infos)) || !infos) return out;
    UINT32 count = 0;
    if (FAILED(infos->get_Count(&count))) return out;
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<ICoreWebView2ProcessInfo> info;
        if (FAILED(infos->GetValueAtIndex(i, &info)) || !info) continue;
        COREWEBVIEW2_PROCESS_KIND kind{};
        INT32 pid = 0;
        if (SUCCEEDED(info->get_Kind(&kind)) && SUCCEEDED(info->get_ProcessId(&pid)) && pid > 0) {
            const int kcode = static_cast<int>(kind);
            const bool can_kill = (kind != COREWEBVIEW2_PROCESS_KIND_BROWSER);
            out.push_back({
                static_cast<uint32_t>(pid),
                std::string(FormatProcessKindLabel(kcode)),
                read_mb(static_cast<DWORD>(pid)),
                can_kill
            });
        }
    }
    if (out.size() > 2) {
        std::stable_sort(out.begin() + 1, out.end(), [](const UiProcessEntry& a, const UiProcessEntry& b) {
            return a.ram_mb > b.ram_mb;
        });
    }
    return out;
}

bool TabManager::TerminateProcessByPid(uint32_t pid) {
    if (pid == 0 || pid == GetCurrentProcessId() || pid == m_browserPid) return false;
    bool is_owned = false;
    if (m_env) {
        ComPtr<ICoreWebView2Environment8> env8;
        ComPtr<ICoreWebView2ProcessInfoCollection> infos;
        if (SUCCEEDED(m_env.As(&env8)) && env8 && SUCCEEDED(env8->GetProcessInfos(&infos)) && infos) {
            UINT32 count = 0;
            if (SUCCEEDED(infos->get_Count(&count))) {
                for (UINT32 i = 0; i < count; ++i) {
                    ComPtr<ICoreWebView2ProcessInfo> info;
                    INT32 p = 0;
                    COREWEBVIEW2_PROCESS_KIND k{};
                    if (SUCCEEDED(infos->GetValueAtIndex(i, &info)) && info &&
                        SUCCEEDED(info->get_ProcessId(&p)) && SUCCEEDED(info->get_Kind(&k)) &&
                        static_cast<uint32_t>(p) == pid && k != COREWEBVIEW2_PROCESS_KIND_BROWSER) {
                        is_owned = true;
                        break;
                    }
                }
            }
        }
    }
    if (!is_owned) return false;
    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!hp) return false;
    const BOOL ok = TerminateProcess(hp, 1);
    CloseHandle(hp);
    return ok != FALSE;
}



std::vector<MruTabEntry> TabManager::BuildMruTabList() const {
    std::vector<MruTabEntry> out;
    std::vector<int> seen;
    auto push_idx = [&](int idx) {
        if (idx < 0 || idx >= static_cast<int>(m_tabs.size())) return;
        const auto& t = m_tabs[static_cast<size_t>(idx)];
        if (!t) return;
        if (std::find(seen.begin(), seen.end(), idx) != seen.end()) return;
        seen.push_back(idx);
        std::wstring host_w;
        if (!t->is_internal_page && !t->is_native_start) {
            const std::string h = !t->cached_page_host.empty() ? t->cached_page_host : ExtractHost(WideToUtf8(t->url));
            host_w = Utf8ToWide(h);
        }
        out.push_back({idx, t->title.empty() ? L"New Tab" : t->title, std::move(host_w), t->is_private, t->is_suspended});
    };
    if (m_activeIndex >= 0) push_idx(m_activeIndex);
    for (auto it = m_mruTabIds.rbegin(); it != m_mruTabIds.rend(); ++it) {
        for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
            if (m_tabs[static_cast<size_t>(i)] && m_tabs[static_cast<size_t>(i)]->id == *it) {
                push_idx(i);
                break;
            }
        }
    }
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) push_idx(i);
    return out;
}


bool TabManager::PreResumeTabById(int tab_id) {
    BrowserTab* t = FindTabById(tab_id);
    if (!t || !t->webview) return false;
    const bool is_active = (ActiveTab() == t) || (m_splitTabId != -1 && t->id == m_splitTabId);
    if (!ShouldHoverWakeTab(t->is_suspended, t->is_discarded, is_active, t->is_native_start)) {
        return false;
    }
    // WebView2 ignores put_MemoryUsageTargetLevel() while suspended; Resume() restores NORMAL automatically.
    ComPtr<ICoreWebView2_3> wv3;
    if (SUCCEEDED(t->webview.As(&wv3)) && wv3 && SUCCEEDED(wv3->Resume())) {
        t->is_suspended = false;
        t->low_mem_target = false;
        t->last_active_ms = GetTickCount64();
        NotifyChanged(false);
        return true;
    }
    return false;
}


bool TabManager::FindInActiveTab(const std::wstring& term, bool match_case) {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview || !m_env || tab->is_native_start) {
        if (m_onFindMatches) m_onFindMatches(0, 0);
        return false;
    }
    ComPtr<ICoreWebView2_28> wv28;
    ComPtr<ICoreWebView2Find> finder;
    if (FAILED(tab->webview.As(&wv28)) || !wv28 || FAILED(wv28->get_Find(&finder)) || !finder) {
        return false;
    }
    if (term.empty()) {
        finder->Stop();
        if (m_onFindMatches) m_onFindMatches(0, 0);
        return true;
    }

    auto alive = m_alive;
    const int tid = tab->id;
    auto push_counts = [this, alive, tid](ICoreWebView2Find* sender) {
        if (!alive->load(std::memory_order_acquire) || !sender || !m_onFindMatches) return;
        const BrowserTab* act = ActiveTab();
        if (!act || act->id != tid) return;
        INT32 active_idx = -1;
        INT32 total_cnt = 0;
        sender->get_ActiveMatchIndex(&active_idx);
        sender->get_MatchCount(&total_cnt);
        m_onFindMatches(active_idx, total_cnt);
    };

    if (!tab->find_events_wired) {
        tab->find_events_wired = true;
        finder->add_ActiveMatchIndexChanged(
            Callback<ICoreWebView2FindActiveMatchIndexChangedEventHandler>(
                [push_counts](ICoreWebView2Find* sender, IUnknown*) -> HRESULT {
                    push_counts(sender);
                    return S_OK;
                }).Get(), &tab->tokens.find_idx);
        finder->add_MatchCountChanged(
            Callback<ICoreWebView2FindMatchCountChangedEventHandler>(
                [push_counts](ICoreWebView2Find* sender, IUnknown*) -> HRESULT {
                    push_counts(sender);
                    return S_OK;
                }).Get(), &tab->tokens.find_cnt);
    }

    ComPtr<ICoreWebView2Environment15> env15;
    ComPtr<ICoreWebView2FindOptions> opts;
    if (FAILED(m_env.As(&env15)) || !env15 || FAILED(env15->CreateFindOptions(&opts)) || !opts) {
        return false;
    }
    opts->put_FindTerm(term.c_str());
    opts->put_IsCaseSensitive(match_case ? TRUE : FALSE);
    opts->put_ShouldHighlightAllMatches(TRUE);
    opts->put_SuppressDefaultFindDialog(TRUE);

    ComPtr<ICoreWebView2Find> finder_ref = finder;
    finder->Start(
        opts.Get(),
        Callback<ICoreWebView2FindStartCompletedHandler>(
            [push_counts, finder_ref](HRESULT hr) -> HRESULT {
                if (SUCCEEDED(hr)) {
                    push_counts(finder_ref.Get());
                }
                return S_OK;
            }).Get());
    return true;
}

void TabManager::FindNextInActiveTab() {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview) return;
    ComPtr<ICoreWebView2_28> wv28;
    ComPtr<ICoreWebView2Find> finder;
    if (SUCCEEDED(tab->webview.As(&wv28)) && wv28 && SUCCEEDED(wv28->get_Find(&finder)) && finder) {
        finder->FindNext();
    }
}

void TabManager::FindPrevInActiveTab() {
    BrowserTab* tab = ActiveTab();
    if (!tab || !tab->webview) return;
    ComPtr<ICoreWebView2_28> wv28;
    ComPtr<ICoreWebView2Find> finder;
    if (SUCCEEDED(tab->webview.As(&wv28)) && wv28 && SUCCEEDED(wv28->get_Find(&finder)) && finder) {
        finder->FindPrevious();
    }
}

void TabManager::StopFindInTabById(int tab_id) {
    BrowserTab* tab = (tab_id > 0) ? FindTabById(tab_id) : ActiveTab();
    if (!tab || !tab->webview) return;
    ComPtr<ICoreWebView2_28> wv28;
    ComPtr<ICoreWebView2Find> finder;
    if (SUCCEEDED(tab->webview.As(&wv28)) && wv28 && SUCCEEDED(wv28->get_Find(&finder)) && finder) {
        finder->Stop();
    }
}

void TabManager::StopFindInActiveTab() {
    StopFindInTabById(-1);
}

} // namespace browsebai
