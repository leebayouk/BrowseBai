#include "mru_strip_popup.hpp"
#include "d2d_shared.hpp"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>

namespace browsebai {

namespace {
constexpr const wchar_t* kMruStripClass = L"BrowseBaiMruStrip";
} // namespace

MruStripPopup::~MruStripPopup() {
    m_fade.Stop(m_hwnd);
    ReleaseD2D();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool MruStripPopup::IsVisible() const {
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void MruStripPopup::SetChromeTheme(std::string_view theme_id) {
    m_theme = GetChromeThemeTokens(theme_id);
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MruStripPopup::Hide() {
    m_fade.Stop(m_hwnd);
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_buf.Release();
    m_entries.clear();
    m_selected = 0;
}

int MruStripPopup::CommitAndHide() {
    int tab_idx = -1;
    if (m_selected >= 0 && m_selected < static_cast<int>(m_entries.size())) {
        tab_idx = m_entries[static_cast<size_t>(m_selected)].tab_index;
    }
    Hide();
    return tab_idx;
}

void MruStripPopup::Step(bool reverse) {
    if (m_entries.empty()) return;
    const int n = static_cast<int>(m_entries.size());
    m_selected = reverse ? ((m_selected - 1 + n) % n) : ((m_selected + 1) % n);
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MruStripPopup::ShowOrStep(HINSTANCE hInst, HWND owner, float dpi_scale, uint32_t accent_rgb,
                               std::vector<MruTabEntry> entries, bool reverse) {
    if (entries.size() < 2) return;
    if (IsVisible()) {
        Step(reverse);
        return;
    }
    const float next_s = std::clamp(dpi_scale, 1.0f, 3.0f);
    if (std::abs(next_s - m_scale) > 0.01f) {
        m_scale = next_s;
        m_hdrFmt.Reset();
        m_titleFmt.Reset();
        m_subFmt.Reset();
    }
    m_accentRgb = accent_rgb;
    if (entries.size() > 8) entries.resize(8);
    m_entries = std::move(entries);
    m_selected = reverse ? static_cast<int>(m_entries.size()) - 1 : 1;

    const float s = m_scale;
    m_width = static_cast<int>(std::lround(460.0f * s));
    m_height = static_cast<int>(std::lround(36.0f * s + static_cast<float>(m_entries.size()) * 40.0f * s + 10.0f * s));

    if (!m_hwnd) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kMruStripClass;
        RegisterClassExW(&wc);

        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            kMruStripClass, L"",
            WS_POPUP,
            0, 0, m_width, m_height,
            owner, nullptr, hInst, this);
        if (!m_hwnd) return;
        DWORD corner = 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));
    }

    RECT orc{};
    GetWindowRect(owner, &orc);
    int left = orc.left + ((orc.right - orc.left) - m_width) / 2;
    int top = orc.top + std::max<int>(76, ((orc.bottom - orc.top) - m_height) / 3);
    HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const int max_l = std::max<int>(mi.rcWork.left + 8, mi.rcWork.right - m_width - 8);
        const int max_t = std::max<int>(mi.rcWork.top + 8, mi.rcWork.bottom - m_height - 8);
        left = std::clamp(left, static_cast<int>(mi.rcWork.left + 8), max_l);
        top = std::clamp(top, static_cast<int>(mi.rcWork.top + 8), max_t);
    }
    m_fade.Begin(m_hwnd, 75);
    SetWindowPos(m_hwnd, HWND_TOPMOST, left, top, m_width, m_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool MruStripPopup::EnsureD2D() {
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
                                      10.5f * s, L"en-us", m_hdrFmt.GetAddressOf());
        if (m_hdrFmt) m_hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      12.5f * s, L"en-us", m_titleFmt.GetAddressOf());
        auto set_ellipsis = [&](IDWriteTextFormat* fmt) {
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(m_dwFactory->CreateEllipsisTrimmingSign(fmt, ell.GetAddressOf())) && ell) {
                DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&tr, ell.Get());
            }
        };
        if (m_titleFmt) {
            m_titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            set_ellipsis(m_titleFmt.Get());
        }
        m_dwFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                      10.8f * s, L"en-us", m_subFmt.GetAddressOf());
        if (m_subFmt) {
            m_subFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            m_subFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            set_ellipsis(m_subFmt.Get());
        }
    }
    return m_dcTarget && m_brDynamic;
}

void MruStripPopup::ReleaseD2D() {
    m_brDynamic.Reset();
    m_hdrFmt.Reset();
    m_titleFmt.Reset();
    m_subFmt.Reset();
    m_dcTarget.Reset();
}

void MruStripPopup::Paint(HDC paint_dc) {
    if (!EnsureD2D() || !m_buf.Ensure(paint_dc, m_width, m_height)) return;
    RECT rc{0, 0, m_width, m_height};
    if (FAILED(m_dcTarget->BindDC(m_buf.dc, &rc))) return;

    const float s = m_scale;
    const float wf = static_cast<float>(m_width);
    const float hf = static_cast<float>(m_height);

    m_dcTarget->BeginDraw();
    m_dcTarget->Clear(D2D1::ColorF(m_theme.bar_bg));

    if (m_hdrFmt) {
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
        m_dcTarget->DrawTextW(L"RECENT TABS  (Release Ctrl to switch, Esc to cancel)", 52,
                              m_hdrFmt.Get(), D2D1::RectF(14.0f * s, 6.0f * s, wf - 14.0f * s, 30.0f * s), m_brDynamic.Get());
    }

    const float top0 = 34.0f * s;
    const float row_h = 40.0f * s;
    for (int i = 0; i < static_cast<int>(m_entries.size()); ++i) {
        const auto& e = m_entries[static_cast<size_t>(i)];
        const float y1 = top0 + static_cast<float>(i) * row_h;
        const float y2 = y1 + row_h - 3.0f * s;
        const bool sel = (i == m_selected);
        if (sel) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg));
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8.0f * s, y1, wf - 8.0f * s, y2), 7.0f * s, 7.0f * s), m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(e.is_private ? 0xA855F7u : m_accentRgb));
            m_dcTarget->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8.0f * s, y1 + 7.0f * s, 11.0f * s, y2 - 7.0f * s), 1.5f * s, 1.5f * s), m_brDynamic.Get());
        }
        if (m_titleFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(sel ? 0xF8FAFCu : m_theme.text));
            const std::wstring& ttl = e.title.empty() ? L"New Tab" : e.title;
            m_dcTarget->DrawTextW(ttl.c_str(), static_cast<UINT32>(ttl.size()), m_titleFmt.Get(),
                                  D2D1::RectF(18.0f * s, y1 + 3.0f * s, wf - 18.0f * s, y1 + 20.0f * s), m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (m_subFmt) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.muted));
            std::wstring sub = e.host.empty() ? L"Internal Page" : e.host;
            if (e.is_private) sub += L"  (InPrivate)";
            else if (e.is_suspended) sub += L"  (Sleeping)";
            m_dcTarget->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), m_subFmt.Get(),
                                  D2D1::RectF(18.0f * s, y1 + 20.0f * s, wf - 18.0f * s, y2 - 2.0f * s), m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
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

LRESULT CALLBACK MruStripPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MruStripPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<MruStripPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MruStripPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_TIMER && self->m_fade.HandleTimer(hwnd, wp)) return 0;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        self->Paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace browsebai
