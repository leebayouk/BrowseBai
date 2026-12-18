#include "app_menu.hpp"
#include "version.hpp"

#include <windowsx.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace browsebai {

namespace {
constexpr wchar_t kMenuClassName[] = L"BrowseBaiAppMenuPopup";
} // namespace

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
}

void AppMenuPopup::BuildRows() {
    m_rows.clear();
    m_subHits.clear();
    const float s = m_state.dpi_scale;
    const float row_h = 31.0f * s;
    const float sep_h = 9.0f * s;
    const float pad_y = 6.0f * s;
    float y = pad_y;

    auto add_action = [&](AppMenuCommand cmd, IconKind icon, const wchar_t* lbl, const wchar_t* sc = L"") {
        m_rows.push_back({RowKind::Action, cmd, icon, lbl, sc, y, y + row_h});
        m_subHits.push_back({cmd, D2D1::RectF(6.0f * s, y, static_cast<float>(m_width) - 6.0f * s, y + row_h), true});
        y += row_h;
    };
    auto add_sep = [&]() {
        m_rows.push_back({RowKind::Separator, AppMenuCommand::None, IconKind::None, L"", L"", y, y + sep_h});
        y += sep_h;
    };

    add_action(AppMenuCommand::NewTab, IconKind::NewTab, L"New tab", L"Ctrl+T");
    add_action(AppMenuCommand::NewWindow, IconKind::NewWindow, L"New window", L"Ctrl+N");
    add_action(AppMenuCommand::NewPrivateTab, IconKind::PrivateEye, L"New InPrivate tab", L"Ctrl+Shift+N");
    add_sep();

    // Bookmarks Bar inline toggle row
    {
        const float h = 34.0f * s;
        m_rows.push_back({RowKind::BookmarksBarToggle, AppMenuCommand::None, IconKind::BookmarksBar, L"Bookmarks bar", L"", y, y + h});
        const float w = static_cast<float>(m_width);
        m_subHits.push_back({AppMenuCommand::ToggleBookmarksBarOn, D2D1::RectF(w - 94.0f * s, y + 4.0f * s, w - 52.0f * s, y + h - 4.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ToggleBookmarksBarOff, D2D1::RectF(w - 50.0f * s, y + 4.0f * s, w - 10.0f * s, y + h - 4.0f * s), false});
        y += h;
    }

    add_action(AppMenuCommand::History, IconKind::HistoryClock, L"History", L"Ctrl+H");
    add_action(AppMenuCommand::Bookmarks, IconKind::BookmarkRibbon, L"Bookmarks", L"Ctrl+B");
    add_action(AppMenuCommand::Downloads, IconKind::DownloadsTray, L"Downloads", L"Ctrl+J");
    add_action(AppMenuCommand::Extensions, IconKind::ExtensionsTiles, L"Extensions", L"");
    add_action(AppMenuCommand::ClearBrowsingData, IconKind::ClearSweep, L"Clear browsing data...", L"Ctrl+Shift+Del");
    add_sep();

    // Inline Zoom & Fullscreen row
    {
        const float h = 34.0f * s;
        m_rows.push_back({RowKind::ZoomRow, AppMenuCommand::None, IconKind::ZoomLens, L"Zoom", L"", y, y + h});
        const float w = static_cast<float>(m_width);
        m_subHits.push_back({AppMenuCommand::ZoomOut, D2D1::RectF(w - 150.0f * s, y + 4.0f * s, w - 122.0f * s, y + h - 4.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ZoomReset, D2D1::RectF(w - 120.0f * s, y + 4.0f * s, w - 74.0f * s, y + h - 4.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ZoomIn, D2D1::RectF(w - 72.0f * s, y + 4.0f * s, w - 44.0f * s, y + h - 4.0f * s), false});
        m_subHits.push_back({AppMenuCommand::ToggleFullscreen, D2D1::RectF(w - 38.0f * s, y + 4.0f * s, w - 10.0f * s, y + h - 4.0f * s), true});
        y += h;
    }
    add_sep();

    add_action(AppMenuCommand::Print, IconKind::PrintDoc, L"Print / Save PDF...", L"Ctrl+P");
    add_action(AppMenuCommand::FindInPage, IconKind::FindPage, L"Find in page...", L"Ctrl+F");
    add_action(AppMenuCommand::SavePage, IconKind::SavePage, L"Save page as...", L"Ctrl+S");
    add_action(AppMenuCommand::TabSwitcher, IconKind::TabStack, L"Tab switcher...", L"Ctrl+Shift+A");
    add_action(AppMenuCommand::DevTools, IconKind::DevCode, L"Developer tools", L"F12");
    add_action(AppMenuCommand::ViewSource, IconKind::ViewSource, L"View page source", L"Ctrl+U");
    add_sep();

    add_action(AppMenuCommand::Settings, IconKind::SettingsGear, L"Settings", L"Ctrl+,");
    add_action(AppMenuCommand::Exit, IconKind::ExitDoor, L"Exit", L"Alt+F4");
    add_sep();

    const float fh = 26.0f * s;
    std::wstring ver = L"BrowseBai v" + std::wstring(kAppVersion) + L"  •  Ultra-Light";
    m_rows.push_back({RowKind::Footer, AppMenuCommand::None, IconKind::None, ver, L"", y, y + fh});
    y += fh + pad_y;

    m_height = static_cast<int>(std::lround(y));
}

void AppMenuPopup::Show(HINSTANCE hInst, HWND owner, int anchor_right_screen_x, int anchor_top_screen_y,
                        const AppMenuState& state, std::function<void(AppMenuCommand)> on_command) {
    m_owner = owner;
    m_state = state;
    m_onCommand = std::move(on_command);
    m_width = static_cast<int>(std::lround(296.0f * m_state.dpi_scale));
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

    // Keep popup inside current monitor work area
    POINT anchor{anchor_right_screen_x, anchor_top_screen_y};
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int left = anchor_right_screen_x - m_width;
    int top = anchor_top_screen_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (left < mi.rcWork.left + 6) left = mi.rcWork.left + 6;
        if (top + m_height > mi.rcWork.bottom - 6) top = std::max<int>(mi.rcWork.top + 6, mi.rcWork.bottom - m_height - 6);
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
    if (!m_dwrite) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
    }
    const float s = m_state.dpi_scale;
    m_labelFmt.Reset();
    m_shortcutFmt.Reset();
    m_centerFmt.Reset();
    if (m_dwrite) {
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   13.0f * s, L"en-us", m_labelFmt.GetAddressOf());
        if (m_labelFmt) {
            m_labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_labelFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   11.5f * s, L"en-us", m_shortcutFmt.GetAddressOf());
        if (m_shortcutFmt) {
            m_shortcutFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_shortcutFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   11.5f * s, L"en-us", m_centerFmt.GetAddressOf());
        if (m_centerFmt) {
            m_centerFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_centerFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    if (!m_dcTarget && m_d2dFactory) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (SUCCEEDED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) && m_dcTarget) {
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x141A24), m_brBg.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x2B3548), m_brBorder.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1F293B), m_brHover.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x1B2332), m_brPill.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), m_brAccent.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
            m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0x232E42), m_brSep.GetAddressOf());
        }
    }
}

