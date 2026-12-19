#include "chrome_renderer.hpp"
#include <cwchar>
#include "d2d_shared.hpp"
#include <wincodec.h>

#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace browsebai {

namespace {

int ScalePx(int base, float scale) {
    return std::max<int>(1, static_cast<int>(std::lround(static_cast<float>(base) * scale)));
}

} // namespace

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

bool OffscreenStrip::Ensure(HDC ref_dc, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (dc && bmp && width == w && height == h) return true;
    Release();
    dc = CreateCompatibleDC(ref_dc);
    if (!dc) return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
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
    width = w;
    height = h;
    return true;
}

void OffscreenStrip::Release() {
    if (dc) {
        if (old_bmp) SelectObject(dc, old_bmp);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    dc = nullptr;
    bmp = nullptr;
    old_bmp = nullptr;
    width = 0;
    height = 0;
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

void ChromeRenderer::SetDpi(UINT dpi) {
    m_metrics = ChromeLayoutMetrics::ForDpi(dpi);
    m_qlAnimPos.clear();
    RecreateTextFormats();
    m_topStrip.Release();
    m_startStrip.Release();
    m_leftStrip.Release();
}

void ChromeRenderer::EnsureBrandFormat() {
    if (m_brandFormat || !m_dwrite) return;
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               34.0f * m_metrics.scale, L"en-us", m_brandFormat.GetAddressOf());
    if (m_brandFormat) {
        m_brandFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_brandFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void ChromeRenderer::RecreateTextFormats() {
    m_ellipsisSign.Reset();
    m_textFormat.Reset();
    m_tabActiveFormat.Reset();
    m_badgeFormat.Reset();
    m_brandFormat.Reset();
    m_subFormat.Reset();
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
    }
    m_dwrite->CreateTextFormat(m_uiFontFamily.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               13.0f * m_metrics.scale, L"en-us", m_subFormat.GetAddressOf());
    if (m_subFormat) {
        m_subFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_subFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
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

    // Cached bookmark ribbon polygon centered at (0,0)
    m_bookmarkGeom.Reset();
    if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(&m_bookmarkGeom)) && m_bookmarkGeom) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(m_bookmarkGeom->Open(&sink)) && sink) {
            sink->BeginFigure({0.0f, -6.2f}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({1.85f, -2.05f});
            sink->AddLine({6.2f, -1.55f});
            sink->AddLine({2.95f, 1.45f});
            sink->AddLine({3.85f, 5.8f});
            sink->AddLine({0.0f, 3.55f});
            sink->AddLine({-3.85f, 5.8f});
            sink->AddLine({-2.95f, 1.45f});
            sink->AddLine({-6.2f, -1.55f});
            sink->AddLine({-1.85f, -2.05f});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }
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
    m_cachedUrlLayoutPtr = nullptr;
}

void ChromeRenderer::ReleaseResources() {
    m_fullRepaintFrames = 2;
    m_prevDirtyRect = {};
    m_faviconCache.clear();
    m_textLayoutCache.clear();
    m_cachedUrlLayoutPtr = nullptr;
    m_extIconCache.clear();
    m_qlIconCache.clear();
    m_qlAnimPos.clear();
    m_brandLogoBitmap.Reset();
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

    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x1B2434), m_brNav.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x263348), m_brTabActive.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x182131), m_brTabHover.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(kThemeTokens.pill_bg), m_brPill.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x364761), m_brPillBorder.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_accentRgb), m_brAccent.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xA855F7), m_brPrivate.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), m_brDanger.GetAddressOf());
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xF59E0B), m_brWarn.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x122536), m_brPromptBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x0D2B22), m_brUpdateBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x818CF8), m_brDynamic.GetAddressOf());
    auto make_fade_brush = [&](uint32_t bg_rgb, ComPtr<ID2D1LinearGradientBrush>& out_br) {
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
    make_fade_brush(0x263348u, m_brFadeActive);
    make_fade_brush(0x233046u, m_brFadeHover);
    make_fade_brush(0x182131u, m_brFadeIdle);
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
    in.blocked_count = state.blocked_count;
    in.pinned_ext_count = state.pinned_extensions ? state.pinned_extensions->size() : 0;
    in.edit_text_height_px = edit_h_px;
    return ComputeChromeLayout(in);
}

IDWriteTextLayout* ChromeRenderer::GetOrCreateTextLayout(const std::wstring& text, IDWriteTextFormat* fmt, float max_w, float max_h) {
    if (!m_dwrite || !fmt || text.empty() || max_w <= 4.0f || max_h <= 4.0f) return nullptr;
    const int wb = static_cast<int>(std::lround(max_w / 4.0f));
    const int hb = static_cast<int>(std::lround(max_h / 2.0f));
    const uintptr_t fmt_id = reinterpret_cast<uintptr_t>(fmt);
    const TextLayoutKeyView view{text, wb, hb, fmt_id};
    auto it = m_textLayoutCache.find(view);
    if (it != m_textLayoutCache.end()) {
        it->second.last_used = ++m_layoutUseSeq;
        return it->second.layout.Get();
    }
    if (m_textLayoutCache.size() >= 128) {
        auto victim = m_textLayoutCache.begin();
        for (auto cit = m_textLayoutCache.begin(); cit != m_textLayoutCache.end(); ++cit) {
            if (cit->second.last_used < victim->second.last_used) victim = cit;
        }
        if (victim->second.layout.Get() == m_cachedUrlLayoutPtr) m_cachedUrlLayoutPtr = nullptr;
        m_textLayoutCache.erase(victim);
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(m_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, max_w, max_h, layout.GetAddressOf())) || !layout) {
        return nullptr;
    }
    IDWriteTextLayout* raw = layout.Get();
    m_textLayoutCache.emplace(TextLayoutKey{text, wb, hb, fmt_id}, CachedTextLayout{std::move(layout), ++m_layoutUseSeq});
    return raw;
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

bool ChromeRenderer::StepTabAnimations(const ChromeRenderState& state, float dt_sec) {
    if (!state.tabs || state.is_fullscreen) return false;
    bool moving = false;
    if (!state.vertical_tabs_enabled) {
    const float ws_offset = 0.0f;
    const float s = m_metrics.scale;
    const float win_w = static_cast<float>(m_metrics.win_btn_w);
    const float strip_right_limit = static_cast<float>(state.width) - win_w * 3.0f - 40.0f * s;
    const float strip_avail = std::max<float>(120.0f, strip_right_limit - 8.0f * s);
    const int active_idx = state.tabs->ActiveIndex();
    const int split_idx = state.tabs->SplitTabIndex();

    int pinned_count = 0, normal_count = 0;
    const int tab_count = static_cast<int>(state.tabs->Tabs().size());
    for (int i = 0; i < tab_count; ++i) {
        const auto& t = state.tabs->Tabs()[i];
        const bool collapsed = !t->group_name.empty() && state.tabs->IsGroupCollapsed(t->group_name) &&
                               (i != active_idx) && (i != split_idx);
        if (collapsed) continue;
        if (t->is_pinned) ++pinned_count;
        else ++normal_count;
    }
    const float pinned_total = static_cast<float>(pinned_count * m_metrics.pinned_tab_w);
    const float normal_avail = std::max<float>(0.0f, strip_avail - pinned_total);
    const float normal_w = normal_count > 0
                               ? std::clamp(normal_avail / static_cast<float>(normal_count),
                                            static_cast<float>(m_metrics.tab_min_w),
                                            static_cast<float>(m_metrics.tab_max_w))
                               : static_cast<float>(m_metrics.tab_max_w);

    const float alpha = ComputeExpSmoothAlpha(dt_sec, 34.0f);
    float target_x = 8.0f * s + ws_offset - state.tab_scroll_x;
    std::wstring prev_group;
    for (int i = 0; i < tab_count; ++i) {
        const auto& tab = state.tabs->Tabs()[i];
        if (!tab->group_name.empty() && tab->group_name != prev_group) {
            const float gw = std::clamp(static_cast<float>(tab->group_name.size()) * 7.2f * s + 18.0f * s, 44.0f * s, 92.0f * s);
            target_x += gw + 4.0f * s;
        }
        prev_group = tab->group_name;

        const bool collapsed = !tab->group_name.empty() && state.tabs->IsGroupCollapsed(tab->group_name) &&
                               (i != active_idx) && (i != split_idx);
        if (collapsed) continue;

        const float tw = tab->is_pinned ? static_cast<float>(m_metrics.pinned_tab_w) : normal_w;
        if (state.is_dragging_tab && state.drag_tab_index == i && state.drag_tab_x >= 0.0f) {
            const float clamped_dx = ComputeDraggedTabX(state.drag_tab_x, 0.0f, 8.0f * s, std::max<float>(8.0f * s, strip_right_limit - tw));
            m_tabAnimX[tab->id] = clamped_dx;
        } else {
            auto it = m_tabAnimX.find(tab->id);
            if (it == m_tabAnimX.end()) {
                const float spawn_x = (tab_count > 1 && i > 0) ? std::max<float>(8.0f * s, target_x - std::min<float>(tw * 0.30f, 36.0f * s)) : target_x;
                m_tabAnimX[tab->id] = spawn_x;
                if (std::abs(spawn_x - target_x) > 0.35f) moving = true;
            } else {
                const float next_x = LerpTabX(it->second, target_x, alpha);
                if (std::abs(next_x - target_x) > 0.35f) {
                    it->second = next_x;
                    moving = true;
                } else if (it->second != target_x) {
                    it->second = target_x;
                    m_hitsDirty = true;
                }
            }
        }
        target_x += tw;
    }
    if (moving) m_hitsDirty = true;
    } else {
        const float s = m_metrics.scale;
        const ChromeLayoutResult lay = ComputeLayout(state);
        const float lw = static_cast<float>(lay.left_rail_w);
        const bool compact_rail = state.sidebar_collapsed || (lw < 140.0f * s);
        const float hdr_y = static_cast<float>(lay.rail_top_y) + 8.0f * s;
        const float hdr_h = 26.0f * s;
        float list_top = compact_rail ? (hdr_y + hdr_h + 8.0f * s) : (hdr_y + hdr_h + 38.0f * s);
        const float list_bot = std::max<float>(list_top + 20.0f, static_cast<float>(state.height) - 46.0f * s);
        const std::string filter_u8 = compact_rail ? std::string{} : Trim(WideToUtf8(state.vert_tab_filter));
        const int tab_count = static_cast<int>(state.tabs->Tabs().size());
        if (!compact_rail && filter_u8.empty()) {
            int pinned_cnt = 0;
            for (const auto& t : state.tabs->Tabs()) {
                if (t && t->is_pinned) ++pinned_cnt;
            }
            if (pinned_cnt > 0) {
                const int rows = (pinned_cnt + 3) / 4;
                list_top += static_cast<float>(rows) * (32.0f * s + 4.0f * s) + 6.0f * s;
            }
        }
        const float alpha = ComputeExpSmoothAlpha(dt_sec, 34.0f);
        float vy = list_top - state.vert_tab_scroll_y;
        const float row_h = 34.0f * s;
        const float row_gap = 4.0f * s;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = state.tabs->Tabs()[static_cast<size_t>(i)];
            if (!tab) continue;
            if (!compact_rail && filter_u8.empty() && tab->is_pinned) continue;
            if (!filter_u8.empty() && !MatchesTabFilter(WideToUtf8(tab->title), WideToUtf8(tab->url), filter_u8)) continue;
            if (state.is_dragging_tab && state.drag_tab_index == i && state.drag_tab_y >= 0.0f) {
                m_tabAnimY[tab->id] = ComputeDraggedTabY(state.drag_tab_y, 0.0f, list_top, std::max<float>(list_top, list_bot - row_h));
            } else {
                auto it = m_tabAnimY.find(tab->id);
                if (it == m_tabAnimY.end()) {
                    m_tabAnimY[tab->id] = vy;
                } else {
                    const float next_y = LerpTabX(it->second, vy, alpha);
                    if (std::abs(next_y - vy) > 0.35f) {
                        it->second = next_y;
                        moving = true;
                    } else if (it->second != vy) {
                        it->second = vy;
                        m_hitsDirty = true;
                    }
                }
            }
            vy += row_h + row_gap;
        }
        if (moving) m_hitsDirty = true;
    }
    // Smooth 2D spring easing for Start Page Quick Links
    if (state.show_native_start && state.quick_links && !state.quick_links->empty()) {
        const float s = m_metrics.scale;
        const ChromeLayoutResult lay = ComputeLayout(state);
        const int top_y = lay.top_total_h;
        const int bot_h = lay.bottom_h;
        const int left_w_px = lay.left_rail_w;
        const float area_h = std::max<float>(240.0f, static_cast<float>(state.height - top_y - bot_h));
        const float vp_w = std::max<float>(320.0f, static_cast<float>(state.width - left_w_px));
        const int cols = NormalizeStartGridCols(state.start_grid_cols);
        const float max_cw = std::min<float>((cols == 5 ? 800.0f : 660.0f) * s, vp_w - 48.0f * s);
        const float cx_mid = static_cast<float>(left_w_px) + vp_w * 0.5f;
        const float left_x = cx_mid - max_cw * 0.5f;
        const int ql_n = std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size()));
        const bool show_add = (ql_n < kMaxStartQuickLinks);
        const float content_h = ComputeStartPageContentHeight(ql_n, show_add, s, cols);
        const float base_y = static_cast<float>(top_y) + std::max<float>(20.0f * s, (area_h - content_h) * 0.40f);
        const float grid_y = base_y + 218.0f * s;
        const float gap = 14.0f * s;
        const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float card_h = 54.0f * s;
        bool ql_moving = false;
        for (int i = 0; i < ql_n; ++i) {
            const auto& ql = (*state.quick_links)[static_cast<size_t>(i)];
            m_qlKeyScratch.clear();
            m_qlKeyScratch.reserve(ql.url.size() + 1 + ql.title.size());
            m_qlKeyScratch.append(ql.url);
            m_qlKeyScratch.push_back(L'\t');
            m_qlKeyScratch.append(ql.title);
            const std::wstring& key = m_qlKeyScratch;
            const int row = i / cols;
            const int col = i % cols;
            const float tx = left_x + static_cast<float>(col) * (card_w + gap);
            const float ty = grid_y + static_cast<float>(row) * (card_h + gap);
            if (state.is_dragging_ql && state.drag_ql_index == i && state.drag_ql_x >= 0.0f) {
                const float dx = std::clamp(state.drag_ql_x, static_cast<float>(left_w_px) + 8.0f * s,
                                            std::max<float>(static_cast<float>(left_w_px) + 8.0f * s, static_cast<float>(state.width) - card_w - 8.0f * s));
                const float dy = std::clamp(state.drag_ql_y, static_cast<float>(top_y) + 8.0f * s,
                                            std::max<float>(static_cast<float>(top_y) + 8.0f * s, static_cast<float>(state.height - bot_h) - card_h - 8.0f * s));
                m_qlAnimPos[key] = {dx, dy};
            } else {
                auto it = m_qlAnimPos.find(key);
                if (it == m_qlAnimPos.end()) {
                    m_qlAnimPos[key] = {tx, ty};
                } else {
                    const float nx = StepQuickLinkAnimPos(it->second.x, tx, dt_sec, 28.0f);
                    const float ny = StepQuickLinkAnimPos(it->second.y, ty, dt_sec, 28.0f);
                    if (std::abs(nx - tx) > 0.35f || std::abs(ny - ty) > 0.35f) {
                        it->second = {nx, ny};
                        ql_moving = true;
                    } else if (it->second.x != tx || it->second.y != ty) {
                        it->second = {tx, ty};
                        m_hitsDirty = true;
                    }
                }
            }
        }
        if (ql_moving) {
            moving = true;
            m_hitsDirty = true;
        }
    }

    // Smooth 60fps eased hover fade for floating pills & cards
    if (state.hover.kind != m_lastHoverKind || state.hover.index != m_lastHoverIdx) {
        m_lastHoverKind = state.hover.kind;
        m_lastHoverIdx = state.hover.index;
        m_hoverAlpha = (state.hover.kind == HitKind::None) ? 0.0f : 0.38f;
    }
    const float target_hover = (state.hover.kind == HitKind::None) ? 0.0f : 1.0f;
    if (std::abs(m_hoverAlpha - target_hover) > 0.008f) {
        const float ha = ComputeExpSmoothAlpha(dt_sec, 26.0f);
        m_hoverAlpha += (target_hover - m_hoverAlpha) * ha;
        if (std::abs(m_hoverAlpha - target_hover) <= 0.008f) {
            m_hoverAlpha = target_hover;
        } else {
            moving = true;
        }
    } else {
        m_hoverAlpha = target_hover;
    }
    return moving;
}

