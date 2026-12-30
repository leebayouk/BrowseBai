#include "ui_popups.hpp"
#include "d2d_shared.hpp"
#include "config.hpp"

#include <windowsx.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace browsebai {

namespace {
constexpr wchar_t kAutoPopupClass[] = L"BrowseBaiFrostedAutocomplete";
constexpr wchar_t kTabCardClass[] = L"BrowseBaiFrostedTabCard";

void ConfigureEllipsis(IDWriteFactory* dwrite, IDWriteTextFormat* fmt) {
    if (!dwrite || !fmt) return;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt, ellipsis.GetAddressOf())) && ellipsis) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt->SetTrimming(&trim, ellipsis.Get());
    }
}
} // namespace

AutocompletePopup::~AutocompletePopup() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    ReleaseD2D();
}

bool AutocompletePopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void AutocompletePopup::SetAccentRgb(uint32_t rgb) {
    m_accentRgb = rgb;
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AutocompletePopup::SetChromeTheme(std::string_view theme_id) {
    m_theme = GetChromeThemeTokens(theme_id);
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool AutocompletePopup::EnsureD2D() {
    if (!m_d2dFactory) {
        m_d2dFactory = GetSharedD2DFactory();
        if (!m_d2dFactory) return false;
    }
    if (!m_dwrite) {
        m_dwrite = GetSharedDWriteFactory();
        if (!m_dwrite) return false;
    }
    if (!m_dcTarget) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu), m_brDynamic.GetAddressOf());
    }
    if (!m_titleFmt) {
        const float s = m_scale;
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 13.0f * s, L"en-us", m_titleFmt.GetAddressOf());
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 11.2f * s, L"en-us", m_subFmt.GetAddressOf());
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 10.5f * s, L"en-us", m_badgeFmt.GetAddressOf());
        if (m_titleFmt) {
            m_titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwrite.Get(), m_titleFmt.Get());
        }
        if (m_subFmt) {
            m_subFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_subFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwrite.Get(), m_subFmt.Get());
        }
        if (m_badgeFmt) {
            m_badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_badgeFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget != nullptr;
}

void AutocompletePopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_titleFmt.Reset();
    m_subFmt.Reset();
    m_badgeFmt.Reset();
    m_dcTarget.Reset();
    m_buffer.Release();
}

void AutocompletePopup::Show(HINSTANCE hInst, HWND owner, int left_screen_x, int top_screen_y, int width_px,
                             float dpi_scale, uint32_t accent_rgb,
                             std::vector<AutocompletePopupRow> rows,
                             std::function<void(int index)> on_select) {
    if (rows.empty()) {
        Hide();
        return;
    }

    const float new_scale = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(new_scale - m_scale) > 0.02f) {
        m_scale = new_scale;
        m_titleFmt.Reset();
        m_subFmt.Reset();
        m_badgeFmt.Reset();
    }
    m_accentRgb = accent_rgb;
    m_rows = std::move(rows);
    m_onSelect = std::move(on_select);
    m_selectedIndex = -1;
    m_hoverIndex = -1;

    m_rowHeight = static_cast<int>(std::lround(42.0f * m_scale));
    m_padY = static_cast<int>(std::lround(6.0f * m_scale));
    m_width = std::max<int>(static_cast<int>(std::lround(260.0f * m_scale)), width_px);
    m_height = static_cast<int>(m_rows.size()) * m_rowHeight + m_padY * 2;

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = kAutoPopupClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kAutoPopupClass, L"",
            WS_POPUP,
            left_screen_x, top_screen_y, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    POINT anc{left_screen_x, top_screen_y};
    HMONITOR mon = MonitorFromPoint(anc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int x = left_screen_x;
    int y = top_screen_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (x + m_width > mi.rcWork.right - 8) x = mi.rcWork.right - m_width - 8;
        if (x < mi.rcWork.left + 8) x = mi.rcWork.left + 8;
        if (y + m_height > mi.rcWork.bottom - 8) y = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - m_height - 8);
    }

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, m_width, m_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AutocompletePopup::Hide() {
    m_rows.clear();
    m_rows.shrink_to_fit();
    m_selectedIndex = -1;
    m_hoverIndex = -1;
    m_trackingMouse = false;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buffer.Release();
}

