#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <algorithm>
#include <cmath>
#include "core_logic.hpp"
#include "dib_buffer.hpp"
#include "chrome_layout.hpp"
#include "extension_store.hpp"
#include "tab_manager.hpp"

namespace browsebai {

inline int ScalePx(int base, float scale) {
    return std::max<int>(1, static_cast<int>(std::lround(static_cast<float>(base) * scale)));
}

enum class HitKind {
    None,
    Tab,
    TabClose,
    TabMute,
    NewTab,
    TabScrollLeft,
    TabScrollRight,
    SidebarCollapse,
    Minimize,
    Maximize,
    Close,
    Back,
    Forward,
    Reload,
    Home,
    ShieldToggle,
    CopyUrl,
    BoostToggle,
    RamBadge,
    ZoomReset,
    Bookmark,
    Downloads,
    Extensions,
    ProfileSwitcher,
    AppMenu,
    PinnedExtension,
    ExtensionsOverflow,
    UrlBar,
    UpdateInstall,
    UpdateSettings,
    UpdateDismiss,
    PermAllow,
    PermBlock,
    PermOnce,
    BookmarkBarItem,
    StartSearch,
    StartQuickLink,
    StartAddQuickLink,
    StartRecentTabs,
    PromptEnable,
    PromptDisable,
    PromptReview,
};

struct PinnedExtBadge {
    std::wstring id;
    std::wstring name;
    std::wstring monogram;
    bool enabled = true;
    uint32_t icon_w = 0;
    uint32_t icon_h = 0;
    uint64_t icon_gen = 0;
    std::vector<uint8_t> icon_bgra;
};

struct HitRegion {
    HitKind kind = HitKind::None;
    int index = -1;
    D2D1_RECT_F rect{};
};

struct ChromeLayoutMetrics {
    float scale = 1.0f;
    int tab_bar_h = 34;
    int nav_bar_h = 38;
    int chrome_h = 72;
    int bookmarks_bar_h = 28;
    int update_bar_h = 40;
    int perm_bar_h = 36;
    int prompt_bar_h = 36;
    int win_btn_w = 46;
    int tab_max_w = 220;
    int tab_min_w = 104;
    int pinned_tab_w = 40;
    int url_left = 152;
    int url_right_pad = 188;

    static ChromeLayoutMetrics ForDpi(UINT dpi);
};

struct QuickLinkIconBadge {
    std::string host;
    uint32_t icon_w = 0;
    uint32_t icon_h = 0;
    uint64_t icon_gen = 0;
    std::vector<uint8_t> icon_bgra;
};

struct ChromeRenderState {
    int width = 1280;
    int height = 820;
    bool is_fullscreen = false;
    bool show_bookmarks_bar = false;
    bool has_update_banner = false;
    bool update_in_progress = false;
    int update_percent = 0;
    float update_anim_percent = 0.0f;
    bool has_perm_banner = false;
    bool has_prompt_bar = false;
    bool update_available = false;
    bool active_bookmarked = false;
    bool show_zoom_pill = false;
    bool url_focused = false;
    bool start_search_focused = false;
    bool start_search_has_text = false;
    double active_zoom = 1.0;
    float tab_scroll_x = 0.0f;
    float vert_tab_scroll_y = 0.0f;
    float nav_progress = 0.0f;
    float nav_progress_alpha = 0.0f;
    float nav_progress_shimmer = 0.0f;
    float load_spin_deg = 0.0f;
    std::wstring_view active_ext_popup_id;
    bool app_menu_open = false;
    UrlSecurityKind url_security = UrlSecurityKind::Internal;
    bool shield_enabled = true;
    bool active_site_has_permissions = false;
    bool active_site_meta_shield = false;
    bool show_native_start = false;
    uint64_t total_ram_mb = 0;
    bool ram_trim_flash = false;
    bool boost_mode = false;
    std::string_view active_profile_name;
    std::string_view chrome_theme = "oled";
    bool is_dragging_tab = false;
    int drag_tab_index = -1;
    float drag_tab_x = -1.0f;
    float drag_tab_y = -1.0f;
    bool show_detach_cue = false;
    bool is_dragging_ql = false;
    int drag_ql_index = -1;
    float drag_ql_x = -1.0f;
    float drag_ql_y = -1.0f;
    bool vertical_tabs_enabled = false;
    bool sidebar_collapsed = false;
    bool compact_mode = false;
    bool minimal_url_bar = true;
    bool show_forward_btn = true;
    bool show_home_btn = true;
    bool show_downloads_btn = true;
    int sidebar_width_override = -1;
    std::wstring_view vert_tab_filter;
    bool vert_filter_focused = false;
    std::wstring_view start_wallpaper_path;
    int start_grid_cols = 4;
    std::string_view start_wallpaper_dim = "medium";
    std::string_view start_bg_preset = "winter";
    std::string_view start_card_style = "glass";
    std::string_view chrome_corner_style = "rounded";
    std::string_view start_header_style = "logo";
    bool show_start_clock = true;
    bool show_start_quick_links = true;
    std::wstring_view search_engine_name;
    const std::vector<QuickLinkItem>* quick_links = nullptr;
    const std::vector<QuickLinkIconBadge>* quick_link_icons = nullptr;
    const std::vector<QuickLinkIconBadge>* bookmark_icons = nullptr;
    std::wstring_view update_tag;
    std::wstring_view update_stage_text;
    std::wstring_view update_error_text;
    std::wstring_view perm_prompt_text;
    std::wstring_view hover_url;
    HitRegion hover{};
    HitKind pressed_kind = HitKind::None;
    int pressed_index = -1;
    std::wstring_view active_url_text;
    const TabManager* tabs = nullptr;
    const std::vector<DetectedExtension>* detected_extensions = nullptr;
    const std::vector<PinnedExtBadge>* pinned_extensions = nullptr;
    const std::vector<BookmarkItem>* bookmarks = nullptr;
};

using OffscreenStrip = DibBackBuffer;

bool DecodeStartWallpaperFilePbgra(const std::wstring& path, uint32_t& out_w, uint32_t& out_h,
                                   std::vector<uint8_t>& out_pbgra);

class ChromeRenderer {
public:
    ChromeRenderer() = default;
    ~ChromeRenderer();

