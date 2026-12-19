#include "ui_popups.hpp"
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

bool AutocompletePopup::CachedBuffer::Ensure(HDC ref_dc, int nw, int nh) {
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

void AutocompletePopup::CachedBuffer::Release() {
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

bool AutocompletePopup::EnsureD2D() {
    if (!m_d2dFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf()))) return false;
    }
    if (!m_dwrite) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) return false;
    }
    if (!m_dcTarget) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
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
    m_selectedIndex = -1;
    m_hoverIndex = -1;
    m_trackingMouse = false;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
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

        m_brDynamic->SetColor(D2D1::ColorF(0x161F2Eu));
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
                m_brDynamic->SetColor(D2D1::ColorF(selected ? 0x26344Au : 0x1F2C40u));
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
                m_brDynamic->SetColor(D2D1::ColorF(selected ? 0xF8FAFCu : 0xE2E8F0u));
                const D2D1_RECT_F tr = show_sub
                    ? D2D1::RectF(text_x, y1 + 4.0f * s, text_r, y1 + 22.0f * s)
                    : D2D1::RectF(text_x, y1 + 2.0f * s, text_r, y2 - 2.0f * s);
                m_dcTarget->DrawTextW(row.title.c_str(), static_cast<UINT32>(row.title.size()),
                                      m_titleFmt.Get(), tr, m_brDynamic.Get());
            }
            if (show_sub && m_subFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u));
                const D2D1_RECT_F ur = D2D1::RectF(text_x, y1 + 21.0f * s, text_r, y2 - 4.0f * s);
                m_dcTarget->DrawTextW(row.url.c_str(), static_cast<UINT32>(row.url.size()),
                                      m_subFmt.Get(), ur, m_brDynamic.Get());
            }
        }

        m_brDynamic->SetColor(D2D1::ColorF(0x364761u));
        m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.10f));
        m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

        const HRESULT hr = m_dcTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
    }
    BitBlt(paint_dc, 0, 0, m_width, m_height, m_buffer.dc, 0, 0, SRCCOPY);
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

bool TabHoverCardPopup::CachedBuffer::Ensure(HDC ref_dc, int nw, int nh) {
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

void TabHoverCardPopup::CachedBuffer::Release() {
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
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf()))) return false;
    }
    if (!m_dwrite) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())))) return false;
    }
    if (!m_dcTarget) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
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

void TabHoverCardPopup::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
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

        m_brDynamic->SetColor(D2D1::ColorF(0x182233u));
        m_dcTarget->FillRectangle(D2D1::RectF(0, 0, wf, hf), m_brDynamic.Get());

        m_brDynamic->SetColor(D2D1::ColorF(m_data.is_private ? 0xA855F7u : m_accentRgb, 0.85f));
        m_dcTarget->FillRectangle(D2D1::RectF(0, 0, wf, 2.2f * s), m_brDynamic.Get());

        const float pad_x = 12.0f * s;
        if (m_titleFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(0xF1F5F9u));
            const std::wstring& ttl = m_data.title.empty() ? L"New Tab" : m_data.title;
            m_dcTarget->DrawTextW(ttl.c_str(), static_cast<UINT32>(ttl.size()), m_titleFmt.Get(),
                                  D2D1::RectF(pad_x, 9.0f * s, wf - pad_x, 29.0f * s), m_brDynamic.Get());
        }
        if (m_hostFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u));
            const std::wstring& hst = m_data.host.empty() ? L"browsebai://newtab" : m_data.host;
            m_dcTarget->DrawTextW(hst.c_str(), static_cast<UINT32>(hst.size()), m_hostFmt.Get(),
                                  D2D1::RectF(pad_x, 29.0f * s, wf - pad_x, 47.0f * s), m_brDynamic.Get());
        }

        if (!m_data.status_label.empty() && m_pillFmt) {
            const float pill_w = std::clamp(static_cast<float>(m_data.status_label.size()) * 6.8f * s + 22.0f * s,
                                            60.0f * s, wf - pad_x * 2.0f);
            const D2D1_ROUNDED_RECT pr = D2D1::RoundedRect(
                D2D1::RectF(pad_x, 52.0f * s, pad_x + pill_w, 72.0f * s), 9.0f * s, 9.0f * s);
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb, 0.18f));
            m_dcTarget->FillRoundedRectangle(pr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb, 0.55f));
            m_dcTarget->DrawRoundedRectangle(pr, m_brDynamic.Get(), 1.0f);
            m_brDynamic->SetColor(D2D1::ColorF(m_data.status_rgb));
            m_dcTarget->DrawTextW(m_data.status_label.c_str(), static_cast<UINT32>(m_data.status_label.size()),
                                  m_pillFmt.Get(), pr.rect, m_brDynamic.Get());
        }

        m_brDynamic->SetColor(D2D1::ColorF(0x364761u));
        m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);

        const HRESULT hr = m_dcTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
    }
    BitBlt(paint_dc, 0, 0, m_width, m_height, m_buffer.dc, 0, 0, SRCCOPY);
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
constexpr const wchar_t* kNotesClassName = L"BrowseBaiQuickNotesWindow";
constexpr int kNotesEditId = 4101;
constexpr int kNotesCopyId = 4102;
constexpr int kNotesClearId = 4103;
constexpr int kNotesCountId = 4104;
} // namespace

