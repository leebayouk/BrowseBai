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

    // Single-row merged top bar when Vertical Tabs are enabled; extra-slim when Compact Mode is on
    const int base_tab_h = in.compact_mode ? 30 : 34;
    const int base_nav_h = in.vertical_tabs_enabled ? (in.compact_mode ? 36 : 40) : (in.compact_mode ? 34 : 38);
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
        r.update_bar_h = ScaleLayoutPx(40, s);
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
    if (in.find_visible) {
        r.find_bar_y = y;
        r.find_bar_h = ScaleLayoutPx(in.compact_mode ? 34 : 38, s);
        y += r.find_bar_h;
    }
    r.top_total_h = y;
    r.bottom_h = in.has_download_bar ? ScaleLayoutPx(in.compact_mode ? 34 : 38, s) : 0;
    r.left_rail_w = std::max<int>(0, in.sidebar_width_px);

    // 4px spacing grid on the nav bar
    const float pad = 8.0f * s;
    const float gap = 4.0f * s;
    const float btn_w = 30.0f * s;
    const float win_btn_w = static_cast<float>(ScaleLayoutPx(42, s));
    const float nav_left = pad + (btn_w + gap) * 4.0f + 4.0f * s;

    // Right toolbar: [Window controls if vertical_tabs] + [Menu, Extensions, Downloads] + [Pinned/Overflow] + [Divider] + [Bookmark, Media?, Zoom?]
    float right_cursor = static_cast<float>(w) - pad;
    if (in.vertical_tabs_enabled) {
        right_cursor = static_cast<float>(w) - win_btn_w * 3.0f - pad;
    }
    // Core right tools: AppMenu, Extensions, Downloads (3 buttons)
    const float tools_fixed_w = (btn_w + gap) * 3.0f;
    // Page actions: Bookmark + optional Media + optional Zoom + 1px divider
    float page_actions_w = (btn_w + gap) + 10.0f * s;
    if (in.has_audible_tab) page_actions_w += (btn_w + gap);
    if (in.show_zoom_pill) page_actions_w += (48.0f * s + gap);

    const float min_url_w = 220.0f * s;
    const float avail_for_pinned = std::max<float>(0.0f, (right_cursor - nav_left) - tools_fixed_w - page_actions_w - min_url_w);
    const int max_pinned = std::min<int>(6, static_cast<int>(in.pinned_ext_count));
    const float ext_slot = 30.0f * s + gap;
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

    const float avail_pill_right = divider_x - page_actions_w + 4.0f * s;
    const float pill_right = std::max<float>(nav_left + 40.0f * s, std::min<float>(avail_pill_right, divider_x - 4.0f * s));
    const float pill_pad = (in.compact_mode ? 4.0f : 5.0f) * s;
    const float pill_top = static_cast<float>(r.nav_bar_y) + pill_pad;
    const float pill_bot = static_cast<float>(r.nav_bar_y + r.nav_bar_h) - pill_pad;
    r.url_pill = {nav_left, pill_top, pill_right, pill_bot};

    const float edit_h = static_cast<float>(std::clamp(in.edit_text_height_px, 14, std::max<int>(16, r.nav_bar_h - 10)));
    const float edit_y = static_cast<float>(r.nav_bar_y) + (static_cast<float>(r.nav_bar_h) - edit_h) * 0.5f;
    const float left_inset = (in.blocked_count > 0 ? 74.0f : 56.0f) * s;
    const float edit_right = std::max<float>(nav_left + 12.0f * s, pill_right - 10.0f * s);
    const float edit_left = std::min<float>(nav_left + left_inset, std::max<float>(nav_left + 8.0f * s, edit_right - 16.0f * s));
    r.url_edit = {
        edit_left,
        edit_y,
        std::max<float>(edit_left, edit_right),
        edit_y + edit_h
    };

    // Floating-styled Find pill card aligned to top-right
    if (in.find_visible) {
        const float fp_w = std::min<float>(344.0f * s, static_cast<float>(w) - 24.0f * s);
        const float fp_r = static_cast<float>(w) - 12.0f * s;
        const float fp_l = std::max<float>(12.0f * s, fp_r - fp_w);
        const float fp_t = static_cast<float>(r.find_bar_y) + 4.0f * s;
        const float fp_b = static_cast<float>(r.find_bar_y + r.find_bar_h) - 4.0f * s;
        r.find_pill = {fp_l, fp_t, fp_r, fp_b};
        const float fe_y = fp_t + (fp_b - fp_t - edit_h) * 0.5f;
        r.find_edit = {fp_l + 10.0f * s, fe_y, std::max<float>(fp_l + 80.0f * s, fp_r - 114.0f * s), fe_y + edit_h};
    }

    // Vertical sidebar filter pill + bottom-anchored workspace pill
    if (r.left_rail_w > 0) {
        const float lw = static_cast<float>(r.left_rail_w);
        const float rail_bot = static_cast<float>(h - r.bottom_h);
        const float vf_t = static_cast<float>(r.rail_top_y) + 42.0f * s;
        const float vf_b = vf_t + 26.0f * s;
        r.vert_filter_pill = {8.0f * s, vf_t, std::max<float>(24.0f * s, lw - 8.0f * s), vf_b};
        const float vfe_y = vf_t + (vf_b - vf_t - edit_h) * 0.5f;
        r.vert_filter_edit = {14.0f * s, vfe_y, std::max<float>(30.0f * s, lw - 14.0f * s), vfe_y + edit_h};
        const float ws_min_top = static_cast<float>(r.rail_top_y) + 4.0f * s;
        const float ws_bot = std::max<float>(ws_min_top, rail_bot - 8.0f * s);
        const float ws_top = std::max<float>(ws_min_top, ws_bot - 28.0f * s);
        r.rail_workspace_pill = {8.0f * s, ws_top, std::max<float>(24.0f * s, lw - 8.0f * s), ws_bot};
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
