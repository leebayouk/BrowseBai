#include "browser_window.hpp"
#include <algorithm>

namespace browsebai {

int BrowserWindow::TabDropStripExtentPx() const {
    const float s = m_renderer.Metrics().scale;
    if (m_config.vertical_tabs_enabled) {
        return std::max<int>(56, static_cast<int>(std::lround(m_sidebarAnimW)));
    }
    return static_cast<int>(std::lround((m_config.compact_mode ? 54.0f : 64.0f) * s));
}

bool BrowserWindow::AcceptDroppedTab(std::unique_ptr<BrowserTab> tab, POINT screen_pt) {
    if (!tab || !m_tabs || !m_hwnd) return false;
    POINT cpt = screen_pt;
    ScreenToClient(m_hwnd, &cpt);
    const auto rs = BuildRenderState();
    const int drop_idx = m_renderer.TabDropIndexForPoint(rs, static_cast<float>(cpt.x), static_cast<float>(cpt.y));
    if (m_tabs->AdoptTab(std::move(tab), drop_idx) < 0) return false;
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);
    LayoutControls();
    m_renderer.RebuildHitRegions(BuildRenderState());
    StartTabAnimTimer();
    InvalidateAllChrome();
    ShowToast(L"Merged tab into this window.");
    return true;
}

bool BrowserWindow::Create(HINSTANCE hInst, const std::wstring& startup_url, bool skip_auto_update,
            bool initial_private, std::unique_ptr<BrowserTab> adopted_tab,
            const POINT* spawn_screen_pt, const std::string& profile_name) {
    m_skipAutoUpdate = skip_auto_update;
    m_hInst = hInst;
    m_profileName = NormalizeProfileName(profile_name);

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
    const std::wstring wtitle = Utf8ToWide(FormatProfileWindowTitle(m_profileName));
    m_hwnd = CreateWindowExW(
        0, wc.lpszClassName, wtitle.c_str(),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        init_x, init_y, 1280, 820,
        nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;
    ApplyWindowTaskbarIdentity(m_hwnd);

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
    BrowserDropTarget::Callbacks drop_cb;
    drop_cb.on_drag_over = [this](POINT spt, bool ok) { HandleOleDragOver(spt, ok); };
    drop_cb.on_drag_leave = [this]() { HandleOleDragLeave(); };
    drop_cb.on_drop_url = [this](const std::wstring& u, POINT spt) { HandleDroppedUrl(u, spt); };
    drop_cb.on_drop_files = [this](const std::vector<std::wstring>& files, POINT spt) { HandleDroppedFiles(files, spt); };
    m_dropTarget.Attach(new BrowserDropTarget(std::move(drop_cb)));
    RegisterDragDrop(m_hwnd, m_dropTarget.Get());

    m_renderer.Initialize(m_hwnd, m_dpi);
    UpdateMonitorRefreshHz();
    m_sounds.SetEnabled(m_config.ui_sounds_enabled);
    m_sidebarAnimW = static_cast<float>(m_renderer.LeftChromeWidth(false, m_config.vertical_tabs_enabled, m_config.sidebar_collapsed, m_config.compact_mode));
    ApplyAccentColor();
    CreateChildControls();
    CreateTooltipControl();
    CreateHoverPreviewWindow();

    m_tabs = std::make_unique<TabManager>(m_hwnd, m_config, m_profileName);
    m_tabs->SetWebContextMenuHandler(
        [this](std::vector<DarkContextMenuItem> items, std::function<void(int)> on_sel, std::function<void()> on_dis) {
            POINT pt{};
            GetCursorPos(&pt);
            const float sc = m_renderer.Metrics().scale;
            const uint32_t acc = ActiveAccentRgb();
            m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), std::move(on_sel), std::move(on_dis));
        });
    m_tabs->SetFindMatchesHandler([this](int active_idx, int match_count) {
        m_findBar.UpdateMatches(active_idx, match_count);
    });
    m_tabs->SetTranslateReadyHandler([alive = m_alive, hwnd = m_hwnd](int tab_id, int req_id, std::string&& translated, bool ok) {
        if (!alive->load(std::memory_order_acquire)) return;
        PostOwnedMessage(hwnd, WM_APP_TRANSLATE_RESULT,
                         std::make_unique<TranslateResultPayload>(TranslateResultPayload{tab_id, req_id, std::move(translated), ok}), alive);
    });
    m_tabs->SetDownloadEventHandler([this, alive = m_alive](int dl_id, DownloadStatus status, const std::wstring& filename) {
        if (!alive->load(std::memory_order_acquire)) return;
        HandleDownloadEvent(dl_id, status, filename);
    });
    m_tabs->SetTabDiscardedHandler([this, alive = m_alive](int tab_id) {
        if (!alive->load(std::memory_order_acquire)) return;
        m_renderer.EvictTabFavicon(tab_id);
    });
    m_tabs->SetTabRamReadyHandler([alive = m_alive, hwnd = m_hwnd](std::vector<TabManager::TabRamAttributionItem>&& items) {
        if (!alive->load(std::memory_order_acquire)) return;
        PostOwnedMessage(hwnd, WM_APP_TAB_RAM_READY,
                         std::make_unique<std::vector<TabManager::TabRamAttributionItem>>(std::move(items)), alive);
    });
    m_tabs->Initialize(
        [this](bool sync_url) {
            const bool perm_now = (m_tabs->ActivePermissionPrompt() != nullptr);
            const bool aud_now = m_tabs->HasAnyAudibleTab();
            const size_t tab_n = m_tabs->Tabs().size();
            const bool zoom_now = ShowZoomPill();
            const bool native_start_now = m_tabs->IsActiveTabNativeStart();
            const bool fwd_now = (m_tabs->ActiveTab() && m_tabs->ActiveTab()->can_go_forward);
            const bool bm_now = EffectiveBookmarksBarVisible();
            const bool dl_now = ShouldShowDownloadsButton();
            const bool tabs_dropped = (tab_n < m_lastTabCount);
            if (perm_now != m_lastPermBannerVisible ||
                aud_now != m_lastAudibleVisible || tab_n != m_lastTabCount ||
                zoom_now != m_lastShowZoomPill ||
                native_start_now != m_lastNativeStartVisible ||
                fwd_now != m_lastCanGoForward ||
                bm_now != m_lastBookmarksBarVisible ||
                dl_now != m_lastDownloadsBtnVisible) {
                m_lastPermBannerVisible = perm_now;
                m_lastAudibleVisible = aud_now;
                m_lastTabCount = tab_n;
                m_lastShowZoomPill = zoom_now;
                m_lastNativeStartVisible = native_start_now;
                m_lastCanGoForward = fwd_now;
                m_lastBookmarksBarVisible = bm_now;
                m_lastDownloadsBtnVisible = dl_now;
                LayoutControls();
                StartTabAnimTimer();
                if (tabs_dropped && m_hwnd && !m_isMinimized) {
                    SetTimer(m_hwnd, kRamBurstTimerId, 1500, nullptr);
                }
            } else {
                m_renderer.MarkHitsDirty();
            }
            UpdateLoadingTimer();
            SyncTaskbarDownloadProgress();
            const int cur_tid = (m_tabs->ActiveTab()) ? m_tabs->ActiveTab()->id : -1;
            if (m_findBar.IsVisible() && cur_tid != m_lastFindTabId) {
                CloseFindBar();
            }
            if (sync_url) SyncUrlBarFromActiveTab();
            if (m_tabs->IsActiveTabNativeStart() && !m_config.start_wallpaper_path.empty() &&
                m_renderer.NeedsStartWallpaperDecode(m_config.start_wallpaper_path)) {
                StartWallpaperDecodeAsync();
            }
            InvalidateAllChrome();
        },
        [this](bool is_fs) {
            SetFullscreenMode(is_fs);
        },
        [this](UINT vk, bool ctrl, bool shift) -> bool {
            return HandleAccelerator(vk, ctrl, shift);
        },
        [this](const std::string& action, const std::string& value) {
            PostOwnedMessage(m_hwnd, WM_APP_INTERNAL_ACTION, std::make_unique<PendingInternalAction>(PendingInternalAction{action, value}));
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
            PostOwnedMessage(hwnd, WM_APP_FAVICON_READY, std::make_unique<DecodedTabFaviconPayload>(DecodedTabFaviconPayload{tab_id, w, h, std::move(bgra)}), alive);
        });

    ShowWindow(m_hwnd, spawn_screen_pt ? SW_SHOWNORMAL : SW_SHOWMAXIMIZED);
    LayoutControls();
    UpdateWindow(m_hwnd);
    if (m_tabs && m_tabs->IsActiveTabNativeStart()) {
        FocusNewTabSearch();
    }

    GlobalBgWorker().Enqueue([]() {
        SyncNativeMessagingHostsToEdge();
    });
    StartPrewarmSoundsAsync();
    StartWallpaperDecodeAsync();
    RebuildPinnedExtensionBadges();
    RebuildQuickLinkIcons();
    RebuildBookmarkIcons();
    m_updateErrorText = ConsumeLastUpdateErrorLog();
    if (!m_updateErrorText.empty()) {
        m_bannerNotice = L"Previous update failed: " + m_updateErrorText;
    }
    if (!m_skipAutoUpdate) StartUpdateCheckAsync(false);

    RefreshCachedRamMbAsync();
    SetHostEcoQoS(false);
    StartNetworkChangeMonitor();
    SetTimer(m_hwnd, kSuspendTimerId, 30000, nullptr);
    SyncRamPollTimer();
    return true;
}

bool BrowserWindow::HasUpdateBanner() const {
    return !m_isFullscreen && (m_updateInProgress || (m_lastUpdate.update_available && !m_updateBannerDismissed));
}

bool BrowserWindow::HasPermissionBanner() const {
    return !m_isFullscreen && m_tabs && (m_tabs->ActivePermissionPrompt() != nullptr);
}

double BrowserWindow::QueryNowSec() {
    static LARGE_INTEGER s_freq{};
    if (s_freq.QuadPart == 0) QueryPerformanceFrequency(&s_freq);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (s_freq.QuadPart > 0) ? (static_cast<double>(now.QuadPart) / static_cast<double>(s_freq.QuadPart)) : 0.0;
}

void BrowserWindow::UpdateMonitorRefreshHz() {
    int hz = 60;
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof(ti);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) &&
        ti.rateCompose.uiDenominator > 0 && ti.rateCompose.uiNumerator > 0) {
        const int dwm_hz = static_cast<int>(std::lround(
            static_cast<double>(ti.rateCompose.uiNumerator) / static_cast<double>(ti.rateCompose.uiDenominator)));
        if (dwm_hz >= 30 && dwm_hz <= 360) hz = dwm_hz;
    }
    m_monitorHz = hz;
}

