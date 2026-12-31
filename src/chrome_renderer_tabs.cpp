#include "chrome_renderer.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

namespace browsebai {

void ChromeRenderer::DrawSecurityIcon(UrlSecurityKind sec, const D2D1_RECT_F& r, bool url_focused) {
    const float s = m_metrics.scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1StrokeStyle* st = m_roundStroke.Get();
    if (sec == UrlSecurityKind::SecureHttps) {
        // Crisp rounded HTTPS padlock with keyhole dot
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 4.1f * s, cy - 0.6f * s, cx + 4.1f * s, cy + 5.1f * s), 1.6f * s, 1.6f * s),
            m_brOk.Get(), 1.45f * s, st);
        m_rt->DrawLine({cx - 2.3f * s, cy - 0.8f * s}, {cx - 2.3f * s, cy - 2.8f * s}, m_brOk.Get(), 1.4f * s, st);
        m_rt->DrawLine({cx + 2.3f * s, cy - 0.8f * s}, {cx + 2.3f * s, cy - 2.8f * s}, m_brOk.Get(), 1.4f * s, st);
        m_rt->DrawLine({cx - 2.3f * s, cy - 2.8f * s}, {cx, cy - 4.5f * s}, m_brOk.Get(), 1.4f * s, st);
        m_rt->DrawLine({cx + 2.3f * s, cy - 2.8f * s}, {cx, cy - 4.5f * s}, m_brOk.Get(), 1.4f * s, st);
        m_rt->FillEllipse(D2D1::Ellipse({cx, cy + 2.2f * s}, 1.0f * s, 1.0f * s), m_brOk.Get());
    } else if (sec == UrlSecurityKind::InsecureHttp) {
        // Crisp amber warning triangle with exclamation mark
        m_rt->DrawLine({cx, cy - 5.0f * s}, {cx + 5.1f * s, cy + 4.4f * s}, m_brWarn.Get(), 1.45f * s, st);
        m_rt->DrawLine({cx + 5.1f * s, cy + 4.4f * s}, {cx - 5.1f * s, cy + 4.4f * s}, m_brWarn.Get(), 1.45f * s, st);
        m_rt->DrawLine({cx - 5.1f * s, cy + 4.4f * s}, {cx, cy - 5.0f * s}, m_brWarn.Get(), 1.45f * s, st);
        m_rt->DrawLine({cx, cy - 1.5f * s}, {cx, cy + 1.2f * s}, m_brWarn.Get(), 1.35f * s, st);
        m_rt->FillEllipse(D2D1::Ellipse({cx, cy + 2.9f * s}, 0.85f * s, 0.85f * s), m_brWarn.Get());
    } else {
        // Crisp minimalist search lens (brightens smoothly when Omnibox is focused)
        ID2D1Brush* lens_br = url_focused ? m_brAccent.Get() : m_brMuted.Get();
        m_rt->DrawEllipse(D2D1::Ellipse({cx - 1.0f * s, cy - 1.0f * s}, 3.6f * s, 3.6f * s), lens_br, 1.4f * s, st);
        m_rt->DrawLine({cx + 1.8f * s, cy + 1.8f * s}, {cx + 4.6f * s, cy + 4.6f * s}, lens_br, 1.45f * s, st);
    }
}

void ChromeRenderer::DrawShieldBadge(const D2D1_RECT_F& r, bool enabled, bool hovered) {
    const float s = m_metrics.scale;
    if (hovered) {
        const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.92f * ha));
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f * s, 6.0f * s), m_brDynamic.Get());
        } else {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f * s, 6.0f * s), m_brTabActive.Get());
        }
    }
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1Brush* rim_br = enabled ? m_brAccent.Get() : (hovered ? m_brText.Get() : m_brMuted.Get());
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    // Crisp BrowseBai Shield outline with inner checkmark when active
    if (m_shieldGeom) {
        D2D1_MATRIX_3X2_F prev_xf{};
        m_rt->GetTransform(&prev_xf);
        m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
        m_rt->DrawGeometry(m_shieldGeom.Get(), rim_br, 1.45f, st);
        if (enabled) {
            m_rt->DrawLine({-2.2f, 0.1f}, {-0.5f, 1.9f}, m_brAccent.Get(), 1.45f, st);
            m_rt->DrawLine({-0.5f, 1.9f}, {2.4f, -1.6f}, m_brAccent.Get(), 1.45f, st);
        } else {
            m_rt->FillEllipse(D2D1::Ellipse({0.0f, 0.2f}, 1.25f, 1.25f), hovered ? m_brText.Get() : m_brMuted.Get());
        }
        m_rt->SetTransform(prev_xf);
    }
}

void ChromeRenderer::DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush, bool state_flag) {
    const float s = m_metrics.scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    if (kind == HitKind::Back) {
        m_rt->DrawLine({cx - 5.1f * s, cy}, {cx + 5.1f * s, cy}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 5.1f * s, cy}, {cx - 0.9f * s, cy - 4.1f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 5.1f * s, cy}, {cx - 0.9f * s, cy + 4.1f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::Forward) {
        m_rt->DrawLine({cx - 5.1f * s, cy}, {cx + 5.1f * s, cy}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 5.1f * s, cy}, {cx + 0.9f * s, cy - 4.1f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 5.1f * s, cy}, {cx + 0.9f * s, cy + 4.1f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::Reload) {
        if (state_flag) {
            m_rt->DrawLine({cx - 4.0f * s, cy - 4.0f * s}, {cx + 4.0f * s, cy + 4.0f * s}, brush, 1.45f * s, st);
            m_rt->DrawLine({cx + 4.0f * s, cy - 4.0f * s}, {cx - 4.0f * s, cy + 4.0f * s}, brush, 1.45f * s, st);
        } else {
            D2D1_MATRIX_3X2_F prev_xf{};
            m_rt->GetTransform(&prev_xf);
            m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
            if (m_reloadArc) m_rt->DrawGeometry(m_reloadArc.Get(), brush, 1.45f, st);
            m_rt->DrawLine({2.0f, -5.0f}, {5.4f, -5.4f}, brush, 1.45f, st);
            m_rt->DrawLine({5.4f, -5.4f}, {5.0f, -2.0f}, brush, 1.45f, st);
            m_rt->SetTransform(prev_xf);
        }
    } else if (kind == HitKind::Home) {
        m_rt->DrawLine({cx, cy - 5.4f * s}, {cx - 5.6f * s, cy - 0.7f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx, cy - 5.4f * s}, {cx + 5.6f * s, cy - 0.7f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 4.2f * s, cy - 0.5f * s}, {cx - 4.2f * s, cy + 5.0f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 4.2f * s, cy - 0.5f * s}, {cx + 4.2f * s, cy + 5.0f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 4.2f * s, cy + 5.0f * s}, {cx + 4.2f * s, cy + 5.0f * s}, brush, 1.45f * s, st);
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 1.5f * s, cy + 1.5f * s, cx + 1.5f * s, cy + 5.0f * s), 0.9f * s, 0.9f * s),
            brush, 1.35f * s, st);
    } else if (kind == HitKind::NewTab) {
        m_rt->DrawLine({cx - 4.8f * s, cy}, {cx + 4.8f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx, cy - 4.8f * s}, {cx, cy + 4.8f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::TabClose) {
        m_rt->DrawLine({cx - 3.4f * s, cy - 3.4f * s}, {cx + 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 3.4f * s, cy - 3.4f * s}, {cx - 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::TabMute) {
        ID2D1Brush* fg = state_flag ? m_brMuted.Get() : m_brAccent.Get();
        D2D1_MATRIX_3X2_F prev_xf{};
        m_rt->GetTransform(&prev_xf);
        m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
        if (m_speakerCone) m_rt->FillGeometry(m_speakerCone.Get(), fg);
        if (!state_flag) {
            if (m_speakerArc1) m_rt->DrawGeometry(m_speakerArc1.Get(), fg, 1.5f, st);
            if (m_speakerArc2) m_rt->DrawGeometry(m_speakerArc2.Get(), fg, 1.5f, st);
        } else {
            m_rt->DrawLine({-6.5f, -5.5f}, {6.5f, 5.5f}, m_brDanger.Get(), 1.8f, st);
        }
        m_rt->SetTransform(prev_xf);
    } else if (kind == HitKind::Minimize) {
        m_rt->DrawLine({cx - 5.0f * s, cy}, {cx + 5.0f * s, cy}, brush, 1.4f * s, st);
    } else if (kind == HitKind::Maximize) {
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4.5f * s, cy - 4.5f * s, cx + 4.5f * s, cy + 4.5f * s), 1.0f * s, 1.0f * s), brush, 1.4f * s, st);
    } else if (kind == HitKind::Close) {
        m_rt->DrawLine({cx - 4.5f * s, cy - 4.5f * s}, {cx + 4.5f * s, cy + 4.5f * s}, brush, 1.5f * s, st);
        m_rt->DrawLine({cx + 4.5f * s, cy - 4.5f * s}, {cx - 4.5f * s, cy + 4.5f * s}, brush, 1.5f * s, st);
    } else if (kind == HitKind::Bookmark) {
        D2D1_MATRIX_3X2_F prev_xf{};
        m_rt->GetTransform(&prev_xf);
        m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
        if (m_bookmarkGeom) {
            if (state_flag) {
                m_rt->FillGeometry(m_bookmarkGeom.Get(), m_brAccent.Get());
            } else {
                m_rt->DrawGeometry(m_bookmarkGeom.Get(), brush, 1.45f, st);
            }
        }
        m_rt->SetTransform(prev_xf);
    } else if (kind == HitKind::Downloads) {
        // Sleek circular ring with centered downward arrow
        m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.8f * s, 5.8f * s), brush, 1.45f * s, st);
        m_rt->DrawLine({cx, cy - 3.0f * s}, {cx, cy + 2.6f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 2.5f * s, cy + 0.4f * s}, {cx, cy + 2.9f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 2.5f * s, cy + 0.4f * s}, {cx, cy + 2.9f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::Extensions) {
        // Continuous single-path puzzle piece outline
        D2D1_MATRIX_3X2_F prev_xf{};
        m_rt->GetTransform(&prev_xf);
        m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
        if (m_puzzleGeom) {
            m_rt->DrawGeometry(m_puzzleGeom.Get(), brush, 1.45f, st);
        }
        m_rt->SetTransform(prev_xf);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.1f * s, 3.1f * s), m_brAccent.Get());
        }
    } else if (kind == HitKind::AppMenu) {
        // Stylized 3-bar menu with crisp rounded strokes
        m_rt->DrawLine({cx - 5.8f * s, cy - 4.0f * s}, {cx + 5.8f * s, cy - 4.0f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 3.2f * s, cy}, {cx + 5.8f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.8f * s, cy + 4.0f * s}, {cx + 5.8f * s, cy + 4.0f * s}, brush, 1.55f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.1f * s, 3.1f * s), m_brOk.Get());
        }
    }
}

