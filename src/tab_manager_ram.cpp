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
    const uint64_t heavy_mb = ClampHeavyTabSleepMb(m_config.heavy_tab_sleep_mb);
    if (heavy_mb > 0 && m_tabs.size() > 1 && (!m_hwnd || !IsIconic(m_hwnd)) &&
        (m_lastHeavyRamScanMs == 0 || (now >= m_lastHeavyRamScanMs && (now - m_lastHeavyRamScanMs) >= 60000ULL))) {
        m_lastHeavyRamScanMs = now;
        RefreshTabRamAttributionAsync();
    }
    auto alive = m_alive;

    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || tab->is_native_start) continue;

        TabSuspendState st{};
        st.is_active = (i == m_activeIndex);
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

        // Stage 1: Soft Suspend via WebView2 TrySuspend() (normal idle OR fast 2-min heavy-tab auto-sleep)
        const bool due_suspend = ShouldSuspendTab(st, now, suspend_ms) ||
            ShouldFastSuspendHeavyTab(st, now, tab->ram_mb, heavy_mb, 120000ULL);
        if (!due_suspend || !tab->webview) continue;

        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
            const int tid = tab->id;
            wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [this, alive, tid](HRESULT err, BOOL is_successful) -> HRESULT {
                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                    if (SUCCEEDED(err) && is_successful) {
                        if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t) {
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
}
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
            c.is_active_or_split = (i == m_activeIndex);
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
    tab.low_mem_target = false;
    tab.ram_mb = 0;
    tab.renderer_pid = 0;
    tab.helper_script_id.clear();
    tab.favicon.bgra.clear();
    tab.favicon.bgra.shrink_to_fit();
    tab.favicon.width = 0;
    tab.favicon.height = 0;
    ++tab.favicon.generation;
    if (m_onTabDiscarded) m_onTabDiscarded(tab.id);
}

void TabManager::SoftSuspendBackgroundTabsNow() {
    auto alive = m_alive;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[static_cast<size_t>(i)];
        if (!tab || !tab->webview || i == m_activeIndex || tab->is_native_start || tab->is_internal_page) continue;
        if (tab->is_suspended || tab->is_discarded || tab->is_pinned || tab->is_playing_audio || IsTabProtectedFromSleep(tab.get())) continue;
        ComPtr<ICoreWebView2_3> wv3;
        if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
            const int tid = tab->id;
            wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
                [this, alive, tid](HRESULT err, BOOL ok) -> HRESULT {
                    if (!alive->load(std::memory_order_acquire)) return S_OK;
                    if (SUCCEEDED(err) && ok) {
                        if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t) {
                            t->is_suspended = true;
                            t->low_mem_target = true;
                            NotifyChanged(false);
                        }
                    }
                    return S_OK;
                }).Get());
        }
    }
}