void BrowserWindow::SyncAnimTimerPrecision() {
    const bool need = !m_isMinimized && (m_tabAnimActive || m_loadTimerActive || m_isDraggingTab || m_isDraggingQuickLink);
    if (need == m_dragTimerPrecisionActive) return;
    if (need) timeBeginPeriod(1);
    else timeEndPeriod(1);
    m_dragTimerPrecisionActive = need;
}

void BrowserWindow::SetDragTimerPrecision(bool enable) {
    if (enable) {
        if (!m_dragTimerPrecisionActive) {
            timeBeginPeriod(1);
            m_dragTimerPrecisionActive = true;
        }
    } else {
        SyncAnimTimerPrecision();
    }
}

void BrowserWindow::StartTabAnimTimer(UINT interval_ms) {
    if (!m_isMinimized && m_hwnd) {
        const bool drag_hi = (interval_ms > 0 && interval_ms <= 10) || m_isDraggingTab || m_isDraggingQuickLink;
        const UINT eff_ms = (interval_ms == 0 || interval_ms == 16)
            ? static_cast<UINT>(ComputeAnimTimerIntervalMs(m_monitorHz, drag_hi))
            : std::max<UINT>(10u, interval_ms);
        if (!m_tabAnimActive || m_tabAnimIntervalMs != eff_ms) {
            if (!m_tabAnimActive) m_lastTabAnimSec = QueryNowSec();
            SetTimer(m_hwnd, kTabAnimTimerId, eff_ms, nullptr);
            m_tabAnimActive = true;
            m_tabAnimIntervalMs = eff_ms;
            SyncAnimTimerPrecision();
        }
    }
}

void BrowserWindow::StartUpdateDownloadAsync() {
    if (m_updateInProgress || !m_lastUpdate.update_available) return;
    m_config.last_update_attempt_tag = m_lastUpdate.latest_tag;
    ScheduleConfigSave();
    FlushConfigSave(false);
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
    const bool stage_only = m_config.apply_update_on_exit;
    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, info, stage_only]() {
        if (!alive->load(std::memory_order_acquire)) return;
        std::wstring status;
        DownloadAndApplyUpdate(info, status, [alive, hwnd](const UpdateProgressInfo& p) {
            if (!alive->load(std::memory_order_acquire)) return;
            PostOwnedMessage(hwnd, WM_APP_UPDATE_PROGRESS, std::make_unique<UpdateProgressInfo>(p), alive);
        }, stage_only);
    });
}

bool BrowserWindow::HasExtensionPromptBar() const {
    return !m_isFullscreen && !m_detectedExtensions.empty();
}

int BrowserWindow::MeasureEditTextHeight() const {
    const int fallback = static_cast<int>(std::lround(19.0f * m_renderer.Metrics().scale));
    if (!m_hwnd || !m_editFont) return fallback;
    HDC dc = GetDC(m_hwnd);
    if (!dc) return fallback;
    HGDIOBJ old_f = SelectObject(dc, m_editFont.Get());
    TEXTMETRICW tm{};
    const BOOL ok = GetTextMetricsW(dc, &tm);
    SelectObject(dc, old_f);
    ReleaseDC(m_hwnd, dc);
    return ok ? std::max<int>(14, static_cast<int>(tm.tmHeight) + 2) : fallback;
}

HWND BrowserWindow::ActiveSearchEdit() const {
    const HWND f = GetFocus();
    if (f && f == m_urlEdit) return m_urlEdit;
    if (f && f == m_startSearchEdit) return m_startSearchEdit;
    return nullptr;
}

void BrowserWindow::FocusUrlEdit() {
    if (m_isFullscreen || !m_urlEdit) return;
    if (!IsWindowVisible(m_urlEdit)) ShowWindow(m_urlEdit, SW_SHOW);
    SetFocus(m_urlEdit);
    SendMessageW(m_urlEdit, EM_SETSEL, 0, -1);
    InvalidateAllChrome();
}

void BrowserWindow::FocusStartSearchEdit() {
    if (m_isFullscreen || !m_startSearchEdit || !m_tabs ||
        !m_tabs->IsActiveTabNativeStart()) {
        FocusUrlEdit();
        return;
    }
    if (!m_hasLastStartSearchRect) {
        LayoutControls();
    }
    if (!IsWindowVisible(m_startSearchEdit)) ShowWindow(m_startSearchEdit, SW_SHOW);
    SetFocus(m_startSearchEdit);
    SendMessageW(m_startSearchEdit, EM_SETSEL, 0, -1);
    InvalidateAllChrome();
}

void BrowserWindow::OpenFindBar() {
    if (m_isFullscreen || !m_tabs) return;
    const BrowserTab* tab = m_tabs->ActiveTab();
    if (!tab || tab->is_native_start || !tab->webview) return;
    RECT crc{};
    GetClientRect(m_hwnd, &crc);
    POINT org{0, 0};
    ClientToScreen(m_hwnd, &org);
    HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT wrc{0, 0, 1920, 1040};
    if (GetMonitorInfoW(mon, &mi)) wrc = mi.rcWork;
    const float sc = m_renderer.Metrics().scale;
    const int top_h = m_renderer.TopChromeTotalHeight(false, EffectiveBookmarksBarVisible(), HasUpdateBanner(),
                                                      HasPermissionBanner(), HasExtensionPromptBar(),
                                                      m_config.vertical_tabs_enabled, m_config.compact_mode);
    const auto fr = ComputeFindBarRect(crc.right - crc.left, top_h, org.x, org.y,
                                       wrc.left, wrc.top, wrc.right, wrc.bottom, sc);
    m_lastFindTabId = tab->id;
    FindBarPopup::Callbacks cb;
    cb.on_query = [this](const std::wstring& term, bool match_case) {
        if (m_tabs) m_tabs->FindInActiveTab(term, match_case);
    };
    cb.on_next = [this]() {
        if (m_tabs) m_tabs->FindNextInActiveTab();
    };
    cb.on_prev = [this]() {
        if (m_tabs) m_tabs->FindPrevInActiveTab();
    };
    cb.on_close = [this]() {
        const int stop_tid = m_lastFindTabId;
        m_lastFindTabId = -1;
        if (m_tabs) m_tabs->StopFindInTabById(stop_tid);
    };
    m_findBar.Show(m_hInst, m_hwnd, fr.left, fr.top, fr.width, fr.height,
                   sc, ActiveAccentRgb(), std::move(cb));
}

void BrowserWindow::CloseFindBar() {
    const int stop_tid = m_lastFindTabId;
    if (m_findBar.IsVisible()) {
        m_findBar.Hide(true);
    } else if (stop_tid > 0 && m_tabs) {
        m_tabs->StopFindInTabById(stop_tid);
    }
    m_lastFindTabId = -1;
}

void BrowserWindow::RepositionFindBar() {
    if (!m_findBar.IsVisible() || m_isFullscreen || m_isMinimized) return;
    RECT crc{};
    GetClientRect(m_hwnd, &crc);
    POINT org{0, 0};
    ClientToScreen(m_hwnd, &org);
    HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT wrc{0, 0, 1920, 1040};
    if (GetMonitorInfoW(mon, &mi)) wrc = mi.rcWork;
    const float sc = m_renderer.Metrics().scale;
    const int top_h = m_renderer.TopChromeTotalHeight(false, EffectiveBookmarksBarVisible(), HasUpdateBanner(),
                                                      HasPermissionBanner(), HasExtensionPromptBar(),
                                                      m_config.vertical_tabs_enabled, m_config.compact_mode);
    const auto fr = ComputeFindBarRect(crc.right - crc.left, top_h, org.x, org.y,
                                       wrc.left, wrc.top, wrc.right, wrc.bottom, sc);
    m_findBar.Reposition(fr.left, fr.top, fr.width, fr.height, sc);
}

void BrowserWindow::FocusNewTabSearch() {
    if (m_isFullscreen) return;
    const bool is_start = (m_tabs && m_tabs->IsActiveTabNativeStart());
    if (ShouldFocusStartSearchOnNewTab(is_start, m_isFullscreen) && m_startSearchEdit) {
        m_suppressAutoChange = true;
        SetWindowTextW(m_startSearchEdit, L"");
        m_suppressAutoChange = false;
        LayoutControls();
        FocusStartSearchEdit();
    } else {
        FocusUrlEdit();
    }
}

void BrowserWindow::SyncUrlEditVisibility() {
    if (!m_urlEdit || m_isFullscreen) return;
    const bool focused = (GetFocus() == m_urlEdit) || m_urlCtxMenuOpen;
    const bool want_show = focused;
    if (want_show && !IsWindowVisible(m_urlEdit)) {
        ShowWindow(m_urlEdit, SW_SHOW);
    } else if (!want_show && IsWindowVisible(m_urlEdit)) {
        ShowWindow(m_urlEdit, SW_HIDE);
    }
}

void BrowserWindow::SyncStartSearchEditVisibility() {
    if (!m_startSearchEdit) return;
    const bool on_start = (!m_isFullscreen && !m_isMinimized && m_tabs &&
                           m_tabs->IsActiveTabNativeStart());
    if (!on_start) {
        if (GetFocus() == m_startSearchEdit && m_hwnd) {
            SetFocus(m_hwnd);
        }
        if (GetWindowTextLengthW(m_startSearchEdit) > 0) {
            m_suppressAutoChange = true;
            SetWindowTextW(m_startSearchEdit, L"");
            m_suppressAutoChange = false;
        }
        if (IsWindowVisible(m_startSearchEdit)) {
            ShowWindow(m_startSearchEdit, SW_HIDE);
        }
        return;
    }
    const bool focused = (GetFocus() == m_startSearchEdit);
    const bool has_text = (GetWindowTextLengthW(m_startSearchEdit) > 0);
    const bool want_show = focused || has_text;
    if (want_show && !IsWindowVisible(m_startSearchEdit)) {
        ShowWindow(m_startSearchEdit, SW_SHOW);
    } else if (!want_show && IsWindowVisible(m_startSearchEdit)) {
        ShowWindow(m_startSearchEdit, SW_HIDE);
    }
}

bool BrowserWindow::ShowZoomPill() const {
    return m_tabs && ShouldShowZoomPill(m_tabs->ActiveZoomFactor(), ActiveTabBaselineZoom());
}

