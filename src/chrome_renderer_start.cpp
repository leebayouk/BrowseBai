#include "chrome_renderer.hpp"
#include "d2d_shared.hpp"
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
    const bool show_add = (ql_n < kMaxStartQuickLinks);
    const auto sg = ComputeStartPageGridLayout(vp_w, area_h, ql_n, show_add, s, state.start_grid_cols);
    const float left_x = static_cast<float>(left_w_px) + sg.left_x;
    const float grid_y = static_cast<float>(top_y) + sg.grid_y;
    const float probe_x = (state.is_dragging_ql && state.drag_ql_x >= 0.0f) ? (state.drag_ql_x + sg.card_w * 0.5f) : px;
    const float probe_y = (state.is_dragging_ql && state.drag_ql_y >= 0.0f) ? (state.drag_ql_y + sg.card_h * 0.5f) : py;
    return ComputeQuickLinkDropIndex(probe_x, probe_y, left_x, grid_y, sg.card_w, sg.card_h, sg.gap, sg.cols, ql_n);
}

ID2D1Bitmap* ChromeRenderer::GetOrLoadBrandLogo() {
    if (m_brandLogoBitmap) return m_brandLogoBitmap.Get();
    if (m_brandLogoAttempted || !m_rt) return nullptr;
    m_brandLogoAttempted = true;

    HICON hIcon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, 128, 128, LR_DEFAULTCOLOR));
    if (!hIcon) return nullptr;

    if (IWICImagingFactory* wic = GetSharedUiWicFactory()) {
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

bool DecodeStartWallpaperFilePbgra(const std::wstring& path, uint32_t& out_w, uint32_t& out_h,
                                   std::vector<uint8_t>& out_pbgra) {
    out_w = 0;
    out_h = 0;
    out_pbgra.clear();
    if (path.empty()) return false;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || !dec) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)) || !frame) return false;

    UINT ow = 0, oh = 0;
    if (FAILED(frame->GetSize(&ow, &oh)) || ow == 0 || oh == 0) return false;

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
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = ow * 4;
    out_pbgra.resize(static_cast<size_t>(stride) * oh);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out_pbgra.size()), out_pbgra.data()))) {
        out_pbgra.clear();
        return false;
    }
    out_w = ow;
    out_h = oh;
    return true;
}

void ChromeRenderer::SetDecodedStartWallpaper(const std::wstring& path, uint32_t w, uint32_t h,
                                              const std::vector<uint8_t>& pbgra) {
    m_startWallpaperBitmap.Reset();
    m_loadedWallpaperPath = path;
    m_wallpaperAttempted = true;
    if (path.empty() || w == 0 || h == 0 || pbgra.size() < static_cast<size_t>(w) * h * 4u) {
        m_pendingWallpaperPath.clear();
        m_pendingWallpaperPbgra.clear();
        m_pendingWallpaperW = 0;
        m_pendingWallpaperH = 0;
        return;
    }
    if (m_rt) {
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (SUCCEEDED(m_rt->CreateBitmap(D2D1::SizeU(w, h), pbgra.data(), w * 4, props, m_startWallpaperBitmap.GetAddressOf()))) {
            m_pendingWallpaperPath.clear();
            m_pendingWallpaperPbgra.clear();
            m_pendingWallpaperW = 0;
            m_pendingWallpaperH = 0;
            return;
        }
    }
    m_pendingWallpaperPath = path;
    m_pendingWallpaperW = w;
    m_pendingWallpaperH = h;
    m_pendingWallpaperPbgra = pbgra;
}

void ChromeRenderer::ReleaseStartWallpaper() {
    m_startWallpaperBitmap.Reset();
    m_pendingWallpaperPbgra.clear();
    m_pendingWallpaperPbgra.shrink_to_fit();
    m_pendingWallpaperPath.clear();
    m_pendingWallpaperW = 0;
    m_pendingWallpaperH = 0;
    m_wallpaperAttempted = false;
}

bool ChromeRenderer::NeedsStartWallpaperDecode(const std::wstring& path) const {
    if (path.empty()) return false;
    if (m_startWallpaperBitmap && m_loadedWallpaperPath == path) return false;
    if (m_pendingWallpaperPath == path && !m_pendingWallpaperPbgra.empty()) return false;
    return true;
}

