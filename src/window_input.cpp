#include "browser_window.hpp"
#include <shellapi.h>
#include "window_dialogs.hpp"
#include <cmath>

namespace browsebai {

bool BrowserWindow::HandleAccelerator(UINT vk, bool ctrl, bool shift) {
    if (vk == VK_F11) { SetFullscreenMode(!m_isFullscreen); return true; }
    if (vk == VK_F3 && m_findBar.IsVisible() && m_tabs) { if (shift) m_tabs->FindPrevInActiveTab(); else m_tabs->FindNextInActiveTab(); return true; }
    if (vk == VK_F5 && m_tabs) { m_tabs->ReloadOrStop(); return true; }
    if (vk == VK_F6 && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
    if (vk == VK_ESCAPE && m_findBar.IsVisible()) { CloseFindBar(); return true; }
    if (vk == VK_ESCAPE && m_tabs && m_tabs->IsLinkPreviewOpen()) { m_tabs->CloseLinkPreviewModal(); return true; }
    if (vk == VK_ESCAPE && m_mruStrip.IsVisible()) { KillTimer(m_hwnd, kMruCtrlTimerId); m_mruStrip.Hide(); return true; }
    if (vk == VK_ESCAPE && shift && !ctrl && !m_isFullscreen && m_tabs) { m_tabs->OpenOrFocusInternalTab(kTasksUrlW); return true; }
    if (!ctrl && (GetKeyState(VK_MENU) & 0x8000) && m_tabs) {
        if (vk == VK_LEFT) { m_tabs->GoBack(); return true; }
        if (vk == VK_RIGHT) { m_tabs->GoForward(); return true; }
        if (vk == VK_HOME) { m_tabs->NavigateActive(m_config.home_url); FocusNewTabSearch(); return true; }
        if (vk == 'R') { m_tabs->ToggleActiveTabReaderMode(); return true; }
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
        FocusNewTabSearch();
        return true;
    }
    if (vk == 'N' && !shift) { LaunchNewWindow(); return true; }
    if (vk == 'P' && !shift) { m_tabs->ShowPrintDialog(); return true; }
    if (vk == 'U' && !shift) { m_tabs->ViewPageSource(); return true; }
    if (vk == 'U' && shift) {
        const bool on = m_tabs->ToggleActiveSiteCopyUnlock();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        ShowToast(on ? L"Copy & paste unlocked for this site." : L"Copy & paste unlock disabled for this site.");
        m_tabs->PushSnapshotToInternalTabs();
        return true;
    }
    if (vk == 'V' && shift && !m_isFullscreen) {
        m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
        LayoutControls(); InvalidateAllChrome(); return true;
    }
    if (vk == 'Y' && shift && !m_isFullscreen) { ToggleVerticalTabs(); return true; }
    if (vk == VK_DELETE && shift) {
        m_tabs->ClearBrowsingDataNow([this, alive = m_alive](bool ok) {
            if (!alive->load(std::memory_order_acquire)) return;
            m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history." : L"Could not clear browsing data.";
            ShowToast(m_bannerNotice);
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        });
        return true;
    }
    if (vk == 'T' && shift) return m_tabs->ReopenClosedTab();
    if (vk == 'T' && !shift) {
        m_tabs->CreateTab(m_config.home_url, true, false);
        FocusNewTabSearch();
        return true;
    }
    if (vk == 'W' && !shift) { m_tabs->CloseTab(m_tabs->ActiveIndex()); return true; }
    if (vk == 'F' && !shift && !m_isFullscreen) { OpenFindBar(); return true; }
    if (vk == 'L' && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
    if (((vk == 'K' && !shift) || (vk == 'A' && shift)) && !m_isFullscreen) { OpenQuickSwitcher(); return true; }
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
    if (vk == 'D' && !shift) { m_tabs->ToggleActiveTabBookmark(); RebuildBookmarkIcons(); LayoutControls(); return true; }
    if (vk == VK_OEM_COMMA && !m_isFullscreen) { m_tabs->OpenOrFocusInternalTab(kSettingsUrlW); return true; }
    if (vk == VK_OEM_2 && !shift && !m_isFullscreen) { OpenAnchoredToolbarFlyout("shortcuts"); return true; }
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
        const float sc = m_renderer.Metrics().scale;
        const uint32_t acc = GetAccentPalette(m_config.accent_color).rgb;
        m_mruStrip.ShowOrStep(m_hInst, m_hwnd, sc, acc, m_tabs->BuildMruTabList(), shift);
        if (m_hwnd) SetTimer(m_hwnd, kMruCtrlTimerId, 30, nullptr);
        return true;
    }
    return false;
}

LRESULT BrowserWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg >= WM_APP) {
        LRESULT app_res = 0;
        if (HandleAsyncAppMessage(msg, wp, lp, app_res)) return app_res;
    }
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
                    const std::string norm = NormalizeShellLaunchTarget(WideToUtf8(url));
                    m_tabs->CreateTab(norm.empty() ? url : Utf8ToWide(norm), true, false);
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
            UpdateMonitorRefreshHz();
            m_hasLastUrlEditRect = false;
            m_hasLastVertFilterRect = false;
            m_hasLastStartSearchRect = false;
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
                if (m_hover.kind == HitKind::StartSearch || m_hover.kind == HitKind::UrlBar) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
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