ChromeRenderState BrowserWindow::BuildRenderState() const {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    ChromeRenderState st;
    st.width = std::max<int>(320, rc.right - rc.left);
    st.height = std::max<int>(200, rc.bottom - rc.top);
    st.is_fullscreen = m_isFullscreen;
    st.show_bookmarks_bar = EffectiveBookmarksBarVisible();
    st.bookmarks = &ActiveBookmarks();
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
    st.start_search_focused = (m_startSearchEdit && GetFocus() == m_startSearchEdit);
    st.start_search_has_text = (m_startSearchEdit && GetWindowTextLengthW(m_startSearchEdit) > 0);
    st.active_zoom = m_tabs ? m_tabs->ActiveZoomFactor() : 1.0;
    st.tab_scroll_x = m_tabScrollX;
    st.is_dragging_tab = m_isDraggingTab;
    st.drag_tab_index = m_dragTabIndex;
    st.drag_tab_x = m_isDraggingTab ? (m_dragPointerX - m_dragGrabOffsetX) : -1.0f;
    st.drag_tab_y = m_isDraggingTab ? (m_dragPointerY - m_dragGrabOffsetY) : -1.0f;
    const float tab_strip_bot_st = (m_config.compact_mode ? 26.0f : 34.0f) * m_renderer.Metrics().scale;
    st.is_dragging_ql = m_isDraggingQuickLink;
    st.drag_ql_index = m_dragQuickLinkIndex;
    st.drag_ql_x = m_isDraggingQuickLink ? (m_dragQlPointerX - m_dragQlGrabOffsetX) : -1.0f;
    st.drag_ql_y = m_isDraggingQuickLink ? (m_dragQlPointerY - m_dragQlGrabOffsetY) : -1.0f;
    st.show_detach_cue = m_isDraggingTab && m_tabs &&
        ShouldShowDetachCue(m_dragPointerY, tab_strip_bot_st, m_renderer.Metrics().scale,
                            static_cast<int>(m_tabs->Tabs().size()), m_config.vertical_tabs_enabled);
    st.vert_tab_scroll_y = m_vertTabScrollY;
    st.nav_progress = m_navAnim.progress;
    st.nav_progress_alpha = m_navAnim.alpha;
    st.nav_progress_shimmer = m_navAnim.shimmer;
    st.load_spin_deg = m_loadSpinDeg;
    st.active_ext_popup_id = m_tabs ? m_tabs->ActiveExtensionPopupId() : std::wstring_view{};
    st.app_menu_open = m_appMenu.IsVisible();
    if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
        if (m_cachedSecUrlW != tab->url) {
            m_cachedSecUrlW = tab->url;
            m_cachedSecKind = ClassifyUrlSecurity(WideToUtf8(tab->url));
        }
        st.url_security = m_cachedSecKind;
    }
    st.shield_enabled = !m_tabs || (m_config.seen_block_stories || m_config.seen_block_messages || m_config.seen_block_typing);
    if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && !tab->is_internal_page && !tab->is_native_start) {
        st.active_site_meta_shield = st.shield_enabled && IsMetaSocialHost(tab->cached_page_host);
    }
    if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && !tab->is_internal_page && !tab->is_native_start) {
        if (m_cachedPermUrlW != tab->url || m_cachedPermCount != m_config.site_permissions.size()) {
            m_cachedPermUrlW = tab->url;
            m_cachedPermCount = m_config.site_permissions.size();
            m_cachedSiteHasPerms = HasSavedPermissionsForHost(TabHostUtf8(*tab), m_config.site_permissions);
        }
        st.active_site_has_permissions = m_cachedSiteHasPerms;
    }
    st.show_native_start = (m_tabs && m_tabs->IsActiveTabNativeStart());
    st.total_ram_mb = m_cachedRamMb;
    st.ram_trim_flash = m_ramTrimFlash;
    st.boost_mode = m_config.boost_mode;
    st.active_profile_name = m_profileName;
    st.chrome_theme = m_config.chrome_theme;
    st.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
    st.sidebar_collapsed = m_config.sidebar_collapsed;
    st.compact_mode = m_config.compact_mode;
    st.minimal_url_bar = m_config.minimal_url_bar;
    st.show_forward_btn = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->can_go_forward);
    st.show_home_btn = m_config.show_home_button;
    st.show_downloads_btn = ShouldShowDownloadsButton();
    st.sidebar_width_override = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround(m_sidebarAnimW)) : -1;
    st.vert_tab_filter = m_vertTabFilter;
    st.vert_filter_focused = (m_vertFilterEdit && GetFocus() == m_vertFilterEdit);
    st.start_bg_preset = m_config.start_bg_preset;
    st.start_card_style = m_config.start_card_style;
    st.chrome_corner_style = m_config.chrome_corner_style;
    st.start_header_style = m_config.start_header_style;
    st.show_start_clock = m_config.show_start_clock;
    st.show_start_quick_links = m_config.show_start_quick_links;
    st.start_wallpaper_path = m_config.start_wallpaper_path;
    st.start_grid_cols = NormalizeStartGridCols(m_config.start_grid_cols);
    st.start_wallpaper_dim = m_config.start_wallpaper_dim;
    if (m_cachedSearchEngineId != m_config.search_engine) {
        m_cachedSearchEngineId = m_config.search_engine;
        m_cachedSearchEngineNameW = Utf8ToWide(std::string(GetSearchEngineName(m_cachedSearchEngineId)));
    }
    st.search_engine_name = m_cachedSearchEngineNameW;
    st.quick_links = &m_config.quick_links;
    st.quick_link_icons = &m_quickLinkIcons;
    st.bookmark_icons = &m_bookmarkIcons;
    st.hover_url = m_hoverPreviewUrl;
    st.hover = m_hover;
    st.pressed_kind = m_pressedKind;
    st.pressed_index = m_pressedIndex;
    st.active_url_text = (m_tabs && m_tabs->ActiveTab() && !m_tabs->ActiveTab()->is_native_start) ? std::wstring_view(m_tabs->ActiveTab()->url) : std::wstring_view{};
    st.tabs = m_tabs.get();
    st.detected_extensions = &m_detectedExtensions;
    return st;
}

void BrowserWindow::ToggleVerticalTabs() {
    m_config.vertical_tabs_enabled = !m_config.vertical_tabs_enabled;
    if (!m_config.vertical_tabs_enabled) ClearVertTabFilter();
    m_sounds.Play(UiSoundKind::Click);
    ScheduleConfigSave();
    StartTabAnimTimer();
    LayoutControls();
    InvalidateAllChrome();
    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
}

void BrowserWindow::ToggleSidebarCollapsed() {
    m_config.sidebar_collapsed = !m_config.sidebar_collapsed;
    if (m_config.sidebar_collapsed) ClearVertTabFilter();
    m_sounds.Play(UiSoundKind::Click);
    ScheduleConfigSave();
    StartTabAnimTimer();
    LayoutControls();
    InvalidateAllChrome();
}

void BrowserWindow::ClearVertTabFilter() {
    m_vertTabFilter.clear();
    if (m_vertFilterEdit) SetWindowTextW(m_vertFilterEdit, L"");
}

void BrowserWindow::ActivateFirstFilteredTab() {
    if (!m_tabs) return;
    for (int i = 0; i < static_cast<int>(m_tabs->Tabs().size()); ++i) {
        const auto& tab = m_tabs->Tabs()[static_cast<size_t>(i)];
        if (tab && MatchesTabFilterW(tab->title, tab->url, m_vertTabFilter)) {
            m_tabs->ActivateTab(i);
            SetFocus(m_hwnd);
            return;
        }
    }
}

void BrowserWindow::ShowToast(const std::wstring& message) {
    if (!m_hwnd || message.empty()) return;
    const float s = m_renderer.Metrics().scale;
    const int bot_h = 0;
    const uint32_t acc_rgb = ActiveAccentRgb();
    m_toast.Show(m_hInst, m_hwnd, s, acc_rgb, message, bot_h + static_cast<int>(std::lround(16.0f * s)));
}

std::string BrowserWindow::ActiveAccentId() const {
    return ResolveProfileAccentId(m_profileName, m_config.accent_color, m_config.profile_accents);
}

uint32_t BrowserWindow::ActiveAccentRgb() const {
    return GetAccentPalette(ActiveAccentId()).rgb;
}

std::vector<BookmarkItem>& BrowserWindow::ActiveBookmarks() {
    return m_tabs ? m_tabs->ActiveBookmarks() : m_config.bookmarks;
}

const std::vector<BookmarkItem>& BrowserWindow::ActiveBookmarks() const {
    return m_tabs ? m_tabs->ActiveBookmarks() : m_config.bookmarks;
}

void BrowserWindow::FocusTabByIndex(int tab_index) {
    if (m_hwnd) {
        if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
        SetForegroundWindow(m_hwnd);
    }
    if (m_tabs && tab_index >= 0 && tab_index < static_cast<int>(m_tabs->Tabs().size())) {
        m_tabs->ActivateTab(tab_index);
    }
}

void BrowserWindow::SaveActiveBookmarks() {
    ++m_config.bookmarks_gen;
    m_autoPoolDirty = true;
    if (!m_profileName.empty() && m_tabs) {
        m_tabs->SaveProfileDataAsync();
    } else {
        ScheduleConfigSave();
    }
}

std::vector<HistoryItem>& BrowserWindow::ActiveHistory() {
    return m_tabs ? m_tabs->ActiveHistory() : m_config.history;
}

const std::vector<HistoryItem>& BrowserWindow::ActiveHistory() const {
    return m_tabs ? m_tabs->ActiveHistory() : m_config.history;
}

std::wstring& BrowserWindow::ActiveDownloadDir() {
    return m_tabs ? m_tabs->ActiveDownloadDir() : m_config.custom_download_dir;
}

const std::wstring& BrowserWindow::ActiveDownloadDir() const {
    return m_tabs ? m_tabs->ActiveDownloadDir() : m_config.custom_download_dir;
}

void BrowserWindow::SaveActiveProfileData() {
    if (!m_profileName.empty() && m_tabs) {
        m_tabs->SaveProfileDataAsync();
    } else {
        ScheduleConfigSave();
    }
}

ExtensionLaunchInfo BrowserWindow::GetCachedExtensionLaunchInfo(const std::wstring& ext_id, const std::wstring& ext_name) {
    if (auto it = m_extLaunchCache.find(ext_id); it != m_extLaunchCache.end()) {
        return it->second;
    }
    auto info = FindExtensionLaunchInfo(ext_id, ext_name);
    m_extLaunchCache[ext_id] = info;
    return info;
}

