#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace browsebai {

struct ThemeTokens {
    uint32_t base_bg = 0x0F172Au;       // Tier 0: Window base / start backdrop
    uint32_t rail_bg = 0x141C2Bu;       // Tier 1: Tab strip / vertical sidebar
    uint32_t bar_bg = 0x182234u;        // Tier 2: Nav bar / bookmarks / cards
    uint32_t pill_bg = 0x223047u;       // Tier 3: URL pill / active tab / elevated buttons
    uint32_t filter_bg = 0x1E293Bu;     // Vertical rail filter input fill
    uint32_t hover_bg = 0x24334Du;      // Subtle button/tab hover surface
    uint32_t pressed_bg = 0x1A263Bu;    // Pressed micro-feedback surface
    uint32_t border = 0x293548u;        // Hairline structural border
    uint32_t text = 0xE2E8F0u;          // Primary foreground
    uint32_t muted = 0x94A3B8u;         // Secondary / muted foreground
};

inline constexpr ThemeTokens kThemeTokens{
    0x05070Au, 0x080B0Fu, 0x0A0D12u, 0x11161Eu, 0x0D1117u,
    0x171D26u, 0x0E131Au, 0x222934u, 0xE6EDF3u, 0x8B949Eu
};
inline constexpr ThemeTokens kSlateThemeTokens{
    0x0C111Cu, 0x141C2Bu, 0x161F2Eu, 0x223047u, 0x0F1623u,
    0x24334Du, 0x1A263Bu, 0x293548u, 0xE2E8F0u, 0x94A3B8u
};

std::string NormalizeChromeTheme(std::string_view raw_id);
ThemeTokens GetChromeThemeTokens(std::string_view theme_id) noexcept;
uint32_t ResolveWebViewBgRgb(std::string_view theme_id, bool is_flyout = false) noexcept;

struct LayoutRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const { return right > left ? (right - left) : 0.0f; }
    float Height() const { return bottom > top ? (bottom - top) : 0.0f; }
    bool Empty() const { return right <= left || bottom <= top; }
};

struct UrlHighlightParts {
    std::string prefix;
    std::string domain;
    std::string suffix;
};

struct ChromeLayoutInput {
    int width = 1280;
    int height = 820;
    float scale = 1.0f;
    bool is_fullscreen = false;
    bool vertical_tabs_enabled = false;
    bool sidebar_collapsed = false;
    bool compact_mode = false;
    int sidebar_width_px = 0;
    bool show_bookmarks_bar = false;
    bool has_update_banner = false;
    bool has_perm_banner = false;
    bool has_prompt_bar = false;
    bool has_download_bar = false;
    bool show_zoom_pill = false;
    bool show_boost_pill = false;
    bool show_ram_badge = false;
    bool show_forward_btn = true;
    bool show_home_btn = true;
    bool show_downloads_btn = true;
    bool shield_enabled = true;
    int blocked_count = 0;
    size_t pinned_ext_count = 0;
    size_t profile_label_len = 0;
    int edit_text_height_px = 20;
};

struct ChromeLayoutResult {
    int tab_bar_h = 0;
    int nav_bar_y = 0;
    int nav_bar_h = 0;
    int bookmarks_bar_y = 0;
    int bookmarks_bar_h = 0;
    int update_bar_y = 0;
    int update_bar_h = 0;
    int perm_bar_y = 0;
    int perm_bar_h = 0;
    int prompt_bar_y = 0;
    int prompt_bar_h = 0;
    int top_total_h = 0;
    int bottom_h = 0;
    int left_rail_w = 0;
    int rail_top_y = 0;

    int visible_pinned_ext_count = 0;
    bool has_overflow_ext = false;
    float toolbar_divider_x = 0.0f;
    float profile_pill_w = 0.0f;
    float toolbar_btn_w = 30.0f;
    bool merged_perf_pill = false;

    LayoutRect nav_group_pill{};
    LayoutRect url_pill{};
    LayoutRect url_edit{};
    LayoutRect bookmark_btn{};
    LayoutRect zoom_pill{};
    LayoutRect shield_pill{};
    bool shield_pill_compact = false;
    LayoutRect status_capsule{};
    LayoutRect boost_pill{};
    LayoutRect ram_badge{};
    LayoutRect vert_filter_pill{};
    LayoutRect vert_filter_edit{};
    LayoutRect viewport{};
};

float SnapHalfPx(float value);
UrlHighlightParts SplitUrlForDomainHighlight(std::string_view url);
ChromeLayoutResult ComputeChromeLayout(const ChromeLayoutInput& in);

} // namespace browsebai