void ChromeRenderer::DrawTopChrome(const ChromeRenderState& state, const ChromeLayoutResult& lay, int w, int top_h) {
    const float s = m_metrics.scale;
    const float wf = static_cast<float>(w);
    const float tab_h = static_cast<float>(lay.tab_bar_h);
    const float chrome_h = static_cast<float>(lay.nav_bar_y + lay.nav_bar_h);
    const BrowserTab* active_tab = state.tabs ? state.tabs->ActiveTab() : nullptr;
    // Unified two-tier chrome: tab strip (base_bg) + elevated nav bar (bar_bg)
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.base_bg));
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), m_brDynamic.Get());
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg));
        m_rt->FillRectangle(D2D1::RectF(0.0f, tab_h, wf, chrome_h), m_brDynamic.Get());
        if (tab_h > 0.0f) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.80f));
            m_rt->DrawLine({0.0f, SnapHalfPx(tab_h)}, {wf, SnapHalfPx(tab_h)}, m_brDynamic.Get(), 1.0f);
        }
    } else {
        m_rt->FillRectangle(D2D1::RectF(0, tab_h, wf, chrome_h), m_brNav.Get());
    }
    m_rt->DrawLine({0, chrome_h - 0.5f}, {wf, chrome_h - 0.5f}, m_brPillBorder.Get(), 1.0f);

    // Grouped Navigation Capsule (Back, Forward, Reload, Home)
    const std::string_view cstyle = state.chrome_corner_style;
    if (lay.nav_group_pill.Width() > 20.0f && m_brDynamic) {
        const float ng_rad = ResolveChromeCornerRadius(cstyle, lay.nav_group_pill.Height() * 0.5f / s, lay.nav_group_pill.Height(), s);
        const D2D1_ROUNDED_RECT ng_pill = D2D1::RoundedRect(
            D2D1::RectF(lay.nav_group_pill.left, lay.nav_group_pill.top, lay.nav_group_pill.right, lay.nav_group_pill.bottom),
            ng_rad, ng_rad);
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg, 0.98f));
        m_rt->FillRoundedRectangle(ng_pill, m_brDynamic.Get());
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.92f));
        m_rt->DrawRoundedRectangle(ng_pill, m_brDynamic.Get(), 1.0f);
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.045f));
        m_rt->DrawLine({lay.nav_group_pill.left + ng_rad, lay.nav_group_pill.top + 0.8f},
                       {lay.nav_group_pill.right - ng_rad, lay.nav_group_pill.top + 0.8f}, m_brDynamic.Get(), 1.0f);
    }

    // Unified Performance Capsule (Boost Mode | Live RAM) mirroring Navigation Capsule
    if (!lay.status_capsule.Empty() && m_brDynamic) {
        const float sc_rad = ResolveChromeCornerRadius(cstyle, lay.status_capsule.Height() * 0.5f / s, lay.status_capsule.Height(), s);
        const D2D1_ROUNDED_RECT sc_pill = D2D1::RoundedRect(
            D2D1::RectF(lay.status_capsule.left, lay.status_capsule.top, lay.status_capsule.right, lay.status_capsule.bottom),
            sc_rad, sc_rad);
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg, 0.98f));
        m_rt->FillRoundedRectangle(sc_pill, m_brDynamic.Get());
        m_brDynamic->SetColor(D2D1::ColorF(state.boost_mode ? 0x10B981u : m_theme.border, state.boost_mode ? 0.58f : 0.92f));
        m_rt->DrawRoundedRectangle(sc_pill, m_brDynamic.Get(), 1.0f);
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.045f));
        m_rt->DrawLine({lay.status_capsule.left + sc_rad, lay.status_capsule.top + 0.8f},
                       {lay.status_capsule.right - sc_rad, lay.status_capsule.top + 0.8f}, m_brDynamic.Get(), 1.0f);
        if (!lay.boost_pill.Empty() && !lay.ram_badge.Empty()) {
            const float sep_x = SnapHalfPx((lay.boost_pill.right + lay.ram_badge.left) * 0.5f);
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.72f));
            m_rt->DrawLine({sep_x, lay.status_capsule.top + 5.0f * s},
                           {sep_x, lay.status_capsule.bottom - 5.0f * s}, m_brDynamic.Get(), 1.0f);
        }
    }

    // Smooth 60fps eased navigation progress bar along bottom of nav bar
    if (state.nav_progress > 0.005f && state.nav_progress_alpha > 0.005f && m_brDynamic) {
        const float bar_w = std::clamp(state.nav_progress, 0.0f, 1.0f) * wf;
        const float bar_y = chrome_h - 2.4f * s;
        const uint32_t base_rgb = (active_tab && active_tab->is_private) ? 0xA855F7u : m_accentRgb;
        m_brDynamic->SetColor(D2D1::ColorF(base_rgb, state.nav_progress_alpha));
        m_rt->FillRectangle(D2D1::RectF(0.0f, bar_y, bar_w, chrome_h), m_brDynamic.Get());

        if (active_tab && active_tab->is_loading && bar_w > 24.0f * s) {
            const float shim_w = std::min<float>(90.0f * s, bar_w * 0.4f);
            const float shim_x = (state.nav_progress_shimmer * (bar_w + shim_w)) - shim_w;
            m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.42f * state.nav_progress_alpha));
            m_rt->FillRectangle(
                D2D1::RectF(std::max<float>(0.0f, shim_x), bar_y,
                            std::min<float>(bar_w, shim_x + shim_w), chrome_h),
                m_brDynamic.Get());
        }
    }

    // Unified Recessed Pill Omnibox with silky focus halo and hover sheen
    const float pill_left = lay.url_pill.left;
    const float pill_right = lay.url_pill.right;
    const float pill_rad = ResolveChromeCornerRadius(cstyle, lay.url_pill.Height() * 0.5f / s, lay.url_pill.Height(), s);
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(pill_left, lay.url_pill.top, pill_right, lay.url_pill.bottom), pill_rad, pill_rad);
    if (m_brDynamic) {
        const uint32_t focus_rgb = (active_tab && active_tab->is_private) ? 0xA855F7u : m_accentRgb;
        if (state.url_focused) {
            m_brDynamic->SetColor(D2D1::ColorF(focus_rgb, 0.16f));
            m_rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(pill_left - 2.0f * s, lay.url_pill.top - 2.0f * s,
                                              pill_right + 2.0f * s, lay.url_pill.bottom + 2.0f * s),
                                  pill_rad + 2.0f * s, pill_rad + 2.0f * s),
                m_brDynamic.Get(), 2.4f * s);
        }
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg, 0.98f));
        m_rt->FillRoundedRectangle(pill, m_brDynamic.Get());
        const bool url_hov = (state.hover.kind == HitKind::UrlBar && !state.url_focused);
        const uint32_t bd_rgb = state.url_focused ? focus_rgb : m_theme.border;
        const float bd_alpha = state.url_focused ? 0.95f : (url_hov ? std::clamp(0.92f + 0.08f * m_hoverAlpha, 0.92f, 1.0f) : 0.88f);
        m_brDynamic->SetColor(D2D1::ColorF(bd_rgb, bd_alpha));
        m_rt->DrawRoundedRectangle(pill, m_brDynamic.Get(), state.url_focused ? 1.4f : 1.0f);
        if (!state.url_focused) {
            m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, url_hov ? (0.04f + 0.03f * m_hoverAlpha) : 0.035f));
            m_rt->DrawLine({pill_left + pill_rad, lay.url_pill.top + 0.8f},
                           {pill_right - pill_rad, lay.url_pill.top + 0.8f}, m_brDynamic.Get(), 1.0f);
        }
    } else {
        m_rt->FillRoundedRectangle(pill, m_brPill.Get());
        m_rt->DrawRoundedRectangle(pill, m_brPillBorder.Get(), 1.0f);
    }

    DrawSecurityIcon(state.url_security,
                     D2D1::RectF(pill_left + 8.0f * s, lay.url_pill.top, pill_left + 28.0f * s, lay.url_pill.bottom),
                     state.url_focused);

    // Unfocused URL display: zero per-frame allocations via raw URL + mode cache
    if (!state.url_focused && !state.show_native_start && !state.active_url_text.empty() && m_textFormat && m_dwrite) {
        const bool copy_visible = (state.hover.kind == HitKind::UrlBar || state.hover.kind == HitKind::CopyUrl);
        const bool use_domain_only = state.minimal_url_bar && !copy_visible;
        if (m_cachedRawUrlText != state.active_url_text || m_cachedUrlDomainOnly != use_domain_only) {
            m_cachedRawUrlText.assign(state.active_url_text);
            m_cachedUrlDomainOnly = use_domain_only;
            m_cachedUrlText = use_domain_only
                ? Utf8ToWide(FormatIdleOmniboxUrl(WideToUtf8(m_cachedRawUrlText)))
                : m_cachedRawUrlText;
            const auto parts = SplitUrlForDomainHighlight(WideToUtf8(m_cachedUrlText));
            m_cachedUrlPrefLen = static_cast<UINT32>(Utf8ToWide(parts.prefix).size());
            m_cachedUrlDomLen = static_cast<UINT32>(Utf8ToWide(parts.domain).size());
            m_cachedUrlLayoutPtr = nullptr;
        }
        const float tx_l = lay.url_edit.left;
        const float tx_r = copy_visible ? std::max<float>(tx_l + 20.0f, lay.url_edit.right - 24.0f * s) : lay.url_edit.right;
        const float tx_w = std::max<float>(20.0f, tx_r - tx_l);
        const float tx_h = lay.url_pill.Height();
        if (IDWriteTextLayout* ul = GetOrCreateTextLayout(m_cachedUrlText, m_textFormat.Get(), tx_w, tx_h)) {
            if (ul != m_cachedUrlLayoutPtr) {
                const UINT32 total_len = static_cast<UINT32>(m_cachedUrlText.size());
                if (m_cachedUrlPrefLen > 0) ul->SetDrawingEffect(m_brMuted.Get(), {0, m_cachedUrlPrefLen});
                if (m_cachedUrlDomLen > 0) ul->SetDrawingEffect(m_brText.Get(), {m_cachedUrlPrefLen, m_cachedUrlDomLen});
                if (m_cachedUrlPrefLen + m_cachedUrlDomLen < total_len) {
                    ul->SetDrawingEffect(m_brMuted.Get(), {m_cachedUrlPrefLen + m_cachedUrlDomLen, total_len - (m_cachedUrlPrefLen + m_cachedUrlDomLen)});
                }
                m_cachedUrlLayoutPtr = ul;
            }
            m_rt->DrawTextLayout({tx_l, lay.url_pill.top}, ul, m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else if (!state.url_focused && state.show_native_start && m_textFormat) {
        const float tx_l = lay.url_edit.left;
        const float tx_r = lay.url_edit.right;
        if (tx_r > tx_l + 24.0f * s) {
            m_rt->DrawTextW(L"Search or enter address...", 26, m_textFormat.Get(),
                            D2D1::RectF(tx_l, lay.url_pill.top, tx_r, lay.url_pill.bottom),
                            m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Pixel-snapped 1px divider separating Page Actions from Browser Tools
    if (lay.toolbar_divider_x > pill_right) {
        m_rt->DrawLine({lay.toolbar_divider_x, lay.nav_bar_y + 10.0f * s},
                       {lay.toolbar_divider_x, chrome_h - 10.0f * s}, m_brPillBorder.Get(), 1.0f);
    }

    const float bar_l = static_cast<float>(lay.left_rail_w);
    // Bookmarks Bar strip
    if (state.show_bookmarks_bar) {
        const float by1 = static_cast<float>(lay.bookmarks_bar_y);
        const float by2 = by1 + static_cast<float>(lay.bookmarks_bar_h);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.rail_bg));
            m_rt->FillRectangle(D2D1::RectF(bar_l, by1, wf, by2), m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.88f));
            m_rt->DrawLine({bar_l, SnapHalfPx(by2 - 1.0f)}, {wf, SnapHalfPx(by2 - 1.0f)}, m_brDynamic.Get(), 1.0f);
        } else {
            m_rt->FillRectangle(D2D1::RectF(bar_l, by1, wf, by2), m_brNav.Get());
            m_rt->DrawLine({bar_l, SnapHalfPx(by2 - 1.0f)}, {wf, SnapHalfPx(by2 - 1.0f)}, m_brPillBorder.Get(), 1.0f);
        }
        if ((!state.bookmarks || state.bookmarks->empty()) && m_textFormat) {
            m_rt->DrawTextW(L"Bookmarks Bar (Ctrl+D to bookmark any page, Ctrl+Shift+B to hide)", 64,
                            m_textFormat.Get(), D2D1::RectF(bar_l + 12.0f * s, by1, wf - 12.0f * s, by2), m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Update Available / Live Updating Progress Bar banner (v2.7.4: clean, minimalistic, smooth 60fps)
    if (state.has_update_banner) {
        const float uy1 = static_cast<float>(lay.update_bar_y);
        const float uy2 = uy1 + static_cast<float>(lay.update_bar_h);
        const float ucy = (uy1 + uy2) * 0.5f;
        if (state.update_in_progress && m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x141E2Eu));
            m_rt->FillRectangle(D2D1::RectF(bar_l, uy1, wf, uy2), m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(0x243247u));
            m_rt->DrawLine({bar_l, SnapHalfPx(uy2 - 1.0f)}, {wf, SnapHalfPx(uy2 - 1.0f)}, m_brDynamic.Get(), 1.0f);
        } else {
            m_rt->FillRectangle(D2D1::RectF(bar_l, uy1, wf, uy2), m_brUpdateBg.Get());
            m_rt->DrawLine({bar_l, SnapHalfPx(uy2 - 1.0f)}, {wf, SnapHalfPx(uy2 - 1.0f)}, m_brOk.Get(), 1.0f);
        }

        if (state.update_in_progress) {
            const float smooth_pct = std::clamp(state.update_anim_percent, 0.0f, 100.0f);
            const float frac = smooth_pct / 100.0f;
            const float pct_w = 38.0f * s;
            const float bar_w = std::min<float>(176.0f * s, std::max<float>(72.0f * s, (wf - bar_l) * 0.24f));
            const float pct_r = wf - 14.0f * s;
            const float pct_l = pct_r - pct_w;
            const float tr_r = pct_l - 10.0f * s;
            const float tr_l = tr_r - bar_w;
            const float tr_h = 4.5f * s;
            const float tr_t = ucy - tr_h * 0.5f;
            const float tr_b = tr_t + tr_h;

            // Subtle accent dot + clean status text on the left
            m_rt->FillEllipse(D2D1::Ellipse({bar_l + 18.0f * s, ucy}, 3.0f * s, 3.0f * s), m_brAccent.Get());
            std::wstring_view umsg = state.update_stage_text;
            if (umsg.empty()) {
                m_scratchLabel.assign(L"Updating BrowseBai ");
                m_scratchLabel.append(state.update_tag);
                m_scratchLabel.append(L"...");
                umsg = m_scratchLabel;
            }
            if (m_textFormat) {
                const float msg_l = bar_l + 28.0f * s;
                const float msg_w = std::max<float>(20.0f, tr_l - msg_l - 12.0f * s);
                if (IDWriteTextLayout* utl = GetOrCreateTextLayout(umsg, m_textFormat.Get(), msg_w, uy2 - uy1)) {
                    m_rt->DrawTextLayout({msg_l, uy1}, utl, m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(umsg.data(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
                                    D2D1::RectF(msg_l, uy1, tr_l - 12.0f * s, uy2), m_brText.Get());
                }
            }

            // Minimalistic 4.5px rounded track + smooth interpolated fill
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(tr_l, tr_t, tr_r, tr_b), tr_h * 0.5f, tr_h * 0.5f),
                m_brPill.Get());
            if (frac > 0.002f) {
                const float fill_w = std::max<float>(tr_h, bar_w * frac);
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(tr_l, tr_t, std::min<float>(tr_r, tr_l + fill_w), tr_b), tr_h * 0.5f, tr_h * 0.5f),
                    m_brAccent.Get());
            }

            // Crisp percentage readout
            if (m_badgeFormat) {
                const int disp_pct = std::clamp(static_cast<int>(std::lround(smooth_pct)), 0, 100);
                wchar_t pct_buf[16];
                const int pct_len = std::swprintf(pct_buf, 16, L"%d%%", disp_pct);
                if (pct_len > 0) m_rt->DrawTextW(pct_buf, static_cast<UINT32>(pct_len), m_badgeFormat.Get(),
                                D2D1::RectF(pct_l, uy1, pct_r, uy2), m_brMuted.Get());
            }
        } else {
            m_scratchLabel.clear();
            if (!state.update_error_text.empty()) {
                m_scratchLabel.assign(L"Update failed: ");
                m_scratchLabel.append(state.update_error_text);
            } else {
                m_scratchLabel.assign(L"New BrowseBai update available: ");
                m_scratchLabel.append(state.update_tag);
                m_scratchLabel.append(L"  (SHA-256 verified)");
            }
            if (m_textFormat) {
                m_rt->DrawTextW(m_scratchLabel.c_str(), static_cast<UINT32>(m_scratchLabel.size()), m_textFormat.Get(),
                                      D2D1::RectF(bar_l + 14.0f * s, uy1, wf - 284.0f * s, uy2), m_brText.Get());
            }
        }
    }

    // Inline Site Permission Request banner
    if (state.has_perm_banner) {
        const float ry1 = static_cast<float>(lay.perm_bar_y);
        const float ry2 = ry1 + static_cast<float>(lay.perm_bar_h);
        m_rt->FillRectangle(D2D1::RectF(bar_l, ry1, wf, ry2), m_brTabActive.Get());
        m_rt->DrawLine({bar_l, SnapHalfPx(ry2 - 1.0f)}, {wf, SnapHalfPx(ry2 - 1.0f)}, m_brWarn.Get(), 1.0f);
        if (m_textFormat) {
            m_rt->DrawTextW(state.perm_prompt_text.data(), static_cast<UINT32>(state.perm_prompt_text.size()),
                            m_textFormat.Get(), D2D1::RectF(bar_l + 14.0f * s, ry1, wf - 246.0f * s, ry2), m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Auto-detected extension prompt banner
    if (state.has_prompt_bar && state.detected_extensions && !state.detected_extensions->empty()) {
        const float py1 = static_cast<float>(lay.prompt_bar_y);
        const float py2 = py1 + static_cast<float>(lay.prompt_bar_h);
        m_rt->FillRectangle(D2D1::RectF(bar_l, py1, wf, py2), m_brPromptBg.Get());
        m_rt->DrawLine({bar_l, SnapHalfPx(py2 - 1.0f)}, {wf, SnapHalfPx(py2 - 1.0f)}, m_brAccent.Get(), 1.0f);
        const auto& first = state.detected_extensions->front();
        const size_t ext_cnt = state.detected_extensions->size();
        if (m_cachedExtBannerKey != first.key || m_cachedExtBannerCount != ext_cnt) {
            m_cachedExtBannerKey = first.key;
            m_cachedExtBannerCount = ext_cnt;
            m_cachedExtBannerW = L"Extension detected (" + Utf8ToWide(first.source) + L"): " + Utf8ToWide(first.name);
            if (ext_cnt > 1) {
                m_cachedExtBannerW += L"  (+" + std::to_wstring(ext_cnt - 1) + L" more)";
            }
        }
        if (m_textFormat) {
            m_rt->DrawTextW(m_cachedExtBannerW.c_str(), static_cast<UINT32>(m_cachedExtBannerW.size()), m_textFormat.Get(),
                            D2D1::RectF(bar_l + 14.0f * s, py1, wf - 246.0f * s, py2), m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    const int active_idx = state.tabs ? state.tabs->ActiveIndex() : -1;

    auto draw_h_tab = [&](const HitRegion& hreg) {
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

            const auto& tab = state.tabs->Tabs()[hreg.index];
            const bool active = (hreg.index == active_idx);
            const bool tab_hovered = hovered ||
                ((state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                 state.hover.index == hreg.index);
            if (active) {
                // Connected rounded-shoulder active tab merging seamlessly into nav bar
                const bool is_dragged = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                const float l = hreg.rect.left;
                const float r = hreg.rect.right;
                const float t = hreg.rect.top;
                const float b = tab_h + 1.0f;
                const float tw_geo = std::max<float>(4.0f, r - l);
                const float th_geo = std::max<float>(4.0f, b - t);
                const float rad = std::min<float>(ResolveChromeCornerRadius(cstyle, 8.5f, th_geo, s), tw_geo * 0.25f);
                const float flare = (is_dragged || cstyle == "sharp") ? 0.0f : std::min<float>(7.0f * s, th_geo * 0.30f);

                if (EnsureActiveTabGeometry(tw_geo, th_geo, rad, flare) && m_brDynamic) {
                    D2D1_MATRIX_3X2_F prev_xf{};
                    m_rt->GetTransform(&prev_xf);
                    m_rt->SetTransform(D2D1::Matrix3x2F::Translation(l, t) * prev_xf);
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg));
                    m_rt->FillGeometry(m_activeTabFillGeo.Get(), m_brDynamic.Get());
                    if (m_activeTabRimGeo) {
                        const uint32_t rim_rgb = is_dragged ? m_accentRgb : (tab->is_private ? 0xA855F7u : m_theme.border);
                        m_brDynamic->SetColor(D2D1::ColorF(rim_rgb, is_dragged ? 0.94f : 0.86f));
                        m_rt->DrawGeometry(m_activeTabRimGeo.Get(), m_brDynamic.Get(), 1.0f);
                    }
                    m_rt->SetTransform(prev_xf);
                    const float bar_inset = std::min<float>(12.0f * s, tw_geo * 0.22f);
                    if (tw_geo > bar_inset * 2.0f + 6.0f * s) {
                        const uint32_t top_acc = tab->is_private ? 0xA855F7u : m_accentRgb;
                        m_brDynamic->SetColor(D2D1::ColorF(top_acc, 0.92f));
                        m_rt->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(l + bar_inset, t + 0.5f, r - bar_inset, t + 2.5f * s), 1.0f * s, 1.0f * s),
                            m_brDynamic.Get());
                    }
                } else {
                    const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(D2D1::RectF(l, t, r, b), rad, rad);
                    m_rt->FillRoundedRectangle(trr, m_brNav.Get());
                }
                if (is_dragged) {
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(hreg.rect.left - 3.0f * s, hreg.rect.top + 3.0f * s,
                                        hreg.rect.left - 0.5f * s, hreg.rect.bottom - 3.0f * s),
                            1.2f * s, 1.2f * s),
                        m_brAccent.Get());
                }
            } else {
                const float inact_h = std::max<float>(4.0f, (hreg.rect.bottom - 3.0f * s) - (hreg.rect.top + 1.0f * s));
                const float inact_r = ResolveChromeCornerRadius(cstyle, 8.0f, inact_h, s);
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(hreg.rect.left, hreg.rect.top + 1.0f * s, hreg.rect.right, hreg.rect.bottom - 3.0f * s),
                    inact_r, inact_r);
                if (tab_hovered && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, std::clamp(0.65f + 0.35f * m_hoverAlpha, 0.55f, 1.0f)));
                    m_rt->FillRoundedRectangle(rr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.55f * std::clamp(m_hoverAlpha, 0.25f, 1.0f)));
                    m_rt->DrawRoundedRectangle(rr, m_brDynamic.Get(), 1.0f);
                } else if (m_brDynamic) {
                    const bool next_is_active = (hreg.index + 1 == active_idx);
                    const bool next_is_hovered = ((state.hover.kind == HitKind::Tab || state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                                                  state.hover.index == hreg.index + 1);
                    if (!next_is_active && !next_is_hovered && hreg.index + 1 < static_cast<int>(state.tabs->Tabs().size())) {
                        const float div_x = SnapHalfPx(hreg.rect.right + 1.5f * s);
                        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.65f));
                        m_rt->DrawLine({div_x, hreg.rect.top + 7.0f * s}, {div_x, hreg.rect.bottom - 7.0f * s}, m_brDynamic.Get(), 1.0f);
                    }
                }
            }

            // Favicon (if decoded)
            float text_left = hreg.rect.left + 10.0f * s;
            const float icon_sz = 15.0f * s;
            const float icon_y = (hreg.rect.top + hreg.rect.bottom - icon_sz) * 0.5f;
            if (tab->is_loading && m_reloadArc) {
                const float ix = tab->is_pinned
                    ? ((hreg.rect.left + hreg.rect.right - icon_sz) * 0.5f)
                    : (hreg.rect.left + 8.0f * s);
                const float rcx = ix + icon_sz * 0.5f;
                const float rcy = icon_y + icon_sz * 0.5f;
                D2D1_MATRIX_3X2_F prev_xf{};
                m_rt->GetTransform(&prev_xf);
                m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s * 1.15f, s * 1.15f) *
                                    D2D1::Matrix3x2F::Rotation(state.load_spin_deg) *
                                    D2D1::Matrix3x2F::Translation(rcx, rcy)) * prev_xf);
                m_rt->DrawGeometry(m_reloadArc.Get(), tab->is_private ? m_brPrivate.Get() : m_brAccent.Get(), 1.55f, m_roundStroke.Get());
                m_rt->SetTransform(prev_xf);
                text_left = ix + icon_sz + 6.0f * s;
            } else if (ID2D1Bitmap* bmp = GetOrUploadFavicon(tab->id, tab->favicon)) {
                const float ix = tab->is_pinned
                    ? ((hreg.rect.left + hreg.rect.right - icon_sz) * 0.5f)
                    : (hreg.rect.left + 8.0f * s);
                m_rt->DrawBitmap(bmp, D2D1::RectF(ix, icon_y, ix + icon_sz, icon_y + icon_sz));
                text_left = ix + icon_sz + 6.0f * s;
            } else if (tab->is_pinned) {
                const wchar_t ch = tab->title.empty() ? L'P' : tab->title[0];
                if (m_badgeFormat) {
                    m_rt->DrawTextW(&ch, 1, m_badgeFormat.Get(), hreg.rect,
                                          tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                }
            } else if (tab->is_native_start) {
                const float scx = hreg.rect.left + 15.5f * s;
                const float scy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
                ID2D1Brush* sbr = tab->is_private ? m_brPrivate.Get() : m_brAccent.Get();
                if (m_sparkleGeom) {
                    D2D1_MATRIX_3X2_F prev_xf{};
                    m_rt->GetTransform(&prev_xf);
                    m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(scx, scy)) * prev_xf);
                    m_rt->DrawGeometry(m_sparkleGeom.Get(), sbr, 1.3f, m_roundStroke.Get());
                    m_rt->SetTransform(prev_xf);
                }
                text_left = hreg.rect.left + 27.0f * s;
            }

            if (!tab->is_pinned && m_textFormat) {
                const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 50.0f * s : 26.0f * s;
                D2D1_RECT_F text_rc = D2D1::RectF(text_left, hreg.rect.top, hreg.rect.right - right_pad, hreg.rect.bottom);
                m_scratchLabel.clear();
                auto& label = m_scratchLabel;
                if (tab->is_private) label += L"[P] ";
                if (tab->is_suspended) label += L"[zZ] ";
                label += tab->title;
                IDWriteTextFormat* tfmt = (active && m_tabActiveFormat) ? m_tabActiveFormat.Get() : m_textFormat.Get();
                const float tw = std::max<float>(4.0f, text_rc.right - text_rc.left);
                const float th = std::max<float>(4.0f, text_rc.bottom - text_rc.top);
                if (IDWriteTextLayout* tl = GetOrCreateTextLayout(label, tfmt, tw, th)) {
                    m_rt->DrawTextLayout({text_rc.left, text_rc.top}, tl, active ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    if (tw > 28.0f * s) {
                        DrawTabFadeMask(D2D1::RectF(text_rc.right - 14.0f * s, text_rc.top + 4.0f * s, text_rc.right, text_rc.bottom - 4.0f * s), active, tab_hovered);
                    }
                } else {
                    m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), tfmt,
                                    text_rc, active ? m_brText.Get() : m_brMuted.Get());
                }
}
    };
    const HitRegion* dragged_tab_hreg = nullptr;

    // Pass 0: 60fps shrinking ghosts for recently closed horizontal tabs
    if (!state.vertical_tabs_enabled && !m_closingTabs.empty() && m_brDynamic) {
        for (const auto& g : m_closingTabs) {
            if (g.is_vertical) continue;
            const float sc_w = ComputeTabCloseShrinkScale(g.progress);
            const float gw = (g.rect.right - g.rect.left) * sc_w;
            if (gw <= 1.5f) continue;
            const float ga = std::clamp(1.0f - g.progress, 0.0f, 1.0f);
            const float gt = g.rect.top + 1.0f * s;
            const float gb = g.rect.bottom - 3.0f * s;
            const float gr = ResolveChromeCornerRadius(cstyle, 8.0f, std::max<float>(4.0f, gb - gt), s);
            const D2D1_ROUNDED_RECT grr = D2D1::RoundedRect(D2D1::RectF(g.rect.left, gt, g.rect.left + gw, gb), gr, gr);
            m_brDynamic->SetColor(D2D1::ColorF(g.is_private ? 0xA855F7u : m_theme.hover_bg, (g.is_private ? 0.35f : 0.72f) * ga));
            m_rt->FillRoundedRectangle(grr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.55f * ga));
            m_rt->DrawRoundedRectangle(grr, m_brDynamic.Get(), 1.0f);
        }
    }

    // Pass 1: tabs + toolbar + prompt + find controls
    for (const auto& hreg : m_hits) {
        if (hreg.kind == HitKind::TabClose || hreg.kind == HitKind::TabMute ||
            hreg.kind == HitKind::SidebarCollapse) continue;
        if (state.vertical_tabs_enabled && (hreg.kind == HitKind::Tab || hreg.kind == HitKind::NewTab)) continue;
        if (hreg.kind == HitKind::UrlBar) continue;

        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::Tab && state.tabs && hreg.index >= 0 &&
            hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            if (state.is_dragging_tab && state.drag_tab_index == hreg.index) {
                dragged_tab_hreg = &hreg;
            } else {
                draw_h_tab(hreg);
            }
        } else if (hreg.kind == HitKind::NewTab) {
            const float pop = m_newTabPop;
            const float nrad = (hreg.rect.bottom - hreg.rect.top) * 0.5f;
            if (pop > 0.0f && m_brDynamic) {
                const float expand = (1.0f - pop) * 3.0f * s;
                const D2D1_RECT_F prc = D2D1::RectF(hreg.rect.left - expand, hreg.rect.top - expand, hreg.rect.right + expand, hreg.rect.bottom + expand);
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.22f * pop));
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, nrad, nrad), m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.72f * pop));
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(prc, nrad + expand, nrad + expand), m_brDynamic.Get(), 1.35f);
            } else if (hovered && m_brDynamic) {
                const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.94f * ha));
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, nrad, nrad), m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.65f * ha));
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, nrad, nrad), m_brDynamic.Get(), 1.0f);
            } else if (hovered) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabHover.Get());
            }
            DrawGlyph(hreg.kind, hreg.rect, (pop > 0.15f) ? m_brAccent.Get() : (hovered ? m_brText.Get() : m_brMuted.Get()));
        } else if (hreg.kind == HitKind::TabScrollLeft || hreg.kind == HitKind::TabScrollRight) {
            if (m_brFadeIdle) {
                const float fade_w = 18.0f * s;
                D2D1_RECT_F frc = (hreg.kind == HitKind::TabScrollLeft)
                    ? D2D1::RectF(hreg.rect.right, hreg.rect.top, hreg.rect.right + fade_w, hreg.rect.bottom)
                    : D2D1::RectF(hreg.rect.left - fade_w, hreg.rect.top, hreg.rect.left, hreg.rect.bottom);
                if (hreg.kind == HitKind::TabScrollLeft) {
                    m_brFadeIdle->SetStartPoint({frc.right, frc.top});
                    m_brFadeIdle->SetEndPoint({frc.left, frc.top});
                } else {
                    m_brFadeIdle->SetStartPoint({frc.left, frc.top});
                    m_brFadeIdle->SetEndPoint({frc.right, frc.top});
                }
                m_rt->FillRectangle(frc, m_brFadeIdle.Get());
            }
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brTabActive.Get() : m_brNav.Get());
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (m_badgeFormat) {
                const wchar_t* ch = (hreg.kind == HitKind::TabScrollLeft) ? L"\u2039" : L"\u203A";
                m_rt->DrawTextW(ch, 1, m_badgeFormat.Get(), hreg.rect, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::Minimize || hreg.kind == HitKind::Maximize || hreg.kind == HitKind::Close) {
            if (hovered) {
                const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(hreg.kind == HitKind::Close ? 0xE11D48u : m_theme.hover_bg, ha));
                    m_rt->FillRectangle(hreg.rect, m_brDynamic.Get());
                } else {
                    m_rt->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
                }
            }
            DrawGlyph(hreg.kind, hreg.rect, m_brText.Get());
        } else if (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward || hreg.kind == HitKind::Reload ||
                   hreg.kind == HitKind::Home || hreg.kind == HitKind::Bookmark ||
                   hreg.kind == HitKind::Downloads || hreg.kind == HitKind::Extensions ||
                   hreg.kind == HitKind::AppMenu) {
            const bool enabled = (hreg.kind == HitKind::Back) ? (active_tab && active_tab->can_go_back)
                               : (hreg.kind == HitKind::Forward) ? (active_tab && active_tab->can_go_forward)
                               : true;
            const bool pressed = (enabled && state.pressed_kind == hreg.kind && state.pressed_index == hreg.index);
            const bool flyout_open =
                (hreg.kind == HitKind::Bookmark && state.active_ext_popup_id == L"__flyout:bookmarks") ||
                (hreg.kind == HitKind::Downloads && state.active_ext_popup_id == L"__flyout:downloads") ||
                (hreg.kind == HitKind::Extensions && state.active_ext_popup_id == L"__flyout:extensions") ||
                (hreg.kind == HitKind::AppMenu && state.app_menu_open);
            const bool in_nav_capsule = (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward ||
                                         hreg.kind == HitKind::Reload || hreg.kind == HitKind::Home);
            const float brad = in_nav_capsule ? ((hreg.rect.bottom - hreg.rect.top) * 0.5f) : (6.0f * s);
            const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, brad, brad);
            if (pressed && m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.pressed_bg));
                m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                if (!in_nav_capsule) m_rt->DrawRoundedRectangle(bpill, m_brPillBorder.Get(), 1.0f);
            } else if ((hovered && enabled) || flyout_open) {
                const float ha = flyout_open ? 1.0f : std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(in_nav_capsule ? m_theme.hover_bg : m_theme.pill_bg, 0.94f * ha));
                    m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                    if (!in_nav_capsule) {
                        m_brDynamic->SetColor(D2D1::ColorF(flyout_open ? m_accentRgb : m_theme.border, (flyout_open ? 0.92f : 0.85f) * ha));
                        m_rt->DrawRoundedRectangle(bpill, m_brDynamic.Get(), flyout_open ? 1.25f : 1.0f);
                    }
                } else {
                    m_rt->FillRoundedRectangle(bpill, m_brTabActive.Get());
                    m_rt->DrawRoundedRectangle(bpill, flyout_open ? m_brAccent.Get() : m_brPillBorder.Get(), flyout_open ? 1.25f : 1.0f);
                }
            }
            bool flag = false;
            if (hreg.kind == HitKind::Bookmark) flag = state.active_bookmarked;
            else if (hreg.kind == HitKind::Reload) flag = (active_tab && active_tab->is_loading);
            else if (hreg.kind == HitKind::Extensions) flag = (state.detected_extensions && !state.detected_extensions->empty());
            else if (hreg.kind == HitKind::AppMenu) flag = state.update_available;
            if (hreg.kind == HitKind::Downloads && state.tabs && state.tabs->LatestDownload()) {
                const auto* dl_top = state.tabs->LatestDownload();
                const bool dl_active = (dl_top->status == DownloadStatus::InProgress || dl_top->status == DownloadStatus::Paused);
                const float done_alpha = (dl_top->status == DownloadStatus::Completed)
                    ? ComputeDownloadDoneFadeAlpha(dl_top->completed_at_ms, GetTickCount64()) : 0.0f;
                const bool dl_done_vis = (!dl_active && done_alpha > 0.01f);
                if (dl_done_vis && m_brDynamic) {
                    const D2D1_ROUNDED_RECT glow_rr = D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s);
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.16f * done_alpha));
                    m_rt->FillRoundedRectangle(glow_rr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.72f * done_alpha));
                    m_rt->DrawRoundedRectangle(glow_rr, m_brDynamic.Get(), 1.1f * s);
                }
                D2D1_RECT_F icon_rc = hreg.rect;
                if (dl_active) {
                    icon_rc.top -= 1.5f * s;
                    icon_rc.bottom -= 1.5f * s;
                }
                ID2D1Brush* dl_brush = dl_active
                    ? m_brAccent.Get()
                    : (dl_done_vis ? m_brOk.Get() : (enabled ? m_brText.Get() : m_brMuted.Get()));
                DrawGlyph(hreg.kind, icon_rc, dl_brush, flag);
                if (dl_active) {
                    const float frac = ComputeDownloadProgressFraction(dl_top->bytes_received, dl_top->total_bytes, false);
                    const float bx1 = hreg.rect.left + 5.0f * s;
                    const float bx2 = hreg.rect.right - 5.0f * s;
                    const float by2 = hreg.rect.bottom - 2.5f * s;
                    const float by1 = by2 - 2.5f * s;
                    const float track_w = std::max<float>(4.0f * s, bx2 - bx1);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(m_theme.base_bg, 0.92f));
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx1, by1, bx2, by2), 1.25f * s, 1.25f * s), m_brDynamic.Get());
                    }
                    const float fill_w = std::max<float>(3.0f * s, track_w * frac);
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(bx1, by1, std::min<float>(bx2, bx1 + fill_w), by2), 1.25f * s, 1.25f * s),
                        dl_top->status == DownloadStatus::Paused ? m_brWarn.Get() : m_brAccent.Get());
                } else if (dl_done_vis && m_brDynamic) {
                    const float bx = hreg.rect.right - 5.5f * s;
                    const float by = hreg.rect.top + 5.5f * s;
                    const float br = 4.4f * s;
                    m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, done_alpha));
                    m_rt->FillEllipse(D2D1::Ellipse({bx, by}, br, br), m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.base_bg, done_alpha));
                    ID2D1StrokeStyle* st = m_roundStroke.Get();
                    m_rt->DrawLine({bx - 1.9f * s, by + 0.1f * s}, {bx - 0.4f * s, by + 1.6f * s}, m_brDynamic.Get(), 1.3f * s, st);
                    m_rt->DrawLine({bx - 0.4f * s, by + 1.6f * s}, {bx + 2.1f * s, by - 1.5f * s}, m_brDynamic.Get(), 1.3f * s, st);
                }
            } else {
                DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get(), flag);
            }

        } else if (hreg.kind == HitKind::BookmarkBarItem && state.bookmarks &&
                   hreg.index >= 0 && hreg.index < static_cast<int>(state.bookmarks->size())) {
            const auto& bm = (*state.bookmarks)[static_cast<size_t>(hreg.index)];
            if (hovered) {
                const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.92f * ha));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                } else {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabActive.Get());
                }
            }
            float bm_ico_off = 0.0f;
            if (state.bookmark_icons && hreg.index < static_cast<int>(state.bookmark_icons->size())) {
                if (ID2D1Bitmap* bm_bmp = GetOrUploadQuickLinkIcon((*state.bookmark_icons)[static_cast<size_t>(hreg.index)])) {
                    const float bsz = 14.0f * s;
                    const float bx_i = hreg.rect.left + 7.0f * s;
                    const float by_i = (hreg.rect.top + hreg.rect.bottom - bsz) * 0.5f;
                    m_rt->DrawBitmap(bm_bmp, D2D1::RectF(bx_i, by_i, bx_i + bsz, by_i + bsz), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    bm_ico_off = 18.0f * s;
                }
            }
            const std::wstring& lbl = bm.title.empty() ? bm.url : bm.title;
            if (m_textFormat) {
                const float bml = hreg.rect.left + 8.0f * s + bm_ico_off;
                const float bmw = std::max<float>(4.0f, (hreg.rect.right - 8.0f * s) - bml);
                const float bmh = std::max<float>(4.0f, hreg.rect.bottom - hreg.rect.top);
                if (IDWriteTextLayout* btl = GetOrCreateTextLayout(lbl, m_textFormat.Get(), bmw, bmh)) {
                    m_rt->DrawTextLayout({bml, hreg.rect.top}, btl, hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                    D2D1::RectF(bml, hreg.rect.top, hreg.rect.right - 8.0f * s, hreg.rect.bottom),
                                    hovered ? m_brText.Get() : m_brMuted.Get());
                }
            }
        } else if (hreg.kind == HitKind::PermAllow || hreg.kind == HitKind::PermOnce || hreg.kind == HitKind::PermBlock) {
            ID2D1Brush* fill = (hreg.kind == HitKind::PermAllow) ? m_brOk.Get()
                             : (hreg.kind == HitKind::PermBlock && hovered) ? m_brDanger.Get()
                             : (hovered ? m_brTabActive.Get() : m_brPill.Get());
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), fill);
            const wchar_t* lbl = (hreg.kind == HitKind::PermAllow) ? L"Allow"
                               : (hreg.kind == HitKind::PermOnce ? L"Once" : L"Block");
            if (m_badgeFormat) {
                m_rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(),
                                      hreg.rect, hreg.kind == HitKind::PermAllow ? m_brNav.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::ExtensionsOverflow) {
            const bool pressed = (state.pressed_kind == hreg.kind);
            if (hovered || pressed) {
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(pressed ? m_theme.pressed_bg : m_theme.hover_bg));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                }
            }
            if (m_badgeFormat) {
                m_rt->DrawTextW(L"\u00BB", 1, m_badgeFormat.Get(), hreg.rect, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::ZoomReset) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s),
                                             hovered ? m_brTabActive.Get() : m_brNav.Get());
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            const int pct = static_cast<int>(std::lround(state.active_zoom * 100.0));
            wchar_t zbuf[16];
            const int zlen = std::swprintf(zbuf, 16, L"%d%%", pct);
            if (m_badgeFormat && zlen > 0) {
                m_rt->DrawTextW(zbuf, static_cast<UINT32>(zlen), m_badgeFormat.Get(),
                                      hreg.rect, m_brAccent.Get());
            }
        } else if (hreg.kind == HitKind::BoostToggle) {
            const float brad = ResolveChromeCornerRadius(cstyle, (hreg.rect.bottom - hreg.rect.top) * 0.5f / s, hreg.rect.bottom - hreg.rect.top, s);
            const D2D1_ROUNDED_RECT brr = D2D1::RoundedRect(hreg.rect, brad, brad);
            const bool on = state.boost_mode;
            const bool pressed = (state.pressed_kind == HitKind::BoostToggle);
            const float ha = hovered ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            if (m_brDynamic) {
                if (on) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, pressed ? 0.34f : (0.19f + 0.10f * ha)));
                    m_rt->FillRoundedRectangle(brr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.72f + 0.24f * ha));
                    m_rt->DrawRoundedRectangle(brr, m_brDynamic.Get(), 1.1f);
                } else if (pressed || hovered) {
                    m_brDynamic->SetColor(D2D1::ColorF(pressed ? m_theme.pressed_bg : m_theme.hover_bg, pressed ? 0.96f : (0.94f * ha)));
                    m_rt->FillRoundedRectangle(brr, m_brDynamic.Get());
                }
            }
            const float lx = hreg.rect.left + (on ? 10.5f : 14.5f) * s;
            const float cy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
            ID2D1Brush* bolt_br = on ? m_brOk.Get() : (hovered ? m_brText.Get() : m_brMuted.Get());
            m_rt->DrawLine({lx + 1.5f * s, cy - 4.4f * s}, {lx - 2.1f * s, cy + 0.3f * s}, bolt_br, 1.35f * s, m_roundStroke.Get());
            m_rt->DrawLine({lx - 2.1f * s, cy + 0.3f * s}, {lx + 1.7f * s, cy + 0.3f * s}, bolt_br, 1.35f * s, m_roundStroke.Get());
            m_rt->DrawLine({lx + 1.7f * s, cy + 0.3f * s}, {lx - 1.4f * s, cy + 4.6f * s}, bolt_br, 1.35f * s, m_roundStroke.Get());
            if (m_badgeFormat) {
                const wchar_t* blbl = on ? L"Boost On" : L"Boost";
                const D2D1_RECT_F trc = D2D1::RectF(hreg.rect.left + (on ? 15.0f : 17.5f) * s, hreg.rect.top, hreg.rect.right - 4.0f * s, hreg.rect.bottom);
                if (m_brDynamic && on) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x6EE7B7u));
                    m_rt->DrawTextW(blbl, static_cast<UINT32>(wcslen(blbl)), m_badgeFormat.Get(),
                                    trc, m_brDynamic.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(blbl, static_cast<UINT32>(wcslen(blbl)), m_badgeFormat.Get(),
                                    trc, hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        } else if (hreg.kind == HitKind::RamBadge) {
            const float rrad = ResolveChromeCornerRadius(cstyle, (hreg.rect.bottom - hreg.rect.top) * 0.5f / s, hreg.rect.bottom - hreg.rect.top, s);
            const D2D1_ROUNDED_RECT rrr = D2D1::RoundedRect(hreg.rect, rrad, rrad);
            const bool pressed = (state.pressed_kind == HitKind::RamBadge);
            const float ha = hovered ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            const int ram_lvl = ClassifyRamBadgeLevel(state.total_ram_mb);
            const uint32_t dot_rgb = (ram_lvl == 2) ? 0xF43F5Eu : ((ram_lvl == 1) ? 0xF59E0Bu : 0x10B981u);
            if (m_brDynamic) {
                if (state.ram_trim_flash) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, 0.24f));
                    m_rt->FillRoundedRectangle(rrr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.85f));
                    m_rt->DrawRoundedRectangle(rrr, m_brDynamic.Get(), 1.15f);
                } else if (lay.merged_perf_pill && state.boost_mode) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, pressed ? 0.32f : (0.16f + 0.08f * ha)));
                    m_rt->FillRoundedRectangle(rrr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.65f + 0.25f * ha));
                    m_rt->DrawRoundedRectangle(rrr, m_brDynamic.Get(), 1.05f);
                } else if (pressed || hovered) {
                    m_brDynamic->SetColor(D2D1::ColorF(pressed ? m_theme.pressed_bg : m_theme.hover_bg, pressed ? 0.96f : (0.94f * ha)));
                    m_rt->FillRoundedRectangle(rrr, m_brDynamic.Get());
                }
                const float dx = hreg.rect.left + 9.5f * s;
                const float dy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
                if (lay.merged_perf_pill && state.boost_mode) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x34D399u, 0.95f));
                    m_rt->DrawLine({dx + 1.2f * s, dy - 4.0f * s}, {dx - 1.8f * s, dy + 0.2f * s}, m_brDynamic.Get(), 1.35f * s, m_roundStroke.Get());
                    m_rt->DrawLine({dx - 1.8f * s, dy + 0.2f * s}, {dx + 1.5f * s, dy + 0.2f * s}, m_brDynamic.Get(), 1.35f * s, m_roundStroke.Get());
                    m_rt->DrawLine({dx + 1.5f * s, dy + 0.2f * s}, {dx - 1.2f * s, dy + 4.2f * s}, m_brDynamic.Get(), 1.35f * s, m_roundStroke.Get());
                } else {
                    m_brDynamic->SetColor(D2D1::ColorF(dot_rgb, 0.22f + 0.14f * ha));
                    m_rt->FillEllipse(D2D1::Ellipse({dx, dy}, (4.0f + 0.6f * ha) * s, (4.0f + 0.6f * ha) * s), m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(dot_rgb, 0.95f));
                    m_rt->FillEllipse(D2D1::Ellipse({dx, dy}, 2.4f * s, 2.4f * s), m_brDynamic.Get());
                }
            }
            wchar_t rbuf[24];
            const int rlen = std::swprintf(rbuf, 24, L"%llu MB", static_cast<unsigned long long>(state.total_ram_mb));
            if (m_badgeFormat && rlen > 0) {
                const D2D1_RECT_F rrc = D2D1::RectF(hreg.rect.left + 13.0f * s, hreg.rect.top, hreg.rect.right - 4.0f * s, hreg.rect.bottom);
                m_rt->DrawTextW(rbuf, static_cast<UINT32>(rlen), m_badgeFormat.Get(),
                                rrc, hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else if (hreg.kind == HitKind::CopyUrl) {
            const bool show_copy = hovered || (state.hover.kind == HitKind::UrlBar);
            if (show_copy && m_brDynamic) {
                const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                if (hovered) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.94f * ha));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 5.0f * s, 5.0f * s), m_brDynamic.Get());
                }
                const float cx = (hreg.rect.left + hreg.rect.right) * 0.5f;
                const float cy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_accentRgb : m_theme.muted, hovered ? 1.0f : (0.85f * ha)));
                m_rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(cx - 2.0f * s, cy - 2.2f * s, cx + 4.2f * s, cy + 4.6f * s), 1.3f * s, 1.3f * s),
                    m_brDynamic.Get(), 1.3f * s, m_roundStroke.Get());
                m_rt->DrawLine({cx - 4.0f * s, cy + 2.0f * s}, {cx - 4.0f * s, cy - 4.2f * s}, m_brDynamic.Get(), 1.3f * s, m_roundStroke.Get());
                m_rt->DrawLine({cx - 4.0f * s, cy - 4.2f * s}, {cx + 1.8f * s, cy - 4.2f * s}, m_brDynamic.Get(), 1.3f * s, m_roundStroke.Get());
            }
        } else if (hreg.kind == HitKind::ProfileSwitcher) {
            const bool pressed = (state.pressed_kind == HitKind::ProfileSwitcher);
            const float ha = hovered ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            const bool named = !state.active_profile_name.empty();
            const float prad = named ? ((hreg.rect.bottom - hreg.rect.top) * 0.5f) : (6.0f * s);
            const D2D1_ROUNDED_RECT prr = D2D1::RoundedRect(hreg.rect, prad, prad);
            if (m_brDynamic) {
                if (named) {
                    m_brDynamic->SetColor(D2D1::ColorF(pressed ? m_theme.pressed_bg : (hovered ? m_theme.hover_bg : m_theme.filter_bg), 0.96f));
                    m_rt->FillRoundedRectangle(prr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, hovered ? 0.92f : 0.62f));
                    m_rt->DrawRoundedRectangle(prr, m_brDynamic.Get(), 1.05f);
                    const float dx = hreg.rect.left + 9.0f * s;
                    const float dy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
                    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.95f));
                    m_rt->FillEllipse(D2D1::Ellipse({dx, dy}, 2.6f * s, 2.6f * s), m_brDynamic.Get());
                    if (m_badgeFormat) {
                        if (m_cachedProfileNameSrc != state.active_profile_name) {
                    m_cachedProfileNameSrc.assign(state.active_profile_name);
                    m_cachedProfileNameW = Utf8ToWide(m_cachedProfileNameSrc);
                }
                const std::wstring& pw = m_cachedProfileNameW;
                        const D2D1_RECT_F trc = D2D1::RectF(hreg.rect.left + 14.0f * s, hreg.rect.top, hreg.rect.right - 6.0f * s, hreg.rect.bottom);
                        m_rt->DrawTextW(pw.c_str(), static_cast<UINT32>(pw.size()), m_badgeFormat.Get(),
                                        trc, hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                } else {
                    if (pressed || hovered) {
                        m_brDynamic->SetColor(D2D1::ColorF(pressed ? m_theme.pressed_bg : m_theme.pill_bg, pressed ? 0.96f : (0.94f * ha)));
                        m_rt->FillRoundedRectangle(prr, m_brDynamic.Get());
                        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.85f * (pressed ? 1.0f : ha)));
                        m_rt->DrawRoundedRectangle(prr, m_brDynamic.Get(), 1.0f);
                    }
                    const float cx = (hreg.rect.left + hreg.rect.right) * 0.5f;
                    const float cy = (hreg.rect.top + hreg.rect.bottom) * 0.5f;
                    ID2D1Brush* pbr = hovered ? m_brText.Get() : m_brMuted.Get();
                    ID2D1StrokeStyle* st = m_roundStroke.Get();
                    m_rt->DrawEllipse(D2D1::Ellipse({cx, cy - 2.6f * s}, 2.5f * s, 2.5f * s), pbr, 1.45f * s, st);
                    m_rt->DrawRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(cx - 4.8f * s, cy + 1.2f * s, cx + 4.8f * s, cy + 5.6f * s), 3.6f * s, 3.6f * s),
                        pbr, 1.45f * s, st);
                }
            }
        } else if (hreg.kind == HitKind::ShieldToggle) {
            DrawShieldBadge(hreg.rect, state.shield_enabled, hovered);
            if (state.active_site_meta_shield && m_brAccent) {
                m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.right - 4.0f * s, hreg.rect.bottom - 4.0f * s}, 2.6f * s, 2.6f * s), m_brAccent.Get());
            }
            if (state.active_site_has_permissions && m_brOk) {
                m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.right - 4.0f * s, hreg.rect.top + 4.0f * s}, 2.5f * s, 2.5f * s), m_brOk.Get());
            }
        } else if (hreg.kind == HitKind::PinnedExtension && state.pinned_extensions &&
                   hreg.index >= 0 && hreg.index < static_cast<int>(state.pinned_extensions->size())) {
            const auto& pe = (*state.pinned_extensions)[static_cast<size_t>(hreg.index)];
            const bool is_popup_active = (!state.active_ext_popup_id.empty() && state.active_ext_popup_id == pe.id);
            if (hovered || is_popup_active) {
                const float ha = is_popup_active ? 1.0f : std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.pill_bg, 0.94f * ha));
                    m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(is_popup_active ? m_accentRgb : m_theme.border, (is_popup_active ? 0.92f : 0.85f) * ha));
                    m_rt->DrawRoundedRectangle(bpill, m_brDynamic.Get(), is_popup_active ? 1.3f : 1.0f);
                } else {
                    m_rt->FillRoundedRectangle(bpill, m_brTabActive.Get());
                    m_rt->DrawRoundedRectangle(bpill, is_popup_active ? m_brAccent.Get() : m_brPillBorder.Get(), is_popup_active ? 1.3f : 1.0f);
                }
            }
            if (ID2D1Bitmap* ext_bmp = GetOrUploadExtIcon(pe)) {
                const float isz = 19.0f * s;
                const float ix = (hreg.rect.left + hreg.rect.right - isz) * 0.5f;
                const float iy = (hreg.rect.top + hreg.rect.bottom - isz) * 0.5f;
                m_rt->DrawBitmap(ext_bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz), pe.enabled ? 1.0f : 0.40f);
            } else {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s), m_brPill.Get());
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s), m_brPillBorder.Get(), 1.0f);
                if (m_badgeFormat) {
                    m_rt->DrawTextW(pe.monogram.c_str(), static_cast<UINT32>(pe.monogram.size()),
                                          m_badgeFormat.Get(), hreg.rect, pe.enabled ? m_brText.Get() : m_brMuted.Get());
                }
            }
            if (!pe.enabled) {
                m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.right - 4.0f * s, hreg.rect.bottom - 4.0f * s}, 2.4f * s, 2.4f * s),
                                        m_brMuted.Get());
            }
        } else if (hreg.kind == HitKind::UpdateInstall || hreg.kind == HitKind::UpdateSettings || hreg.kind == HitKind::UpdateDismiss) {
            ID2D1Brush* fill = (hreg.kind == HitKind::UpdateInstall)
                ? m_brOk.Get()
                : (hovered ? m_brTabActive.Get() : m_brPill.Get());
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), fill);
            const wchar_t* lbl = (hreg.kind == HitKind::UpdateInstall)
                ? L"Update Now"
                : (hreg.kind == HitKind::UpdateSettings ? L"Settings" : L"Later");
            if (m_badgeFormat) {
                m_rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(),
                                      hreg.rect, hreg.kind == HitKind::UpdateInstall ? m_brNav.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::PromptEnable || hreg.kind == HitKind::PromptDisable || hreg.kind == HitKind::PromptReview) {
            ID2D1Brush* fill = (hreg.kind == HitKind::PromptEnable)
                ? m_brOk.Get()
                : (hovered ? m_brTabActive.Get() : m_brPill.Get());
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), fill);
            const wchar_t* lbl = (hreg.kind == HitKind::PromptEnable)
                ? L"Enable"
                : (hreg.kind == HitKind::PromptDisable ? L"Disable" : L"Review");
            if (m_badgeFormat) {
                m_rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(),
                                      hreg.rect, hreg.kind == HitKind::PromptEnable ? m_brNav.Get() : m_brText.Get());
            }
        }
    }

    if (dragged_tab_hreg) {
        draw_h_tab(*dragged_tab_hreg);
    }

    // Pass 2: Tab close and cached speaker mute overlays (horizontal mode only)
    if (!state.vertical_tabs_enabled) for (const auto& hreg : m_hits) {
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);
        if (hreg.kind == HitKind::TabClose) {
            const bool owner_active = (hreg.index == active_idx);
            const bool owner_hov = hovered ||
                ((state.hover.kind == HitKind::Tab || state.hover.kind == HitKind::TabMute) && state.hover.index == hreg.index);
            const float ha = owner_hov ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            if (hovered) {
                const float cr = (hreg.rect.bottom - hreg.rect.top) * 0.5f;
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xE11D48u, 0.88f * ha));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDynamic.Get());
                } else {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDanger.Get());
                }
            }
            ID2D1Brush* x_br = hovered ? m_brText.Get() : m_brMuted.Get();
            if (!owner_active && m_brDynamic) {
                const float x_alpha = hovered ? 1.0f : (owner_hov ? (0.45f + 0.55f * ha) : 0.42f);
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.text : m_theme.muted, x_alpha));
                x_br = m_brDynamic.Get();
            }
            DrawGlyph(HitKind::TabClose, hreg.rect, x_br);
        } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                   hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            const auto& tab = state.tabs->Tabs()[hreg.index];
            if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 5.0f * s, 5.0f * s), m_brTabHover.Get());
            DrawGlyph(HitKind::TabMute, hreg.rect, m_brAccent.Get(), tab->is_muted);
        }
    }
    if (state.show_detach_cue && state.is_dragging_tab && m_brDynamic && m_badgeFormat) {
        const float cue_w = 152.0f * s;
        const float cue_h = 22.0f * s;
        const float cx = (state.drag_tab_x >= 0.0f) ? (state.drag_tab_x + 76.0f * s) : (wf * 0.5f);
        const float x1 = std::clamp(cx - cue_w * 0.5f, 8.0f * s, std::max<float>(8.0f * s, wf - cue_w - 8.0f * s));
        const float y1 = std::max<float>(tab_h + 6.0f * s, chrome_h - cue_h - 6.0f * s);
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(D2D1::RectF(x1, y1, x1 + cue_w, y1 + cue_h), 11.0f * s, 11.0f * s);
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.base_bg, 0.95f));
        m_rt->FillRoundedRectangle(crr, m_brDynamic.Get());
        m_rt->DrawRoundedRectangle(crr, m_brAccent.Get(), 1.2f);
        m_rt->DrawTextW(L"Detach to new window", 20, m_badgeFormat.Get(), crr.rect, m_brAccent.Get());
    }
}