int ChromeRenderer::LeftChromeWidth(bool is_fullscreen, bool vertical_tabs, bool sidebar_collapsed, bool compact_mode) const {
    if (is_fullscreen || !vertical_tabs) return 0;
    return ScalePx(sidebar_collapsed ? 48 : (compact_mode ? 196 : 224), m_metrics.scale);
}

int ChromeRenderer::EffectiveLeftChromeWidth(const ChromeRenderState& state) const {
    if (state.is_fullscreen) return 0;
    if (state.sidebar_width_override >= 0) return state.sidebar_width_override;
    return LeftChromeWidth(false, state.vertical_tabs_enabled, state.sidebar_collapsed, state.compact_mode);
}

float ChromeRenderer::MaxVerticalTabScrollY(int avail_h, const TabManager* tabs) const {
    if (!tabs) return 0.0f;
    const float s = m_metrics.scale;
    const float list_h = std::max<float>(40.0f, static_cast<float>(avail_h) - 126.0f * s);
    const float content_h = static_cast<float>(tabs->Tabs().size()) * (38.0f * s);
    return std::max<float>(0.0f, content_h - list_h);
}

float ChromeRenderer::MaxTabScrollX(int client_w, const TabManager* tabs) const {
    if (!tabs) return 0.0f;
    const float s = m_metrics.scale;
    const float strip_avail = std::max<float>(120.0f, static_cast<float>(client_w - m_metrics.win_btn_w * 3) - 48.0f * s);
    const int active_idx = tabs->ActiveIndex();
    const int split_idx = tabs->SplitTabIndex();
    const int tab_count = static_cast<int>(tabs->Tabs().size());

    int pinned_count = 0;
    int normal_count = 0;
    float group_pills_w = 0.0f;
    std::wstring prev_group;
    for (int i = 0; i < tab_count; ++i) {
        const auto& t = tabs->Tabs()[i];
        if (!t->group_name.empty() && t->group_name != prev_group) {
            group_pills_w += std::clamp(static_cast<float>(t->group_name.size()) * 7.2f * s + 18.0f * s, 44.0f * s, 92.0f * s) + 4.0f * s;
        }
        prev_group = t->group_name;
        const bool collapsed = !t->group_name.empty() && tabs->IsGroupCollapsed(t->group_name) &&
                               (i != active_idx) && (i != split_idx);
        if (collapsed) continue;
        if (t->is_pinned) ++pinned_count;
        else ++normal_count;
    }
    const float pinned_total = static_cast<float>(pinned_count * m_metrics.pinned_tab_w);
    const float normal_avail = std::max<float>(0.0f, strip_avail - pinned_total - group_pills_w);
    const float normal_w = normal_count > 0
                               ? std::clamp(normal_avail / static_cast<float>(normal_count),
                                            static_cast<float>(m_metrics.tab_min_w),
                                            static_cast<float>(m_metrics.tab_max_w))
                               : static_cast<float>(m_metrics.tab_max_w);
    const float total_w = group_pills_w + pinned_total + normal_w * static_cast<float>(normal_count);
    return std::max<float>(0.0f, total_w - strip_avail);
}