ID2D1Bitmap* ChromeRenderer::GetOrLoadStartWallpaper(std::wstring_view path) {
    if (path.empty()) {
        m_startWallpaperBitmap.Reset();
        m_loadedWallpaperPath.clear();
        m_pendingWallpaperPath.clear();
        m_pendingWallpaperPbgra.clear();
        m_wallpaperAttempted = false;
        return nullptr;
    }
    if (path != m_loadedWallpaperPath) {
        m_startWallpaperBitmap.Reset();
        m_loadedWallpaperPath.assign(path);
        m_wallpaperAttempted = false;
    }
    if (m_startWallpaperBitmap) return m_startWallpaperBitmap.Get();
    if (!m_rt) return nullptr;
    if (m_pendingWallpaperPath == path && m_pendingWallpaperW > 0 && m_pendingWallpaperH > 0 &&
        m_pendingWallpaperPbgra.size() >= static_cast<size_t>(m_pendingWallpaperW) * m_pendingWallpaperH * 4u) {
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (SUCCEEDED(m_rt->CreateBitmap(D2D1::SizeU(m_pendingWallpaperW, m_pendingWallpaperH),
                                         m_pendingWallpaperPbgra.data(), m_pendingWallpaperW * 4, props,
                                         m_startWallpaperBitmap.GetAddressOf()))) {
            m_pendingWallpaperPbgra.clear();
            m_pendingWallpaperPbgra.shrink_to_fit();
            m_wallpaperAttempted = true;
            return m_startWallpaperBitmap.Get();
        }
    }
    return nullptr;
}

void ChromeRenderer::StepStartSnow(float dt_sec, float elapsed_sec, std::string_view preset_id, std::string_view intensity) {
    m_startEffectElapsedSec = elapsed_sec;
    const size_t target_n = ResolveSnowParticleCount(intensity);
    if (target_n == 0) {
        m_startSnowParticles.clear();
        return;
    }
    if (m_startSnowParticles.size() != target_n) {
        InitSnowParticles(m_startSnowParticles, target_n);
    }
    StepStartAmbientParticles(m_startSnowParticles, ResolveStartBgEffect(preset_id), dt_sec, elapsed_sec);
}

