    auto draw_start = [&]() {
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(0x0B0F17));
                m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(start_h)), m_brDynamic.Get());
            }

            const float max_cw = std::min<float>(620.0f * s, wf - 48.0f * s);
            const float cx_mid = wf * 0.5f;
            const float left_x = cx_mid - max_cw * 0.5f;
            const float content_h = 372.0f * s;
            const float base_y = std::max<float>(24.0f * s, (static_cast<float>(start_h) - content_h) * 0.40f);

            // Time-of-day greeting ("Good morning/afternoon/evening, let's explore")
            SYSTEMTIME st_now{};
            GetLocalTime(&st_now);
            const std::wstring greet = Utf8ToWide(std::string(GetTimeOfDayGreeting(st_now.wHour)));
            if (m_brandFormat) {
                m_rt->DrawTextW(greet.c_str(), static_cast<UINT32>(greet.size()), m_brandFormat.Get(),
                                D2D1::RectF(left_x, base_y + 12.0f * s, left_x + max_cw, base_y + 56.0f * s), m_brText.Get());
            }

            // Compact floating status pill beneath greeting
            {
                const size_t open_n = state.tabs ? state.tabs->Tabs().size() : 1;
                const size_t sleep_n = state.tabs ? state.tabs->SuspendedTabCount() : 0;
                const std::wstring eng = state.search_engine_name.empty() ? L"Google" : state.search_engine_name;
                m_scratchSub.clear();
                m_scratchSub.append(L"BrowseBai  \u2022  ");
                m_scratchSub.append(eng);
                m_scratchSub.append(L"  \u2022  ");
                m_scratchSub.append(std::to_wstring(open_n));
                m_scratchSub.append(open_n == 1 ? L" tab" : L" tabs");
                if (sleep_n > 0) {
                    m_scratchSub.append(L" (");
                    m_scratchSub.append(std::to_wstring(sleep_n));
                    m_scratchSub.append(L" sleeping)");
                }
                const float pill_w = std::min<float>(340.0f * s, max_cw);
                const D2D1_ROUNDED_RECT sp = D2D1::RoundedRect(
                    D2D1::RectF(cx_mid - pill_w * 0.5f, base_y + 64.0f * s, cx_mid + pill_w * 0.5f, base_y + 90.0f * s),
                    13.0f * s, 13.0f * s);
                m_rt->FillRoundedRectangle(sp, m_brNav.Get());
                m_rt->DrawRoundedRectangle(sp, m_brPillBorder.Get(), 1.0f);
                if (m_subFormat) {
                    m_rt->DrawTextW(m_scratchSub.c_str(), static_cast<UINT32>(m_scratchSub.size()),
                                    m_subFormat.Get(), sp.rect, m_brMuted.Get());
                }
            }

            // Paint Floating Search Pill & 2x4 Shortcut Cards
            for (const auto& hreg : m_hits) {
                if (hreg.kind != HitKind::StartSearch &&
                    hreg.kind != HitKind::StartQuickLink && hreg.kind != HitKind::StartAddQuickLink) {
                    continue;
                }
                D2D1_RECT_F local = hreg.rect;
                local.top -= static_cast<float>(top_h);
                local.bottom -= static_cast<float>(top_h);
                const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

                if (hreg.kind == HitKind::StartSearch) {
                    const float pr = (local.bottom - local.top) * 0.5f;
                    const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(local, pr, pr);
                    m_rt->FillRoundedRectangle(sr, m_brNav.Get());
                    m_rt->DrawRoundedRectangle(sr, m_brAccent.Get(), hovered ? 1.8f : 1.15f);
                    DrawSecurityIcon(UrlSecurityKind::Internal, D2D1::RectF(local.left + 14.0f * s, local.top, local.left + 36.0f * s, local.bottom));
                    m_scratchLabel.clear();
                    m_scratchLabel.append(L"Search or type URL...");
                    if (m_textFormat) {
                        m_rt->DrawTextW(m_scratchLabel.c_str(), static_cast<UINT32>(m_scratchLabel.size()), m_textFormat.Get(),
                                        D2D1::RectF(local.left + 42.0f * s, local.top, local.right - 20.0f * s, local.bottom),
                                        m_brMuted.Get());
                    }
                } else if (hreg.kind == HitKind::StartQuickLink && state.quick_links &&
                           hreg.index >= 0 && hreg.index < static_cast<int>(state.quick_links->size())) {
                    const auto& ql = (*state.quick_links)[static_cast<size_t>(hreg.index)];
                    const D2D1_ROUNDED_RECT qr = D2D1::RoundedRect(local, 14.0f * s, 14.0f * s);
                    m_rt->FillRoundedRectangle(qr, hovered ? m_brTabActive.Get() : m_brNav.Get());
                    m_rt->DrawRoundedRectangle(qr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.3f : 1.0f);

                    const float isz = 26.0f * s;
                    const float ix = (local.left + local.right - isz) * 0.5f;
                    const float iy = local.top + 16.0f * s;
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
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_badgeFormat.Get(),
                                        D2D1::RectF(local.left + 8.0f * s, local.bottom - 30.0f * s, local.right - 8.0f * s, local.bottom - 8.0f * s),
                                        m_brText.Get());
                    }
                } else if (hreg.kind == HitKind::StartAddQuickLink) {
                    const D2D1_ROUNDED_RECT ar = D2D1::RoundedRect(local, 14.0f * s, 14.0f * s);
                    m_rt->FillRoundedRectangle(ar, hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_rt->DrawRoundedRectangle(ar, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.3f : 1.0f);
                    const float cx = (local.left + local.right) * 0.5f;
                    const float cy = local.top + 29.0f * s;
                    m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 12.0f * s, 12.0f * s), m_brMuted.Get(), 1.2f * s);
                    m_rt->DrawLine({cx - 5.0f * s, cy}, {cx + 5.0f * s, cy}, m_brAccent.Get(), 1.5f * s);
                    m_rt->DrawLine({cx, cy - 5.0f * s}, {cx, cy + 5.0f * s}, m_brAccent.Get(), 1.5f * s);
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(L"Add shortcut", 12, m_badgeFormat.Get(),
                                        D2D1::RectF(local.left + 6.0f * s, local.bottom - 30.0f * s, local.right - 6.0f * s, local.bottom - 8.0f * s),
                                        m_brMuted.Get());
                    }
                }
            }

            // Subtle Design 1 footer line
            if (m_subFormat) {
                const wchar_t* foot = state.shield_enabled
                    ? L"BrowseBai v1.8.2  \u2022  Ad Shield Active  \u2022  Right-click any shortcut to remove"
                    : L"BrowseBai v1.8.2  \u2022  Ad Shield Paused  \u2022  Right-click any shortcut to remove";
                m_rt->DrawTextW(foot, static_cast<UINT32>(wcslen(foot)), m_subFormat.Get(),
                                D2D1::RectF(left_x, static_cast<float>(start_h) - 34.0f * s, left_x + max_cw, static_cast<float>(start_h) - 10.0f * s),
                                m_brMuted.Get());
            }
    };

#include "chrome_renderer.hpp"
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
    m.tab_bar_h = ScalePx(38, m.scale);
    m.nav_bar_h = ScalePx(40, m.scale);
    m.chrome_h = m.tab_bar_h + m.nav_bar_h;
    m.bookmarks_bar_h = ScalePx(28, m.scale);
    m.update_bar_h = ScalePx(40, m.scale);
    m.perm_bar_h = ScalePx(36, m.scale);
    m.prompt_bar_h = ScalePx(36, m.scale);
    m.find_bar_h = ScalePx(36, m.scale);
    m.download_bar_h = ScalePx(38, m.scale);
    m.win_btn_w = ScalePx(46, m.scale);
    m.tab_max_w = ScalePx(220, m.scale);
    m.tab_min_w = ScalePx(104, m.scale);
    m.pinned_tab_w = ScalePx(40, m.scale);
    m.url_left = ScalePx(146, m.scale);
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
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf()));
    RecreateTextFormats();
    BuildCachedGeometries();
}

void ChromeRenderer::SetAccentRgb(uint32_t rgb) {
    m_accentRgb = rgb;
    if (m_brAccent) {
        m_brAccent->SetColor(D2D1::ColorF(rgb));
    }
}

void ChromeRenderer::SetDpi(UINT dpi) {
    m_metrics = ChromeLayoutMetrics::ForDpi(dpi);
    RecreateTextFormats();
    m_topStrip.Release();
    m_botStrip.Release();
    m_startStrip.Release();
}

