#include "ui_popups.hpp"
#include "d2d_shared.hpp"
#include "config.hpp"
#include "core_ui_math.hpp"

#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

namespace browsebai {

namespace {

void ConfigureEllipsis(IDWriteFactory* dwrite, IDWriteTextFormat* fmt) {
    if (!dwrite || !fmt) return;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt, ellipsis.GetAddressOf())) && ellipsis) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt->SetTrimming(&trim, ellipsis.Get());
    }
}
} // namespace

namespace {
constexpr const wchar_t* kDarkCtxClass = L"BrowseBaiDarkContextMenu";
} // namespace

DarkContextMenuPopup::~DarkContextMenuPopup() {
    m_fade.Stop(m_hwnd);
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool DarkContextMenuPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void DarkContextMenuPopup::SetChromeTheme(std::string_view theme_id) {
    m_theme = GetChromeThemeTokens(theme_id);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void DarkContextMenuPopup::Hide() {
    m_fade.Stop(m_hwnd);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_hoverRow = -1;
    m_tracking = false;
    m_menuStack.clear();
    m_buf.Release();
    auto dismiss = std::move(m_onDismiss);
    m_onDismiss = nullptr;
    if (dismiss) dismiss();
}

bool DarkContextMenuPopup::EnsureD2D() {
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
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) || !m_dcTarget) return false;
        m_dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        m_dcTarget->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0u), m_brDynamic.GetAddressOf());
    }
    if (!m_labelFmt) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.0f * m_scale, L"en-us", m_labelFmt.GetAddressOf());
        if (m_labelFmt) {
            m_labelFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_labelFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ConfigureEllipsis(m_dwFactory.Get(), m_labelFmt.Get());
        }
    }
    if (!m_scFmt) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.5f * m_scale, L"en-us", m_scFmt.GetAddressOf());
        if (m_scFmt) {
            m_scFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_scFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_scFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_hdrFmt) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.0f * m_scale, L"en-us", m_hdrFmt.GetAddressOf());
        if (m_hdrFmt) {
            m_hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget != nullptr && m_brDynamic != nullptr;
}

void DarkContextMenuPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_dcTarget.Reset();
    m_labelFmt.Reset();
    m_scFmt.Reset();
    m_hdrFmt.Reset();
    m_buf.Release();
}

int DarkContextMenuPopup::HitRow(float y) const {
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const auto& r = m_rows[static_cast<size_t>(i)];
        if (y >= r.top && y < r.bottom) {
            const auto& it = m_items[static_cast<size_t>(r.item_index)];
            if (it.is_separator || it.is_header || it.is_disabled) return -1;
            return i;
        }
    }
    return -1;
}