        case WM_POWERBROADCAST: {
            if ((wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) && m_hwnd) {
                PostMessageW(m_hwnd, WM_APP_NETWORK_CHANGED, 0, 0);
            }
            return TRUE;
        }

        case WM_ACTIVATE: {
            m_isWindowActive = (LOWORD(wp) != WA_INACTIVE);
            if (m_isWindowActive && m_externalFullscreen) {
                m_externalFullscreen = false;
                SetHostEcoQoS(false);
                if (m_tabs) m_tabs->SetWindowMinimized(false);
            }
            UpdateStartSnowTimer();
            break;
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
                    m_navAnim = {};
                    if (m_snowTimerActive) {
                        KillTimer(m_hwnd, kStartSnowTimerId);
                        m_snowTimerActive = false;
                    }
                    if (m_dlBadgeTimerActive) {
                        KillTimer(m_hwnd, kDownloadBadgeTimerId);
                        m_dlBadgeTimerActive = false;
                    }
                    SetDragTimerPrecision(false);
                    if (m_tabAnimActive) {
                        KillTimer(m_hwnd, kTabAnimTimerId);
                        m_tabAnimActive = false;
                        m_tabAnimIntervalMs = 0;
                    }
                    KillTimer(m_hwnd, kMruCtrlTimerId);
                    KillTimer(m_hwnd, kHoverWakeTimerId);
                    KillTimer(m_hwnd, kRamPollTimerId);
                    KillTimer(m_hwnd, kRamBurstTimerId);
                    KillTimer(m_hwnd, kRamFlashTimerId);
                    KillTimer(m_hwnd, TabManager::kSnapshotFlushTimerId);
                    m_ramTrimFlash = false;
                    m_externalFullscreen = false;
                    m_hoverWakeTabId = -1;
                    m_mruStrip.Hide();
                    m_mruStrip.TrimResources();
                    m_appMenu.Hide();
                    m_appMenu.TrimResources();
                    m_autoPopup.Hide();
                    m_autoPopup.TrimResources();
                    m_tabHoverCard.Hide();
                    m_tabHoverCard.TrimResources();
                    m_ctxMenu.Hide();
                    m_ctxMenu.TrimResources();
                    m_quickSwitcher.Hide();
                    m_quickSwitcher.TrimResources();
                    CloseFindBar();
                    m_findBar.TrimResources();
                    m_toast.Hide();
                    m_toast.TrimResources();
                    SyncStartSearchEditVisibility();
                    if (m_tabs) { m_tabs->CloseExtensionPopup(); m_tabs->CloseLinkPreviewModal(); }
                    UpdateHoverPreview(L"");
                    m_autoPoolCache.clear();
                    m_autoPoolCache.shrink_to_fit();
                    m_autoPoolDirty = true;
                    m_renderer.ReleaseOffscreenStrips();
                    m_renderer.ReleaseStartWallpaper();
                    m_renderer.TrimCaches();
                    TrimSharedGpuMemory();
                    if (m_tabs) m_tabs->SetWindowMinimized(true);
                    if (!m_config.boost_mode) {
                        SetHostEcoQoS(true);
                        TrimHostWorkingSet();
                    }
                }
                return 0;
            }
            if (m_isMinimized) {
                m_isMinimized = false;
                m_externalFullscreen = false;
                SetHostEcoQoS(false);
                if (m_tabs) m_tabs->SetWindowMinimized(false);
                if (!m_config.start_wallpaper_path.empty() && m_renderer.NeedsStartWallpaperDecode(m_config.start_wallpaper_path)) {
                    StartWallpaperDecodeAsync();
                }
                RefreshCachedRamMbAsync();
                SetTimer(m_hwnd, kRamPollTimerId, 5000, nullptr);
                UpdateLoadingTimer();
                UpdateStartSnowTimer();
                if (m_tabs) {
                    const auto* dl = m_tabs->LatestDownload();
                    if (dl && dl->status == DownloadStatus::Completed &&
                        ShouldShowDownloadDoneBadge(dl->completed_at_ms, GetTickCount64())) {
                        SetTimer(m_hwnd, kDownloadBadgeTimerId, 50, nullptr);
                        m_dlBadgeTimerActive = true;
                    }
                }
            }
            LayoutControls();
            RepositionFindBar();
            InvalidateAllChrome();
            return 0;

        case WM_MOVE:
            HideAutocomplete();
            UpdateHoverPreview(L"");
            RepositionFindBar();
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
                m_vertTabScrollTargetY = std::clamp(m_vertTabScrollTargetY - static_cast<float>(delta) * 0.55f, 0.0f, max_v);
                StartTabAnimTimer(16);
                return 0;
            }
            const int h_tab_h = static_cast<int>(std::lround((m_config.compact_mode ? 30.0f : 34.0f) * m_renderer.Metrics().scale));
            if (!m_config.vertical_tabs_enabled && pt.y >= 0 && pt.y < h_tab_h) {
                const float max_scroll = m_renderer.MaxTabScrollX(rc.right - rc.left, m_tabs.get());
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                m_tabScrollTargetX = std::clamp(m_tabScrollTargetX - static_cast<float>(delta) * 0.65f, 0.0f, max_scroll);
                StartTabAnimTimer(16);
                return 0;
            }
            break;
        }

        case WM_LBUTTONDOWN: {
            m_tabHoverCard.Hide();
            m_ctxMenu.Hide();
            KillTimer(m_hwnd, kMruCtrlTimerId);
            KillTimer(m_hwnd, kHoverWakeTimerId);
            m_hoverWakeTabId = -1;
            m_mruStrip.Hide();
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
            if (hit.kind == HitKind::None && ActiveSearchEdit() != nullptr) {
                SetFocus(m_hwnd);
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
                m_dragQlPointerX = px;
                m_dragQlPointerY = py;
                m_dragQlGrabOffsetX = std::clamp(px - hit.rect.left, 0.0f, std::max<float>(1.0f, hit.rect.right - hit.rect.left));
                m_dragQlGrabOffsetY = std::clamp(py - hit.rect.top, 0.0f, std::max<float>(1.0f, hit.rect.bottom - hit.rect.top));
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
                        ++m_config.bookmarks_gen;
                        m_dragBookmarkIndex = dest;
                        RebuildBookmarkIcons();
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
                if (!m_isDraggingQuickLink && qd >= 3.0f * m_renderer.Metrics().scale) {
                    m_isDraggingQuickLink = true;
                    m_lastDragPaintSec = 0.0;
                    m_lastTabAnimSec = QueryNowSec();
                    SetDragTimerPrecision(true);
                    StartTabAnimTimer(8);
                }
                if (m_isDraggingQuickLink) {
                    m_dragQlPointerX = px;
                    m_dragQlPointerY = py;
                    const double now_s = QueryNowSec();
                    if (m_lastDragPaintSec > 0.0 && (now_s - m_lastDragPaintSec) < 0.004) {
                        StartTabAnimTimer(8);
                        return 0;
                    }
                    const float dt = (m_lastTabAnimSec > 0.0)
                        ? static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.001, 0.05))
                        : 0.004f;
                    m_lastDragPaintSec = now_s;
                    m_lastTabAnimSec = now_s;
                    auto rs = BuildRenderState();
                    const int dest_cand = m_renderer.QuickLinkDropIndexForPoint(rs, px, py);
                    if (dest_cand >= 0 && dest_cand != m_dragQuickLinkIndex &&
                        dest_cand < static_cast<int>(m_config.quick_links.size()) &&
                        m_dragQuickLinkIndex < static_cast<int>(m_config.quick_links.size())) {
                        auto item = std::move(m_config.quick_links[static_cast<size_t>(m_dragQuickLinkIndex)]);
                        m_config.quick_links.erase(m_config.quick_links.begin() + m_dragQuickLinkIndex);
                        const int dest = ClampReorderIndex(m_config.quick_links.size() + 1, dest_cand);
                        m_config.quick_links.insert(m_config.quick_links.begin() + dest, std::move(item));
                        if (m_dragQuickLinkIndex < static_cast<int>(m_quickLinkIcons.size()) &&
                            dest < static_cast<int>(m_quickLinkIcons.size())) {
                            auto icon_item = std::move(m_quickLinkIcons[static_cast<size_t>(m_dragQuickLinkIndex)]);
                            m_quickLinkIcons.erase(m_quickLinkIcons.begin() + m_dragQuickLinkIndex);
                            m_quickLinkIcons.insert(m_quickLinkIcons.begin() + dest, std::move(icon_item));
                        }
                        m_dragQuickLinkIndex = dest;
                        rs.drag_ql_index = dest;
                        m_config.quick_links_customized = true;
                        ScheduleConfigSave();
                    }
                    m_renderer.StepTabAnimations(rs, dt);
                    m_renderer.RebuildHitRegions(rs);
                    InvalidateAllChrome();
                    UpdateWindow(m_hwnd);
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
                        m_lastShowDetachCue = false;
                        SetDragTimerPrecision(false);
                        if (GetCapture() == m_hwnd) ReleaseCapture();
                        POINT drop_pt{static_cast<LONG>(px), static_cast<LONG>(py)};
                        ClientToScreen(m_hwnd, &drop_pt);
                        if (auto detached = m_tabs->DetachTab(detach_idx)) {
                            if (BrowserWindow* target_win = FindTabDropTargetWindow(this, drop_pt)) {
                                target_win->AcceptDroppedTab(std::move(detached), drop_pt);
                            } else {
                                const bool priv = detached->is_private;
                                LaunchNewWindow(L"", priv, std::move(detached), &drop_pt);
                                ShowToast(L"Moved tab to a new window.");
                            }
                        }
                        m_renderer.RebuildHitRegions(BuildRenderState());
                        InvalidateAllChrome();
                        return 0;
                    }
                    m_dragNeedsFlush = true;
                    const double now_s = QueryNowSec();
                    if (m_lastDragPaintSec > 0.0 && (now_s - m_lastDragPaintSec) < 0.004) {
                        StartTabAnimTimer(8);
                        return 0;
                    }
                    const float dt = (m_lastTabAnimSec > 0.0)
                        ? static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.001, 0.05))
                        : 0.004f;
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
                    if (rs.show_detach_cue || m_lastShowDetachCue) {
                        m_lastShowDetachCue = rs.show_detach_cue;
                        InvalidateAllChrome();
                    } else {
                        InvalidateTabStrip();
                    }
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
            if (ShouldSkipHoverHitTest(hover_now_s, m_lastHoverHitSec, 0.004)) {
                return 0;
            }
            m_lastHoverHitSec = hover_now_s;
            const auto hit = m_renderer.HitTestPoint(px, py);
            if (hit.kind != m_hover.kind || hit.index != m_hover.index) {
                const HitRegion prev_hover = m_hover;
                m_hover = hit;
                if (hit.kind == HitKind::Tab && !m_isDraggingTab && m_tabs && hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                    UpdateTooltipText(L"");
                    const auto& t = m_tabs->Tabs()[static_cast<size_t>(hit.index)];
                    const uint32_t acc_rgb = GetAccentPalette(m_config.accent_color).rgb;
                    const auto st_info = DescribeTabHoverStatus(
                        hit.index == m_tabs->ActiveIndex(), t->is_discarded, t->is_suspended,
                        t->is_pinned, t->is_private, t->is_playing_audio, t->is_muted, acc_rgb, t->low_mem_target);
                    TabHoverCardData card;
                    card.title = t->title.empty() ? L"New Tab" : t->title;
                    const std::string& host_ref = t->cached_page_host;
                    const std::string host = !host_ref.empty() ? host_ref : ExtractHost(WideToUtf8(t->url));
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
                    if (ShouldHoverWakeTab(t->is_suspended, t->is_discarded, hit.index == m_tabs->ActiveIndex(), t->is_native_start)) {
                        m_hoverWakeTabId = t->id;
                        SetTimer(m_hwnd, kHoverWakeTimerId, ComputeHoverWakeDelayMs(m_config.boost_mode), nullptr);
                    } else if (m_hoverWakeTabId != -1) {
                        KillTimer(m_hwnd, kHoverWakeTimerId);
                        m_hoverWakeTabId = -1;
                    }
                } else {
                    if (m_hoverWakeTabId != -1) {
                        KillTimer(m_hwnd, kHoverWakeTimerId);
                        m_hoverWakeTabId = -1;
                    }
                    m_tabHoverCard.Hide();
                    if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 && hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    const auto& bm = m_config.bookmarks[static_cast<size_t>(hit.index)];
                    std::wstring tip = bm.title + L" (" + bm.url + L")";
                    UpdateTooltipText(tip.c_str());
                } else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                    std::wstring tip = m_pinnedBadges[static_cast<size_t>(hit.index)].name + L" (Click to open, Right-click for options)";
                    UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::RamBadge && m_tabs) {
                        size_t sleeping = 0;
                        for (const auto& tb : m_tabs->Tabs()) {
                            if (tb && (tb->is_suspended || tb->is_discarded)) ++sleeping;
                        }
                        const std::wstring tip = Utf8ToWide(FormatRamBadgeTooltip(m_cachedRamMb, m_tabs->Tabs().size(), sleeping));
                        UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::ProfileSwitcher) {
                        const std::wstring tip = L"Profile: " + (m_profileName.empty() ? std::wstring(L"Default") : Utf8ToWide(m_profileName))
                            + L" (Click to switch or manage isolated profiles)";
                        UpdateTooltipText(tip.c_str());
                    } else if (hit.kind == HitKind::ShieldToggle && m_tabs) {
                        const bool seen_on = (m_config.seen_block_stories || m_config.seen_block_messages || m_config.seen_block_typing);
                        UpdateTooltipText(seen_on ? L"Tools & Social Seen Blocker (Active)" : L"Tools & Social Seen Blocker");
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
                InvalidateHoverTransition(prev_hover, hit);
            }
            return 0;
        }

        case WM_CAPTURECHANGED: {
            const bool had_cue = m_lastShowDetachCue;
            SetDragTimerPrecision(false);
            m_dragNeedsFlush = false;
            m_lastShowDetachCue = false;
            m_pressedKind = HitKind::None;
            m_pressedIndex = -1;
            m_dragTabIndex = -1;
            m_dragBookmarkIndex = -1;
            m_dragQuickLinkIndex = -1;
            m_isDraggingTab = false;
            m_isDraggingSplit = false;
            m_isDraggingBookmark = false;
            m_isDraggingQuickLink = false;
            if (had_cue) InvalidateAllChrome();
            return 0;
        }

        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            UpdateTooltipText(L"");
            if (m_hoverWakeTabId != -1) {
                KillTimer(m_hwnd, kHoverWakeTimerId);
                m_hoverWakeTabId = -1;
            }
            m_tabHoverCard.Hide();
            if (m_hover.kind != HitKind::None) {
                const HitRegion prev_hover = m_hover;
                m_hover = {};
                InvalidateChromeRect(prev_hover.rect, 12);
            }
            return 0;

        case WM_RBUTTONUP: {
            if (m_isFullscreen || !m_tabs) return 0;
            const auto rhit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            if (rhit.kind == HitKind::RamBadge) {
                HandleInternalUiAction("trim_ram_now", "");
                return 0;
            }
            HandleRightClickContextMenu(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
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
                FocusNewTabSearch();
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
                FocusNewTabSearch();
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            const bool was_dragging_tab = m_isDraggingTab;
            const int release_tab_idx = m_dragTabIndex;
            const bool was_dragging_ql = m_isDraggingQuickLink;
            const bool had_cue = m_lastShowDetachCue;
            const bool was_dragging = m_isDraggingTab || m_isDraggingSplit || m_isDraggingBookmark || m_isDraggingQuickLink;
            m_pressedKind = HitKind::None;
            m_pressedIndex = -1;
            m_dragTabIndex = -1;
            m_dragBookmarkIndex = -1;
            m_dragQuickLinkIndex = -1;
            m_isDraggingTab = false;
            m_isDraggingSplit = false;
            m_isDraggingBookmark = false;
            m_isDraggingQuickLink = false;
            m_dragNeedsFlush = false;
            m_lastShowDetachCue = false;
            SetDragTimerPrecision(false);
            if (GetCapture() == m_hwnd) ReleaseCapture();
            if (was_dragging) {
                if (was_dragging_tab && m_tabs && m_tabs->Tabs().size() > 1 &&
                    release_tab_idx >= 0 && release_tab_idx < static_cast<int>(m_tabs->Tabs().size())) {
                    POINT drop_pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    ClientToScreen(m_hwnd, &drop_pt);
                    if (BrowserWindow* target_win = FindTabDropTargetWindow(this, drop_pt)) {
                        if (auto detached = m_tabs->DetachTab(release_tab_idx)) {
                            target_win->AcceptDroppedTab(std::move(detached), drop_pt);
                        }
                    }
                }
                m_renderer.RebuildHitRegions(BuildRenderState());
                StartTabAnimTimer(16);
                if (had_cue || was_dragging_ql) InvalidateAllChrome();
                else InvalidateTabStrip();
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
            else if (hit.kind == HitKind::NewTab && m_tabs) {
                m_tabs->CreateTab(m_config.home_url, true, false);
                FocusNewTabSearch();
            }
            else if (hit.kind == HitKind::SidebarCollapse) ToggleSidebarCollapsed();
            else if ((hit.kind == HitKind::TabScrollLeft || hit.kind == HitKind::TabScrollRight) && m_tabs) {
                RECT wrc{}; GetClientRect(m_hwnd, &wrc);
                const float max_s = m_renderer.MaxTabScrollX(wrc.right - wrc.left, m_tabs.get());
                const float step = (hit.kind == HitKind::TabScrollLeft ? -180.0f : 180.0f) * m_renderer.Metrics().scale;
                m_tabScrollTargetX = ComputeTabStripScrollStep(m_tabScrollTargetX, step, max_s);
                StartTabAnimTimer(16);
                m_renderer.MarkHitsDirty(); InvalidateAllChrome();
            }
            else if (hit.kind == HitKind::TabClose && m_tabs) m_tabs->CloseTab(hit.index);
            else if (hit.kind == HitKind::TabMute && m_tabs) m_tabs->ToggleTabMute(hit.index);
            else if (hit.kind == HitKind::Tab && m_tabs) m_tabs->ActivateTab(hit.index);
            else if (hit.kind == HitKind::Back && m_tabs) m_tabs->GoBack();
            else if (hit.kind == HitKind::Forward && m_tabs) m_tabs->GoForward();
            else if (hit.kind == HitKind::Reload && m_tabs) m_tabs->ReloadOrStop();
            else if (hit.kind == HitKind::Home && m_tabs) { m_tabs->NavigateActive(kNewTabUrlW); FocusNewTabSearch(); }
            else if (hit.kind == HitKind::CopyUrl && m_tabs && m_tabs->ActiveTab() && !m_tabs->ActiveTab()->url.empty()) {
                CopyTextToClipboard(m_hwnd, m_tabs->ActiveTab()->url);
                m_sounds.Play(UiSoundKind::Click);
                ShowToast(L"Copied URL to clipboard.");
            }
            else if (hit.kind == HitKind::ZoomReset && m_tabs) { m_tabs->ResetZoom(); LayoutControls(); }
            else if (hit.kind == HitKind::BoostToggle) { HandleInternalUiAction("toggle_boost_mode", m_config.boost_mode ? "0" : "1"); }
            else if (hit.kind == HitKind::RamBadge && m_tabs) { m_sounds.Play(UiSoundKind::Click); m_tabs->OpenOrFocusInternalTab(kTasksUrlW); }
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

            } else if (hit.kind == HitKind::ProfileSwitcher) {
                m_sounds.Play(UiSoundKind::Click);
                ShowProfileSwitcherAt(hit.rect);
            } else if (hit.kind == HitKind::AppMenu) {
                m_sounds.Play(UiSoundKind::Click);
                ShowAppMenuAt(hit.rect);
            } else if (hit.kind == HitKind::StartSearch) {
                FocusStartSearchEdit();
            } else if (hit.kind == HitKind::UrlBar && m_urlEdit) {
                FocusUrlEdit();

            } else if (hit.kind == HitKind::StartQuickLink && m_tabs && hit.index >= 0 &&
                       hit.index < static_cast<int>(m_config.quick_links.size())) {
                m_tabs->NavigateActive(m_config.quick_links[static_cast<size_t>(hit.index)].url);
            } else if (hit.kind == HitKind::StartAddQuickLink) {
                m_editingBookmarkIndex = -1;
                ShowAddQuickLinkPopup();
            } else if (hit.kind == HitKind::StartRecentTabs && m_tabs) {
                m_sounds.Play(UiSoundKind::Click);
                m_tabs->OpenOrFocusInternalTab(kHistoryUrlW);
            } else if (hit.kind == HitKind::ShieldToggle && m_tabs) {
                POINT anc{static_cast<LONG>(hit.rect.right), static_cast<LONG>(hit.rect.bottom + 4.0f)};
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

        case WM_CHAR: {
            const uint32_t ch = static_cast<uint32_t>(wp);
            if (IsPrintableStartSearchChar(ch) && m_tabs &&
                ShouldFocusStartSearchOnNewTab(m_tabs->IsActiveTabNativeStart(), m_tabs->HasSplitView(), m_isFullscreen) &&
                m_startSearchEdit && ActiveSearchEdit() == nullptr &&
                (!m_vertFilterEdit || GetFocus() != m_vertFilterEdit)) {
                FocusStartSearchEdit();
                PostMessageW(m_startSearchEdit, WM_CHAR, wp, lp);
                return 0;
            }
            break;
        }

        case WM_COMMAND: {
            const int cid = LOWORD(wp);
            const int code = HIWORD(wp);
            if (cid == kUrlEditId) {
                if (code == EN_CHANGE) UpdateAutocomplete();
                else if (code == EN_SETFOCUS) { SyncUrlEditVisibility(); InvalidateAllChrome(); }
                else if (code == EN_KILLFOCUS) { HideAutocomplete(); SyncUrlEditVisibility(); InvalidateAllChrome(); }
            } else if (cid == kStartSearchEditId) {
                if (code == EN_CHANGE) UpdateAutocomplete();
                else if (code == EN_SETFOCUS) { SyncStartSearchEditVisibility(); InvalidateAllChrome(); }
                else if (code == EN_KILLFOCUS) { HideAutocomplete(); SyncStartSearchEditVisibility(); InvalidateAllChrome(); }
            } else if (cid == kVertFilterEditId) {
                if (code == EN_CHANGE && m_vertFilterEdit) {
                    wchar_t buf[256]{};
                    GetWindowTextW(m_vertFilterEdit, buf, 256);
                    m_vertTabFilter = buf;
                    m_vertTabScrollY = 0.0f;
        m_vertTabScrollTargetY = 0.0f;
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
            SetTextColor(hdc, m_editTextColor);
            if (ctrl == m_vertFilterEdit && m_filterBgBrush) {
                SetBkColor(hdc, m_editBgColor);
                return reinterpret_cast<LRESULT>(m_filterBgBrush.Get());
            }
            if (ctrl == m_startSearchEdit && m_startSearchBgBrush) {
                SetBkColor(hdc, m_startSearchBgColor);
                return reinterpret_cast<LRESULT>(m_startSearchBgBrush.Get());
            }
            SetBkColor(hdc, m_editBgColor);
            return reinterpret_cast<LRESULT>(m_editBgBrush.Get());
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
                QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
                const bool ext_fs = SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
                    ShouldPauseForExternalFullscreen(static_cast<int>(quns), m_isWindowActive, m_isMinimized, m_config.boost_mode);
                if (ext_fs != m_externalFullscreen) {
                    m_externalFullscreen = ext_fs;
                    SetHostEcoQoS(ext_fs);
                    m_tabs->SetWindowMinimized(ext_fs);
                    UpdateStartSnowTimer();
                }
                if (!m_config.boost_mode) {
                    MEMORYSTATUSEX mem_st{};
                    mem_st.dwLength = sizeof(mem_st);
                    const uint32_t load_pct = GlobalMemoryStatusEx(&mem_st) ? static_cast<uint32_t>(mem_st.dwMemoryLoad) : 0u;
                    const uint64_t now_ms = GetTickCount64();
                    if (ShouldAutoTrimHostUnderRamPressure(load_pct, now_ms, m_lastAutoTrimMs)) {
                        m_lastAutoTrimMs = now_ms;
                        m_renderer.TrimCaches();
                        TrimSharedGpuMemory();
                        TrimHostWorkingSet();
                        if (!m_isMinimized && m_hwnd) {
                            SetTimer(m_hwnd, kRamBurstTimerId, 1500, nullptr);
                        }
                    }
                }
            } else if (wp == kRamPollTimerId) {
                if (!m_isMinimized) {
                    RefreshCachedRamMbAsync();
                }
            } else if (wp == kRamBurstTimerId) {
                KillTimer(m_hwnd, kRamBurstTimerId);
                if (!m_isMinimized) {
                    RefreshCachedRamMbAsync();
                }
            } else if (wp == kRamFlashTimerId) {
                KillTimer(m_hwnd, kRamFlashTimerId);
                m_ramTrimFlash = false;
                D2D1_RECT_F rrc{};
                if (m_renderer.GetHitRect(HitKind::RamBadge, rrc)) {
                    InvalidateChromeRect(rrc, 8);
                }
            } else if (wp == TabManager::kSnapshotFlushTimerId) {
                KillTimer(m_hwnd, TabManager::kSnapshotFlushTimerId);
                if (m_tabs) m_tabs->FlushPendingSnapshot();
            } else if (wp == kLoadAnimTimerId) {
                const double now_s = QueryNowSec();
                const float dt = static_cast<float>(std::clamp(now_s - m_lastLoadAnimSec, 0.001, 0.05));
                m_lastLoadAnimSec = now_s;
                bool any_loading = false;
                if (m_tabs) {
                    for (const auto& t : m_tabs->Tabs()) {
                        if (t && t->is_loading) { any_loading = true; break; }
                    }
                }
                const bool active_loading = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
                const bool had_bar = (m_navAnim.progress > 0.0f || m_navAnim.alpha > 0.0f);
                const bool bar_anim = StepNavProgress(m_navAnim, active_loading, dt);
                if (any_loading) {
                    m_loadSpinDeg = std::fmod(m_loadSpinDeg + dt * 360.0f, 360.0f);
                }
                if (!bar_anim && !any_loading) {
                    KillTimer(m_hwnd, kLoadAnimTimerId);
                    m_loadTimerActive = false;
                    SyncAnimTimerPrecision();
                }
                if (had_bar && !bar_anim) {
                    m_renderer.ForceFullRepaint();
                }
                if (ShouldInvalidateLoadingBar(had_bar, bar_anim, active_loading)) {
                    InvalidateLoadingProgressBar();
                }
                if (any_loading) InvalidateTabStrip();
            } else if (wp == kConfigSaveTimerId) {
                FlushConfigSave();
            } else if (wp == kSuggestTimerId) {
                KillTimer(m_hwnd, kSuggestTimerId);
                const uint64_t gen = m_suggestGen;
                const std::string q = m_pendingSuggestQuery;
                if (q.size() >= 2 && ActiveSearchEdit() != nullptr) {
                    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, gen, q]() {
                        if (!alive->load(std::memory_order_acquire)) return;
                        PostOwnedMessage(hwnd, WM_APP_SUGGEST_READY, std::make_unique<WebSuggestPayload>(WebSuggestPayload{gen, q, FetchWebSearchSuggestions(q, 5)}), alive);
                    });
                }
            } else if (wp == kTabAnimTimerId) {
                const double now_s = QueryNowSec();
                const float dt = static_cast<float>(std::clamp(now_s - m_lastTabAnimSec, 0.001, 0.05));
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
                bool scroll_moving = false;
                const float next_sx = StepSmoothScroll(m_tabScrollX, m_tabScrollTargetX, dt, 24.0f);
                if (std::abs(next_sx - m_tabScrollX) > 0.01f) {
                    m_tabScrollX = next_sx;
                    rs_anim.tab_scroll_x = m_tabScrollX;
                    scroll_moving = (std::abs(m_tabScrollTargetX - m_tabScrollX) > 0.45f);
                    m_renderer.MarkHitsDirty();
                }
                const float next_sy = StepSmoothScroll(m_vertTabScrollY, m_vertTabScrollTargetY, dt, 24.0f);
                if (std::abs(next_sy - m_vertTabScrollY) > 0.01f) {
                    m_vertTabScrollY = next_sy;
                    rs_anim.vert_tab_scroll_y = m_vertTabScrollY;
                    scroll_moving = scroll_moving || (std::abs(m_vertTabScrollTargetY - m_vertTabScrollY) > 0.45f);
                    m_renderer.MarkHitsDirty();
                }
                const bool tabs_moving = m_renderer.StepTabAnimations(rs_anim, dt);
                const bool on_start_page = (m_tabs && m_tabs->IsActiveTabNativeStart());
                if (m_isDraggingTab || m_isDraggingQuickLink || scroll_moving || (tabs_moving && on_start_page)) {
                    m_renderer.RebuildHitRegions(rs_anim);
                }
                if (!tabs_moving && !sidebar_moving && !update_moving && !scroll_moving && !m_isDraggingTab && !m_isDraggingQuickLink) {
                    KillTimer(m_hwnd, kTabAnimTimerId);
                    m_tabAnimActive = false;
                    m_tabAnimIntervalMs = 0;
                    SyncAnimTimerPrecision();
                }
                if (sidebar_moving || update_moving || m_isDraggingQuickLink || (scroll_moving && m_config.vertical_tabs_enabled)) {
                    InvalidateAllChrome();
                } else if (tabs_moving && on_start_page && (m_hover.kind == HitKind::StartQuickLink || m_hover.kind == HitKind::StartSearch || m_hover.kind == HitKind::StartAddQuickLink || m_hover.kind == HitKind::StartRecentTabs)) {
                    InvalidateChromeRect(m_hover.rect, 14);
                } else {
                    const bool hover_in_nav = (m_hover.kind != HitKind::None && m_hover.kind != HitKind::Tab && m_hover.kind != HitKind::TabClose && m_hover.kind != HitKind::TabMute);
                    if (tabs_moving && hover_in_nav) {
                        InvalidateChromeRect(m_hover.rect, 12);
                    }
                    if (scroll_moving || m_isDraggingTab || !hover_in_nav) {
                        InvalidateTabStrip();
                    }
                }
            } else if (wp == kStartSnowTimerId) {
                const bool on_start = (m_tabs && m_tabs->IsActiveTabNativeStart() && !m_tabs->HasSplitView());
                const bool effect_on = (ResolveSnowParticleCount(m_config.snow_intensity) > 0);
                if (!ShouldAnimateStartBgEffect(on_start, m_isMinimized, m_isFullscreen, m_isWindowActive, effect_on)) {
                    KillTimer(m_hwnd, kStartSnowTimerId);
                    m_snowTimerActive = false;
                } else {
                    const double now_s = QueryNowSec();
                    const float dt = static_cast<float>(std::clamp(now_s - m_lastSnowAnimSec, 0.001, 0.05));
                    m_lastSnowAnimSec = now_s;
                    m_snowElapsedSec += dt;
                    m_renderer.StepStartSnow(dt, m_snowElapsedSec, m_config.start_bg_preset, m_config.snow_intensity);
                    InvalidateStartPageArea();
                }
            } else if (wp == kDownloadBadgeTimerId) {
                const auto* dl = m_tabs ? m_tabs->LatestDownload() : nullptr;
                const bool keep = (dl && dl->status == DownloadStatus::Completed &&
                                   ShouldShowDownloadDoneBadge(dl->completed_at_ms, GetTickCount64()));
                if (!keep) {
                    KillTimer(m_hwnd, kDownloadBadgeTimerId);
                    m_dlBadgeTimerActive = false;
                }
                D2D1_RECT_F dl_rc{};
                if (m_renderer.GetHitRect(HitKind::Downloads, dl_rc)) {
                    InvalidateChromeRect(dl_rc, 4);
                } else {
                    InvalidateAllChrome();
                }
            } else if (wp == kAutoRefreshTimerId) {
                if (m_tabs && m_tabs->HasAutoRefreshTabs()) {
                    m_tabs->TickAutoRefresh();
                } else {
                    UpdateAutoRefreshTimer();
                }
            } else if (wp == kHoverWakeTimerId) {
                KillTimer(m_hwnd, kHoverWakeTimerId);
                const int wake_id = m_hoverWakeTabId;
                m_hoverWakeTabId = -1;
                if (wake_id != -1 && m_tabs && m_hover.kind == HitKind::Tab && !m_isDraggingTab) {
                    m_tabs->PreResumeTabById(wake_id);
                }
            } else if (wp == kMruCtrlTimerId) {
                if (!m_mruStrip.IsVisible()) {
                    KillTimer(m_hwnd, kMruCtrlTimerId);
                } else if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) == 0) {
                    KillTimer(m_hwnd, kMruCtrlTimerId);
                    const int chosen = m_mruStrip.CommitAndHide();
                    if (chosen >= 0 && m_tabs) m_tabs->ActivateTab(chosen);
                }
            }
            return 0;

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
                    m_tabs->ClearCacheOnExit([alive = m_alive, hwnd = m_hwnd](bool) {
                        if (alive->load(std::memory_order_acquire) && IsWindow(hwnd)) {
                            DestroyWindow(hwnd);
                        }
                    });
                    return 0;
                }
            }
            DestroyWindow(m_hwnd);
            return 0;

        case WM_DESTROY:
            if (m_alive) m_alive->store(false, std::memory_order_release);
            StopNetworkChangeMonitor();
            if (m_dropTarget) { RevokeDragDrop(m_hwnd); m_dropTarget.Reset(); }
            KillTimer(m_hwnd, kSuspendTimerId);
            KillTimer(m_hwnd, kRamPollTimerId);
            KillTimer(m_hwnd, kRamBurstTimerId);
            KillTimer(m_hwnd, kRamFlashTimerId);
            KillTimer(m_hwnd, TabManager::kSnapshotFlushTimerId);
            KillTimer(m_hwnd, kSuggestTimerId);
            KillTimer(m_hwnd, kHoverWakeTimerId);
            KillTimer(m_hwnd, kConfigSaveTimerId);
            if (m_loadTimerActive) KillTimer(m_hwnd, kLoadAnimTimerId);
            if (m_snowTimerActive) KillTimer(m_hwnd, kStartSnowTimerId);
            if (m_dlBadgeTimerActive) KillTimer(m_hwnd, kDownloadBadgeTimerId);
            SetDragTimerPrecision(false);
            if (m_tabAnimActive) KillTimer(m_hwnd, kTabAnimTimerId);
            if (m_autoRefreshTimerActive) KillTimer(m_hwnd, kAutoRefreshTimerId);
            if (m_hoverPreview) DestroyWindow(m_hoverPreview);
            if (m_qlAddWnd) DestroyWindow(m_qlAddWnd);
            m_appMenu.Hide();
            m_autoPopup.Hide();
            m_tabHoverCard.Hide();
            m_toast.Hide();
            KillTimer(m_hwnd, kMruCtrlTimerId);
            m_mruStrip.Hide();
            m_ctxMenu.Hide();
            m_quickSwitcher.Hide();
            m_findBar.Hide(false);
            m_tabs.reset();
            m_renderer.ReleaseResources();
            FlushConfigSave(AllOtherWindowsClosed(this));
            m_editBgBrush.Reset();
            m_filterBgBrush.Reset();
            m_startSearchBgBrush.Reset();
            m_hoverBgBrush.Reset();
            m_editFont.Reset();
            m_qlBgBrush.Reset();
            m_qlFieldBrush.Reset();
            m_qlBorderPen.Reset();
            m_qlTitleFont.Reset();
            m_qlLabelFont.Reset();
            return 0;

        case WM_NCDESTROY:
            SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
            m_hwnd = nullptr;
            RetireBrowserWindow(this);
            return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

} // namespace browsebai