void ChromeRenderer::RecreateTextFormats() {
    m_textFormat.Reset();
    m_badgeFormat.Reset();
    m_brandFormat.Reset();
    m_subFormat.Reset();
    if (!m_dwrite) return;

    m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               12.5f * m_metrics.scale, L"en-us", m_textFormat.GetAddressOf());
    if (m_textFormat) {
        m_textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        m_textFormat->SetTrimming(&trim, nullptr);
    }
    m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               11.0f * m_metrics.scale, L"en-us", m_badgeFormat.GetAddressOf());
    if (m_badgeFormat) {
        m_badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                               34.0f * m_metrics.scale, L"en-us", m_brandFormat.GetAddressOf());
    if (m_brandFormat) {
        m_brandFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_brandFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    m_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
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
            sink->BeginFigure({-4.4f, -5.6f}, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine({4.4f, -5.6f});
            sink->AddLine({4.4f, 5.6f});
            sink->AddLine({0.0f, 2.2f});
            sink->AddLine({-4.4f, 5.6f});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }
}

void ChromeRenderer::PruneTab(int tab_id) {
    m_faviconCache.erase(tab_id);
    m_tabAnimX.erase(tab_id);
    m_hitsDirty = true;
}

void ChromeRenderer::PruneExtensionIcon(const std::wstring& ext_id) {
    m_extIconCache.erase(ext_id);
    m_hitsDirty = true;
}

void ChromeRenderer::ReleaseOffscreenStrips() {
    m_topStrip.Release();
    m_botStrip.Release();
    m_startStrip.Release();
}

void ChromeRenderer::ReleaseResources() {
    m_faviconCache.clear();
    m_extIconCache.clear();
    m_qlIconCache.clear();
    m_brandLogoBitmap.Reset();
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
    m_rt.Reset();
    m_hwndTarget.Reset();
    m_dcTarget.Reset();
    m_topStrip.Release();
    m_botStrip.Release();
    m_startStrip.Release();
}

bool ChromeRenderer::EnsureRenderTarget(int w, int h) {
    if (m_rt) {
        if (m_hwndTarget && w > 0 && h > 0) {
            const D2D1_SIZE_U cur = m_hwndTarget->GetPixelSize();
            if (cur.width != static_cast<UINT32>(w) || cur.height != static_cast<UINT32>(h)) {
                if (FAILED(m_hwndTarget->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h))))) {
                    ReleaseResources();
                } else {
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

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    // Primary GPU-backed path: ID2D1HwndRenderTarget (zero GDI DIB BitBlt, respects WS_CLIPCHILDREN)
    if (m_hwnd && w > 0 && h > 0) {
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
            m_hwnd,
            D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)),
            D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (SUCCEEDED(m_d2dFactory->CreateHwndRenderTarget(props, hwnd_props, m_hwndTarget.GetAddressOf())) && m_hwndTarget) {
            m_rt = m_hwndTarget;
        }
    }

    // Automatic fallback if hardware HWND target is unavailable
    if (!m_rt) {
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, m_dcTarget.GetAddressOf())) || !m_dcTarget) {
            return false;
        }
        m_rt = m_dcTarget;
    }

    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x121824), m_brNav.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x182030), m_brTabActive.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x141B29), m_brTabHover.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x171F2E), m_brPill.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x243044), m_brPillBorder.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(m_accentRgb), m_brAccent.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xA855F7), m_brPrivate.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE2E8F0), m_brText.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), m_brMuted.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xE11D48), m_brDanger.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0xF59E0B), m_brWarn.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x10B981), m_brOk.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x122536), m_brPromptBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x0D2B22), m_brUpdateBg.GetAddressOf());
    m_rt->CreateSolidColorBrush(D2D1::ColorF(0x818CF8), m_brDynamic.GetAddressOf());
    return true;
}

int ChromeRenderer::TopChromeTotalHeight(bool is_fullscreen, bool show_bm, bool has_update,
                                         bool has_perm, bool has_prompt, bool find_visible) const {
    if (is_fullscreen) return 0;
    int h = m_metrics.chrome_h;
    if (show_bm) h += m_metrics.bookmarks_bar_h;
    if (has_update) h += m_metrics.update_bar_h;
    if (has_perm) h += m_metrics.perm_bar_h;
    if (has_prompt) h += m_metrics.prompt_bar_h;
    if (find_visible) h += m_metrics.find_bar_h;
    return h;
}

int ChromeRenderer::UpdateBarTopY(bool show_bm) const {
    return m_metrics.chrome_h + (show_bm ? m_metrics.bookmarks_bar_h : 0);
}

int ChromeRenderer::PermBarTopY(bool show_bm, bool has_update) const {
    return UpdateBarTopY(show_bm) + (has_update ? m_metrics.update_bar_h : 0);
}

int ChromeRenderer::PromptBarTopY(bool show_bm, bool has_update, bool has_perm) const {
    return PermBarTopY(show_bm, has_update) + (has_perm ? m_metrics.perm_bar_h : 0);
}

int ChromeRenderer::FindBarTopY(bool show_bm, bool has_update, bool has_perm, bool has_prompt) const {
    return PromptBarTopY(show_bm, has_update, has_perm) + (has_prompt ? m_metrics.prompt_bar_h : 0);
}

int ChromeRenderer::UrlEditLeftInset(int blocked_count) const {
    const float s = m_metrics.scale;
    return static_cast<int>(std::lround((blocked_count > 0 ? 74.0f : 56.0f) * s));
}

int ChromeRenderer::RightToolbarWidth(bool show_zoom_pill, bool show_media_pill, size_t pinned_ext_count) const {
    const float s = m_metrics.scale;
    const size_t capped = std::min<size_t>(6, pinned_ext_count);
    float w = 154.0f * s;
    if (capped > 0) w += static_cast<float>(capped) * 34.0f * s + 6.0f * s;
    if (show_media_pill) w += 36.0f * s;
    if (show_zoom_pill) w += 54.0f * s;
    return static_cast<int>(std::lround(w));
}

bool ChromeRenderer::StepTabAnimations(const ChromeRenderState& state, float dt_sec) {
    if (!state.tabs || state.is_fullscreen) return false;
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

    const float alpha = ComputeExpSmoothAlpha(dt_sec, 18.0f);
    float target_x = 8.0f * s - state.tab_scroll_x;
    bool moving = false;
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
        auto it = m_tabAnimX.find(tab->id);
        if (it == m_tabAnimX.end()) {
            m_tabAnimX[tab->id] = target_x;
        } else {
            const float next_x = LerpTabX(it->second, target_x, alpha);
            if (std::abs(next_x - target_x) > 0.35f) {
                moving = true;
            }
            it->second = next_x;
        }
        target_x += tw;
    }
    if (moving) m_hitsDirty = true;
    // Smooth 60fps eased hover fade for floating pills & cards
    if (state.hover.kind != m_lastHoverKind || state.hover.index != m_lastHoverIdx) {
        m_lastHoverKind = state.hover.kind;
        m_lastHoverIdx = state.hover.index;
        m_hoverAlpha = (state.hover.kind == HitKind::None) ? 0.0f : 0.25f;
    }
    const float target_hover = (state.hover.kind == HitKind::None) ? 0.0f : 1.0f;
    if (std::abs(m_hoverAlpha - target_hover) > 0.015f) {
        const float ha = ComputeExpSmoothAlpha(dt_sec, 20.0f);
        m_hoverAlpha += (target_hover - m_hoverAlpha) * ha;
        moving = true;
    } else {
        m_hoverAlpha = target_hover;
    }
    return moving;
}