void AppMenuPopup::ReleaseD2D() {
    m_brBg.Reset();
    m_brBorder.Reset();
    m_brHover.Reset();
    m_brPill.Reset();
    m_brAccent.Reset();
    m_brOk.Reset();
    m_brText.Reset();
    m_brMuted.Reset();
    m_brSep.Reset();
    m_dcTarget.Reset();
}

AppMenuPopup::SubHit AppMenuPopup::HitTest(float x, float y) const {
    for (const auto& h : m_subHits) {
        if (x >= h.rect.left && x <= h.rect.right && y >= h.rect.top && y <= h.rect.bottom) {
            return h;
        }
    }
    return {};
}

// Original, minimalist BrowseBai geometric icons (clean, readable, self-explanatory)
void AppMenuPopup::DrawOriginalIcon(IconKind icon, const D2D1_RECT_F& r, ID2D1Brush* brush, bool accent_dot) {
    const float s = m_state.dpi_scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    const float lw = 1.4f * s;

    switch (icon) {
        case IconKind::NewTab:
            // Rounded top-tab capsule with crisp +
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 5.0f * s, cx + 6.0f * s, cy + 5.0f * s), 3.0f * s, 3.0f * s), brush, lw);
            m_dcTarget->DrawLine({cx - 3.0f * s, cy}, {cx + 3.0f * s, cy}, m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx, cy - 3.0f * s}, {cx, cy + 3.0f * s}, m_brAccent.Get(), lw);
            break;

        case IconKind::NewWindow:
            // Stacked dual window frames
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 3.0f * s, cx + 3.5f * s, cy + 5.5f * s), 2.0f * s, 2.0f * s), brush, lw);
            m_dcTarget->DrawLine({cx - 3.0f * s, cy - 5.5f * s}, {cx + 6.0f * s, cy - 5.5f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy - 5.5f * s}, {cx + 6.0f * s, cy + 2.5f * s}, brush, lw);
            break;

        case IconKind::PrivateEye:
            // Clean diamond shield with inner pupil dot
            m_dcTarget->DrawLine({cx, cy - 6.0f * s}, {cx + 5.5f * s, cy - 2.5f * s}, m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx + 5.5f * s, cy - 2.5f * s}, {cx, cy + 6.0f * s}, m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx, cy + 6.0f * s}, {cx - 5.5f * s, cy - 2.5f * s}, m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 2.5f * s}, {cx, cy - 6.0f * s}, m_brAccent.Get(), lw);
            m_dcTarget->FillEllipse(D2D1::Ellipse({cx, cy - 0.5f * s}, 1.8f * s, 1.8f * s), m_brAccent.Get());
            break;

        case IconKind::BookmarksBar:
            // Window outline with highlighted top strip
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.5f * s, cy - 5.0f * s, cx + 6.5f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s), brush, lw);
            m_dcTarget->FillRectangle(D2D1::RectF(cx - 5.0f * s, cy - 3.2f * s, cx + 5.0f * s, cy - 1.2f * s), m_brAccent.Get());
            break;

        case IconKind::HistoryClock:
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.8f * s, 5.8f * s), brush, lw);
            m_dcTarget->DrawLine({cx, cy - 3.4f * s}, {cx, cy}, brush, lw);
            m_dcTarget->DrawLine({cx, cy}, {cx + 2.8f * s, cy + 2.0f * s}, brush, lw);
            break;

        case IconKind::BookmarkRibbon:
            m_dcTarget->DrawLine({cx - 4.2f * s, cy - 5.5f * s}, {cx + 4.2f * s, cy - 5.5f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 4.2f * s, cy - 5.5f * s}, {cx + 4.2f * s, cy + 5.5f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 4.2f * s, cy + 5.5f * s}, {cx, cy + 2.2f * s}, brush, lw);
            m_dcTarget->DrawLine({cx, cy + 2.2f * s}, {cx - 4.2f * s, cy + 5.5f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 4.2f * s, cy + 5.5f * s}, {cx - 4.2f * s, cy - 5.5f * s}, brush, lw);
            break;

        case IconKind::DownloadsTray:
            m_dcTarget->DrawLine({cx, cy - 5.5f * s}, {cx, cy + 2.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 3.2f * s, cy - 1.0f * s}, {cx, cy + 2.4f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 3.2f * s, cy - 1.0f * s}, {cx, cy + 2.4f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy + 5.2f * s}, {cx + 5.5f * s, cy + 5.2f * s}, brush, lw);
            break;

        case IconKind::ExtensionsTiles:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f * s, cy - 5.5f * s, cx - 1.0f * s, cy - 1.0f * s), 1.2f * s, 1.2f * s), brush, lw);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.0f * s, cy - 5.5f * s, cx + 5.5f * s, cy - 1.0f * s), 1.2f * s, 1.2f * s), m_brAccent.Get(), lw);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f * s, cy + 1.0f * s, cx - 1.0f * s, cy + 5.5f * s), 1.2f * s, 1.2f * s), brush, lw);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.0f * s, cy + 1.0f * s, cx + 5.5f * s, cy + 5.5f * s), 1.2f * s, 1.2f * s), brush, lw);
            break;

        case IconKind::ClearSweep:
            // Minimal trash/wipe bin silhouette
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 3.5f * s}, {cx + 5.5f * s, cy - 3.5f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 2.2f * s, cy - 5.5f * s}, {cx + 2.2f * s, cy - 5.5f * s}, brush, lw);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4.0f * s, cy - 3.5f * s, cx + 4.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw);
            break;

        case IconKind::ZoomLens:
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx - 1.2f * s, cy - 1.2f * s}, 4.2f * s, 4.2f * s), brush, lw);
            m_dcTarget->DrawLine({cx + 2.0f * s, cy + 2.0f * s}, {cx + 5.5f * s, cy + 5.5f * s}, brush, lw);
            break;

        case IconKind::PrintDoc:
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 3.5f * s, cy - 5.5f * s, cx + 3.5f * s, cy - 2.0f * s), brush, lw);
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 2.0f * s, cx + 6.0f * s, cy + 3.0f * s), 1.5f * s, 1.5f * s), brush, lw);
            m_dcTarget->DrawRectangle(D2D1::RectF(cx - 3.5f * s, cy + 1.5f * s, cx + 3.5f * s, cy + 5.5f * s), brush, lw);
            break;

        case IconKind::FindPage:
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 4.0f * s}, {cx + 1.0f * s, cy - 4.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy}, {cx - 0.5f * s, cy}, brush, lw);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx + 2.2f * s, cy + 1.8f * s}, 2.8f * s, 2.8f * s), m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx + 4.2f * s, cy + 3.8f * s}, {cx + 6.0f * s, cy + 5.6f * s}, m_brAccent.Get(), lw);
            break;

        case IconKind::SavePage:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.0f * s, cy - 5.5f * s, cx + 5.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw);
            m_dcTarget->DrawLine({cx, cy - 2.5f * s}, {cx, cy + 2.8f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 2.5f * s, cy + 0.5f * s}, {cx, cy + 3.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 2.5f * s, cy + 0.5f * s}, {cx, cy + 3.0f * s}, brush, lw);
            break;

        case IconKind::TabStack:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 6.0f * s, cy - 4.5f * s, cx + 4.0f * s, cy + 2.5f * s), 2.0f * s, 2.0f * s), brush, lw);
            m_dcTarget->DrawLine({cx - 3.5f * s, cy + 5.0f * s}, {cx + 6.0f * s, cy + 5.0f * s}, m_brAccent.Get(), lw);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy - 1.5f * s}, {cx + 6.0f * s, cy + 5.0f * s}, m_brAccent.Get(), lw);
            break;

        case IconKind::DevCode:
            // Clean < > code brackets
            m_dcTarget->DrawLine({cx - 2.5f * s, cy - 4.0f * s}, {cx - 6.0f * s, cy}, brush, lw);
            m_dcTarget->DrawLine({cx - 6.0f * s, cy}, {cx - 2.5f * s, cy + 4.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 2.5f * s, cy - 4.0f * s}, {cx + 6.0f * s, cy}, brush, lw);
            m_dcTarget->DrawLine({cx + 6.0f * s, cy}, {cx + 2.5f * s, cy + 4.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx + 1.0f * s, cy - 4.5f * s}, {cx - 1.0f * s, cy + 4.5f * s}, m_brAccent.Get(), lw);
            break;

        case IconKind::ViewSource:
            m_dcTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.0f * s, cy - 5.5f * s, cx + 5.0f * s, cy + 5.5f * s), 1.5f * s, 1.5f * s), brush, lw);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy - 2.0f * s}, {cx + 2.8f * s, cy - 2.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 0.8f * s}, {cx + 2.0f * s, cy + 0.8f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 2.8f * s, cy + 3.4f * s}, {cx + 1.0f * s, cy + 3.4f * s}, brush, lw);
            break;

        case IconKind::SettingsGear:
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 2.6f * s, 2.6f * s), brush, lw);
            m_dcTarget->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.2f * s, 5.2f * s), brush, 1.1f * s);
            m_dcTarget->DrawLine({cx, cy - 6.6f * s}, {cx, cy - 4.8f * s}, brush, 1.6f * s);
            m_dcTarget->DrawLine({cx, cy + 4.8f * s}, {cx, cy + 6.6f * s}, brush, 1.6f * s);
            m_dcTarget->DrawLine({cx - 6.6f * s, cy}, {cx - 4.8f * s, cy}, brush, 1.6f * s);
            m_dcTarget->DrawLine({cx + 4.8f * s, cy}, {cx + 6.6f * s, cy}, brush, 1.6f * s);
            if (accent_dot) {
                m_dcTarget->FillEllipse(D2D1::Ellipse({cx + 5.5f * s, cy - 5.5f * s}, 3.0f * s, 3.0f * s), m_brOk.Get());
            }
            break;

        case IconKind::ExitDoor:
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 5.0f * s}, {cx, cy - 5.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy - 5.0f * s}, {cx - 5.5f * s, cy + 5.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 5.5f * s, cy + 5.0f * s}, {cx, cy + 5.0f * s}, brush, lw);
            m_dcTarget->DrawLine({cx - 1.5f * s, cy}, {cx + 5.5f * s, cy}, brush, lw);
            m_dcTarget->DrawLine({cx + 2.8f * s, cy - 2.8f * s}, {cx + 5.6f * s, cy}, brush, lw);
            m_dcTarget->DrawLine({cx + 2.8f * s, cy + 2.8f * s}, {cx + 5.6f * s, cy}, brush, lw);
            break;

        default:
            break;
    }
}