void ChromeRenderer::RebuildHitRegions(const ChromeRenderState& state) {
    m_hits.clear();
    if (m_hits.capacity() < 64) m_hits.reserve(64);
    if (state.is_fullscreen) return;

    const float s = m_metrics.scale;
    const int w = state.width;
    const int h = state.height;
    const ChromeLayoutResult lay = ComputeLayout(state);
    const float tab_h = static_cast<float>(lay.tab_bar_h);
    const float win_h = state.vertical_tabs_enabled ? static_cast<float>(lay.nav_bar_h) : tab_h;
    const float win_w = static_cast<float>(state.vertical_tabs_enabled ? ScalePx(42, s) : m_metrics.win_btn_w);

    m_hits.push_back({HitKind::Close, -1, D2D1::RectF(w - win_w, 0, static_cast<float>(w), win_h)});
    m_hits.push_back({HitKind::Maximize, -1, D2D1::RectF(w - win_w * 2.0f, 0, w - win_w, win_h)});
    m_hits.push_back({HitKind::Minimize, -1, D2D1::RectF(w - win_w * 3.0f, 0, w - win_w * 2.0f, win_h)});



    const int left_w_px = lay.left_rail_w;
    if (state.vertical_tabs_enabled && left_w_px > 0) {
        const float lw = static_cast<float>(left_w_px);
        const bool compact_rail = state.sidebar_collapsed || (lw < 140.0f * s);
        const float rail_top = static_cast<float>(lay.rail_top_y);

        const float hdr_y = rail_top + 8.0f * s;
        const float hdr_h = 28.0f * s;
        if (compact_rail) {
            m_hits.push_back({HitKind::SidebarCollapse, -1, D2D1::RectF(8.0f * s, hdr_y, std::max<float>(20.0f * s, lw - 8.0f * s), hdr_y + hdr_h)});
        } else {
            m_hits.push_back({HitKind::SidebarCollapse, -1, D2D1::RectF(lw - 34.0f * s, hdr_y, lw - 8.0f * s, hdr_y + hdr_h)});
        }

        float list_top = compact_rail ? (hdr_y + hdr_h + 8.0f * s) : (hdr_y + hdr_h + 38.0f * s);
        const float rail_bot = static_cast<float>(h - lay.bottom_h);
        const float list_bot = rail_bot - 42.0f * s;
        const std::string filter_u8 = compact_rail ? std::string{} : WideToUtf8(state.vert_tab_filter);
        const int tab_count = state.tabs ? static_cast<int>(state.tabs->Tabs().size()) : 0;

        if (!compact_rail && filter_u8.empty() && state.tabs) {
            std::vector<int> pinned_idxs;
            for (int i = 0; i < tab_count; ++i) {
                if (state.tabs->Tabs()[i]->is_pinned) pinned_idxs.push_back(i);
            }
            if (!pinned_idxs.empty()) {
                const int cols = 4;
                const float gpad = 8.0f * s;
                const float ggap = 4.0f * s;
                const float tile_w = std::max<float>(24.0f * s, (lw - gpad * 2.0f - ggap * (cols - 1)) / static_cast<float>(cols));
                const float tile_h = 32.0f * s;
                for (size_t pi = 0; pi < pinned_idxs.size(); ++pi) {
                    const int col = static_cast<int>(pi) % cols;
                    const int row = static_cast<int>(pi) / cols;
                    const float tx = gpad + static_cast<float>(col) * (tile_w + ggap);
                    const float ty = list_top + static_cast<float>(row) * (tile_h + ggap);
                    m_hits.push_back({HitKind::Tab, pinned_idxs[pi], D2D1::RectF(tx, ty, tx + tile_w, ty + tile_h)});
                }
                const int rows = (static_cast<int>(pinned_idxs.size()) + cols - 1) / cols;
                list_top += static_cast<float>(rows) * (tile_h + ggap) + 6.0f * s;
            }
        }

        float vy = list_top - state.vert_tab_scroll_y;
        const float row_h = 34.0f * s;
        const float row_gap = 4.0f * s;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = state.tabs->Tabs()[i];
            if (!compact_rail && filter_u8.empty() && tab->is_pinned) continue;
            if (!filter_u8.empty() && !MatchesTabFilter(WideToUtf8(tab->title), WideToUtf8(tab->url), filter_u8)) {
                continue;
            }
            const float item_top = vy;
            const float item_bot = vy + row_h;
            vy += row_h + row_gap;
            if (item_bot <= list_top || item_top >= list_bot) continue;
            float anim_top = item_top;
            if (state.is_dragging_tab && state.drag_tab_index == i && state.drag_tab_y >= 0.0f) {
                anim_top = ComputeDraggedTabY(state.drag_tab_y, 0.0f, list_top, std::max<float>(list_top, list_bot - row_h));
                m_tabAnimY[tab->id] = anim_top;
            } else {
                auto it_y = m_tabAnimY.find(tab->id);
                if (it_y != m_tabAnimY.end()) anim_top = it_y->second;
                else m_tabAnimY[tab->id] = item_top;
            }
            const float v_top = std::max<float>(anim_top, list_top);
            const float v_bot = std::min<float>(anim_top + row_h, list_bot);
            D2D1_RECT_F vr = D2D1::RectF(8.0f * s, v_top, std::max<float>(20.0f * s, lw - 8.0f * s), v_bot);
            const float vcy = (vr.top + vr.bottom) * 0.5f;
            if (!compact_rail && !tab->is_pinned && (vr.bottom - vr.top) >= 18.0f * s) {
                m_hits.push_back({HitKind::TabClose, i, D2D1::RectF(vr.right - 22.0f * s, vcy - 8.0f * s, vr.right - 6.0f * s, vcy + 8.0f * s)});
                if (tab->is_playing_audio || tab->is_muted) {
                    m_hits.push_back({HitKind::TabMute, i, D2D1::RectF(vr.right - 44.0f * s, vcy - 9.0f * s, vr.right - 24.0f * s, vcy + 9.0f * s)});
                }
            }
            m_hits.push_back({HitKind::Tab, i, vr});
        }
        const float nt_y = std::min<float>(std::max<float>(vy + 4.0f * s, list_top + 4.0f * s), std::max<float>(list_top + 4.0f * s, rail_bot - 38.0f * s));
        m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(8.0f * s, nt_y, std::max<float>(20.0f * s, lw - 8.0f * s), nt_y + 30.0f * s)});
    } else {
        const float strip_left = 8.0f * s;
        const float strip_right_limit = static_cast<float>(w) - win_w * 3.0f - 40.0f * s;
        const float strip_avail = std::max<float>(120.0f, strip_right_limit - strip_left);

        int pinned_count = 0;
        int normal_count = 0;
        if (state.tabs) {
            for (const auto& t : state.tabs->Tabs()) {
                if (t->is_pinned) ++pinned_count;
                else ++normal_count;
            }
        }
        const float pinned_total = static_cast<float>(pinned_count * m_metrics.pinned_tab_w);
        const float normal_avail = std::max<float>(0.0f, strip_avail - pinned_total);
        const float normal_w = normal_count > 0
                                   ? std::clamp(normal_avail / static_cast<float>(normal_count),
                                                static_cast<float>(m_metrics.tab_min_w),
                                                static_cast<float>(m_metrics.tab_max_w))
                                   : static_cast<float>(m_metrics.tab_max_w);

        float x = strip_left - state.tab_scroll_x;
        const int tab_count = state.tabs ? static_cast<int>(state.tabs->Tabs().size()) : 0;
        const int active_idx_hit = state.tabs ? state.tabs->ActiveIndex() : -1;
        std::wstring prev_group;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = state.tabs->Tabs()[i];
            if (!tab->group_name.empty() && tab->group_name != prev_group) {
                std::wstring pill_lbl = tab->group_name;
                if (state.tabs->IsGroupCollapsed(tab->group_name)) {
                    int hidden_n = 0;
                    for (int gi = i; gi < tab_count; ++gi) {
                        const auto& gt = state.tabs->Tabs()[static_cast<size_t>(gi)];
                        if (!gt || gt->group_name != tab->group_name) break;
                        if (gi != active_idx_hit && gi != state.tabs->SplitTabIndex()) ++hidden_n;
                    }
                    pill_lbl = Utf8ToWide(FormatCollapsedGroupLabel(WideToUtf8(tab->group_name), hidden_n));
                }
                const float gw = std::clamp(static_cast<float>(pill_lbl.size()) * 7.2f * s + 18.0f * s, 44.0f * s, 108.0f * s);
                D2D1_RECT_F gr = D2D1::RectF(x, 7.0f * s, x + gw, tab_h - 5.0f * s);
                if (gr.right > strip_left && gr.left < strip_right_limit) {
                    HitRegion hr;
                    hr.kind = HitKind::TabGroupPill;
                    hr.index = i;
                    hr.rect = gr;
                    hr.group_name = tab->group_name;
                    hr.group_label = std::move(pill_lbl);
                    hr.color_rgb = tab->group_color;
                    m_hits.push_back(std::move(hr));
                }
                x += gw + 4.0f * s;
            }
            prev_group = tab->group_name;

            const bool collapsed = !tab->group_name.empty() && state.tabs->IsGroupCollapsed(tab->group_name) &&
                                   (i != active_idx_hit) && (i != state.tabs->SplitTabIndex());
            if (collapsed) continue;

            const float tw = tab->is_pinned ? static_cast<float>(m_metrics.pinned_tab_w) : normal_w;
            float draw_x = x;
            if (state.is_dragging_tab && state.drag_tab_index == i && state.drag_tab_x >= 0.0f) {
                draw_x = ComputeDraggedTabX(state.drag_tab_x, 0.0f, strip_left, std::max<float>(strip_left, strip_right_limit - tw));
                m_tabAnimX[tab->id] = draw_x;
            } else {
                auto anim_it = m_tabAnimX.find(tab->id);
                if (anim_it != m_tabAnimX.end()) {
                    draw_x = anim_it->second;
                } else {
                    m_tabAnimX[tab->id] = x;
                }
            }
            D2D1_RECT_F tr = D2D1::RectF(draw_x, 4.0f * s, draw_x + tw - 4.0f * s, tab_h - 3.0f * s);
            const float tab_cy = (tr.top + tr.bottom) * 0.5f;
            if (tr.right > strip_left && tr.left < strip_right_limit) {
                D2D1_RECT_F clipped_tr = tr;
                clipped_tr.left = std::max<float>(clipped_tr.left, strip_left);
                clipped_tr.right = std::min<float>(clipped_tr.right, strip_right_limit);
                if (!tab->is_pinned) {
                    D2D1_RECT_F cr = D2D1::RectF(tr.right - 22.0f * s, tab_cy - 8.0f * s, tr.right - 6.0f * s, tab_cy + 8.0f * s);
                    if (cr.right <= strip_right_limit && cr.left >= strip_left) {
                        m_hits.push_back({HitKind::TabClose, i, cr});
                    }
                    if (tab->is_playing_audio || tab->is_muted) {
                        D2D1_RECT_F mr = D2D1::RectF(tr.right - 46.0f * s, tab_cy - 9.0f * s, tr.right - 24.0f * s, tab_cy + 9.0f * s);
                        if (mr.right <= strip_right_limit && mr.left >= strip_left) {
                            m_hits.push_back({HitKind::TabMute, i, mr});
                        }
                    }
                }
                m_hits.push_back({HitKind::Tab, i, clipped_tr});
            }
            x += tw;
        }

        const float max_scroll_x = MaxTabScrollX(w, state.tabs);
        if (max_scroll_x > 1.0f) {
            if (state.tab_scroll_x > 1.0f) {
                m_hits.push_back({HitKind::TabScrollLeft, -1, D2D1::RectF(strip_left, 5.0f * s, strip_left + 20.0f * s, tab_h - 5.0f * s)});
            }
            if (state.tab_scroll_x < max_scroll_x - 1.0f) {
                m_hits.push_back({HitKind::TabScrollRight, -1, D2D1::RectF(strip_right_limit - 20.0f * s, 5.0f * s, strip_right_limit, tab_h - 5.0f * s)});
            }
        }
        const float plus_x = std::min<float>(x + 4.0f * s, strip_right_limit + 4.0f * s);
        m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(plus_x, 5.0f * s, plus_x + 28.0f * s, tab_h - 5.0f * s)});
    }

    // Nav bar buttons (4px spacing grid, uniform 30px icon targets)
    const float nav_y = static_cast<float>(lay.nav_bar_y);
    const float btn_h = (state.compact_mode ? 26.0f : 30.0f) * s;
    const float ny1 = nav_y + (static_cast<float>(lay.nav_bar_h) - btn_h) * 0.5f;
    const float ny2 = ny1 + btn_h;
    const float bw30 = 30.0f * s;
    const float bgap = 4.0f * s;
    float lx = 8.0f * s;
    m_hits.push_back({HitKind::Back, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Home, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)});

    const float shield_left = lay.url_pill.left + 28.0f * s;
    const float shield_w = (state.blocked_count > 0 ? 42.0f : 24.0f) * s;
    m_hits.push_back({HitKind::ShieldToggle, -1, D2D1::RectF(shield_left, ny1 + 1.0f * s, shield_left + shield_w, ny2 - 1.0f * s)});
    const float url_hit_right = state.show_zoom_pill ? lay.zoom_pill.left : lay.bookmark_btn.left;
    m_hits.push_back({HitKind::UrlBar, -1, D2D1::RectF(shield_left + shield_w + 2.0f * s, lay.url_pill.top, std::max<float>(shield_left + shield_w + 8.0f * s, url_hit_right - 2.0f * s), lay.url_pill.bottom)});
    m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(lay.bookmark_btn.left, lay.bookmark_btn.top, lay.bookmark_btn.right, lay.bookmark_btn.bottom)});
    if (state.show_zoom_pill) {
        m_hits.push_back({HitKind::ZoomReset, -1, D2D1::RectF(lay.zoom_pill.left, lay.zoom_pill.top, lay.zoom_pill.right, lay.zoom_pill.bottom)});
    }

    float rx = state.vertical_tabs_enabled ? (static_cast<float>(w) - win_w * 3.0f - 8.0f * s) : (static_cast<float>(w) - 8.0f * s);
    auto push_right = [&](HitKind k, int idx, float bw) {
        m_hits.push_back({k, idx, D2D1::RectF(rx - bw, ny1, rx, ny2)});
        rx -= (bw + bgap);
    };
    push_right(HitKind::AppMenu, -1, bw30);
    push_right(HitKind::Extensions, -1, bw30);
    push_right(HitKind::Downloads, -1, bw30);
    if (lay.has_overflow_ext) {
        push_right(HitKind::ExtensionsOverflow, -1, bw30);
    }
    if (state.pinned_extensions && lay.visible_pinned_ext_count > 0) {
        for (int i = lay.visible_pinned_ext_count - 1; i >= 0; --i) {
            push_right(HitKind::PinnedExtension, i, bw30);
        }
    }

    const float bar_left = static_cast<float>(lay.left_rail_w);
    if (state.show_bookmarks_bar && state.bookmarks) {
        const float by1 = static_cast<float>(lay.bookmarks_bar_y) + 3.0f * s;
        const float by2 = static_cast<float>(lay.bookmarks_bar_y + lay.bookmarks_bar_h) - 3.0f * s;
        float bx = bar_left + 10.0f * s;
        const float max_bx = static_cast<float>(w) - 16.0f * s;
        for (int i = 0; i < static_cast<int>(state.bookmarks->size()); ++i) {
            const auto& bm = (*state.bookmarks)[static_cast<size_t>(i)];
            const size_t chars = std::min<size_t>(22, bm.title.empty() ? bm.url.size() : bm.title.size());
            const float bw = std::clamp(static_cast<float>(chars) * 7.2f * s + 20.0f * s, 56.0f * s, 168.0f * s);
            if (bx + bw > max_bx) break;
            m_hits.push_back({HitKind::BookmarkBarItem, i, D2D1::RectF(bx, by1, bx + bw, by2)});
            bx += bw + 6.0f * s;
        }
    }

    if (state.has_update_banner && !state.update_in_progress) {
        const float uy_top = static_cast<float>(lay.update_bar_y);
        const float uy1 = uy_top + 6.0f * s;
        const float uy2 = uy_top + static_cast<float>(lay.update_bar_h) - 6.0f * s;
        m_hits.push_back({HitKind::UpdateInstall, -1, D2D1::RectF(w - 274.0f * s, uy1, w - 166.0f * s, uy2)});
        m_hits.push_back({HitKind::UpdateSettings, -1, D2D1::RectF(w - 160.0f * s, uy1, w - 88.0f * s, uy2)});
        m_hits.push_back({HitKind::UpdateDismiss, -1, D2D1::RectF(w - 82.0f * s, uy1, w - 12.0f * s, uy2)});
    }

    if (state.has_perm_banner) {
        const float ry_top = static_cast<float>(lay.perm_bar_y);
        const float ry1 = ry_top + 5.0f * s;
        const float ry2 = ry_top + static_cast<float>(lay.perm_bar_h) - 5.0f * s;
        m_hits.push_back({HitKind::PermAllow, -1, D2D1::RectF(w - 236.0f * s, ry1, w - 166.0f * s, ry2)});
        m_hits.push_back({HitKind::PermOnce, -1, D2D1::RectF(w - 160.0f * s, ry1, w - 90.0f * s, ry2)});
        m_hits.push_back({HitKind::PermBlock, -1, D2D1::RectF(w - 84.0f * s, ry1, w - 12.0f * s, ry2)});
    }

    if (state.has_prompt_bar) {
        const float py_top = static_cast<float>(lay.prompt_bar_y);
        const float py1 = py_top + 5.0f * s;
        const float py2 = py_top + static_cast<float>(lay.prompt_bar_h) - 5.0f * s;
        m_hits.push_back({HitKind::PromptEnable, -1, D2D1::RectF(w - 236.0f * s, py1, w - 166.0f * s, py2)});
        m_hits.push_back({HitKind::PromptDisable, -1, D2D1::RectF(w - 160.0f * s, py1, w - 90.0f * s, py2)});
        m_hits.push_back({HitKind::PromptReview, -1, D2D1::RectF(w - 84.0f * s, py1, w - 12.0f * s, py2)});
    }



    if (state.has_split_view) {
        const int top_y = lay.top_total_h;
        const int bot_h = lay.bottom_h;
        const float dx = static_cast<float>(state.split_divider_x);
        m_hits.push_back({HitKind::SplitDivider, -1, D2D1::RectF(dx - 4.0f, static_cast<float>(top_y), dx + 4.0f, static_cast<float>(h - bot_h))});
    }
    if (state.show_native_start) {
        const int top_y = lay.top_total_h;
        const int bot_h = lay.bottom_h;
        const float area_h = std::max<float>(240.0f, static_cast<float>(h - top_y - bot_h));
        const int cols = NormalizeStartGridCols(state.start_grid_cols);
        const float vp_w = std::max<float>(320.0f, static_cast<float>(w - left_w_px));
        const float max_cw = std::min<float>((cols == 5 ? 800.0f : 660.0f) * s, vp_w - 48.0f * s);
        const float cx_mid = static_cast<float>(left_w_px) + vp_w * 0.5f;
        const float left_x = cx_mid - max_cw * 0.5f;
        const int ql_n = state.quick_links ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
        const bool show_add = (ql_n < kMaxStartQuickLinks);
        const float content_h = ComputeStartPageContentHeight(ql_n, show_add, s, cols);
        const float base_y = static_cast<float>(top_y) + std::max<float>(20.0f * s, (area_h - content_h) * 0.40f);

        // Design 3: Wide frosted rounded search bar with soft accent glow (below logo + title)
        const float sb_w = std::min<float>(580.0f * s, max_cw);
        const float sb_x = cx_mid - sb_w * 0.5f;
        const float sb_y = base_y + 136.0f * s;
        m_hits.push_back({HitKind::StartSearch, -1, D2D1::RectF(sb_x, sb_y, sb_x + sb_w, sb_y + 50.0f * s)});

        if (!state.is_dragging_ql && (m_lastQlLayoutW != w || m_lastQlLayoutH != h || m_qlAnimPos.size() > 32)) {
            m_qlAnimPos.clear();
            m_lastQlLayoutW = w;
            m_lastQlLayoutH = h;
            m_lastQlGridCols = cols;
        }
        // Design 3: Up to 16 Horizontal Frosted Shortcut Pills (4 or 5 cols) with 2D spring drag
        const float grid_y = sb_y + 82.0f * s;
        const float gap = 14.0f * s;
        const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float card_h = 54.0f * s;
        for (int i = 0; i < ql_n; ++i) {
            const auto& ql = (*state.quick_links)[static_cast<size_t>(i)];
            m_qlKeyScratch.clear();
            m_qlKeyScratch.reserve(ql.url.size() + 1 + ql.title.size());
            m_qlKeyScratch.append(ql.url);
            m_qlKeyScratch.push_back(L'\t');
            m_qlKeyScratch.append(ql.title);
            const std::wstring& key = m_qlKeyScratch;
            const int row = i / cols;
            const int col = i % cols;
            float cx = left_x + static_cast<float>(col) * (card_w + gap);
            float cy = grid_y + static_cast<float>(row) * (card_h + gap);
            if (state.is_dragging_ql && state.drag_ql_index == i && state.drag_ql_x >= 0.0f) {
                cx = std::clamp(state.drag_ql_x, static_cast<float>(left_w_px) + 8.0f * s,
                                std::max<float>(static_cast<float>(left_w_px) + 8.0f * s, static_cast<float>(w) - card_w - 8.0f * s));
                cy = std::clamp(state.drag_ql_y, static_cast<float>(top_y) + 8.0f * s,
                                std::max<float>(static_cast<float>(top_y) + 8.0f * s, static_cast<float>(h - bot_h) - card_h - 8.0f * s));
                m_qlAnimPos[key] = {cx, cy};
            } else {
                auto it = m_qlAnimPos.find(key);
                if (it != m_qlAnimPos.end()) {
                    cx = it->second.x;
                    cy = it->second.y;
                } else {
                    m_qlAnimPos[key] = {cx, cy};
                }
            }
            m_hits.push_back({HitKind::StartQuickLink, i, D2D1::RectF(cx, cy, cx + card_w, cy + card_h)});
        }
        if (show_add) {
            const int add_slot = ql_n;
            const int add_row = add_slot / cols;
            const int add_col = add_slot % cols;
            const float ax = left_x + static_cast<float>(add_col) * (card_w + gap);
            const float ay = grid_y + static_cast<float>(add_row) * (card_h + gap);
            m_hits.push_back({HitKind::StartAddQuickLink, -1, D2D1::RectF(ax, ay, ax + card_w, ay + card_h)});
        }
    }
    m_hitsDirty = false;
}


