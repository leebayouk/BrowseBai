#include "browser_window.hpp"

namespace browsebai {

bool BrowserWindow::HandleAccelerator(UINT vk, bool ctrl, bool shift) {
    if (vk == VK_F11) { SetFullscreenMode(!m_isFullscreen); return true; }
    if (vk == VK_F5 && m_tabs) { m_tabs->ReloadOrStop(); return true; }
    if (vk == VK_F6 && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
    if (vk == VK_ESCAPE && m_mruStrip.IsVisible()) { KillTimer(m_hwnd, kMruCtrlTimerId); m_mruStrip.Hide(); return true; }
    if (vk == VK_ESCAPE && shift && !ctrl && !m_isFullscreen && m_tabs) { m_tabs->OpenOrFocusInternalTab(kTasksUrlW); return true; }
    if (!ctrl && (GetKeyState(VK_MENU) & 0x8000) && m_tabs) {
        if (vk == VK_LEFT) { m_tabs->GoBack(); return true; }
        if (vk == VK_RIGHT) { m_tabs->GoForward(); return true; }
        if (vk == VK_HOME) { m_tabs->NavigateActive(m_config.home_url); return true; }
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
        return true;
    }
    if (vk == 'N' && !shift) { LaunchNewWindow(); return true; }
    if (vk == 'P' && !shift) { m_tabs->ShowPrintDialog(); return true; }
    if (vk == 'U' && !shift) { m_tabs->ViewPageSource(); return true; }
    if (vk == 'V' && shift && !m_isFullscreen) {
        m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
        LayoutControls(); InvalidateAllChrome(); return true;
    }
    if (vk == 'Y' && shift && !m_isFullscreen) { ToggleVerticalTabs(); return true; }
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
    if (vk == 'L' && !m_isFullscreen && m_urlEdit) { FocusUrlEdit(); return true; }
    if (((vk == 'K' && !shift) || (vk == 'A' && shift)) && !m_isFullscreen) { OpenQuickSwitcher(); return true; }
    if (vk == 'C' && shift && m_tabs->ActiveTab()) {
        const std::string clean = StripTrackingParams(WideToUtf8(m_tabs->ActiveTab()->url));
        CopyTextToClipboard(m_hwnd, Utf8ToWide(clean));
        ShowToast(L"Copied clean link to clipboard.");
        return true;
    }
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
        const float sc = m_renderer.Metrics().scale;
        const uint32_t acc = GetAccentPalette(m_config.accent_color).rgb;
        m_mruStrip.ShowOrStep(m_hInst, m_hwnd, sc, acc, m_tabs->BuildMruTabList(), shift);
        if (m_hwnd) SetTimer(m_hwnd, kMruCtrlTimerId, 30, nullptr);
        return true;
    }
    return false;
}

LRESULT BrowserWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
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
            UpdateMonitorRefreshHz();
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

        case WM_SIZE:
            HideAutocomplete();
            if (wp == SIZE_MINIMIZED) {
                if (!m_isMinimized) {
                    m_isMinimized = true;
                    if (m_loadTimerActive) {
                        KillTimer(m_hwnd, kLoadAnimTimerId);
                        m_loadTimerActive = false;
                    }
                    SetDragTimerPrecision(false);
                    if (m_tabAnimActive) {
                        KillTimer(m_hwnd, kTabAnimTimerId);
                        m_tabAnimActive = false;
                        m_tabAnimIntervalMs = 0;
                    }
                    KillTimer(m_hwnd, kMruCtrlTimerId);
                    m_mruStrip.Hide();
                    m_appMenu.Hide();
                    if (m_tabs) m_tabs->CloseExtensionPopup();
                    UpdateHoverPreview(L"");
                    m_renderer.ReleaseOffscreenStrips();
                    m_renderer.TrimCaches();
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
                        t->is_pinned, t->is_private, t->is_playing_audio, t->is_muted, acc_rgb);
                    TabHoverCardData card;
                    card.title = t->title.empty() ? L"New Tab" : t->title;
                    const std::string host = ExtractHost(WideToUtf8(t->url));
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
                } else {
                    m_tabHoverCard.Hide();
                    if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 && hit.index < static_cast<int>(m_config.bookmarks.size())) {
                    const auto& bm = m_config.bookmarks[static_cast<size_t>(hit.index)];
                    std::wstring tip = bm.title + L" (" + bm.url + L")";
                    UpdateTooltipText(tip.c_str());
                } else if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                    std::wstring tip = m_pinnedBadges[static_cast<size_t>(hit.index)].name + L" (Click to open, Right-click for options)";
                    UpdateTooltipText(tip.c_str());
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
            m_tabHoverCard.Hide();
            if (m_hover.kind != HitKind::None) {
                const HitRegion prev_hover = m_hover;
                m_hover = {};
                InvalidateChromeRect(prev_hover.rect, 12);
            }
            return 0;

