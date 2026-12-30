#include "chrome_renderer.hpp"
#include "win_msg_util.hpp"
#include <cwchar>
#include "d2d_shared.hpp"
#include <wincodec.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace browsebai {

ChromeLayoutMetrics ChromeLayoutMetrics::ForDpi(UINT dpi) {
    ChromeLayoutMetrics m;
    const float s = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
    m.scale = std::clamp(s, 1.0f, 3.0f);
    m.tab_bar_h = ScalePx(34, m.scale);
    m.nav_bar_h = ScalePx(38, m.scale);
    m.chrome_h = m.tab_bar_h + m.nav_bar_h;
    m.bookmarks_bar_h = ScalePx(28, m.scale);
    m.update_bar_h = ScalePx(32, m.scale);
    m.perm_bar_h = ScalePx(36, m.scale);
    m.prompt_bar_h = ScalePx(36, m.scale);
    m.win_btn_w = ScalePx(46, m.scale);
    m.tab_max_w = ScalePx(220, m.scale);
    m.tab_min_w = ScalePx(104, m.scale);
    m.pinned_tab_w = ScalePx(40, m.scale);
    m.url_left = ScalePx(148, m.scale);
    m.url_right_pad = ScalePx(188, m.scale);
    return m;
}

ChromeRenderer::~ChromeRenderer() {
    ReleaseResources();
}

void ChromeRenderer::Initialize(HWND hwnd, UINT dpi) {
    m_hwnd = hwnd;
    m_metrics = ChromeLayoutMetrics::ForDpi(dpi);
    m_d2dFactory = GetSharedD2DFactory();
    m_dwrite = GetSharedDWriteFactory();
    RecreateTextFormats();
    BuildCachedGeometries();
}

void ChromeRenderer::SetAccentRgb(uint32_t rgb) {
    m_accentRgb = rgb;
    if (m_brAccent) {
        m_brAccent->SetColor(D2D1::ColorF(rgb));
    }
    m_brStartGlow.Reset();
}

void ChromeRenderer::RecreateFadeBrushes() {
    if (!m_rt) return;
    auto make_fade_brush = [&](uint32_t bg_rgb, ComPtr<ID2D1LinearGradientBrush>& out_br) {
        out_br.Reset();
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, D2D1::ColorF(bg_rgb, 0.0f)},
            {1.0f, D2D1::ColorF(bg_rgb, 0.96f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, coll.GetAddressOf())) && coll) {
            m_rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({0.0f, 0.0f}, {14.0f, 0.0f}),
                coll.Get(), out_br.GetAddressOf());
        }
    };
    make_fade_brush(m_theme.bar_bg, m_brFadeActive);
    make_fade_brush(m_theme.hover_bg, m_brFadeHover);
    make_fade_brush(m_theme.base_bg, m_brFadeIdle);
}

void ChromeRenderer::SetChromeTheme(std::string_view theme_id) {
    m_chromeThemeId = NormalizeChromeTheme(theme_id);
    m_theme = GetChromeThemeTokens(m_chromeThemeId);
    if (m_brNav) m_brNav->SetColor(D2D1::ColorF(m_theme.bar_bg));
    if (m_brTabActive) m_brTabActive->SetColor(D2D1::ColorF(m_theme.pill_bg));
    if (m_brTabHover) m_brTabHover->SetColor(D2D1::ColorF(m_theme.hover_bg));
    if (m_brPill) m_brPill->SetColor(D2D1::ColorF(m_theme.pill_bg));
    if (m_brPillBorder) m_brPillBorder->SetColor(D2D1::ColorF(m_theme.border));
    if (m_brText) m_brText->SetColor(D2D1::ColorF(m_theme.text));
    if (m_brMuted) m_brMuted->SetColor(D2D1::ColorF(m_theme.muted));
    const bool is_slate = (m_chromeThemeId == "slate");
    if (m_brPromptBg) m_brPromptBg->SetColor(D2D1::ColorF(is_slate ? 0x122536u : 0x0B1520u));
    if (m_brUpdateBg) m_brUpdateBg->SetColor(D2D1::ColorF(is_slate ? 0x0D2B22u : 0x081B16u));
    RecreateFadeBrushes();
    m_brStartGlow.Reset();
    m_fullRepaintFrames = 2;
}

void ChromeRenderer::SetDpi(UINT dpi) {
    m_metrics = ChromeLayoutMetrics::ForDpi(dpi);
    m_qlAnimPos.clear();
    m_textLayoutCache.clear();
    m_textLayoutLru.clear();
    m_cachedUrlLayoutPtr = nullptr;
    m_brStartGlow.Reset();
    m_hitsDirty = true;
    m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
    RecreateTextFormats();
    m_topStrip.Release();
    m_startStrip.Release();
    m_leftStrip.Release();
}

void ChromeRenderer::EnsureBrandFormat() {
    if (m_brandFormat || !m_dwrite) return;
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               44.0f * m_metrics.scale, L"en-us", m_brandFormat.GetAddressOf());
    if (m_brandFormat) {
        m_brandFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_brandFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_brandFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
}