int ChromeRenderer::QuickLinkDropIndexForPoint(const ChromeRenderState& state, float px, float py) const {
    if (!state.show_native_start || !state.quick_links) return -1;
    const int ql_n = std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size()));
    if (ql_n <= 1) return -1;
    const float s = m_metrics.scale;
    const ChromeLayoutResult lay = ComputeLayout(state);
    const int top_y = lay.top_total_h;
    const int bot_h = lay.bottom_h;
    const int left_w_px = lay.left_rail_w;
    const float area_h = std::max<float>(240.0f, static_cast<float>(state.height - top_y - bot_h));
    const float vp_w = std::max<float>(320.0f, static_cast<float>(state.width - left_w_px));
    const int cols = NormalizeStartGridCols(state.start_grid_cols);
    const float max_cw = std::min<float>((cols == 5 ? 800.0f : 660.0f) * s, vp_w - 48.0f * s);
    const float cx_mid = static_cast<float>(left_w_px) + vp_w * 0.5f;
    const float left_x = cx_mid - max_cw * 0.5f;
    const bool show_add = (ql_n < kMaxStartQuickLinks);
    const float content_h = ComputeStartPageContentHeight(ql_n, show_add, s, cols);
    const float base_y = static_cast<float>(top_y) + std::max<float>(20.0f * s, (area_h - content_h) * 0.40f);
    const float grid_y = base_y + 218.0f * s;
    const float gap = 14.0f * s;
    const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    const float card_h = 54.0f * s;
    const float probe_x = (state.is_dragging_ql && state.drag_ql_x >= 0.0f) ? (state.drag_ql_x + card_w * 0.5f) : px;
    const float probe_y = (state.is_dragging_ql && state.drag_ql_y >= 0.0f) ? (state.drag_ql_y + card_h * 0.5f) : py;
    return ComputeQuickLinkDropIndex(probe_x, probe_y, left_x, grid_y, card_w, card_h, gap, cols, ql_n);
}

HitRegion ChromeRenderer::HitTestPoint(float px, float py) const {
    for (const auto& h : m_hits) {
        if (px >= h.rect.left && px <= h.rect.right && py >= h.rect.top && py <= h.rect.bottom) {
            return h;
        }
    }
    // Forgive tiny 4px gaps around tabs so clicks on tab edges never fall through to HTCAPTION
    const float pad = 4.0f * m_metrics.scale;
    for (const auto& h : m_hits) {
        if (h.kind == HitKind::Tab &&
            px >= h.rect.left - pad && px <= h.rect.right + pad &&
            py >= h.rect.top - pad && py <= h.rect.bottom + pad) {
            return h;
        }
    }
    return {};
}


int ChromeRenderer::TabDropIndexForPoint(const ChromeRenderState& state, float px, float py) const {
    if (!state.tabs) return -1;
    const int tab_count = static_cast<int>(state.tabs->Tabs().size());
    if (tab_count <= 1) return -1;
    const float s = m_metrics.scale;
    const int w = std::max<int>(320, state.width);
    const int h = std::max<int>(200, state.height);
    const ChromeLayoutResult lay = ComputeLayout(state);

    if (state.vertical_tabs_enabled) {
        const float lw = static_cast<float>(lay.left_rail_w);
        const bool compact_rail = state.sidebar_collapsed || (lw < 140.0f * s);
        const float hdr_y = static_cast<float>(lay.rail_top_y) + 8.0f * s;
        const float hdr_h = 26.0f * s;
        float list_top = compact_rail ? (hdr_y + hdr_h + 8.0f * s) : (hdr_y + hdr_h + 38.0f * s);
        const std::string filter_u8 = Trim(WideToUtf8(state.vert_tab_filter));
        if (!compact_rail && filter_u8.empty()) {
            int pinned_cnt = 0;
            for (const auto& t : state.tabs->Tabs()) {
                if (t && t->is_pinned) ++pinned_cnt;
            }
            if (pinned_cnt > 0) {
                const int rows = (pinned_cnt + 3) / 4;
                list_top += static_cast<float>(rows) * (32.0f * s + 4.0f * s) + 6.0f * s;
            }
        }
        float vy = list_top - state.vert_tab_scroll_y;
        const float row_h = 34.0f * s;
        const float row_gap = 4.0f * s;
        int best = -1;
        for (int i = 0; i < tab_count; ++i) {
            const auto& tab = state.tabs->Tabs()[static_cast<size_t>(i)];
            if (!tab) continue;
            if (!compact_rail && filter_u8.empty() && tab->is_pinned) continue;
            if (!filter_u8.empty() && !MatchesTabFilter(WideToUtf8(tab->title), WideToUtf8(tab->url), filter_u8)) continue;
            const float top = vy;
            const float bot = vy + row_h + row_gap;
            vy = bot;
            const float v_probe = (state.is_dragging_tab && state.drag_tab_y >= 0.0f) ? (state.drag_tab_y + row_h * 0.5f) : py;
            if (v_probe >= top && v_probe < bot) {
                if (state.is_dragging_tab && state.drag_tab_index >= 0 && state.drag_tab_index != i) {
                    const float bound = (i > state.drag_tab_index) ? top : bot;
                    return ApplyDragSwapHysteresis(state.drag_tab_index, i, v_probe, bound, std::clamp(row_h * 0.16f, 5.0f * s, 10.0f * s));
                }
                return i;
            }
            if (v_probe < top && best == -1) return i;
            best = i;
        }
        return best;
    }

    const float win_w = static_cast<float>(m_metrics.win_btn_w);
    const float strip_left = 8.0f * s;
    const float strip_right_limit = static_cast<float>(w) - win_w * 3.0f - 40.0f * s;
    const float strip_avail = std::max<float>(120.0f, strip_right_limit - strip_left);
    int pinned_count = 0, normal_count = 0;
    const int active_idx = state.tabs->ActiveIndex();
    const int split_idx = state.tabs->SplitTabIndex();
    for (int i = 0; i < tab_count; ++i) {
        const auto& t = state.tabs->Tabs()[static_cast<size_t>(i)];
        if (!t) continue;
        const bool collapsed = !t->group_name.empty() && state.tabs->IsGroupCollapsed(t->group_name) &&
                               (i != active_idx) && (i != split_idx);
        if (collapsed) continue;
        if (t->is_pinned) ++pinned_count;
        else ++normal_count;
    }
    const float pinned_total = static_cast<float>(pinned_count * m_metrics.pinned_tab_w);
    const float normal_avail = std::max<float>(0.0f, strip_avail - pinned_total);
    const float normal_w = normal_count > 0
        ? std::clamp(normal_avail / static_cast<float>(normal_count),
                     static_cast<float>(m_metrics.tab_min_w),
                     static_cast<float>(m_metrics.tab_max_w))
        : static_cast<float>(m_metrics.tab_max_w);

    float probe_x = px;
    if (state.is_dragging_tab && state.drag_tab_x >= 0.0f &&
        state.drag_tab_index >= 0 && state.drag_tab_index < tab_count &&
        state.tabs->Tabs()[static_cast<size_t>(state.drag_tab_index)]) {
        const bool drag_pin = state.tabs->Tabs()[static_cast<size_t>(state.drag_tab_index)]->is_pinned;
        const float drag_tw = drag_pin ? static_cast<float>(m_metrics.pinned_tab_w) : normal_w;
        probe_x = state.drag_tab_x + drag_tw * 0.5f;
    }

    float x = strip_left - state.tab_scroll_x;
    std::wstring prev_group;
    int last_visible = -1;
    for (int i = 0; i < tab_count; ++i) {
        const auto& tab = state.tabs->Tabs()[static_cast<size_t>(i)];
        if (!tab) continue;
        if (!tab->group_name.empty() && tab->group_name != prev_group) {
            const float gw = std::clamp(static_cast<float>(tab->group_name.size()) * 7.2f * s + 18.0f * s, 44.0f * s, 92.0f * s);
            x += gw + 4.0f * s;
        }
        prev_group = tab->group_name;
        const bool collapsed = !tab->group_name.empty() && state.tabs->IsGroupCollapsed(tab->group_name) &&
                               (i != active_idx) && (i != split_idx);
        if (collapsed) continue;
        const float tw = tab->is_pinned ? static_cast<float>(m_metrics.pinned_tab_w) : normal_w;
        if (probe_x < x + tw) {
            int cand = i;
            if (state.drag_tab_index >= 0 && state.drag_tab_index < tab_count) {
                const bool drag_pinned = state.tabs->Tabs()[static_cast<size_t>(state.drag_tab_index)]->is_pinned;
                cand = ClampTabDragTargetIndex(state.drag_tab_index, i, tab_count, pinned_count, drag_pinned);
                if (state.is_dragging_tab && cand != state.drag_tab_index) {
                    const float bound = (cand > state.drag_tab_index) ? x : (x + tw);
                    const float dz = std::clamp(tw * 0.14f, 8.0f * s, 22.0f * s);
                    cand = ApplyDragSwapHysteresis(state.drag_tab_index, cand, probe_x, bound, dz);
                }
            }
            return cand;
        }
        x += tw;
        last_visible = i;
    }
    (void)h;
    if (last_visible >= 0 && state.drag_tab_index >= 0 && state.drag_tab_index < tab_count) {
        const bool drag_pinned = state.tabs->Tabs()[static_cast<size_t>(state.drag_tab_index)]->is_pinned;
        return ClampTabDragTargetIndex(state.drag_tab_index, last_visible, tab_count, pinned_count, drag_pinned);
    }
    return last_visible;
}

const wchar_t* ChromeRenderer::TooltipForHit(HitKind kind) const {
    switch (kind) {
        case HitKind::Back: return L"Back (Alt+Left)";
        case HitKind::Forward: return L"Forward (Alt+Right)";
        case HitKind::Reload: return L"Reload / Stop (F5)";
        case HitKind::Home: return L"Start Page";
        case HitKind::ShieldToggle: return L"BrowseBai Ad & Tracker Shield (Click to toggle for this site)";
        case HitKind::TabGroupPill: return L"Tab Group (Click to collapse / expand)";
        case HitKind::SplitDivider: return L"Drag to resize Split View";
        case HitKind::StartSearch: return L"Search or enter URL (Ctrl+L)";
        case HitKind::StartAddQuickLink: return L"Add a custom Quick Link";
        case HitKind::NewTab: return L"New Tab (Ctrl+T)";
        case HitKind::TabScrollLeft: return L"Scroll Tabs Left";
        case HitKind::TabScrollRight: return L"Scroll Tabs Right";
        case HitKind::SidebarCollapse: return L"Collapse / Expand Vertical Sidebar";
        case HitKind::TabClose: return L"Close Tab (Ctrl+W)";
        case HitKind::TabMute: return L"Mute / Unmute Tab";
        case HitKind::ZoomReset: return L"Reset Zoom (Ctrl+0)";
        case HitKind::Bookmark: return L"Bookmark Page (Ctrl+D)";
        case HitKind::Downloads: return L"Downloads (Ctrl+J)";
        case HitKind::Extensions: return L"Extensions & Store";
        case HitKind::AppMenu: return L"BrowseBai Menu (Tabs, Zoom, Print, Tools, Settings)";
        case HitKind::Minimize: return L"Minimize";
        case HitKind::Maximize: return L"Maximize / Restore";
        case HitKind::Close: return L"Close BrowseBai";
        default: return L"";
    }
}

ID2D1Bitmap* ChromeRenderer::GetOrUploadFavicon(int tab_id, const TabFavicon& fav) {
    if (!m_rt || fav.width == 0 || fav.height == 0 || fav.bgra.empty()) return nullptr;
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
    if (!m_rt || badge.icon_w == 0 || badge.icon_h == 0 || badge.icon_bgra.empty()) return nullptr;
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
    if (!m_rt || badge.icon_w == 0 || badge.icon_h == 0 || badge.icon_bgra.empty()) return nullptr;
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

ID2D1Bitmap* ChromeRenderer::GetOrLoadBrandLogo() {
    if (m_brandLogoBitmap) return m_brandLogoBitmap.Get();
    if (m_brandLogoAttempted || !m_rt) return nullptr;
    m_brandLogoAttempted = true;

    HICON hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, 128, 128, LR_DEFAULTCOLOR));
    if (!hIcon) return nullptr;

    ComPtr<IWICImagingFactory> wic;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
        ComPtr<IWICBitmap> wic_bmp;
        if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon, &wic_bmp)) && wic_bmp) {
            ComPtr<IWICFormatConverter> conv;
            if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv &&
                SUCCEEDED(conv->Initialize(wic_bmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                           WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                UINT w = 0, h = 0;
                if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0) {
                    const UINT stride = w * 4;
                    std::vector<uint8_t> pixels(static_cast<size_t>(stride) * h);
                    if (SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
                        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
                        m_rt->CreateBitmap(D2D1::SizeU(w, h), pixels.data(), stride, props, m_brandLogoBitmap.GetAddressOf());
                    }
                }
            }
        }
    }
    DestroyIcon(hIcon);
    return m_brandLogoBitmap.Get();
}