size_t TabManager::DiscardAllBackgroundTabs() {
    size_t count = 0;
    for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i) {
        auto& tab = m_tabs[i];
        if (!tab || !tab->controller || tab->is_native_start) continue;
        if (i == m_activeIndex || tab->is_pinned || tab->is_playing_audio || IsTabProtectedFromSleep(tab.get())) continue;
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
    if (!tab || !tab->webview || tab->is_internal_page || tab->is_native_start || tab->is_suspended || tab->is_discarded) return false;
    // WebView2 TrySuspend() lowers memory target internally; avoid a redundant COM call.
    ComPtr<ICoreWebView2_3> wv3;
    if (SUCCEEDED(tab->webview.As(&wv3)) && wv3) {
        auto alive = m_alive;
        const int tid = tab->id;
        wv3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>(
            [this, alive, tid](HRESULT err, BOOL ok) -> HRESULT {
                if (!alive->load(std::memory_order_acquire)) return S_OK;
                if (SUCCEEDED(err) && ok) {
                    if (BrowserTab* t = FindTabById(tid); t && ActiveTab() != t) {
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


bool TabManager::DiscardTab(int index) {
    if (index < 0 || index >= static_cast<int>(m_tabs.size())) return false;
    if (index == m_activeIndex) return false;
    auto& tab = m_tabs[static_cast<size_t>(index)];
    if (!tab || !tab->controller || tab->is_native_start || tab->is_discarded) return false;
    DiscardTabController(*tab);
    NotifyChanged(false);
    PushSnapshotToInternalTabs();
    return true;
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
    DestroyPooledFlyout();
    EvictStalePooledController(true);
    m_cachedSeenOkResp.Reset();
    m_profilePrefsApplied = false;
    for (auto& tab : m_tabs) {
        if (!tab) continue;
        tab->tokens = {};
        tab->ad_filter_attached = false;
        tab->ad_filter_domain = 0;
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
    if (auto* prev = ActiveTab(); prev && prev->controller) {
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


void TabManager::ApplyTabRamResults(const std::vector<TabRamAttributionItem>& results) {
    for (auto& t : m_tabs) {
        if (t) { t->ram_mb = 0; t->renderer_pid = 0; }
    }
    for (const auto& r : results) {
        if (BrowserTab* t = FindTabById(r.tab_id); t && !t->is_discarded && !t->is_native_start) {
            t->ram_mb = r.ram_mb;
            t->renderer_pid = r.renderer_pid;
        }
    }
    PushSnapshotToInternalTabs(true);
}

void TabManager::RefreshTabRamAttributionAsync() {
    if (!m_env) return;
    ComPtr<ICoreWebView2Environment13> env13;
    if (FAILED(m_env.As(&env13)) || !env13) return;
    auto alive = m_alive;
    env13->GetProcessExtendedInfos(
        Callback<ICoreWebView2GetProcessExtendedInfosCompletedHandler>(
            [this, alive](HRESULT err, ICoreWebView2ProcessExtendedInfoCollection* col) -> HRESULT {
                if (!alive->load(std::memory_order_acquire) || FAILED(err) || !col) return S_OK;
                UINT32 cnt = 0;
                if (FAILED(col->get_Count(&cnt))) return S_OK;
                struct MatchedTabPid { int tab_id; uint32_t pid; };
                std::vector<MatchedTabPid> matches;
                matches.reserve(m_tabs.size());
                std::unordered_set<int> matched_ids;
                for (UINT32 i = 0; i < cnt; ++i) {
                    ComPtr<ICoreWebView2ProcessExtendedInfo> ext;
                    if (FAILED(col->GetValueAtIndex(i, &ext)) || !ext) continue;
                    ComPtr<ICoreWebView2ProcessInfo> pi;
                    if (FAILED(ext->get_ProcessInfo(&pi)) || !pi) continue;
                    COREWEBVIEW2_PROCESS_KIND kind{};
                    INT32 pid = 0;
                    if (FAILED(pi->get_Kind(&kind)) || FAILED(pi->get_ProcessId(&pid)) ||
                        kind != COREWEBVIEW2_PROCESS_KIND_RENDERER || pid <= 0) {
                        continue;
                    }
                    ComPtr<ICoreWebView2FrameInfoCollection> frames;
                    if (FAILED(ext->get_AssociatedFrameInfos(&frames)) || !frames) continue;
                    ComPtr<ICoreWebView2FrameInfoCollectionIterator> it;
                    if (FAILED(frames->GetIterator(&it)) || !it) continue;
                    BOOL has_cur = FALSE;
                    while (SUCCEEDED(it->get_HasCurrent(&has_cur)) && has_cur) {
                        ComPtr<ICoreWebView2FrameInfo> fi;
                        if (SUCCEEDED(it->GetCurrent(&fi)) && fi) {
                            LPWSTR src_raw = nullptr;
                            if (SUCCEEDED(fi->get_Source(&src_raw)) && src_raw) {
                                const std::wstring f_url(src_raw);
                                CoTaskMemFree(src_raw);
                                const std::string f_host = ExtractHost(WideToUtf8(f_url));
                                for (const auto& t : m_tabs) {
                                    if (!t || t->is_discarded || t->is_native_start || t->is_internal_page) continue;
                                    if (t->url == f_url || (!f_host.empty() && t->cached_page_host == f_host && !matched_ids.contains(t->id))) {
                                        matched_ids.insert(t->id);
                                        matches.push_back({t->id, static_cast<uint32_t>(pid)});
                                    }
                                }
                            }
                        }
                        BOOL moved = FALSE;
                        if (FAILED(it->MoveNext(&moved)) || !moved) break;
                    }
                }
                if (!m_onTabRamReady) return S_OK;
                auto cb = m_onTabRamReady;
                GlobalBgWorker().Enqueue([alive, matches = std::move(matches), cb = std::move(cb)]() {
                    if (!alive->load(std::memory_order_acquire)) return;
                    std::unordered_map<uint32_t, uint64_t> pid_mb;
                    pid_mb.reserve(matches.size());
                    for (const auto& m : matches) {
                        if (pid_mb.contains(m.pid)) continue;
                        uint64_t mb = 0;
                        HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, m.pid);
                        if (hp) {
                            PROCESS_MEMORY_COUNTERS_EX pmc{};
                            pmc.cb = sizeof(pmc);
                            if (K32GetProcessMemoryInfo(hp, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                                mb = static_cast<uint64_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
                            }
                            CloseHandle(hp);
                        }
                        pid_mb[m.pid] = mb;
                    }
                    std::vector<TabRamAttributionItem> out;
                    out.reserve(matches.size());
                    for (const auto& m : matches) {
                        out.push_back({m.tab_id, pid_mb[m.pid], m.pid});
                    }
                    if (alive->load(std::memory_order_acquire)) {
                        cb(std::move(out));
                    }
                });
                return S_OK;
            }).Get());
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



bool TabManager::PreResumeTabById(int tab_id) {
    BrowserTab* t = FindTabById(tab_id);
    if (!t || !t->webview) return false;
    const bool is_active = (ActiveTab() == t);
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