void ChromeRenderer::RecreateTextFormats() {
    m_ellipsisSign.Reset();
    m_textFormat.Reset();
    m_tabActiveFormat.Reset();
    m_badgeFormat.Reset();
    m_brandFormat.Reset();
    m_subFormat.Reset();
    m_cachedBrandTextW = 0.0f;
    m_cachedStartDateWidth = 0.0f;
    m_cachedGreetHour = -1;
    m_cachedGreetWidth = 0.0f;
    m_cachedRecentLblW = 0.0f;
    m_pillTextFormat.Reset();
    if (!m_dwrite) return;

    m_uiFontFamily = L"Segoe UI";
    ComPtr<IDWriteFontCollection> sys_fonts;
    if (SUCCEEDED(m_dwrite->GetSystemFontCollection(&sys_fonts)) && sys_fonts) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(sys_fonts->FindFamilyName(L"Segoe UI Variable Text", &idx, &exists)) && exists) {
            m_uiFontFamily = L"Segoe UI Variable Text";
        }
    }

    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.5f * m_metrics.scale, L"en-us", m_textFormat.GetAddressOf());
    if (m_textFormat) {
        m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_dwrite->CreateEllipsisTrimmingSign(m_textFormat.Get(), m_ellipsisSign.GetAddressOf());
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        m_textFormat->SetTrimming(&trim, m_ellipsisSign.Get());
    }
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.5f * m_metrics.scale, L"en-us", m_tabActiveFormat.GetAddressOf());
    if (m_tabActiveFormat) {
        m_tabActiveFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_tabActiveFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        m_tabActiveFormat->SetTrimming(&trim, m_ellipsisSign.Get());
    }
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.0f * m_metrics.scale, L"en-us", m_badgeFormat.GetAddressOf());
    if (m_badgeFormat) {
        m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_badgeFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.5f * m_metrics.scale, L"en-us", m_subFormat.GetAddressOf());
    if (m_subFormat) {
        m_subFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_subFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        m_subFormat->SetTrimming(&trim, m_ellipsisSign.Get());
    }
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.5f * m_metrics.scale, L"en-us", m_pillTextFormat.GetAddressOf());
    if (m_pillTextFormat) {
        m_pillTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_pillTextFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_pillTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        m_pillTextFormat->SetTrimming(&trim, m_ellipsisSign.Get());
    }
}

