#include "chrome_renderer.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

namespace browsebai {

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
        const std::wstring_view filter_w = compact_rail ? std::wstring_view{} : std::wstring_view(state.vert_tab_filter);
        const int tab_count = static_cast<int>(state.tabs->Tabs().size());
        if (!compact_rail && filter_w.empty()) {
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
            if (!compact_rail && filter_w.empty() && tab->is_pinned) continue;
            if (!filter_w.empty() && !MatchesTabFilterW(tab->title, tab->url, filter_w)) continue;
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
        const int ql_n = std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size()));
        const bool show_add = (ql_n < kMaxStartQuickLinks);
        const auto sg = ComputeStartPageGridLayout(vp_w, area_h, ql_n, show_add, s, state.start_grid_cols);
        const int cols = sg.cols;
        const float left_x = static_cast<float>(left_w_px) + sg.left_x;
        const float grid_y = static_cast<float>(top_y) + sg.grid_y;
        const float gap = sg.gap;
        const float card_w = sg.card_w;
        const float card_h = sg.card_h;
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

    // Silky 60fps eased hover fade across toolbar buttons, pills, tabs, and Start Page cards
    if (state.hover.kind != m_lastHoverKind || state.hover.index != m_lastHoverIdx) {
        m_lastHoverKind = state.hover.kind;
        m_lastHoverIdx = state.hover.index;
        m_hoverAlpha = (state.hover.kind == HitKind::None) ? 0.0f : 0.22f;
    }
    const float target_hover = (state.hover.kind == HitKind::None) ? 0.0f : 1.0f;
    if (std::abs(m_hoverAlpha - target_hover) > 0.008f) {
        const float ha = ComputeExpSmoothAlpha(dt_sec, 22.0f);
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
        const std::wstring_view filter_w = compact_rail ? std::wstring_view{} : std::wstring_view(state.vert_tab_filter);
        const int tab_count = state.tabs ? static_cast<int>(state.tabs->Tabs().size()) : 0;

        if (!compact_rail && filter_w.empty() && state.tabs) {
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
            if (!compact_rail && filter_w.empty() && tab->is_pinned) continue;
            if (!filter_w.empty() && !MatchesTabFilterW(tab->title, tab->url, filter_w)) {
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
                    if (hidden_n > 0) {
                        pill_lbl += L" +";
                        pill_lbl += std::to_wstring(hidden_n);
                    }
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
            D2D1_RECT_F tr = D2D1::RectF(draw_x, 4.0f * s, draw_x + tw - 4.0f * s, tab_h);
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
    const float ng_top = lay.nav_group_pill.top + 1.0f * s;
    const float ng_bot = lay.nav_group_pill.bottom - 1.0f * s;
    float lx = lay.nav_group_pill.left + 3.0f * s;
    m_hits.push_back({HitKind::Back, -1, D2D1::RectF(lx, ng_top, lx + bw30, ng_bot)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(lx, ng_top, lx + bw30, ng_bot)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(lx, ng_top, lx + bw30, ng_bot)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Home, -1, D2D1::RectF(lx, ng_top, lx + bw30, ng_bot)});

    m_hits.push_back({HitKind::ShieldToggle, -1, D2D1::RectF(lay.shield_pill.left, lay.shield_pill.top, lay.shield_pill.right, lay.shield_pill.bottom)});
    float url_hit_r = std::max<float>(lay.url_pill.left + 24.0f * s, lay.shield_pill.left - 2.0f * s);
    if (!state.show_native_start && !state.url_focused && !state.active_url_text.empty() && (url_hit_r - lay.url_pill.left) > 96.0f * s) {
        const float cw = 22.0f * s;
        m_hits.push_back({HitKind::CopyUrl, -1, D2D1::RectF(url_hit_r - cw, lay.shield_pill.top, url_hit_r, lay.shield_pill.bottom)});
        url_hit_r -= (cw + 2.0f * s);
    }
    m_hits.push_back({HitKind::UrlBar, -1, D2D1::RectF(lay.url_pill.left + 2.0f * s, lay.url_pill.top, url_hit_r, lay.url_pill.bottom)});
    m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(lay.bookmark_btn.left, lay.bookmark_btn.top, lay.bookmark_btn.right, lay.bookmark_btn.bottom)});
    if (state.show_zoom_pill) {
        m_hits.push_back({HitKind::ZoomReset, -1, D2D1::RectF(lay.zoom_pill.left, lay.zoom_pill.top, lay.zoom_pill.right, lay.zoom_pill.bottom)});
    }
    if (!lay.boost_pill.Empty()) {
        m_hits.push_back({HitKind::BoostToggle, -1, D2D1::RectF(lay.boost_pill.left, lay.boost_pill.top, lay.boost_pill.right, lay.boost_pill.bottom)});
    }
    if (!lay.ram_badge.Empty()) {
        m_hits.push_back({HitKind::RamBadge, -1, D2D1::RectF(lay.ram_badge.left, lay.ram_badge.top, lay.ram_badge.right, lay.ram_badge.bottom)});
    }

    float rx = state.vertical_tabs_enabled ? (static_cast<float>(w) - win_w * 3.0f - 8.0f * s) : (static_cast<float>(w) - 8.0f * s);
    auto push_right = [&](HitKind k, int idx, float bw) {
        m_hits.push_back({k, idx, D2D1::RectF(rx - bw, ny1, rx, ny2)});
        rx -= (bw + bgap);
    };
    push_right(HitKind::AppMenu, -1, bw30);
    push_right(HitKind::ProfileSwitcher, -1, lay.profile_pill_w > 0.0f ? lay.profile_pill_w : bw30);
    push_right(HitKind::Downloads, -1, bw30);
    push_right(HitKind::Extensions, -1, bw30);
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
            const bool has_bm_ico = (state.bookmark_icons && i < static_cast<int>(state.bookmark_icons->size()) &&
                                     !(*state.bookmark_icons)[static_cast<size_t>(i)].icon_bgra.empty());
            const float ico_pad = has_bm_ico ? 18.0f * s : 0.0f;
            const float bw = std::clamp(static_cast<float>(chars) * 7.2f * s + 20.0f * s + ico_pad, 56.0f * s, 184.0f * s);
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
        const float vp_w = std::max<float>(320.0f, static_cast<float>(w - left_w_px));
        const int ql_n = (state.show_start_quick_links && state.quick_links)
            ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
        const bool show_add = state.show_start_quick_links && (ql_n < kMaxStartQuickLinks);
        const auto sg = ComputeStartPageGridLayout(vp_w, area_h, ql_n, show_add, s, state.start_grid_cols);
        const int cols = sg.cols;
        const float left_x = static_cast<float>(left_w_px) + sg.left_x;
        const float sb_x = static_cast<float>(left_w_px) + sg.sb_x;
        const float sb_y = static_cast<float>(top_y) + sg.sb_y;
        m_hits.push_back({HitKind::StartSearch, -1, D2D1::RectF(sb_x, sb_y, sb_x + sg.sb_w, sb_y + sg.sb_h)});

        if (!state.is_dragging_ql && (m_lastQlLayoutW != w || m_lastQlLayoutH != h || m_lastQlGridCols != cols || m_qlAnimPos.size() > 32)) {
            m_qlAnimPos.clear();
            m_lastQlLayoutW = w;
            m_lastQlLayoutH = h;
            m_lastQlGridCols = cols;
        }
        const float grid_y = static_cast<float>(top_y) + sg.grid_y;
        const float gap = sg.gap;
        const float card_w = sg.card_w;
        const float card_h = sg.card_h;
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
        const int total_slots = std::max<int>(1, ql_n + (show_add ? 1 : 0));
        const int total_rows = (total_slots + cols - 1) / cols;
        const float local_grid_bot = (grid_y - static_cast<float>(top_y)) + static_cast<float>(total_rows) * card_h +
                                     static_cast<float>(std::max<int>(0, total_rows - 1)) * gap;
        const auto dock = ComputeStartBottomDockLayout(vp_w, area_h, local_grid_bot, s);
        const float ox = static_cast<float>(left_w_px);
        const float oy = static_cast<float>(top_y);
        if (dock.show_dock) {
            m_hits.push_back({HitKind::StartRecentTabs, -1, D2D1::RectF(ox + dock.recent_btn.left, oy + dock.recent_btn.top, ox + dock.recent_btn.right, oy + dock.recent_btn.bottom)});
        }
    }
    m_hitsDirty = false;
}