void ChromeRenderer::ResetStartSnow() {
    m_startSnowParticles.clear();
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

    const int ql_n_draw = (state.show_start_quick_links && state.quick_links)
        ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
    const bool show_add = state.show_start_quick_links && (ql_n_draw < kMaxStartQuickLinks);
    const auto sg = ComputeStartPageGridLayout(swf, shf, ql_n_draw, show_add, s, state.start_grid_cols);
    const float cx_mid = sg.cx_mid;
    const float base_y = sg.base_y;
    const float sb_y = sg.sb_y;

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

    // Per-Preset Ambient Start Page UI Effects (Start Page ONLY, skipped cleanly when Intensity is Off)
    const size_t target_n = ResolveSnowParticleCount(state.snow_intensity);
    if (target_n == 0) {
        if (!m_startSnowParticles.empty()) m_startSnowParticles.clear();
    } else if (m_brDynamic) {
        const StartBgEffectKind eff = ResolveStartBgEffect(state.start_bg_preset);
        if (m_startSnowParticles.size() != target_n) {
            InitSnowParticles(m_startSnowParticles, target_n);
        }
        const float t_sec = m_startEffectElapsedSec;

        if (eff == StartBgEffectKind::Snow) {
            m_brDynamic->SetColor(D2D1::ColorF(0xBAE6FDu, 0.14f));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, 1.5f * s), m_brDynamic.Get());
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = fl.radius_px * s;
                if (fl.layer == 2) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xBAE6FDu, fl.alpha * 0.24f));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r * 2.15f, r * 2.15f), m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0xF8FAFCu, fl.alpha));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
                } else {
                    m_brDynamic->SetColor(D2D1::ColorF(fl.layer == 1 ? 0xE0F2FEu : 0xBAE6FDu, fl.alpha));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
                }
            }
        } else if (eff == StartBgEffectKind::Sakura) {
            // Falling, fluttering cherry blossom petals
            m_brDynamic->SetColor(D2D1::ColorF(0xF9A8D4u, 0.13f));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, swf, 1.5f * s), m_brDynamic.Get());
            D2D1_MATRIX_3X2_F base_xf{};
            m_rt->GetTransform(&base_xf);
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float rx = (fl.radius_px * 1.95f) * s;
                const float ry = (fl.radius_px * 0.92f) * s;
                const float angle_deg = 22.0f * std::sin(t_sec * (fl.drift_freq * 1.8f) + fl.phase) + fl.phase * 18.0f;
                const uint32_t col = (fl.layer == 2) ? 0xFBCFE8u : (fl.layer == 1 ? 0xF9A8D4u : 0xF472B6u);
                m_rt->SetTransform(D2D1::Matrix3x2F::Rotation(angle_deg, D2D1::Point2F(fx, fy)) * base_xf);
                if (fl.layer == 2) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xF472B6u, fl.alpha * 0.22f));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, rx * 1.45f, ry * 1.65f), m_brDynamic.Get());
                }
                m_brDynamic->SetColor(D2D1::ColorF(col, fl.alpha * 0.88f));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, rx, ry), m_brDynamic.Get());
            }
            m_rt->SetTransform(base_xf);
        } else if (eff == StartBgEffectKind::Aurora) {
            // Shimmering vertical aurora curtains + rising cyan stardust
            for (int b = 0; b < 5; ++b) {
                const float bf = static_cast<float>(b);
                const float bx = swf * (0.12f + 0.19f * bf + 0.045f * std::sin(t_sec * (0.26f + 0.05f * bf) + bf * 1.4f));
                const float bw = swf * (0.11f + 0.03f * std::cos(t_sec * 0.35f + bf));
                const float bh = shf * (0.42f + 0.10f * std::sin(t_sec * 0.30f + bf * 2.1f));
                const uint32_t col = (b % 2 == 0) ? 0x2DD4BFu : 0x38BDF8u;
                const float ba = 0.045f + 0.025f * (0.5f + 0.5f * std::sin(t_sec * 0.5f + bf * 1.3f));
                m_brDynamic->SetColor(D2D1::ColorF(col, ba));
                m_rt->FillEllipse(D2D1::Ellipse({bx, bh * 0.28f}, bw, bh * 0.65f), m_brDynamic.Get());
            }
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = (fl.radius_px * 0.82f) * s;
                const float pulse = 0.60f + 0.40f * std::sin(t_sec * 1.4f + fl.phase);
                m_brDynamic->SetColor(D2D1::ColorF(fl.layer == 2 ? 0x99F6E4u : 0x5EEAD4u, fl.alpha * 0.58f * pulse));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
            }
        } else if (eff == StartBgEffectKind::Fireflies) {
            // Warm glowing Nordic Pine forest fireflies
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float pulse = 0.30f + 0.70f * (0.5f + 0.5f * std::sin(t_sec * (1.2f + fl.drift_freq) + fl.phase));
                const float r = (fl.radius_px * 0.95f) * s;
                const uint32_t halo_col = (fl.layer == 2) ? 0xBEF264u : 0x34D399u;
                m_brDynamic->SetColor(D2D1::ColorF(halo_col, fl.alpha * 0.24f * pulse));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r * 3.1f, r * 3.1f), m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(0xECFCCBu, fl.alpha * 0.85f * pulse));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
            }
        } else if (eff == StartBgEffectKind::Bokeh) {
            // Subtle frosted slate glass bokeh orbs (draw every 2nd particle as soft large orb)
            for (size_t idx = 0; idx < m_startSnowParticles.size(); idx += 2) {
                const auto& fl = m_startSnowParticles[idx];
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = (8.0f + fl.radius_px * 5.5f) * s;
                const float pulse = 0.75f + 0.25f * std::sin(t_sec * 0.6f + fl.phase);
                m_brDynamic->SetColor(D2D1::ColorF(fl.layer == 2 ? 0x94A3B8u : 0x64748Bu, 0.055f * pulse));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
                m_brDynamic->SetColor(D2D1::ColorF(0xCBD5E1u, 0.075f * pulse));
                m_rt->DrawEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get(), 0.9f * s);
            }
        } else if (eff == StartBgEffectKind::Starfield) {
            // Twinkling midnight indigo starfield with cross glints on bright stars
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float tw = 0.35f + 0.65f * (0.5f + 0.5f * std::sin(t_sec * (1.8f + fl.drift_freq) + fl.phase));
                const float r = (fl.radius_px * 0.72f) * s;
                m_brDynamic->SetColor(D2D1::ColorF(fl.layer == 2 ? 0xE0E7FFu : 0xA5B4FCu, fl.alpha * tw));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
                if (fl.layer == 2) {
                    const float arm = r * 2.8f;
                    m_brDynamic->SetColor(D2D1::ColorF(0xC7D2FEu, fl.alpha * 0.45f * tw));
                    m_rt->DrawLine({fx - arm, fy}, {fx + arm, fy}, m_brDynamic.Get(), 0.9f * s);
                    m_rt->DrawLine({fx, fy - arm}, {fx, fy + arm}, m_brDynamic.Get(), 0.9f * s);
                }
            }
        } else if (eff == StartBgEffectKind::EmeraldMotes) {
            // Rising bioluminescent emerald mist motes
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = (fl.radius_px * 0.90f) * s;
                const float pulse = 0.65f + 0.35f * std::sin(t_sec * 1.1f + fl.phase);
                if (fl.layer >= 1) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x10B981u, fl.alpha * 0.22f * pulse));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r * 2.5f, r * 2.5f), m_brDynamic.Get());
                }
                m_brDynamic->SetColor(D2D1::ColorF(0x6EE7B7u, fl.alpha * 0.80f * pulse));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
            }
        } else if (eff == StartBgEffectKind::Embers) {
            // Rising warm crimson & amber hearth embers
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = (fl.radius_px * 0.88f) * s;
                const float flicker = 0.55f + 0.45f * std::sin(t_sec * (2.2f + fl.drift_freq) + fl.phase);
                const uint32_t core = (fl.layer == 2) ? 0xFDE68Au : (fl.layer == 1 ? 0xFB7185u : 0xF43F5Eu);
                if (fl.layer >= 1) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xF43F5Eu, fl.alpha * 0.26f * flicker));
                    m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r * 2.4f, r * 2.4f), m_brDynamic.Get());
                }
                m_brDynamic->SetColor(D2D1::ColorF(core, fl.alpha * 0.86f * flicker));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
            }
        } else {
            // Obsidian OLED: ultra-subtle slow-breathing micro-stardust preserving true deep black
            for (const auto& fl : m_startSnowParticles) {
                const float fx = fl.x * swf;
                const float fy = fl.y * shf;
                const float r = (fl.radius_px * 0.55f) * s;
                const float breath = 0.25f + 0.75f * (0.5f + 0.5f * std::sin(t_sec * 0.9f + fl.phase));
                m_brDynamic->SetColor(D2D1::ColorF(0x94A3B8u, fl.alpha * 0.30f * breath));
                m_rt->FillEllipse(D2D1::Ellipse({fx, fy}, r, r), m_brDynamic.Get());
            }
        }
    }

    SYSTEMTIME st_now{};
    GetLocalTime(&st_now);
    // Subtle top-right frosted date & time capsule (optional via Appearance)
    if (state.show_start_clock) {
        const int date_key = ((st_now.wMonth * 32 + st_now.wDay) * 24 + st_now.wHour) * 60 + st_now.wMinute;
        const float dp_h = 26.0f * s;
        if (date_key != m_cachedStartDateKey || m_cachedStartDateWidth <= 0.0f) {
            m_cachedStartDateKey = date_key;
            m_cachedStartDateW = Utf8ToWide(FormatStartDatePill(st_now.wDayOfWeek, st_now.wMonth, st_now.wDay, st_now.wHour, st_now.wMinute));
            m_cachedStartDateWidth = m_subFormat ? MeasureTextWidth(m_cachedStartDateW, m_subFormat.Get(), 300.0f * s, dp_h) : (180.0f * s);
        }
        const float measured_dw = m_cachedStartDateWidth;
        const float dp_w = std::clamp(measured_dw + 26.0f * s, 148.0f * s, 260.0f * s);
        const D2D1_ROUNDED_RECT dp = D2D1::RoundedRect(
            D2D1::RectF(swf - dp_w - 18.0f * s, 14.0f * s, swf - 18.0f * s, 14.0f * s + dp_h),
            13.0f * s, 13.0f * s);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.bar_bg, 0.82f));
            m_rt->FillRoundedRectangle(dp, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(m_theme.border, 0.90f));
            m_rt->DrawRoundedRectangle(dp, m_brDynamic.Get(), 1.0f);
        }
        if (m_subFormat) {
            m_rt->DrawTextW(m_cachedStartDateW.c_str(), static_cast<UINT32>(m_cachedStartDateW.size()),
                            m_subFormat.Get(), dp.rect, m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Brand Header Style: Logo (default), Greeting (time-of-day), or Hidden
    if (state.start_header_style == "greeting") {
        const int cur_hr = static_cast<int>(st_now.wHour);
        if (cur_hr != m_cachedGreetHour || m_cachedGreetW.empty()) {
            m_cachedGreetHour = cur_hr;
            m_cachedGreetW = Utf8ToWide(std::string(GetTimeOfDayGreeting(st_now.wHour)));
            m_cachedGreetWidth = 0.0f;
        }
        const float row_cy = base_y + 28.0f * s;
        if (m_brandFormat) {
            if (m_cachedGreetWidth <= 0.0f) {
                m_cachedGreetWidth = MeasureTextWidth(m_cachedGreetW, m_brandFormat.Get(), std::max<float>(200.0f * s, swf - 40.0f * s), 60.0f * s);
            }
            const float gw = m_cachedGreetWidth;
            const float gx = cx_mid - gw * 0.5f;
            m_rt->DrawTextW(m_cachedGreetW.c_str(), static_cast<UINT32>(m_cachedGreetW.size()), m_brandFormat.Get(),
                            D2D1::RectF(gx, row_cy - 30.0f * s, gx + gw + 16.0f * s, row_cy + 28.0f * s),
                            m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else if (state.start_header_style != "hidden") {
        static const std::wstring kBrandStr = L"BrowseBai";
        const float lsz = 46.0f * s;
        const float gap_b = 14.0f * s;
        if (m_cachedBrandTextW <= 0.0f && m_brandFormat) {
            m_cachedBrandTextW = MeasureTextWidth(kBrandStr, m_brandFormat.Get(), 460.0f * s, 60.0f * s);
        }
        const float text_w = (m_cachedBrandTextW > 0.0f) ? m_cachedBrandTextW : (210.0f * s);
        const float total_bw = lsz + gap_b + text_w;
        const float bx = cx_mid - total_bw * 0.5f;
        const float row_cy = base_y + 28.0f * s;
        if (ID2D1Bitmap* logo_bmp = GetOrLoadBrandLogo()) {
            m_rt->DrawBitmap(logo_bmp, D2D1::RectF(bx, row_cy - lsz * 0.5f, bx + lsz, row_cy + lsz * 0.5f), 1.0f,
                             D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        if (m_brandFormat) {
            m_rt->DrawTextW(kBrandStr.c_str(), static_cast<UINT32>(kBrandStr.size()), m_brandFormat.Get(),
                            D2D1::RectF(bx + lsz + gap_b, row_cy - 30.0f * s, bx + total_bw + 14.0f * s, row_cy + 28.0f * s),
                            m_brText.Get());
        }
        if (m_subFormat) {
            static const std::wstring kSubStr = L"Ultra-light native web browser";
            m_rt->DrawTextW(kSubStr.c_str(), static_cast<UINT32>(kSubStr.size()), m_subFormat.Get(),
                            D2D1::RectF(cx_mid - 160.0f * s, row_cy + 26.0f * s, cx_mid + 160.0f * s, row_cy + 44.0f * s),
                            m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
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
        const float qrad = ResolveChromeCornerRadius(state.chrome_corner_style, 10.0f, local.bottom - local.top, s);
        const D2D1_ROUNDED_RECT qr = D2D1::RoundedRect(local, qrad, qrad);
        if (is_dragged && m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x020617u, 0.48f));
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(local.left - 2.0f * s, local.top + 3.0f * s,
                                              local.right + 2.0f * s, local.bottom + 6.0f * s),
                                  qrad + 1.0f * s, qrad + 1.0f * s),
                m_brDynamic.Get());
        }
        const float ha = is_dragged ? 1.0f : (hovered ? std::clamp(m_hoverAlpha, 0.0f, 1.0f) : 0.0f);
        if (m_brDynamic) {
            const bool is_solid = (state.start_card_style == "solid");
            const bool is_outline = (state.start_card_style == "outline");
            const uint32_t bg_c = is_dragged ? m_theme.hover_bg : (hovered ? m_theme.hover_bg : (is_solid ? m_theme.bar_bg : (is_outline ? m_theme.base_bg : m_theme.pill_bg)));
            const float bg_a = is_dragged ? 0.96f : (is_solid ? 1.0f : (is_outline ? (0.24f + 0.34f * ha) : (0.84f + 0.12f * ha)));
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
            hreg.kind != HitKind::StartRecentTabs) {
            continue;
        }
        D2D1_RECT_F local = hreg.rect;
        local.left -= static_cast<float>(left_w);
        local.right -= static_cast<float>(left_w);
        local.top -= static_cast<float>(top_h);
        local.bottom -= static_cast<float>(top_h);
        const bool hovered = (!state.is_dragging_ql && hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::StartSearch) {
            const bool active_search = state.start_search_focused || state.start_search_has_text;
            const bool glow = state.start_search_focused || hovered;
            const float srad = ResolveChromeCornerRadius(state.chrome_corner_style, (local.bottom - local.top) * 0.5f / s, local.bottom - local.top, s);
            if (m_brDynamic && glow) {
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, state.start_search_focused ? 0.18f : 0.14f));
                m_rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(local.left - 3.0f * s, local.top - 3.0f * s, local.right + 3.0f * s, local.bottom + 3.0f * s),
                                      srad + 3.0f * s, srad + 3.0f * s),
                    m_brDynamic.Get(), 3.0f * s);
            }
            const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(local, srad, srad);
            if (m_brDynamic) {
                if (active_search) {
                    // Opaque fill matches m_startSearchBgBrush for seamless EDIT blend
                    m_brDynamic->SetColor(D2D1::ColorF(m_chromeThemeId == "slate" ? 0x1C2638u : 0x11161Eu, 1.0f));
                } else if (state.start_card_style == "solid") {
                    m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.hover_bg : m_theme.bar_bg, 1.0f));
                } else if (state.start_card_style == "outline") {
                    m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.bar_bg : m_theme.base_bg, hovered ? 0.66f : 0.38f));
                } else {
                    m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.hover_bg : m_theme.pill_bg, 0.92f));
                }
                m_rt->FillRoundedRectangle(sr, m_brDynamic.Get());
            } else {
                m_rt->FillRoundedRectangle(sr, m_brPill.Get());
            }
            m_rt->DrawRoundedRectangle(sr, glow ? m_brAccent.Get() : m_brPillBorder.Get(), glow ? 1.45f : 1.1f);
            const float gx = local.left + 21.0f * s;
            const float gy = (local.top + local.bottom) * 0.5f - 1.0f * s;
            ID2D1Brush* gbr = state.start_search_focused ? m_brAccent.Get() : m_brMuted.Get();
            m_rt->DrawEllipse(D2D1::Ellipse({gx, gy}, 5.2f * s, 5.2f * s), gbr, 1.5f * s);
            m_rt->DrawLine({gx + 3.8f * s, gy + 3.8f * s}, {gx + 7.4f * s, gy + 7.4f * s}, gbr, 1.6f * s, st);
            if (m_textFormat && !active_search) {
                const wchar_t* ph = ((local.right - local.left) > 360.0f * s)
                    ? L"Search the web or type URL...   [Ctrl + K]"
                    : L"Search...";
                m_rt->DrawTextW(ph, static_cast<UINT32>(wcslen(ph)), m_textFormat.Get(),
                                D2D1::RectF(local.left + 38.0f * s, local.top, local.right - 20.0f * s, local.bottom),
                                m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        } else if (hreg.kind == HitKind::StartQuickLink && state.quick_links &&
                   hreg.index >= 0 && hreg.index < static_cast<int>(state.quick_links->size())) {
            if (state.is_dragging_ql && state.drag_ql_index == hreg.index) {
                dragged_ql_reg = &hreg;
            } else {
                draw_ql_card(hreg, false);
            }
        } else if (hreg.kind == HitKind::StartAddQuickLink) {
            const float arad = ResolveChromeCornerRadius(state.chrome_corner_style, 10.0f, local.bottom - local.top, s);
            const D2D1_ROUNDED_RECT ar = D2D1::RoundedRect(local, arad, arad);
            if (m_brDynamic) {
                const bool is_sol = (state.start_card_style == "solid");
                const bool is_out = (state.start_card_style == "outline");
                const float aa = is_sol ? 1.0f : (is_out ? (hovered ? 0.56f : 0.22f) : (hovered ? 0.92f : 0.78f));
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.hover_bg : (is_sol ? m_theme.bar_bg : m_theme.pill_bg), aa));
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
        } else if (hreg.kind == HitKind::StartRecentTabs) {
            const float pr = (local.bottom - local.top) * 0.5f;
            const D2D1_ROUNDED_RECT br = D2D1::RoundedRect(local, pr, pr);
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hovered ? m_theme.hover_bg : m_theme.bar_bg, hovered ? 0.94f : 0.86f));
                m_rt->FillRoundedRectangle(br, m_brDynamic.Get());
            }
            m_rt->DrawRoundedRectangle(br, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.15f : 0.9f);
            static const std::wstring kRecentLbl = L"Recent Tabs";
            const float bh = std::max<float>(12.0f, local.bottom - local.top);
            const float bw_btn = std::max<float>(24.0f, local.right - local.left);
            if (m_cachedRecentLblW <= 0.0f && m_textFormat) {
                m_cachedRecentLblW = MeasureTextWidth(kRecentLbl, m_textFormat.Get(), 220.0f * s, bh);
            }
            const float tw = std::min<float>(bw_btn - 28.0f * s, (m_cachedRecentLblW > 0.0f) ? m_cachedRecentLblW : (72.0f * s));
            const float ico_w = 13.0f * s;
            const float ico_gap = 7.0f * s;
            const float start_x = std::max<float>(local.left + 12.0f * s, (local.left + local.right - (ico_w + ico_gap + tw)) * 0.5f);
            const float icx = start_x + ico_w * 0.5f;
            const float icy = (local.top + local.bottom) * 0.5f;
            const float tx = start_x + ico_w + ico_gap;
            ID2D1Brush* ic_br = hovered ? m_brAccent.Get() : m_brMuted.Get();
            m_rt->DrawEllipse(D2D1::Ellipse({icx, icy}, 5.6f * s, 5.6f * s), ic_br, 1.3f * s);
            m_rt->DrawLine({icx, icy - 3.1f * s}, {icx, icy + 0.2f * s}, ic_br, 1.25f * s, st);
            m_rt->DrawLine({icx, icy + 0.2f * s}, {icx + 2.5f * s, icy + 1.5f * s}, ic_br, 1.25f * s, st);
            if (m_textFormat) {
                m_rt->DrawTextW(kRecentLbl.c_str(), static_cast<UINT32>(kRecentLbl.size()), m_textFormat.Get(),
                                D2D1::RectF(tx, local.top, local.right - 10.0f * s, local.bottom),
                                hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
    }
    if (dragged_ql_reg) {
        draw_ql_card(*dragged_ql_reg, true);
    }
    if (m_subFormat && shf >= 360.0f * s) {
        wchar_t fbuf[128];
        const wchar_t* th_lbl = (m_chromeThemeId == "slate") ? L"Classic Slate" : L"Stealth OLED";
        const int flen = std::swprintf(fbuf, 128, L"BrowseBai v3.8.0  \u00B7  %ls  \u00B7  %llu MB RAM  \u00B7  Privacy Guard Active",
                                       th_lbl, static_cast<unsigned long long>(state.total_ram_mb));
        if (flen > 0) {
            m_rt->DrawTextW(fbuf, static_cast<UINT32>(flen), m_subFormat.Get(),
                            D2D1::RectF(16.0f * s, shf - 26.0f * s, swf - 16.0f * s, shf - 8.0f * s),
                            m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }
}

} // namespace browsebai