void AutocompletePopup::MoveSelection(int delta) {
    const int n = static_cast<int>(m_rows.size());
    if (n <= 0) return;
    if (m_selectedIndex < 0) {
        m_selectedIndex = (delta > 0) ? 0 : (n - 1);
    } else {
        m_selectedIndex = (m_selectedIndex + delta + n) % n;
    }
    if (IsVisible()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

int AutocompletePopup::HitTestRow(float py) const {
    if (py < static_cast<float>(m_padY)) return -1;
    const int idx = static_cast<int>((py - static_cast<float>(m_padY)) / static_cast<float>(m_rowHeight));
    if (idx < 0 || idx >= static_cast<int>(m_rows.size())) return -1;
    return idx;
}

void AutocompletePopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_dcTarget || !m_brDynamic) return;
    if (!m_buffer.Ensure(paint_dc, m_width, m_height)) return;

    RECT bind_rc{0, 0, m_width, m_height};
    if (SUCCEEDED(m_dcTarget->BindDC(m_buffer.dc, &bind_rc))) {
        const float s = m_scale;
        const float wf = static_cast<float>(m_width);
        const float hf = static_cast<float>(m_height);

        m_dcTarget->BeginDraw();

        m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg));
        m_dcTarget->FillRectangle(D2D1::RectF(0, 0, wf, hf), m_brDynamic.Get());

        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.08f));
        m_dcTarget->DrawLine({1.0f, 1.0f}, {wf - 1.0f, 1.0f}, m_brDynamic.Get(), 1.0f);

        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
            const auto& row = m_rows[static_cast<size_t>(i)];
            const float y1 = static_cast<float>(m_padY + i * m_rowHeight);
            const float y2 = y1 + static_cast<float>(m_rowHeight);
            const bool selected = (i == m_selectedIndex);
            const bool hovered = (i == m_hoverIndex);

            if (selected || hovered) {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(6.0f * s, y1 + 2.0f * s, wf - 6.0f * s, y2 - 2.0f * s),
                    8.0f * s, 8.0f * s);
                m_brDynamic->SetColor(D2D1::ColorF(selected ? m_theme.hover_bg : m_theme.pill_bg));
                m_dcTarget->FillRoundedRectangle(rr, m_brDynamic.Get());
                if (selected) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.95f));
                    m_dcTarget->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(6.0f * s, y1 + 8.0f * s, 9.0f * s, y2 - 8.0f * s), 1.5f * s, 1.5f * s),
                        m_brDynamic.Get());
                }
            }

            const float bsz = 22.0f * s;
            const float bx = 14.0f * s;
            const float by = (y1 + y2 - bsz) * 0.5f;
            const D2D1_ROUNDED_RECT badge_rr = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bsz, by + bsz), 6.0f * s, 6.0f * s);
            const bool is_open_tab = (row.kind == "opentab");
            const bool is_bm = (row.kind == "bookmark");
            const bool is_search = (row.kind == "search");
            const uint32_t badge_bg = is_open_tab ? 0x10B981u : (is_bm ? m_accentRgb : (is_search ? 0x6366F1u : 0x334155u));
            m_brDynamic->SetColor(D2D1::ColorF(badge_bg, (is_bm || is_open_tab) ? 0.24f : 0.45f));
            m_dcTarget->FillRoundedRectangle(badge_rr, m_brDynamic.Get());

            if (m_badgeFmt) {
                const wchar_t* glyph = is_open_tab ? L"\u21B3" : (is_bm ? L"\u2605" : (is_search ? L"Q" : L"\u25CF"));
                const uint32_t glyph_fg = is_open_tab ? 0x34D399u : (is_bm ? m_accentRgb : (is_search ? 0xA5B4FCu : 0x94A3B8u));
                m_brDynamic->SetColor(D2D1::ColorF(glyph_fg));
                m_dcTarget->DrawTextW(glyph, 1, m_badgeFmt.Get(), badge_rr.rect, m_brDynamic.Get());
            }
            if (is_open_tab && m_badgeFmt) {
                const D2D1_ROUNDED_RECT sw_rr = D2D1::RoundedRect(
                    D2D1::RectF(wf - 92.0f * s, y1 + 9.0f * s, wf - 12.0f * s, y2 - 9.0f * s), 6.0f * s, 6.0f * s);
                m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, 0.20f));
                m_dcTarget->FillRoundedRectangle(sw_rr, m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(0x34D399u));
                m_dcTarget->DrawTextW(L"Switch tab", 10, m_badgeFmt.Get(), sw_rr.rect, m_brDynamic.Get());
            }

            const float text_x = bx + bsz + 10.0f * s;
            const float text_r = is_open_tab ? (wf - 98.0f * s) : (wf - 14.0f * s);
            const bool show_sub = !row.url.empty() && row.url != row.title && !is_search;

            if (m_titleFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(selected ? 0xF8FAFCu : m_theme.text));
                const D2D1_RECT_F tr = show_sub
                    ? D2D1::RectF(text_x, y1 + 4.0f * s, text_r, y1 + 22.0f * s)
                    : D2D1::RectF(text_x, y1 + 2.0f * s, text_r, y2 - 2.0f * s);
                m_dcTarget->DrawTextW(row.title.c_str(), static_cast<UINT32>(row.title.size()),
                                      m_titleFmt.Get(), tr, m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (show_sub && m_subFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
                const D2D1_RECT_F ur = D2D1::RectF(text_x, y1 + 21.0f * s, text_r, y2 - 4.0f * s);
                m_dcTarget->DrawTextW(row.url.c_str(), static_cast<UINT32>(row.url.size()),
                                      m_subFmt.Get(), ur, m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
        m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.10f));
        m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

        const HRESULT hr = m_dcTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseD2D();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (m_buffer.dc) {
        BitBlt(paint_dc, 0, 0, m_width, m_height, m_buffer.dc, 0, 0, SRCCOPY);
    }
}

