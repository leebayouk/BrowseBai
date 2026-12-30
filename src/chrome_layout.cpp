#include "chrome_layout.hpp"
#include "core_logic.hpp"

#include <algorithm>
#include <cmath>

namespace browsebai {

namespace {
int ScaleLayoutPx(int base_px, float scale) {
    return std::max<int>(1, static_cast<int>(std::lround(static_cast<float>(base_px) * scale)));
}
} // namespace

std::string NormalizeChromeTheme(std::string_view raw_id) {
    std::string low;
    low.reserve(raw_id.size());
    for (char c : raw_id) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        low.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c);
    }
    if (low == "slate" || low == "classic" || low == "navy") return "slate";
    return "oled";
}

ThemeTokens GetChromeThemeTokens(std::string_view theme_id) noexcept {
    if (theme_id == "slate" || theme_id == "Slate" || theme_id == "SLATE") {
        return kSlateThemeTokens;
    }
    return kThemeTokens;
}

uint32_t ResolveWebViewBgRgb(std::string_view theme_id, bool is_flyout) noexcept {
    const ThemeTokens t = GetChromeThemeTokens(theme_id);
    return is_flyout ? t.bar_bg : t.base_bg;
}

float SnapHalfPx(float value) {
    return std::floor(value) + 0.5f;
}

UrlHighlightParts SplitUrlForDomainHighlight(std::string_view url) {
    UrlHighlightParts out;
    if (url.empty()) return out;

    const size_t scheme_pos = url.find("://");
    if (scheme_pos == std::string_view::npos) {
        out.domain = std::string(url);
        return out;
    }

    const size_t host_start = scheme_pos + 3;
    out.prefix = std::string(url.substr(0, host_start));
    if (host_start >= url.size()) return out;

    const size_t auth_end = url.find_first_of("/?#", host_start);
    const std::string_view authority = (auth_end == std::string_view::npos)
                                           ? url.substr(host_start)
                                           : url.substr(host_start, auth_end - host_start);
    const std::string_view path_tail = (auth_end == std::string_view::npos)
                                           ? std::string_view{}
                                           : url.substr(auth_end);

    size_t dom_start = 0;
    const size_t at = authority.rfind('@');
    if (at != std::string_view::npos) {
        out.prefix.append(authority.substr(0, at + 1));
        dom_start = at + 1;
    }
    const std::string_view host_port = authority.substr(dom_start);
    size_t port_pos = std::string_view::npos;
    if (!host_port.empty() && host_port.front() == '[') {
        const size_t rb = host_port.find(']');
        if (rb != std::string_view::npos && rb + 1 < host_port.size() && host_port[rb + 1] == ':') {
            port_pos = rb + 1;
        }
    } else {
        port_pos = host_port.find(':');
    }
    if (port_pos == std::string_view::npos) {
        out.domain = std::string(host_port);
        out.suffix = std::string(path_tail);
    } else {
        out.domain = std::string(host_port.substr(0, port_pos));
        out.suffix = std::string(host_port.substr(port_pos)) + std::string(path_tail);
    }
    return out;
}