void ChromeRenderer::BuildCachedGeometries() {
    m_speakerCone.Reset();
    m_speakerArc1.Reset();
    m_speakerArc2.Reset();
    if (!m_d2dFactory) return;

    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_speakerCone)) && m_speakerCone) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_speakerCone->Open(&sink)) && sink) {
            sink->BeginFigure({-6.5f, -2.2f}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({-3.6f, -2.2f});
            sink->AddLine({0.2f, -5.4f});
            sink->AddLine({0.2f, 5.4f});
            sink->AddLine({-3.6f, 2.2f});
            sink->AddLine({-6.5f, 2.2f});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    auto make_arc = [&](ComPtr<ID2D1PathGeometry>& out, float rx, float ry, float top_x, float top_y, float bot_y) {
        if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&out)) && out) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(out->Open(&sink)) && sink) {
                sink->BeginFigure({top_x, top_y}, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(
                    {top_x, bot_y}, D2D1::SizeF(rx, ry), 0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
            }
        }
    };
    make_arc(m_speakerArc1, 3.0f, 3.2f, 2.4f, -2.7f, 2.7f);
    make_arc(m_speakerArc2, 5.2f, 5.4f, 4.4f, -4.7f, 4.7f);

    // Smooth round stroke style for all vector chrome glyphs
    m_roundStroke.Reset();
    D2D1_STROKE_STYLE_PROPERTIES sprops = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    m_d2dFactory->CreateStrokeStyle(sprops, nullptr, 0, m_roundStroke.GetAddressOf());

    // Cached 270-degree circular reload arc centered at (0,0)
    m_reloadArc.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_reloadArc)) && m_reloadArc) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_reloadArc->Open(&sink)) && sink) {
            sink->BeginFigure({5.0f, -2.0f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(
                {2.0f, -5.0f}, D2D1::SizeF(5.4f, 5.4f), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
        }
    }

    // Cached crisp notched bookmark ribbon centered at (0,0)
    m_bookmarkGeom.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_bookmarkGeom)) && m_bookmarkGeom) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_bookmarkGeom->Open(&sink)) && sink) {
            sink->BeginFigure({-4.2f, -5.6f}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({4.2f, -5.6f});
            sink->AddLine({4.2f, 5.8f});
            sink->AddLine({0.0f, 3.0f});
            sink->AddLine({-4.2f, 5.8f});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    // Cached BrowseBai Shield silhouette centered at (0,0)
    m_shieldGeom.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_shieldGeom)) && m_shieldGeom) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_shieldGeom->Open(&sink)) && sink) {
            sink->BeginFigure({0.0f, -6.0f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine({5.0f, -3.9f});
            sink->AddLine({5.0f, 0.2f});
            sink->AddBezier(D2D1::BezierSegment({5.0f, 3.5f}, {2.6f, 5.3f}, {0.0f, 6.2f}));
            sink->AddBezier(D2D1::BezierSegment({-2.6f, 5.3f}, {-5.0f, 3.5f}, {-5.0f, 0.2f}));
            sink->AddLine({-5.0f, -3.9f});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    // Cached single-path puzzle piece outline for Extensions centered at (0,0)
    m_puzzleGeom.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_puzzleGeom)) && m_puzzleGeom) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_puzzleGeom->Open(&sink)) && sink) {
            sink->BeginFigure({-5.0f, -3.2f}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine({-2.2f, -3.2f});
            sink->AddArc(D2D1::ArcSegment({1.0f, -3.2f}, D2D1::SizeF(1.75f, 1.75f), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->AddLine({3.4f, -3.2f});
            sink->AddLine({3.4f, -0.4f});
            sink->AddArc(D2D1::ArcSegment({3.4f, 2.8f}, D2D1::SizeF(1.75f, 1.75f), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->AddLine({3.4f, 5.4f});
            sink->AddLine({-5.0f, 5.4f});
            sink->AddLine({-5.0f, 2.5f});
            sink->AddArc(D2D1::ArcSegment({-5.0f, -0.3f}, D2D1::SizeF(1.45f, 1.45f), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    // Cached 4-point sparkle icon for New Tab centered at (0,0)
    m_sparkleGeom.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_sparkleGeom)) && m_sparkleGeom) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_sparkleGeom->Open(&sink)) && sink) {
            constexpr float sr = 5.2f;
            constexpr float sm = 1.6f;
            sink->BeginFigure({0.0f, -sr}, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine({sm, -sm});
            sink->AddLine({sr, 0.0f});
            sink->AddLine({sm, sm});
            sink->AddLine({0.0f, sr});
            sink->AddLine({-sm, sm});
            sink->AddLine({-sr, 0.0f});
            sink->AddLine({-sm, -sm});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }
}

bool ChromeRenderer::EnsureActiveTabGeometry(float w, float h, float rad, float flare) {
    if (!m_d2dFactory || w <= 2.0f || h <= 2.0f) return false;
    const int kw = static_cast<int>(std::lround(w * 4.0f));
    const int kh = static_cast<int>(std::lround(h * 4.0f));
    const int krad = static_cast<int>(std::lround(rad * 4.0f));
    const int kfl = static_cast<int>(std::lround(flare * 4.0f));
    if (m_activeTabFillGeo && m_activeTabRimGeo &&
        kw == m_activeTabKeyW && kh == m_activeTabKeyH &&
        krad == m_activeTabKeyRad && kfl == m_activeTabKeyFlare) {
        return true;
    }

    m_activeTabFillGeo.Reset();
    m_activeTabRimGeo.Reset();
    m_activeTabKeyW = kw;
    m_activeTabKeyH = kh;
    m_activeTabKeyRad = krad;
    m_activeTabKeyFlare = kfl;

    const float qw = static_cast<float>(kw) * 0.25f;
    const float qh = static_cast<float>(kh) * 0.25f;
    const float qrad = static_cast<float>(krad) * 0.25f;
    const float qfl = static_cast<float>(kfl) * 0.25f;

    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_activeTabFillGeo)) && m_activeTabFillGeo) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_activeTabFillGeo->Open(&sink)) && sink) {
            sink->BeginFigure({-qfl, qh}, D2D1_FIGURE_BEGIN_FILLED);
            if (qfl > 0.5f) {
                sink->AddArc(D2D1::ArcSegment({0.0f, qh - qfl}, {qfl, qfl}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            }
            sink->AddLine({0.0f, qrad});
            sink->AddArc(D2D1::ArcSegment({qrad, 0.0f}, {qrad, qrad}, 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine({qw - qrad, 0.0f});
            sink->AddArc(D2D1::ArcSegment({qw, qrad}, {qrad, qrad}, 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine({qw, qh - qfl});
            if (qfl > 0.5f) {
                sink->AddArc(D2D1::ArcSegment({qw + qfl, qh}, {qfl, qfl}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    // Open rim stroke along the top edge, rounded shoulders, and concave base flares (zero bottom seam)
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_activeTabRimGeo)) && m_activeTabRimGeo) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_activeTabRimGeo->Open(&sink)) && sink) {
            const float rim_b = std::max<float>(qrad + 1.0f, qh - 0.5f);
            sink->BeginFigure({-qfl, rim_b}, D2D1_FIGURE_BEGIN_HOLLOW);
            if (qfl > 0.5f) {
                sink->AddArc(D2D1::ArcSegment({0.5f, rim_b - qfl}, {qfl, qfl}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            }
            sink->AddLine({0.5f, qrad + 0.5f});
            sink->AddArc(D2D1::ArcSegment({qrad + 0.5f, 0.5f}, {qrad, qrad}, 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine({qw - qrad - 0.5f, 0.5f});
            sink->AddArc(D2D1::ArcSegment({qw - 0.5f, qrad + 0.5f}, {qrad, qrad}, 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine({qw - 0.5f, rim_b - qfl});
            if (qfl > 0.5f) {
                sink->AddArc(D2D1::ArcSegment({qw + qfl, rim_b}, {qfl, qfl}, 0.0f,
                                              D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
        }
    }
    return m_activeTabFillGeo != nullptr;
}

void ChromeRenderer::PruneTab(int tab_id) {
    m_faviconCache.erase(tab_id);
    m_tabAnimX.erase(tab_id);
    m_tabAnimY.erase(tab_id);
    m_hitsDirty = true;
}

void ChromeRenderer::PruneExtensionIcon(const std::wstring& ext_id) {
    m_extIconCache.erase(ext_id);
    m_hitsDirty = true;
}

void ChromeRenderer::ReleaseOffscreenStrips() {
    m_topStrip.Release();
    m_startStrip.Release();
    m_leftStrip.Release();
}

void ChromeRenderer::TrimCaches() {
    m_textLayoutCache.clear();
    m_textLayoutLru.clear();
    m_cachedUrlLayoutPtr = nullptr;
    m_qlAnimPos.clear();
    m_startSnowParticles.clear();
    m_startSnowParticles.shrink_to_fit();
    if (m_faviconCache.size() > 128) m_faviconCache.clear();
    if (m_extIconCache.size() > 64) m_extIconCache.clear();
    if (m_qlIconCache.size() > 64) m_qlIconCache.clear();
}

void ChromeRenderer::ReleaseResources() {
    m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
    m_faviconCache.clear();
    m_textLayoutCache.clear();
    m_textLayoutLru.clear();
    m_cachedUrlLayoutPtr = nullptr;
    m_extIconCache.clear();
    m_qlIconCache.clear();
    m_qlAnimPos.clear();
    m_brandLogoBitmap.Reset();
    m_activeTabFillGeo.Reset();
    m_activeTabRimGeo.Reset();
    m_activeTabKeyFlare = -1;
    m_startWallpaperBitmap.Reset();
    m_wallpaperAttempted = false;
    m_brandLogoAttempted = false;
    m_brNav.Reset();
    m_brTabActive.Reset();
    m_brTabHover.Reset();
    m_brPill.Reset();
    m_brPillBorder.Reset();
    m_brAccent.Reset();
    m_brPrivate.Reset();
    m_brText.Reset();
    m_brMuted.Reset();
    m_brDanger.Reset();
    m_brWarn.Reset();
    m_brOk.Reset();
    m_brPromptBg.Reset();
    m_brUpdateBg.Reset();
    m_brDynamic.Reset();
    m_brStartGlow.Reset();
    m_brFadeActive.Reset();
    m_brFadeHover.Reset();
    m_brFadeIdle.Reset();
    if (m_d2dContext) m_d2dContext->SetTarget(nullptr);
    m_swapTargetBitmap.Reset();
    m_d2dContext.Reset();
    if (m_dcompVisual) m_dcompVisual->SetContent(nullptr);
    if (m_dcompTarget) m_dcompTarget->SetRoot(nullptr);
    m_dcompVisual.Reset();
    m_dcompTarget.Reset();
    m_swapChain.Reset();
    m_swapW = 0;
    m_swapH = 0;
    m_swapHasPresented = false;
    m_rt.Reset();
    m_hwndTarget.Reset();
    m_dcTarget.Reset();
    m_topStrip.Release();
    m_startStrip.Release();
    m_leftStrip.Release();
}

bool ChromeRenderer::BindSwapChainTargetBitmap() {
    if (!m_d2dContext || !m_swapChain) return false;
    m_d2dContext->SetTarget(nullptr);
    m_swapTargetBitmap.Reset();
    ComPtr<IDXGISurface> backbuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backbuf))) || !backbuf) return false;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    if (FAILED(m_d2dContext->CreateBitmapFromDxgiSurface(backbuf.Get(), &bp, m_swapTargetBitmap.GetAddressOf())) || !m_swapTargetBitmap) {
        return false;
    }
    m_d2dContext->SetTarget(m_swapTargetBitmap.Get());
    m_d2dContext->SetDpi(96.0f, 96.0f);
    return true;
}

bool ChromeRenderer::EnsureRenderTarget(int w, int h) {
    if (m_rt) {
        if (m_d2dContext && m_swapChain && w > 0 && h > 0) {
            const UINT uw = static_cast<UINT>(w);
            const UINT uh = static_cast<UINT>(h);
            if (m_swapW != uw || m_swapH != uh) {
                m_d2dContext->SetTarget(nullptr);
                m_swapTargetBitmap.Reset();
                if (FAILED(m_swapChain->ResizeBuffers(2, uw, uh, DXGI_FORMAT_B8G8R8A8_UNORM, 0)) ||
                    !BindSwapChainTargetBitmap()) {
                    ReleaseResources();
                    ResetSharedGpuDevices();
                } else {
                    m_swapW = uw;
                    m_swapH = uh;
                    m_swapHasPresented = false;
                    m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
                    return true;
                }
            } else {
                return true;
            }
        } else if (m_hwndTarget && w > 0 && h > 0) {
            const D2D1_SIZE_U cur = m_hwndTarget->GetPixelSize();
            if (cur.width != static_cast<UINT32>(w) || cur.height != static_cast<UINT32>(h)) {
                if (FAILED(m_hwndTarget->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h))))) {
                    ReleaseResources();
                } else {
                    m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
                    return true;
                }
            } else {
                return true;
            }
        } else {
            return true;
        }
    }
    if (!m_d2dFactory) return false;

    // Tier 1 GPU path: D3D11 + DXGI Flip Model + DirectComposition (topmost=FALSE sits cleanly behind EDIT & WebView2)
    if (m_hwnd && w > 0 && h > 0) {
        IDXGIDevice* dxgi_dev = GetSharedDxgiDevice();
        ID2D1Device* d2d_dev = GetSharedD2DDevice();
        IDCompositionDevice* dcomp_dev = GetSharedDCompDevice();
        if (dxgi_dev && d2d_dev && dcomp_dev) {
            ComPtr<IDXGIAdapter> adapter;
            ComPtr<IDXGIFactory2> dxgi_factory;
            if (SUCCEEDED(dxgi_dev->GetAdapter(&adapter)) && adapter &&
                SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&dxgi_factory))) && dxgi_factory) {
                DXGI_SWAP_CHAIN_DESC1 scd{};
                scd.Width = static_cast<UINT>(w);
                scd.Height = static_cast<UINT>(h);
                scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                scd.SampleDesc.Count = 1;
                scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                scd.BufferCount = 2;
                scd.Scaling = DXGI_SCALING_STRETCH;
                scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
                scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

                ComPtr<IDXGISwapChain1> sc;
                ComPtr<ID2D1DeviceContext> dc;
                ComPtr<IDCompositionTarget> target;
                ComPtr<IDCompositionVisual> visual;
                if (SUCCEEDED(dxgi_factory->CreateSwapChainForComposition(dxgi_dev, &scd, nullptr, sc.GetAddressOf())) && sc &&
                    SUCCEEDED(d2d_dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, dc.GetAddressOf())) && dc &&
                    SUCCEEDED(dcomp_dev->CreateTargetForHwnd(m_hwnd, FALSE, target.GetAddressOf())) && target &&
                    SUCCEEDED(dcomp_dev->CreateVisual(visual.GetAddressOf())) && visual &&
                    SUCCEEDED(visual->SetContent(sc.Get())) &&
                    SUCCEEDED(target->SetRoot(visual.Get())) &&
                    SUCCEEDED(dcomp_dev->Commit())) {
                    m_swapChain = std::move(sc);
                    m_d2dContext = std::move(dc);
                    m_dcompTarget = std::move(target);
                    m_dcompVisual = std::move(visual);
                    m_swapW = static_cast<UINT>(w);
                    m_swapH = static_cast<UINT>(h);
                    m_swapHasPresented = false;
                    if (BindSwapChainTargetBitmap()) {
                        m_rt = m_d2dContext;
                        m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
                    } else {
                        ReleaseResources();
                    }
                }
            }
        }
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    // Tier 2 GPU fallback: ID2D1HwndRenderTarget
    if (!m_rt && m_hwnd && w > 0 && h > 0) {
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
            m_hwnd,
            D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
            D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS | D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (SUCCEEDED(m_d2dFactory->CreateHwndRenderTarget(props, hwnd_props, m_hwndTarget.GetAddressOf())) && m_hwndTarget) {
            m_rt = m_hwndTarget;
            m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
        }
    }

    // Tier 3 GDI fallback: ID2D1DCRenderTarget
    if (!m_rt) {
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) || !m_dcTarget) {
            return false;
        }
        m_rt = m_dcTarget;
    }

    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.bar_bg), m_brNav.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.pill_bg), m_brTabActive.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.hover_bg), m_brTabHover.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.pill_bg), m_brPill.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.border), m_brPillBorder.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_accentRgb), m_brAccent.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xA855F7), m_brPrivate.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.text), m_brText.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_theme.muted), m_brMuted.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), m_brDanger.GetAddressOf());
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xF59E0B), m_brWarn.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
    const bool is_slate_init = (m_chromeThemeId == "slate");
    m_rt->CreateSolidColorBrush(D2D1::ColorF(is_slate_init ? 0x122536u : 0x0B1520u), m_brPromptBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(is_slate_init ? 0x0D2B22u : 0x081B16u), m_brUpdateBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x818CF8), m_brDynamic.GetAddressOf());
    RecreateFadeBrushes();
    return true;
}

