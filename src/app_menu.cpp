#include "app_menu.hpp"
#include "config.hpp"
#include "core_logic.hpp"
#include "version.hpp"

#include <windowsx.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace browsebai {

namespace {
constexpr wchar_t kMenuClassName[] = L"BrowseBaiAppMenuPopup";
} // namespace

bool AppMenuPopup::CachedBuffer::Ensure(HDC ref_dc, int nw, int nh) {
    if (nw <= 0 || nh <= 0) return false;
    if (dc && bmp && w == nw && h == nh) return true;
    Release();
    dc = CreateCompatibleDC(ref_dc);
    if (!dc) return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = nw;
    bmi.bmiHeader.biHeight = -nh;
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
    w = nw;
    h = nh;
    return true;
}

void AppMenuPopup::CachedBuffer::Release() {
    if (dc) {
        if (old_bmp) SelectObject(dc, old_bmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    dc = nullptr;
    bmp = nullptr;
    old_bmp = nullptr;
    w = 0;
    h = 0;
}

AppMenuPopup::~AppMenuPopup() {
    Hide();
    ReleaseD2D();
}

bool AppMenuPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void AppMenuPopup::Hide() {
    if (m_hwnd) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_hoverCmd = AppMenuCommand::None;
    m_buffer.Release();
}

void AppMenuPopup::BuildRows() {
    m_quickTiles.clear();
    m_rows.clear();
    if (m_quickTiles.capacity() < 4) m_quickTiles.reserve(4);
    if (m_rows.capacity() < 32) m_rows.reserve(32);
    m_subHits.clear();
    const float s = m_state.dpi_scale;
    const float wf = static_cast<float>(m_width);
    const float row_h = 24.0f * s;
    const float sec_h = 14.0f * s;
    const float sep_h = 5.0f * s;
    const float pad_x = 8.0f * s;
    float y = 8.0f * s;

    // 1. Compact 4-tile Quick Action Strip
    {
        const float tile_h = 38.0f * s;
        const float gap = 5.0f * s;
        const float tile_w = (wf - pad_x * 2.0f - gap * 3.0f) * 0.25f;
        const struct {
            AppMenuCommand cmd;
            IconKind icon;
            const wchar_t* label;
        } kTiles[4] = {
            {AppMenuCommand::NewTab, IconKind::NewTab, L"New Tab"},
            {AppMenuCommand::NewPrivateTab, IconKind::PrivateEye, L"InPrivate"},
            {AppMenuCommand::Bookmarks, IconKind::BookmarkRibbon, L"Bookmarks"},
            {AppMenuCommand::Settings, IconKind::SettingsGear, L"Settings"},
        };
        float tx = pad_x;
        for (int i = 0; i < 4; ++i) {
            D2D1_RECT_F tr = D2D1::RectF(tx, y, tx + tile_w, y + tile_h);
            m_quickTiles.push_back({kTiles[i].cmd, kTiles[i].icon, kTiles[i].label, tr});
            m_subHits.push_back({kTiles[i].cmd, tr, true});
            tx += tile_w + gap;
        }
        m_rows.push_back({RowKind::QuickTiles, AppMenuCommand::None, IconKind::None, L"", L"", y, y + tile_h});
        y += tile_h + 4.0f * s;
    }

    auto add_sep = [&]() {
        m_rows.push_back({RowKind::Separator, AppMenuCommand::None, IconKind::None, L"", L"", y, y + sep_h});
        y += sep_h;
    };
    auto add_section = [&](const wchar_t* title) {
        m_rows.push_back({RowKind::SectionHeader, AppMenuCommand::None, IconKind::None, title, L"", y, y + sec_h});
        y += sec_h;
    };
    auto add_action = [&](AppMenuCommand cmd, IconKind icon, const wchar_t* lbl, const wchar_t* sc = L"") {
        m_rows.push_back({RowKind::Action, cmd, icon, lbl, sc, y, y + row_h});
        m_subHits.push_back({cmd, D2D1::RectF(6.0f * s, y, wf - 6.0f * s, y + row_h), true});
        y += row_h;
    };

    add_sep();
    add_section(L"TABS & WINDOW");
    add_action(AppMenuCommand::NewWindow, IconKind::NewWindow, L"New window", L"Ctrl+N");
    add_action(AppMenuCommand::ReopenClosedTab, IconKind::ReopenTab, L"Reopen closed tab", L"Ctrl+Shift+T");
    add_action(AppMenuCommand::SplitView, IconKind::SplitPane,
               m_state.split_view_active ? L"Exit split view" : L"Split view", L"Ctrl+Shift+V");
    add_action(AppMenuCommand::ToggleVerticalTabs, IconKind::VerticalRail,
               m_state.vertical_tabs_enabled ? L"Horizontal tabs" : L"Vertical tabs", L"Ctrl+Shift+Y");
    add_action(AppMenuCommand::ToggleCompactMode, IconKind::BookmarksBar,
               m_state.compact_mode ? L"Standard density" : L"Compact mode", L"");
    add_action(AppMenuCommand::CycleWorkspace, IconKind::WorkspaceCards, L"Switch workspace", L"Ctrl+Shift+W");
    add_action(AppMenuCommand::SleepBackgroundTabs, IconKind::SleepMoon, L"Sleep background tabs", L"Ctrl+Shift+S");

    add_sep();
    add_section(L"LIBRARY");
    {
        const float h = 29.0f * s;
        m_rows.push_back({RowKind::BookmarksBarToggle, AppMenuCommand::None, IconKind::BookmarksBar, L"Bookmarks bar", L"", y, y + h});
        m_subHits.push_back({AppMenuCommand::ToggleBookmarksBarOn, D2D1::RectF(wf - 86.0f * s, y + 3.0f * s, wf - 48.0f * s, y + h - 3.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ToggleBookmarksBarOff, D2D1::RectF(wf - 46.0f * s, y + 3.0f * s, wf - 8.0f * s, y + h - 3.0f * s), false});
        y += h;
    }
    add_action(AppMenuCommand::History, IconKind::HistoryClock, L"History", L"Ctrl+H");
    add_action(AppMenuCommand::Downloads, IconKind::DownloadsTray, L"Downloads", L"Ctrl+J");
    add_action(AppMenuCommand::Extensions, IconKind::ExtensionsTiles, L"Extensions", L"");
    add_action(AppMenuCommand::ClearBrowsingData, IconKind::ClearSweep, L"Clear data...", L"Ctrl+Shift+Del");

    add_sep();
    add_section(L"PAGE & TOOLS");
    {
        const float h = 29.0f * s;
        m_rows.push_back({RowKind::ZoomRow, AppMenuCommand::None, IconKind::ZoomLens, L"Zoom", L"", y, y + h});
        m_subHits.push_back({AppMenuCommand::ZoomOut, D2D1::RectF(wf - 140.0f * s, y + 3.0f * s, wf - 114.0f * s, y + h - 3.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ZoomReset, D2D1::RectF(wf - 112.0f * s, y + 3.0f * s, wf - 68.0f * s, y + h - 3.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ZoomIn, D2D1::RectF(wf - 66.0f * s, y + 3.0f * s, wf - 40.0f * s, y + h - 3.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ToggleFullscreen, D2D1::RectF(wf - 36.0f * s, y + 3.0f * s, wf - 8.0f * s, y + h - 3.0f * s), true});
        y += h;
    }
    add_action(AppMenuCommand::Print, IconKind::PrintDoc, L"Print / Save PDF", L"Ctrl+P");
    add_action(AppMenuCommand::FindInPage, IconKind::FindPage, L"Find in page", L"Ctrl+F");
    add_action(AppMenuCommand::ToggleReaderMode, IconKind::ReaderBook, L"Reader mode", L"Ctrl+Shift+R");
    add_action(AppMenuCommand::ToggleQuickNotes, IconKind::NotesPad, L"Quick notes", L"Ctrl+Shift+O");
    add_action(AppMenuCommand::SavePage, IconKind::SavePage, L"Save page as...", L"Ctrl+S");
    add_action(AppMenuCommand::ToggleMuteAll, IconKind::AudioMute,
               m_state.all_audible_muted ? L"Unmute all audio" : L"Mute all audio", L"Ctrl+Shift+M");
    add_action(AppMenuCommand::TaskManager, IconKind::TaskPulse, L"Tab task manager", L"Shift+Esc");
    add_action(AppMenuCommand::DevTools, IconKind::DevCode, L"Developer tools", L"F12");
    add_action(AppMenuCommand::CheckDependencies, IconKind::ShieldCheck, L"Check PC requirements", L"");

    add_sep();
    add_action(AppMenuCommand::Exit, IconKind::ExitDoor, L"Exit BrowseBai", L"Alt+F4");
    add_sep();

    {
        const float fh = 25.0f * s;
        std::wstring ver = L"v" + std::wstring(kAppVersion);
        if (m_state.combined_ram_bytes > 0) {
            ver += L" \u2022 " + Utf8ToWide(FormatBytes(m_state.combined_ram_bytes));
        }
        m_rows.push_back({RowKind::Footer, AppMenuCommand::None, IconKind::UpdateSpark, ver, L"", y, y + fh});
        m_subHits.push_back({AppMenuCommand::CheckUpdates,
                             D2D1::RectF(wf - 108.0f * s, y + 2.0f * s, wf - 8.0f * s, y + fh - 2.0f * s), true});
        y += fh + 6.0f * s;
    }

    m_height = static_cast<int>(std::lround(y));
}

void AppMenuPopup::Show(HINSTANCE hInst, HWND owner, int anchor_right_screen_x, int anchor_top_screen_y,
                        const AppMenuState& state, std::function<void(AppMenuCommand)> on_command) {
    m_owner = owner;
    m_state = state;
    m_onCommand = std::move(on_command);
    m_width = static_cast<int>(std::lround(260.0f * m_state.dpi_scale));
    BuildRows();

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = StaticWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kMenuClassName;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kMenuClassName, L"",
            WS_POPUP,
            0, 0, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    EnsureD2D();

    POINT anchor{anchor_right_screen_x, anchor_top_screen_y};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int left = anchor_right_screen_x - m_width;
    int top = anchor_top_screen_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (left < mi.rcWork.left + 6) left = mi.rcWork.left + 6;
        if (top + m_height > mi.rcWork.bottom - 6) {
            top = std::max<int>(mi.rcWork.top + 6, mi.rcWork.bottom - m_height - 6);
        }
    }

    SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, m_width, m_height, SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AppMenuPopup::EnsureD2D() {
    if (!m_d2dFactory) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    }
    if (!m_roundStroke && m_d2dFactory) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        m_d2dFactory->CreateStrokeStyle(props, nullptr, 0, m_roundStroke.GetAddressOf());
    }
    if (!m_dwrite) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
    }
    const float s = m_state.dpi_scale;
    if (m_dwrite && (!m_labelFmt || std::abs(m_textFmtScale - s) > 0.005f)) {
        m_textFmtScale = s;
        m_labelFmt.Reset();
        m_shortcutFmt.Reset();
        m_centerFmt.Reset();
        m_sectionFmt.Reset();
        m_tileFmt.Reset();
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   12.8f * s, L"en-us", m_labelFmt.GetAddressOf());
        if (m_labelFmt) {
            m_labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_labelFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   11.0f * s, L"en-us", m_shortcutFmt.GetAddressOf());
        if (m_shortcutFmt) {
            m_shortcutFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_shortcutFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   11.0f * s, L"en-us", m_centerFmt.GetAddressOf());
        if (m_centerFmt) {
            m_centerFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_centerFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   9.8f * s, L"en-us", m_sectionFmt.GetAddressOf());
        if (m_sectionFmt) {
            m_sectionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   10.8f * s, L"en-us", m_tileFmt.GetAddressOf());
        if (m_tileFmt) {
            m_tileFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_tileFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    if (m_brAccent) m_brAccent->SetColor(D2D1::ColorF(m_state.accent_rgb));
    if (!m_dcTarget && m_d2dFactory) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (SUCCEEDED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) && m_dcTarget) {
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x121824), m_brBg.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x2B3548), m_brBorder.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1E293B), m_brHover.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x3B1622), m_brDangerHover.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xF43F5E), m_brDanger.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1A2232), m_brPill.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(m_state.accent_rgb), m_brAccent.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x222D40), m_brSep.GetAddressOf());
        }
    }
}