int ChromeRenderer::BottomChromeHeight(bool is_fullscreen, bool has_download_bar) const {
    if (is_fullscreen) return 0;
    return has_download_bar ? m_metrics.download_bar_h : 0;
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
    const float tab_h = static_cast<float>(m_metrics.tab_bar_h);
    const float win_w = static_cast<float>(m_metrics.win_btn_w);

    // Window controls (always on top right)
    m_hits.push_back({HitKind::Close, -1, D2D1::RectF(w - win_w, 0, static_cast<float>(w), tab_h)});
    m_hits.push_back({HitKind::Maximize, -1, D2D1::RectF(w - win_w * 2.0f, 0, w - win_w, tab_h)});
    m_hits.push_back({HitKind::Minimize, -1, D2D1::RectF(w - win_w * 3.0f, 0, w - win_w * 2.0f, tab_h)});

    // Horizontal tabs with compact pinned pills and scroll clamping
    const float strip_right_limit = static_cast<float>(w) - win_w * 3.0f - 40.0f * s;
    const float strip_avail = std::max<float>(120.0f, strip_right_limit - 8.0f * s);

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

    float x = 8.0f * s - state.tab_scroll_x;
    const int tab_count = state.tabs ? static_cast<int>(state.tabs->Tabs().size()) : 0;
    const int active_idx_hit = state.tabs ? state.tabs->ActiveIndex() : -1;
    std::wstring prev_group;
    for (int i = 0; i < tab_count; ++i) {
        const auto& tab = state.tabs->Tabs()[i];
        if (!tab->group_name.empty() && tab->group_name != prev_group) {
            const float gw = std::clamp(static_cast<float>(tab->group_name.size()) * 7.2f * s + 18.0f * s, 44.0f * s, 92.0f * s);
            D2D1_RECT_F gr = D2D1::RectF(x, 7.0f * s, x + gw, tab_h - 5.0f * s);
            if (gr.right > 4.0f * s && gr.left < strip_right_limit) {
                HitRegion hr;
                hr.kind = HitKind::TabGroupPill;
                hr.index = i;
                hr.rect = gr;
                hr.group_name = tab->group_name;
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
        auto anim_it = m_tabAnimX.find(tab->id);
        const float draw_x = (anim_it != m_tabAnimX.end()) ? anim_it->second : x;
        if (anim_it == m_tabAnimX.end()) m_tabAnimX[tab->id] = x;
        D2D1_RECT_F tr = D2D1::RectF(draw_x, 5.0f * s, draw_x + tw - 6.0f * s, tab_h - 5.0f * s);
        if (tr.right > 4.0f * s && tr.left < strip_right_limit) {
            D2D1_RECT_F clipped_tr = tr;
            clipped_tr.left = std::max<float>(clipped_tr.left, 4.0f * s);
            clipped_tr.right = std::min<float>(clipped_tr.right, strip_right_limit);
            if (!tab->is_pinned) {
                D2D1_RECT_F cr = D2D1::RectF(tr.right - 22.0f * s, 10.0f * s, tr.right - 6.0f * s, 26.0f * s);
                if (cr.right <= strip_right_limit && cr.left >= 4.0f * s) {
                    m_hits.push_back({HitKind::TabClose, i, cr});
                }
                if (tab->is_playing_audio || tab->is_muted) {
                    D2D1_RECT_F mr = D2D1::RectF(tr.right - 46.0f * s, 9.0f * s, tr.right - 24.0f * s, 27.0f * s);
                    if (mr.right <= strip_right_limit && mr.left >= 4.0f * s) {
                        m_hits.push_back({HitKind::TabMute, i, mr});
                    }
                }
            }
            m_hits.push_back({HitKind::Tab, i, clipped_tr});
        }
        x += tw;
    }

    const float plus_x = std::min<float>(x + 4.0f * s, strip_right_limit + 4.0f * s);
    m_hits.push_back({HitKind::NewTab, -1, D2D1::RectF(plus_x, 5.0f * s, plus_x + 26.0f * s, 30.0f * s)});

    // Nav bar buttons
    const float ny1 = tab_h + 5.0f * s;
    const float ny2 = static_cast<float>(m_metrics.chrome_h) - 5.0f * s;
    m_hits.push_back({HitKind::Back, -1, D2D1::RectF(10.0f * s, ny1, 42.0f * s, ny2)});
    m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(44.0f * s, ny1, 76.0f * s, ny2)});
    m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(78.0f * s, ny1, 110.0f * s, ny2)});
    m_hits.push_back({HitKind::Home, -1, D2D1::RectF(112.0f * s, ny1, 144.0f * s, ny2)});
    const float shield_left = static_cast<float>(m_metrics.url_left) + 28.0f * s;
    const float shield_w = (state.blocked_count > 0 ? 42.0f : 24.0f) * s;
    m_hits.push_back({HitKind::ShieldToggle, -1, D2D1::RectF(shield_left, ny1 + 1.0f * s, shield_left + shield_w, ny2 - 1.0f * s)});

    float rx = static_cast<float>(w) - 6.0f * s;
    auto push_right = [&](HitKind k, int idx, float bw) {
        m_hits.push_back({k, idx, D2D1::RectF(rx - bw, ny1, rx, ny2)});
        rx -= (bw + 4.0f * s);
    };
    push_right(HitKind::AppMenu, -1, 32.0f * s);
    push_right(HitKind::Extensions, -1, 32.0f * s);
    push_right(HitKind::Downloads, -1, 32.0f * s);
    push_right(HitKind::Bookmark, -1, 32.0f * s);

    if (state.pinned_extensions && !state.pinned_extensions->empty()) {
        rx -= 4.0f * s;
        const size_t count = std::min<size_t>(6, state.pinned_extensions->size());
        for (int i = static_cast<int>(count) - 1; i >= 0; --i) {
            push_right(HitKind::PinnedExtension, i, 30.0f * s);
        }
    }
    if (state.has_audible_tab) {
        push_right(HitKind::MediaMuteAll, -1, 32.0f * s);
    }
    if (state.show_zoom_pill) {
        push_right(HitKind::ZoomReset, -1, 48.0f * s);
    }

    if (state.show_bookmarks_bar && state.bookmarks) {
        const float by1 = static_cast<float>(BookmarksBarTopY()) + 3.0f * s;
        const float by2 = static_cast<float>(BookmarksBarTopY() + m_metrics.bookmarks_bar_h) - 3.0f * s;
        float bx = 10.0f * s;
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
        const float uy_top = static_cast<float>(UpdateBarTopY(state.show_bookmarks_bar));
        const float uy1 = uy_top + 6.0f * s;
        const float uy2 = uy_top + static_cast<float>(m_metrics.update_bar_h) - 6.0f * s;
        m_hits.push_back({HitKind::UpdateInstall, -1, D2D1::RectF(w - 274.0f * s, uy1, w - 166.0f * s, uy2)});
        m_hits.push_back({HitKind::UpdateSettings, -1, D2D1::RectF(w - 160.0f * s, uy1, w - 88.0f * s, uy2)});
        m_hits.push_back({HitKind::UpdateDismiss, -1, D2D1::RectF(w - 82.0f * s, uy1, w - 12.0f * s, uy2)});
    }

    if (state.has_perm_banner) {
        const float ry_top = static_cast<float>(PermBarTopY(state.show_bookmarks_bar, state.has_update_banner));
        const float ry1 = ry_top + 5.0f * s;
        const float ry2 = ry_top + static_cast<float>(m_metrics.perm_bar_h) - 5.0f * s;
        m_hits.push_back({HitKind::PermAllow, -1, D2D1::RectF(w - 236.0f * s, ry1, w - 166.0f * s, ry2)});
        m_hits.push_back({HitKind::PermOnce, -1, D2D1::RectF(w - 160.0f * s, ry1, w - 90.0f * s, ry2)});
        m_hits.push_back({HitKind::PermBlock, -1, D2D1::RectF(w - 84.0f * s, ry1, w - 12.0f * s, ry2)});
    }

    if (state.has_prompt_bar) {
        const float py_top = static_cast<float>(PromptBarTopY(state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner));
        const float py1 = py_top + 5.0f * s;
        const float py2 = py_top + static_cast<float>(m_metrics.prompt_bar_h) - 5.0f * s;
        m_hits.push_back({HitKind::PromptEnable, -1, D2D1::RectF(w - 236.0f * s, py1, w - 166.0f * s, py2)});
        m_hits.push_back({HitKind::PromptDisable, -1, D2D1::RectF(w - 160.0f * s, py1, w - 90.0f * s, py2)});
        m_hits.push_back({HitKind::PromptReview, -1, D2D1::RectF(w - 84.0f * s, py1, w - 12.0f * s, py2)});
    }

    if (state.find_visible) {
        const float fy = static_cast<float>(FindBarTopY(state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner, state.has_prompt_bar));
        const float fy1 = fy + 5.0f * s;
        const float fy2 = fy + static_cast<float>(m_metrics.find_bar_h) - 5.0f * s;
        m_hits.push_back({HitKind::FindPrev, -1, D2D1::RectF(w - 110.0f * s, fy1, w - 80.0f * s, fy2)});
        m_hits.push_back({HitKind::FindNext, -1, D2D1::RectF(w - 76.0f * s, fy1, w - 46.0f * s, fy2)});
        m_hits.push_back({HitKind::FindClose, -1, D2D1::RectF(w - 40.0f * s, fy1, w - 12.0f * s, fy2)});
    }

    if (state.has_download_bar) {
        const float dy1 = static_cast<float>(h - m_metrics.download_bar_h) + 6.0f * s;
        const float dy2 = static_cast<float>(h) - 6.0f * s;
        m_hits.push_back({HitKind::DlPauseResume, -1, D2D1::RectF(w - 210.0f * s, dy1, w - 134.0f * s, dy2)});
        m_hits.push_back({HitKind::DlOpenFolder, -1, D2D1::RectF(w - 128.0f * s, dy1, w - 48.0f * s, dy2)});
        m_hits.push_back({HitKind::DlDismiss, -1, D2D1::RectF(w - 42.0f * s, dy1, w - 12.0f * s, dy2)});
    }
    if (state.has_split_view) {
        const int top_y = TopChromeTotalHeight(false, state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner, state.has_prompt_bar, state.find_visible);
        const int bot_h = BottomChromeHeight(false, state.has_download_bar);
        const float dx = static_cast<float>(state.split_divider_x);
        m_hits.push_back({HitKind::SplitDivider, -1, D2D1::RectF(dx - 4.0f, static_cast<float>(top_y), dx + 4.0f, static_cast<float>(h - bot_h))});
    }
    if (state.show_native_start) {
        const int top_y = TopChromeTotalHeight(false, state.show_bookmarks_bar, state.has_update_banner,
                                               state.has_perm_banner, state.has_prompt_bar, state.find_visible);
        const int bot_h = BottomChromeHeight(false, state.has_download_bar);
        const float area_h = std::max<float>(240.0f, static_cast<float>(h - top_y - bot_h));
        const float max_cw = std::min<float>(620.0f * s, static_cast<float>(w) - 48.0f * s);
        const float cx_mid = static_cast<float>(w) * 0.5f;
        const float left_x = cx_mid - max_cw * 0.5f;
        const float content_h = 372.0f * s;
        const float base_y = static_cast<float>(top_y) + std::max<float>(24.0f * s, (area_h - content_h) * 0.40f);

        // Floating rounded search pill
        const float sb_w = std::min<float>(560.0f * s, max_cw);
        const float sb_x = cx_mid - sb_w * 0.5f;
        const float sb_y = base_y + 114.0f * s;
        m_hits.push_back({HitKind::StartSearch, -1, D2D1::RectF(sb_x, sb_y, sb_x + sb_w, sb_y + 46.0f * s)});

        // Design 1: 2x4 Modern Floating Shortcut Card Grid (up to 7 quick links + "+ Add shortcut")
        const float grid_y = sb_y + 70.0f * s;
        const float gap = 14.0f * s;
        const int cols = 4;
        const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float card_h = 84.0f * s;
        const int ql_n = state.quick_links ? std::min<int>(7, static_cast<int>(state.quick_links->size())) : 0;
        for (int i = 0; i < ql_n; ++i) {
            const int row = i / cols;
            const int col = i % cols;
            const float cx = left_x + static_cast<float>(col) * (card_w + gap);
            const float cy = grid_y + static_cast<float>(row) * (card_h + gap);
            m_hits.push_back({HitKind::StartQuickLink, i, D2D1::RectF(cx, cy, cx + card_w, cy + card_h)});
        }
        const int add_slot = ql_n;
        const int add_row = add_slot / cols;
        const int add_col = add_slot % cols;
        const float ax = left_x + static_cast<float>(add_col) * (card_w + gap);
        const float ay = grid_y + static_cast<float>(add_row) * (card_h + gap);
        m_hits.push_back({HitKind::StartAddQuickLink, -1, D2D1::RectF(ax, ay, ax + card_w, ay + card_h)});
    }
    m_hitsDirty = false;
}