void DarkContextMenuPopup::StepSelection(int delta) {
    if (m_rows.empty()) return;
    int idx = m_hoverRow;
    for (size_t tries = 0; tries < m_rows.size(); ++tries) {
        idx = (idx + delta + static_cast<int>(m_rows.size())) % static_cast<int>(m_rows.size());
        const auto& it = m_items[static_cast<size_t>(m_rows[static_cast<size_t>(idx)].item_index)];
        if (!it.is_separator && !it.is_header && !it.is_disabled) {
            m_hoverRow = idx;
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
}

void DarkContextMenuPopup::RebuildLayoutAndPosition(bool animate_fade) {
    m_hoverRow = -1;
    m_rows.clear();
    const float s = m_scale;
    float max_chars = 18.0f;
    float y = 5.0f * s;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        const auto& it = m_items[static_cast<size_t>(i)];
        const float h = it.is_separator ? (6.0f * s) : (it.is_header ? (17.0f * s) : (24.0f * s));
        m_rows.push_back({i, y, y + h});
        y += h;
        const float extra = it.children.empty() ? 0.0f : 3.0f;
        const float len = static_cast<float>(it.label.size() + (it.shortcut.empty() ? 0 : (it.shortcut.size() + 3))) + extra;
        if (len > max_chars) max_chars = len;
    }
    y += 5.0f * s;

    m_width = static_cast<int>(std::lround(std::clamp(max_chars * 6.8f + 38.0f, 178.0f, 274.0f) * s));
    m_height = static_cast<int>(std::lround(y));

    int left = m_alignRight ? (m_anchorX - m_width) : m_anchorX;
    int top = m_anchorY;
    HMONITOR mon = MonitorFromPoint({m_anchorX, m_anchorY}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (left + m_width > mi.rcWork.right - 6) left = mi.rcWork.right - m_width - 6;
        if (left < mi.rcWork.left + 6) left = mi.rcWork.left + 6;
        if (top + m_height > mi.rcWork.bottom - 6) top = std::max<int>(mi.rcWork.top + 6, m_anchorY - m_height);
        if (top + m_height > mi.rcWork.bottom - 6) top = std::max<int>(mi.rcWork.top + 6, mi.rcWork.bottom - m_height - 6);
    }

    if (m_hwnd) {
        const int corner_diam = static_cast<int>(std::lround(20.0f * s));
        HRGN rgn = CreateRoundRectRgn(0, 0, m_width + 1, m_height + 1, corner_diam, corner_diam);
        if (rgn && !SetWindowRgn(m_hwnd, rgn, TRUE)) {
            DeleteObject(rgn);
        }
        if (animate_fade) m_fade.Begin(m_hwnd, 75);
        SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, m_width, m_height, SWP_SHOWWINDOW);
        SetForegroundWindow(m_hwnd);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void DarkContextMenuPopup::ActivateRow(int row_idx) {
    if (row_idx < 0 || row_idx >= static_cast<int>(m_rows.size())) return;
    const auto& it = m_items[static_cast<size_t>(m_rows[static_cast<size_t>(row_idx)].item_index)];
    if (it.is_separator || it.is_header || it.is_disabled) return;
    if (it.id == -999 && !m_menuStack.empty()) {
        m_items = std::move(m_menuStack.back());
        m_menuStack.pop_back();
        RebuildLayoutAndPosition(false);
        return;
    }
    if (!it.children.empty()) {
        std::vector<DarkContextMenuItem> sub;
        sub.reserve(it.children.size() + 2);
        DarkContextMenuItem back_item;
        back_item.id = -999;
        back_item.label = L"\u2039  Back";
        sub.push_back(std::move(back_item));
        DarkContextMenuItem sep;
        sep.is_separator = true;
        sub.push_back(std::move(sep));
        for (const auto& ch : it.children) sub.push_back(ch);
        m_menuStack.push_back(std::move(m_items));
        m_items = std::move(sub);
        RebuildLayoutAndPosition(false);
        return;
    }
    const int cmd = it.id;
    auto cb = m_onSelect;
    m_onDismiss = nullptr; // Selection handled; do not double-fire dismiss
    Hide();
    if (cb && cmd != 0) cb(cmd);
}

void DarkContextMenuPopup::Show(HINSTANCE hInst, HWND owner, int screen_x, int screen_y,
                                bool align_right, float dpi_scale, uint32_t accent_rgb,
                                std::vector<DarkContextMenuItem> items,
                                std::function<void(int cmd_id)> on_select,
                                std::function<void()> on_dismiss) {
    // Complete any prior pending dismissal before replacing menu items
    if (m_onDismiss) {
        auto prev_dismiss = std::move(m_onDismiss);
        m_onDismiss = nullptr;
        prev_dismiss();
    }
    if (items.empty()) {
        if (on_dismiss) on_dismiss();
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
    m_anchorX = screen_x;
    m_anchorY = screen_y;
    m_alignRight = align_right;
    m_menuStack.clear();
    m_items = std::move(items);
    m_onSelect = std::move(on_select);
    m_onDismiss = std::move(on_dismiss);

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
            0, 0, 200, 100,
            owner, nullptr, hInst, this);
        if (!m_hwnd) {
            auto d = std::move(m_onDismiss);
            m_onDismiss = nullptr;
            if (d) d();
            return;
        }
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    RebuildLayoutAndPosition(true);
}

void DarkContextMenuPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_buf.Ensure(paint_dc, m_width, m_height)) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(m_buf.dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);
    const float rad = 10.0f * s;

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(m_theme.bar_bg));
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.055f));
    m_dcTarget->DrawLine({rad, 1.2f}, {wf - rad, 1.2f}, m_brDynamic.Get(), 1.0f);

    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const auto& r = m_rows[static_cast<size_t>(i)];
        const auto& it = m_items[static_cast<size_t>(r.item_index)];
        if (it.is_separator) {
            const float my = (r.top + r.bottom) * 0.5f;
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
            m_dcTarget->DrawLine({10.0f * s, my}, {wf - 10.0f * s, my}, m_brDynamic.Get(), 1.0f);
            continue;
        }
        if (it.is_header) {
            if (m_hdrFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(0x64748Bu));
                m_dcTarget->DrawTextW(it.label.c_str(), static_cast<UINT32>(it.label.size()), m_hdrFmt.Get(),
                                      D2D1::RectF(12.0f * s, r.top, wf - 10.0f * s, r.bottom), m_brDynamic.Get());
            }
            continue;
        }
        const bool hov = (i == m_hoverRow && !it.is_disabled);
        if (hov) {
            m_brDynamic->SetColor(D2D1::ColorF(it.is_danger ? 0x3B1622u : m_theme.hover_bg));
            m_dcTarget->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(5.0f * s, r.top + 1.0f, wf - 5.0f * s, r.bottom - 1.0f), 6.0f * s, 6.0f * s),
                m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(it.is_danger ? 0xE11D48u : m_accentRgb));
            m_dcTarget->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(5.0f * s, r.top + 4.5f * s, 7.5f * s, r.bottom - 4.5f * s), 1.2f * s, 1.2f * s),
                m_brDynamic.Get());
        }
        if (it.is_checked) {
            m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb));
            m_dcTarget->FillEllipse(D2D1::Ellipse({13.0f * s, (r.top + r.bottom) * 0.5f}, 2.6f * s, 2.6f * s), m_brDynamic.Get());
        }
        const float lx = it.is_checked ? (22.0f * s) : (12.0f * s);
        const float rx = !it.children.empty() ? (wf - 22.0f * s) : (it.shortcut.empty() ? (wf - 10.0f * s) : (wf - 64.0f * s));
        if (m_labelFmt) {
            const uint32_t txt_rgb = it.is_disabled ? 0x64748Bu : ((it.is_danger && hov) ? 0xFDA4AFu : 0xE2E8F0u);
            m_brDynamic->SetColor(D2D1::ColorF(txt_rgb));
            m_dcTarget->DrawTextW(it.label.c_str(), static_cast<UINT32>(it.label.size()), m_labelFmt.Get(),
                                  D2D1::RectF(lx, r.top, rx, r.bottom), m_brDynamic.Get());
        }
        if (!it.children.empty() && m_scFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(hov ? m_accentRgb : m_theme.muted));
            m_dcTarget->DrawTextW(L"\u203A", 1, m_scFmt.Get(),
                                  D2D1::RectF(wf - 22.0f * s, r.top, wf - 10.0f * s, r.bottom), m_brDynamic.Get());
        } else if (!it.shortcut.empty() && m_scFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
            m_dcTarget->DrawTextW(it.shortcut.c_str(), static_cast<UINT32>(it.shortcut.size()), m_scFmt.Get(),
                                  D2D1::RectF(wf - 70.0f * s, r.top, wf - 10.0f * s, r.bottom), m_brDynamic.Get());
        }
    }

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
    m_dcTarget->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), rad, rad),
        m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseD2D();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_buf.dc) {
        BitBlt(paint_dc, 0, 0, m_width, m_height, m_buf.dc, 0, 0, SRCCOPY);
    }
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
        case WM_TIMER:
            if (self->m_fade.HandleTimer(hwnd, wp)) return 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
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
            self->ActivateRow(self->HitRow(static_cast<float>(GET_Y_LPARAM(lp))));
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { self->Hide(); return 0; }
            if (wp == VK_LEFT && !self->m_menuStack.empty()) {
                self->m_items = std::move(self->m_menuStack.back());
                self->m_menuStack.pop_back();
                self->RebuildLayoutAndPosition(false);
                return 0;
            }
            if (wp == VK_DOWN) { self->StepSelection(+1); return 0; }
            if (wp == VK_UP) { self->StepSelection(-1); return 0; }
            if (wp == VK_RETURN || wp == VK_RIGHT) {
                self->ActivateRow(self->m_hoverRow);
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

QuickSwitcherPopup::~QuickSwitcherPopup() {
    m_fade.Stop(m_hwnd);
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

void QuickSwitcherPopup::SetChromeTheme(std::string_view theme_id) {
    const bool is_slate = (NormalizeChromeTheme(theme_id) == "slate");
    m_theme = GetChromeThemeTokens(theme_id);
    m_editBgColor = is_slate ? RGB(15, 22, 35) : RGB(13, 17, 23);
    m_editTextColor = is_slate ? RGB(241, 245, 249) : RGB(230, 237, 243);
    if (m_editBg) { DeleteObject(m_editBg); m_editBg = nullptr; }
    m_editBg = CreateSolidBrush(m_editBgColor);
    if (m_edit) InvalidateRect(m_edit, nullptr, TRUE);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void QuickSwitcherPopup::Hide() {
    m_fade.Stop(m_hwnd);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buf.Release();
    m_hover = -1;
    m_tracking = false;
}

bool QuickSwitcherPopup::EnsureD2D() {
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
    m_rows = m_onQuery ? m_onQuery(q, m_filterMode) : std::vector<QuickSwitcherRow>{};
    if (m_rows.size() > 8) m_rows.resize(8);
    m_selected = m_rows.empty() ? -1 : 0;
    m_hover = -1;
    const float s = m_scale;
    const float header_h = 80.0f * s;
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
    const float top0 = 80.0f * s;
    const float row_h = 40.0f * s;
    if (y < top0) return -1;
    const int idx = static_cast<int>((y - top0) / row_h);
    if (idx >= 0 && idx < static_cast<int>(m_rows.size())) return idx;
    return -1;
}

int QuickSwitcherPopup::HitFilterChip(float x, float y) const {
    const float s = m_scale;
    const float cy1 = 50.0f * s;
    const float cy2 = 72.0f * s;
    if (y < cy1 || y > cy2) return -1;
    static constexpr float kChipW[4] = {46.0f, 58.0f, 72.0f, 84.0f};
    float cx = 10.0f * s;
    for (int i = 0; i < 4; ++i) {
        const float w = kChipW[i] * s;
        if (x >= cx && x <= cx + w) return i;
        cx += w + 6.0f * s;
    }
    return -1;
}

void QuickSwitcherPopup::CycleFilter(int delta) {
    m_filterMode = (m_filterMode + delta + 4) % 4;
    RefreshRows();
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
                              std::function<std::vector<QuickSwitcherRow>(const std::wstring& query, int filter_mode)> on_query,
                              std::function<void(const QuickSwitcherRow& row)> on_select) {
    m_filterMode = 0;
    m_hoverChip = -1;
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    bool font_dirty = !m_editFont;
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_titleFmt.Reset();
        m_subFmt.Reset();
        m_badgeFmt.Reset();
        font_dirty = true;
    }
    m_accentRgb = accent_rgb;
    m_onQuery = std::move(on_query);
    m_onSelect = std::move(on_select);
    const float s = m_scale;
    m_width = static_cast<int>(std::lround(520.0f * s));
    m_height = static_cast<int>(std::lround(380.0f * s));

    if (font_dirty) {
        HFONT new_font = CreateFontW(-static_cast<int>(std::lround(14.0f * s)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (new_font) {
            if (m_edit) SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(new_font), TRUE);
            if (m_editFont) DeleteObject(m_editFont);
            m_editFont = new_font;
        }
    }
    if (!m_editBg) {
        m_editBg = CreateSolidBrush(m_editBgColor);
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
        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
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
    int left = orc.left + ((orc.right - orc.left) - m_width) / 2;
    int top = orc.top + static_cast<int>(std::lround(84.0f * s));
    HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const int max_l = std::max<int>(mi.rcWork.left + 8, mi.rcWork.right - m_width - 8);
        const int max_t = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - m_height - 8);
        left = std::clamp(left, static_cast<int>(mi.rcWork.left + 8), max_l);
        top = std::clamp(top, static_cast<int>(mi.rcWork.top + 8), max_t);
    }

    m_fade.Begin(m_hwnd, 75);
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
    m_dcTarget->Clear(D2D1::ColorF(m_theme.bar_bg));
    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.055f));
    m_dcTarget->DrawLine({10.0f * s, 1.2f}, {wf - 10.0f * s, 1.2f}, m_brDynamic.Get(), 1.0f);

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg));
    m_dcTarget->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(10.0f * s, 8.0f * s, wf - 10.0f * s, 44.0f * s), 9.0f * s, 9.0f * s),
        m_brDynamic.Get());
    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.70f));
    m_dcTarget->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(10.0f * s, 8.0f * s, wf - 10.0f * s, 44.0f * s), 9.0f * s, 9.0f * s),
        m_brDynamic.Get(), 1.2f);

    // Filter chips row: All | Audio | Sleeping | Bookmarks (Tab to cycle)
    {
        static constexpr const wchar_t* kChipLbl[4] = {L"All", L"Audio", L"Sleeping", L"Bookmarks"};
        static constexpr float kChipW[4] = {46.0f, 58.0f, 72.0f, 84.0f};
        float cx = 10.0f * s;
        const float cy1 = 50.0f * s;
        const float cy2 = 72.0f * s;
        for (int ci = 0; ci < 4; ++ci) {
            const float cw = kChipW[ci] * s;
            const bool sel = (m_filterMode == ci);
            const bool chov = (m_hoverChip == ci);
            const D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(D2D1::RectF(cx, cy1, cx + cw, cy2), 7.0f * s, 7.0f * s);
            m_brDynamic->SetColor(D2D1::ColorF(sel ? m_accentRgb : (chov ? m_theme.hover_bg : m_theme.filter_bg), sel ? 0.22f : 0.96f));
            m_dcTarget->FillRoundedRectangle(cr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(sel ? m_accentRgb : m_theme.border, 0.85f));
            m_dcTarget->DrawRoundedRectangle(cr, m_brDynamic.Get(), 1.0f);
            if (m_badgeFmt) {
                m_brDynamic->SetColor(D2D1::ColorF(sel ? m_accentRgb : (chov ? m_theme.text : m_theme.muted)));
                m_dcTarget->DrawTextW(kChipLbl[ci], static_cast<UINT32>(wcslen(kChipLbl[ci])), m_badgeFmt.Get(), cr.rect, m_brDynamic.Get());
            }
            cx += cw + 6.0f * s;
        }
    }

    const float top0 = 80.0f * s;
    const float row_h = 40.0f * s;
    if (m_rows.empty()) {
        if (m_subFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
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
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg));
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
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.text));
                m_dcTarget->DrawTextW(r.title.c_str(), static_cast<UINT32>(r.title.size()), m_titleFmt.Get(),
                                      D2D1::RectF(18.0f * s, y1 + 3.0f * s, text_r, y1 + 20.0f * s), m_brDynamic.Get());
            }
            if (m_subFmt && !r.subtitle.empty()) {
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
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

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseD2D();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_buf.dc) {
        BitBlt(paint_dc, 0, 0, m_width, m_height, m_buf.dc, 0, 0, SRCCOPY);
    }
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
        if (wp == VK_TAB) { self->CycleFilter((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : +1); return 0; }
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
        case WM_TIMER:
            if (self->m_fade.HandleTimer(hwnd, wp)) return 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, self->m_editTextColor);
            SetBkColor(dc, self->m_editBgColor);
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
            const float mx = static_cast<float>(GET_X_LPARAM(lp));
            const float my = static_cast<float>(GET_Y_LPARAM(lp));
            const int hc = self->HitFilterChip(mx, my);
            const int hr = self->HitRow(my);
            if (hr != self->m_hover || hc != self->m_hoverChip) {
                self->m_hover = hr;
                self->m_hoverChip = hc;
                if (hr >= 0) self->m_selected = hr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_tracking = false;
            if (self->m_hover != -1 || self->m_hoverChip != -1) {
                self->m_hover = -1;
                self->m_hoverChip = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const float mx = static_cast<float>(GET_X_LPARAM(lp));
            const float my = static_cast<float>(GET_Y_LPARAM(lp));
            const int hc = self->HitFilterChip(mx, my);
            if (hc >= 0) {
                self->m_filterMode = hc;
                self->RefreshRows();
                if (self->m_edit) SetFocus(self->m_edit);
                return 0;
            }
            const int hr = self->HitRow(my);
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


namespace {
constexpr wchar_t kFindBarClass[] = L"BrowseBaiFindBarPopup";
constexpr int kFindBarEditId = 4102;
} // namespace

FindBarPopup::~FindBarPopup() {
    Hide(false);
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_editFont) DeleteObject(m_editFont);
    if (m_editBg) DeleteObject(m_editBg);
}

bool FindBarPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void FindBarPopup::SetChromeTheme(std::string_view theme_id) {
    const bool is_slate = (NormalizeChromeTheme(theme_id) == "slate");
    m_theme = GetChromeThemeTokens(theme_id);
    m_editBgColor = is_slate ? RGB(15, 22, 35) : RGB(13, 17, 23);
    m_editTextColor = is_slate ? RGB(241, 245, 249) : RGB(230, 237, 243);
    if (m_editBg) { DeleteObject(m_editBg); m_editBg = nullptr; }
    m_editBg = CreateSolidBrush(m_editBgColor);
    if (m_edit) InvalidateRect(m_edit, nullptr, TRUE);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FindBarPopup::Hide(bool invoke_on_close) {
    m_fade.Stop(m_hwnd);
    const bool was_vis = IsVisible();
    if (m_hwnd && was_vis) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buf.Release();
    m_hoverBtn = 0;
    m_tracking = false;
    if (invoke_on_close && was_vis && m_cb.on_close) {
        auto cb = m_cb.on_close;
        cb();
    }
}

bool FindBarPopup::EnsureD2D() {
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
    if (!m_btnFmt && m_dwFactory) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.5f * m_scale, L"en-us", m_btnFmt.GetAddressOf());
        if (m_btnFmt) {
            m_btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_btnFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!m_countFmt && m_dwFactory) {
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      11.0f * m_scale, L"en-us", m_countFmt.GetAddressOf());
        if (m_countFmt) {
            m_countFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_countFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            m_countFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return m_dcTarget && m_brDynamic;
}

void FindBarPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_btnFmt.Reset();
    m_countFmt.Reset();
    m_dcTarget.Reset();
    m_buf.Release();
}

void FindBarPopup::LayoutControls() {
    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);
    const float pad = 7.0f * s;
    const float btn_h = 26.0f * s;
    const float by1 = (hf - btn_h) * 0.5f;
    const float by2 = by1 + btn_h;
    const float bw = 24.0f * s;
    const float case_w = 28.0f * s;
    const float gap = 4.0f * s;

    float rx = wf - pad;
    m_rcClose = D2D1::RectF(rx - bw, by1, rx, by2);
    rx -= (bw + gap);
    m_rcNext = D2D1::RectF(rx - bw, by1, rx, by2);
    rx -= (bw + gap);
    m_rcPrev = D2D1::RectF(rx - bw, by1, rx, by2);
    rx -= (bw + gap);
    m_rcCase = D2D1::RectF(rx - case_w, by1, rx, by2);
    rx -= (case_w + 6.0f * s);

    const float cnt_w = 50.0f * s;
    m_rcCount = D2D1::RectF(rx - cnt_w, by1, rx, by2);
    const float edit_r = m_rcCount.left - 6.0f * s;
    const float edit_l = 12.0f * s;
    const int eh = std::max<int>(16, static_cast<int>(std::lround(19.0f * s)));
    const int ey = std::max<int>(4, (m_height - eh) / 2);
    if (m_edit) {
        MoveWindow(m_edit,
                   static_cast<int>(std::lround(edit_l)), ey,
                   std::max<int>(48, static_cast<int>(std::lround(edit_r - edit_l))), eh, TRUE);
    }
}