LRESULT CALLBACK AutocompletePopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AutocompletePopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<AutocompletePopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<AutocompletePopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_trackingMouse = true;
            }
            const int idx = self->HitTestRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (idx != self->m_hoverIndex) {
                self->m_hoverIndex = idx;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_trackingMouse = false;
            if (self->m_hoverIndex != -1) {
                self->m_hoverIndex = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const int idx = self->HitTestRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (idx >= 0 && idx < static_cast<int>(self->m_rows.size()) && self->m_onSelect) {
                self->m_selectedIndex = idx;
                auto cb = self->m_onSelect;
                cb(idx);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

TabHoverCardPopup::~TabHoverCardPopup() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    ReleaseD2D();
}

bool TabHoverCardPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

bool TabHoverCardPopup::EnsureD2D() {
    if (!m_d2dFactory) {
        m_d2dFactory = GetSharedD2DFactory();
        if (!m_d2dFactory) return false;
    }
    if (!m_dwrite) {
        m_dwrite = GetSharedDWriteFactory();
        if (!m_dwrite) return false;
    }
    if (!m_dcTarget) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu), m_brDynamic.GetAddressOf());
    }
    if (!m_titleFmt) {
        const float s = m_scale;
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 12.8f * s, L"en-us", m_titleFmt.GetAddressOf());
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 11.2f * s, L"en-us", m_hostFmt.GetAddressOf());
        m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 10.5f * s, L"en-us", m_pillFmt.GetAddressOf());
        if (m_titleFmt) {
            m_titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwrite.Get(), m_titleFmt.Get());
        }
        if (m_hostFmt) {
            m_hostFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_hostFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwrite.Get(), m_hostFmt.Get());
        }
        if (m_pillFmt) {
            m_pillFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_pillFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_pillFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget != nullptr;
}

void TabHoverCardPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_titleFmt.Reset();
    m_hostFmt.Reset();
    m_pillFmt.Reset();
    m_dcTarget.Reset();
    m_buffer.Release();
}

