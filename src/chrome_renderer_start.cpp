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
    const float base_y = static_cast<float>(top_y) + std::max<float>(28.0f * s, (area_h - content_h - 68.0f * s) * 0.42f);
    const float grid_y = base_y + 134.0f * s;
    const float gap = 10.0f * s;
    const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
    const float card_h = 42.0f * s;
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
    const float shf = static_cast<float>(start_h);
    EnsureBrandFormat();

    const StartBgPreset bg_preset = GetStartBgPreset(state.start_bg_preset);
    if (m_lastStartBgPreset != bg_preset.id) {
        m_lastStartBgPreset = bg_preset.id;
        m_brStartGlow.Reset();
    }
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(bg_preset.bg_rgb));
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, shf), m_brDynamic.Get());
    }
    if (ID2D1Bitmap* wp_bmp = GetOrLoadStartWallpaper(state.start_wallpaper_path)) {
        const D2D1_SIZE_F bsz = wp_bmp->GetSize();
        const CoverCropRect crop = ComputeCoverCropRect(bsz.width, bsz.height, swf, shf);
        m_rt->DrawBitmap(
            wp_bmp,
            D2D1::RectF(0.0f, 0.0f, swf, shf),
            1.0f,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
            D2D1::RectF(crop.sx, crop.sy, crop.sx + crop.sw, crop.sy + crop.sh));
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x0B111Du, ResolveWallpaperDimAlpha(state.start_wallpaper_dim)));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, shf), m_brDynamic.Get());
        }
    }

    const int cols_draw = NormalizeStartGridCols(state.start_grid_cols);
    const float cx_mid = swf * 0.5f;
    const int ql_n_draw = state.quick_links ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
    const bool show_add = (ql_n_draw < kMaxStartQuickLinks);
    const float content_h = ComputeStartPageContentHeight(ql_n_draw, show_add, s, cols_draw);
    const float base_y = std::max<float>(28.0f * s, (shf - content_h - 68.0f * s) * 0.42f);
    const float sb_y = base_y + 66.0f * s;

    // Subtle ambient radial glow behind centered brand & search pill
    if (!m_brStartGlow && m_rt) {
        const uint32_t g_rgb = (bg_preset.glow_rgb != 0) ? bg_preset.glow_rgb : m_accentRgb;
        D2D1_GRADIENT_STOP stops[3]{};
        stops[0].position = 0.0f;
        stops[0].color = D2D1::ColorF(g_rgb, bg_preset.glow_alpha * 0.85f);
        stops[1].position = 0.48f;
        stops[1].color = D2D1::ColorF(g_rgb, bg_preset.glow_alpha * 0.25f);
        stops[2].position = 1.0f;
        stops[2].color = D2D1::ColorF(bg_preset.bg_rgb, 0.0f);
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stop_col;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 3, stop_col.GetAddressOf())) && stop_col) {
            m_rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx_mid, sb_y + 18.0f * s), D2D1::Point2F(0, 0), 380.0f * s, 200.0f * s),
                stop_col.Get(), m_brStartGlow.GetAddressOf());
        }
    }
    if (m_brStartGlow) {
        m_brStartGlow->SetCenter(D2D1::Point2F(cx_mid, sb_y + 18.0f * s));
        m_brStartGlow->SetRadiusX(390.0f * s);
        m_brStartGlow->SetRadiusY(200.0f * s);
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, shf), m_brStartGlow.Get());
    }

    // Subtle top-right frosted date & time capsule
    {
        SYSTEMTIME st_now{};
        GetLocalTime(&st_now);
        const int date_key = ((st_now.wMonth * 32 + st_now.wDay) * 24 + st_now.wHour) * 60 + st_now.wMinute;
        if (date_key != m_cachedStartDateKey) {
            m_cachedStartDateKey = date_key;
            m_cachedStartDateW = Utf8ToWide(FormatStartDatePill(st_now.wDayOfWeek, st_now.wMonth, st_now.wDay, st_now.wHour, st_now.wMinute));
        }
        m_scratchSub = m_cachedStartDateW;
        const float dp_w = 216.0f * s;
        const float dp_h = 26.0f * s;
        const D2D1_ROUNDED_RECT dp = D2D1::RoundedRect(
            D2D1::RectF(swf - dp_w - 18.0f * s, 14.0f * s, swf - 18.0f * s, 14.0f * s + dp_h),
            13.0f * s, 13.0f * s);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x162030u, 0.65f));
            m_rt->FillRoundedRectangle(dp, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(0x2B394Fu, 0.72f));
            m_rt->DrawRoundedRectangle(dp, m_brDynamic.Get(), 1.0f);
        }
        if (m_subFormat) {
            m_rt->DrawTextW(m_scratchSub.c_str(), static_cast<UINT32>(m_scratchSub.size()),
                            m_subFormat.Get(), dp.rect, m_brMuted.Get());
        }
    }

    // v3.4.0 Inline Brand Header: App Logo + "BrowseBai" centered cleanly above Search bar
    {
        const float lsz = 34.0f * s;
        const float text_w = 156.0f * s;
        const float gap_b = 10.0f * s;
        const float total_bw = lsz + gap_b + text_w;
        const float bx = cx_mid - total_bw * 0.5f;
        const float by = base_y + 6.0f * s;
        if (ID2D1Bitmap* logo_bmp = GetOrLoadBrandLogo()) {
            m_rt->DrawBitmap(logo_bmp, D2D1::RectF(bx, by + 3.0f * s, bx + lsz, by + 3.0f * s + lsz), 1.0f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (m_brandFormat) {
            static constexpr const wchar_t* kBrand = L"BrowseBai";
            m_rt->DrawTextW(kBrand, 9, m_brandFormat.Get(),
                            D2D1::RectF(bx + lsz + gap_b, by - 2.0f * s, bx + total_bw + 24.0f * s, by + 42.0f * s),
                            m_brText.Get());
        }
    }

    // Outer rounded container behind bottom dock (Recent Tabs + Downloads)
    {
        const float grid_y_local = sb_y + 68.0f * s;
        const float gap = 10.0f * s;
        const float card_h = 42.0f * s;
        const int total_slots = std::max<int>(1, ql_n_draw + (show_add ? 1 : 0));
        const int total_rows = (total_slots + cols_draw - 1) / cols_draw;
        const float local_grid_bot = grid_y_local + static_cast<float>(total_rows) * card_h +
                                     static_cast<float>(std::max<int>(0, total_rows - 1)) * gap;
        const auto dock = ComputeStartBottomDockLayout(swf, shf, local_grid_bot, s);
        if (dock.show_dock && m_brDynamic) {
            const D2D1_ROUNDED_RECT dr = D2D1::RoundedRect(
                D2D1::RectF(dock.dock_outer.left, dock.dock_outer.top, dock.dock_outer.right, dock.dock_outer.bottom),
                12.0f * s, 12.0f * s);
            m_brDynamic->SetColor(D2D1::ColorF(0x131B28u, 0.84f));
            m_rt->FillRoundedRectangle(dr, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(0x283548u, 0.88f));
            m_rt->DrawRoundedRectangle(dr, m_brDynamic.Get(), 1.0f);
        }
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
        const D2D1_ROUNDED_RECT qr = D2D1::RoundedRect(local, 10.0f * s, 10.0f * s);
        if (is_dragged && m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x020617u, 0.48f));
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(local.left - 2.0f * s, local.top + 3.0f * s,
                                              local.right + 2.0f * s, local.bottom + 6.0f * s),
                                  11.0f * s, 11.0f * s),
                m_brDynamic.Get());
        }
        const float ha = is_dragged ? 1.0f : (hovered ? std::clamp(m_hoverAlpha, 0.0f, 1.0f) : 0.0f);
        if (m_brDynamic) {
            const uint32_t bg_c = is_dragged ? 0x253348u : (hovered ? 0x222E42u : 0x182130u);
            const float bg_a = is_dragged ? 0.96f : (0.84f + 0.12f * ha);
            m_brDynamic->SetColor(D2D1::ColorF(bg_c, bg_a));
            m_rt->FillRoundedRectangle(qr, m_brDynamic.Get());
        } else {
            m_rt->FillRoundedRectangle(qr, hovered ? m_brTabActive.Get() : m_brNav.Get());
        }
        if (hovered && !is_dragged && m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.35f + 0.55f * ha));
            m_rt->DrawRoundedRectangle(qr, m_brDynamic.Get(), 1.0f + 0.25f * ha);
        } else {
            m_rt->DrawRoundedRectangle(qr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), is_dragged ? 1.5f : 1.0f);
        }
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, is_dragged ? 0.16f : (hovered ? 0.10f : 0.05f)));
            m_rt->DrawLine({local.left + 10.0f * s, local.top + 0.8f},
                           {local.right - 10.0f * s, local.top + 0.8f}, m_brDynamic.Get(), 1.0f);
        }
        const float isz = 18.0f * s;
        const float ix = local.left + 12.0f * s;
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
            m_rt->DrawEllipse(badge_el, m_brAccent.Get(), 1.0f * s);
            const std::wstring& src = ql.title.empty() ? ql.url : ql.title;
            wchar_t ch = src.empty() ? L'W' : src[0];
            if (m_badgeFormat) {
                m_rt->DrawTextW(&ch, 1, m_badgeFormat.Get(), D2D1::RectF(ix, iy, ix + isz, iy + isz), m_brAccent.Get());
            }
        }
        const std::wstring& lbl = ql.title.empty() ? ql.url : ql.title;
        if (m_textFormat) {
            const float tx = ix + isz + 9.0f * s;
            const float tw = std::max<float>(4.0f, (local.right - 10.0f * s) - tx);
            const float th = std::max<float>(4.0f, local.bottom - local.top);
            if (IDWriteTextLayout* tl = GetOrCreateTextLayout(lbl, m_textFormat.Get(), tw, th)) {
                m_rt->DrawTextLayout({tx, local.top}, tl, m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            } else {
                m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                D2D1::RectF(tx, local.top, local.right - 10.0f * s, local.bottom),
                                m_brText.Get());
            }
        }
    };

    ID2D1StrokeStyle* st = m_roundStroke.Get();
    const HitRegion* dragged_ql_reg = nullptr;
    for (const auto& hreg : m_hits) {
        if (hreg.kind != HitKind::StartSearch &&
            hreg.kind != HitKind::StartQuickLink &&
            hreg.kind != HitKind::StartAddQuickLink &&
            hreg.kind != HitKind::StartRecentTabs &&
            hreg.kind != HitKind::StartDownloads &&
            hreg.kind != HitKind::StartShieldPill) {
            continue;
        }
        D2D1_RECT_F local = hreg.rect;
        local.left -= static_cast<float>(left_w);
        local.right -= static_cast<float>(left_w);
        local.top -= static_cast<float>(top_h);
        local.bottom -= static_cast<float>(top_h);
        const bool hovered = (!state.is_dragging_ql && hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::StartSearch) {
            const float srad = (local.bottom - local.top) * 0.5f;
            if (m_brDynamic && hovered) {
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.14f));
                m_rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(local.left - 3.0f * s, local.top - 3.0f * s, local.right + 3.0f * s, local.bottom + 3.0f * s),
                                      srad + 3.0f * s, srad + 3.0f * s),
                    m_brDynamic.Get(), 3.0f * s);
            }
            const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(local, srad, srad);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? 0x202A3Du : 0x192231u, 0.92f));
                m_rt->FillRoundedRectangle(sr, m_brDynamic.Get());
            } else {
                m_rt->FillRoundedRectangle(sr, m_brPill.Get());
            }
            m_rt->DrawRoundedRectangle(sr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.4f : 1.1f);
            const float gx = local.left + 21.0f * s;
            const float gy = (local.top + local.bottom) * 0.5f - 1.0f * s;
            m_rt->DrawEllipse(D2D1::Ellipse({gx, gy}, 5.2f * s, 5.2f * s), m_brMuted.Get(), 1.5f * s);
            m_rt->DrawLine({gx + 3.8f * s, gy + 3.8f * s}, {gx + 7.4f * s, gy + 7.4f * s}, m_brMuted.Get(), 1.6f * s, st);
            if (m_textFormat) {
                m_rt->DrawTextW(L"Search...", 9, m_textFormat.Get(),
                                D2D1::RectF(local.left + 38.0f * s, local.top, local.right - 20.0f * s, local.bottom),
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
            const D2D1_ROUNDED_RECT ar = D2D1::RoundedRect(local, 10.0f * s, 10.0f * s);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? 0x222E42u : 0x151E2Bu, hovered ? 0.92f : 0.78f));
                m_rt->FillRoundedRectangle(ar, m_brDynamic.Get());
            } else {
                m_rt->FillRoundedRectangle(ar, hovered ? m_brTabActive.Get() : m_brPill.Get());
            }
            m_rt->DrawRoundedRectangle(ar, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.3f : 1.0f);
            const float cx = local.left + 19.0f * s;
            const float cy = (local.top + local.bottom) * 0.5f;
            m_rt->DrawLine({cx - 5.0f * s, cy}, {cx + 5.0f * s, cy}, hovered ? m_brAccent.Get() : m_brMuted.Get(), 1.5f * s, st);
            m_rt->DrawLine({cx, cy - 5.0f * s}, {cx, cy + 5.0f * s}, hovered ? m_brAccent.Get() : m_brMuted.Get(), 1.5f * s, st);
            if (m_textFormat) {
                m_rt->DrawTextW(L"Add", 3, m_textFormat.Get(),
                                D2D1::RectF(local.left + 32.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                hovered ? m_brText.Get() : m_brMuted.Get());
            }
        } else if (hreg.kind == HitKind::StartRecentTabs || hreg.kind == HitKind::StartDownloads) {
            const D2D1_ROUNDED_RECT br = D2D1::RoundedRect(local, 8.0f * s, 8.0f * s);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? 0x243146u : 0x1A2333u, hovered ? 0.95f : 0.88f));
                m_rt->FillRoundedRectangle(br, m_brDynamic.Get());
            }
            m_rt->DrawRoundedRectangle(br, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.25f : 1.0f);
            const float icx = local.left + 20.0f * s;
            const float icy = (local.top + local.bottom) * 0.5f;
            ID2D1Brush* ic_br = hovered ? m_brAccent.Get() : m_brMuted.Get();
            if (hreg.kind == HitKind::StartRecentTabs) {
                m_rt->DrawEllipse(D2D1::Ellipse({icx, icy}, 6.2f * s, 6.2f * s), ic_br, 1.4f * s);
                m_rt->DrawLine({icx, icy - 3.6f * s}, {icx, icy + 0.2f * s}, ic_br, 1.35f * s, st);
                m_rt->DrawLine({icx, icy + 0.2f * s}, {icx + 2.8f * s, icy + 1.8f * s}, ic_br, 1.35f * s, st);
                if (m_textFormat) {
                    m_rt->DrawTextW(L"Recent Tabs", 11, m_textFormat.Get(),
                                    D2D1::RectF(local.left + 34.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                    hovered ? m_brText.Get() : m_brMuted.Get());
                }
            } else {
                m_rt->DrawLine({icx, icy - 5.2f * s}, {icx, icy + 1.6f * s}, ic_br, 1.45f * s, st);
                m_rt->DrawLine({icx - 3.0f * s, icy - 1.2f * s}, {icx, icy + 1.9f * s}, ic_br, 1.45f * s, st);
                m_rt->DrawLine({icx + 3.0f * s, icy - 1.2f * s}, {icx, icy + 1.9f * s}, ic_br, 1.45f * s, st);
                m_rt->DrawLine({icx - 5.5f * s, icy + 4.8f * s}, {icx + 5.5f * s, icy + 4.8f * s}, ic_br, 1.45f * s, st);
                if (m_textFormat) {
                    m_rt->DrawTextW(L"Downloads", 9, m_textFormat.Get(),
                                    D2D1::RectF(local.left + 34.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                    hovered ? m_brText.Get() : m_brMuted.Get());
                }
            }
        } else if (hreg.kind == HitKind::StartShieldPill) {
            const float pr = (local.bottom - local.top) * 0.5f;
            const D2D1_ROUNDED_RECT sp = D2D1::RoundedRect(local, pr, pr);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? 0x1F2C3Fu : 0x141C2Bu, 0.85f));
                m_rt->FillRoundedRectangle(sp, m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_accentRgb : 0x2B394Fu, 0.88f));
                m_rt->DrawRoundedRectangle(sp, m_brDynamic.Get(), 1.0f);
            }
            const float sx = local.left + 14.0f * s;
            const float sy = (local.top + local.bottom) * 0.5f;
            ID2D1Brush* sfg = state.shield_enabled ? m_brOk.Get() : m_brMuted.Get();
            m_rt->DrawLine({sx, sy - 4.8f * s}, {sx + 4.2f * s, sy - 2.6f * s}, sfg, 1.3f * s, st);
            m_rt->DrawLine({sx + 4.2f * s, sy - 2.6f * s}, {sx + 3.5f * s, sy + 1.6f * s}, sfg, 1.3f * s, st);
            m_rt->DrawLine({sx + 3.5f * s, sy + 1.6f * s}, {sx, sy + 4.8f * s}, sfg, 1.3f * s, st);
            m_rt->DrawLine({sx, sy + 4.8f * s}, {sx - 3.5f * s, sy + 1.6f * s}, sfg, 1.3f * s, st);
            m_rt->DrawLine({sx - 3.5f * s, sy + 1.6f * s}, {sx - 4.2f * s, sy - 2.6f * s}, sfg, 1.3f * s, st);
            m_rt->DrawLine({sx - 4.2f * s, sy - 2.6f * s}, {sx, sy - 4.8f * s}, sfg, 1.3f * s, st);
            if (m_subFormat) {
                const std::wstring slbl = Utf8ToWide(FormatShieldPillLabel(state.shield_enabled, state.blocked_count, true));
                m_rt->DrawTextW(slbl.c_str(), static_cast<UINT32>(slbl.size()), m_subFormat.Get(),
                                D2D1::RectF(sx + 8.0f * s, local.top, local.right - 8.0f * s, local.bottom),
                                hovered ? m_brText.Get() : m_brMuted.Get());
            }
        }
    }
    if (dragged_ql_reg) {
        draw_ql_card(*dragged_ql_reg, true);
    }
}

} // namespace browsebai