QuickNotesPopup::~QuickNotesPopup() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_font) { DeleteObject(m_font); m_font = nullptr; }
    if (m_uiFont) { DeleteObject(m_uiFont); m_uiFont = nullptr; }
    if (m_bgBrush) { DeleteObject(m_bgBrush); m_bgBrush = nullptr; }
    if (m_barBrush) { DeleteObject(m_barBrush); m_barBrush = nullptr; }
}

bool QuickNotesPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void QuickNotesPopup::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void QuickNotesPopup::Toggle(HINSTANCE hInst, HWND owner, float dpi_scale,
                             const std::wstring& initial_text,
                             std::function<void(const std::wstring&)> on_change) {
    m_onChange = std::move(on_change);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        return;
    }
    m_scale = std::clamp(dpi_scale, 1.0f, 3.0f);
    const float s = m_scale;
    const int w = static_cast<int>(std::lround(336.0f * s));
    const int h = static_cast<int>(std::lround(390.0f * s));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kNotesClassName;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kNotesClassName, L"Quick Notes",
            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
            0, 0, w, h, owner, nullptr, hInst, this);
        if (!m_hwnd) return;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
        DWORD corner = 2;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

        m_bgBrush = CreateSolidBrush(RGB(20, 28, 43));
        m_barBrush = CreateSolidBrush(RGB(24, 34, 52));
        m_font = CreateFontW(-static_cast<int>(std::lround(14.0f * s)), 0, 0, 0, FW_NORMAL,
                             FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        m_uiFont = CreateFontW(-static_cast<int>(std::lround(11.5f * s)), 0, 0, 0, FW_SEMIBOLD,
                               FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        m_btnCopy = CreateWindowExW(0, L"BUTTON", L"Copy All", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    8, 6, 68, 22, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kNotesCopyId)), hInst, nullptr);
        m_btnClear = CreateWindowExW(0, L"BUTTON", L"Clear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                     82, 6, 52, 22, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kNotesClearId)), hInst, nullptr);
        m_lblCount = CreateWindowExW(0, L"STATIC", L"0 chars", WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
                                     140, 6, 170, 22, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kNotesCountId)), hInst, nullptr);
        m_edit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            10, 38, w - 20, h - 48, m_hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kNotesEditId)), hInst, nullptr);
        if (m_edit && m_font) SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        if (m_uiFont) {
            if (m_btnCopy) SendMessageW(m_btnCopy, WM_SETFONT, reinterpret_cast<WPARAM>(m_uiFont), TRUE);
            if (m_btnClear) SendMessageW(m_btnClear, WM_SETFONT, reinterpret_cast<WPARAM>(m_uiFont), TRUE);
            if (m_lblCount) SendMessageW(m_lblCount, WM_SETFONT, reinterpret_cast<WPARAM>(m_uiFont), TRUE);
        }
    }

    if (m_edit) {
        m_suppressChange = true;
        SetWindowTextW(m_edit, initial_text.c_str());
        m_suppressChange = false;
    }
    if (m_lblCount) {
        const std::wstring cnt = Utf8ToWide(FormatQuickNotesCount(initial_text.size()));
        SetWindowTextW(m_lblCount, cnt.c_str());
    }

    RECT owner_rc{};
    GetWindowRect(owner, &owner_rc);
    const int x = std::max<int>(owner_rc.left + 16, owner_rc.right - w - 24);
    const int y = owner_rc.top + static_cast<int>(std::lround(84.0f * s));
    SetWindowPos(m_hwnd, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
    if (m_edit) SetFocus(m_edit);
}