HitRegion ChromeRenderer::HitTestPoint(float px, float py) const {
    for (const auto& h : m_hits) {
        if (px >= h.rect.left && px <= h.rect.right && py >= h.rect.top && py <= h.rect.bottom) {
            return h;
        }
    }
    return {};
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
        case HitKind::TabClose: return L"Close Tab (Ctrl+W)";
        case HitKind::TabMute: return L"Mute / Unmute Tab";
        case HitKind::ZoomReset: return L"Reset Zoom (Ctrl+0)";
        case HitKind::MediaMuteAll: return L"Mute/Unmute All Audio (Ctrl+Shift+M) | Right-click: PiP";
        case HitKind::Bookmark: return L"Bookmark Page (Ctrl+D)";
        case HitKind::HistoryBtn: return L"History (Ctrl+H)";
        case HitKind::Downloads: return L"Downloads (Ctrl+J)";
        case HitKind::Extensions: return L"Extensions & Store";
        case HitKind::Settings: return L"Settings & Updates (Ctrl+,)";
        case HitKind::AppMenu: return L"BrowseBai Menu (Tabs, Zoom, Print, Tools, Settings)";
        case HitKind::Minimize: return L"Minimize";
        case HitKind::Maximize: return L"Maximize / Restore";
        case HitKind::Close: return L"Close BrowseBai";
        case HitKind::FindPrev: return L"Previous Match (Shift+Enter)";
        case HitKind::FindNext: return L"Next Match (Enter)";
        case HitKind::FindClose: return L"Close Find Bar (Esc)";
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
        std::wstring cnt = (blocked_count > 99) ? L"99+" : std::to_wstring(blocked_count);
        m_rt->DrawTextW(cnt.c_str(), static_cast<UINT32>(cnt.size()), m_badgeFormat.Get(),
                              D2D1::RectF(sx + 6.0f * s, r.top, r.right - 2.0f * s, r.bottom),
                              enabled ? m_brAccent.Get() : m_brMuted.Get());
    }
}

void ChromeRenderer::DrawStartTileIcon(int tile_idx, const D2D1_RECT_F& r, ID2D1Brush* brush) {
    const float s = m_metrics.scale;
    const float cx = (r.left + r.right) * 0.5f;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1StrokeStyle* st = m_roundStroke.Get();
    const float lw = 1.6f * s;

    switch (tile_idx) {
        case 0: // Bookmarks
            DrawGlyph(HitKind::Bookmark, r, brush, false);
            break;
        case 1: // History
            DrawGlyph(HitKind::HistoryBtn, r, brush, false);
            break;
        case 2: // Downloads
            DrawGlyph(HitKind::Downloads, r, brush, false);
            break;
        case 3: // Extensions
            DrawGlyph(HitKind::Extensions, r, brush, false);
            break;
        case 4: // Settings
            DrawGlyph(HitKind::Settings, r, brush, false);
            break;
        case 5: // Reopen Tab
            m_rt->DrawLine({cx - 5.5f * s, cy - 1.5f * s}, {cx + 4.0f * s, cy - 1.5f * s}, brush, lw, st);
            m_rt->DrawLine({cx - 5.5f * s, cy - 1.5f * s}, {cx - 2.2f * s, cy - 4.8f * s}, brush, lw, st);
            m_rt->DrawLine({cx - 5.5f * s, cy - 1.5f * s}, {cx - 2.2f * s, cy + 1.8f * s}, brush, lw, st);
            m_rt->DrawLine({cx + 4.0f * s, cy - 1.5f * s}, {cx + 4.0f * s, cy + 4.5f * s}, brush, lw, st);
            m_rt->DrawLine({cx - 3.5f * s, cy + 4.5f * s}, {cx + 4.0f * s, cy + 4.5f * s}, brush, lw, st);
            break;
        case 6: // Chrome Store
            m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 6.2f * s, 6.2f * s), brush, lw, st);
            m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 2.4f * s, 2.4f * s), brush, lw, st);
            m_rt->DrawLine({cx, cy - 2.4f * s}, {cx + 5.6f * s, cy - 2.4f * s}, brush, lw, st);
            break;
        case 7: // Edge Store
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f * s, cy - 2.5f * s, cx + 5.5f * s, cy + 6.0f * s), 1.8f * s, 1.8f * s), brush, lw, st);
            m_rt->DrawLine({cx - 3.0f * s, cy - 2.5f * s}, {cx - 3.0f * s, cy - 5.5f * s}, brush, lw, st);
            m_rt->DrawLine({cx + 3.0f * s, cy - 2.5f * s}, {cx + 3.0f * s, cy - 5.5f * s}, brush, lw, st);
            m_rt->DrawLine({cx - 3.0f * s, cy - 5.5f * s}, {cx + 3.0f * s, cy - 5.5f * s}, brush, lw, st);
            break;
        case 8: // Updates
            DrawGlyph(HitKind::Reload, r, brush, false);
            break;
        case 9: // InPrivate
            m_rt->DrawLine({cx, cy - 6.0f * s}, {cx + 5.5f * s, cy - 2.2f * s}, m_brPrivate.Get(), lw, st);
            m_rt->DrawLine({cx + 5.5f * s, cy - 2.2f * s}, {cx, cy + 6.0f * s}, m_brPrivate.Get(), lw, st);
            m_rt->DrawLine({cx, cy + 6.0f * s}, {cx - 5.5f * s, cy - 2.2f * s}, m_brPrivate.Get(), lw, st);
            m_rt->DrawLine({cx - 5.5f * s, cy - 2.2f * s}, {cx, cy - 6.0f * s}, m_brPrivate.Get(), lw, st);
            break;
        default:
            break;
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
    } else if (kind == HitKind::FindPrev) {
        m_rt->DrawLine({cx + 3.0f * s, cy - 4.5f * s}, {cx - 2.8f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 2.8f * s, cy}, {cx + 3.0f * s, cy + 4.5f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::FindNext) {
        m_rt->DrawLine({cx - 3.0f * s, cy - 4.5f * s}, {cx + 2.8f * s, cy}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 2.8f * s, cy}, {cx - 3.0f * s, cy + 4.5f * s}, brush, 1.55f * s, st);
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
    } else if (kind == HitKind::TabClose || kind == HitKind::FindClose || kind == HitKind::DlDismiss) {
        m_rt->DrawLine({cx - 3.4f * s, cy - 3.4f * s}, {cx + 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 3.4f * s, cy - 3.4f * s}, {cx - 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::TabMute || kind == HitKind::MediaMuteAll) {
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
    } else if (kind == HitKind::HistoryBtn) {
        m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.8f * s, 5.8f * s), brush, 1.4f * s, st);
        m_rt->DrawLine({cx, cy - 3.5f * s}, {cx, cy}, brush, 1.4f * s, st);
        m_rt->DrawLine({cx, cy}, {cx + 2.8f * s, cy + 2.0f * s}, brush, 1.4f * s, st);
    } else if (kind == HitKind::Downloads) {
        m_rt->DrawLine({cx, cy - 5.5f * s}, {cx, cy + 2.2f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 3.4f * s, cy - 0.8f * s}, {cx, cy + 2.6f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 3.4f * s, cy - 0.8f * s}, {cx, cy + 2.6f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.5f * s, cy + 5.4f * s}, {cx + 5.5f * s, cy + 5.4f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::Extensions) {
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f * s, cy - 5.5f * s, cx - 1.0f * s, cy - 1.0f * s), 1.3f * s, 1.3f * s), brush, 1.35f * s, st);
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.0f * s, cy - 5.5f * s, cx + 5.5f * s, cy - 1.0f * s), 1.3f * s, 1.3f * s), m_brAccent.Get(), 1.35f * s, st);
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f * s, cy + 1.0f * s, cx - 1.0f * s, cy + 5.5f * s), 1.3f * s, 1.3f * s), brush, 1.35f * s, st);
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.0f * s, cy + 1.0f * s, cx + 5.5f * s, cy + 5.5f * s), 1.3f * s, 1.3f * s), brush, 1.35f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brAccent.Get());
        }
    } else if (kind == HitKind::AppMenu) {
        // Original BrowseBai staggered 3-bar menu icon with round caps
        m_rt->DrawLine({cx - 6.0f * s, cy - 4.2f * s}, {cx + 6.0f * s, cy - 4.2f * s}, brush, 1.65f * s, st);
        m_rt->DrawLine({cx - 3.2f * s, cy}, {cx + 6.0f * s, cy}, m_brAccent.Get(), 1.65f * s, st);
        m_rt->DrawLine({cx - 6.0f * s, cy + 4.2f * s}, {cx + 6.0f * s, cy + 4.2f * s}, brush, 1.65f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brOk.Get());
        }
    } else if (kind == HitKind::Settings) {
        m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 3.0f * s, 3.0f * s), brush, 1.4f * s, st);
        m_rt->DrawEllipse(D2D1::Ellipse({cx, cy}, 5.8f * s, 5.8f * s), brush, 1.2f * s, st);
        m_rt->DrawLine({cx, cy - 7.3f * s}, {cx, cy - 5.3f * s}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx, cy + 5.3f * s}, {cx, cy + 7.3f * s}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx - 7.3f * s, cy}, {cx - 5.3f * s, cy}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx + 5.3f * s, cy}, {cx + 7.3f * s, cy}, brush, 1.7f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 6.0f * s, r.top + 6.0f * s}, 3.5f * s, 3.5f * s), m_brOk.Get());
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