    void Initialize(HWND hwnd, UINT dpi);
    void SetDpi(UINT dpi);
    void SetAccentRgb(uint32_t rgb);
    void SetChromeTheme(std::string_view theme_id);
    void ReleaseResources();
    void ReleaseOffscreenStrips();
    void TrimCaches();
    void SetDecodedStartWallpaper(const std::wstring& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& pbgra);
    void ReleaseStartWallpaper();
    bool NeedsStartWallpaperDecode(const std::wstring& path) const;

    const ChromeLayoutMetrics& Metrics() const { return m_metrics; }
    int TopChromeTotalHeight(bool is_fullscreen, bool show_bm, bool has_update,
                             bool has_perm, bool has_prompt,
                             bool vertical_tabs = false, bool compact_mode = false) const;
    ChromeLayoutResult ComputeLayout(const ChromeRenderState& state, int edit_h_px = 20) const;
    int LeftChromeWidth(bool is_fullscreen, bool vertical_tabs, bool sidebar_collapsed, bool compact_mode = false) const;
    int EffectiveLeftChromeWidth(const ChromeRenderState& state) const;
    float MaxVerticalTabScrollY(int avail_h, const TabManager* tabs) const;
    float MaxTabScrollX(int client_w, const TabManager* tabs) const;

    void MarkHitsDirty() { m_hitsDirty = true; }
    void EnsureHitsFresh(const ChromeRenderState& state) { if (m_hitsDirty) RebuildHitRegions(state); }
    void PruneTab(int tab_id);
    void EvictTabFavicon(int tab_id);
    void TriggerNewTabPop() noexcept { m_newTabPop = 1.0f; }
    void PruneExtensionIcon(const std::wstring& ext_id);
    bool StepTabAnimations(const ChromeRenderState& state, float dt_sec = 0.016f);
    void RebuildHitRegions(const ChromeRenderState& state);
    HitRegion HitTestPoint(float px, float py) const;
    bool GetHitRect(HitKind kind, D2D1_RECT_F& out_rc) const;
    int TabDropIndexForPoint(const ChromeRenderState& state, float px, float py) const;
    int QuickLinkDropIndexForPoint(const ChromeRenderState& state, float px, float py) const;
    const wchar_t* TooltipForHit(HitKind kind) const;

    void Paint(HDC paint_dc, const ChromeRenderState& state, const RECT* dirty_rc = nullptr);
    void ForceFullRepaint() { m_fullRepaintFrames = 2; }

private:
    struct CachedFaviconBitmap {
        uint64_t generation = 0;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };

    bool EnsureRenderTarget(int w, int h, int dcomp_h);
    bool BindSwapChainTargetBitmap();
    void BuildCachedGeometries();
    void RecreateTextFormats();
    void RecreateFadeBrushes();
    void PaintStripCached(HDC paint_dc, OffscreenStrip& strip, int dest_y, int w, int strip_h,
                          const std::function<void()>& draw_fn);
    void DrawGlyph(HitKind kind, const D2D1_RECT_F& r, ID2D1Brush* brush, bool state_flag = false);
    void DrawTopChrome(const ChromeRenderState& state, const ChromeLayoutResult& lay, int w, int top_h);
    void DrawLeftSidebar(const ChromeRenderState& state, int left_w, int rail_top_y, int rail_h);
    void DrawStartPage(const ChromeRenderState& state, int left_w, int top_h, int start_w, int start_h);
    IDWriteTextLayout* GetOrCreateTextLayout(std::wstring_view text, IDWriteTextFormat* fmt, float max_w, float max_h);
    float MeasureTextWidth(std::wstring_view text, IDWriteTextFormat* fmt, float max_w, float max_h);
    void DrawSecurityIcon(UrlSecurityKind sec, const D2D1_RECT_F& r, bool url_focused = false);
    void DrawShieldBadge(const D2D1_RECT_F& r, bool enabled, bool hovered);
    ID2D1Bitmap* GetOrUploadFavicon(int tab_id, const TabFavicon& fav);
    ID2D1Bitmap* GetOrUploadExtIcon(const PinnedExtBadge& badge);
    ID2D1Bitmap* GetOrUploadQuickLinkIcon(const QuickLinkIconBadge& badge);
    ID2D1Bitmap* GetOrLoadBrandLogo();
    ID2D1Bitmap* GetOrLoadStartWallpaper(std::wstring_view path);
    bool EnsureActiveTabGeometry(float w, float h, float rad, float flare);

    ChromeLayoutMetrics m_metrics{};
    OffscreenStrip m_topStrip;
    OffscreenStrip m_startStrip;
    OffscreenStrip m_leftStrip;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2dFactory;
    HWND m_hwnd = nullptr;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> m_rt;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_swapTargetBitmap;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;
    UINT m_swapW = 0;
    UINT m_swapH = 0;
    bool m_swapHasPresented = false;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> m_hwndTarget;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcTarget;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    std::wstring m_uiFontFamily = L"Segoe UI";
    Microsoft::WRL::ComPtr<IDWriteInlineObject> m_ellipsisSign;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_textFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_tabActiveFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_badgeFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_brandFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_subFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_pillTextFormat;

    // Cached speaker geometries (unit-centered at 0,0, translated via transform on draw)
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerCone;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerArc1;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_speakerArc2;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_reloadArc;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_bookmarkGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_shieldGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_puzzleGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_sparkleGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_activeTabFillGeo;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> m_activeTabRimGeo;
    int m_activeTabKeyW = 0;
    int m_activeTabKeyH = 0;
    int m_activeTabKeyRad = 0;
    int m_activeTabKeyFlare = -1;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_roundStroke;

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
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brDynamic;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> m_brStartGlow;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> m_brFadeActive;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> m_brFadeHover;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> m_brFadeIdle;
    std::string m_lastStartBgPreset;