ChromeLayoutResult ComputeChromeLayout(const ChromeLayoutInput& in) {
    ChromeLayoutResult r;
    const float s = std::clamp(in.scale, 1.0f, 3.0f);
    const int w = std::max<int>(320, in.width);
    const int h = std::max<int>(200, in.height);

    if (in.is_fullscreen) {
        r.viewport = {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)};
        return r;
    }

    // Single-row merged top bar when Vertical Tabs are enabled; 56px ultra-slim horizontal chrome in Compact Mode
    const int base_tab_h = in.compact_mode ? 26 : 34;
    const int base_nav_h = in.vertical_tabs_enabled ? (in.compact_mode ? 32 : 40) : (in.compact_mode ? 30 : 38);
    r.tab_bar_h = in.vertical_tabs_enabled ? 0 : ScaleLayoutPx(base_tab_h, s);
    r.nav_bar_y = r.tab_bar_h;
    r.nav_bar_h = ScaleLayoutPx(base_nav_h, s);

    int y = r.nav_bar_y + r.nav_bar_h;
    r.rail_top_y = y;

    if (in.show_bookmarks_bar) {
        r.bookmarks_bar_y = y;
        r.bookmarks_bar_h = ScaleLayoutPx(in.compact_mode ? 24 : 28, s);
        y += r.bookmarks_bar_h;
    }
    if (in.has_update_banner) {
        r.update_bar_y = y;
        r.update_bar_h = ScaleLayoutPx(32, s);
        y += r.update_bar_h;
    }
    if (in.has_perm_banner) {
        r.perm_bar_y = y;
        r.perm_bar_h = ScaleLayoutPx(36, s);
        y += r.perm_bar_h;
    }
    if (in.has_prompt_bar) {
        r.prompt_bar_y = y;
        r.prompt_bar_h = ScaleLayoutPx(36, s);
        y += r.prompt_bar_h;
    }
    r.top_total_h = y;
    r.bottom_h = in.has_download_bar ? ScaleLayoutPx(in.compact_mode ? 34 : 38, s) : 0;
    r.left_rail_w = std::max<int>(0, in.sidebar_width_px);

    // 4px spacing grid on the nav bar (26dp buttons in Compact Mode, 30dp normal)
    const float pad = (in.compact_mode ? 6.0f : 8.0f) * s;
    const float gap = (in.compact_mode ? 3.0f : 4.0f) * s;
    const float btn_w = (in.compact_mode ? 26.0f : 30.0f) * s;
    r.toolbar_btn_w = btn_w;
    const float win_btn_w = static_cast<float>(ScaleLayoutPx(42, s));
    const int nav_btn_count = 2 + (in.show_forward_btn ? 1 : 0) + (in.show_home_btn ? 1 : 0);
    const float nav_group_l = pad;
    const float nav_group_r = nav_group_l + btn_w * static_cast<float>(nav_btn_count)
                            + gap * static_cast<float>(std::max<int>(0, nav_btn_count - 1)) + 6.0f * s;
    const float nav_left = nav_group_r + (in.compact_mode ? 6.0f : 8.0f) * s;

    // Right toolbar: [Pinned/Overflow + Extensions] + [Downloads?] + [Profile] + [AppMenu] + [Window controls if vertical_tabs]
    float right_cursor = static_cast<float>(w) - pad;
    if (in.vertical_tabs_enabled) {
        right_cursor = static_cast<float>(w) - win_btn_w * 3.0f - pad;
    }
    const float prof_w = (in.profile_label_len > 0)
        ? std::clamp(static_cast<float>(in.profile_label_len) * 6.5f * s + 24.0f * s, 52.0f * s, 92.0f * s)
        : btn_w;
    r.profile_pill_w = prof_w;
    const int fixed_btn_cnt = 2 + (in.show_downloads_btn ? 1 : 0); // Extensions, AppMenu, optional Downloads
    const float tools_fixed_w = (btn_w + gap) * static_cast<float>(fixed_btn_cnt) + (prof_w + gap);
    // Unified Omnibox: Shield button + optional Zoom pill + Bookmark ribbon inside url_pill
    const float inline_bm_w = 26.0f * s;
    const float inline_zoom_w = in.show_zoom_pill ? (44.0f * s + 3.0f * s) : 0.0f;
    const float right_inline_w = inline_bm_w + inline_zoom_w + 32.0f * s;
    const float divider_gap = 8.0f * s;

    const bool merge_perf = in.compact_mode && in.show_ram_badge && (static_cast<float>(w) >= 860.0f * s);
    r.merged_perf_pill = merge_perf;
    const bool can_boost = !merge_perf && in.show_boost_pill && (static_cast<float>(w) >= 900.0f * s);
    const bool can_ram = merge_perf || (in.show_ram_badge && (static_cast<float>(w) >= 1040.0f * s));
    const float boost_w = can_boost ? (80.0f * s) : 0.0f;
    const float ram_w = can_ram ? ((merge_perf ? 76.0f : 68.0f) * s) : 0.0f;
    const float status_inner_gap = (can_boost && can_ram) ? (3.0f * s) : 0.0f;
    const float status_cap_pad = (can_boost || can_ram) ? (2.0f * s) : 0.0f;
    const float status_block_w = (can_boost || can_ram)
        ? (boost_w + ram_w + status_inner_gap + status_cap_pad * 2.0f + 6.0f * s)
        : 0.0f;

    const float min_url_w = 220.0f * s + right_inline_w + status_block_w;
    const float avail_for_pinned = std::max<float>(0.0f, (right_cursor - nav_left) - tools_fixed_w - divider_gap - min_url_w);
    const int max_pinned = std::min<int>(6, static_cast<int>(in.pinned_ext_count));
    const float ext_slot = btn_w + gap;
    int fit_count = static_cast<int>(std::floor(avail_for_pinned / ext_slot));
    if (fit_count >= max_pinned) {
        r.visible_pinned_ext_count = max_pinned;
        r.has_overflow_ext = false;
    } else {
        r.has_overflow_ext = (max_pinned > 0);
        r.visible_pinned_ext_count = std::max<int>(0, std::min<int>(max_pinned - 1, fit_count - 1));
    }

    float pinned_block_w = static_cast<float>(r.visible_pinned_ext_count) * ext_slot;
    if (r.has_overflow_ext) pinned_block_w += (btn_w + gap);

    const float divider_x = right_cursor - tools_fixed_w - pinned_block_w - 4.0f * s;
    r.toolbar_divider_x = SnapHalfPx(divider_x);

    float pill_right_limit = divider_x - 6.0f * s;
    const float pill_pad_pre = (in.compact_mode ? 4.0f : 5.0f) * s;
    const float pill_top_pre = static_cast<float>(r.nav_bar_y) + pill_pad_pre;
    const float pill_bot_pre = static_cast<float>(r.nav_bar_y + r.nav_bar_h) - pill_pad_pre;
    if (can_boost || can_ram) {
        const float cap_r = pill_right_limit;
        const float cap_l = cap_r - (boost_w + ram_w + status_inner_gap + status_cap_pad * 2.0f);
        r.status_capsule = {cap_l, pill_top_pre, cap_r, pill_bot_pre};
        const float sub_t = pill_top_pre + 1.0f * s;
        const float sub_b = pill_bot_pre - 1.0f * s;
        float cur_r = cap_r - status_cap_pad;
        if (can_ram) {
            r.ram_badge = {cur_r - ram_w, sub_t, cur_r, sub_b};
            cur_r = r.ram_badge.left - status_inner_gap;
        }
        if (can_boost) {
            r.boost_pill = {cur_r - boost_w, sub_t, cur_r, sub_b};
        }
        pill_right_limit = cap_l - 6.0f * s;
    }

    const float avail_pill_right = pill_right_limit;
    const float pill_right = std::min<float>(divider_x - 4.0f * s, std::max<float>(nav_left + 16.0f * s, avail_pill_right));
    const float pill_pad = (in.compact_mode ? 4.0f : 5.0f) * s;
    const float pill_top = static_cast<float>(r.nav_bar_y) + pill_pad;
    const float pill_bot = static_cast<float>(r.nav_bar_y + r.nav_bar_h) - pill_pad;
    r.nav_group_pill = {nav_group_l, pill_top, nav_group_r, pill_bot};
    r.url_pill = {nav_left, pill_top, pill_right, pill_bot};

    const float inner_pad_y = 2.0f * s;
    float in_rx = pill_right - 3.0f * s;
    r.bookmark_btn = {std::max<float>(nav_left + 12.0f * s, in_rx - inline_bm_w), pill_top + inner_pad_y, in_rx, pill_bot - inner_pad_y};
    in_rx = r.bookmark_btn.left - 3.0f * s;
    if (in.show_zoom_pill) {
        const float zw = 44.0f * s;
        r.zoom_pill = {std::max<float>(nav_left + 12.0f * s, in_rx - zw), pill_top + inner_pad_y, in_rx, pill_bot - inner_pad_y};
        in_rx = r.zoom_pill.left - 4.0f * s;
    }

    // Minimal icon-only Shield button inside right side of URL bar
    r.shield_pill_compact = true;
    const float shield_w = 24.0f * s;
    const float shield_l = std::max<float>(nav_left + 26.0f * s, in_rx - shield_w);
    r.shield_pill = {shield_l, pill_top + inner_pad_y, in_rx, pill_bot - inner_pad_y};
    in_rx = r.shield_pill.left - 4.0f * s;

    const float edit_h = static_cast<float>(std::clamp(in.edit_text_height_px, 14, std::max<int>(16, r.nav_bar_h - 10)));
    const float edit_y = static_cast<float>(r.nav_bar_y) + (static_cast<float>(r.nav_bar_h) - edit_h) * 0.5f;
    const float left_inset = 30.0f * s;
    const float edit_right = std::max<float>(nav_left + 12.0f * s, std::min<float>(in_rx, pill_right - 10.0f * s));
    const float edit_left = std::min<float>(nav_left + left_inset, std::max<float>(nav_left + 8.0f * s, edit_right - 16.0f * s));
    r.url_edit = {
        edit_left,
        edit_y,
        std::max<float>(edit_left, edit_right),
        edit_y + edit_h
    };

    // Vertical sidebar filter pill
    if (r.left_rail_w > 0) {
        const float lw = static_cast<float>(r.left_rail_w);
        const float vf_t = static_cast<float>(r.rail_top_y) + 42.0f * s;
        const float vf_b = vf_t + 26.0f * s;
        r.vert_filter_pill = {8.0f * s, vf_t, std::max<float>(24.0f * s, lw - 8.0f * s), vf_b};
        const float vfe_y = vf_t + (vf_b - vf_t - edit_h) * 0.5f;
        r.vert_filter_edit = {14.0f * s, vfe_y, std::max<float>(30.0f * s, lw - 14.0f * s), vfe_y + edit_h};
    }

    r.viewport = {
        static_cast<float>(r.left_rail_w),
        static_cast<float>(r.top_total_h),
        static_cast<float>(std::max<int>(r.left_rail_w + 1, w)),
        static_cast<float>(std::max<int>(r.top_total_h + 1, h - r.bottom_h))
    };
    return r;
}

} // namespace browsebai