void TabHoverCardPopup::Show(HINSTANCE hInst, HWND owner, int anchor_left_x, int anchor_top_y,
                             float dpi_scale, uint32_t accent_rgb, const TabHoverCardData& data) {
    const float new_scale = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(new_scale - m_scale) > 0.02f) {
        m_scale = new_scale;
        m_titleFmt.Reset();
        m_hostFmt.Reset();
        m_pillFmt.Reset();
    }
    m_accentRgb = accent_rgb;
    m_data = data;
    m_width = static_cast<int>(std::lround(268.0f * m_scale));
    m_height = static_cast<int>(std::lround(82.0f * m_scale));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kTabCardClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
            kTabCardClass, L"",
            WS_POPUP,
            anchor_left_x, anchor_top_y, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    POINT anc{anchor_left_x, anchor_top_y};
    HMONITOR mon = MonitorFromPoint(anc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int x = anchor_left_x;
    int y = anchor_top_y;
    if (GetMonitorInfoW(mon, &mi)) {
        if (x + m_width > mi.rcWork.right - 8) x = mi.rcWork.right - m_width - 8;
        if (x < mi.rcWork.left + 8) x = mi.rcWork.left + 8;
        if (y + m_height > mi.rcWork.bottom - 8) y = mi.rcWork.bottom - m_height - 8;
    }

    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, m_width, m_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TabHoverCardPopup::SetChromeTheme(std::string_view theme_id) {
    m_theme = GetChromeThemeTokens(theme_id);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TabHoverCardPopup::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buffer.Release();
}

void TabHoverCardPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_dcTarget || !m_brDynamic) return;
    if (!m_buffer.Ensure(paint_dc, m_width, m_height)) return;

    RECT bind_rc{0, 0, m_width, m_height};
    if (SUCCEEDED(m_dcTarget->BindDC(m_buffer.dc, &bind_rc))) {
        const float s = m_scale;
        const float wf = static_cast<float>(m_width);
        const float hf = static_cast<float>(m_height);

        m_dcTarget->BeginDraw();

        m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg));
        m_dcTarget->FillRectangle(D2D1::RectF(0, 0, wf, hf), m_brDynamic.Get());

        m_brDynamic->SetColor(D2D1::ColorF(m_data.is_private ? 0xA855F7u : m_accentRgb, 0.85f));
        m_dcTarget->FillRectangle(D2D1::RectF(0, 0, wf, 2.2f * s), m_brDynamic.Get());
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.06f));
        m_dcTarget->DrawLine({6.0f * s, 2.6f * s}, {wf - 6.0f * s, 2.6f * s}, m_brDynamic.Get(), 1.0f);

        const float pad_x = 12.0f * s;
        if (m_titleFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.text));
            const std::wstring& ttl = m_data.title.empty() ? L"New Tab" : m_data.title;
            m_dcTarget->DrawTextW(ttl.c_str(), static_cast<UINT32>(ttl.size()), m_titleFmt.Get(),
                                  D2D1::RectF(pad_x, 9.0f * s, wf - pad_x, 29.0f * s), m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (m_hostFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
            const std::wstring& hst = m_data.host.empty() ? L"browsebai://newtab" : m_data.host;
            m_dcTarget->DrawTextW(hst.c_str(), static_cast<UINT32>(hst.size()), m_hostFmt.Get(),
                                  D2D1::RectF(pad_x, 29.0f * s, wf - pad_x, 47.0f * s), m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (m_data.is_protected && m_pillFmt) {
            const float pw = 68.0f * s;
            const D2D1_ROUNDED_RECT ppr = D2D1::RoundedRect(
                D2D1::RectF(wf - pad_x - pw, 52.0f * s, wf - pad_x, 72.0f * s), 9.0f * s, 9.0f * s);
            m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.18f));
            m_dcTarget->FillRoundedRectangle(ppr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.55f));
            m_dcTarget->DrawRoundedRectangle(ppr, m_brDynamic.Get(), 1.0f);
            m_brDynamic->SetColor(D2D1::ColorF(0x6EE7B7u));
            m_dcTarget->DrawTextW(L"Protected", 9, m_pillFmt.Get(), ppr.rect, m_brDynamic.Get());
        }

        if (!m_data.status_label.empty() && m_pillFmt) {
            const float pill_w = ComputeHoverCardStatusPillWidth(wf, pad_x, s, m_data.status_label.size(), m_data.is_protected);
            const D2D1_ROUNDED_RECT pr = D2D1::RoundedRect(
                D2D1::RectF(pad_x, 52.0f * s, pad_x + pill_w, 72.0f * s), 9.0f * s, 9.0f * s);
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb, 0.18f));
            m_dcTarget->FillRoundedRectangle(pr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb, 0.55f));
            m_dcTarget->DrawRoundedRectangle(pr, m_brDynamic.Get(), 1.0f);
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb));
            m_dcTarget->DrawTextW(m_data.status_label.c_str(), static_cast<UINT32>(m_data.status_label.size()),
                                  m_pillFmt.Get(), pr.rect, m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
        m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);

        const HRESULT hr = m_dcTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseD2D();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (m_buffer.dc) {
        BitBlt(paint_dc, 0, 0, m_width, m_height, m_buffer.dc, 0, 0, SRCCOPY);
    }
}

LRESULT CALLBACK TabHoverCardPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TabHoverCardPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<TabHoverCardPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TabHoverCardPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}


namespace {
constexpr const wchar_t* kToastClassName = L"BrowseBaiToastPopupWindow";
constexpr UINT_PTR kToastHideTimerId = 4201;
} // namespace