void AppMenuPopup::Paint(HDC dc) {
    EnsureD2D();
    if (!m_dcTarget) return;

    HDC mem_dc = CreateCompatibleDC(dc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = m_width;
    bmi.bmiHeader.biHeight = -m_height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(mem_dc);
        return;
    }
    HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

    RECT bind_rc{0, 0, m_width, m_height};
    if (SUCCEEDED(m_dcTarget->BindDC(mem_dc, &bind_rc))) {
        const float s = m_state.dpi_scale;
        const float wf = static_cast<float>(m_width);
        const float hf = static_cast<float>(m_height);

        m_dcTarget->BeginDraw();
        m_dcTarget->Clear(D2D1::ColorF(0x141A24));
        m_dcTarget->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), 8.0f * s, 8.0f * s),
            m_brBorder.Get(), 1.0f);

        for (const auto& row : m_rows) {
            if (row.kind == RowKind::Separator) {
                const float mid_y = (row.top + row.bottom) * 0.5f;
                m_dcTarget->DrawLine({10.0f * s, mid_y}, {wf - 10.0f * s, mid_y}, m_brSep.Get(), 1.0f);
                continue;
            }
            if (row.kind == RowKind::Footer) {
                if (m_labelFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_labelFmt.Get(), D2D1::RectF(14.0f * s, row.top, wf - 14.0f * s, row.bottom),
                                          m_brMuted.Get());
                }
                continue;
            }
            if (row.kind == RowKind::Action) {
                const bool hov = (m_hoverCmd == row.cmd);
                if (hov) {
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(6.0f * s, row.top + 1.0f, wf - 6.0f * s, row.bottom - 1.0f), 6.0f * s, 6.0f * s),
                        m_brHover.Get());
                }
                DrawOriginalIcon(row.icon, D2D1::RectF(14.0f * s, row.top, 36.0f * s, row.bottom),
                                 hov ? m_brText.Get() : m_brMuted.Get(),
                                 row.cmd == AppMenuCommand::Settings && m_state.update_available);
                if (m_labelFmt) {
                    m_dcTarget->DrawTextW(row.label.c_str(), static_cast<UINT32>(row.label.size()),
                                          m_labelFmt.Get(), D2D1::RectF(42.0f * s, row.top, wf - 92.0f * s, row.bottom),
                                          m_brText.Get());
                }
                if (!row.shortcut.empty() && m_shortcutFmt) {
                    m_dcTarget->DrawTextW(row.shortcut.c_str(), static_cast<UINT32>(row.shortcut.size()),
                                          m_shortcutFmt.Get(), D2D1::RectF(wf - 110.0f * s, row.top, wf - 14.0f * s, row.bottom),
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

        // Draw inline pills for Bookmarks Bar On/Off and Zoom - / % / + / Fullscreen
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
                    m_dcTarget->DrawLine({cx - d, cy - d}, {cx - d + t, cy - d}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx - d, cy - d}, {cx - d, cy - d + t}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx + d, cy - d}, {cx + d - t, cy - d}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx + d, cy - d}, {cx + d, cy - d + t}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx - d, cy + d}, {cx - d + t, cy + d}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx - d, cy + d}, {cx - d, cy + d - t}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx + d, cy + d}, {cx + d - t, cy + d}, m_brText.Get(), 1.4f * s);
                    m_dcTarget->DrawLine({cx + d, cy + d}, {cx + d, cy + d - t}, m_brText.Get(), 1.4f * s);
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

    BitBlt(dc, 0, 0, m_width, m_height, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(dib);
    DeleteDC(mem_dc);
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
                if (hit.cmd == AppMenuCommand::ToggleBookmarksBarOn) m_state.bookmarks_bar_visible = true;
                else if (hit.cmd == AppMenuCommand::ToggleBookmarksBarOff) m_state.bookmarks_bar_visible = false;
                else if (hit.cmd == AppMenuCommand::ZoomIn) m_state.zoom_percent = std::min(300, m_state.zoom_percent + 10);
                else if (hit.cmd == AppMenuCommand::ZoomOut) m_state.zoom_percent = std::max(25, m_state.zoom_percent - 10);
                else if (hit.cmd == AppMenuCommand::ZoomReset) m_state.zoom_percent = 100;

                if (hit.close_on_click) Hide();
                else InvalidateRect(m_hwnd, nullptr, FALSE);

                if (m_onCommand) m_onCommand(hit.cmd);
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