bool ChromeRenderer::GetHitRect(HitKind kind, D2D1_RECT_F& out_rc) const {
    for (const auto& h : m_hits) {
        if (h.kind == kind) {
            out_rc = h.rect;
            return true;
        }
    }
    return false;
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
        const std::wstring_view filter_w = compact_rail ? std::wstring_view{} : std::wstring_view(state.vert_tab_filter);
        if (!compact_rail && filter_w.empty()) {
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
            if (!compact_rail && filter_w.empty() && tab->is_pinned) continue;
            if (!filter_w.empty() && !MatchesTabFilterW(tab->title, tab->url, filter_w)) continue;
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
        case HitKind::ShieldToggle: return L"Tools & Social Seen Blocker";
        case HitKind::CopyUrl: return L"Copy URL";
        case HitKind::BoostToggle: return L"Boost Mode (Click to toggle HighQoS)";
        case HitKind::RamBadge: return L"Live RAM Usage (Click for Task Manager, Right-click to trim RAM)";
        case HitKind::TabGroupPill: return L"Tab Group (Click to collapse / expand)";
        case HitKind::SplitDivider: return L"Drag to resize Split View";
        case HitKind::StartSearch: return L"Search or enter URL (Ctrl+L)";
        case HitKind::StartAddQuickLink: return L"Add a custom shortcut";
        case HitKind::StartRecentTabs: return L"Recent Tabs & Browsing History (Right-click to reopen closed tab)";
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
        case HitKind::ProfileSwitcher: return L"Switch Profile (Click to open or manage isolated profiles)";
        case HitKind::AppMenu: return L"BrowseBai Menu (Tabs, Zoom, Print, Tools, Settings)";
        case HitKind::Minimize: return L"Minimize";
        case HitKind::Maximize: return L"Maximize / Restore";
        case HitKind::Close: return L"Close BrowseBai";
        default: return L"";
    }
}

} // namespace browsebai