    std::unordered_map<int, CachedFaviconBitmap> m_faviconCache;
    std::unordered_map<std::wstring, CachedFaviconBitmap> m_extIconCache;
    std::unordered_map<std::string, CachedFaviconBitmap> m_qlIconCache;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_brandLogoBitmap;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_startWallpaperBitmap;
    std::wstring m_loadedWallpaperPath;
    std::wstring m_pendingWallpaperPath;
    uint32_t m_pendingWallpaperW = 0;
    uint32_t m_pendingWallpaperH = 0;
    std::vector<uint8_t> m_pendingWallpaperPbgra;
    bool m_wallpaperAttempted = false;
    bool m_brandLogoAttempted = false;
    struct LastTabRect { D2D1_RECT_F rect{}; bool is_vertical = false; bool is_private = false; };
    struct ClosingTabGhost { D2D1_RECT_F rect{}; float progress = 0.0f; bool is_vertical = false; bool is_private = false; };
    std::unordered_map<int, float> m_tabAnimX;
    std::unordered_map<int, float> m_tabAnimY;
    std::unordered_map<int, float> m_tabOpenProgress;
    std::unordered_map<int, LastTabRect> m_lastTabRects;
    std::vector<ClosingTabGhost> m_closingTabs;
    float m_newTabBtnAnimX = -1.0f;
    float m_newTabPop = 0.0f;
    struct QlAnimPos { float x = 0.0f; float y = 0.0f; };
    std::unordered_map<std::wstring, QlAnimPos> m_qlAnimPos;
    int m_lastQlLayoutW = 0;
    int m_lastQlLayoutH = 0;
    int m_lastQlGridCols = 4;
    int m_cachedStartDateKey = -1;
    std::wstring m_cachedStartDateW;
    float m_cachedStartDateWidth = 0.0f;
    int m_cachedGreetHour = -1;
    std::wstring m_cachedGreetW;
    float m_cachedGreetWidth = 0.0f;
    float m_cachedBrandTextW = 0.0f;
    float m_cachedRecentLblW = 0.0f;
    std::string m_cachedExtBannerKey;
    size_t m_cachedExtBannerCount = 0;
    std::wstring m_cachedExtBannerW;
    struct TextLayoutKey {
        std::wstring text;
        int wb = 0;
        int hb = 0;
        uintptr_t fmt = 0;
    };
    struct TextLayoutKeyView {
        std::wstring_view text;
        int wb = 0;
        int hb = 0;
        uintptr_t fmt = 0;
    };
    struct TextLayoutKeyHash {
        using is_transparent = void;
        size_t operator()(const TextLayoutKeyView& k) const noexcept {
            size_t h = std::hash<std::wstring_view>{}(k.text);
            h ^= static_cast<size_t>(k.wb) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= static_cast<size_t>(k.hb) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<uintptr_t>{}(k.fmt) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
        size_t operator()(const TextLayoutKey& k) const noexcept {
            return (*this)(TextLayoutKeyView{k.text, k.wb, k.hb, k.fmt});
        }
    };
    struct TextLayoutKeyEq {
        using is_transparent = void;
        bool operator()(const TextLayoutKey& a, const TextLayoutKey& b) const noexcept {
            return a.wb == b.wb && a.hb == b.hb && a.fmt == b.fmt && a.text == b.text;
        }
        bool operator()(const TextLayoutKey& a, const TextLayoutKeyView& b) const noexcept {
            return a.wb == b.wb && a.hb == b.hb && a.fmt == b.fmt && a.text == b.text;
        }
        bool operator()(const TextLayoutKeyView& a, const TextLayoutKey& b) const noexcept {
            return a.wb == b.wb && a.hb == b.hb && a.fmt == b.fmt && a.text == b.text;
        }
    };
    struct CachedTextLayout {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        std::list<TextLayoutKey>::iterator lru_it;
    };
    std::list<TextLayoutKey> m_textLayoutLru;
    std::unordered_map<TextLayoutKey, CachedTextLayout, TextLayoutKeyHash, TextLayoutKeyEq> m_textLayoutCache;
    std::wstring m_cachedRawUrlText;
    bool m_cachedUrlDomainOnly = false;
    std::wstring m_cachedUrlText;
    UINT32 m_cachedUrlPrefLen = 0;
    UINT32 m_cachedUrlDomLen = 0;
    IDWriteTextLayout* m_cachedUrlLayoutPtr = nullptr;
    std::string m_cachedProfileNameSrc;
    std::wstring m_cachedProfileNameW;
    void EnsureBrandFormat();
    void DrawTabFadeMask(const D2D1_RECT_F& fade_rc, bool active, bool hovered);
    HitKind m_lastHoverKind = HitKind::None;
    int m_lastHoverIdx = -1;
    float m_hoverAlpha = 0.0f;
    std::wstring m_scratchLabel;
    std::wstring m_qlKeyScratch;
    std::vector<int> m_pinnedIdxScratch;
    std::vector<HitRegion> m_hits;
    bool m_hitsDirty = true;
    int m_fullRepaintFrames = 2;
    RECT m_prevDirtyRect{};
    uint32_t m_accentRgb = 0x38BDF8u;
    std::string m_chromeThemeId = "oled";
    ThemeTokens m_theme = kThemeTokens;
};

} // namespace browsebai