        case WM_RBUTTONUP: {
            if (m_isFullscreen || !m_tabs) return 0;
            const auto hit = m_renderer.HitTestPoint(static_cast<float>(GET_X_LPARAM(lp)),
                                                     static_cast<float>(GET_Y_LPARAM(lp)));
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(m_hwnd, &pt);
            const float sc = m_renderer.Metrics().scale;
            const uint32_t acc = GetAccentPalette(m_config.accent_color).rgb;

            if (hit.kind == HitKind::BookmarkBarItem && hit.index >= 0 &&
                hit.index < static_cast<int>(m_config.bookmarks.size())) {
                const int bm_idx = hit.index;
                std::vector<DarkContextMenuItem> items = {
                    {1, L"Open in New Tab", L"", false, false, false, false},
                    {2, L"Edit Bookmark...", L"", false, false, false, false},
                    {3, L"Copy Link", L"", false, false, false, false},
                    {0, L"", L"", true, false, false, false},
                    {4, L"Remove Bookmark", L"", false, false, true, false},
                };
                m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, bm_idx](int cmd) {
                    if (!m_tabs || bm_idx < 0 || bm_idx >= static_cast<int>(m_config.bookmarks.size())) return;
                    if (cmd == 1) {
                        m_tabs->CreateTab(m_config.bookmarks[static_cast<size_t>(bm_idx)].url, false, false);
                    } else if (cmd == 2) {
                        m_editingBookmarkIndex = bm_idx;
                        ShowAddQuickLinkPopup();
                    } else if (cmd == 3) {
                        CopyTextToClipboard(m_hwnd, m_config.bookmarks[static_cast<size_t>(bm_idx)].url);
                        ShowToast(L"Copied bookmark link.");
                    } else if (cmd == 4) {
                        m_config.bookmarks.erase(m_config.bookmarks.begin() + bm_idx);
                        ScheduleConfigSave();
                        m_renderer.MarkHitsDirty();
                        InvalidateAllChrome();
                        m_tabs->PushSnapshotToInternalTabs();
                    }
                });
                return 0;
            }
            if (hit.kind == HitKind::StartQuickLink && hit.index >= 0 &&
                hit.index < static_cast<int>(m_config.quick_links.size())) {
                const int ql_idx = hit.index;
                std::vector<DarkContextMenuItem> items = {
                    {1, L"Open in New Tab", L"", false, false, false, false},
                    {4, L"Edit Quick Link...", L"", false, false, false, false},
                    {2, L"Remove Quick Link", L"", false, false, true, false},
                    {0, L"", L"", true, false, false, false},
                    {3, L"Reset Default Quick Links", L"", false, false, false, false},
                };
                m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, ql_idx](int cmd) {
                    if (!m_tabs) return;
                    if (cmd == 1 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                        m_tabs->CreateTab(m_config.quick_links[static_cast<size_t>(ql_idx)].url, true, false);
                    } else if (cmd == 4 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                        m_editingQuickLinkIndex = ql_idx;
                        ShowAddQuickLinkPopup();
                    } else if (cmd == 2 && ql_idx >= 0 && ql_idx < static_cast<int>(m_config.quick_links.size())) {
                        m_config.quick_links.erase(m_config.quick_links.begin() + ql_idx);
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
                });
                return 0;
            }
            if (hit.kind == HitKind::TabGroupPill && !hit.group_name.empty()) {
                const std::wstring gname = hit.group_name;
                const uint32_t cur_col = hit.color_rgb ? hit.color_rgb : 0x818CF8u;
                std::vector<DarkContextMenuItem> items = {
                    {1, L"Rename Group...", L"", false, false, false, false},
                    {2, m_tabs->IsGroupCollapsed(gname) ? L"Expand Group" : L"Collapse Group", L"", false, false, false, false},
                    {0, L"", L"", true, false, false, false},
                    {0, L"GROUP COLOR", L"", false, false, false, true},
                    {10, L"Cyan", L"", false, cur_col == 0x38BDF8u, false, false},
                    {11, L"Indigo", L"", false, cur_col == 0x818CF8u, false, false},
                    {12, L"Emerald", L"", false, cur_col == 0x34D399u, false, false},
                    {13, L"Amber", L"", false, cur_col == 0xF59E0Bu, false, false},
                    {14, L"Rose", L"", false, cur_col == 0xF43F5Eu, false, false},
                    {15, L"Violet", L"", false, cur_col == 0xA855F7u, false, false},
                    {0, L"", L"", true, false, false, false},
                    {3, L"Ungroup Tabs", L"", false, false, false, false},
                    {4, L"Close Group", L"", false, false, true, false},
                };
                m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, gname](int cmd) {
                    if (!m_tabs) return;
                    if (cmd == 1) {
                        m_renamingGroupName = gname;
                        ShowAddQuickLinkPopup();
                    } else if (cmd == 2) {
                        m_tabs->ToggleGroupCollapse(gname);
                        LayoutControls();
                        InvalidateAllChrome();
                    } else if (cmd == 10) m_tabs->SetTabGroupColor(gname, 0x38BDF8u);
                    else if (cmd == 11) m_tabs->SetTabGroupColor(gname, 0x818CF8u);
                    else if (cmd == 12) m_tabs->SetTabGroupColor(gname, 0x34D399u);
                    else if (cmd == 13) m_tabs->SetTabGroupColor(gname, 0xF59E0Bu);
                    else if (cmd == 14) m_tabs->SetTabGroupColor(gname, 0xF43F5Eu);
                    else if (cmd == 15) m_tabs->SetTabGroupColor(gname, 0xA855F7u);
                    else if (cmd == 3) { m_tabs->UngroupTabs(gname); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 4) { m_tabs->CloseTabGroup(gname); LayoutControls(); InvalidateAllChrome(); }
                });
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
            if (hit.kind == HitKind::PinnedExtension && hit.index >= 0 && hit.index < static_cast<int>(m_pinnedBadges.size())) {
                const auto pe = m_pinnedBadges[static_cast<size_t>(hit.index)];
                const D2D1_RECT_F badge_rc = hit.rect;
                std::vector<DarkContextMenuItem> items = {
                    {1, L"Open Extension Popup", L"", false, false, false, false},
                    {4, L"Open in New Tab", L"", false, false, false, false},
                    {0, L"", L"", true, false, false, false},
                    {2, pe.enabled ? L"Disable Extension" : L"Enable Extension", L"", false, false, false, false},
                };
                if (IsValidExtensionId(WideToUtf8(pe.id))) {
                    items.push_back({5, L"Repair / Reinstall", L"", false, false, false, false});
                }
                items.push_back({3, L"Unpin from Toolbar", L"", false, false, true, false});
                m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, true, sc, acc, std::move(items), [this, pe, badge_rc](int cmd) {
                    if (!m_tabs) return;
                    if (cmd == 1) {
                        auto info = FindExtensionLaunchInfo(pe.id, pe.name);
                        POINT anc{static_cast<LONG>(badge_rc.right), static_cast<LONG>(badge_rc.bottom + 4.0f)};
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
                });
                return 0;
            }
            if ((hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) &&
                hit.index >= 0 && hit.index < static_cast<int>(m_tabs->Tabs().size())) {
                const int tidx = hit.index;
                const auto& tab = m_tabs->Tabs()[static_cast<size_t>(tidx)];
                const bool is_split = (m_tabs->SplitTabIndex() == tidx);
                std::vector<DarkContextMenuItem> items = {
                    {1, tab->is_pinned ? L"Unpin Tab" : L"Pin Tab", L"", false, tab->is_pinned, false, false},
                    {2, tab->is_muted ? L"Unmute Tab" : L"Mute Tab", L"", false, tab->is_muted, false, false},
                    {3, L"Duplicate Tab", L"", false, false, false, false},
                    {8, L"Copy Clean Link", L"Ctrl+Shift+C", false, false, false, false},
                    {17, L"Keep Site Awake (RAM Guard)", L"", false, m_tabs->IsTabProtectedFromSleep(tab.get()), false, false},
                    {7, is_split ? L"Exit Split View" : L"Open in Split View", L"", false, is_split, false, false},
                    {6, L"New InPrivate Tab", L"Ctrl+Shift+N", false, false, false, false},
                    {0, L"", L"", true, false, false, false},
                    {0, L"AUTO-REFRESH", L"", false, false, false, true},
                    {20, L"Off", L"", false, tab->auto_refresh_sec == 0, false, false},
                    {21, L"Every 30 sec", L"", false, tab->auto_refresh_sec == 30, false, false},
                    {22, L"Every 1 min", L"", false, tab->auto_refresh_sec == 60, false, false},
                    {23, L"Every 5 min", L"", false, tab->auto_refresh_sec == 300, false, false},
                    {0, L"", L"", true, false, false, false},
                    {0, L"TAB GROUP", L"", false, false, false, true},
                    {10, L"Work", L"", false, tab->group_name == L"Work", false, false},
                    {11, L"Media", L"", false, tab->group_name == L"Media", false, false},
                    {12, L"Dev", L"", false, tab->group_name == L"Dev", false, false},
                    {13, L"Research", L"", false, tab->group_name == L"Research", false, false},
                };
                if (tidx != m_tabs->ActiveIndex() && !tab->is_suspended && !tab->is_internal_page && !tab->is_native_start) {
                    items.push_back({16, L"Put Tab to Sleep", L"", false, false, false, false});
                }
                if (!tab->group_name.empty()) {
                    items.push_back({14, L"Toggle Group Collapse", L"", false, false, false, false});
                    items.push_back({15, L"Remove from Group", L"", false, false, false, false});
                }
                items.push_back({0, L"", L"", true, false, false, false});
                items.push_back({4, L"Close Other Tabs", L"", false, false, true, false});
                items.push_back({5, L"Close Tabs to Right", L"", false, false, true, false});
                items.push_back({18, L"Close Duplicate Tabs", L"", false, false, true, false});

                m_ctxMenu.Show(m_hInst, m_hwnd, pt.x, pt.y, false, sc, acc, std::move(items), [this, tidx](int cmd) {
                    if (!m_tabs || tidx < 0 || tidx >= static_cast<int>(m_tabs->Tabs().size())) return;
                    const auto& t = m_tabs->Tabs()[static_cast<size_t>(tidx)];
                    if (cmd == 1) { m_tabs->ToggleTabPin(tidx); LayoutControls(); }
                    else if (cmd == 2) m_tabs->ToggleTabMute(tidx);
                    else if (cmd == 3) m_tabs->DuplicateTab(tidx);
                    else if (cmd == 4) m_tabs->CloseOtherTabs(tidx);
                    else if (cmd == 5) m_tabs->CloseTabsToRight(tidx);
                    else if (cmd == 18) {
                        const size_t closed_dups = m_tabs->CloseDuplicateTabs();
                        ShowToast(closed_dups > 0 ? (L"Closed " + std::to_wstring(closed_dups) + L" duplicate tab(s).") : L"No duplicate tabs found.");
                    }
                    else if (cmd == 6) m_tabs->CreateTab(m_config.home_url, true, true);
                    else if (cmd == 7) { m_tabs->ToggleSplitViewWithTab(tidx); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 8) { CopyTextToClipboard(m_hwnd, Utf8ToWide(StripTrackingParams(WideToUtf8(t->url)))); m_bannerNotice = L"Copied clean link to clipboard."; ShowToast(m_bannerNotice); }
                    else if (cmd == 16) { if (m_tabs->SleepTab(tidx)) ShowToast(L"Tab put to sleep to free RAM."); }
                    else if (cmd == 17) { const bool prot = m_tabs->ToggleSiteProtectedForTab(tidx); ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management."); }
                    else if (cmd == 20) { m_tabs->SetTabAutoRefresh(tidx, 0); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh disabled."); }
                    else if (cmd == 21) { m_tabs->SetTabAutoRefresh(tidx, 30); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 30 sec."); }
                    else if (cmd == 22) { m_tabs->SetTabAutoRefresh(tidx, 60); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 1 min."); }
                    else if (cmd == 23) { m_tabs->SetTabAutoRefresh(tidx, 300); UpdateAutoRefreshTimer(); ShowToast(L"Auto-Refresh set to 5 min."); }
                    else if (cmd == 10) { m_tabs->SetTabGroup(tidx, L"Work", 0x818CF8u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 11) { m_tabs->SetTabGroup(tidx, L"Media", 0xFB7185u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 12) { m_tabs->SetTabGroup(tidx, L"Dev", 0x34D399u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 13) { m_tabs->SetTabGroup(tidx, L"Research", 0xFBBF24u); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 14 && !t->group_name.empty()) { m_tabs->ToggleGroupCollapse(t->group_name); LayoutControls(); InvalidateAllChrome(); }
                    else if (cmd == 15) { m_tabs->ClearTabGroup(tidx); LayoutControls(); InvalidateAllChrome(); }
                });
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
            const float mx = static_cast<float>(GET_X_LPARAM(lp));
            const float my = static_cast<float>(GET_Y_LPARAM(lp));
            const auto hit = m_renderer.HitTestPoint(mx, my);
            if (hit.kind == HitKind::Tab || hit.kind == HitKind::TabClose || hit.kind == HitKind::TabMute) {
                m_tabs->CloseTab(hit.index);
                TrimHostWorkingSet();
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
            else if (hit.kind == HitKind::NewTab && m_tabs) m_tabs->CreateTab(m_config.home_url, true, false);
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
            else if (hit.kind == HitKind::Home && m_tabs) m_tabs->NavigateActive(kNewTabUrlW);
            else if (hit.kind == HitKind::ZoomReset && m_tabs) { m_tabs->ResetZoom(); LayoutControls(); }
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

            } else if (hit.kind == HitKind::AppMenu) {
                m_sounds.Play(UiSoundKind::Click);
                ShowAppMenuAt(hit.rect);
            } else if ((hit.kind == HitKind::StartSearch || hit.kind == HitKind::UrlBar) && m_urlEdit) {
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
            } else if (hit.kind == HitKind::StartDownloads && m_tabs) {
                m_sounds.Play(UiSoundKind::Click);
                m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
            } else if (hit.kind == HitKind::StartShieldPill && m_tabs) {
                m_sounds.Play(UiSoundKind::Click);
                m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
            } else if (hit.kind == HitKind::SplitViewToggle && m_tabs) {
                m_sounds.Play(UiSoundKind::Click);
                m_tabs->ToggleSplitViewWithTab(m_tabs->ActiveIndex());
                LayoutControls();
                InvalidateAllChrome();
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

        case WM_COMMAND: {
            const int cid = LOWORD(wp);
            const int code = HIWORD(wp);
            if (cid == kUrlEditId) {
                if (code == EN_CHANGE) UpdateAutocomplete();
                else if (code == EN_SETFOCUS) { SyncUrlEditVisibility(); InvalidateAllChrome(); }
                else if (code == EN_KILLFOCUS) { HideAutocomplete(); SyncUrlEditVisibility(); InvalidateAllChrome(); }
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
            SetTextColor(hdc, RGB(226, 232, 240));
            if (ctrl == m_vertFilterEdit && m_filterBgBrush) {
                SetBkColor(hdc, RGB(30, 41, 59));
                return reinterpret_cast<LRESULT>(m_filterBgBrush.Get());
            }
            SetBkColor(hdc, RGB(24, 34, 51));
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
                m_cachedRamMb = static_cast<uint64_t>(std::max<int64_t>(0, QueryCombinedJobRamBytes() / (1024LL * 1024LL)));
            } else if (wp == kLoadAnimTimerId) {
                const double now_s = QueryNowSec();
                const float dt = static_cast<float>(std::clamp(now_s - m_lastLoadAnimSec, 0.001, 0.05));
                m_lastLoadAnimSec = now_s;
                const bool loading = (m_tabs && m_tabs->ActiveTab() && m_tabs->ActiveTab()->is_loading);
                if (!StepNavProgress(m_navAnim, loading, dt)) {
                    KillTimer(m_hwnd, kLoadAnimTimerId);
                    m_loadTimerActive = false;
                    SyncAnimTimerPrecision();
                }
                InvalidateAllChrome();
            } else if (wp == kConfigSaveTimerId) {
                FlushConfigSave();
            } else if (wp == kSuggestTimerId) {
                KillTimer(m_hwnd, kSuggestTimerId);
                const uint64_t gen = m_suggestGen;
                const std::string q = m_pendingSuggestQuery;
                if (q.size() >= 2 && m_urlEdit && GetFocus() == m_urlEdit) {
                    GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, gen, q]() {
                        if (!alive->load(std::memory_order_acquire)) return;
                        auto* p = new WebSuggestPayload{gen, q, FetchWebSearchSuggestions(q, 5)};
                        if (!alive->load(std::memory_order_acquire) || !PostMessageW(hwnd, WM_APP_SUGGEST_READY, 0, reinterpret_cast<LPARAM>(p))) {
                            delete p;
                        }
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
                } else if (tabs_moving && on_start_page) {
                    if (m_hover.kind == HitKind::StartQuickLink || m_hover.kind == HitKind::StartSearch || m_hover.kind == HitKind::StartAddQuickLink ||
                        m_hover.kind == HitKind::StartRecentTabs || m_hover.kind == HitKind::StartDownloads || m_hover.kind == HitKind::StartShieldPill) {
                        InvalidateChromeRect(m_hover.rect, 14);
                    } else {
                        InvalidateAllChrome();
                    }
                } else {
                    InvalidateTabStrip();
                }
            } else if (wp == kAutoRefreshTimerId) {
                if (m_tabs && m_tabs->HasAutoRefreshTabs()) {
                    m_tabs->TickAutoRefresh();
                } else {
                    UpdateAutoRefreshTimer();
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
                        FlushConfigSave(true);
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
                        CloseAllWindowsForUpdate();
                        return 0;
                    }
                    m_updateErrorText = info->stage_text;
                    m_lastUpdate.message = info->stage_text;
                    m_bannerNotice = info->stage_text;
                }
                if (info->finished) {
                    LayoutControls();
                    InvalidateAllChrome();
                    if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
                } else {
                    StartTabAnimTimer();
                    InvalidateAllChrome();
                    const uint64_t now_ms = GetTickCount64();
                    if (m_tabs && (now_ms - m_lastUpdatePushMs) >= 250ULL) {
                        m_lastUpdatePushMs = now_ms;
                        m_tabs->PushSnapshotToInternalTabs();
                    }
                }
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

        case WM_APP_BM_ICONS_READY: {
            std::unique_ptr<std::vector<DecodedQuickLinkIcon>> decoded(reinterpret_cast<std::vector<DecodedQuickLinkIcon>*>(lp));
            if (decoded && !decoded->empty()) {
                bool changed = false;
                for (const auto& d : *decoded) {
                    for (auto& badge : m_bookmarkIcons) {
                        if (badge.host == d.host && !d.bgra.empty()) {
                            badge.icon_w = d.w;
                            badge.icon_h = d.h;
                            badge.icon_bgra = d.bgra;
                            badge.icon_gen = ++m_bmIconGen;
                            changed = true;
                        }
                    }
                }
                if (changed) {
                    m_renderer.MarkHitsDirty();
                    InvalidateAllChrome();
                }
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
                const std::string search_tpl = ResolveSearchTemplate(m_config.search_engine, m_config.custom_search_url);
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
                    m_autoItems.push_back({"Search: " + sug, FormatSearchQueryUrl(search_tpl, sug), false});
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

        case WM_APP_FAVICON_READY: {
            std::unique_ptr<DecodedTabFaviconPayload> fav(reinterpret_cast<DecodedTabFaviconPayload*>(lp));
            if (fav && m_tabs) {
                m_tabs->ApplyDecodedFavicon(fav->tab_id, fav->w, fav->h, std::move(fav->bgra));
            }
            return 0;
        }

        case WM_APP_RUNTIME_RESULT: {
            std::unique_ptr<RuntimeCheckResultPayload> p(reinterpret_cast<RuntimeCheckResultPayload*>(lp));
            m_runtimeOpInProgress = false;
            if (p) {
                m_runtimeReport = std::move(p->report);
                if (!p->notice.empty()) {
                    m_bannerNotice = std::move(p->notice);
                    if (p->show_toast) ShowToast(m_bannerNotice);
                }
                if (m_tabs) {
                    m_tabs->PushSnapshotToInternalTabs(true);
                }
            }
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
                    m_tabs->ClearBrowsingDataNow([hwnd = m_hwnd](bool) {
                        DestroyWindow(hwnd);
                    });
                    return 0;
                }
            }
            DestroyWindow(m_hwnd);
            return 0;

        case WM_DESTROY:
            if (m_alive) m_alive->store(false, std::memory_order_release);
            if (m_dropTarget) { RevokeDragDrop(m_hwnd); m_dropTarget.Reset(); }
            KillTimer(m_hwnd, kSuspendTimerId);
            KillTimer(m_hwnd, kSuggestTimerId);
            if (m_loadTimerActive) KillTimer(m_hwnd, kLoadAnimTimerId);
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
            m_tabs.reset();
            m_renderer.ReleaseResources();
            FlushConfigSave(AllOtherWindowsClosed(this));
            m_editBgBrush.Reset();
            m_filterBgBrush.Reset();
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