LRESULT CALLBACK QuickNotesPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    QuickNotesPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<QuickNotesPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<QuickNotesPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_ERASEBKGND: {
            if (self->m_bgBrush) {
                HDC dc = reinterpret_cast<HDC>(wp);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(dc, &rc, self->m_bgBrush);
                if (self->m_barBrush) {
                    const int bar_h = static_cast<int>(std::lround(34.0f * self->m_scale));
                    RECT brc{0, 0, rc.right, bar_h};
                    FillRect(dc, &brc, self->m_barBrush);
                }
                return 1;
            }
            return 0;
        }
        case WM_SIZE: {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const float s = self->m_scale;
            const int bar_h = static_cast<int>(std::lround(34.0f * s));
            const int btn_h = static_cast<int>(std::lround(22.0f * s));
            const int btn_y = (bar_h - btn_h) / 2;
            const int copy_w = static_cast<int>(std::lround(68.0f * s));
            const int clr_w = static_cast<int>(std::lround(52.0f * s));
            if (self->m_btnCopy) MoveWindow(self->m_btnCopy, static_cast<int>(8 * s), btn_y, copy_w, btn_h, TRUE);
            if (self->m_btnClear) MoveWindow(self->m_btnClear, static_cast<int>(14 * s) + copy_w, btn_y, clr_w, btn_h, TRUE);
            const int lbl_x = static_cast<int>(20 * s) + copy_w + clr_w;
            if (self->m_lblCount) MoveWindow(self->m_lblCount, lbl_x, btn_y, std::max<int>(40, rc.right - lbl_x - static_cast<int>(10 * s)), btn_h, TRUE);
            if (self->m_edit) {
                MoveWindow(self->m_edit, 10, bar_h + 6, std::max<int>(40, rc.right - 20), std::max<int>(40, rc.bottom - bar_h - 14), TRUE);
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(148, 163, 184));
            SetBkColor(hdc, RGB(24, 34, 52));
            return reinterpret_cast<LRESULT>(self->m_barBrush ? self->m_barBrush : self->m_bgBrush);
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(226, 232, 240));
            SetBkColor(hdc, RGB(20, 28, 43));
            return reinterpret_cast<LRESULT>(self->m_bgBrush);
        }
        case WM_COMMAND: {
            const int cid = LOWORD(wp);
            const int code = HIWORD(wp);
            if (cid == kNotesEditId && code == EN_CHANGE && !self->m_suppressChange && self->m_edit) {
                const int len = GetWindowTextLengthW(self->m_edit);
                std::wstring buf(static_cast<size_t>(std::max(0, len)), L'\0');
                if (len > 0) GetWindowTextW(self->m_edit, buf.data(), len + 1);
                if (self->m_lblCount) {
                    const std::wstring cnt = Utf8ToWide(FormatQuickNotesCount(buf.size()));
                    SetWindowTextW(self->m_lblCount, cnt.c_str());
                }
                if (self->m_onChange) self->m_onChange(buf);
            } else if (cid == kNotesCopyId && code == BN_CLICKED && self->m_edit) {
                const int len = GetWindowTextLengthW(self->m_edit);
                if (len > 0 && OpenClipboard(hwnd)) {
                    std::wstring buf(static_cast<size_t>(len), L'\0');
                    GetWindowTextW(self->m_edit, buf.data(), len + 1);
                    EmptyClipboard();
                    const size_t bytes = (buf.size() + 1) * sizeof(wchar_t);
                    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (hm) {
                        void* p = GlobalLock(hm);
                        if (p) { std::memcpy(p, buf.c_str(), bytes); GlobalUnlock(hm); SetClipboardData(CF_UNICODETEXT, hm); }
                        else GlobalFree(hm);
                    }
                    CloseClipboard();
                }
            } else if (cid == kNotesClearId && code == BN_CLICKED && self->m_edit) {
                SetWindowTextW(self->m_edit, L"");
            }
            return 0;
        }
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

namespace {
constexpr const wchar_t* kToastClassName = L"BrowseBaiToastPopupWindow";
constexpr UINT_PTR kToastHideTimerId = 4201;
} // namespace