ID2D1Bitmap* ChromeRenderer::GetOrLoadStartWallpaper(const std::wstring& path) {
    if (path.empty()) {
        m_startWallpaperBitmap.Reset();
        m_loadedWallpaperPath.clear();
        m_wallpaperAttempted = false;
        return nullptr;
    }
    if (path != m_loadedWallpaperPath) {
        m_startWallpaperBitmap.Reset();
        m_loadedWallpaperPath = path;
        m_wallpaperAttempted = false;
    }
    if (m_startWallpaperBitmap) return m_startWallpaperBitmap.Get();
    if (m_wallpaperAttempted || !m_rt) return nullptr;
    m_wallpaperAttempted = true;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return nullptr;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT ow = 0, oh = 0;
    if (FAILED(frame->GetSize(&ow, &oh)) || ow == 0 || oh == 0) return nullptr;

    ComPtr<IWICBitmapSource> src = frame;
    constexpr UINT kMaxDim = 2560;
    if (ow > kMaxDim || oh > kMaxDim) {
        const double ratio = std::min<double>(static_cast<double>(kMaxDim) / ow, static_cast<double>(kMaxDim) / oh);
        const UINT nw = std::max<UINT>(1, static_cast<UINT>(std::lround(ow * ratio)));
        const UINT nh = std::max<UINT>(1, static_cast<UINT>(std::lround(oh * ratio)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), nw, nh, WICBitmapInterpolationModeFant))) {
            src = scaler;
            ow = nw;
            oh = nh;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return nullptr;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    const UINT stride = ow * 4;
    std::vector<uint8_t> pixels(static_cast<size_t>(stride) * oh);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return nullptr;
    }
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    m_rt->CreateBitmap(D2D1::SizeU(ow, oh), pixels.data(), stride, props, m_startWallpaperBitmap.GetAddressOf());
    return m_startWallpaperBitmap.Get();
}

void ChromeRenderer::DrawSecurityIcon(UrlSecurityKind sec, const D2D1_RECT_F& r) {
    const float s = m_metrics.scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    if (sec == UrlSecurityKind::SecureHttps) {
        // Green padlock
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 4.0f * s, cy - 0.5f * s, cx + 4.0f * s, cy + 5.0f * s), 1.5f * s, 1.5f * s),
            m_brOk.Get(), 1.4f * s);
        m_rt->DrawEllipse(D2D1::Ellipse({cx, cy - 2.0f * s}, 2.4f * s, 2.6f * s), m_brOk.Get(), 1.3f * s);
    } else if (sec == UrlSecurityKind::InsecureHttp) {
        // Amber warning triangle
        m_rt->DrawLine({cx, cy - 5.0f * s}, {cx + 5.0f * s, cy + 4.5f * s}, m_brWarn.Get(), 1.4f * s);
        m_rt->DrawLine({cx + 5.0f * s, cy + 4.5f * s}, {cx - 5.0f * s, cy + 4.5f * s}, m_brWarn.Get(), 1.4f * s);
        m_rt->DrawLine({cx - 5.0f * s, cy + 4.5f * s}, {cx, cy - 5.0f * s}, m_brWarn.Get(), 1.4f * s);
    } else {
        // Subtle search / internal ring
        m_rt->DrawEllipse(D2D1::Ellipse({cx - 1.0f * s, cy - 1.0f * s}, 3.6f * s, 3.6f * s), m_brMuted.Get(), 1.3f * s);
        m_rt->DrawLine({cx + 1.8f * s, cy + 1.8f * s}, {cx + 4.6f * s, cy + 4.6f * s}, m_brMuted.Get(), 1.4f * s);
    }
}

void ChromeRenderer::DrawShieldBadge(const D2D1_RECT_F& r, bool enabled, int blocked_count, bool hovered) {
    const float s = m_metrics.scale;
    if (hovered) {
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f * s, 6.0f * s), m_brTabActive.Get());
    }
    const float sx = r.left + 12.0f * s;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1Brush* fg = enabled ? m_brAccent.Get() : m_brMuted.Get();
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    // Clean original geometric shield outline
    m_rt->DrawLine({sx, cy - 5.6f * s}, {sx + 5.0f * s, cy - 3.2f * s}, fg, 1.4f * s, st);
    m_rt->DrawLine({sx + 5.0f * s, cy - 3.2f * s}, {sx + 4.2f * s, cy + 1.8f * s}, fg, 1.4f * s, st);
    m_rt->DrawLine({sx + 4.2f * s, cy + 1.8f * s}, {sx, cy + 5.6f * s}, fg, 1.4f * s, st);
    m_rt->DrawLine({sx, cy + 5.6f * s}, {sx - 4.2f * s, cy + 1.8f * s}, fg, 1.4f * s, st);
    m_rt->DrawLine({sx - 4.2f * s, cy + 1.8f * s}, {sx - 5.0f * s, cy - 3.2f * s}, fg, 1.4f * s, st);
    m_rt->DrawLine({sx - 5.0f * s, cy - 3.2f * s}, {sx, cy - 5.6f * s}, fg, 1.4f * s, st);
    if (!enabled) {
        m_rt->DrawLine({sx - 4.8f * s, cy - 4.8f * s}, {sx + 4.8f * s, cy + 4.8f * s}, m_brDanger.Get(), 1.5f * s, st);
    } else {
        m_rt->FillEllipse(D2D1::Ellipse({sx, cy}, 1.5f * s, 1.5f * s), m_brOk.Get());
    }

    if (blocked_count > 0 && m_badgeFormat) {
        wchar_t cnt_buf[16];
        const int cnt_len = (blocked_count > 99)
            ? std::swprintf(cnt_buf, 16, L"99+")
            : std::swprintf(cnt_buf, 16, L"%d", blocked_count);
        if (cnt_len > 0) m_rt->DrawTextW(cnt_buf, static_cast<UINT32>(cnt_len), m_badgeFormat.Get(),
                              D2D1::RectF(sx + 6.0f * s, r.top, r.right - 2.0f * s, r.bottom),
                              enabled ? m_brAccent.Get() : m_brMuted.Get());
    }
}

void ChromeRenderer::DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush, bool state_flag) {
    const float s = m_metrics.scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    if (kind == HitKind::Back) {
        // Stemmed left arrow with rounded caps
        m_rt->DrawLine({cx - 5.2f * s, cy}, {cx + 5.2f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.2f * s, cy}, {cx - 0.8f * s, cy - 4.4f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.2f * s, cy}, {cx - 0.8f * s, cy + 4.4f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::Forward) {
        // Stemmed right arrow with rounded caps
        m_rt->DrawLine({cx - 5.2f * s, cy}, {cx + 5.2f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 5.2f * s, cy}, {cx + 0.8f * s, cy - 4.4f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 5.2f * s, cy}, {cx + 0.8f * s, cy + 4.4f * s}, brush, 1.55f * s, st);

    } else if (kind == HitKind::Reload) {
        if (state_flag) {
            m_rt->DrawLine({cx - 4.2f * s, cy - 4.2f * s}, {cx + 4.2f * s, cy + 4.2f * s}, brush, 1.6f * s, st);
            m_rt->DrawLine({cx + 4.2f * s, cy - 4.2f * s}, {cx - 4.2f * s, cy + 4.2f * s}, brush, 1.6f * s, st);
        } else {
            D2D1_MATRIX_3X2_F prev_xf{};
            m_rt->GetTransform(&prev_xf);
            m_rt->SetTransform((D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(cx, cy)) * prev_xf);
            if (m_reloadArc) m_rt->DrawGeometry(m_reloadArc.Get(), brush, 1.55f, st);
            m_rt->DrawLine({2.0f, -5.0f}, {5.6f, -5.6f}, brush, 1.55f, st);
            m_rt->DrawLine({5.6f, -5.6f}, {5.2f, -2.0f}, brush, 1.55f, st);
            m_rt->SetTransform(prev_xf);
        }
    } else if (kind == HitKind::Home) {
        m_rt->DrawLine({cx, cy - 5.8f * s}, {cx - 6.2f * s, cy - 0.8f * s}, brush, 1.5f * s, st);
        m_rt->DrawLine({cx, cy - 5.8f * s}, {cx + 6.2f * s, cy - 0.8f * s}, brush, 1.5f * s, st);
        m_rt->DrawLine({cx - 4.5f * s, cy - 0.6f * s}, {cx - 4.5f * s, cy + 5.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 4.5f * s, cy - 0.6f * s}, {cx + 4.5f * s, cy + 5.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx - 4.5f * s, cy + 5.4f * s}, {cx + 4.5f * s, cy + 5.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx, cy + 2.0f * s}, {cx, cy + 5.2f * s}, m_brAccent.Get(), 1.5f * s, st);
    } else if (kind == HitKind::NewTab) {
        m_rt->DrawLine({cx - 4.8f * s, cy}, {cx + 4.8f * s, cy}, brush, 1.6f * s, st);
        m_rt->DrawLine({cx, cy - 4.8f * s}, {cx, cy + 4.8f * s}, brush, 1.6f * s, st);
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
        // Down arrow into open U-shaped tray
        m_rt->DrawLine({cx, cy - 5.8f * s}, {cx, cy + 1.4f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 3.2f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 3.2f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.6f * s, cy + 2.4f * s}, {cx - 5.6f * s, cy + 5.5f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.6f * s, cy + 5.5f * s}, {cx + 5.6f * s, cy + 5.5f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 5.6f * s, cy + 5.5f * s}, {cx + 5.6f * s, cy + 2.4f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::Extensions) {
        // Classic puzzle piece outline with accent tabs
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.4f * s, cy - 2.8f * s, cx + 2.6f * s, cy + 5.4f * s), 1.5f * s, 1.5f * s), brush, 1.45f * s, st);
        m_rt->DrawEllipse(D2D1::Ellipse({cx - 1.4f * s, cy - 4.5f * s}, 1.85f * s, 1.85f * s), m_brAccent.Get(), 1.45f * s, st);
        m_rt->DrawEllipse(D2D1::Ellipse({cx + 4.3f * s, cy + 1.3f * s}, 1.85f * s, 1.85f * s), m_brAccent.Get(), 1.45f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brAccent.Get());
        }
    } else if (kind == HitKind::AppMenu) {
        // Clean 3 equal horizontal bars with crisp contrast
        m_rt->DrawLine({cx - 6.0f * s, cy - 4.2f * s}, {cx + 6.0f * s, cy - 4.2f * s}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx - 6.0f * s, cy}, {cx + 6.0f * s, cy}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx - 6.0f * s, cy + 4.2f * s}, {cx + 6.0f * s, cy + 4.2f * s}, brush, 1.7f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brOk.Get());
        }
    }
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
        }
    }
    BitBlt(paint_dc, 0, dest_y, w, strip_h, strip.dc, 0, 0, SRCCOPY);
}