int ChromeRenderer::TopChromeTotalHeight(bool is_fullscreen, bool show_bm, bool has_update,
                                         bool has_perm, bool has_prompt,
                                         bool vertical_tabs, bool compact_mode) const {
    if (is_fullscreen) return 0;
    int h = vertical_tabs
        ? ScalePx(compact_mode ? 36 : 40, m_metrics.scale)
        : (compact_mode ? (ScalePx(30, m_metrics.scale) + ScalePx(34, m_metrics.scale)) : m_metrics.chrome_h);
    if (show_bm) h += ScalePx(compact_mode ? 24 : 28, m_metrics.scale);
    if (has_update) h += m_metrics.update_bar_h;
    if (has_perm) h += m_metrics.perm_bar_h;
    if (has_prompt) h += m_metrics.prompt_bar_h;
    return h;
}

ChromeLayoutResult ChromeRenderer::ComputeLayout(const ChromeRenderState& state, int edit_h_px) const {
    ChromeLayoutInput in;
    in.width = state.width;
    in.height = state.height;
    in.scale = m_metrics.scale;
    in.is_fullscreen = state.is_fullscreen;
    in.vertical_tabs_enabled = state.vertical_tabs_enabled;
    in.sidebar_collapsed = state.sidebar_collapsed;
    in.compact_mode = state.compact_mode;
    in.sidebar_width_px = EffectiveLeftChromeWidth(state);
    in.show_bookmarks_bar = state.show_bookmarks_bar;
    in.has_update_banner = state.has_update_banner;
    in.has_perm_banner = state.has_perm_banner;
    in.has_prompt_bar = state.has_prompt_bar;
    in.has_download_bar = false;
    in.show_zoom_pill = state.show_zoom_pill;
    in.show_boost_pill = true;
    in.show_ram_badge = (state.total_ram_mb > 0);
    in.shield_enabled = state.shield_enabled;
    in.pinned_ext_count = state.pinned_extensions ? state.pinned_extensions->size() : 0;
    in.profile_label_len = state.active_profile_name.size();
    in.edit_text_height_px = edit_h_px;
    return ComputeChromeLayout(in);
}