ToastPopup::~ToastPopup() {
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool ToastPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void ToastPopup::Hide() {
    if (m_hwnd) {
        KillTimer(m_hwnd, kToastHideTimerId);
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

bool ToastPopup::EnsureD2D() {
    if (!m_d2dFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf()))) return false;
    }
    if (!m_dwFactory) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf())))) return false;
    }
    if (!m_dcTarget) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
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
    m_dcTarget->Clear(D2D1::ColorF(0x162033u));

    m_brDynamic->SetColor(D2D1::ColorF(0x182338u));
    m_dcTarget->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, hf), m_brDynamic.Get());

    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb));
    m_dcTarget->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(12.0f * s, (hf - 8.0f * s) * 0.5f, 20.0f * s, (hf + 8.0f * s) * 0.5f), 4.0f * s, 4.0f * s),
        m_brDynamic.Get());

    if (m_textFmt && !m_message.empty()) {
        m_brDynamic->SetColor(D2D1::ColorF(0xF1F5F9u));
        m_dcTarget->DrawTextW(m_message.c_str(), static_cast<UINT32>(m_message.size()),
                              m_textFmt.Get(), D2D1::RectF(28.0f * s, 0.0f, wf - 14.0f * s, hf), m_brDynamic.Get());
    }

    m_brDynamic->SetColor(D2D1::ColorF(0x334766u));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.10f));
    m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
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

    SetWindowPos(m_hwnd, HWND_TOP, br.x, br.y, m_width, m_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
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
            if (wp == kToastHideTimerId) {
                self->Hide();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}


namespace {
constexpr const wchar_t* kFindPopupClassName = L"BrowseBaiFindBarPopupWindow";
constexpr int kFindPopupEditId = 4301;
} // namespace

FindBarPopup::~FindBarPopup() {
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_font) { DeleteObject(m_font); m_font = nullptr; }
    if (m_editBrush) { DeleteObject(m_editBrush); m_editBrush = nullptr; }
}

bool FindBarPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void FindBarPopup::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

bool FindBarPopup::EnsureD2D() {
    if (!m_d2dFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf()))) return false;
    }
    if (!m_dwFactory) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(m_dwFactory.GetAddressOf())))) return false;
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
    if (!m_badgeFmt && m_dwFactory) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.5f * m_scale, L"en-us", m_badgeFmt.GetAddressOf());
        if (m_badgeFmt) {
            m_badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_badgeFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget && m_brDynamic;
}

void FindBarPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_badgeFmt.Reset();
    m_dcTarget.Reset();
}

void FindBarPopup::TriggerFind(bool forward) {
    if (!m_edit || !m_onFind) return;
    wchar_t buf[256]{};
    GetWindowTextW(m_edit, buf, 256);
    m_onFind(buf, forward);
}

