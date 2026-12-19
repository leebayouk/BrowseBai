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
constexpr const wchar_t* kDarkCtxClass = L"BrowseBaiDarkContextMenu";
} // namespace

DarkContextMenuPopup::~DarkContextMenuPopup() {
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool DarkContextMenuPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void DarkContextMenuPopup::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_hoverRow = -1;
    m_buf.Release();
}

bool DarkContextMenuPopup::EnsureD2D() {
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
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu), m_brDynamic.GetAddressOf());
    }
    if (!m_labelFmt && m_dwFactory) {
        const float s = m_scale;
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.2f * s, L"en-us", m_labelFmt.GetAddressOf());
        if (m_labelFmt) {
            m_labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_labelFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwFactory.Get(), m_labelFmt.Get());
        }
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f * s, L"en-us", m_scFmt.GetAddressOf());
        if (m_scFmt) {
            m_scFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_scFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_scFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.0f * s, L"en-us", m_hdrFmt.GetAddressOf());
        if (m_hdrFmt) {
            m_hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget && m_brDynamic;
}

void DarkContextMenuPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_labelFmt.Reset();
    m_scFmt.Reset();
    m_hdrFmt.Reset();
    m_dcTarget.Reset();
}

int DarkContextMenuPopup::HitRow(float y) const {
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const auto& r = m_rows[static_cast<size_t>(i)];
        if (y >= r.top && y < r.bottom) {
            const auto& it = m_items[static_cast<size_t>(r.item_index)];
            if (!it.is_separator && !it.is_header) return i;
            return -1;
        }
    }
    return -1;
}

void DarkContextMenuPopup::StepSelection(int delta) {
    if (m_rows.empty()) return;
    const int n = static_cast<int>(m_rows.size());
    int idx = (m_hoverRow < 0) ? (delta > 0 ? 0 : n - 1) : ((m_hoverRow + delta + n) % n);
    for (int tries = 0; tries < n; ++tries) {
        const auto& it = m_items[static_cast<size_t>(m_rows[static_cast<size_t>(idx)].item_index)];
        if (!it.is_separator && !it.is_header) {
            m_hoverRow = idx;
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        idx = (idx + delta + n) % n;
    }
}

void DarkContextMenuPopup::Show(HINSTANCE hInst, HWND owner, int screen_x, int screen_y,
                                bool align_right, float dpi_scale, uint32_t accent_rgb,
                                std::vector<DarkContextMenuItem> items,
                                std::function<void(int cmd_id)> on_select) {
    if (items.empty()) {
        Hide();
        return;
    }
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_labelFmt.Reset();
        m_scFmt.Reset();
        m_hdrFmt.Reset();
    }
    m_accentRgb = accent_rgb;
    m_items = std::move(items);
    m_onSelect = std::move(on_select);
    m_hoverRow = -1;
    m_rows.clear();

    const float s = m_scale;
    float max_chars = 18.0f;
    float y = 6.0f * s;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        const auto& it = m_items[static_cast<size_t>(i)];
        const float h = it.is_separator ? (7.0f * s) : (it.is_header ? (18.0f * s) : (26.0f * s));
        m_rows.push_back({i, y, y + h});
        y += h;
        const float len = static_cast<float>(it.label.size() + (it.shortcut.empty() ? 0 : (it.shortcut.size() + 4)));
        if (len > max_chars) max_chars = len;
    }
    y += 6.0f * s;

    m_width = static_cast<int>(std::lround(std::clamp(max_chars * 7.2f + 44.0f, 186.0f, 272.0f) * s));
    m_height = static_cast<int>(std::lround(y));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kDarkCtxClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            kDarkCtxClass, L"",
            WS_POPUP,
            0, 0, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    int left = align_right ? (screen_x - m_width) : screen_x;
    int top = screen_y;
    HMONITOR mon = MonitorFromPoint({screen_x, screen_y}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (left + m_width > mi.rcWork.right - 6) left = mi.rcWork.right - m_width - 6;
        if (left < mi.rcWork.left + 6) left = mi.rcWork.left + 6;
        if (top + m_height > mi.rcWork.bottom - 6) top = std::max<int>(mi.rcWork.top + 6, screen_y - m_height);
    }

    SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, m_width, m_height, SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool DarkContextMenuPopup::OffscreenBuf::Ensure(HDC ref_dc, int nw, int nh) {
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
    bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(dc); dc = nullptr; return false; }
    old_bmp = SelectObject(dc, bmp);
    w = nw; h = nh;
    return true;
}