IDWriteTextLayout* ChromeRenderer::GetOrCreateTextLayout(std::wstring_view text, IDWriteTextFormat* fmt, float max_w, float max_h) {
    if (!m_dwrite || !fmt || text.empty() || max_w <= 4.0f || max_h <= 4.0f) return nullptr;
    const int wb = static_cast<int>(std::lround(max_w / 4.0f));
    const int hb = static_cast<int>(std::lround(max_h / 2.0f));
    const uintptr_t fmt_id = reinterpret_cast<uintptr_t>(fmt);
    const TextLayoutKeyView view{text, wb, hb, fmt_id};
    auto it = m_textLayoutCache.find(view);
    if (it != m_textLayoutCache.end()) {
        m_textLayoutLru.splice(m_textLayoutLru.begin(), m_textLayoutLru, it->second.lru_it);
        return it->second.layout.Get();
    }
    if (m_textLayoutCache.size() >= 192 && !m_textLayoutLru.empty()) {
        const TextLayoutKey& oldest = m_textLayoutLru.back();
        auto victim = m_textLayoutCache.find(oldest);
        if (victim != m_textLayoutCache.end()) {
            if (victim->second.layout.Get() == m_cachedUrlLayoutPtr) m_cachedUrlLayoutPtr = nullptr;
            m_textLayoutCache.erase(victim);
        }
        m_textLayoutLru.pop_back();
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(m_dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, max_w, max_h, layout.GetAddressOf())) || !layout) {
        return nullptr;
    }
    IDWriteTextLayout* raw = layout.Get();
    TextLayoutKey key{std::wstring(text), wb, hb, fmt_id};
    m_textLayoutLru.push_front(key);
    m_textLayoutCache.emplace(std::move(key), CachedTextLayout{std::move(layout), m_textLayoutLru.begin()});
    return raw;
}