void BrowserWindow::SyncTaskbarDownloadProgress() {
    if (!m_hwnd || !m_tabs) return;
    uint64_t rec = 0, tot = 0;
    bool has_in_prog = false, has_paused = false;
    for (const auto& d : m_tabs->Downloads()) {
        if (!d) continue;
        if (d->status == DownloadStatus::InProgress) {
            has_in_prog = true;
            if (d->bytes_received > 0) rec += static_cast<uint64_t>(d->bytes_received);
            if (d->total_bytes > 0) tot += static_cast<uint64_t>(d->total_bytes);
        } else if (d->status == DownloadStatus::Paused) {
            has_paused = true;
            if (d->bytes_received > 0) rec += static_cast<uint64_t>(d->bytes_received);
            if (d->total_bytes > 0) tot += static_cast<uint64_t>(d->total_bytes);
        }
    }
    const auto tp = ComputeTaskbarDownloadProgress(rec, tot, has_in_prog, has_paused);
    if (tp.state == 0 && !m_taskbarList) return;
    if (!m_taskbarList) {
        Microsoft::WRL::ComPtr<ITaskbarList3> tbl;
        if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tbl))) && tbl) {
            if (SUCCEEDED(tbl->HrInit())) m_taskbarList = std::move(tbl);
        }
    }
    if (!m_taskbarList) return;
    if (tp.state == 0) {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_NOPROGRESS);
    } else if (tp.state == 1) {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_INDETERMINATE);
    } else if (tp.state == 3) {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_PAUSED);
        m_taskbarList->SetProgressValue(m_hwnd, tp.completed, tp.total);
    } else {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_NORMAL);
        m_taskbarList->SetProgressValue(m_hwnd, tp.completed, tp.total);
    }
}

void BrowserWindow::RefreshDefaultBrowserStatusCache() const {
    m_cachedDefaultBrowser = QueryDefaultBrowserStatus();
    m_defaultBrowserQueried = true;
}

void BrowserWindow::ApplyAccentColor() {
    const uint32_t rgb = ActiveAccentRgb();
    m_renderer.SetAccentRgb(rgb);
    m_autoPopup.SetAccentRgb(rgb);
}

void BrowserWindow::ApplyChromeTheme() {
    const std::string th = NormalizeChromeTheme(m_config.chrome_theme);
    const bool is_slate = (th == "slate");
    m_renderer.SetChromeTheme(th);
    m_appMenu.SetChromeTheme(th);
    m_autoPopup.SetChromeTheme(th);
    m_tabHoverCard.SetChromeTheme(th);
    m_toast.SetChromeTheme(th);
    m_ctxMenu.SetChromeTheme(th);
    m_quickSwitcher.SetChromeTheme(th);
    m_findBar.SetChromeTheme(th);
    if (m_tabs) m_tabs->ApplyChromeTheme();
    m_editBgColor = is_slate ? RGB(15, 22, 35) : RGB(13, 17, 23);
    m_startSearchBgColor = is_slate ? RGB(28, 38, 56) : RGB(17, 22, 30);
    m_editTextColor = is_slate ? RGB(226, 232, 240) : RGB(230, 237, 243);
    m_editBgBrush.Reset(CreateSolidBrush(m_editBgColor));
    m_filterBgBrush.Reset(CreateSolidBrush(m_editBgColor));
    m_startSearchBgBrush.Reset(CreateSolidBrush(m_startSearchBgColor));
    m_hoverBgBrush.Reset(CreateSolidBrush(is_slate ? RGB(20, 26, 36) : RGB(10, 13, 18)));
    m_qlBgBrush.Reset(CreateSolidBrush(is_slate ? RGB(22, 30, 44) : RGB(10, 13, 18)));
    m_qlFieldBrush.Reset(CreateSolidBrush(is_slate ? RGB(35, 47, 68) : RGB(17, 22, 30)));
    m_qlBorderPen.Reset(CreatePen(PS_SOLID, 1, is_slate ? RGB(58, 76, 104) : RGB(34, 41, 52)));
    if (m_urlEdit) InvalidateRect(m_urlEdit, nullptr, TRUE);
    if (m_vertFilterEdit) InvalidateRect(m_vertFilterEdit, nullptr, TRUE);
    if (m_startSearchEdit) InvalidateRect(m_startSearchEdit, nullptr, TRUE);
}

void BrowserWindow::ScheduleConfigSave() {
    m_configDirty = true;
    m_autoPoolDirty = true;
    if (m_hwnd) {
        SetTimer(m_hwnd, kConfigSaveTimerId, 500, nullptr);
    }
}

void BrowserWindow::FlushConfigSave(bool sync, bool force) {
    if (m_hwnd) KillTimer(m_hwnd, kConfigSaveTimerId);
    if (m_configDirty || force) {
        m_configDirty = false;
        if (sync) {
            SaveConfig(m_config);
        } else {
            const uint64_t gen = NextConfigSaveGen();
            AppConfig snap = m_config;
            GlobalConfigWorker().Enqueue([snap = std::move(snap), gen]() {
                SaveConfigIfLatest(snap, gen);
            });
        }
    }
}

void BrowserWindow::LaunchNewWindow(const std::wstring& initial_url, bool initial_private,
                     std::unique_ptr<BrowserTab> adopted_tab, const POINT* spawn_pt,
                     const std::string* profile_override) {
    const std::string target_profile = profile_override ? NormalizeProfileName(*profile_override) : m_profileName;
    OpenInProcessWindow(m_hInst, initial_url, true, initial_private, std::move(adopted_tab), spawn_pt, target_profile);
}

void BrowserWindow::ShowProfileSwitcherAt(const D2D1_RECT_F& btn_rect) {
    POINT pt{static_cast<LONG>(btn_rect.right), static_cast<LONG>(btn_rect.bottom + 4.0f)};
    ClientToScreen(m_hwnd, &pt);
    std::vector<DarkContextMenuItem> items;
    {
        DarkContextMenuItem hdr{};
        hdr.label = L"ISOLATED PROFILES";
        hdr.is_header = true;
        items.push_back(std::move(hdr));
    }
    {
        DarkContextMenuItem def{};
        def.id = 1000;
        def.label = L"Default";
        def.shortcut = m_profileName.empty() ? L"Active" : L"";
        def.is_checked = m_profileName.empty();
        items.push_back(std::move(def));
    }
    const std::string cur_l = ToLowerAscii(m_profileName);
    for (size_t i = 0; i < m_config.profiles.size(); ++i) {
        const std::string& pf = m_config.profiles[i];
        const bool is_cur = (ToLowerAscii(pf) == cur_l);
        DarkContextMenuItem row{};
        row.id = 1001 + static_cast<int>(i);
        row.label = Utf8ToWide(pf);
        row.shortcut = is_cur ? L"Active" : L"";
        row.is_checked = is_cur;
        items.push_back(std::move(row));
    }
    {
        DarkContextMenuItem sep{};
        sep.is_separator = true;
        items.push_back(std::move(sep));
    }
    static constexpr const char* kAccentIds[8] = {"cyan", "frost", "neon", "indigo", "violet", "emerald", "amber", "rose"};
    const std::string active_acc_id = ResolveProfileAccentId(m_profileName, m_config.accent_color, m_config.profile_accents);
    {
        DarkContextMenuItem acc_sub{};
        acc_sub.id = -500;
        acc_sub.label = L"Accent Color";
        acc_sub.shortcut = Utf8ToWide(std::string(GetAccentPalette(active_acc_id).name));
        for (int ai = 0; ai < 8; ++ai) {
            const auto pal = GetAccentPalette(kAccentIds[ai]);
            DarkContextMenuItem c{};
            c.id = 3000 + ai;
            c.label = Utf8ToWide(std::string(pal.name));
            c.is_checked = (active_acc_id == kAccentIds[ai]);
            acc_sub.children.push_back(std::move(c));
        }
        if (!m_profileName.empty() && m_config.profile_accents.contains(cur_l)) {
            DarkContextMenuItem sep_a{}; sep_a.is_separator = true;
            acc_sub.children.push_back(std::move(sep_a));
            DarkContextMenuItem rst{};
            rst.id = 3099;
            rst.label = L"Reset to Default";
            acc_sub.children.push_back(std::move(rst));
        }
        items.push_back(std::move(acc_sub));
    }
    {
        DarkContextMenuItem nw{};
        nw.id = 2000;
        nw.label = L"New Window (This Profile)";
        nw.shortcut = L"Ctrl+N";
        items.push_back(std::move(nw));
    }
    {
        DarkContextMenuItem priv{};
        priv.id = 2001;
        priv.label = L"New InPrivate Tab";
        priv.shortcut = L"Ctrl+Shift+N";
        items.push_back(std::move(priv));
    }
    {
        DarkContextMenuItem mgr{};
        mgr.id = 2002;
        mgr.label = L"Manage Profiles...";
        items.push_back(std::move(mgr));
    }
    const float sc = m_renderer.Metrics().scale;
    const uint32_t acc = GetAccentPalette(active_acc_id).rgb;
    m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, true, sc, acc, std::move(items),
        [this](int cmd) {
            if (cmd == 1000) {
                if (!FocusProfileWindow("")) {
                    const std::string def_p;
                    LaunchNewWindow(m_config.home_url, false, nullptr, nullptr, &def_p);
                    m_sounds.Play(UiSoundKind::TabOpen);
                    ShowToast(L"Opened Default profile window.");
                }
            } else if (cmd >= 1001 && cmd < 1001 + static_cast<int>(m_config.profiles.size())) {
                const std::string pn = m_config.profiles[static_cast<size_t>(cmd - 1001)];
                if (!FocusProfileWindow(pn)) {
                    LaunchNewWindow(m_config.home_url, false, nullptr, nullptr, &pn);
                    m_sounds.Play(UiSoundKind::TabOpen);
                    ShowToast(L"Opened profile: " + Utf8ToWide(pn));
                }
            } else if (cmd >= 3000 && cmd < 3008) {
                HandleInternalUiAction("set_accent", kAccentIds[cmd - 3000]);
                ShowToast(L"Accent color: " + Utf8ToWide(std::string(GetAccentPalette(kAccentIds[cmd - 3000]).name)));
            } else if (cmd == 3099 && !m_profileName.empty()) {
                m_config.profile_accents.erase(ToLowerAscii(m_profileName));
                ApplyAccentColor();
                ScheduleConfigSave();
                InvalidateAllChrome();
                if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                ShowToast(L"Profile accent reset to default.");
            } else if (cmd == 2000) {
                LaunchNewWindow(m_config.home_url, false);
                m_sounds.Play(UiSoundKind::TabOpen);
            } else if (cmd == 2001 && m_tabs) {
                m_tabs->CreateTab(m_config.home_url, true, true);
                FocusNewTabSearch();
            } else if (cmd == 2002 && m_tabs) {
                m_settingsCatTarget = "general";
                ++m_settingsCatSeq;
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                m_tabs->PushSnapshotToInternalTabs(true);
            }
        });
}