void AppMenuPopup::ReleaseD2D() {
    m_brBg.Reset();
    m_brBorder.Reset();
    m_brHover.Reset();
    m_brDangerHover.Reset();
    m_brDanger.Reset();
    m_brPill.Reset();
    m_brAccent.Reset();
    m_brOk.Reset();
    m_brText.Reset();
    m_brMuted.Reset();
    m_brSep.Reset();
    m_dcTarget.Reset();
    m_buffer.Release();
}

AppMenuPopup::SubHit AppMenuPopup::HitTest(float x, float y) const {
    for (const auto& h : m_subHits) {
        if (x >= h.rect.left && x <= h.rect.right && y >= h.rect.top && y <= h.rect.bottom) {
            return h;
        }
    }
    return {};
}

void AppMenuPopup::StepKeyboardSelection(int delta) {
    std::vector<AppMenuCommand> nav_cmds;
    for (const auto& row : m_rows) {
        if (row.kind == RowKind::Action && row.cmd != AppMenuCommand::None) {
            nav_cmds.push_back(row.cmd);
        }
    }
    if (nav_cmds.empty()) return;
    int cur = -1;
    for (int i = 0; i < static_cast<int>(nav_cmds.size()); ++i) {
        if (nav_cmds[static_cast<size_t>(i)] == m_hoverCmd) { cur = i; break; }
    }
    const int n = static_cast<int>(nav_cmds.size());
    int next = (cur < 0) ? (delta > 0 ? 0 : n - 1) : ((cur + delta + n) % n);
    m_hoverCmd = nav_cmds[static_cast<size_t>(next)];
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AppMenuPopup::InvokeCommand(AppMenuCommand cmd, bool close_on_click) {
    if (cmd == AppMenuCommand::None) return;
    if (cmd == AppMenuCommand::ToggleBookmarksBarOn) m_state.bookmarks_bar_visible = true;
    else if (cmd == AppMenuCommand::ToggleBookmarksBarOff) m_state.bookmarks_bar_visible = false;
    else if (cmd == AppMenuCommand::ZoomIn) m_state.zoom_percent = std::min(300, m_state.zoom_percent + 10);
    else if (cmd == AppMenuCommand::ZoomOut) m_state.zoom_percent = std::max(25, m_state.zoom_percent - 10);
    else if (cmd == AppMenuCommand::ZoomReset) m_state.zoom_percent = std::clamp(m_state.default_zoom_percent, 50, 200);

    if (close_on_click) Hide();
    else InvalidateRect(m_hwnd, nullptr, FALSE);

    if (m_onCommand) m_onCommand(cmd);
}

// Original minimalist BrowseBai icons with smooth rounded stroke caps
void AppMenuPopup::DrawOriginalIcon(IconKind icon, const D2D1_RECT_F& r, ID2D1Brush* brush, bool accent_dot) {
    const float s = m_state.dpi_scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float lw = 1.45f * s;
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    switch (icon) {
        case IconKind::NewTab:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 5.0f * s, cx + 6.0f * s, cy + 5.0f * s), 3.0f * s, 3.0f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 3.0f * s, cy}, {cx + 3.0f * s, cy}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx, cy - 3.0f * s}, {cx, cy + 3.0f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::NewWindow:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 3.0f * s, cx + 3.5f * s, cy + 5.5f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 3.0f * s, cy - 5.5f * s}, {cx + 6.0f * s, cy - 5.5f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy - 5.5f * s}, {cx + 6.0f * s, cy + 2.5f * s}, brush, lw, st);
            break;

        case IconKind::PrivateEye:
            // Incognito hat + glasses
            m_dcTarget->DrawLine({cx - 6.5f * s, cy - 0.8f * s}, {cx + 6.5f * s, cy - 0.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 4.0f * s, cy - 0.8f * s}, {cx - 2.5f * s, cy - 5.2f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 2.5f * s, cy - 5.2f * s}, {cx + 2.5f * s, cy - 5.2f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 2.5f * s, cy - 5.2f * s}, {cx + 4.0f * s, cy - 0.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx - 3.0f * s, cy + 3.0f * s}, 2.1f * s, 2.1f * s), brush, lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx + 3.0f * s, cy + 3.0f * s}, 2.1f * s, 2.1f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 0.9f * s, cy + 3.0f * s}, {cx + 0.9f * s, cy + 3.0f * s}, brush, lw, st);
            break;

        case IconKind::ReopenTab:
            // Undo arrow above mini tab frame
            m_dcTarget->DrawLine({cx - 5.2f * s, cy - 2.0f * s}, {cx + 3.5f * s, cy - 2.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 5.2f * s, cy - 2.0f * s}, {cx - 2.4f * s, cy - 4.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 5.2f * s, cy - 2.0f * s}, {cx - 2.4f * s, cy + 0.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 3.5f * s, cy - 2.0f * s}, {cx + 5.2f * s, cy + 0.5f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 5.2f * s, cy + 0.5f * s}, {cx + 3.5f * s, cy + 4.2f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 4.0f * s, cy + 4.2f * s}, {cx + 3.5f * s, cy + 4.2f * s}, brush, lw, st);
            break;

        case IconKind::BookmarksBar:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.5f * s, cy - 5.0f * s, cx + 6.5f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->FillRectangle(D2D1::RectF(cx - 5.0f * s, cy - 3.2f * s, cx + 5.0f * s, cy - 1.2f * s), m_brAccent.Get());
            break;

        case IconKind::HistoryClock:
            // Clock with counter-clockwise rewind arrow
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx + 0.5f * s, cy}, 5.2f * s, 5.2f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.8f * s, cy - 3.6f * s}, {cx - 3.5f * s, cy - 1.2f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 5.8f * s, cy - 3.6f * s}, {cx - 2.6f * s, cy - 4.6f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 0.5f * s, cy - 2.8f * s}, {cx + 0.5f * s, cy}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 0.5f * s, cy}, {cx + 3.0f * s, cy + 1.6f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::BookmarkRibbon: {
            // Standard 5-point star
            const D2D1_POINT_2F pts[10] = {
                {cx, cy - 6.0f * s}, {cx + 1.8f * s, cy - 2.0f * s},
                {cx + 6.0f * s, cy - 1.5f * s}, {cx + 2.8f * s, cy + 1.4f * s},
                {cx + 3.8f * s, cy + 5.6f * s}, {cx, cy + 3.4f * s},
                {cx - 3.8f * s, cy + 5.6f * s}, {cx - 2.8f * s, cy + 1.4f * s},
                {cx - 6.0f * s, cy - 1.5f * s}, {cx - 1.8f * s, cy - 2.0f * s},
            };
            for (int k = 0; k < 10; ++k) {
                m_dcTarget->DrawLine(pts[k], pts[(k + 1) % 10], (k < 4 ? m_brAccent.Get() : brush), lw, st);
            }
            break;
        }

        case IconKind::DownloadsTray:
            // Down arrow into open U-shaped tray
            m_dcTarget->DrawLine({cx, cy - 5.8f * s}, {cx, cy + 1.4f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 3.0f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 3.0f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 5.6f * s, cy + 2.4f * s}, {cx - 5.6f * s, cy + 5.4f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.6f * s, cy + 5.4f * s}, {cx + 5.6f * s, cy + 5.4f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 5.6f * s, cy + 5.4f * s}, {cx + 5.6f * s, cy + 2.4f * s}, brush, lw, st);
            break;

        case IconKind::ExtensionsTiles:
            // Classic puzzle piece with top & right tabs
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.2f * s, cy - 2.8f * s, cx + 2.6f * s, cy + 5.2f * s), 1.4f * s, 1.4f * s), brush, lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx - 1.3f * s, cy - 4.4f * s}, 1.8f * s, 1.8f * s), m_brAccent.Get(), lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx + 4.2f * s, cy + 1.2f * s}, 1.8f * s, 1.8f * s), m_brAccent.Get(), lw, st);
            break;

        case IconKind::ClearSweep:
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 3.5f * s}, {cx + 5.5f * s, cy - 3.5f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.2f * s, cy - 5.5f * s}, {cx + 2.2f * s, cy - 5.5f * s}, brush, lw, st);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4.0f * s, cy - 3.5f * s, cx + 4.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw, st);
            break;

        case IconKind::ZoomLens:
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx - 1.2f * s, cy - 1.2f * s}, 4.2f * s, 4.2f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx + 2.0f * s, cy + 2.0f * s}, {cx + 5.5f * s, cy + 5.5f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::PrintDoc:
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 3.5f * s, cy - 5.5f * s, cx + 3.5f * s, cy - 2.0f * s), brush, lw, st);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 2.0f * s, cx + 6.0f * s, cy + 3.0f * s), 1.5f * s, 1.5f * s), brush, lw, st);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 3.5f * s, cy + 1.5f * s, cx + 3.5f * s, cy + 5.5f * s), brush, lw, st);
            break;

        case IconKind::FindPage:
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 4.0f * s}, {cx + 1.0f * s, cy - 4.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy}, {cx - 0.5f * s, cy}, brush, lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx + 2.2f * s, cy + 1.8f * s}, 2.8f * s, 2.8f * s), m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 4.2f * s, cy + 3.8f * s}, {cx + 6.0f * s, cy + 5.6f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::SavePage:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.0f * s, cy - 5.5f * s, cx + 5.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx, cy - 2.5f * s}, {cx, cy + 2.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 2.5f * s, cy + 0.5f * s}, {cx, cy + 3.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 2.5f * s, cy + 0.5f * s}, {cx, cy + 3.0f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::SplitPane:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.2f * s, cy - 5.0f * s, cx + 6.2f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx, cy - 4.6f * s}, {cx, cy + 4.6f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::SleepMoon:
            m_dcTarget->DrawLine({cx - 5.0f * s, cy - 4.0f * s}, {cx + 1.0f * s, cy - 4.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 1.0f * s, cy - 4.0f * s}, {cx - 5.0f * s, cy + 2.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 5.0f * s, cy + 2.0f * s}, {cx + 1.0f * s, cy + 2.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 2.0f * s, cy + 0.5f * s}, {cx + 5.8f * s, cy + 0.5f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 5.8f * s, cy + 0.5f * s}, {cx + 2.0f * s, cy + 5.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 2.0f * s, cy + 5.0f * s}, {cx + 5.8f * s, cy + 5.0f * s}, brush, lw, st);
            break;

        case IconKind::TabStack:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 4.5f * s, cx + 4.0f * s, cy + 2.5f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 3.5f * s, cy + 5.0f * s}, {cx + 6.0f * s, cy + 5.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy - 1.5f * s}, {cx + 6.0f * s, cy + 5.0f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::PipWindow:
            // Main screen frame with popped-out glowing corner mini-player
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.5f * s, cy - 5.0f * s, cx + 6.5f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 0.5f * s, cy, cx + 5.2f * s, cy + 3.6f * s), 1.0f * s, 1.0f * s), m_brAccent.Get());
            break;

        case IconKind::AudioMute:
            // Minimal speaker cone + wave or muted slash
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 5.5f * s, cy - 2.0f * s, cx - 2.8f * s, cy + 2.0f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy - 2.0f * s}, {cx + 0.8f * s, cy - 4.8f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 0.8f * s, cy - 4.8f * s}, {cx + 0.8f * s, cy + 4.8f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 0.8f * s, cy + 4.8f * s}, {cx - 2.8f * s, cy + 2.0f * s}, brush, lw, st);
            if (m_state.all_audible_muted) {
                m_dcTarget->DrawLine({cx + 3.0f * s, cy - 2.5f * s}, {cx + 6.2f * s, cy + 2.5f * s}, m_brDanger.Get(), lw, st);
                m_dcTarget->DrawLine({cx + 6.2f * s, cy - 2.5f * s}, {cx + 3.0f * s, cy + 2.5f * s}, m_brDanger.Get(), lw, st);
            } else {
                m_dcTarget->DrawLine({cx + 3.2f * s, cy - 2.2f * s}, {cx + 4.6f * s, cy}, m_brAccent.Get(), lw, st);
                m_dcTarget->DrawLine({cx + 4.6f * s, cy}, {cx + 3.2f * s, cy + 2.2f * s}, m_brAccent.Get(), lw, st);
            }
            break;

        case IconKind::DevCode:
            m_dcTarget->DrawLine({cx - 2.5f * s, cy - 4.0f * s}, {cx - 6.0f * s, cy}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 6.0f * s, cy}, {cx - 2.5f * s, cy + 4.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 2.5f * s, cy - 4.0f * s}, {cx + 6.0f * s, cy}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy}, {cx + 2.5f * s, cy + 4.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 1.0f * s, cy - 4.5f * s}, {cx - 1.0f * s, cy + 4.5f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::ViewSource:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.0f * s, cy - 5.5f * s, cx + 5.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy - 2.0f * s}, {cx + 2.8f * s, cy - 2.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 0.8f * s}, {cx + 2.8f * s, cy + 0.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 3.4f * s}, {cx + 1.0f * s, cy + 3.4f * s}, brush, lw, st);
            break;

        case IconKind::SettingsGear: {
            // Crisp 8-tooth gear
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 2.4f * s, 2.4f * s), m_brAccent.Get(), lw, st);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 4.8f * s, 4.8f * s), brush, lw, st);
            static constexpr float kDirs[8][2] = {
                {0.0f, -1.0f}, {0.707f, -0.707f}, {1.0f, 0.0f}, {0.707f, 0.707f},
                {0.0f, 1.0f}, {-0.707f, 0.707f}, {-1.0f, 0.0f}, {-0.707f, -0.707f}
            };
            for (const auto& d : kDirs) {
                m_dcTarget->DrawLine({cx + d[0] * 4.8f * s, cy + d[1] * 4.8f * s},
                                     {cx + d[0] * 6.8f * s, cy + d[1] * 6.8f * s}, brush, lw * 1.15f, st);
            }
            break;
        }

        case IconKind::VerticalRail:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.2f * s, cy - 5.0f * s, cx + 6.2f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s), brush, lw, st);
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4.8f * s, cy - 3.6f * s, cx - 1.6f * s, cy + 3.6f * s), 1.0f * s, 1.0f * s), m_brAccent.Get());
            break;

        case IconKind::WorkspaceCards:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 4.6f * s, cx + 3.6f * s, cy + 2.4f * s), 1.8f * s, 1.8f * s), brush, lw, st);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 2.6f * s, cy - 1.4f * s, cx + 6.0f * s, cy + 5.0f * s), 1.8f * s, 1.8f * s), m_brAccent.Get(), lw, st);
            m_dcTarget->FillEllipse(D2D1::Ellipse({cx + 3.4f * s, cy + 2.2f * s}, 1.3f * s, 1.3f * s), m_brAccent.Get());
            break;

        case IconKind::ShieldCheck:
            m_dcTarget->DrawLine({cx, cy - 6.0f * s}, {cx + 5.2f * s, cy - 3.6f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 5.2f * s, cy - 3.6f * s}, {cx + 4.4f * s, cy + 2.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 4.4f * s, cy + 2.0f * s}, {cx, cy + 6.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx, cy + 6.0f * s}, {cx - 4.4f * s, cy + 2.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 4.4f * s, cy + 2.0f * s}, {cx - 5.2f * s, cy - 3.6f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.2f * s, cy - 3.6f * s}, {cx, cy - 6.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.2f * s, cy + 0.2f * s}, {cx - 0.4f * s, cy + 2.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 0.4f * s, cy + 2.0f * s}, {cx + 2.8f * s, cy - 1.8f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::ReaderBook:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.6f * s, cy - 5.2f * s, cx + 5.6f * s, cy + 5.2f * s), 1.6f * s, 1.6f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 3.2f * s, cy - 2.2f * s}, {cx + 3.2f * s, cy - 2.2f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 3.2f * s, cy + 0.4f * s}, {cx + 3.2f * s, cy + 0.4f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 3.2f * s, cy + 3.0f * s}, {cx + 1.2f * s, cy + 3.0f * s}, brush, lw, st);
            break;

        case IconKind::TaskPulse:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 5.0f * s, cx + 6.0f * s, cy + 5.0f * s), 1.8f * s, 1.8f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 4.2f * s, cy + 0.5f * s}, {cx - 2.0f * s, cy + 0.5f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 2.0f * s, cy + 0.5f * s}, {cx - 0.5f * s, cy - 2.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 0.5f * s, cy - 2.8f * s}, {cx + 1.2f * s, cy + 2.8f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 1.2f * s, cy + 2.8f * s}, {cx + 2.6f * s, cy + 0.5f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx + 2.6f * s, cy + 0.5f * s}, {cx + 4.4f * s, cy + 0.5f * s}, m_brAccent.Get(), lw, st);
            break;

        case IconKind::NotesPad:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.2f * s, cy - 5.6f * s, cx + 5.2f * s, cy + 5.6f * s), 1.8f * s, 1.8f * s), brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy - 2.0f * s}, {cx + 2.8f * s, cy - 2.0f * s}, m_brAccent.Get(), lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 1.0f * s}, {cx + 2.8f * s, cy + 1.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 3.6f * s}, {cx + 0.8f * s, cy + 3.6f * s}, brush, lw, st);
            break;

        case IconKind::ExitDoor:
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 5.0f * s}, {cx, cy - 5.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 5.0f * s}, {cx - 5.5f * s, cy + 5.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy + 5.0f * s}, {cx, cy + 5.0f * s}, brush, lw, st);
            m_dcTarget->DrawLine({cx - 1.5f * s, cy}, {cx + 5.5f * s, cy}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 2.8f * s, cy - 2.8f * s}, {cx + 5.6f * s, cy}, brush, lw, st);
            m_dcTarget->DrawLine({cx + 2.8f * s, cy + 2.8f * s}, {cx + 5.6f * s, cy}, brush, lw, st);
            break;

        default:
            break;
    }
}