void FindBarPopup::TriggerQuery() {
    if (!m_edit) return;
    wchar_t buf[256]{};
    GetWindowTextW(m_edit, buf, 256);
    std::wstring term(buf);
    m_hasQuery = !term.empty();
    if (!m_hasQuery) {
        m_activeMatch = 0;
        m_matchCount = 0;
        m_countText.clear();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (m_cb.on_query) {
        m_cb.on_query(term, m_matchCase);
    }
}

void FindBarPopup::UpdateMatches(int active_match_1based, int match_count) {
    m_activeMatch = active_match_1based;
    m_matchCount = match_count;
    m_countText = Utf8ToWide(FormatFindMatchCounter(m_activeMatch, m_matchCount, m_hasQuery));
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FindBarPopup::Reposition(int left, int top, int width, int height, float dpi_scale) {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return;
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_btnFmt.Reset();
        m_countFmt.Reset();
        HFONT new_font = CreateFontW(-static_cast<int>(std::lround(13.5f * m_scale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (new_font) {
            if (m_edit) SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(new_font), TRUE);
            if (m_editFont) DeleteObject(m_editFont);
            m_editFont = new_font;
        }
    }
    m_width = std::max<int>(220, width);
    m_height = std::max<int>(34, height);
    SetWindowPos(m_hwnd, nullptr, left, top, m_width, m_height, SWP_NOZORDER | SWP_NOACTIVATE);
    LayoutControls();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FindBarPopup::Show(HINSTANCE hInst, HWND owner, int left, int top, int width, int height,
                        float dpi_scale, uint32_t accent_rgb, Callbacks cb) {
    m_owner = owner;
    m_accentRgb = accent_rgb;
    m_cb = std::move(cb);
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    bool font_dirty = !m_editFont;
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_btnFmt.Reset();
        m_countFmt.Reset();
        font_dirty = true;
    }
    m_width = std::max<int>(220, width);
    m_height = std::max<int>(34, height);

    if (font_dirty) {
        HFONT new_font = CreateFontW(-static_cast<int>(std::lround(13.5f * m_scale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        if (new_font) {
            if (m_edit) SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(new_font), TRUE);
            if (m_editFont) DeleteObject(m_editFont);
            m_editFont = new_font;
        }
    }
    if (!m_editBg) {
        m_editBg = CreateSolidBrush(m_editBgColor);
    }

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kFindBarClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kFindBarClass, L"",
            WS_POPUP | WS_CLIPCHILDREN,
            left, top, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        BOOL dark = TRUE;
        DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

        m_edit = CreateWindowExW(
            0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            12, 10, 140, 20,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFindBarEditId)), hInst, nullptr);
        if (m_edit) {
            SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
            SendMessageW(m_edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Find in page..."));
            SetWindowLongPtrW(m_edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            m_origEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m_edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
        }
    } else if (m_edit && m_editFont) {
        SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    }

    LayoutControls();
    const bool already_vis = IsWindowVisible(m_hwnd) != FALSE;
    if (!already_vis) {
        m_fade.Begin(m_hwnd, 70);
    }
    SetWindowPos(m_hwnd, HWND_TOP, left, top, m_width, m_height, SWP_SHOWWINDOW);
    if (m_edit) {
        SetFocus(m_edit);
        SendMessageW(m_edit, EM_SETSEL, 0, -1);
        if (GetWindowTextLengthW(m_edit) > 0) {
            TriggerQuery();
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

int FindBarPopup::HitButton(float x, float y) const {
    auto in_r = [x, y](const D2D1_RECT_F& r) {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    };
    if (in_r(m_rcClose)) return 4;
    if (in_r(m_rcNext)) return 3;
    if (in_r(m_rcPrev)) return 2;
    if (in_r(m_rcCase)) return 1;
    return 0;
}

void FindBarPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_buf.Ensure(paint_dc, m_width, m_height)) return;
    RECT bind_rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(m_buf.dc, &bind_rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(m_theme.bar_bg));

    // Recessed input capsule behind EDIT + match counter
    const D2D1_ROUNDED_RECT inp_rr = D2D1::RoundedRect(
        D2D1::RectF(7.0f * s, 6.0f * s, m_rcCase.left - 5.0f * s, hf - 6.0f * s),
        10.0f * s, 10.0f * s);
    m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg));
    m_dcTarget->FillRoundedRectangle(inp_rr, m_brDynamic.Get());
    const bool focused = (m_edit && GetFocus() == m_edit);
    m_brDynamic->SetColor(D2D1::ColorF(focused ? m_accentRgb : m_theme.border, focused ? 0.85f : 0.90f));
    m_dcTarget->DrawRoundedRectangle(inp_rr, m_brDynamic.Get(), 1.0f);

    // Match counter ("3 / 12" or "0 / 0")
    if (m_countFmt && !m_countText.empty()) {
        const uint32_t col = (m_hasQuery && m_matchCount == 0) ? 0xFB7185u : 0x94A3B8u;
        m_brDynamic->SetColor(D2D1::ColorF(col));
        m_dcTarget->DrawTextW(m_countText.c_str(), static_cast<UINT32>(m_countText.size()),
                              m_countFmt.Get(), m_rcCount, m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    auto draw_btn = [&](const D2D1_RECT_F& r, const wchar_t* lbl, int id, bool active, bool danger) {
        const bool hov = (m_hoverBtn == id);
        const D2D1_ROUNDED_RECT br = D2D1::RoundedRect(r, 7.0f * s, 7.0f * s);
        if (active) {
            m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.22f));
            m_dcTarget->FillRoundedRectangle(br, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.85f));
            m_dcTarget->DrawRoundedRectangle(br, m_brDynamic.Get(), 1.0f);
        } else if (hov) {
            m_brDynamic->SetColor(D2D1::ColorF(danger ? 0xE11D48u : m_theme.hover_bg, danger ? 0.88f : 1.0f));
            m_dcTarget->FillRoundedRectangle(br, m_brDynamic.Get());
        }
        if (m_btnFmt) {
            const uint32_t fg = (danger && hov) ? 0xF8FAFCu : (active ? m_accentRgb : (hov ? 0xF1F5F9u : 0x94A3B8u));
            m_brDynamic->SetColor(D2D1::ColorF(fg));
            m_dcTarget->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_btnFmt.Get(), r,
                                  m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    };

    draw_btn(m_rcCase, L"Aa", 1, m_matchCase, false);
    draw_btn(m_rcPrev, L"\u2191", 2, false, false);
    draw_btn(m_rcNext, L"\u2193", 3, false, false);
    draw_btn(m_rcClose, L"\u2715", 4, false, true);

    m_brDynamic->SetColor(D2D1::ColorF(m_theme.border));
    m_dcTarget->DrawRectangle(D2D1::RectF(0.5f, 0.5f, wf - 0.5f, hf - 0.5f), m_brDynamic.Get(), 1.0f);

    const HRESULT hr = m_dcTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseD2D();
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_buf.dc) {
        BitBlt(paint_dc, 0, 0, m_width, m_height, m_buf.dc, 0, 0, SRCCOPY);
    }
}

LRESULT CALLBACK FindBarPopup::EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<FindBarPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == 1 /*Ctrl+A*/ || wp == 6 /*Ctrl+F*/)) {
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wp == VK_ESCAPE) {
            self->Hide(true);
            if (self->m_owner) SetFocus(self->m_owner);
            return 0;
        }
        if (wp == VK_RETURN || wp == VK_F3) {
            if (shift) {
                if (self->m_cb.on_prev) self->m_cb.on_prev();
            } else {
                if (self->m_cb.on_next) self->m_cb.on_next();
            }
            return 0;
        }
        if (ctrl && (wp == 'A' || wp == 'F')) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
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

    switch (msg) {
        case WM_TIMER:
            if (self->m_fade.HandleTimer(hwnd, wp)) return 0;
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, self->m_editTextColor);
            SetBkColor(dc, self->m_editBgColor);
            return reinterpret_cast<LRESULT>(self->m_editBg);
        }
        case WM_COMMAND:
            if (LOWORD(wp) == kFindBarEditId) {
                if (HIWORD(wp) == EN_CHANGE) {
                    self->TriggerQuery();
                } else if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && self->m_hoverBtn != 0) {
                static HCURSOR s_hand = LoadCursorW(nullptr, IDC_HAND);
                SetCursor(s_hand);
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE: {
            if (!self->m_tracking) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->m_tracking = true;
            }
            const int hb = self->HitButton(static_cast<float>(GET_X_LPARAM(lp)),
                                           static_cast<float>(GET_Y_LPARAM(lp)));
            if (hb != self->m_hoverBtn) {
                self->m_hoverBtn = hb;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->m_tracking = false;
            if (self->m_hoverBtn != 0) {
                self->m_hoverBtn = 0;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const int hb = self->HitButton(static_cast<float>(GET_X_LPARAM(lp)),
                                           static_cast<float>(GET_Y_LPARAM(lp)));
            if (hb == 1) {
                self->m_matchCase = !self->m_matchCase;
                self->TriggerQuery();
                InvalidateRect(hwnd, nullptr, FALSE);
                if (self->m_edit) SetFocus(self->m_edit);
            } else if (hb == 2) {
                if (self->m_cb.on_prev) self->m_cb.on_prev();
            } else if (hb == 3) {
                if (self->m_cb.on_next) self->m_cb.on_next();
            } else if (hb == 4) {
                self->Hide(true);
                if (self->m_owner) SetFocus(self->m_owner);
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace browsebai