void BrowserWindow::ShowAppMenuAt(const D2D1_RECT_F& btn_rect) {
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
    st.bookmarks_bar_visible = (m_config.bookmarks_bar_mode != "hidden");
    st.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
    st.compact_mode = m_config.compact_mode;
    st.update_available = m_lastUpdate.update_available;
    if (m_cachedRamMb == 0) RefreshCachedRamMbAsync();
    st.combined_ram_bytes = static_cast<int64_t>(m_cachedRamMb) * 1024LL * 1024LL;
    st.zoom_percent = static_cast<int>(std::lround((m_tabs ? m_tabs->ActiveZoomFactor() : 1.0) * 100.0));
    st.default_zoom_percent = static_cast<int>(std::lround(ActiveTabBaselineZoom() * 100.0));
    st.dpi_scale = m_renderer.Metrics().scale;
    st.accent_rgb = ActiveAccentRgb();
    st.profile_name = m_profileName;

    m_appMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, st, [this](AppMenuCommand cmd) {
        HandleAppMenuCommand(cmd);
    });
    InvalidateAllChrome();
}

void BrowserWindow::HandleAppMenuCommand(AppMenuCommand cmd) {
    if (!m_tabs) return;
    switch (cmd) {
        case AppMenuCommand::NewTab:
            m_tabs->CreateTab(m_config.home_url, true, false);
            FocusNewTabSearch();
            break;
        case AppMenuCommand::NewWindow:
            LaunchNewWindow();
            break;
        case AppMenuCommand::NewPrivateTab:
            m_tabs->CreateTab(m_config.home_url, true, true);
            FocusNewTabSearch();
            break;
        case AppMenuCommand::ReopenClosedTab:
            m_tabs->ReopenClosedTab();
            break;
        case AppMenuCommand::ToggleBookmarksBarOn:
            m_config.show_bookmarks_bar = true;
            m_config.bookmarks_bar_mode = "always";
            ScheduleConfigSave();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
            break;
        case AppMenuCommand::ToggleBookmarksBarOff:
            m_config.show_bookmarks_bar = false;
            m_config.bookmarks_bar_mode = "hidden";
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
            m_tabs->ClearBrowsingDataNow([this, alive = m_alive](bool ok) {
                if (!alive->load(std::memory_order_acquire)) return;
                m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history."
                                    : L"Could not clear browsing data.";
                ShowToast(m_bannerNotice);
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
        case AppMenuCommand::FindInPage:
            OpenFindBar();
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

void BrowserWindow::UpdateLoadingTimer() {
    bool any_loading = false;
    if (!m_isMinimized && m_tabs) {
        for (const auto& t : m_tabs->Tabs()) {
            if (t && t->is_loading) { any_loading = true; break; }
        }
    }
    const bool loading = any_loading;
    const bool finishing = (!m_isMinimized && (m_navAnim.progress > 0.0f || m_navAnim.alpha > 0.0f));
    if ((loading || finishing) && !m_loadTimerActive && m_hwnd) {
        m_lastLoadAnimSec = QueryNowSec();
        SetTimer(m_hwnd, kLoadAnimTimerId, static_cast<UINT>(ComputeAnimTimerIntervalMs(m_monitorHz, false)), nullptr);
        m_loadTimerActive = true;
        SyncAnimTimerPrecision();
    } else if (!loading && !finishing && m_loadTimerActive && m_hwnd) {
        KillTimer(m_hwnd, kLoadAnimTimerId);
        m_loadTimerActive = false;
        m_navAnim = {};
        SyncAnimTimerPrecision();
    }
}

void BrowserWindow::SyncRamPollTimer() {
    if (!m_hwnd) return;
    const uint32_t target = ComputeRamPollIntervalMs(m_isWindowActive, m_isMinimized, m_config.boost_mode);
    if (target == m_ramPollIntervalMs) return;
    if (target == 0) {
        KillTimer(m_hwnd, kRamPollTimerId);
    } else {
        SetTimer(m_hwnd, kRamPollTimerId, target, nullptr);
    }
    m_ramPollIntervalMs = target;
}

bool BrowserWindow::EffectiveBookmarksBarVisible() const {
    const bool on_start = (m_tabs && m_tabs->IsActiveTabNativeStart());
    return ShouldShowBookmarksBar(m_config.bookmarks_bar_mode, on_start);
}

bool BrowserWindow::ShouldShowDownloadsButton() const {
    if (!m_config.auto_hide_downloads_btn) return true;
    if (!m_tabs) return false;
    for (const auto& d : m_tabs->Downloads()) {
        if (d && (d->status == DownloadStatus::InProgress || d->status == DownloadStatus::Paused)) return true;
    }
    if (const auto* dl = m_tabs->LatestDownload()) {
        if (dl->status == DownloadStatus::Completed && ShouldShowDownloadDoneBadge(dl->completed_at_ms, GetTickCount64())) return true;
    }
    return false;
}

void BrowserWindow::InvalidateStartPageArea() {
    if (!m_hwnd || m_isFullscreen || m_isMinimized) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
    const int top_h = m_renderer.TopChromeTotalHeight(false, EffectiveBookmarksBarVisible(), HasUpdateBanner(),
                                                      HasPermissionBanner(), HasExtensionPromptBar(),
                                                      m_config.vertical_tabs_enabled, m_config.compact_mode);
    RECT start_rc{left_w, top_h, rc.right, rc.bottom};
    if (start_rc.right > start_rc.left && start_rc.bottom > start_rc.top) {
        InvalidateRect(m_hwnd, &start_rc, FALSE);
    }
}

void BrowserWindow::OpenAnchoredToolbarFlyout(const std::string& flyout_kind) {
    if (!m_hwnd || !m_tabs || m_isMinimized || m_isFullscreen) return;
    m_renderer.EnsureHitsFresh(BuildRenderState());
    D2D1_RECT_F rc{};
    const HitKind anchor_kind = (flyout_kind == "bookmarks")
        ? HitKind::Bookmark : HitKind::ShieldToggle;
    if (!m_renderer.GetHitRect(anchor_kind, rc) && !m_renderer.GetHitRect(HitKind::AppMenu, rc)) return;
    POINT anc{static_cast<LONG>(rc.right), static_cast<LONG>(rc.bottom + 4.0f)};
    ClientToScreen(m_hwnd, &anc);
    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, flyout_kind, m_renderer.Metrics().scale);
}

void BrowserWindow::PeekDownloadsFlyout(uint64_t auto_hide_ms) {
    if (!m_hwnd || !m_tabs || m_isMinimized || m_isFullscreen) return;
    m_renderer.EnsureHitsFresh(BuildRenderState());
    D2D1_RECT_F dl_rc{};
    if (!m_renderer.GetHitRect(HitKind::Downloads, dl_rc)) return;
    POINT anc{static_cast<LONG>(dl_rc.right), static_cast<LONG>(dl_rc.bottom + 4.0f)};
    ClientToScreen(m_hwnd, &anc);
    m_tabs->OpenToolbarFlyout(m_hInst, anc.x, anc.y, "downloads", m_renderer.Metrics().scale, true, auto_hide_ms);
}

void BrowserWindow::HandleDownloadEvent(int, DownloadStatus status, const std::wstring&) {
    if (!m_hwnd) return;
    if (m_config.auto_hide_downloads_btn) {
        const bool dl_now = ShouldShowDownloadsButton();
        if (dl_now != m_lastDownloadsBtnVisible) {
            m_lastDownloadsBtnVisible = dl_now;
            LayoutControls();
        }
    }
    SyncTaskbarDownloadProgress();
    if (status == DownloadStatus::InProgress) {
        PeekDownloadsFlyout(kDownloadAutoPeekStartMs);
    } else if (status == DownloadStatus::Completed) {
        m_sounds.Play(UiSoundKind::Notify);
        if (!m_isMinimized) {
            SetTimer(m_hwnd, kDownloadBadgeTimerId, 50, nullptr);
            m_dlBadgeTimerActive = true;
        }
        PeekDownloadsFlyout(kDownloadAutoPeekDoneMs);
    } else if (status == DownloadStatus::Interrupted) {
        PeekDownloadsFlyout(kDownloadAutoPeekDoneMs);
    }
    InvalidateAllChrome();
}

namespace {
struct NetNotifyContext {
    HWND hwnd = nullptr;
    std::shared_ptr<std::atomic<bool>> alive;
};
void WINAPI OnWindowsIpInterfaceChanged(PVOID caller_ctx, PVOID, ULONG) {
    auto* ctx = static_cast<NetNotifyContext*>(caller_ctx);
    if (!ctx || !ctx->alive || !ctx->alive->load(std::memory_order_acquire)) return;
    if (ctx->hwnd && IsWindow(ctx->hwnd)) {
        PostMessageW(ctx->hwnd, WM_APP_NETWORK_CHANGED, 0, 0);
    }
}
} // namespace

void BrowserWindow::StartNetworkChangeMonitor() {
    if (m_netNotifyHandle || !m_hwnd) return;
    if (!m_iphlpMod) m_iphlpMod = LoadLibraryW(L"iphlpapi.dll");
    if (!m_iphlpMod) return;
    using NotifyFn = DWORD(WINAPI*)(USHORT, void(WINAPI*)(PVOID, PVOID, ULONG), PVOID, BOOLEAN, HANDLE*);
    auto fn = reinterpret_cast<NotifyFn>(GetProcAddress(m_iphlpMod, "NotifyIpInterfaceChange"));
    if (!fn) return;
    auto* ctx = new NetNotifyContext{m_hwnd, m_alive};
    HANDLE h = nullptr;
    if (fn(0 /*AF_UNSPEC*/, &OnWindowsIpInterfaceChanged, ctx, FALSE, &h) == NO_ERROR && h) {
        m_netNotifyHandle = h;
        SetPropW(m_hwnd, L"BBNetCtx", ctx);
    } else {
        delete ctx;
    }
}

void BrowserWindow::StopNetworkChangeMonitor() {
    if (m_netNotifyHandle && m_iphlpMod) {
        using CancelFn = DWORD(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<CancelFn>(GetProcAddress(m_iphlpMod, "CancelMibChangeNotify2"));
        if (fn) fn(m_netNotifyHandle);
    }
    m_netNotifyHandle = nullptr;
    if (m_hwnd) {
        auto* ctx = static_cast<NetNotifyContext*>(RemovePropW(m_hwnd, L"BBNetCtx"));
        delete ctx;
    }
    if (m_iphlpMod) {
        FreeLibrary(m_iphlpMod);
        m_iphlpMod = nullptr;
    }
}

void BrowserWindow::CreateChildControls() {
    ApplyChromeTheme();
    RecreateEditFonts();

    m_urlEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        180, 49, 600, 20,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUrlEditId)), m_hInst, nullptr);
    SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
    SetWindowLongPtrW(m_urlEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origEditProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_urlEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(UrlEditProc)));

    m_vertFilterEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | ES_AUTOHSCROLL,
        0, 0, 160, 20,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kVertFilterEditId)), m_hInst, nullptr);
    SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
    SetWindowLongPtrW(m_vertFilterEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origVertFilterProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_vertFilterEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(VertFilterEditProc)));

    m_startSearchEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | ES_AUTOHSCROLL,
        0, 0, 420, 20,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStartSearchEditId)), m_hInst, nullptr);
    SendMessageW(m_startSearchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
    SetWindowLongPtrW(m_startSearchEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_origStartSearchProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(m_startSearchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(StartSearchEditProc)));

    // Floating autocomplete dropdown popup above WebView2

}