float ChromeRenderer::MeasureTextWidth(std::wstring_view text, IDWriteTextFormat* fmt, float max_w, float max_h) {
    if (IDWriteTextLayout* tl = GetOrCreateTextLayout(text, fmt, max_w, max_h)) {
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(tl->GetMetrics(&tm))) {
            return tm.widthIncludingTrailingWhitespace;
        }
    }
    return static_cast<float>(text.size()) * 6.8f * m_metrics.scale;
}

void ChromeRenderer::DrawTabFadeMask(const D2D1_RECT_F& fade_rc, bool active, bool hovered) {
    if (!m_rt || fade_rc.right <= fade_rc.left) return;
    ID2D1LinearGradientBrush* br = active ? m_brFadeActive.Get()
                                 : (hovered ? m_brFadeHover.Get() : m_brFadeIdle.Get());
    if (!br) return;
    br->SetStartPoint({fade_rc.left, fade_rc.top});
    br->SetEndPoint({fade_rc.right, fade_rc.top});
    m_rt->FillRectangle(fade_rc, br);
}

ID2D1Bitmap* ChromeRenderer::GetOrUploadFavicon(int tab_id, const TabFavicon& fav) {
    if (!m_rt || fav.width == 0 || fav.height == 0 || fav.bgra.empty()) return nullptr;
    if (ShouldEvictCacheEntry(m_faviconCache.size(), 128, m_faviconCache.contains(tab_id))) {
        m_faviconCache.clear();
    }
    auto& entry = m_faviconCache[tab_id];
    if (entry.bitmap && entry.generation == fav.generation) {
        return entry.bitmap.Get();
    }
    entry.bitmap.Reset();
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (SUCCEEDED(m_rt->CreateBitmap(
            D2D1::SizeU(fav.width, fav.height),
            fav.bgra.data(), fav.width * 4, props, entry.bitmap.GetAddressOf()))) {
        entry.generation = fav.generation;
        return entry.bitmap.Get();
    }
    return nullptr;
}


ID2D1Bitmap* ChromeRenderer::GetOrUploadExtIcon(const PinnedExtBadge& badge) {
    if (!m_rt || badge.id.empty() || badge.icon_w == 0 || badge.icon_h == 0 || badge.icon_bgra.empty()) return nullptr;
    if (ShouldEvictCacheEntry(m_extIconCache.size(), 64, m_extIconCache.contains(badge.id))) {
        m_extIconCache.clear();
    }
    auto& entry = m_extIconCache[badge.id];
    if (entry.bitmap && entry.generation == badge.icon_gen) {
        return entry.bitmap.Get();
    }
    entry.bitmap.Reset();
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (SUCCEEDED(m_rt->CreateBitmap(
            D2D1::SizeU(badge.icon_w, badge.icon_h),
            badge.icon_bgra.data(), badge.icon_w * 4, props, entry.bitmap.GetAddressOf()))) {
        entry.generation = badge.icon_gen;
        return entry.bitmap.Get();
    }
    return nullptr;
}

