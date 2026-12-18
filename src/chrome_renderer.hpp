#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core_logic.hpp"
#include "extension_store.hpp"
#include "tab_manager.hpp"

namespace browsebai {

enum class HitKind {
    None,
    Tab,
    TabClose,
    TabMute,
    NewTab,
    Minimize,
    Maximize,
    Close,
    Back,
    Forward,
    Reload,
    Home,
    ZoomReset,
    Bookmark,
    HistoryBtn,
    Downloads,
    Extensions,
    Settings,
    PinnedExtension,
    UpdateInstall,
    UpdateSettings,
    UpdateDismiss,
    PromptEnable,
    PromptDisable,
    PromptReview,
    FindPrev,
    FindNext,
    FindClose,
    DlPauseResume,
    DlOpenFolder,
    DlDismiss,
};

struct PinnedExtBadge {
    std::wstring id;
    std::wstring name;
    std::wstring monogram;
    bool enabled = true;
};

struct HitRegion {
    HitKind kind = HitKind::None;
    int index = -1;
    D2D1_RECT_F rect{};
};

struct ChromeLayoutMetrics {
    float scale = 1.0f;
    int tab_bar_h = 38;
    int nav_bar_h = 42;
    int chrome_h = 80;
    int update_bar_h = 38;
    int prompt_bar_h = 36;
    int find_bar_h = 36;
    int download_bar_h = 38;
    int win_btn_w = 46;
    int tab_max_w = 220;
    int tab_min_w = 104;
    int pinned_tab_w = 40;
    int url_left = 152;
    int url_right_pad = 188;

    static ChromeLayoutMetrics ForDpi(UINT dpi);
};

struct ChromeRenderState {
    int width = 1280;
    int height = 820;
    bool is_fullscreen = false;
    bool find_visible = false;
    bool has_update_banner = false;
    bool has_prompt_bar = false;
    bool has_download_bar = false;
    bool update_available = false;
    bool active_bookmarked = false;
    bool show_zoom_pill = false;
    double active_zoom = 1.0;
    float tab_scroll_x = 0.0f;
    float load_anim_phase = 0.0f;
    int find_current = 0;
    int find_total = 0;
    UrlSecurityKind url_security = UrlSecurityKind::Internal;
    std::wstring update_tag;
    std::wstring hover_url;
    HitRegion hover{};
    const TabManager* tabs = nullptr;
    const std::vector<DetectedExtension>* detected_extensions = nullptr;
    const std::vector<PinnedExtBadge>* pinned_extensions = nullptr;
};

struct OffscreenStrip {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old_bmp = nullptr;
    int width = 0;
    int height = 0;

    bool Ensure(HDC ref_dc, int w, int h);
    void Release();
    ~OffscreenStrip() { Release(); }
};

class ChromeRenderer {
public:
    ChromeRenderer() = default;
    ~ChromeRenderer();

    void Initialize(UINT dpi);
    void SetDpi(UINT dpi);
    void ReleaseResources();

    const ChromeLayoutMetrics& Metrics() const { return m_metrics; }
    int TopChromeTotalHeight(bool is_fullscreen, bool has_update, bool has_prompt, bool find_visible) const;
    int PromptBarTopY(bool has_update) const;
    int FindBarTopY(bool has_update, bool has_prompt) const;
    int RightToolbarWidth(bool show_zoom_pill, size_t pinned_ext_count) const;
    int BottomChromeHeight(bool is_fullscreen, bool has_download_bar) const;
    float MaxTabScrollX(int client_w, const TabManager* tabs) const;

    void RebuildHitRegions(const ChromeRenderState& state);
    HitRegion HitTestPoint(float px, float py) const;
    const wchar_t* TooltipForHit(HitKind kind) const;

    void Paint(HDC paint_dc, const ChromeRenderState& state);

private:
    struct CachedFaviconBitmap {
        uint64_t generation = 0;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };

    bool EnsureRenderTarget();
    void BuildCachedGeometries();
    void RecreateTextFormats();
    void PaintStripCached(HDC paint_dc, OffscreenStrip& strip, int dest_y, int w, int strip_h,
                          const std::function<void()>& draw_fn);
    void DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush, bool state_flag = false);
    void DrawSecurityIcon(UrlSecurityKind sec, const D2D1_RECT_F& r);
    ID2D1Bitmap* GetOrUploadFavicon(int tab_id, const TabFavicon& fav);

    ChromeLayoutMetrics m_metrics{};
    OffscreenStrip m_topStrip;
    OffscreenStrip m_botStrip;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_textFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeFormat;

    // Cached speaker geometries (unit-centered at 0,0, translated via transform on draw)
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerCone;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerArc1;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerArc2;

    // Cached brushes
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brNav;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brTabActive;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brTabHover;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brPill;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brPillBorder;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brAccent;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brPrivate;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brText;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brMuted;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDanger;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brWarn;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brOk;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brPromptBg;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brUpdateBg;

    std::unordered_map<int, CachedFaviconBitmap> m_faviconCache;
    std::vector<HitRegion> m_hits;
};

} // namespace browsebai