ToastPopup::~ToastPopup() {
    m_fade.Stop(m_hwnd);
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool ToastPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void ToastPopup::SetChromeTheme(std::string_view theme_id) {
    m_theme = GetChromeThemeTokens(theme_id);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ToastPopup::Hide() {
    m_fade.Stop(m_hwnd);
    if (m_hwnd) {
        KillTimer(m_hwnd, kToastHideTimerId);
        ShowWindow(m_hwnd, SW_HIDE);
    }
    ReleaseD2D();
}

bool ToastPopup::EnsureD2D() {
    if (!m_d2dFactory) {
        m_d2dFactory = GetSharedD2DFactory();
        if (!m_d2dFactory) return false;
    }
    if (!m_dwFactory) {
        m_dwFactory = GetSharedDWriteFactory();
        if (!m_dwFactory) return false;
    }
    if (!m_dcTarget) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    if (!m_brDynamic && m_dcTarget) {
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu), m_brDynamic.GetAddressOf());
    }
    if (!m_textFmt && m_dwFactory) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      13.0f * m_scale, L"en-us", m_textFmt.GetAddressOf());
        if (m_textFmt) {
            m_textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_textFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwFactory.Get(), m_textFmt.Get());
        }
    }
    return m_dcTarget && m_brDynamic;
}

void ToastPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_textFmt.Reset();
    m_dcTarget.Reset();
}

void ToastPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D()) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(paint_dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(m_theme.bar_bg));

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.pill_bg));
    m_dcTarget->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, hf), m_brDynamic.Get());

    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb));
    m_dcTarget->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(12.0f * s, (hf - 8.0f * s) * 0.5f, 20.0f * s, (hf + 8.0f * s) * 0.5f), 4.0f * s, 4.0f * s),
        m_brDynamic.Get());

    if (m_textFmt && !m_message.empty()) {
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.text));
        m_dcTarget->DrawTextW(m_message.c_str(), static_cast<UINT32>(m_message.size()),
                              m_textFmt.Get(), D2D1::RectF(28.0f * s, 0.0f, wf - 14.0f * s, hf), m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.10f));
    m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseD2D();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ToastPopup::Show(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
                      const std::wstring& message, int bottom_offset_px) {
    if (message.empty() || !owner || IsIconic(owner)) return;
    const float next_scale = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_scale - m_scale) > 0.01f) {
        m_scale = next_scale;
        m_textFmt.Reset();
    }
    m_accentRgb = accent_rgb;
    m_message = message;

    const float s = m_scale;
    m_height = static_cast<int>(std::lround(38.0f * s));
    const int est_w = static_cast<int>(std::lround(static_cast<float>(message.size()) * 7.6f * s + 52.0f * s));
    m_width = std::clamp(est_w, static_cast<int>(std::lround(170.0f * s)), static_cast<int>(std::lround(460.0f * s)));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kToastClassName;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kToastClassName, L"",
            WS_POPUP,
            0, 0, m_width, m_height, owner, nullptr, hInst, this);
        if (!m_hwnd) return;

        DWORD corner = 2;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    RECT rc{};
    GetClientRect(owner, &rc);
    POINT br{rc.right - m_width - static_cast<int>(std::lround(18.0f * s)),
             rc.bottom - m_height - bottom_offset_px};
    ClientToScreen(owner, &br);
    HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const LONG min_x = mi.rcWork.left + 8;
        const LONG min_y = mi.rcWork.top + 8;
        const LONG max_x = std::max<LONG>(min_x, mi.rcWork.right - static_cast<LONG>(m_width) - 8);
        const LONG max_y = std::max<LONG>(min_y, mi.rcWork.bottom - static_cast<LONG>(m_height) - 8);
        br.x = std::clamp<LONG>(br.x, min_x, max_x);
        br.y = std::clamp<LONG>(br.y, min_y, max_y);
    }

    SetWindowPos(m_hwnd, HWND_TOP, br.x, br.y, m_width, m_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_fade.Begin(m_hwnd, 75);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    KillTimer(m_hwnd, kToastHideTimerId);
    SetTimer(m_hwnd, kToastHideTimerId, 2600, nullptr);
}

LRESULT CALLBACK ToastPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ToastPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<ToastPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<ToastPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONUP:
            self->Hide();
            return 0;
        case WM_TIMER:
            if (self->m_fade.HandleTimer(hwnd, wp)) return 0;
            if (wp == kToastHideTimerId) {
                self->Hide();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace browsebai