void FindBarPopup::SetMatchCounts(int current, int total) {
    m_current = current;
    m_total = total;
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FindBarPopup::Reposition(int anchor_right_x, int anchor_top_y, float dpi_scale) {
    if (!m_hwnd) return;
    const float s = std::clamp(dpi_scale, 1.0f, 3.0f);
    m_width = static_cast<int>(std::lround(344.0f * s));
    m_height = static_cast<int>(std::lround(40.0f * s));
    const int left = std::max<int>(8, anchor_right_x - m_width);
    SetWindowPos(m_hwnd, HWND_TOP, left, anchor_top_y, m_width, m_height, SWP_NOACTIVATE);
    if (m_edit) {
        const int eh = static_cast<int>(std::lround(19.0f * s));
        const int ey = (m_height - eh) / 2;
        MoveWindow(m_edit, static_cast<int>(std::lround(12.0f * s)), ey,
                   static_cast<int>(std::lround(182.0f * s)), eh, TRUE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FindBarPopup::Show(HINSTANCE hInst, HWND owner, int anchor_right_x, int anchor_top_y,
                        float dpi_scale, uint32_t accent_rgb,
                        std::function<void(const std::wstring&, bool)> on_find,
                        std::function<void()> on_close) {
    m_onFind = std::move(on_find);
    m_onClose = std::move(on_close);
    m_accentRgb = accent_rgb;
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_badgeFmt.Reset();
    }
    const float s = m_scale;
    m_width = static_cast<int>(std::lround(344.0f * s));
    m_height = static_cast<int>(std::lround(40.0f * s));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kFindPopupClassName;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kFindPopupClassName, L"",
            WS_POPUP | WS_CLIPCHILDREN,
            0, 0, m_width, m_height, owner, nullptr, hInst, this);
        if (!m_hwnd) return;

        DWORD corner = 2;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
        m_editBrush = CreateSolidBrush(RGB(24, 34, 52));
        m_font = CreateFontW(-static_cast<int>(std::lround(13.0f * s)), 0, 0, 0, FW_NORMAL,
                             FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        const int eh = static_cast<int>(std::lround(19.0f * s));
        const int ey = (m_height - eh) / 2;
        m_edit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            static_cast<int>(std::lround(12.0f * s)), ey,
            static_cast<int>(std::lround(182.0f * s)), eh,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFindPopupEditId)), hInst, nullptr);
        if (m_edit) {
            if (m_font) SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
            SetWindowLongPtrW(m_edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
        }
    }

    const int left = std::max<int>(8, anchor_right_x - m_width);
    SetWindowPos(m_hwnd, HWND_TOP, left, anchor_top_y, m_width, m_height, SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (m_edit) {
        SetFocus(m_edit);
        SendMessageW(m_edit, EM_SETSEL, 0, -1);
    }
}

void FindBarPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D()) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(paint_dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(0x182234u));

    if (m_badgeFmt) {
        std::wstring cnt = (m_total > 0) ? (std::to_wstring(m_current) + L"/" + std::to_wstring(m_total)) : L"0/0";
        m_brDynamic->SetColor(D2D1::ColorF(m_total > 0 ? 0xCBD5E1u : 0x64748Bu));
        m_dcTarget->DrawTextW(cnt.c_str(), static_cast<UINT32>(cnt.size()), m_badgeFmt.Get(),
                              D2D1::RectF(196.0f * s, 0.0f, 248.0f * s, hf), m_brDynamic.Get());
    }

    const wchar_t* glyphs[3] = {L"\u25B2", L"\u25BC", L"\u00D7"};
    const float bx0 = 252.0f * s;
    const float bw = 26.0f * s;
    const float bgap = 4.0f * s;
    const float by1 = 7.0f * s;
    const float by2 = hf - 7.0f * s;
    for (int i = 0; i < 3; ++i) {
        const float x1 = bx0 + static_cast<float>(i) * (bw + bgap);
        const D2D1_RECT_F br = D2D1::RectF(x1, by1, x1 + bw, by2);
        if (m_hoverBtn == i) {
            m_brDynamic->SetColor(D2D1::ColorF(i == 2 ? 0xE11D48u : 0x26354Eu));
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(br, 6.0f * s, 6.0f * s), m_brDynamic.Get());
        }
        if (m_badgeFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_hoverBtn == i ? 0xFFFFFFu : 0xCBD5E1u));
            m_dcTarget->DrawTextW(glyphs[i], 1, m_badgeFmt.Get(), br, m_brDynamic.Get());
        }
    }

    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.65f));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.12f));
    m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
}

LRESULT CALLBACK FindBarPopup::EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<FindBarPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->m_origEditProc) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            self->TriggerFind(!shift);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->Hide();
            if (self->m_onClose) self->m_onClose();
            return 0;
        }
    }
    return CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK FindBarPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    FindBarPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<FindBarPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<FindBarPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    auto hit_btn = [&](float px) -> int {
        const float s = self->m_scale;
        const float bx0 = 252.0f * s;
        const float bw = 26.0f * s;
        const float bgap = 4.0f * s;
        for (int i = 0; i < 3; ++i) {
            const float x1 = bx0 + static_cast<float>(i) * (bw + bgap);
            if (px >= x1 && px <= x1 + bw) return i;
        }
        return -1;
    };

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, RGB(226, 232, 240));
            SetBkColor(hdc, RGB(24, 34, 52));
            return reinterpret_cast<LRESULT>(self->m_editBrush);
        }
        case WM_COMMAND: {
            if (LOWORD(wp) == kFindPopupEditId && HIWORD(wp) == EN_CHANGE) {
                self->TriggerFind(true);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->m_tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_tracking = true;
            }
            const int hb = hit_btn(static_cast<float>(GET_X_LPARAM(lp)));
            if (hb != self->m_hoverBtn) {
                self->m_hoverBtn = hb;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_tracking = false;
            if (self->m_hoverBtn != -1) {
                self->m_hoverBtn = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const int hb = hit_btn(static_cast<float>(GET_X_LPARAM(lp)));
            if (hb == 0) self->TriggerFind(false);
            else if (hb == 1) self->TriggerFind(true);
            else if (hb == 2) {
                self->Hide();
                if (self->m_onClose) self->m_onClose();
            }
            return 0;
        }
        case WM_CLOSE:
            self->Hide();
            if (self->m_onClose) self->m_onClose();
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace browsebai