void DarkContextMenuPopup::OffscreenBuf::Release() {
    if (dc) {
        if (old_bmp) SelectObject(dc, old_bmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    dc = nullptr; bmp = nullptr; old_bmp = nullptr; w = 0; h = 0;
}

void DarkContextMenuPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_buf.Ensure(paint_dc, m_width, m_height)) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(m_buf.dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(0x141C2Bu));

    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const auto& r = m_rows[static_cast<size_t>(i)];
        const auto& it = m_items[static_cast<size_t>(r.item_index)];
        if (it.is_separator) {
            const float my = (r.top + r.bottom) * 0.5f;
            m_brDynamic->SetColor(D2D1::ColorF(0x293548u));
            m_dcTarget->DrawLine({10.0f * s, my}, {wf - 10.0f * s, my}, m_brDynamic.Get(), 1.0f);
            continue;
        }
        if (it.is_header) {
            if (m_hdrFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(0x64748Bu));
                m_dcTarget->DrawTextW(it.label.c_str(), static_cast<UINT32>(it.label.size()), m_hdrFmt.Get(),
                                      D2D1::RectF(14.0f * s, r.top, wf - 12.0f * s, r.bottom), m_brDynamic.Get());
            }
            continue;
        }
        const bool hov = (i == m_hoverRow);
        if (hov) {
            m_brDynamic->SetColor(D2D1::ColorF(it.is_danger ? 0x3B1622u : 0x223047u));
            m_dcTarget->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(5.0f * s, r.top + 1.0f, wf - 5.0f * s, r.bottom - 1.0f), 6.0f * s, 6.0f * s),
                m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(it.is_danger ? 0xE11D48u : m_accentRgb));
            m_dcTarget->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(5.0f * s, r.top + 5.0f * s, 7.5f * s, r.bottom - 5.0f * s), 1.2f * s, 1.2f * s),
                m_brDynamic.Get());
        }
        if (it.is_checked) {
            m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb));
            m_dcTarget->FillEllipse(D2D1::Ellipse({14.0f * s, (r.top + r.bottom) * 0.5f}, 2.8f * s, 2.8f * s), m_brDynamic.Get());
        }
        const float lx = it.is_checked ? (24.0f * s) : (14.0f * s);
        const float rx = it.shortcut.empty() ? (wf - 12.0f * s) : (wf - 78.0f * s);
        if (m_labelFmt) {
            m_brDynamic->SetColor(D2D1::ColorF((it.is_danger && hov) ? 0xFDA4AFu : 0xE2E8F0u));
            m_dcTarget->DrawTextW(it.label.c_str(), static_cast<UINT32>(it.label.size()), m_labelFmt.Get(),
                                  D2D1::RectF(lx, r.top, rx, r.bottom), m_brDynamic.Get());
        }
        if (!it.shortcut.empty() && m_scFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u));
            m_dcTarget->DrawTextW(it.shortcut.c_str(), static_cast<UINT32>(it.shortcut.size()), m_scFmt.Get(),
                                  D2D1::RectF(wf - 84.0f * s, r.top, wf - 12.0f * s, r.bottom), m_brDynamic.Get());
        }
    }

    m_brDynamic->SetColor(D2D1::ColorF(0x334155u));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.10f));
    m_dcTarget->DrawLine({1.0f, 1.5f}, {wf - 1.0f, 1.5f}, m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
    BitBlt(paint_dc, 0, 0, m_width, m_height, m_buf.dc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK DarkContextMenuPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DarkContextMenuPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<DarkContextMenuPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DarkContextMenuPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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
        case WM_MOUSEMOVE: {
            if (!self->m_tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_tracking = true;
            }
            const int hr = self->HitRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (hr != self->m_hoverRow) {
                self->m_hoverRow = hr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_tracking = false;
            if (self->m_hoverRow != -1) {
                self->m_hoverRow = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const int hr = self->HitRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (hr >= 0 && hr < static_cast<int>(self->m_rows.size())) {
                const int cmd = self->m_items[static_cast<size_t>(self->m_rows[static_cast<size_t>(hr)].item_index)].id;
                auto cb = self->m_onSelect;
                self->Hide();
                if (cb && cmd > 0) cb(cmd);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { self->Hide(); return 0; }
            if (wp == VK_DOWN) { self->StepSelection(+1); return 0; }
            if (wp == VK_UP) { self->StepSelection(-1); return 0; }
            if (wp == VK_RETURN && self->m_hoverRow >= 0 && self->m_hoverRow < static_cast<int>(self->m_rows.size())) {
                const int cmd = self->m_items[static_cast<size_t>(self->m_rows[static_cast<size_t>(self->m_hoverRow)].item_index)].id;
                auto cb = self->m_onSelect;
                self->Hide();
                if (cb && cmd > 0) cb(cmd);
                return 0;
            }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                self->Hide();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}


namespace {
constexpr const wchar_t* kQuickSwitchClass = L"BrowseBaiQuickSwitcher";
constexpr int kQuickSwitchEditId = 4101;
} // namespace

bool QuickSwitcherPopup::CachedBuffer::Ensure(HDC ref_dc, int nw, int nh) {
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
    bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) { DeleteDC(dc); dc = nullptr; return false; }
    old_bmp = SelectObject(dc, bmp);
    w = nw; h = nh;
    return true;
}

void QuickSwitcherPopup::CachedBuffer::Release() {
    if (dc) {
        if (old_bmp) SelectObject(dc, old_bmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    dc = nullptr; bmp = nullptr; old_bmp = nullptr; w = 0; h = 0;
}

QuickSwitcherPopup::~QuickSwitcherPopup() {
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
    if (m_editBg) { DeleteObject(m_editBg); m_editBg = nullptr; }
}

bool QuickSwitcherPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void QuickSwitcherPopup::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buf.Release();
    m_hover = -1;
}

bool QuickSwitcherPopup::EnsureD2D() {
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
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf()))) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFFu), m_brDynamic.GetAddressOf());
    }
    if (!m_titleFmt && m_dwFactory) {
        const float s = m_scale;
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.5f * s, L"en-us", m_titleFmt.GetAddressOf());
        if (m_titleFmt) {
            m_titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwFactory.Get(), m_titleFmt.Get());
        }
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f * s, L"en-us", m_subFmt.GetAddressOf());
        if (m_subFmt) {
            m_subFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_subFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwFactory.Get(), m_subFmt.Get());
        }
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.2f * s, L"en-us", m_badgeFmt.GetAddressOf());
        if (m_badgeFmt) {
            m_badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_badgeFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget && m_brDynamic;
}

void QuickSwitcherPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_titleFmt.Reset();
    m_subFmt.Reset();
    m_badgeFmt.Reset();
    m_dcTarget.Reset();
}

void QuickSwitcherPopup::RefreshRows() {
    std::wstring q;
    if (m_edit) {
        wchar_t buf[256]{};
        GetWindowTextW(m_edit, buf, 256);
        q = buf;
    }
    m_rows = m_onQuery ? m_onQuery(q) : std::vector<QuickSwitcherRow>{};
    if (m_rows.size() > 8) m_rows.resize(8);
    m_selected = m_rows.empty() ? -1 : 0;
    m_hover = -1;
    const float s = m_scale;
    const float header_h = 52.0f * s;
    const float row_h = 40.0f * s;
    const int content_rows = std::max<int>(1, static_cast<int>(m_rows.size()));
    m_height = static_cast<int>(std::lround(header_h + static_cast<float>(content_rows) * row_h + 10.0f * s));
    if (m_hwnd) {
        RECT wr{};
        GetWindowRect(m_hwnd, &wr);
        SetWindowPos(m_hwnd, HWND_TOPMOST, wr.left, wr.top, m_width, m_height, SWP_NOACTIVATE);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

int QuickSwitcherPopup::HitRow(float y) const {
    const float s = m_scale;
    const float top0 = 52.0f * s;
    const float row_h = 40.0f * s;
    if (y < top0) return -1;
    const int idx = static_cast<int>((y - top0) / row_h);
    if (idx >= 0 && idx < static_cast<int>(m_rows.size())) return idx;
    return -1;
}

void QuickSwitcherPopup::MoveSelection(int delta) {
    if (m_rows.empty()) return;
    const int n = static_cast<int>(m_rows.size());
    m_selected = (m_selected < 0) ? 0 : ((m_selected + delta + n) % n);
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void QuickSwitcherPopup::AcceptSelected() {
    if (m_selected >= 0 && m_selected < static_cast<int>(m_rows.size())) {
        QuickSwitcherRow chosen = m_rows[static_cast<size_t>(m_selected)];
        auto cb = m_onSelect;
        Hide();
        if (cb) cb(chosen);
    }
}

void QuickSwitcherPopup::Show(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
                              std::function<std::vector<QuickSwitcherRow>(const std::wstring& query)> on_query,
                              std::function<void(const QuickSwitcherRow& row)> on_select) {
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_titleFmt.Reset();
        m_subFmt.Reset();
        m_badgeFmt.Reset();
        if (m_editFont) { DeleteObject(m_editFont); m_editFont = nullptr; }
    }
    m_accentRgb = accent_rgb;
    m_onQuery = std::move(on_query);
    m_onSelect = std::move(on_select);
    const float s = m_scale;
    m_width = static_cast<int>(std::lround(520.0f * s));
    m_height = static_cast<int>(std::lround(380.0f * s));

    if (!m_editFont) {
        m_editFont = CreateFontW(-static_cast<int>(std::lround(14.0f * s)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }
    if (!m_editBg) {
        m_editBg = CreateSolidBrush(RGB(15, 23, 42));
    }

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kQuickSwitchClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            kQuickSwitchClass, L"",
            WS_POPUP | WS_CLIPCHILDREN,
            0, 0, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

        m_edit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            static_cast<int>(18 * s), static_cast<int>(14 * s),
            m_width - static_cast<int>(36 * s), static_cast<int>(24 * s),
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kQuickSwitchEditId)), hInst, nullptr);
        if (m_edit) {
            SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Jump to tab, bookmark, or command...  (Esc to close)"));
            SetWindowLongPtrW(m_edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
        }
    }

    if (m_edit) {
        MoveWindow(m_edit, static_cast<int>(18 * s), static_cast<int>(14 * s),
                   m_width - static_cast<int>(36 * s), static_cast<int>(24 * s), TRUE);
        SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
        SetWindowTextW(m_edit, L"");
    }

    RECT orc{};
    GetWindowRect(owner, &orc);
    const int left = orc.left + std::max<int>(12, ((orc.right - orc.left) - m_width) / 2);
    const int top = orc.top + static_cast<int>(std::lround(84.0f * s));

    SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, m_width, m_height, SWP_SHOWWINDOW);
    RefreshRows();
    SetForegroundWindow(m_hwnd);
    if (m_edit) SetFocus(m_edit);
}

void QuickSwitcherPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_buf.Ensure(paint_dc, m_width, m_height)) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(m_buf.dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(0x141C2Bu));

    m_brDynamic->SetColor(D2D1::ColorF(0x0F172Au));
    m_dcTarget->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(10.0f * s, 8.0f * s, wf - 10.0f * s, 44.0f * s), 9.0f * s, 9.0f * s),
        m_brDynamic.Get());
    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.70f));
    m_dcTarget->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(10.0f * s, 8.0f * s, wf - 10.0f * s, 44.0f * s), 9.0f * s, 9.0f * s),
        m_brDynamic.Get(), 1.2f);

    const float top0 = 52.0f * s;
    const float row_h = 40.0f * s;
    if (m_rows.empty()) {
        if (m_subFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u));
            m_dcTarget->DrawTextW(L"No matching tabs, bookmarks, or commands.", 41, m_subFmt.Get(),
                                  D2D1::RectF(18.0f * s, top0 + 10.0f * s, wf - 18.0f * s, top0 + 32.0f * s), m_brDynamic.Get());
        }
    } else {
        for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
            const auto& r = m_rows[static_cast<size_t>(i)];
            const float y1 = top0 + static_cast<float>(i) * row_h;
            const float y2 = y1 + row_h - 2.0f * s;
            const bool active = (i == m_selected || i == m_hover);
            if (active) {
                m_brDynamic->SetColor(D2D1::ColorF(0x223047u));
                m_dcTarget->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(8.0f * s, y1, wf - 8.0f * s, y2), 7.0f * s, 7.0f * s),
                    m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb));
                m_dcTarget->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(8.0f * s, y1 + 7.0f * s, 11.0f * s, y2 - 7.0f * s), 1.5f * s, 1.5f * s),
                    m_brDynamic.Get());
            }
            const float badge_w = 68.0f * s;
            const float text_r = wf - badge_w - 20.0f * s;
            if (m_titleFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(0xF1F5F9u));
                m_dcTarget->DrawTextW(r.title.c_str(), static_cast<UINT32>(r.title.size()), m_titleFmt.Get(),
                                      D2D1::RectF(18.0f * s, y1 + 3.0f * s, text_r, y1 + 20.0f * s), m_brDynamic.Get());
            }
            if (m_subFmt && !r.subtitle.empty()) {
                m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u));
                m_dcTarget->DrawTextW(r.subtitle.c_str(), static_cast<UINT32>(r.subtitle.size()), m_subFmt.Get(),
                                      D2D1::RectF(18.0f * s, y1 + 20.0f * s, text_r, y2 - 2.0f * s), m_brDynamic.Get());
            }
            if (m_badgeFmt && !r.badge.empty()) {
                const float bx1 = wf - badge_w - 12.0f * s;
                const float bx2 = wf - 12.0f * s;
                const float by1 = y1 + 9.0f * s;
                const float by2 = y2 - 9.0f * s;
                const uint32_t bcol = (r.kind == 0) ? m_accentRgb : (r.kind == 3 ? 0xA855F7u : 0x34D399u);
                m_brDynamic->SetColor(D2D1::ColorF(bcol, 0.16f));
                m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx1, by1, bx2, by2), 6.0f * s, 6.0f * s), m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(bcol));
                m_dcTarget->DrawTextW(r.badge.c_str(), static_cast<UINT32>(r.badge.size()), m_badgeFmt.Get(),
                                      D2D1::RectF(bx1, by1, bx2, by2), m_brDynamic.Get());
            }
        }
    }

    m_brDynamic->SetColor(D2D1::ColorF(0x334155u));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) ReleaseD2D();
    BitBlt(paint_dc, 0, 0, m_width, m_height, m_buf.dc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK QuickSwitcherPopup::EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<QuickSwitcherPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) return 0;
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) { self->Hide(); return 0; }
        if (wp == VK_DOWN) { self->MoveSelection(+1); return 0; }
        if (wp == VK_UP) { self->MoveSelection(-1); return 0; }
        if (wp == VK_RETURN) { self->AcceptSelected(); return 0; }
    }
    return CallWindowProcW(self->m_origEditProc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK QuickSwitcherPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    QuickSwitcherPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<QuickSwitcherPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<QuickSwitcherPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(241, 245, 249));
            SetBkColor(dc, RGB(15, 23, 42));
            return reinterpret_cast<LRESULT>(self->m_editBg);
        }
        case WM_COMMAND:
            if (LOWORD(wp) == kQuickSwitchEditId && HIWORD(wp) == EN_CHANGE) {
                self->RefreshRows();
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->m_tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_tracking = true;
            }
            const int hr = self->HitRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (hr != self->m_hover) {
                self->m_hover = hr;
                if (hr >= 0) self->m_selected = hr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_tracking = false;
            if (self->m_hover != -1) {
                self->m_hover = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const int hr = self->HitRow(static_cast<float>(GET_Y_LPARAM(lp)));
            if (hr >= 0) {
                self->m_selected = hr;
                self->AcceptSelected();
            }
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                self->Hide();
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace browsebai