ID2D1Bitmap* ChromeRenderer::GetOrUploadQuickLinkIcon(const QuickLinkIconBadge& badge) {
    if (!m_rt || badge.host.empty() || badge.icon_w == 0 || badge.icon_h == 0 || badge.icon_bgra.empty()) return nullptr;
    if (ShouldEvictCacheEntry(m_qlIconCache.size(), 64, m_qlIconCache.contains(badge.host))) {
        m_qlIconCache.clear();
    }
    auto& entry = m_qlIconCache[badge.host];
    if (entry.bitmap && entry.generation == badge.icon_gen) {
        return entry.bitmap.Get();
    }
    entry.bitmap.Reset();
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (SUCCEEDED(m_rt->CreateBitmap(
            D2D1::SizeU(badge.icon_w, badge.icon_h),
            badge.icon_bgra.data(), badge.icon_w * 4, props, entry.bitmap.GetAddressOf()))) {
        entry.generation = badge.icon_gen;
        return entry.bitmap.Get();
    }
    return nullptr;
}

void ChromeRenderer::PaintStripCached(HDC paint_dc, OffscreenStrip& strip, int dest_y, int w, int strip_h,
                                      const std::function<void()>& draw_fn) {
    if (strip_h <= 0 || !m_dcTarget) return;
    if (!strip.Ensure(paint_dc, w, strip_h)) return;

    RECT bind_rc{0, 0, w, strip_h};
    if (SUCCEEDED(m_dcTarget->BindDC(strip.dc, &bind_rc))) {
        m_rt->BeginDraw();
        draw_fn();
        const HRESULT hr = m_rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseResources();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    if (strip.dc) {
        BitBlt(paint_dc, 0, dest_y, w, strip_h, strip.dc, 0, 0, SRCCOPY);
    }
}

void ChromeRenderer::Paint(HDC paint_dc, const ChromeRenderState& state, const RECT* dirty_rc) {
    if (state.is_fullscreen) return;
    if (m_hitsDirty) RebuildHitRegions(state);

    const int w = state.width;
    const int h = state.height;
    const float wf = static_cast<float>(w);
    const ChromeLayoutResult lay = ComputeLayout(state);
    const int top_h = lay.top_total_h;

    if (!EnsureRenderTarget(w, h)) return;

    const int left_w = lay.left_rail_w;
    const int rail_top_y = lay.rail_top_y;
    const int bot_h = lay.bottom_h;
    const int rail_h = std::max<int>(1, h - rail_top_y - bot_h);
    const int start_h = std::max<int>(1, h - top_h - bot_h);
    const int start_w = std::max<int>(1, w - left_w);
    auto draw_top = [&]() { DrawTopChrome(state, lay, w, top_h); };
    auto draw_left = [&]() { DrawLeftSidebar(state, left_w, rail_top_y, rail_h); };
    auto draw_start = [&]() { DrawStartPage(state, left_w, top_h, start_w, start_h); };

    const bool use_dcomp = (m_d2dContext && m_swapChain);
    const bool need_full = (m_fullRepaintFrames > 0) || (use_dcomp && !m_swapHasPresented);
    int present_arr[4] = {0, 0, w, h};
    int draw_arr[4] = {0, 0, w, h};
    const int* dirty_ptr = nullptr;
    bool has_present_dirty = false;
    if (!need_full && dirty_rc && dirty_rc->right > dirty_rc->left && dirty_rc->bottom > dirty_rc->top) {
        present_arr[0] = std::clamp<int>(static_cast<int>(dirty_rc->left), 0, w);
        present_arr[1] = std::clamp<int>(static_cast<int>(dirty_rc->top), 0, h);
        present_arr[2] = std::clamp<int>(static_cast<int>(dirty_rc->right), present_arr[0], w);
        present_arr[3] = std::clamp<int>(static_cast<int>(dirty_rc->bottom), present_arr[1], h);
        if (present_arr[2] > present_arr[0] && present_arr[3] > present_arr[1]) {
            has_present_dirty = true;
            draw_arr[0] = present_arr[0];
            draw_arr[1] = present_arr[1];
            draw_arr[2] = present_arr[2];
            draw_arr[3] = present_arr[3];
            // In 2-buffer DXGI FLIP_SEQUENTIAL, union with previous frame's dirty rect so Buffer N-2 stays 100% coherent
            if (use_dcomp && m_prevDirtyRect.right > m_prevDirtyRect.left && m_prevDirtyRect.bottom > m_prevDirtyRect.top) {
                draw_arr[0] = std::min<int>(draw_arr[0], static_cast<int>(m_prevDirtyRect.left));
                draw_arr[1] = std::min<int>(draw_arr[1], static_cast<int>(m_prevDirtyRect.top));
                draw_arr[2] = std::max<int>(draw_arr[2], static_cast<int>(m_prevDirtyRect.right));
                draw_arr[3] = std::max<int>(draw_arr[3], static_cast<int>(m_prevDirtyRect.bottom));
            }
            dirty_ptr = draw_arr;
        }
    }

    if (use_dcomp || m_hwndTarget) {
        // GPU-accelerated single-pass Direct2D frame (Tier 1: D3D11+DComp Flip Model, Tier 2: HwndRenderTarget)
        m_rt->BeginDraw();
        m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (use_dcomp && !dirty_ptr) {
            m_rt->Clear(D2D1::ColorF(m_theme.base_bg));
        }

        if (top_h > 0 && ShouldPaintRegion(0, 0, w, top_h, dirty_ptr)) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), D2D1_ANTIALIAS_MODE_ALIASED);
            draw_top();
            m_rt->PopAxisAlignedClip();
        }

        if (left_w > 0 && rail_h > 0 && ShouldPaintRegion(0, rail_top_y, left_w, rail_top_y + rail_h, dirty_ptr)) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, static_cast<float>(rail_top_y), static_cast<float>(left_w), static_cast<float>(rail_top_y + rail_h)), D2D1_ANTIALIAS_MODE_ALIASED);
            m_rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, static_cast<float>(rail_top_y)));
            draw_left();
            m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
            m_rt->PopAxisAlignedClip();
        }

        if (state.show_native_start && ShouldPaintRegion(left_w, top_h, w, top_h + start_h, dirty_ptr)) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(static_cast<float>(left_w), static_cast<float>(top_h), wf, static_cast<float>(top_h + start_h)), D2D1_ANTIALIAS_MODE_ALIASED);
            m_rt->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(left_w), static_cast<float>(top_h)));
            draw_start();
            m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
            m_rt->PopAxisAlignedClip();
        }

        if (state.has_split_view && m_brDynamic &&
            ShouldPaintRegion(state.split_divider_x - 4, top_h, state.split_divider_x + 4, h - bot_h, dirty_ptr)) {
            const bool div_hov = (state.hover.kind == HitKind::SplitDivider);
            m_brDynamic->SetColor(D2D1::ColorF(div_hov ? m_accentRgb : m_theme.border));
            m_rt->FillRectangle(D2D1::RectF(static_cast<float>(state.split_divider_x - 3), static_cast<float>(top_h),
                                            static_cast<float>(state.split_divider_x + 3), static_cast<float>(h - bot_h)),
                                m_brDynamic.Get());
        }

        
        const HRESULT hr = m_rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseResources();
            if (use_dcomp) ResetSharedGpuDevices();
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (m_fullRepaintFrames > 0) {
            m_fullRepaintFrames = use_dcomp ? (m_fullRepaintFrames - 1) : 0;
        }
        if (use_dcomp) {
            DXGI_PRESENT_PARAMETERS pp{};
            RECT drect{};
            if (m_swapHasPresented && has_present_dirty) {
                drect.left = static_cast<LONG>(draw_arr[0]);
                drect.top = static_cast<LONG>(draw_arr[1]);
                drect.right = static_cast<LONG>(draw_arr[2]);
                drect.bottom = static_cast<LONG>(draw_arr[3]);
                pp.DirtyRectsCount = 1;
                pp.pDirtyRects = &drect;
                m_prevDirtyRect = {static_cast<LONG>(present_arr[0]), static_cast<LONG>(present_arr[1]),
                                   static_cast<LONG>(present_arr[2]), static_cast<LONG>(present_arr[3])};
            } else {
                m_prevDirtyRect = {};
            }
            // DirectComposition flip-model swap chains are VSync-composited by DWM;
            // sync_interval=0 prevents UI-thread VBlank stalls while remaining tear-free.
            const HRESULT phr = m_swapChain->Present1(0u, 0, &pp);
            if (phr == DXGI_ERROR_DEVICE_REMOVED || phr == DXGI_ERROR_DEVICE_RESET) {
                ReleaseResources();
                ResetSharedGpuDevices();
                if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            m_swapHasPresented = true;
        }
        return;
    }

    // Fallback GDI DC strip path (dirty-rect culled so snow ticks never repaint top bar or sidebar)
    if (ShouldPaintRegion(0, 0, w, top_h, dirty_ptr)) {
        PaintStripCached(paint_dc, m_topStrip, 0, w, top_h, draw_top);
    }
    if (left_w <= 0) {
        m_leftStrip.Release();
    } else if (ShouldPaintRegion(0, rail_top_y, left_w, rail_top_y + rail_h, dirty_ptr)) {
        PaintStripCached(paint_dc, m_leftStrip, rail_top_y, left_w, rail_h, draw_left);
    }
    if (!state.show_native_start) {
        m_startStrip.Release();
    } else if (m_dcTarget && m_startStrip.Ensure(paint_dc, start_w, start_h)) {
        RECT bind_rc{0, 0, start_w, start_h};
        if (SUCCEEDED(m_dcTarget->BindDC(m_startStrip.dc, &bind_rc))) {
            m_rt->BeginDraw();
            draw_start();
            const HRESULT hr = m_rt->EndDraw();
            if (hr == D2DERR_RECREATE_TARGET) {
                ReleaseResources();
                if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
        if (m_startStrip.dc) {
            BitBlt(paint_dc, left_w, top_h, start_w, start_h, m_startStrip.dc, 0, 0, SRCCOPY);
        }
    }
    if (state.has_split_view) {
        RECT div_rc{state.split_divider_x - 3, top_h, state.split_divider_x + 3, h - bot_h};
        const bool div_hov = (state.hover.kind == HitKind::SplitDivider);
        SetDCBrushColor(paint_dc, div_hov ? RGB(56, 189, 248) : RGB(36, 48, 68));
        FillRect(paint_dc, &div_rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
}

} // namespace browsebai