void ChromeRenderer::Paint(HDC paint_dc, const ChromeRenderState& state, const RECT* dirty_rc) {
    if (state.is_fullscreen) return;
    if (m_hitsDirty) RebuildHitRegions(state);

    const float s = m_metrics.scale;
    const int w = state.width;
    const int h = state.height;
    const float wf = static_cast<float>(w);
    const ChromeLayoutResult lay = ComputeLayout(state);
    const float tab_h = static_cast<float>(lay.tab_bar_h);
    const float chrome_h = static_cast<float>(lay.nav_bar_y + lay.nav_bar_h);
    const int top_h = lay.top_total_h;
    const auto* active_tab = state.tabs ? state.tabs->ActiveTab() : nullptr;

    if (!EnsureRenderTarget(w, h)) return;

    auto draw_top = [&]() {
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x121826));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), m_brDynamic.Get());
        }

        // Design 3: Frosted elevated nav bar with subtle top glass highlight
        m_rt->FillRectangle(D2D1::RectF(0, tab_h, wf, chrome_h), m_brNav.Get());
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.08f));
            m_rt->DrawLine({0, tab_h + 0.5f}, {wf, tab_h + 0.5f}, m_brDynamic.Get(), 1.0f);
        }
        m_rt->DrawLine({0, chrome_h - 0.5f}, {wf, chrome_h - 0.5f}, m_brPillBorder.Get(), 1.0f);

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

        // URL bar pill + HTTPS lock icon + crisp 1.5px accent focus ring
        const float pill_left = lay.url_pill.left;
        const float pill_right = lay.url_pill.right;
        const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
            D2D1::RectF(pill_left, lay.url_pill.top, pill_right, lay.url_pill.bottom), 14.0f * s, 14.0f * s);
        m_rt->FillRoundedRectangle(pill, m_brPill.Get());
        ID2D1Brush* pill_border = (active_tab && active_tab->is_private)
            ? m_brPrivate.Get()
            : (state.url_focused ? m_brAccent.Get() : m_brPillBorder.Get());
        m_rt->DrawRoundedRectangle(pill, pill_border, state.url_focused ? 1.5f : 1.0f);

        DrawSecurityIcon(state.url_security,
                         D2D1::RectF(pill_left + 8.0f * s, lay.url_pill.top, pill_left + 28.0f * s, lay.url_pill.bottom));

        // Unfocused URL domain highlighting (cached split & drawing effects)
        if (!state.url_focused && !state.show_native_start && !state.active_url_text.empty() && m_textFormat && m_dwrite) {
            if (m_cachedUrlText != state.active_url_text) {
                m_cachedUrlText = state.active_url_text;
                const auto parts = SplitUrlForDomainHighlight(WideToUtf8(state.active_url_text));
                m_cachedUrlPrefLen = static_cast<UINT32>(Utf8ToWide(parts.prefix).size());
                m_cachedUrlDomLen = static_cast<UINT32>(Utf8ToWide(parts.domain).size());
                m_cachedUrlLayoutPtr = nullptr;
            }
            const float tx_l = lay.url_edit.left;
            const float tx_r = lay.url_edit.right;
            const float tx_w = std::max<float>(20.0f, tx_r - tx_l);
            const float tx_h = lay.url_pill.Height();
            if (IDWriteTextLayout* ul = GetOrCreateTextLayout(state.active_url_text, m_textFormat.Get(), tx_w, tx_h)) {
                if (ul != m_cachedUrlLayoutPtr) {
                    const UINT32 total_len = static_cast<UINT32>(state.active_url_text.size());
                    if (m_cachedUrlPrefLen > 0) ul->SetDrawingEffect(m_brMuted.Get(), {0, m_cachedUrlPrefLen});
                    if (m_cachedUrlDomLen > 0) ul->SetDrawingEffect(m_brText.Get(), {m_cachedUrlPrefLen, m_cachedUrlDomLen});
                    if (m_cachedUrlPrefLen + m_cachedUrlDomLen < total_len) {
                        ul->SetDrawingEffect(m_brMuted.Get(), {m_cachedUrlPrefLen + m_cachedUrlDomLen, total_len - (m_cachedUrlPrefLen + m_cachedUrlDomLen)});
                    }
                    m_cachedUrlLayoutPtr = ul;
                }
                m_rt->DrawTextLayout({tx_l, lay.url_pill.top}, ul, m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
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
            m_rt->FillRectangle(D2D1::RectF(bar_l, by1, wf, by2), m_brNav.Get());
            m_rt->DrawLine({bar_l, SnapHalfPx(by2 - 1.0f)}, {wf, SnapHalfPx(by2 - 1.0f)}, m_brPillBorder.Get(), 1.0f);
            if ((!state.bookmarks || state.bookmarks->empty()) && m_textFormat) {
                m_rt->DrawTextW(L"Bookmarks Bar (Ctrl+D to bookmark any page, Ctrl+Shift+B to hide)", 64,
                                      m_textFormat.Get(), D2D1::RectF(bar_l + 12.0f * s, by1, wf - 12.0f * s, by2), m_brMuted.Get());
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
                const std::wstring umsg = state.update_stage_text.empty()
                    ? (L"Updating BrowseBai " + state.update_tag + L"...")
                    : state.update_stage_text;
                if (m_textFormat) {
                    const float msg_l = bar_l + 28.0f * s;
                    const float msg_w = std::max<float>(20.0f, tr_l - msg_l - 12.0f * s);
                    if (IDWriteTextLayout* utl = GetOrCreateTextLayout(umsg, m_textFormat.Get(), msg_w, uy2 - uy1)) {
                        m_rt->DrawTextLayout({msg_l, uy1}, utl, m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    } else {
                        m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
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
                std::wstring umsg = !state.update_error_text.empty()
                    ? (L"Update failed: " + state.update_error_text)
                    : (L"New BrowseBai update available: " + state.update_tag + L"  (SHA-256 verified)");
                if (m_textFormat) {
                    m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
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
                m_rt->DrawTextW(state.perm_prompt_text.c_str(), static_cast<UINT32>(state.perm_prompt_text.size()),
                                      m_textFormat.Get(), D2D1::RectF(bar_l + 14.0f * s, ry1, wf - 246.0f * s, ry2), m_brText.Get());
            }
        }

        // Auto-detected extension prompt banner
        if (state.has_prompt_bar && state.detected_extensions && !state.detected_extensions->empty()) {
            const float py1 = static_cast<float>(lay.prompt_bar_y);
            const float py2 = py1 + static_cast<float>(lay.prompt_bar_h);
            m_rt->FillRectangle(D2D1::RectF(bar_l, py1, wf, py2), m_brPromptBg.Get());
            m_rt->DrawLine({bar_l, SnapHalfPx(py2 - 1.0f)}, {wf, SnapHalfPx(py2 - 1.0f)}, m_brAccent.Get(), 1.0f);
            const auto& first = state.detected_extensions->front();
            std::wstring msg = L"Extension detected (" + Utf8ToWide(first.source) + L"): " + Utf8ToWide(first.name);
            if (state.detected_extensions->size() > 1) {
                msg += L"  (+" + std::to_wstring(state.detected_extensions->size() - 1) + L" more)";
            }
            if (m_textFormat) {
                m_rt->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_textFormat.Get(),
                                      D2D1::RectF(bar_l + 14.0f * s, py1, wf - 246.0f * s, py2), m_brText.Get());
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
                    // Design 3: Clean Frosted Glass active tab pill with glass rim & subtle bottom accent bar
                    const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                    m_rt->FillRoundedRectangle(trr, m_brTabActive.Get());
                    const bool is_dragged = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                    if (is_dragged && m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x020617u, 0.42f));
                        m_rt->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(hreg.rect.left - 1.5f * s, hreg.rect.top + 1.5f * s,
                                                          hreg.rect.right + 1.5f * s, hreg.rect.bottom + 3.0f * s),
                                              10.0f * s, 10.0f * s),
                            m_brDynamic.Get());
                        m_rt->FillRoundedRectangle(trr, m_brTabActive.Get());
                    }
                    m_rt->DrawRoundedRectangle(trr, is_dragged ? m_brAccent.Get() : (tab->is_private ? m_brPrivate.Get() : m_brPillBorder.Get()), is_dragged ? 1.5f : 1.1f);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.12f));
                        m_rt->DrawLine({hreg.rect.left + 10.0f * s, hreg.rect.top + 0.8f},
                                       {hreg.rect.right - 10.0f * s, hreg.rect.top + 0.8f}, m_brDynamic.Get(), 1.0f);
                    }
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(hreg.rect.left + 14.0f * s, hreg.rect.bottom - 2.2f * s,
                                        hreg.rect.right - 14.0f * s, hreg.rect.bottom),
                            1.1f * s, 1.1f * s),
                        tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                    if (state.is_dragging_tab && state.drag_tab_index == hreg.index) {
                        m_rt->FillRoundedRectangle(
                            D2D1::RoundedRect(
                                D2D1::RectF(hreg.rect.left - 3.0f * s, hreg.rect.top + 3.0f * s,
                                            hreg.rect.left - 0.5f * s, hreg.rect.bottom - 3.0f * s),
                                1.2f * s, 1.2f * s),
                            m_brAccent.Get());
                    }
                } else {
                    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                    if (tab_hovered && m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x233046u, std::clamp(0.55f + 0.45f * m_hoverAlpha, 0.45f, 1.0f)));
                        m_rt->FillRoundedRectangle(rr, m_brDynamic.Get());
                        m_brDynamic->SetColor(D2D1::ColorF(0x455B7Au, std::clamp(0.45f + 0.55f * m_hoverAlpha, 0.35f, 1.0f)));
                        m_rt->DrawRoundedRectangle(rr, m_brDynamic.Get(), 1.0f);
                    } else {
                        m_rt->FillRoundedRectangle(rr, m_brTabHover.Get());
                        if (m_brDynamic) {
                            m_brDynamic->SetColor(D2D1::ColorF(0x2B3A52u, 0.45f));
                            m_rt->DrawRoundedRectangle(rr, m_brDynamic.Get(), 1.0f);
                            const bool next_is_active = (hreg.index + 1 == active_idx);
                            const bool next_is_hovered = ((state.hover.kind == HitKind::Tab || state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                                                          state.hover.index == hreg.index + 1);
                            if (!next_is_active && !next_is_hovered && hreg.index + 1 < static_cast<int>(state.tabs->Tabs().size())) {
                                const float div_x = SnapHalfPx(hreg.rect.right + 1.5f * s);
                                m_brDynamic->SetColor(D2D1::ColorF(0x334155u, 0.65f));
                                m_rt->DrawLine({div_x, hreg.rect.top + 6.0f * s}, {div_x, hreg.rect.bottom - 6.0f * s}, m_brDynamic.Get(), 1.0f);
                            }
                        }
                    }
                }

                // Favicon (if decoded)
                float text_left = hreg.rect.left + 10.0f * s;
                const float icon_sz = 15.0f * s;
                const float icon_y = (hreg.rect.top + hreg.rect.bottom - icon_sz) * 0.5f;
                if (ID2D1Bitmap* bmp = GetOrUploadFavicon(tab->id, tab->favicon)) {
                    const float ix = tab->is_pinned
                        ? ((hreg.rect.left + hreg.rect.right - icon_sz) * 0.5f)
                        : (hreg.rect.left + 8.0f * s);
                    m_rt->DrawBitmap(bmp, D2D1::RectF(ix, icon_y, ix + icon_sz, icon_y + icon_sz));
                    text_left = ix + icon_sz + 6.0f * s;
                } else if (tab->is_pinned) {
                    // Fallback single-letter badge for pinned tab without favicon
                    std::wstring ch = tab->title.empty() ? L"P" : tab->title.substr(0, 1);
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(ch.c_str(), 1, m_badgeFormat.Get(), hreg.rect,
                                              tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                    }
                }

                if (!tab->is_pinned && m_textFormat) {
                    const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 50.0f * s : 26.0f * s;
                    D2D1_RECT_F text_rc = D2D1::RectF(text_left, hreg.rect.top, hreg.rect.right - right_pad, hreg.rect.bottom);
                    m_scratchLabel.clear();
                    auto& label = m_scratchLabel;
                    if (!tab->group_name.empty() && tab->group_color != 0 && m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(tab->group_color));
                        m_rt->FillRectangle(D2D1::RectF(hreg.rect.left + 6.0f * s, hreg.rect.bottom - 2.0f * s, hreg.rect.right - 6.0f * s, hreg.rect.bottom), m_brDynamic.Get());
                    }
                    if (state.tabs->SplitTabIndex() == hreg.index) label += L"[Split] ";
                    if (tab->is_private) label += L"[P] ";
                    if (tab->is_suspended) label += L"[zZ] ";
                    label += tab->title;
                    IDWriteTextFormat* tfmt = (active && m_tabActiveFormat) ? m_tabActiveFormat.Get() : m_textFormat.Get();
                    const float tw = std::max<float>(4.0f, text_rc.right - text_rc.left);
                    const float th = std::max<float>(4.0f, text_rc.bottom - text_rc.top);
                    if (IDWriteTextLayout* tl = GetOrCreateTextLayout(label, tfmt, tw, th)) {
                        m_rt->DrawTextLayout({text_rc.left, text_rc.top}, tl, active ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        if (tw > 28.0f * s) {
                            DrawTabFadeMask(D2D1::RectF(text_rc.right - 14.0f * s, text_rc.top + 3.0f * s, text_rc.right, text_rc.bottom - 3.0f * s), active, tab_hovered);
                        }
                    } else {
                        m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), tfmt,
                                        text_rc, active ? m_brText.Get() : m_brMuted.Get());
                    }
                    if (tab->auto_refresh_sec > 0) {
                        m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.left + 6.0f * s, hreg.rect.top + 6.0f * s}, 2.4f * s, 2.4f * s), m_brAccent.Get());
                    }
                }
        };
        const HitRegion* dragged_tab_hreg = nullptr;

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
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabHover.Get());
                DrawGlyph(hreg.kind, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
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
                    m_rt->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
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
                const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s);
                if (pressed && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(kThemeTokens.pressed_bg));
                    m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                    m_rt->DrawRoundedRectangle(bpill, m_brPillBorder.Get(), 1.0f);
                } else if ((hovered && enabled) || flyout_open) {
                    m_rt->FillRoundedRectangle(bpill, m_brTabActive.Get());
                    m_rt->DrawRoundedRectangle(bpill, flyout_open ? m_brAccent.Get() : m_brPillBorder.Get(), flyout_open ? 1.25f : 1.0f);
                } else if (enabled && hreg.kind != HitKind::Bookmark && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x243146u, 0.45f));
                    m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                }
                bool flag = false;
                if (hreg.kind == HitKind::Bookmark) flag = state.active_bookmarked;
                else if (hreg.kind == HitKind::Reload) flag = (active_tab && active_tab->is_loading);
                else if (hreg.kind == HitKind::Extensions) flag = (state.detected_extensions && !state.detected_extensions->empty());
                else if (hreg.kind == HitKind::AppMenu) flag = state.update_available;
                if (hreg.kind == HitKind::Downloads && state.tabs && state.tabs->LatestDownload()) {
                    const auto* dl_top = state.tabs->LatestDownload();
                    const bool dl_active = (dl_top->status == DownloadStatus::InProgress || dl_top->status == DownloadStatus::Paused);
                    const bool dl_done = (dl_top->status == DownloadStatus::Completed);
                    D2D1_RECT_F icon_rc = hreg.rect;
                    if (dl_active) {
                        icon_rc.top -= 1.5f * s;
                        icon_rc.bottom -= 1.5f * s;
                    }
                    DrawGlyph(hreg.kind, icon_rc, dl_active ? m_brAccent.Get() : (enabled ? m_brText.Get() : m_brMuted.Get()), flag);
                    if (dl_active) {
                        const float frac = ComputeDownloadProgressFraction(dl_top->bytes_received, dl_top->total_bytes, false);
                        const float bx1 = hreg.rect.left + 5.0f * s;
                        const float bx2 = hreg.rect.right - 5.0f * s;
                        const float by2 = hreg.rect.bottom - 2.5f * s;
                        const float by1 = by2 - 2.5f * s;
                        const float track_w = std::max<float>(4.0f * s, bx2 - bx1);
                        if (m_brDynamic) {
                            m_brDynamic->SetColor(D2D1::ColorF(0x0F172Au, 0.90f));
                            m_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx1, by1, bx2, by2), 1.25f * s, 1.25f * s), m_brDynamic.Get());
                        }
                        const float fill_w = std::max<float>(3.0f * s, track_w * frac);
                        m_rt->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(bx1, by1, std::min<float>(bx2, bx1 + fill_w), by2), 1.25f * s, 1.25f * s),
                            dl_top->status == DownloadStatus::Paused ? m_brWarn.Get() : m_brAccent.Get());
                    } else if (dl_done) {
                        m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.right - 6.0f * s, hreg.rect.top + 6.0f * s}, 2.6f * s, 2.6f * s), m_brOk.Get());
                    }
                } else {
                    DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get(), flag);
                }

            } else if (hreg.kind == HitKind::BookmarkBarItem && state.bookmarks &&
                       hreg.index >= 0 && hreg.index < static_cast<int>(state.bookmarks->size())) {
                const auto& bm = (*state.bookmarks)[static_cast<size_t>(hreg.index)];
                if (hovered) {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabActive.Get());
                }
                const std::wstring& lbl = bm.title.empty() ? bm.url : bm.title;
                if (m_textFormat) {
                    const float bml = hreg.rect.left + 8.0f * s;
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
                        m_brDynamic->SetColor(D2D1::ColorF(pressed ? kThemeTokens.pressed_bg : kThemeTokens.hover_bg));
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
            } else if (hreg.kind == HitKind::ShieldToggle) {
                DrawShieldBadge(hreg.rect, state.shield_enabled, state.blocked_count, hovered);
                if (state.active_site_has_permissions && m_brOk) {
                    m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.left + 19.0f * s, hreg.rect.top + 7.5f * s}, 2.6f * s, 2.6f * s), m_brOk.Get());
                }
            } else if (hreg.kind == HitKind::TabGroupPill) {
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(hreg.color_rgb ? hreg.color_rgb : 0x818CF8u));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                    if (m_badgeFormat) {
                        const std::wstring& glbl = hreg.group_label.empty() ? hreg.group_name : hreg.group_label;
                        m_rt->DrawTextW(glbl.c_str(), static_cast<UINT32>(glbl.size()),
                                              m_badgeFormat.Get(), hreg.rect, m_brNav.Get());
                    }
                }
            } else if (hreg.kind == HitKind::PinnedExtension && state.pinned_extensions &&
                       hreg.index >= 0 && hreg.index < static_cast<int>(state.pinned_extensions->size())) {
                const auto& pe = (*state.pinned_extensions)[static_cast<size_t>(hreg.index)];
                const bool is_popup_active = (!state.active_ext_popup_id.empty() && state.active_ext_popup_id == pe.id);
                if (hovered || is_popup_active) {
                    const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s);
                    m_rt->FillRoundedRectangle(bpill, m_brTabActive.Get());
                    m_rt->DrawRoundedRectangle(bpill, is_popup_active ? m_brAccent.Get() : m_brPillBorder.Get(), is_popup_active ? 1.3f : 1.0f);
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
                if (hovered) {
                    const float cr = (hreg.rect.bottom - hreg.rect.top) * 0.5f;
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0xE11D48u, 0.85f));
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDynamic.Get());
                    } else {
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDanger.Get());
                    }
                }
                DrawGlyph(HitKind::TabClose, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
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
            m_brDynamic->SetColor(D2D1::ColorF(0x0F172Au, 0.94f));
            m_rt->FillRoundedRectangle(crr, m_brDynamic.Get());
            m_rt->DrawRoundedRectangle(crr, m_brAccent.Get(), 1.2f);
            m_rt->DrawTextW(L"Detach to new window", 20, m_badgeFormat.Get(), crr.rect, m_brAccent.Get());
        }
    };

    // Full-Height Left Vertical Tabs Sidebar (v2.3.0)
    const int left_w = lay.left_rail_w;
    const int rail_top_y = lay.rail_top_y;
    const int bot_h_for_start = lay.bottom_h;
    const int rail_h = std::max<int>(1, h - rail_top_y - bot_h_for_start);
    const int start_h = std::max<int>(1, h - top_h - bot_h_for_start);
    const int start_w = std::max<int>(1, w - left_w);
    const float swf = static_cast<float>(start_w);

    auto draw_left = [&]() {
        if (left_w <= 0) return;
        const float lwf = static_cast<float>(left_w);
        const float lhf = static_cast<float>(rail_h);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(kThemeTokens.rail_bg));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, lwf, lhf), m_brDynamic.Get());
        }
        m_rt->DrawLine({SnapHalfPx(lwf - 1.0f), 0.0f}, {SnapHalfPx(lwf - 1.0f), lhf}, m_brPillBorder.Get(), 1.0f);

        const bool compact_rail = state.sidebar_collapsed || (lwf < 140.0f * s);
        if (!compact_rail && m_badgeFormat) {
            m_rt->DrawTextW(L"TABS", 4, m_badgeFormat.Get(),
                            D2D1::RectF(12.0f * s, 10.0f * s, lwf - 40.0f * s, 34.0f * s), m_brMuted.Get());
        }
        if (!compact_rail) {
            const D2D1_ROUNDED_RECT fr = D2D1::RoundedRect(
                D2D1::RectF(8.0f * s, 42.0f * s, lwf - 8.0f * s, 68.0f * s), 8.0f * s, 8.0f * s);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(0x1E293Bu));
                m_rt->FillRoundedRectangle(fr, m_brDynamic.Get());
            }
            m_rt->DrawRoundedRectangle(fr, state.vert_filter_focused ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (state.vert_tab_filter.empty() && !state.vert_filter_focused && m_subFormat) {
                m_rt->DrawTextW(L"Filter tabs...", 14, m_subFormat.Get(),
                                D2D1::RectF(16.0f * s, 42.0f * s, lwf - 14.0f * s, 68.0f * s), m_brMuted.Get());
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
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(local, 7.0f * s, 7.0f * s);
                if (hovered) m_rt->FillRoundedRectangle(rr, m_brTabActive.Get());
                m_rt->DrawRoundedRectangle(rr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
                if (m_badgeFormat) {
                    const wchar_t* sym = state.sidebar_collapsed ? L"\u00BB" : L"\u00AB";
                    m_rt->DrawTextW(sym, 1, m_badgeFormat.Get(), local, hovered ? m_brAccent.Get() : m_brMuted.Get());
                }
            } else if (hreg.kind == HitKind::NewTab) {
                const D2D1_ROUNDED_RECT nr = D2D1::RoundedRect(local, 8.0f * s, 8.0f * s);
                m_rt->FillRoundedRectangle(nr, hovered ? m_brTabActive.Get() : m_brNav.Get());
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
                const D2D1_ROUNDED_RECT vr = D2D1::RoundedRect(local, 8.0f * s, 8.0f * s);
                if (active) {
                    m_rt->FillRoundedRectangle(vr, m_brTabActive.Get());
                    const bool v_drag = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                    m_rt->DrawRoundedRectangle(vr, v_drag ? m_brAccent.Get() : (tab->is_private ? m_brPrivate.Get() : m_brPillBorder.Get()), v_drag ? 1.5f : 1.0f);
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(local.left, local.top + 6.0f * s, local.left + 3.0f * s, local.bottom - 6.0f * s), 1.5f * s, 1.5f * s),
                        tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                } else if (tab_hov) {
                    m_rt->FillRoundedRectangle(vr, m_brTabHover.Get());
                    m_rt->DrawRoundedRectangle(vr, m_brPillBorder.Get(), 1.0f);
                }
                const float isz = 16.0f * s;
                const bool is_grid_tile = (local.right - local.left) < 76.0f * s;
                const float ix = (compact_rail || is_grid_tile) ? ((local.left + local.right - isz) * 0.5f) : (local.left + 10.0f * s);
                const float iy = (local.top + local.bottom - isz) * 0.5f;
                if (ID2D1Bitmap* bmp = GetOrUploadFavicon(tab->id, tab->favicon)) {
                    m_rt->DrawBitmap(bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz));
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
                    if (tab->auto_refresh_sec > 0) {
                        m_rt->FillEllipse(D2D1::Ellipse({local.left + 6.0f * s, local.top + 6.0f * s}, 2.4f * s, 2.4f * s), m_brAccent.Get());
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
                    if (hovered) {
                        const float cr = (local.bottom - local.top) * 0.5f;
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, cr, cr), m_brDanger.Get());
                    }
                    DrawGlyph(HitKind::TabClose, local, hovered ? m_brText.Get() : m_brMuted.Get());
                } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                           hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
                    const auto& tab = state.tabs->Tabs()[hreg.index];
                    DrawGlyph(HitKind::TabMute, local, m_brAccent.Get(), tab->is_muted);
                }
            }
        }
    };

    // Native Direct2D Start Page (0 WebView2 processes & 0 MB Chromium RAM until you open a site)
    auto draw_start = [&]() {
        EnsureBrandFormat();
            const StartBgPreset bg_preset = GetStartBgPreset(state.start_bg_preset);
            if (m_lastStartBgPreset != bg_preset.id) {
                m_lastStartBgPreset = bg_preset.id;
                m_brStartGlow.Reset();
            }
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(bg_preset.bg_rgb));
                m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, static_cast<float>(start_h)), m_brDynamic.Get());
            }
            if (ID2D1Bitmap* wp_bmp = GetOrLoadStartWallpaper(state.start_wallpaper_path)) {
                const D2D1_SIZE_F bsz = wp_bmp->GetSize();
                const CoverCropRect crop = ComputeCoverCropRect(bsz.width, bsz.height, swf, static_cast<float>(start_h));
                m_rt->DrawBitmap(
                    wp_bmp,
                    D2D1::RectF(0.0f, 0.0f, swf, static_cast<float>(start_h)),
                    1.0f,
                    D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                    D2D1::RectF(crop.sx, crop.sy, crop.sx + crop.sw, crop.sy + crop.sh));
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x0B111Du, ResolveWallpaperDimAlpha(state.start_wallpaper_dim)));
                    m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, static_cast<float>(start_h)), m_brDynamic.Get());
                }
            }

            const int cols_draw = NormalizeStartGridCols(state.start_grid_cols);
            const float max_cw = std::min<float>((cols_draw == 5 ? 800.0f : 660.0f) * s, swf - 48.0f * s);
            const float cx_mid = swf * 0.5f;
            const float left_x = cx_mid - max_cw * 0.5f;
            const int ql_n_draw = state.quick_links ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
            const float content_h = ComputeStartPageContentHeight(ql_n_draw, ql_n_draw < kMaxStartQuickLinks, s, cols_draw);
            const float base_y = std::max<float>(20.0f * s, (static_cast<float>(start_h) - content_h) * 0.40f);
            const float sb_y = base_y + 136.0f * s;

            // Design 3: Soft ambient radial glow behind the search bar (driven by Start Page preset)
            if (!m_brStartGlow && m_rt) {
                const uint32_t g_rgb = (bg_preset.glow_rgb != 0) ? bg_preset.glow_rgb : m_accentRgb;
                D2D1_GRADIENT_STOP stops[3]{};
                stops[0].position = 0.0f;
                stops[0].color = D2D1::ColorF(g_rgb, bg_preset.glow_alpha);
                stops[1].position = 0.48f;
                stops[1].color = D2D1::ColorF(g_rgb, bg_preset.glow_alpha * 0.32f);
                stops[2].position = 1.0f;
                stops[2].color = D2D1::ColorF(bg_preset.bg_rgb, 0.0f);
                Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stop_col;
                if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 3, stop_col.GetAddressOf())) && stop_col) {
                    m_rt->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx_mid, sb_y + 25.0f * s), D2D1::Point2F(0, 0), 380.0f * s, 210.0f * s),
                        stop_col.Get(), m_brStartGlow.GetAddressOf());
                }
            }
            if (m_brStartGlow) {
                m_brStartGlow->SetCenter(D2D1::Point2F(cx_mid, sb_y + 25.0f * s));
                m_brStartGlow->SetRadiusX(390.0f * s);
                m_brStartGlow->SetRadiusY(210.0f * s);
                m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, static_cast<float>(start_h)), m_brStartGlow.Get());
            }

            // Design 3: Top-right frosted date & time pill
            {
                SYSTEMTIME st_now{};
                GetLocalTime(&st_now);
                const int date_key = ((st_now.wMonth * 32 + st_now.wDay) * 24 + st_now.wHour) * 60 + st_now.wMinute;
                if (date_key != m_cachedStartDateKey) {
                    m_cachedStartDateKey = date_key;
                    m_cachedStartDateW = Utf8ToWide(FormatStartDatePill(st_now.wDayOfWeek, st_now.wMonth, st_now.wDay, st_now.wHour, st_now.wMinute));
                }
                m_scratchSub = m_cachedStartDateW;
                const float dp_w = 236.0f * s;
                const float dp_h = 30.0f * s;
                const D2D1_ROUNDED_RECT dp = D2D1::RoundedRect(
                    D2D1::RectF(swf - dp_w - 22.0f * s, 18.0f * s, swf - 22.0f * s, 18.0f * s + dp_h),
                    9.0f * s, 9.0f * s);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x1F2B3Eu, 0.78f));
                    m_rt->FillRoundedRectangle(dp, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x3D516Eu, 0.85f));
                    m_rt->DrawRoundedRectangle(dp, m_brDynamic.Get(), 1.0f);
                }
                if (m_subFormat) {
                    m_rt->DrawTextW(m_scratchSub.c_str(), static_cast<UINT32>(m_scratchSub.size()),
                                    m_subFormat.Get(), dp.rect, m_brText.Get());
                }
            }

            // Centered BrowseBai app logo above greeting
            if (ID2D1Bitmap* logo_bmp = GetOrLoadBrandLogo()) {
                const float lsz = 58.0f * s;
                const float lx = cx_mid - lsz * 0.5f;
                const float ly = base_y;
                m_rt->DrawBitmap(logo_bmp, D2D1::RectF(lx, ly, lx + lsz, ly + lsz), 1.0f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }

            // Centered bold greeting ("Welcome to BrowseBai")
            if (m_brandFormat) {
                static constexpr const wchar_t* kWelcome = L"Welcome to BrowseBai";
                m_rt->DrawTextW(kWelcome, 20, m_brandFormat.Get(),
                                D2D1::RectF(left_x, base_y + 68.0f * s, left_x + max_cw, base_y + 114.0f * s), m_brText.Get());
            }

            auto draw_ql_card = [&](const HitRegion& hreg, bool is_dragged) {
                if (!state.quick_links || hreg.index < 0 || hreg.index >= static_cast<int>(state.quick_links->size())) return;
                D2D1_RECT_F local = hreg.rect;
                local.left -= static_cast<float>(left_w);
                local.right -= static_cast<float>(left_w);
                local.top -= static_cast<float>(top_h);
                local.bottom -= static_cast<float>(top_h);
                if (is_dragged) {
                    local.top -= 2.0f * s;
                    local.bottom -= 2.0f * s;
                }
                const bool hovered = is_dragged || (!state.is_dragging_ql && hreg.kind == state.hover.kind && hreg.index == state.hover.index);
                const auto& ql = (*state.quick_links)[static_cast<size_t>(hreg.index)];
                const D2D1_ROUNDED_RECT qr = D2D1::RoundedRect(local, 12.0f * s, 12.0f * s);
                if (is_dragged && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x020617u, 0.48f));
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(local.left - 2.0f * s, local.top + 4.0f * s,
                                                      local.right + 2.0f * s, local.bottom + 7.0f * s),
                                          13.0f * s, 13.0f * s),
                        m_brDynamic.Get());
                }
                const float ha = is_dragged ? 1.0f : (hovered ? std::clamp(m_hoverAlpha, 0.0f, 1.0f) : 0.0f);
                if (m_brDynamic) {
                    const uint32_t bg_c = is_dragged ? 0x2B3B55u : (hovered ? 0x28374Fu : 0x1E2A3Du);
                    const float bg_a = is_dragged ? 0.96f : (0.78f + 0.15f * ha);
                    m_brDynamic->SetColor(D2D1::ColorF(bg_c, bg_a));
                    m_rt->FillRoundedRectangle(qr, m_brDynamic.Get());
                } else {
                    m_rt->FillRoundedRectangle(qr, hovered ? m_brTabActive.Get() : m_brNav.Get());
                }
                if (hovered && !is_dragged && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.35f + 0.65f * ha));
                    m_rt->DrawRoundedRectangle(qr, m_brDynamic.Get(), 1.0f + 0.35f * ha);
                } else {
                    m_rt->DrawRoundedRectangle(qr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), is_dragged ? 1.65f : 1.0f);
                }
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, is_dragged ? 0.18f : (hovered ? 0.12f : 0.06f)));
                    m_rt->DrawLine({local.left + 12.0f * s, local.top + 0.8f},
                                   {local.right - 12.0f * s, local.top + 0.8f}, m_brDynamic.Get(), 1.0f);
                }
                const float isz = 24.0f * s;
                const float ix = local.left + 14.0f * s;
                const float iy = (local.top + local.bottom - isz) * 0.5f;
                ID2D1Bitmap* ql_bmp = nullptr;
                if (state.quick_link_icons && hreg.index < static_cast<int>(state.quick_link_icons->size())) {
                    ql_bmp = GetOrUploadQuickLinkIcon((*state.quick_link_icons)[static_cast<size_t>(hreg.index)]);
                }
                if (ql_bmp) {
                    m_rt->DrawBitmap(ql_bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else {
                    const D2D1_ELLIPSE badge_el = D2D1::Ellipse({ix + isz * 0.5f, iy + isz * 0.5f}, isz * 0.5f, isz * 0.5f);
                    m_rt->FillEllipse(badge_el, m_brPill.Get());
                    m_rt->DrawEllipse(badge_el, m_brAccent.Get(), 1.1f * s);
                    const std::wstring& src = ql.title.empty() ? ql.url : ql.title;
                    wchar_t ch = src.empty() ? L'W' : src[0];
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(&ch, 1, m_badgeFormat.Get(), D2D1::RectF(ix, iy, ix + isz, iy + isz), m_brAccent.Get());
                    }
                }
                const std::wstring& lbl = ql.title.empty() ? ql.url : ql.title;
                if (m_textFormat) {
                    m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                    D2D1::RectF(ix + isz + 10.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                    m_brText.Get());
                }
            };

            // Paint Glowing Frosted Search Bar & Horizontal Frosted Shortcut Pills
            const HitRegion* dragged_ql_reg = nullptr;
            for (const auto& hreg : m_hits) {
                if (hreg.kind != HitKind::StartSearch &&
                    hreg.kind != HitKind::StartQuickLink && hreg.kind != HitKind::StartAddQuickLink) {
                    continue;
                }
                D2D1_RECT_F local = hreg.rect;
                local.left -= static_cast<float>(left_w);
                local.right -= static_cast<float>(left_w);
                local.top -= static_cast<float>(top_h);
                local.bottom -= static_cast<float>(top_h);
                const bool hovered = (!state.is_dragging_ql && hreg.kind == state.hover.kind && hreg.index == state.hover.index);

                if (hreg.kind == HitKind::StartSearch) {
                    // Multi-layer soft outer accent glow
                    if (m_brDynamic) {
                        const float g1 = hovered ? 6.0f * s : 4.5f * s;
                        m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, hovered ? 0.14f : 0.09f));
                        m_rt->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(local.left - g1, local.top - g1, local.right + g1, local.bottom + g1),
                                              15.0f * s, 15.0f * s),
                            m_brDynamic.Get(), 5.0f * s);
                        m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, hovered ? 0.24f : 0.16f));
                        m_rt->DrawRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(local.left - 2.0f * s, local.top - 2.0f * s, local.right + 2.0f * s, local.bottom + 2.0f * s),
                                              13.0f * s, 13.0f * s),
                            m_brDynamic.Get(), 2.5f * s);
                    }
                    const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(local, 12.0f * s, 12.0f * s);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x212E43u, 0.88f));
                        m_rt->FillRoundedRectangle(sr, m_brDynamic.Get());
                    } else {
                        m_rt->FillRoundedRectangle(sr, m_brPill.Get());
                    }
                    m_rt->DrawRoundedRectangle(sr, m_brAccent.Get(), hovered ? 1.7f : 1.25f);
                    // Inner search badge
                    const D2D1_ROUNDED_RECT sico_pill = D2D1::RoundedRect(
                        D2D1::RectF(local.left + 8.0f * s, local.top + 7.0f * s, local.left + 44.0f * s, local.bottom - 7.0f * s),
                        8.0f * s, 8.0f * s);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x2C3B54u, 0.85f));
                        m_rt->FillRoundedRectangle(sico_pill, m_brDynamic.Get());
                    }
                    DrawSecurityIcon(UrlSecurityKind::Internal, sico_pill.rect);
                    m_scratchLabel.clear();
                    m_scratchLabel.append(L"Search or type URL...");
                    if (m_textFormat) {
                        m_rt->DrawTextW(m_scratchLabel.c_str(), static_cast<UINT32>(m_scratchLabel.size()), m_textFormat.Get(),
                                        D2D1::RectF(local.left + 54.0f * s, local.top, local.right - 20.0f * s, local.bottom),
                                        m_brMuted.Get());
                    }
                } else if (hreg.kind == HitKind::StartQuickLink && state.quick_links &&
                           hreg.index >= 0 && hreg.index < static_cast<int>(state.quick_links->size())) {
                    if (state.is_dragging_ql && state.drag_ql_index == hreg.index) {
                        dragged_ql_reg = &hreg;
                    } else {
                        draw_ql_card(hreg, false);
                    }
                } else if (hreg.kind == HitKind::StartAddQuickLink) {
                    const D2D1_ROUNDED_RECT ar = D2D1::RoundedRect(local, 12.0f * s, 12.0f * s);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(hovered ? 0x28374Fu : 0x1A2536u, hovered ? 0.90f : 0.72f));
                        m_rt->FillRoundedRectangle(ar, m_brDynamic.Get());
                    } else {
                        m_rt->FillRoundedRectangle(ar, hovered ? m_brTabActive.Get() : m_brPill.Get());
                    }
                    m_rt->DrawRoundedRectangle(ar, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.3f : 1.0f);
                    const float cx = local.left + 26.0f * s;
                    const float cy = (local.top + local.bottom) * 0.5f;
                    m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 11.0f * s, 11.0f * s), m_brMuted.Get(), 1.2f * s);
                    m_rt->DrawLine({cx - 4.8f * s, cy}, {cx + 4.8f * s, cy}, m_brAccent.Get(), 1.5f * s);
                    m_rt->DrawLine({cx, cy - 4.8f * s}, {cx, cy + 4.8f * s}, m_brAccent.Get(), 1.5f * s);
                    if (m_textFormat) {
                        m_rt->DrawTextW(L"Add shortcut", 12, m_textFormat.Get(),
                                        D2D1::RectF(local.left + 46.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                        m_brMuted.Get());
                    }
                }
            }
            if (dragged_ql_reg) {
                draw_ql_card(*dragged_ql_reg, true);
            }

            // Design 3: Bottom centered frosted status capsule with live RAM readout
            if (m_subFormat) {
                m_scratchSub.clear();
                m_scratchSub.append(L"BrowseBai v3.2.3  \u2022  ");
                if (state.total_ram_mb > 0) {
                    wchar_t ram_buf[24];
                    const int ram_len = std::swprintf(ram_buf, 24, L"%llu", static_cast<unsigned long long>(state.total_ram_mb));
                    if (ram_len > 0) m_scratchSub.append(ram_buf, static_cast<size_t>(ram_len));
                    m_scratchSub.append(L" MB RAM  \u2022  ");
                }
                m_scratchSub.append(state.shield_enabled ? L"Shield Active" : L"Shield Paused");
                const float fw = std::min<float>(390.0f * s, max_cw);
                const D2D1_ROUNDED_RECT fp = D2D1::RoundedRect(
                    D2D1::RectF(cx_mid - fw * 0.5f, static_cast<float>(start_h) - 44.0f * s,
                                cx_mid + fw * 0.5f, static_cast<float>(start_h) - 16.0f * s),
                    9.0f * s, 9.0f * s);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x1B2638u, 0.78f));
                    m_rt->FillRoundedRectangle(fp, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x364966u, 0.85f));
                    m_rt->DrawRoundedRectangle(fp, m_brDynamic.Get(), 1.0f);
                }
                m_rt->DrawTextW(m_scratchSub.c_str(), static_cast<UINT32>(m_scratchSub.size()), m_subFormat.Get(), fp.rect, m_brMuted.Get());
            }
    };

    const int bot_h = 0;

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
            m_rt->Clear(D2D1::ColorF(0x0F172Au));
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
            m_brDynamic->SetColor(D2D1::ColorF(div_hov ? m_accentRgb : 0x243044u));
            m_rt->FillRectangle(D2D1::RectF(static_cast<float>(state.split_divider_x - 3), static_cast<float>(top_h),
                                            static_cast<float>(state.split_divider_x + 3), static_cast<float>(h - bot_h)),
                                m_brDynamic.Get());
        }

        
        const HRESULT hr = m_rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseResources();
            if (use_dcomp) ResetSharedGpuDevices();
            return;
        }
        if (m_fullRepaintFrames > 0) {
            m_fullRepaintFrames = use_dcomp ? (m_fullRepaintFrames - 1) : 0;
        }
        if (use_dcomp) {
            DXGI_PRESENT_PARAMETERS pp{};
            RECT drect{};
            if (m_swapHasPresented && has_present_dirty) {
                drect.left = static_cast<LONG>(present_arr[0]);
                drect.top = static_cast<LONG>(present_arr[1]);
                drect.right = static_cast<LONG>(present_arr[2]);
                drect.bottom = static_cast<LONG>(present_arr[3]);
                pp.DirtyRectsCount = 1;
                pp.pDirtyRects = &drect;
                m_prevDirtyRect = drect;
            } else {
                m_prevDirtyRect = {};
            }
            const UINT sync_interval = (state.is_dragging_tab || state.is_dragging_ql) ? 0u : 1u;
            const HRESULT phr = m_swapChain->Present1(sync_interval, 0, &pp);
            if (phr == DXGI_ERROR_DEVICE_REMOVED || phr == DXGI_ERROR_DEVICE_RESET) {
                ReleaseResources();
                ResetSharedGpuDevices();
                return;
            }
            m_swapHasPresented = true;
        }
        return;
    }

    // Fallback GDI DC strip path
    PaintStripCached(paint_dc, m_topStrip, 0, w, top_h, draw_top);
    if (left_w <= 0) {
        m_leftStrip.Release();
    } else {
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
            if (hr == D2DERR_RECREATE_TARGET) ReleaseResources();
        }
        BitBlt(paint_dc, left_w, top_h, start_w, start_h, m_startStrip.dc, 0, 0, SRCCOPY);
    }
    if (state.has_split_view) {
        RECT div_rc{state.split_divider_x - 3, top_h, state.split_divider_x + 3, h - bot_h};
        const bool div_hov = (state.hover.kind == HitKind::SplitDivider);
        SetDCBrushColor(paint_dc, div_hov ? RGB(56, 189, 248) : RGB(36, 48, 68));
        FillRect(paint_dc, &div_rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
}

} // namespace browsebai
