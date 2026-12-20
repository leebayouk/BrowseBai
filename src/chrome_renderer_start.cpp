#include "chrome_renderer.hpp"
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <string>

using Microsoft::WRL::ComPtr;

namespace browsebai {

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


void ChromeRenderer::DrawStartPage(const ChromeRenderState& state, int left_w, int top_h, int start_w, int start_h) {
    const float s = m_metrics.scale;
    const float swf = static_cast<float>(start_w);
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
            m_scratchSub.append(L"BrowseBai v3.3.2  \u2022  ");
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
}

} // namespace browsebai