void ChromeRenderer::DrawLeftSidebar(const ChromeRenderState& state, int left_w, int rail_top_y, int rail_h) {
    const float s = m_metrics.scale;
    if (left_w <= 0) return;
    const float lwf = static_cast<float>(left_w);
    const float lhf = static_cast<float>(rail_h);
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.rail_bg));
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, lwf, lhf), m_brDynamic.Get());
        m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.88f));
        m_rt->DrawLine({SnapHalfPx(lwf - 1.0f), 0.0f}, {SnapHalfPx(lwf - 1.0f), lhf}, m_brDynamic.Get(), 1.0f);
    } else {
        m_rt->DrawLine({SnapHalfPx(lwf - 1.0f), 0.0f}, {SnapHalfPx(lwf - 1.0f), lhf}, m_brPillBorder.Get(), 1.0f);
    }

    const bool compact_rail = state.sidebar_collapsed || (lwf < 140.0f * s);
    if (!compact_rail && m_badgeFormat) {
        m_rt->DrawTextW(L"TABS", 4, m_badgeFormat.Get(),
                        D2D1::RectF(12.0f * s, 10.0f * s, lwf - 40.0f * s, 34.0f * s), m_brMuted.Get());
    }
    if (!compact_rail) {
        const float vfr = ResolveChromeCornerRadius(state.chrome_corner_style, 13.0f, 26.0f * s, s);
        const D2D1_ROUNDED_RECT fr = D2D1::RoundedRect(
            D2D1::RectF(8.0f * s, 42.0f * s, lwf - 8.0f * s, 68.0f * s), vfr, vfr);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.filter_bg));
            m_rt->FillRoundedRectangle(fr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(state.vert_filter_focused ? m_accentRgb : m_theme.border,
                                               state.vert_filter_focused ? 0.90f : 0.85f));
            m_rt->DrawRoundedRectangle(fr, m_brDynamic.Get(), 1.0f);
        } else {
            m_rt->DrawRoundedRectangle(fr, state.vert_filter_focused ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
        }
        if (state.vert_tab_filter.empty() && !state.vert_filter_focused && m_textFormat) {
            m_rt->DrawTextW(L"Filter tabs...", 14, m_textFormat.Get(),
                            D2D1::RectF(14.0f * s, 42.0f * s, lwf - 14.0f * s, 68.0f * s), m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    if (!m_closingTabs.empty() && m_brDynamic) {
        for (const auto& g : m_closingTabs) {
            if (!g.is_vertical) continue;
            const float sc_h = ComputeTabCloseShrinkScale(g.progress);
            const float lt = g.rect.top - static_cast<float>(rail_top_y);
            const float gh = (g.rect.bottom - g.rect.top) * sc_h;
            if (gh <= 1.5f) continue;
            const float ga = std::clamp(1.0f - g.progress, 0.0f, 1.0f);
            const float gr = ResolveChromeCornerRadius(state.chrome_corner_style, 8.0f, std::max<float>(4.0f, gh), s);
            const D2D1_ROUNDED_RECT grr = D2D1::RoundedRect(D2D1::RectF(g.rect.left, lt, g.rect.right, lt + gh), gr, gr);
            m_brDynamic->SetColor(D2D1::ColorF(g.is_private ? 0xA855F7u : m_theme.hover_bg, (g.is_private ? 0.35f : 0.72f) * ga));
            m_rt->FillRoundedRectangle(grr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.55f * ga));
            m_rt->DrawRoundedRectangle(grr, m_brDynamic.Get(), 1.0f);
        }
    }
    const int active_idx = state.tabs ? state.tabs->ActiveIndex() : -1;
    for (const auto& hreg : m_hits) {
        if (hreg.kind != HitKind::SidebarCollapse && hreg.kind != HitKind::Tab &&
            hreg.kind != HitKind::NewTab) continue;
        D2D1_RECT_F local = hreg.rect;
        local.top -= static_cast<float>(rail_top_y);
        local.bottom -= static_cast<float>(rail_top_y);
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::SidebarCollapse) {
            const float ha = hovered ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(local, 7.0f * s, 7.0f * s);
            if (hovered && m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.94f * ha));
                m_rt->FillRoundedRectangle(rr, m_brDynamic.Get());
            } else if (hovered) {
                m_rt->FillRoundedRectangle(rr, m_brTabActive.Get());
            }
            m_rt->DrawRoundedRectangle(rr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (m_badgeFormat) {
                const wchar_t* sym = state.sidebar_collapsed ? L"\u00BB" : L"\u00AB";
                m_rt->DrawTextW(sym, 1, m_badgeFormat.Get(), local, hovered ? m_brAccent.Get() : m_brMuted.Get());
            }
        } else if (hreg.kind == HitKind::NewTab) {
            const float ha = hovered ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
            const float nr_rad = ResolveChromeCornerRadius(state.chrome_corner_style, 8.0f, local.bottom - local.top, s);
            const D2D1_ROUNDED_RECT nr = D2D1::RoundedRect(local, nr_rad, nr_rad);
            if (hovered && m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.94f * ha));
                m_rt->FillRoundedRectangle(nr, m_brDynamic.Get());
            } else {
                m_rt->FillRoundedRectangle(nr, hovered ? m_brTabActive.Get() : m_brNav.Get());
            }
            m_rt->DrawRoundedRectangle(nr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (compact_rail) {
                DrawGlyph(HitKind::NewTab, local, hovered ? m_brAccent.Get() : m_brText.Get());
            } else if (m_badgeFormat) {
                m_rt->DrawTextW(L"+  New Tab", 10, m_badgeFormat.Get(), local, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::Tab && state.tabs && hreg.index >= 0 &&
                   hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            const auto& tab = state.tabs->Tabs()[hreg.index];
            const bool active = (hreg.index == active_idx);
            const bool tab_hov = hovered ||
                ((state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                 state.hover.index == hreg.index);
            const float vr_rad = ResolveChromeCornerRadius(state.chrome_corner_style, 8.0f, local.bottom - local.top, s);
            const D2D1_ROUNDED_RECT vr = D2D1::RoundedRect(local, vr_rad, vr_rad);
            if (active) {
                const bool v_drag = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg));
                    m_rt->FillRoundedRectangle(vr, m_brDynamic.Get());
                    const uint32_t vbd = v_drag ? m_accentRgb : (tab->is_private ? 0xA855F7u : m_theme.border);
                    m_brDynamic->SetColor(D2D1::ColorF(vbd, v_drag ? 0.92f : 0.80f));
                    m_rt->DrawRoundedRectangle(vr, m_brDynamic.Get(), v_drag ? 1.4f : 1.0f);
                } else {
                    m_rt->FillRoundedRectangle(vr, m_brTabActive.Get());
                }
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(local.left + 1.5f * s, local.top + 8.0f * s, local.left + 3.5f * s, local.bottom - 8.0f * s), 1.0f * s, 1.0f * s),
                    tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
            } else if (tab_hov && m_brDynamic) {
                const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.92f * ha));
                m_rt->FillRoundedRectangle(vr, m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.55f * ha));
                m_rt->DrawRoundedRectangle(vr, m_brDynamic.Get(), 1.0f);
            }
            const float isz = 16.0f * s;
            const bool is_grid_tile = (local.right - local.left) < 76.0f * s;
            const float ix = (compact_rail || is_grid_tile) ? ((local.left + local.right - isz) * 0.5f) : (local.left + 10.0f * s);
            const float iy = (local.top + local.bottom - isz) * 0.5f;
            if (tab->is_loading && m_reloadArc) {
                D2D1_MATRIX_3X2_F prev_xf{};
                m_rt->GetTransform(&prev_xf);
                m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s * 1.18f, s * 1.18f) *
                                    D2D1::Matrix3x2F::Rotation(state.load_spin_deg) *
                                    D2D1::Matrix3x2F::Translation(ix + isz * 0.5f, iy + isz * 0.5f)) * prev_xf);
                m_rt->DrawGeometry(m_reloadArc.Get(), tab->is_private ? m_brPrivate.Get() : m_brAccent.Get(), 1.55f, m_roundStroke.Get());
                m_rt->SetTransform(prev_xf);
            } else if (ID2D1Bitmap* bmp = GetOrUploadFavicon(tab->id, tab->favicon)) {
                m_rt->DrawBitmap(bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz));
            } else if (tab->is_native_start && m_sparkleGeom) {
                D2D1_MATRIX_3X2_F prev_xf{};
                m_rt->GetTransform(&prev_xf);
                m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ix + isz * 0.5f, iy + isz * 0.5f)) * prev_xf);
                m_rt->DrawGeometry(m_sparkleGeom.Get(), tab->is_private ? m_brPrivate.Get() : m_brAccent.Get(), 1.3f, m_roundStroke.Get());
                m_rt->SetTransform(prev_xf);
            } else if (m_badgeFormat) {
                wchar_t ch = tab->title.empty() ? L'N' : tab->title[0];
                m_rt->DrawTextW(&ch, 1, m_badgeFormat.Get(), D2D1::RectF(ix, iy, ix + isz, iy + isz),
                                tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
            }
            if (compact_rail && (tab->is_playing_audio || tab->is_muted)) {
                m_rt->FillEllipse(D2D1::Ellipse({local.right - 7.0f * s, local.bottom - 7.0f * s}, 3.2f * s, 3.2f * s),
                                  tab->is_muted ? m_brMuted.Get() : m_brAccent.Get());
            }
            if (!compact_rail && !is_grid_tile && m_textFormat) {
                const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 48.0f * s : 26.0f * s;
                m_scratchLabel.clear();
                if (tab->is_private) m_scratchLabel.append(L"[P] ");
                if (tab->is_suspended) m_scratchLabel.append(L"[zZ] ");
                m_scratchLabel.append(tab->title.empty() ? L"New Tab" : tab->title);
                const float vt_l = ix + isz + 8.0f * s;
                const float vt_r = local.right - right_pad;
                IDWriteTextFormat* vfmt = (active && m_tabActiveFormat) ? m_tabActiveFormat.Get() : m_textFormat.Get();
                if (IDWriteTextLayout* vtl = GetOrCreateTextLayout(m_scratchLabel, vfmt, std::max<float>(4.0f, vt_r - vt_l), std::max<float>(4.0f, local.bottom - local.top))) {
                    m_rt->DrawTextLayout({vt_l, local.top}, vtl, (active || tab_hov) ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(m_scratchLabel.c_str(), static_cast<UINT32>(m_scratchLabel.size()), vfmt,
                                    D2D1::RectF(vt_l, local.top, vt_r, local.bottom),
                                    (active || tab_hov) ? m_brText.Get() : m_brMuted.Get());
                }
}
        }
    }
    if (!compact_rail) {
        for (const auto& hreg : m_hits) {
            if (hreg.kind != HitKind::TabClose && hreg.kind != HitKind::TabMute) continue;
            D2D1_RECT_F local = hreg.rect;
            local.top -= static_cast<float>(rail_top_y);
            local.bottom -= static_cast<float>(rail_top_y);
            const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);
            if (hreg.kind == HitKind::TabClose) {
                const bool v_owner_active = (hreg.index == active_idx);
                const bool v_owner_hov = hovered ||
                    ((state.hover.kind == HitKind::Tab || state.hover.kind == HitKind::TabMute) && state.hover.index == hreg.index);
                const float ha = v_owner_hov ? std::clamp(m_hoverAlpha, 0.25f, 1.0f) : 0.0f;
                if (hovered) {
                    const float cr = (local.bottom - local.top) * 0.5f;
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0xE11D48u, 0.88f * ha));
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, cr, cr), m_brDynamic.Get());
                    } else {
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, cr, cr), m_brDanger.Get());
                    }
                }
                ID2D1Brush* vx_br = hovered ? m_brText.Get() : m_brMuted.Get();
                if (!v_owner_active && m_brDynamic) {
                    const float vx_alpha = hovered ? 1.0f : (v_owner_hov ? (0.45f + 0.55f * ha) : 0.42f);
                    m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.text : m_theme.muted, vx_alpha));
                    vx_br = m_brDynamic.Get();
                }
                DrawGlyph(HitKind::TabClose, local, vx_br);
            } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                       hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
                const auto& tab = state.tabs->Tabs()[hreg.index];
                if (hovered) {
                    const float ha = std::clamp(m_hoverAlpha, 0.25f, 1.0f);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(m_theme.hover_bg, 0.94f * ha));
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, 5.0f * s, 5.0f * s), m_brDynamic.Get());
                    } else {
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, 5.0f * s, 5.0f * s), m_brTabHover.Get());
                    }
                }
                DrawGlyph(HitKind::TabMute, local, m_brAccent.Get(), tab->is_muted);
            }
        }
    }
}

} // namespace browsebai