void BrowserWindow::RecreateEditFonts() {
    const int font_h = -static_cast<int>(std::lround(15.0f * m_renderer.Metrics().scale));
    m_editFont.Reset(CreateFontW(font_h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"));
    const float s = m_renderer.Metrics().scale;
    m_qlTitleFont.Reset(CreateFontW(-static_cast<int>(std::lround(16.0f * s)), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"));
    m_qlLabelFont.Reset(CreateFontW(-static_cast<int>(std::lround(12.5f * s)), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"));
    if (!m_qlBgBrush) m_qlBgBrush.Reset(CreateSolidBrush(RGB(22, 30, 44)));
    if (!m_qlFieldBrush) m_qlFieldBrush.Reset(CreateSolidBrush(RGB(35, 47, 68)));
    if (!m_qlBorderPen) m_qlBorderPen.Reset(CreatePen(PS_SOLID, 1, RGB(58, 76, 104)));
    if (m_urlEdit) SendMessageW(m_urlEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
    if (m_vertFilterEdit) SendMessageW(m_vertFilterEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
    if (m_startSearchEdit) SendMessageW(m_startSearchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont.Get()), TRUE);
}

void BrowserWindow::CreateTooltipControl() {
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

void BrowserWindow::UpdateTooltipText(const wchar_t* text) {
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

void BrowserWindow::CreateHoverPreviewWindow() {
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

void BrowserWindow::UpdateHoverPreview(const std::wstring& status_url) {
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

void BrowserWindow::HideAutocomplete() {
    m_autoPopup.Hide();
    m_autoItems.clear();
}

void BrowserWindow::RenderAutocompleteList() {
    HWND anchor_edit = ActiveSearchEdit();
    if (!anchor_edit) anchor_edit = m_urlEdit;
    if (!anchor_edit) return;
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
    GetWindowRect(anchor_edit, &edit_rc);
    const float s = m_renderer.Metrics().scale;
    const bool is_start_box = (anchor_edit == m_startSearchEdit);
    const int left_x = edit_rc.left - static_cast<int>((is_start_box ? 34.0f : 20.0f) * s);
    const int top_y = edit_rc.bottom + static_cast<int>((is_start_box ? 12.0f : 6.0f) * s);
    const int width = (edit_rc.right - edit_rc.left) + static_cast<int>((is_start_box ? 50.0f : 30.0f) * s);
    const uint32_t acc_rgb = ActiveAccentRgb();

    if (!rows.empty() && m_tabs) {
        const std::string origin = ExtractPreconnectOrigin(WideToUtf8(rows[0].url));
        const uint64_t now_pc = GetTickCount64();
        if (!origin.empty() && (origin != m_lastPreconnectOrigin || (now_pc - m_lastPreconnectMs) > 15000ULL)) {
            m_lastPreconnectOrigin = origin;
            m_lastPreconnectMs = now_pc;
            m_tabs->PreconnectOrigin(origin);
        }
    }
    m_autoPopup.Show(m_hInst, m_hwnd, left_x, top_y, width, s, acc_rgb, std::move(rows),
                     [this](int idx) { AcceptAutocompleteAt(idx); });
}

void BrowserWindow::UpdateAutocomplete() {
    HWND active_edit = ActiveSearchEdit();
    if (!active_edit || m_suppressAutoChange) {
        return;
    }
    wchar_t buf[512]{};
    GetWindowTextW(active_edit, buf, 512);
    const std::string query = Trim(WideToUtf8(buf));

    if (query.empty()) {
        ++m_suggestGen;
        KillTimer(m_hwnd, kSuggestTimerId);
        m_autoItems.clear();
        HideAutocomplete();
        return;
    }

    const auto& cur_bms = ActiveBookmarks();
    const auto& cur_hist = ActiveHistory();
    if (m_autoPoolDirty ||
        m_autoPoolQlCount != m_config.quick_links.size() ||
        m_autoPoolBmCount != cur_bms.size() ||
        m_autoPoolHistCount != cur_hist.size()) {
        m_autoPoolCache.clear();
        m_autoPoolCache.reserve(m_config.quick_links.size() + cur_bms.size() + cur_hist.size());
        for (const auto& ql : m_config.quick_links) {
            m_autoPoolCache.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url), true});
        }
        for (const auto& bm : cur_bms) {
            m_autoPoolCache.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url), true});
        }
        for (auto it = cur_hist.rbegin(); it != cur_hist.rend(); ++it) {
            m_autoPoolCache.push_back({WideToUtf8(it->title), WideToUtf8(it->url), false});
        }
        m_autoPoolQlCount = m_config.quick_links.size();
        m_autoPoolBmCount = cur_bms.size();
        m_autoPoolHistCount = cur_hist.size();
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

    if (!m_urlSuppressInline && active_edit) {
        DWORD sel_s = 0, sel_e = 0;
        SendMessageW(active_edit, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_s), reinterpret_cast<LPARAM>(&sel_e));
        const int cur_len = GetWindowTextLengthW(active_edit);
        const std::string raw_typed = WideToUtf8(buf);
        if (sel_s == sel_e && static_cast<int>(sel_e) == cur_len) {
            const std::string inline_full = FindInlineAutocompleteUrl(raw_typed, m_autoItems);
            if (!inline_full.empty()) {
                const std::wstring full_w = Utf8ToWide(inline_full);
                if (full_w.size() > static_cast<size_t>(cur_len)) {
                    m_suppressAutoChange = true;
                    SetWindowTextW(active_edit, full_w.c_str());
                    SendMessageW(active_edit, EM_SETSEL, static_cast<WPARAM>(cur_len), static_cast<LPARAM>(full_w.size()));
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

bool BrowserWindow::AcceptAutocompleteAt(int sel) {
    if (sel < 0 || static_cast<size_t>(sel) >= m_autoItems.size()) return false;
    const int open_idx = m_autoItems[static_cast<size_t>(sel)].open_tab_index;
    const std::wstring url = Utf8ToWide(m_autoItems[static_cast<size_t>(sel)].url);
    HideAutocomplete();
    if (m_startSearchEdit && GetWindowTextLengthW(m_startSearchEdit) > 0) {
        m_suppressAutoChange = true;
        SetWindowTextW(m_startSearchEdit, L"");
        m_suppressAutoChange = false;
    }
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

bool BrowserWindow::AcceptAutocompleteSelection() {
    if (!m_autoPopup.IsVisible()) return false;
    return AcceptAutocompleteAt(m_autoPopup.SelectedIndex());
}

void BrowserWindow::RefreshExtensionsAndMaybeDetect(bool run_detector) {
    if (!m_tabs) return;
    m_tabs->GetInstalledExtensions([this, alive = m_alive, run_detector](std::vector<ExtensionInfo> exts) {
        if (!alive->load(std::memory_order_acquire)) return;
        m_cachedExtensions = std::move(exts);
        m_extLaunchCache.clear();

        // Offload registry sync & staged extension folder probing to background worker
        {
            auto exts_copy = m_cachedExtensions;
            auto pinned_copy = m_config.pinned_extensions;
            GlobalBgWorker().Enqueue([alive, hwnd = m_hwnd, exts_copy = std::move(exts_copy), pinned_copy = std::move(pinned_copy)]() {
                if (!alive->load(std::memory_order_acquire)) return;
                SyncNativeMessagingHostsToEdge();
                auto payload = std::make_unique<ExtFolderSyncPayload>();
                std::error_code ec;
                const auto bb_ext_root = GetAppDataDir() / L"Extensions";
                const std::string root_l = ToLowerAscii(WideToUtf8(bb_ext_root.wstring()));
                for (const auto& e : exts_copy) {
                    const auto dir = LocateExtensionManifestDir(e.id, e.name);
                    if (!dir.empty() && ToLowerAscii(WideToUtf8(dir.wstring())).starts_with(root_l)) {
                        payload->folders_to_remember.push_back(dir);
                    }
                }
                for (const auto& pid : pinned_copy) {
                    const auto cand = bb_ext_root / Utf8ToWide(pid);
                    if (std::filesystem::exists(cand / L"manifest.json", ec)) {
                        payload->folders_to_remember.push_back(cand);
                    }
                }
                if (!payload->folders_to_remember.empty()) {
                    PostOwnedMessage(hwnd, WM_APP_EXT_FOLDERS_SYNC, std::move(payload), alive);
                }
            });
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
                        [this, alive, run_detector, any_ok](bool ok, const std::wstring&) {
                            if (!alive->load(std::memory_order_acquire)) return;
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

        // Wake MV3 extension service workers & dynamic rules once per launch without blocking UI startup
        if (!m_extensionsWokenOnStartup && m_tabs) {
            m_extensionsWokenOnStartup = true;
            const bool has_enabled_ext = std::any_of(m_cachedExtensions.begin(), m_cachedExtensions.end(),
                [](const ExtensionInfo& e) { return e.enabled; });
            if (has_enabled_ext) {
                m_tabs->WakeEnabledExtensions([alive](int) {
                    if (!alive->load(std::memory_order_acquire)) return;
                });
            } else {
                m_tabs->MarkExtensionsStartupComplete();
            }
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
            PostOwnedMessage(hwnd, WM_APP_DETECT_RESULT, std::make_unique<std::vector<DetectedExtension>>(ScanLocalExtensions(installed_tokens, dismissed)), alive);
        });
    });
}

void BrowserWindow::EnableDetectedAt(size_t idx) {
    if (!m_tabs || idx >= m_detectedExtensions.size()) return;
    const auto target = m_detectedExtensions[idx];
    m_config.dismissed_extensions.erase(target.key);
    ClearDismissedForExtension("", target.name);
    ScheduleConfigSave();
    m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
    LayoutControls();
    InvalidateAllChrome();

    const auto target_folder = target.folder_path;
    m_tabs->InstallExtensionFromFolder(target_folder, [this, alive = m_alive, target_folder](bool ok, const std::wstring& msg) {
        if (!alive->load(std::memory_order_acquire)) return;
        m_bannerNotice = msg;
        if (ok) {
            RememberSavedExtensionFolder(target_folder);
        }
        RefreshExtensionsAndMaybeDetect(false);
    });
}

void BrowserWindow::DisableDetectedAt(size_t idx) {
    if (idx >= m_detectedExtensions.size()) return;
    m_config.dismissed_extensions.insert(m_detectedExtensions[idx].key);
    m_bannerNotice = L"Disabled auto-detected extension: " + Utf8ToWide(m_detectedExtensions[idx].name);
    m_detectedExtensions.erase(m_detectedExtensions.begin() + static_cast<ptrdiff_t>(idx));
    ScheduleConfigSave();
    LayoutControls();
    InvalidateAllChrome();
    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
}

void BrowserWindow::RefreshCachedRamMb() {
    m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
}

void BrowserWindow::RefreshCachedRamMbAsync() {
    if (!m_hwnd) return;
    auto alive = m_alive;
    HWND hwnd = m_hwnd;
    GlobalBgWorker().Enqueue([alive, hwnd]() {
        if (!alive->load(std::memory_order_acquire)) return;
        const uint64_t mb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
        if (alive->load(std::memory_order_acquire) && IsWindow(hwnd)) {
            PostMessageW(hwnd, WM_APP_RAM_READY, static_cast<WPARAM>(mb), 0);
        }
    });
}

void BrowserWindow::StartUpdateCheckAsync(bool show_checking_status) {
    if (show_checking_status) {
        m_lastUpdate.message = L"Checking GitHub Releases...";
        m_bannerNotice.clear();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
    }
    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd]() {
        if (!alive->load(std::memory_order_acquire)) return;
        PostOwnedMessage(hwnd, WM_APP_UPDATE_RESULT, std::make_unique<UpdateCheckResult>(CheckForGitHubUpdate()), alive);
    });
}

void BrowserWindow::StartWallpaperDecodeAsync() {
    if (!m_hwnd) return;
    const std::wstring wp_path = m_config.start_wallpaper_path;
    if (wp_path.empty()) {
        m_renderer.SetDecodedStartWallpaper(L"", 0, 0, {});
        return;
    }
    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, wp_path]() {
        if (!alive->load(std::memory_order_acquire)) return;
        auto payload = std::make_unique<DecodedWallpaperPayload>();
        payload->path = wp_path;
        if (DecodeStartWallpaperFilePbgra(wp_path, payload->w, payload->h, payload->pbgra)) {
            PostOwnedMessage(hwnd, WM_APP_WALLPAPER_READY, std::move(payload), alive);
        }
    });
}

void BrowserWindow::StartPrewarmSoundsAsync() {
    if (!m_hwnd || !m_config.ui_sounds_enabled) return;
    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd]() {
        if (!alive->load(std::memory_order_acquire)) return;
        auto payload = std::make_unique<PrewarmedSoundsPayload>();
        for (std::size_t i = 0; i < payload->wavs.size(); ++i) {
            payload->wavs[i] = SynthesizeUiSoundWav(static_cast<UiSoundKind>(i));
        }
        PostOwnedMessage(hwnd, WM_APP_SOUNDS_READY, std::move(payload), alive);
    });
}

void BrowserWindow::SetFullscreenMode(bool fullscreen) {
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
        if (m_startSearchEdit) ShowWindow(m_startSearchEdit, SW_HIDE);
        CloseFindBar();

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

void BrowserWindow::InvalidateAllChrome() {
    if (!m_hwnd || m_isFullscreen) return;
    m_renderer.ForceFullRepaint();
    if (m_tabs && m_tabs->IsActiveTabNativeStart()) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int top_h = m_renderer.TopChromeTotalHeight(false, EffectiveBookmarksBarVisible(), HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
    RECT top_rc{0, 0, rc.right, top_h};
    InvalidateRect(m_hwnd, &top_rc, FALSE);
    const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
    if (left_w > 0) {
        const int rail_top = m_config.vertical_tabs_enabled ? static_cast<int>(std::lround((m_config.compact_mode ? 32.0f : 40.0f) * m_renderer.Metrics().scale)) : static_cast<int>(std::lround((m_config.compact_mode ? 56.0f : 72.0f) * m_renderer.Metrics().scale));
        RECT left_rc{0, rail_top, left_w, rc.bottom};
        InvalidateRect(m_hwnd, &left_rc, FALSE);
    }
}

void BrowserWindow::InvalidateChromeRect(const D2D1_RECT_F& r, int pad) {
    if (!m_hwnd || m_isFullscreen) return;
    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    RECT dr{};
    dr.left = std::clamp<LONG>(static_cast<LONG>(std::floor(r.left)) - pad, 0, cr.right);
    dr.top = std::clamp<LONG>(static_cast<LONG>(std::floor(r.top)) - pad, 0, cr.bottom);
    dr.right = std::clamp<LONG>(static_cast<LONG>(std::ceil(r.right)) + pad, dr.left, cr.right);
    dr.bottom = std::clamp<LONG>(static_cast<LONG>(std::ceil(r.bottom)) + pad, dr.top, cr.bottom);
    if (dr.right > dr.left && dr.bottom > dr.top) {
        InvalidateRect(m_hwnd, &dr, FALSE);
    }
}

void BrowserWindow::InvalidateHoverTransition(const HitRegion& prev_hit, const HitRegion& next_hit) {
    if (!m_hwnd || m_isFullscreen) return;
    if (prev_hit.kind != HitKind::None) InvalidateChromeRect(prev_hit.rect, 12);
    if (next_hit.kind != HitKind::None) InvalidateChromeRect(next_hit.rect, 12);
    if (prev_hit.kind == HitKind::UrlBar || next_hit.kind == HitKind::UrlBar ||
        prev_hit.kind == HitKind::CopyUrl || next_hit.kind == HitKind::CopyUrl) {
        D2D1_RECT_F crc{};
        if (m_renderer.GetHitRect(HitKind::CopyUrl, crc)) InvalidateChromeRect(crc, 6);
        D2D1_RECT_F urc{};
        if (m_renderer.GetHitRect(HitKind::UrlBar, urc)) InvalidateChromeRect(urc, 6);
    }
}

void BrowserWindow::InvalidateNavBar() {
    if (!m_hwnd || m_isFullscreen) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    RECT nav_rc{0, std::max<int>(0, m_cachedNavBarY - 2), rc.right, m_cachedNavBarY + m_cachedNavBarH + 2};
    if (nav_rc.bottom > nav_rc.top && nav_rc.right > nav_rc.left) {
        InvalidateRect(m_hwnd, &nav_rc, FALSE);
    } else {
        InvalidateAllChrome();
    }
}

void BrowserWindow::InvalidateLoadingProgressBar() {
    if (!m_hwnd || m_isFullscreen) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const auto dr = ComputeLoadingBarDirtyRect(rc.right - rc.left, m_cachedNavBarY, m_cachedNavBarH, m_renderer.Metrics().scale);
    if (!dr.Empty()) {
        RECT r{dr.left, dr.top, dr.right, dr.bottom};
        InvalidateRect(m_hwnd, &r, FALSE);
    } else {
        InvalidateAllChrome();
    }
}

void BrowserWindow::InvalidateTabStrip() {
    if (!m_hwnd || m_isFullscreen) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    if (m_config.vertical_tabs_enabled) {
        const int left_w = static_cast<int>(std::lround(m_sidebarAnimW));
        if (left_w > 0) {
            const int rail_top = static_cast<int>(std::lround((m_config.compact_mode ? 32.0f : 40.0f) * m_renderer.Metrics().scale));
            RECT rail_rc{0, rail_top, left_w, rc.bottom};
            InvalidateRect(m_hwnd, &rail_rc, FALSE);
        }
    } else {
        const int tab_h = static_cast<int>(std::lround((m_config.compact_mode ? 26.0f : 34.0f) * m_renderer.Metrics().scale)) + 2;
        RECT strip_rc{0, 0, rc.right, tab_h};
        InvalidateRect(m_hwnd, &strip_rc, FALSE);
    }
}

void BrowserWindow::SyncUrlBarFromActiveTab() {
    if (!m_tabs) return;
    SyncStartSearchEditVisibility();
    if (!m_urlEdit || GetFocus() == m_urlEdit) return;
    if (const auto* tab = m_tabs->ActiveTab()) {
        m_suppressAutoChange = true;
        SetWindowTextW(m_urlEdit, tab->url == kNewTabUrlW ? L"" : tab->url.c_str());
        SyncUrlEditVisibility();
        m_suppressAutoChange = false;
    }
}

void BrowserWindow::LayoutControls() {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int w = std::max<int>(320, rc.right - rc.left);
    const int h = std::max<int>(200, rc.bottom - rc.top);

    const float max_hs = m_renderer.MaxTabScrollX(w, m_tabs.get());
    m_tabScrollX = std::clamp(m_tabScrollX, 0.0f, max_hs);
    m_tabScrollTargetX = std::clamp(m_tabScrollTargetX, 0.0f, max_hs);
    const int v_top_h = m_renderer.TopChromeTotalHeight(m_isFullscreen, EffectiveBookmarksBarVisible(), HasUpdateBanner(), HasPermissionBanner(), HasExtensionPromptBar(), m_config.vertical_tabs_enabled, m_config.compact_mode);
    const int v_bot_h = 0;
    const float max_vs = m_renderer.MaxVerticalTabScrollY(std::max<int>(1, h - v_top_h - v_bot_h), m_tabs.get());
    m_vertTabScrollY = std::clamp(m_vertTabScrollY, 0.0f, max_vs);
    m_vertTabScrollTargetY = std::clamp(m_vertTabScrollTargetY, 0.0f, max_vs);

    if (m_isFullscreen) {
        if (m_tabs) {
            RECT vp{0, 0, w, h};
            m_tabs->ResizeViewport(vp);
        }
        return;
    }

    const float s = m_renderer.Metrics().scale;
    const int edit_h = MeasureEditTextHeight();
    const ChromeRenderState rs = BuildRenderState();
    const ChromeLayoutResult lay = m_renderer.ComputeLayout(rs, edit_h);
    m_cachedNavBarY = lay.nav_bar_y;
    m_cachedNavBarH = lay.nav_bar_h;
    if (m_urlEdit) {
        const int ux = static_cast<int>(std::lround(lay.url_edit.left));
        const int uy = static_cast<int>(std::lround(lay.url_edit.top));
        const int uw = std::max<int>(60, static_cast<int>(std::lround(lay.url_edit.Width())));
        const int uh = std::max<int>(14, static_cast<int>(std::lround(lay.url_edit.Height())));
        if (!ShouldSkipRectUpdate(m_lastUrlEditRect.left, m_lastUrlEditRect.top, m_lastUrlEditRect.right, m_lastUrlEditRect.bottom,
                                  ux, uy, ux + uw, uy + uh, m_hasLastUrlEditRect)) {
            MoveWindow(m_urlEdit, ux, uy, uw, uh, TRUE);
            m_lastUrlEditRect = {ux, uy, ux + uw, uy + uh};
            m_hasLastUrlEditRect = true;
        }
        SyncUrlEditVisibility();
    }
    const int left_w = lay.left_rail_w;
    if (m_vertFilterEdit) {
        const bool show_vf = m_config.vertical_tabs_enabled && !m_config.sidebar_collapsed &&
                             left_w >= static_cast<int>(std::lround(140.0f * s));
        if (show_vf) {
            const int vx = static_cast<int>(std::lround(lay.vert_filter_edit.left));
            const int vy = static_cast<int>(std::lround(lay.vert_filter_edit.top));
            const int vw = std::max<int>(40, static_cast<int>(std::lround(lay.vert_filter_edit.Width())));
            const int vh = std::max<int>(14, static_cast<int>(std::lround(lay.vert_filter_edit.Height())));
            if (!ShouldSkipRectUpdate(m_lastVertFilterRect.left, m_lastVertFilterRect.top, m_lastVertFilterRect.right, m_lastVertFilterRect.bottom,
                                      vx, vy, vx + vw, vy + vh, m_hasLastVertFilterRect)) {
                MoveWindow(m_vertFilterEdit, vx, vy, vw, vh, TRUE);
                m_lastVertFilterRect = {vx, vy, vx + vw, vy + vh};
                m_hasLastVertFilterRect = true;
            }
            if (!IsWindowVisible(m_vertFilterEdit)) ShowWindow(m_vertFilterEdit, SW_SHOW);
        } else if (IsWindowVisible(m_vertFilterEdit)) {
            ShowWindow(m_vertFilterEdit, SW_HIDE);
        }
    }
    if (m_startSearchEdit) {
        if (rs.show_native_start) {
            const float area_h = std::max<float>(240.0f, static_cast<float>(h - lay.top_total_h - lay.bottom_h));
            const float vp_w = std::max<float>(320.0f, static_cast<float>(w - left_w));
            const int ql_n = m_config.show_start_quick_links ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(m_config.quick_links.size())) : 0;
            const auto sg = ComputeStartPageGridLayout(vp_w, area_h, ql_n, m_config.show_start_quick_links && ql_n < kMaxStartQuickLinks, s, m_config.start_grid_cols);
            const auto sr = ComputeStartSearchEditRect(static_cast<float>(left_w), static_cast<float>(lay.top_total_h), sg, s, edit_h);
            const int sx = static_cast<int>(std::lround(sr.left));
            const int sy = static_cast<int>(std::lround(sr.top));
            const int sw = std::max<int>(60, static_cast<int>(std::lround(sr.Width())));
            const int sh = std::max<int>(14, static_cast<int>(std::lround(sr.Height())));
            if (!ShouldSkipRectUpdate(m_lastStartSearchRect.left, m_lastStartSearchRect.top,
                                      m_lastStartSearchRect.right, m_lastStartSearchRect.bottom,
                                      sx, sy, sx + sw, sy + sh, m_hasLastStartSearchRect)) {
                MoveWindow(m_startSearchEdit, sx, sy, sw, sh, TRUE);
                m_lastStartSearchRect = {sx, sy, sx + sw, sy + sh};
                m_hasLastStartSearchRect = true;
            }
        }
        SyncStartSearchEditVisibility();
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
    m_renderer.RebuildHitRegions(rs);
}

LRESULT CALLBACK BrowserWindow::HoverPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
        HGDIOBJ old_f = SelectObject(dc, self->m_editFont.Get());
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

LRESULT CALLBACK BrowserWindow::UrlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
    if (msg == WM_CONTEXTMENU) {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (pt.x == -1 && pt.y == -1) {
            RECT r{}; GetWindowRect(hwnd, &r);
            pt.x = r.left + 12; pt.y = r.bottom + 2;
        }
        std::wstring clip;
        if (OpenClipboard(hwnd)) {
            if (HANDLE hd = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* s = static_cast<const wchar_t*>(GlobalLock(hd))) {
                    clip.assign(s);
                    GlobalUnlock(hd);
                }
            }
            CloseClipboard();
        }
        const std::wstring clean_clip = Utf8ToWide(SanitizePasteAndGoText(WideToUtf8(clip)));
        const bool has_clip = !clean_clip.empty();
        std::vector<DarkContextMenuItem> items = {
            {1, L"Cut", L"Ctrl+X", false, false, false, false},
            {2, L"Copy", L"Ctrl+C", false, false, false, false},
            {3, L"Paste", L"Ctrl+V", false, false, false, false},
        };
        if (has_clip) {
            items.push_back({4, L"Paste and go", L"", false, false, false, false});
        }
        items.push_back({0, L"", L"", true, false, false, false});
        items.push_back({5, L"Select all", L"Ctrl+A", false, false, false, false});
        const float sc = self->m_renderer.Metrics().scale;
        const uint32_t acc = self->ActiveAccentRgb();
        self->m_urlCtxMenuOpen = true;
        self->m_ctxMenu.Show(self->m_hInst, self->m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items),
            [self, hwnd, clean_clip](int cmd) {
                self->m_urlCtxMenuOpen = false;
                if (cmd == 4 && !clean_clip.empty() && self->m_tabs) {
                    self->HideAutocomplete();
                    self->m_tabs->NavigateActive(clean_clip);
                    SetFocus(self->m_hwnd);
                    self->SyncUrlEditVisibility();
                    return;
                }
                if (IsWindow(hwnd)) {
                    SetFocus(hwnd);
                    if (cmd == 1) SendMessageW(hwnd, WM_CUT, 0, 0);
                    else if (cmd == 2) SendMessageW(hwnd, WM_COPY, 0, 0);
                    else if (cmd == 3) SendMessageW(hwnd, WM_PASTE, 0, 0);
                    else if (cmd == 5) SendMessageW(hwnd, EM_SETSEL, 0, -1);
                }
            },
            [self, hwnd]() {
                self->m_urlCtxMenuOpen = false;
                if (IsWindow(hwnd) && GetFocus() != hwnd) self->SyncUrlEditVisibility();
            });
        return 0;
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

LRESULT CALLBACK BrowserWindow::VertFilterEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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

LRESULT CALLBACK BrowserWindow::StartSearchEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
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
            if (buf[0] != L'\0') {
                self->m_suppressAutoChange = true;
                SetWindowTextW(hwnd, L"");
                self->m_suppressAutoChange = false;
                self->m_tabs->NavigateActive(buf);
                SetFocus(self->m_hwnd);
            }
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->HideAutocomplete();
            self->m_suppressAutoChange = true;
            SetWindowTextW(hwnd, L"");
            self->m_suppressAutoChange = false;
            SetFocus(self->m_hwnd);
            self->SyncStartSearchEditVisibility();
            self->InvalidateAllChrome();
            return 0;
        }
        if (wp == 'A' && ctrl_down) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    return CallWindowProcW(self->m_origStartSearchProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK BrowserWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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


void BrowserWindow::HandleOleDragOver(POINT screen_pt, bool can_accept) {
    if (!m_hwnd || m_isFullscreen) return;
    if (!can_accept) {
        HandleOleDragLeave();
        return;
    }
    POINT cpt = screen_pt;
    ScreenToClient(m_hwnd, &cpt);
    const auto hit = m_renderer.HitTestPoint(static_cast<float>(cpt.x), static_cast<float>(cpt.y));
    const HitRegion highlight = (hit.kind == HitKind::NewTab || hit.kind == HitKind::StartAddQuickLink) ? hit : HitRegion{};
    if (highlight.kind != m_hover.kind || highlight.index != m_hover.index) {
        const HitRegion prev = m_hover;
        m_hover = highlight;
        StartTabAnimTimer();
        InvalidateHoverTransition(prev, m_hover);
    }
}

void BrowserWindow::HandleOleDragLeave() {
    if (m_hover.kind != HitKind::None) {
        const HitRegion prev = m_hover;
        m_hover = {};
        InvalidateChromeRect(prev.rect, 12);
    }
}

void BrowserWindow::HandleDroppedUrl(const std::wstring& url, POINT screen_pt) {
    if (url.empty() || !m_tabs || !m_hwnd) return;
    POINT cpt = screen_pt;
    ScreenToClient(m_hwnd, &cpt);
    const auto hit = m_renderer.HitTestPoint(static_cast<float>(cpt.x), static_cast<float>(cpt.y));
    const bool on_start_add = (hit.kind == HitKind::StartAddQuickLink) ||
        (m_tabs->IsActiveTabNativeStart() && hit.kind == HitKind::StartQuickLink);
    if (on_start_add) {
        if (static_cast<int>(m_config.quick_links.size()) >= kMaxStartQuickLinks) {
            ShowToast(L"Start Page shortcut limit (16) reached.");
            return;
        }
        const std::string u8 = WideToUtf8(url);
        const std::wstring title = Utf8ToWide(DeriveShortcutTitleFromUrl(u8));
        m_config.quick_links.push_back({title, url});
        m_config.quick_links_customized = true;
        ScheduleConfigSave();
        RebuildQuickLinkIcons();
        m_renderer.MarkHitsDirty();
        StartTabAnimTimer();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        ShowToast(L"Added shortcut: " + title);
        return;
    }
    m_tabs->CreateTab(url, true, false);
    ShowToast(L"Opened dropped link in a new tab.");
}

void BrowserWindow::HandleDroppedFiles(const std::vector<std::wstring>& paths, POINT screen_pt) {
    if (paths.empty() || !m_tabs) return;
    int opened = 0;
    for (const auto& path : paths) {
        if (opened >= 8) break;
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
            if (opened == 0 && paths.size() == 1 && ToLowerAscii(path_u8).ends_with(".url")) {
                HandleDroppedUrl(Utf8ToWide(target_url), screen_pt);
                return;
            }
            m_tabs->CreateTab(Utf8ToWide(target_url), opened == 0, false);
            ++opened;
        }
    }
    if (opened > 0) {
        ShowToast(opened == 1 ? L"Opened dropped file in a new tab." : L"Opened dropped files in new tabs.");
    }
}

} // namespace browsebai