void AppMenuPopup::Paint(HDC dc) {
    EnsureD2D();
    if (!m_dcTarget || !m_buffer.Ensure(dc, m_width, m_height)) return;

    RECT bind_rc{0, 0, m_width, m_height};
    if (SUCCEEDED(m_dcTarget->BindDC(m_buffer.dc, &bind_rc))) {
        const float s = m_state.dpi_scale;
        const float wf = static_cast<float>(m_width);
        const float hf = static_cast<float>(m_height);

        m_dcTarget->BeginDraw();
        m_dcTarget->Clear(D2D1::ColorF(0x121824));
        m_dcTarget->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), 8.0f * s, 8.0f * s),
            m_brBorder.Get(), 1.0f);

        // Render top 4 Quick Action tiles
        for (const auto& qt : m_quickTiles) {
            const bool hov = (m_hoverCmd == qt.cmd);
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(qt.rect, 8.0f * s, 8.0f * s),
                                             hov ? m_brHover.Get() : m_brPill.Get());
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(qt.rect, 8.0f * s, 8.0f * s),
                                             hov ? m_brAccent.Get() : m_brSep.Get(), 1.0f);
            D2D1_RECT_F icon_rc{qt.rect.left, qt.rect.top + 4.0f * s, qt.rect.right, qt.rect.top + 24.0f * s};
            DrawOriginalIcon(qt.icon, icon_rc, hov ? m_brText.Get() : m_brMuted.Get(),
                             qt.cmd == AppMenuCommand::Settings && m_state.update_available);
            if (m_tileFmt) {
                D2D1_RECT_F lbl_rc{qt.rect.left + 2.0f * s, qt.rect.top + 24.0f * s, qt.rect.right - 2.0f * s, qt.rect.bottom - 2.0f * s};
                m_dcTarget->DrawTextW(qt.label.c_str(), static_cast<UINT32>(qt.label.size()),
                                      m_tileFmt.Get(), lbl_rc, hov ? m_brText.Get() : m_brMuted.Get());
            }
        }

        for (const auto& row : m_rows) {
            if (row.kind == RowKind::QuickTiles) continue;
            if (row.kind == RowKind::Separator) {
                const float mid_y = (row.top + row.bottom) * 0.5f;
                m_dcTarget->DrawLine({10.0f * s, mid_y}, {wf - 10.0f * s, mid_y}, m_brSep.Get(), 1.0f);
                continue;
            }
            if (row.kind == RowKind::SectionHeader) {
                if (m_sectionFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_sectionFmt.Get(), D2D1::RectF(14.0f * s, row.top, wf - 14.0f * s, row.bottom),
                                          m_brMuted.Get());
                }
                continue;
            }
            if (row.kind == RowKind::Footer) {
                if (m_labelFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_labelFmt.Get(), D2D1::RectF(14.0f * s, row.top, wf - 124.0f * s, row.bottom),
                                          m_brMuted.Get());
                }
                continue;
            }
            if (row.kind == RowKind::Action) {
                const bool hov = (m_hoverCmd == row.cmd);
                const bool is_exit = (row.cmd == AppMenuCommand::Exit);
                if (hov) {
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(6.0f * s, row.top + 1.0f, wf - 6.0f * s, row.bottom - 1.0f), 6.0f * s, 6.0f * s),
                        is_exit ? m_brDangerHover.Get() : m_brHover.Get());
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(6.0f * s, row.top + 5.0f * s, 8.5f * s, row.bottom - 5.0f * s), 1.5f * s, 1.5f * s),
                        is_exit ? m_brDanger.Get() : m_brAccent.Get());
                }
                DrawOriginalIcon(row.icon, D2D1::RectF(14.0f * s, row.top, 36.0f * s, row.bottom),
                                 (is_exit && hov) ? m_brDanger.Get() : (hov ? m_brText.Get() : m_brMuted.Get()));
                if (m_labelFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_labelFmt.Get(), D2D1::RectF(42.0f * s, row.top, wf - 102.0f * s, row.bottom),
                                          (is_exit && hov) ? m_brDanger.Get() : m_brText.Get());
                }
                if (!row.shortcut.empty() && m_shortcutFmt) {
                    m_dcTarget->DrawTextW(row.shortcut.c_str(), static_cast<UINT32>(row.shortcut.size()),
                                          m_shortcutFmt.Get(), D2D1::RectF(wf - 118.0f * s, row.top, wf - 14.0f * s, row.bottom),
                                          m_brMuted.Get());
                }
                continue;
            }
            if (row.kind == RowKind::BookmarksBarToggle || row.kind == RowKind::ZoomRow) {
                DrawOriginalIcon(row.icon, D2D1::RectF(14.0f * s, row.top, 36.0f * s, row.bottom), m_brMuted.Get());
                if (m_labelFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_labelFmt.Get(), D2D1::RectF(42.0f * s, row.top, wf - 154.0f * s, row.bottom),
                                          m_brText.Get());
                }
            }
        }

        // Draw inline pills (Bookmarks Bar On/Off, Zoom controls, Footer Update button)
        for (const auto& h : m_subHits) {
            if (h.cmd == AppMenuCommand::ToggleBookmarksBarOn || h.cmd == AppMenuCommand::ToggleBookmarksBarOff) {
                const bool active = (h.cmd == AppMenuCommand::ToggleBookmarksBarOn) ? m_state.bookmarks_bar_visible : !m_state.bookmarks_bar_visible;
                const bool hov = (m_hoverCmd == h.cmd);
                m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 6.0f * s, 6.0f * s),
                                                 active ? m_brAccent.Get() : (hov ? m_brHover.Get() : m_brPill.Get()));
                const wchar_t* lbl = (h.cmd == AppMenuCommand::ToggleBookmarksBarOn) ? L"On" : L"Off";
                if (m_centerFmt) {
                    m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_centerFmt.Get(),
                                          h.rect, active ? m_brBg.Get() : m_brText.Get());
                }
            } else if (h.cmd == AppMenuCommand::CheckUpdates) {
                const bool hov = (m_hoverCmd == h.cmd);
                m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 6.0f * s, 6.0f * s),
                                                 m_state.update_available ? m_brOk.Get() : (hov ? m_brHover.Get() : m_brPill.Get()));
                const wchar_t* lbl = m_state.update_available ? L"Update Ready" : L"Check Updates";
                if (m_centerFmt) {
                    m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_centerFmt.Get(),
                                          h.rect, m_state.update_available ? m_brBg.Get() : m_brText.Get());
                }
            } else if (h.cmd == AppMenuCommand::ZoomOut || h.cmd == AppMenuCommand::ZoomReset ||
                       h.cmd == AppMenuCommand::ZoomIn || h.cmd == AppMenuCommand::ToggleFullscreen) {
                const bool hov = (m_hoverCmd == h.cmd);
                m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(h.rect, 6.0f * s, 6.0f * s),
                                                 hov ? m_brHover.Get() : m_brPill.Get());
                if (h.cmd == AppMenuCommand::ToggleFullscreen) {
                    const float cx = (h.rect.left + h.rect.right) * 0.5f;
                    const float cy = (h.rect.top + h.rect.bottom) * 0.5f;
                    const float d = 4.2f * s;
                    const float t = 2.6f * s;
                    ID2D1StrokeStyle* st = m_roundStroke.Get();
                    m_dcTarget->DrawLine({cx - d, cy - d}, {cx - d + t, cy - d}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx - d, cy - d}, {cx - d, cy - d + t}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx + d, cy - d}, {cx + d - t, cy - d}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx + d, cy - d}, {cx + d, cy - d + t}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx - d, cy + d}, {cx - d + t, cy + d}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx - d, cy + d}, {cx - d, cy + d - t}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx + d, cy + d}, {cx + d - t, cy + d}, m_brText.Get(), 1.4f * s, st);
                    m_dcTarget->DrawLine({cx + d, cy + d}, {cx + d, cy + d - t}, m_brText.Get(), 1.4f * s, st);
                } else if (m_centerFmt) {
                    std::wstring lbl = (h.cmd == AppMenuCommand::ZoomOut) ? L"-"
                                     : (h.cmd == AppMenuCommand::ZoomIn) ? L"+"
                                     : (std::to_wstring(m_state.zoom_percent) + L"%");
                    m_dcTarget->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_centerFmt.Get(),
                                          h.rect, h.cmd == AppMenuCommand::ZoomReset ? m_brAccent.Get() : m_brText.Get());
                }
            }
        }

        const HRESULT hr = m_dcTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
    }

    BitBlt(dc, 0, 0, m_width, m_height, m_buffer.dc, 0, 0, SRCCOPY);
}

LRESULT AppMenuPopup::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                Hide();
            }
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                Hide();
                return 0;
            }
            if (wp == VK_DOWN) {
                StepKeyboardSelection(1);
                return 0;
            }
            if (wp == VK_UP) {
                StepKeyboardSelection(-1);
                return 0;
            }
            if (wp == VK_RETURN && m_hoverCmd != AppMenuCommand::None) {
                InvokeCommand(m_hoverCmd, true);
                return 0;
            }
            break;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && m_hoverCmd != AppMenuCommand::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            if (!m_tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_tracking = true;
            }
            const auto hit = HitTest(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            if (hit.cmd != m_hoverCmd) {
                m_hoverCmd = hit.cmd;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            m_tracking = false;
            if (m_hoverCmd != AppMenuCommand::None) {
                m_hoverCmd = AppMenuCommand::None;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            const auto hit = HitTest(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            if (hit.cmd != AppMenuCommand::None) {
                InvokeCommand(hit.cmd, hit.close_on_click);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(m_hwnd, &ps);
            Paint(dc);
            EndPaint(m_hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

LRESULT CALLBACK AppMenuPopup::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AppMenuPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<AppMenuPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<AppMenuPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace browsebai