void ChromeRenderer::Paint(HDC paint_dc, const ChromeRenderState& state) {
    if (state.is_fullscreen) return;
    if (m_hitsDirty) RebuildHitRegions(state);

    const float s = m_metrics.scale;
    const int w = state.width;
    const int h = state.height;
    const float wf = static_cast<float>(w);
    const float tab_h = static_cast<float>(m_metrics.tab_bar_h);
    const float chrome_h = static_cast<float>(m_metrics.chrome_h);
    const int top_h = TopChromeTotalHeight(false, state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner, state.has_prompt_bar, state.find_visible);
    const auto* active_tab = state.tabs ? state.tabs->ActiveTab() : nullptr;

    if (!EnsureRenderTarget(w, h)) return;

    auto draw_top = [&]() {
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x0B0F17));
            m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), m_brDynamic.Get());
        }

        // Nav bar background
        m_rt->FillRectangle(D2D1::RectF(0, tab_h, wf, chrome_h), m_brNav.Get());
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

        // URL bar pill + HTTPS lock icon
        const size_t pinned_n = state.pinned_extensions ? state.pinned_extensions->size() : 0;
        const float pill_right = wf - static_cast<float>(RightToolbarWidth(state.show_zoom_pill, state.has_audible_tab, pinned_n));
        const float pill_left = static_cast<float>(m_metrics.url_left);
        const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
            D2D1::RectF(pill_left, tab_h + 5.0f * s, pill_right, chrome_h - 5.0f * s), 14.0f * s, 14.0f * s);
        m_rt->FillRoundedRectangle(pill, m_brPill.Get());
        ID2D1Brush* pill_border = (active_tab && active_tab->is_private)
            ? m_brPrivate.Get()
            : (state.url_focused ? m_brAccent.Get() : m_brPillBorder.Get());
        m_rt->DrawRoundedRectangle(pill, pill_border, state.url_focused ? 1.4f : 1.0f);

        DrawSecurityIcon(state.url_security,
                         D2D1::RectF(pill_left + 8.0f * s, tab_h + 5.0f * s, pill_left + 28.0f * s, chrome_h - 5.0f * s));

        if (pinned_n > 0) {
            const float div_x = wf - 150.0f * s;
            m_rt->DrawLine({div_x, tab_h + 11.0f * s}, {div_x, chrome_h - 11.0f * s}, m_brPillBorder.Get(), 1.0f);
        }

        // Bookmarks Bar strip
        if (state.show_bookmarks_bar) {
            const float by1 = static_cast<float>(BookmarksBarTopY());
            const float by2 = by1 + static_cast<float>(m_metrics.bookmarks_bar_h);
            m_rt->FillRectangle(D2D1::RectF(0, by1, wf, by2), m_brNav.Get());
            m_rt->DrawLine({0, by2 - 0.5f}, {wf, by2 - 0.5f}, m_brPillBorder.Get(), 1.0f);
            if ((!state.bookmarks || state.bookmarks->empty()) && m_textFormat) {
                m_rt->DrawTextW(L"Bookmarks Bar (Ctrl+D to bookmark any page, Ctrl+Shift+B to hide)", 64,
                                      m_textFormat.Get(), D2D1::RectF(12.0f * s, by1, wf - 12.0f * s, by2), m_brMuted.Get());
            }
        }

        // Update Available / Live Updating Progress Bar banner
        if (state.has_update_banner) {
            const float uy1 = static_cast<float>(UpdateBarTopY(state.show_bookmarks_bar));
            const float uy2 = uy1 + static_cast<float>(m_metrics.update_bar_h);
            m_rt->FillRectangle(D2D1::RectF(0, uy1, wf, uy2), m_brUpdateBg.Get());
            m_rt->DrawLine({0, uy2 - 0.5f}, {wf, uy2 - 0.5f}, m_brOk.Get(), 1.0f);

            if (state.update_in_progress) {
                const float frac = std::clamp(static_cast<float>(state.update_percent) / 100.0f, 0.0f, 1.0f);
                const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(
                    D2D1::RectF(14.0f * s, uy1 + 6.0f * s, wf - 14.0f * s, uy2 - 6.0f * s), 7.0f * s, 7.0f * s);
                m_rt->FillRoundedRectangle(track, m_brPill.Get());
                if (frac > 0.0f) {
                    const float fill_r = 14.0f * s + (wf - 28.0f * s) * frac;
                    const D2D1_ROUNDED_RECT fill = D2D1::RoundedRect(
                        D2D1::RectF(14.0f * s, uy1 + 6.0f * s, std::max<float>(22.0f * s, fill_r), uy2 - 6.0f * s),
                        7.0f * s, 7.0f * s);
                    m_rt->FillRoundedRectangle(fill, m_brOk.Get());
                }
                const std::wstring umsg = state.update_stage_text.empty()
                    ? (L"Updating BrowseBai " + state.update_tag + L"... " + std::to_wstring(state.update_percent) + L"%")
                    : state.update_stage_text;
                if (m_textFormat) {
                    m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
                                          D2D1::RectF(24.0f * s, uy1 + 6.0f * s, wf - 24.0f * s, uy2 - 6.0f * s), m_brText.Get());
                }
            } else {
                std::wstring umsg = !state.update_error_text.empty()
                    ? (L"Update failed: " + state.update_error_text)
                    : (L"New BrowseBai update available: " + state.update_tag + L"  (SHA-256 verified)");
                if (m_textFormat) {
                    m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
                                          D2D1::RectF(14.0f * s, uy1, wf - 284.0f * s, uy2), m_brText.Get());
                }
            }
        }

        // Inline Site Permission Request banner
        if (state.has_perm_banner) {
            const float ry1 = static_cast<float>(PermBarTopY(state.show_bookmarks_bar, state.has_update_banner));
            const float ry2 = ry1 + static_cast<float>(m_metrics.perm_bar_h);
            m_rt->FillRectangle(D2D1::RectF(0, ry1, wf, ry2), m_brTabActive.Get());
            m_rt->DrawLine({0, ry2 - 0.5f}, {wf, ry2 - 0.5f}, m_brWarn.Get(), 1.0f);
            if (m_textFormat) {
                m_rt->DrawTextW(state.perm_prompt_text.c_str(), static_cast<UINT32>(state.perm_prompt_text.size()),
                                      m_textFormat.Get(), D2D1::RectF(14.0f * s, ry1, wf - 246.0f * s, ry2), m_brText.Get());
            }
        }

        // Auto-detected extension prompt banner
        if (state.has_prompt_bar && state.detected_extensions && !state.detected_extensions->empty()) {
            const float py1 = static_cast<float>(PromptBarTopY(state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner));
            const float py2 = py1 + static_cast<float>(m_metrics.prompt_bar_h);
            m_rt->FillRectangle(D2D1::RectF(0, py1, wf, py2), m_brPromptBg.Get());
            m_rt->DrawLine({0, py2 - 0.5f}, {wf, py2 - 0.5f}, m_brAccent.Get(), 1.0f);
            const auto& first = state.detected_extensions->front();
            std::wstring msg = L"Extension detected (" + Utf8ToWide(first.source) + L"): " + Utf8ToWide(first.name);
            if (state.detected_extensions->size() > 1) {
                msg += L"  (+" + std::to_wstring(state.detected_extensions->size() - 1) + L" more)";
            }
            if (m_textFormat) {
                m_rt->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_textFormat.Get(),
                                      D2D1::RectF(14.0f * s, py1, wf - 246.0f * s, py2), m_brText.Get());
            }
        }

        // Find bar with match count ("1 / 8")
        if (state.find_visible) {
            const float fy1 = static_cast<float>(FindBarTopY(state.show_bookmarks_bar, state.has_update_banner, state.has_perm_banner, state.has_prompt_bar));
            const float fy2 = fy1 + static_cast<float>(m_metrics.find_bar_h);
            m_rt->FillRectangle(D2D1::RectF(0, fy1, wf, fy2), m_brNav.Get());
            m_rt->DrawLine({0, fy2 - 0.5f}, {wf, fy2 - 0.5f}, m_brPillBorder.Get(), 1.0f);
            const float fx = std::max<float>(16.0f * s, wf - 340.0f * s);
            const D2D1_ROUNDED_RECT fpill = D2D1::RoundedRect(
                D2D1::RectF(fx, fy1 + 5.0f * s, wf - 116.0f * s, fy2 - 5.0f * s), 8.0f * s, 8.0f * s);
            m_rt->FillRoundedRectangle(fpill, m_brPill.Get());
            m_rt->DrawRoundedRectangle(fpill, m_brAccent.Get(), 1.0f);
            if (m_textFormat) {
                std::wstring flbl = (state.find_total > 0)
                    ? (L"Match " + std::to_wstring(state.find_current) + L" / " + std::to_wstring(state.find_total))
                    : L"Find in page (Enter: next, Shift+Enter: prev, Esc: close)";
                m_rt->DrawTextW(flbl.c_str(), static_cast<UINT32>(flbl.size()),
                                      m_textFormat.Get(), D2D1::RectF(14.0f * s, fy1, fx - 12.0f * s, fy2), m_brMuted.Get());
            }
        }

        const int active_idx = state.tabs ? state.tabs->ActiveIndex() : -1;

        // Pass 1: tabs + toolbar + prompt + find controls
        for (const auto& hreg : m_hits) {
            if (hreg.kind == HitKind::TabClose || hreg.kind == HitKind::TabMute ||
                hreg.kind == HitKind::DlPauseResume || hreg.kind == HitKind::DlOpenFolder ||
                hreg.kind == HitKind::DlDismiss) continue;

            const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

            if (hreg.kind == HitKind::Tab && state.tabs && hreg.index >= 0 &&
                hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
                const auto& tab = state.tabs->Tabs()[hreg.index];
                const bool active = (hreg.index == active_idx);
                const bool tab_hovered = hovered ||
                    ((state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                     state.hover.index == hreg.index);
                if (active) {
                    // Design 1: Modern Floating Pill active tab with crisp accent border & bottom glow bar
                    const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                    m_rt->FillRoundedRectangle(trr, m_brTabActive.Get());
                    m_rt->DrawRoundedRectangle(trr, tab->is_private ? m_brPrivate.Get() : m_brAccent.Get(), 1.2f);
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(hreg.rect.left + 14.0f * s, hreg.rect.bottom - 2.2f * s,
                                        hreg.rect.right - 14.0f * s, hreg.rect.bottom),
                            1.1f * s, 1.1f * s),
                        tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                } else if (tab_hovered) {
                    const D2D1_ROUNDED_RECT hr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x182234u, std::clamp(0.45f + 0.55f * m_hoverAlpha, 0.35f, 1.0f)));
                        m_rt->FillRoundedRectangle(hr, m_brDynamic.Get());
                        m_brDynamic->SetColor(D2D1::ColorF(0x2D3C55u, std::clamp(m_hoverAlpha, 0.25f, 1.0f)));
                        m_rt->DrawRoundedRectangle(hr, m_brDynamic.Get(), 1.0f);
                    } else {
                        m_rt->FillRoundedRectangle(hr, m_brTabHover.Get());
                    }
                } else {
                    const D2D1_ROUNDED_RECT ir = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                    m_rt->FillRoundedRectangle(ir, m_brTabHover.Get());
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
                    m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), m_textFormat.Get(),
                                          text_rc, active ? m_brText.Get() : m_brMuted.Get());
                }
            } else if (hreg.kind == HitKind::NewTab) {
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabHover.Get());
                DrawGlyph(hreg.kind, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
            } else if (hreg.kind == HitKind::Minimize || hreg.kind == HitKind::Maximize || hreg.kind == HitKind::Close) {
                if (hovered) {
                    m_rt->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
                }
                DrawGlyph(hreg.kind, hreg.rect, m_brText.Get());
            } else if (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward || hreg.kind == HitKind::Reload ||
                       hreg.kind == HitKind::Home || hreg.kind == HitKind::Bookmark ||
                       hreg.kind == HitKind::HistoryBtn || hreg.kind == HitKind::Downloads ||
                       hreg.kind == HitKind::Extensions || hreg.kind == HitKind::Settings ||
                       hreg.kind == HitKind::AppMenu ||
                       hreg.kind == HitKind::FindPrev || hreg.kind == HitKind::FindNext || hreg.kind == HitKind::FindClose) {
                const bool enabled = (hreg.kind == HitKind::Back) ? (active_tab && active_tab->can_go_back)
                                   : (hreg.kind == HitKind::Forward) ? (active_tab && active_tab->can_go_forward)
                                   : true;
                const bool flyout_open =
                    (hreg.kind == HitKind::Bookmark && state.active_ext_popup_id == L"__flyout:bookmarks") ||
                    (hreg.kind == HitKind::Downloads && state.active_ext_popup_id == L"__flyout:downloads") ||
                    (hreg.kind == HitKind::Extensions && state.active_ext_popup_id == L"__flyout:extensions") ||
                    (hreg.kind == HitKind::HistoryBtn && state.active_ext_popup_id == L"__flyout:history");
                if ((hovered && enabled) || flyout_open) {
                    const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s);
                    m_rt->FillRoundedRectangle(bpill, hreg.kind == HitKind::FindClose ? m_brDanger.Get() : m_brTabActive.Get());
                    if (hreg.kind != HitKind::FindClose) {
                        m_rt->DrawRoundedRectangle(bpill, flyout_open ? m_brAccent.Get() : m_brPillBorder.Get(), flyout_open ? 1.25f : 1.0f);
                    }
                }
                bool flag = false;
                if (hreg.kind == HitKind::Bookmark) flag = state.active_bookmarked;
                else if (hreg.kind == HitKind::Reload) flag = (active_tab && active_tab->is_loading);
                else if (hreg.kind == HitKind::Extensions) flag = (state.detected_extensions && !state.detected_extensions->empty());
                else if (hreg.kind == HitKind::Settings || hreg.kind == HitKind::AppMenu) flag = state.update_available;
                DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get(), flag);
            } else if (hreg.kind == HitKind::MediaMuteAll) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s),
                                                 hovered ? m_brTabActive.Get() : m_brPill.Get());
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 7.0f * s, 7.0f * s),
                                                 state.all_audible_muted ? m_brDanger.Get() : m_brAccent.Get(), 1.0f);
                DrawGlyph(HitKind::MediaMuteAll, hreg.rect, m_brAccent.Get(), state.all_audible_muted);
            } else if (hreg.kind == HitKind::BookmarkBarItem && state.bookmarks &&
                       hreg.index >= 0 && hreg.index < static_cast<int>(state.bookmarks->size())) {
                const auto& bm = (*state.bookmarks)[static_cast<size_t>(hreg.index)];
                if (hovered) {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabActive.Get());
                }
                const std::wstring& lbl = bm.title.empty() ? bm.url : bm.title;
                if (m_textFormat) {
                    m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                          D2D1::RectF(hreg.rect.left + 8.0f * s, hreg.rect.top, hreg.rect.right - 8.0f * s, hreg.rect.bottom),
                                          hovered ? m_brText.Get() : m_brMuted.Get());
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
            } else if (hreg.kind == HitKind::ZoomReset) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f * s, 8.0f * s),
                                                 hovered ? m_brTabActive.Get() : m_brPill.Get());
                m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 8.0f * s, 8.0f * s), m_brPillBorder.Get(), 1.0f);
                const int pct = static_cast<int>(std::lround(state.active_zoom * 100.0));
                std::wstring zlbl = std::to_wstring(pct) + L"%";
                if (m_badgeFormat) {
                    m_rt->DrawTextW(zlbl.c_str(), static_cast<UINT32>(zlbl.size()), m_badgeFormat.Get(),
                                          hreg.rect, m_brAccent.Get());
                }
            } else if (hreg.kind == HitKind::ShieldToggle) {
                DrawShieldBadge(hreg.rect, state.shield_enabled, state.blocked_count, hovered);
            } else if (hreg.kind == HitKind::TabGroupPill) {
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(hreg.color_rgb ? hreg.color_rgb : 0x818CF8u));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(hreg.group_name.c_str(), static_cast<UINT32>(hreg.group_name.size()),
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

        // Pass 2: Tab close and cached speaker mute overlays
        for (const auto& hreg : m_hits) {
            const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);
            if (hreg.kind == HitKind::TabClose) {
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 4.0f * s, 4.0f * s), m_brDanger.Get());
                DrawGlyph(HitKind::TabClose, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
            } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                       hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
                const auto& tab = state.tabs->Tabs()[hreg.index];
                if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 5.0f * s, 5.0f * s), m_brTabHover.Get());
                DrawGlyph(HitKind::TabMute, hreg.rect, m_brAccent.Get(), tab->is_muted);
            }
        }
    };

    // Native Direct2D Start Page (0 WebView2 processes & 0 MB Chromium RAM until you open a site)
    const int bot_h_for_start = BottomChromeHeight(false, state.has_download_bar);
    const int start_h = std::max<int>(1, h - top_h - bot_h_for_start);
    auto draw_start = [&]() {
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(0x0B0F17));
                m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(start_h)), m_brDynamic.Get());
            }

            const float max_cw = std::min<float>(660.0f * s, wf - 48.0f * s);
            const float left_x = (wf - max_cw) * 0.5f;
            const float content_h = 434.0f * s;
            const float base_y = std::max<float>(20.0f * s, (static_cast<float>(start_h) - content_h) * 0.42f);

            // Centered BrowseBai app logo above brand header
            if (ID2D1Bitmap* logo_bmp = GetOrLoadBrandLogo()) {
                const float lsz = 58.0f * s;
                const float lx = (wf - lsz) * 0.5f;
                const float ly = base_y;
                m_rt->DrawBitmap(logo_bmp, D2D1::RectF(lx, ly, lx + lsz, ly + lsz), 1.0f,
                                       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }

            // Brand header ("BrowseBai") + subtitle
            if (m_brandFormat) {
                m_rt->DrawTextW(L"BrowseBai", 9, m_brandFormat.Get(),
                                      D2D1::RectF(left_x, base_y + 64.0f * s, left_x + max_cw, base_y + 108.0f * s), m_brText.Get());
            }
            if (m_subFormat) {
                const size_t open_n = state.tabs ? state.tabs->Tabs().size() : 1;
                const size_t sleep_n = state.tabs ? state.tabs->SuspendedTabCount() : 0;
                const std::wstring eng = state.search_engine_name.empty() ? L"Google" : state.search_engine_name;
                std::wstring sub = L"Ultra-light  \u2022  " + eng + L"  \u2022  " +
                                   std::to_wstring(open_n) + L" tabs (" + std::to_wstring(sleep_n) + L" sleeping)";
                m_rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), m_subFormat.Get(),
                                      D2D1::RectF(left_x, base_y + 108.0f * s, left_x + max_cw, base_y + 130.0f * s), m_brMuted.Get());
            }

            static constexpr const wchar_t* kNavLabels[10] = {
                L"Bookmarks", L"History", L"Downloads", L"Extensions", L"Settings",
                L"Reopen Tab", L"Chrome Store", L"Edge Store", L"Updates", L"InPrivate"
            };
            static constexpr const wchar_t* kNavHints[10] = {
                L"Ctrl+B", L"Ctrl+H", L"Ctrl+J", L"Store & ZIP", L"Ctrl+,",
                L"Ctrl+Shift+T", L"Add-ons", L"Add-ons", L"Auto-Update", L"Ctrl+Shift+N"
            };

            // Section labels
            if (m_textFormat) {
                const float sb_y = base_y + 142.0f * s;
                const float nav_y = sb_y + 72.0f * s;
                const float tile_h = 68.0f * s;
                const float gap = 10.0f * s;
                const float ql_y = nav_y + tile_h * 2.0f + gap + 30.0f * s;
                m_rt->DrawTextW(L"QUICK NAVIGATION", 16, m_textFormat.Get(),
                                      D2D1::RectF(left_x, nav_y - 22.0f * s, left_x + 200.0f * s, nav_y - 4.0f * s), m_brMuted.Get());
                m_rt->DrawTextW(L"QUICK LINKS  (Right-click to remove)", 36, m_textFormat.Get(),
                                      D2D1::RectF(left_x, ql_y - 22.0f * s, left_x + 320.0f * s, ql_y - 4.0f * s), m_brMuted.Get());
            }

            for (const auto& hreg : m_hits) {
                if (hreg.kind != HitKind::StartSearch && hreg.kind != HitKind::StartNavTile &&
                    hreg.kind != HitKind::StartQuickLink && hreg.kind != HitKind::StartAddQuickLink) {
                    continue;
                }
                D2D1_RECT_F local = hreg.rect;
                local.top -= static_cast<float>(top_h);
                local.bottom -= static_cast<float>(top_h);
                const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

                if (hreg.kind == HitKind::StartSearch) {
                    const D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(local, 14.0f * s, 14.0f * s);
                    m_rt->FillRoundedRectangle(sr, m_brNav.Get());
                    m_rt->DrawRoundedRectangle(sr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), hovered ? 1.4f : 1.0f);
                    DrawSecurityIcon(UrlSecurityKind::Internal, D2D1::RectF(local.left + 12.0f * s, local.top, local.left + 34.0f * s, local.bottom));
                    const std::wstring eng = state.search_engine_name.empty() ? L"Google" : state.search_engine_name;
                    const std::wstring ph = L"Search with " + eng + L" or enter URL...";
                    if (m_textFormat) {
                        m_rt->DrawTextW(ph.c_str(), static_cast<UINT32>(ph.size()), m_textFormat.Get(),
                                              D2D1::RectF(local.left + 40.0f * s, local.top, local.right - 92.0f * s, local.bottom),
                                              m_brMuted.Get());
                    }
                    const D2D1_ROUNDED_RECT sbtn = D2D1::RoundedRect(
                        D2D1::RectF(local.right - 84.0f * s, local.top + 6.0f * s, local.right - 6.0f * s, local.bottom - 6.0f * s),
                        10.0f * s, 10.0f * s);
                    m_rt->FillRoundedRectangle(sbtn, m_brAccent.Get());
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(L"Search", 6, m_badgeFormat.Get(), sbtn.rect, m_brNav.Get());
                    }
                } else if (hreg.kind == HitKind::StartNavTile && hreg.index >= 0 && hreg.index < 10) {
                    const D2D1_ROUNDED_RECT tr = D2D1::RoundedRect(local, 12.0f * s, 12.0f * s);
                    m_rt->FillRoundedRectangle(tr, hovered ? m_brTabActive.Get() : m_brNav.Get());
                    m_rt->DrawRoundedRectangle(tr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
                    DrawStartTileIcon(hreg.index, D2D1::RectF(local.left, local.top + 8.0f * s, local.right, local.top + 32.0f * s),
                                      m_brAccent.Get());
                    if (m_badgeFormat) {
                        const wchar_t* lbl = kNavLabels[hreg.index];
                        m_rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(),
                                              D2D1::RectF(local.left + 4.0f * s, local.top + 33.0f * s, local.right - 4.0f * s, local.top + 50.0f * s),
                                              m_brText.Get());
                        const wchar_t* hint = kNavHints[hreg.index];
                        m_rt->DrawTextW(hint, static_cast<UINT32>(wcslen(hint)), m_badgeFormat.Get(),
                                              D2D1::RectF(local.left + 4.0f * s, local.top + 49.0f * s, local.right - 4.0f * s, local.bottom - 4.0f * s),
                                              m_brMuted.Get());
                    }
                } else if (hreg.kind == HitKind::StartQuickLink && state.quick_links &&
                           hreg.index >= 0 && hreg.index < static_cast<int>(state.quick_links->size())) {
                    const auto& ql = (*state.quick_links)[static_cast<size_t>(hreg.index)];
                    const float pill_r = (local.bottom - local.top) * 0.5f;
                    const D2D1_ROUNDED_RECT qr = D2D1::RoundedRect(local, pill_r, pill_r);
                    m_rt->FillRoundedRectangle(qr, hovered ? m_brTabActive.Get() : m_brNav.Get());
                    m_rt->DrawRoundedRectangle(qr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);

                    const float isz = 18.0f * s;
                    const float ix = local.left + 12.0f * s;
                    const float iy = (local.top + local.bottom - isz) * 0.5f;
                    ID2D1Bitmap* ql_bmp = nullptr;
                    if (state.quick_link_icons && hreg.index < static_cast<int>(state.quick_link_icons->size())) {
                        ql_bmp = GetOrUploadQuickLinkIcon((*state.quick_link_icons)[static_cast<size_t>(hreg.index)]);
                    }
                    if (ql_bmp) {
                        m_rt->DrawBitmap(ql_bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz), 1.0f);
                    } else {
                        // Crisp fallback monogram circle while icon loads or when offline
                        const D2D1_ELLIPSE badge_el = D2D1::Ellipse({ix + isz * 0.5f, iy + isz * 0.5f}, isz * 0.5f, isz * 0.5f);
                        m_rt->FillEllipse(badge_el, m_brPill.Get());
                        m_rt->DrawEllipse(badge_el, m_brAccent.Get(), 1.1f * s);
                        const std::wstring& src = ql.title.empty() ? ql.url : ql.title;
                        std::wstring ch = src.empty() ? L"W" : src.substr(0, 1);
                        if (m_badgeFormat) {
                            m_rt->DrawTextW(ch.c_str(), 1, m_badgeFormat.Get(),
                                                  D2D1::RectF(ix, iy, ix + isz, iy + isz), m_brAccent.Get());
                        }
                    }

                    const std::wstring& lbl = ql.title.empty() ? ql.url : ql.title;
                    if (m_textFormat) {
                        m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                              D2D1::RectF(ix + isz + 8.0f * s, local.top, local.right - 10.0f * s, local.bottom),
                                              m_brText.Get());
                    }
                } else if (hreg.kind == HitKind::StartAddQuickLink) {
                    const float pill_r = (local.bottom - local.top) * 0.5f;
                    const D2D1_ROUNDED_RECT ar = D2D1::RoundedRect(local, pill_r, pill_r);
                    m_rt->FillRoundedRectangle(ar, hovered ? m_brTabActive.Get() : m_brPill.Get());
                    m_rt->DrawRoundedRectangle(ar, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
                    if (m_badgeFormat) {
                        m_rt->DrawTextW(L"+ Add", 5, m_badgeFormat.Get(), local, m_brAccent.Get());
                    }
                }
            }
    };

    const int bot_h = BottomChromeHeight(false, state.has_download_bar);
    const auto* dl = (bot_h > 0 && state.tabs) ? state.tabs->LatestDownload() : nullptr;
    const int bot_y = h - bot_h;
    auto draw_bottom = [&]() {
            if (!dl) return;
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(0x141A24));
                m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(bot_h)), m_brDynamic.Get());
            }
            m_rt->DrawLine({0, 0.5f}, {wf, 0.5f}, m_brPillBorder.Get(), 1.0f);

            const float prog_w = std::max<float>(120.0f * s, wf - 230.0f * s);
            const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(
                D2D1::RectF(12.0f * s, 6.0f * s, 12.0f * s + prog_w, static_cast<float>(bot_h) - 6.0f * s), 6.0f * s, 6.0f * s);
            m_rt->FillRoundedRectangle(track, m_brPill.Get());

            float frac = 0.0f;
            if (dl->status == DownloadStatus::Completed || dl->status == DownloadStatus::HandedOff) frac = 1.0f;
            else if (dl->total_bytes > 0) frac = std::clamp(static_cast<float>(dl->bytes_received) / static_cast<float>(dl->total_bytes), 0.0f, 1.0f);

            if (frac > 0.0f) {
                const D2D1_ROUNDED_RECT fill = D2D1::RoundedRect(
                    D2D1::RectF(12.0f * s, 6.0f * s, 12.0f * s + prog_w * frac, static_cast<float>(bot_h) - 6.0f * s), 6.0f * s, 6.0f * s);
                m_rt->FillRoundedRectangle(fill, dl->status == DownloadStatus::Completed ? m_brOk.Get() : m_brTabActive.Get());
            }

            std::wstring status_txt = dl->filename + L"  -  ";
            if (dl->status == DownloadStatus::Completed) status_txt += L"Done (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
            else if (dl->status == DownloadStatus::HandedOff) status_txt += L"Sent to External Download Manager";
            else if (dl->status == DownloadStatus::Paused) status_txt += L"Paused (" + Utf8ToWide(FormatBytes(dl->bytes_received)) + L")";
            else if (dl->status == DownloadStatus::Interrupted) status_txt += L"Interrupted";
            else {
                status_txt += Utf8ToWide(FormatBytes(dl->bytes_received));
                if (dl->total_bytes > 0) status_txt += L" / " + Utf8ToWide(FormatBytes(dl->total_bytes));
            }
            if (m_textFormat) {
                m_rt->DrawTextW(status_txt.c_str(), static_cast<UINT32>(status_txt.size()),
                                      m_textFormat.Get(),
                                      D2D1::RectF(22.0f * s, 6.0f * s, 12.0f * s + prog_w - 10.0f * s, static_cast<float>(bot_h) - 6.0f * s),
                                      m_brText.Get());
            }

            for (const auto& hreg : m_hits) {
                if (hreg.kind != HitKind::DlPauseResume && hreg.kind != HitKind::DlOpenFolder &&
                    hreg.kind != HitKind::DlDismiss) continue;
                D2D1_RECT_F local = hreg.rect;
                local.top -= static_cast<float>(bot_y);
                local.bottom -= static_cast<float>(bot_y);
                const bool hovered = (hreg.kind == state.hover.kind);
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(local, 6.0f * s, 6.0f * s),
                    hovered ? (hreg.kind == HitKind::DlDismiss ? m_brDanger.Get() : m_brTabActive.Get()) : m_brPill.Get());
                if (hreg.kind == HitKind::DlDismiss) {
                    DrawGlyph(HitKind::DlDismiss, local, m_brText.Get());
                } else if (m_badgeFormat) {
                    const wchar_t* lbl = (hreg.kind == HitKind::DlOpenFolder)
                        ? L"Folder"
                        : (dl->status == DownloadStatus::Paused ? L"Resume" : L"Pause");
                    m_rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), m_badgeFormat.Get(), local, m_brText.Get());
                }
            }
    };

    if (m_hwndTarget) {
        // GPU-accelerated single-pass Direct2D frame (zero GDI DIB, zero BitBlt)
        m_hwndTarget->BeginDraw();
        m_rt->SetTransform(D2D1::Matrix3x2F::Identity());

        if (top_h > 0) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), D2D1_ANTIALIAS_MODE_ALIASED);
            draw_top();
            m_rt->PopAxisAlignedClip();
        }

        if (state.show_native_start) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, static_cast<float>(top_h), wf, static_cast<float>(top_h + start_h)), D2D1_ANTIALIAS_MODE_ALIASED);
            m_rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, static_cast<float>(top_h)));
            draw_start();
            m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
            m_rt->PopAxisAlignedClip();
        }

        if (state.has_split_view && m_brDynamic) {
            const bool div_hov = (state.hover.kind == HitKind::SplitDivider);
            m_brDynamic->SetColor(D2D1::ColorF(div_hov ? m_accentRgb : 0x243044u));
            m_rt->FillRectangle(D2D1::RectF(static_cast<float>(state.split_divider_x - 3), static_cast<float>(top_h),
                                            static_cast<float>(state.split_divider_x + 3), static_cast<float>(h - bot_h)),
                                m_brDynamic.Get());
        }

        if (dl && bot_h > 0) {
            m_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, static_cast<float>(bot_y), wf, static_cast<float>(h)), D2D1_ANTIALIAS_MODE_ALIASED);
            m_rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, static_cast<float>(bot_y)));
            draw_bottom();
            m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
            m_rt->PopAxisAlignedClip();
        }

        const HRESULT hr = m_hwndTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseResources();
        }
        return;
    }

    // Fallback GDI DC strip path
    PaintStripCached(paint_dc, m_topStrip, 0, w, top_h, draw_top);
    if (!state.show_native_start) {
        m_startStrip.Release();
    } else {
        PaintStripCached(paint_dc, m_startStrip, top_h, w, start_h, draw_start);
    }
    if (state.has_split_view) {
        RECT div_rc{state.split_divider_x - 3, top_h, state.split_divider_x + 3, h - bot_h};
        const bool div_hov = (state.hover.kind == HitKind::SplitDivider);
        SetDCBrushColor(paint_dc, div_hov ? RGB(56, 189, 248) : RGB(36, 48, 68));
        FillRect(paint_dc, &div_rc, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    if (bot_h <= 0 || !dl) {
        m_botStrip.Release();
    } else {
        PaintStripCached(paint_dc, m_botStrip, bot_y, w, bot_h, draw_bottom);
    }
}

} // namespace browsebai
