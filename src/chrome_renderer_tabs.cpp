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
        const int cols = NormalizeStartGridCols(state.start_grid_cols);
        const float max_cw = std::min<float>((cols == 5 ? 800.0f : 660.0f) * s, vp_w - 48.0f * s);
        const float cx_mid = static_cast<float>(left_w_px) + vp_w * 0.5f;
        const float left_x = cx_mid - max_cw * 0.5f;
        const int ql_n = std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size()));
        const bool show_add = (ql_n < kMaxStartQuickLinks);
        const float content_h = ComputeStartPageContentHeight(ql_n, show_add, s, cols);
        const float base_y = static_cast<float>(top_y) + std::max<float>(28.0f * s, (area_h - content_h - 68.0f * s) * 0.42f);
        const float grid_y = base_y + 134.0f * s;
        const float gap = 10.0f * s;
        const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float card_h = 42.0f * s;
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

    // Smooth 60fps eased hover fade for floating pills & cards
    if (state.hover.kind != m_lastHoverKind || state.hover.index != m_lastHoverIdx) {
        m_lastHoverKind = state.hover.kind;
        m_lastHoverIdx = state.hover.index;
        m_hoverAlpha = (state.hover.kind == HitKind::None) ? 0.0f : 0.38f;
    }
    const float target_hover = (state.hover.kind == HitKind::None) ? 0.0f : 1.0f;
    if (std::abs(m_hoverAlpha - target_hover) > 0.008f) {
        const float ha = ComputeExpSmoothAlpha(dt_sec, 26.0f);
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
            D2D1_RECT_F tr = D2D1::RectF(draw_x, 4.0f * s, draw_x + tw - 4.0f * s, tab_h - 3.0f * s);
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
    float lx = 8.0f * s;
    m_hits.push_back({HitKind::Back, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Forward, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Reload, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)}); lx += bw30 + bgap;
    m_hits.push_back({HitKind::Home, -1, D2D1::RectF(lx, ny1, lx + bw30, ny2)});

    m_hits.push_back({HitKind::ShieldToggle, -1, D2D1::RectF(lay.shield_pill.left, lay.shield_pill.top, lay.shield_pill.right, lay.shield_pill.bottom)});
    m_hits.push_back({HitKind::UrlBar, -1, D2D1::RectF(lay.url_pill.left + 2.0f * s, lay.url_pill.top, std::max<float>(lay.url_pill.left + 24.0f * s, lay.shield_pill.left - 2.0f * s), lay.url_pill.bottom)});
    m_hits.push_back({HitKind::Bookmark, -1, D2D1::RectF(lay.bookmark_btn.left, lay.bookmark_btn.top, lay.bookmark_btn.right, lay.bookmark_btn.bottom)});
    if (state.show_zoom_pill) {
        m_hits.push_back({HitKind::ZoomReset, -1, D2D1::RectF(lay.zoom_pill.left, lay.zoom_pill.top, lay.zoom_pill.right, lay.zoom_pill.bottom)});
    }

    float rx = state.vertical_tabs_enabled ? (static_cast<float>(w) - win_w * 3.0f - 8.0f * s) : (static_cast<float>(w) - 8.0f * s);
    auto push_right = [&](HitKind k, int idx, float bw) {
        m_hits.push_back({k, idx, D2D1::RectF(rx - bw, ny1, rx, ny2)});
        rx -= (bw + bgap);
    };
    push_right(HitKind::AppMenu, -1, bw30);
    push_right(HitKind::Extensions, -1, bw30);
    push_right(HitKind::Downloads, -1, bw30);
    if (lay.show_split_btn) {
        push_right(HitKind::SplitViewToggle, -1, bw30);
    }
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
        const int cols = NormalizeStartGridCols(state.start_grid_cols);
        const float vp_w = std::max<float>(320.0f, static_cast<float>(w - left_w_px));
        const float max_cw = std::min<float>((cols == 5 ? 800.0f : 660.0f) * s, vp_w - 48.0f * s);
        const float cx_mid = static_cast<float>(left_w_px) + vp_w * 0.5f;
        const float left_x = cx_mid - max_cw * 0.5f;
        const int ql_n = state.quick_links ? std::min<int>(kMaxStartQuickLinks, static_cast<int>(state.quick_links->size())) : 0;
        const bool show_add = (ql_n < kMaxStartQuickLinks);
        const float content_h = ComputeStartPageContentHeight(ql_n, show_add, s, cols);
        const float base_y = static_cast<float>(top_y) + std::max<float>(28.0f * s, (area_h - content_h - 68.0f * s) * 0.42f);

        // v3.4.0: Sleek pill search bar directly beneath inline BrowseBai brand header
        const float sb_w = std::min<float>(540.0f * s, max_cw);
        const float sb_x = cx_mid - sb_w * 0.5f;
        const float sb_y = base_y + 66.0f * s;
        m_hits.push_back({HitKind::StartSearch, -1, D2D1::RectF(sb_x, sb_y, sb_x + sb_w, sb_y + 44.0f * s)});

        if (!state.is_dragging_ql && (m_lastQlLayoutW != w || m_lastQlLayoutH != h || m_qlAnimPos.size() > 32)) {
            m_qlAnimPos.clear();
            m_lastQlLayoutW = w;
            m_lastQlLayoutH = h;
            m_lastQlGridCols = cols;
        }
        // v3.4.0: Up to 16 Compact Horizontal Pill Shortcuts (4 or 5 cols) with 2D spring drag
        const float grid_y = sb_y + 68.0f * s;
        const float gap = 10.0f * s;
        const float card_w = (max_cw - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        const float card_h = 42.0f * s;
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
            m_hits.push_back({HitKind::StartDownloads, -1, D2D1::RectF(ox + dock.downloads_btn.left, oy + dock.downloads_btn.top, ox + dock.downloads_btn.right, oy + dock.downloads_btn.bottom)});
        }
        if (dock.show_shield) {
            m_hits.push_back({HitKind::StartShieldPill, -1, D2D1::RectF(ox + dock.shield_pill.left, oy + dock.shield_pill.top, ox + dock.shield_pill.right, oy + dock.shield_pill.bottom)});
        }
    }
    m_hitsDirty = false;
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
        case HitKind::ShieldToggle: return L"BrowseBai Ad & Tracker Shield (Click to toggle for this site)";
        case HitKind::TabGroupPill: return L"Tab Group (Click to collapse / expand)";
        case HitKind::SplitDivider: return L"Drag to resize Split View";
        case HitKind::StartSearch: return L"Search or enter URL (Ctrl+L)";
        case HitKind::StartAddQuickLink: return L"Add a custom shortcut";
        case HitKind::StartRecentTabs: return L"Recent Tabs & Browsing History (Right-click to reopen closed tab)";
        case HitKind::StartDownloads: return L"Downloads (Ctrl+J)";
        case HitKind::StartShieldPill: return L"BrowseBai Shield & Privacy Settings";
        case HitKind::SplitViewToggle: return L"Toggle Split View";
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
        case HitKind::AppMenu: return L"BrowseBai Menu (Tabs, Zoom, Print, Tools, Settings)";
        case HitKind::Minimize: return L"Minimize";
        case HitKind::Maximize: return L"Maximize / Restore";
        case HitKind::Close: return L"Close BrowseBai";
        default: return L"";
    }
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

void ChromeRenderer::DrawShieldBadge(const D2D1_RECT_F& r, bool enabled, int blocked_count, bool hovered, bool compact) {
    const float s = m_metrics.scale;
    const float rad = (r.bottom - r.top) * 0.5f;
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(r, rad, rad);
    if (m_brDynamic) {
        if (!compact) {
            const uint32_t bg = enabled ? (hovered ? 0x133B32u : 0x0E2B25u) : (hovered ? 0x263246u : 0x1B2434u);
            const uint32_t bd = enabled ? (hovered ? 0x34D399u : 0x1D5B4Cu) : (hovered ? 0x475569u : 0x2E3C52u);
            m_brDynamic->SetColor(D2D1::ColorF(bg, 0.92f));
            m_rt->FillRoundedRectangle(pill, m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(bd, 0.90f));
            m_rt->DrawRoundedRectangle(pill, m_brDynamic.Get(), 1.0f);
        } else if (hovered) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 6.0f * s, 6.0f * s), m_brTabActive.Get());
        }
    }
    const float sx = r.left + (compact ? 12.0f : 13.5f) * s;
    const float cy = (r.top + r.bottom) * 0.5f;
    ID2D1Brush* fg = enabled ? m_brOk.Get() : m_brMuted.Get();
    ID2D1StrokeStyle* st = m_roundStroke.Get();

    m_rt->DrawLine({sx, cy - 5.2f * s}, {sx + 4.6f * s, cy - 3.0f * s}, fg, 1.35f * s, st);
    m_rt->DrawLine({sx + 4.6f * s, cy - 3.0f * s}, {sx + 3.9f * s, cy + 1.6f * s}, fg, 1.35f * s, st);
    m_rt->DrawLine({sx + 3.9f * s, cy + 1.6f * s}, {sx, cy + 5.2f * s}, fg, 1.35f * s, st);
    m_rt->DrawLine({sx, cy + 5.2f * s}, {sx - 3.9f * s, cy + 1.6f * s}, fg, 1.35f * s, st);
    m_rt->DrawLine({sx - 3.9f * s, cy + 1.6f * s}, {sx - 4.6f * s, cy - 3.0f * s}, fg, 1.35f * s, st);
    m_rt->DrawLine({sx - 4.6f * s, cy - 3.0f * s}, {sx, cy - 5.2f * s}, fg, 1.35f * s, st);
    if (!enabled) {
        m_rt->DrawLine({sx - 4.4f * s, cy - 4.4f * s}, {sx + 4.4f * s, cy + 4.4f * s}, m_brDanger.Get(), 1.4f * s, st);
    } else {
        m_rt->DrawLine({sx - 1.8f * s, cy + 0.1f * s}, {sx - 0.3f * s, cy + 1.8f * s}, fg, 1.25f * s, st);
        m_rt->DrawLine({sx - 0.3f * s, cy + 1.8f * s}, {sx + 2.2f * s, cy - 1.5f * s}, fg, 1.25f * s, st);
    }

    if (!compact && m_subFormat) {
        const std::wstring lbl = Utf8ToWide(FormatShieldPillLabel(enabled, blocked_count, false));
        m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_subFormat.Get(),
                        D2D1::RectF(sx + 7.5f * s, r.top, r.right - 8.0f * s, r.bottom),
                        enabled ? m_brOk.Get() : m_brMuted.Get());
    } else if (blocked_count > 0 && m_badgeFormat) {
        wchar_t cnt_buf[16];
        const int cnt_len = (blocked_count > 99)
            ? std::swprintf(cnt_buf, 16, L"99+")
            : std::swprintf(cnt_buf, 16, L"%d", blocked_count);
        if (cnt_len > 0) {
            m_rt->DrawTextW(cnt_buf, static_cast<UINT32>(cnt_len), m_badgeFormat.Get(),
                            D2D1::RectF(sx + 6.0f * s, r.top, r.right - 2.0f * s, r.bottom),
                            enabled ? m_brOk.Get() : m_brMuted.Get());
        }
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
    } else if (kind == HitKind::TabClose) {
        m_rt->DrawLine({cx - 3.4f * s, cy - 3.4f * s}, {cx + 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
        m_rt->DrawLine({cx + 3.4f * s, cy - 3.4f * s}, {cx - 3.4f * s, cy + 3.4f * s}, brush, 1.45f * s, st);
    } else if (kind == HitKind::TabMute) {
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
    } else if (kind == HitKind::SplitViewToggle) {
        ID2D1Brush* sb = state_flag ? m_brAccent.Get() : brush;
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 6.2f * s, cy - 5.0f * s, cx + 6.2f * s, cy + 5.0f * s), 2.0f * s, 2.0f * s),
            sb, 1.4f * s, st);
        m_rt->DrawLine({cx, cy - 4.8f * s}, {cx, cy + 4.8f * s}, sb, 1.35f * s, st);
    } else if (kind == HitKind::Downloads) {
        // Down arrow into open U-shaped tray
        m_rt->DrawLine({cx, cy - 5.8f * s}, {cx, cy + 1.4f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 3.2f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 3.2f * s, cy - 1.4f * s}, {cx, cy + 1.8f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.6f * s, cy + 2.4f * s}, {cx - 5.6f * s, cy + 5.5f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx - 5.6f * s, cy + 5.5f * s}, {cx + 5.6f * s, cy + 5.5f * s}, brush, 1.55f * s, st);
        m_rt->DrawLine({cx + 5.6f * s, cy + 5.5f * s}, {cx + 5.6f * s, cy + 2.4f * s}, brush, 1.55f * s, st);
    } else if (kind == HitKind::Extensions) {
        // Classic puzzle piece outline with accent tabs
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.4f * s, cy - 2.8f * s, cx + 2.6f * s, cy + 5.4f * s), 1.5f * s, 1.5f * s), brush, 1.45f * s, st);
        m_rt->DrawEllipse(D2D1::Ellipse({cx - 1.4f * s, cy - 4.5f * s}, 1.85f * s, 1.85f * s), m_brAccent.Get(), 1.45f * s, st);
        m_rt->DrawEllipse(D2D1::Ellipse({cx + 4.3f * s, cy + 1.3f * s}, 1.85f * s, 1.85f * s), m_brAccent.Get(), 1.45f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brAccent.Get());
        }
    } else if (kind == HitKind::AppMenu) {
        // Clean 3 equal horizontal bars with crisp contrast
        m_rt->DrawLine({cx - 6.0f * s, cy - 4.2f * s}, {cx + 6.0f * s, cy - 4.2f * s}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx - 6.0f * s, cy}, {cx + 6.0f * s, cy}, brush, 1.7f * s, st);
        m_rt->DrawLine({cx - 6.0f * s, cy + 4.2f * s}, {cx + 6.0f * s, cy + 4.2f * s}, brush, 1.7f * s, st);
        if (state_flag) {
            m_rt->FillEllipse(D2D1::Ellipse({r.right - 5.5f * s, r.top + 5.5f * s}, 3.4f * s, 3.4f * s), m_brOk.Get());
        }
    }
}


void ChromeRenderer::DrawTopChrome(const ChromeRenderState& state, const ChromeLayoutResult& lay, int w, int top_h) {
    const float s = m_metrics.scale;
    const float wf = static_cast<float>(w);
    const float tab_h = static_cast<float>(lay.tab_bar_h);
    const float chrome_h = static_cast<float>(lay.nav_bar_y + lay.nav_bar_h);
    const BrowserTab* active_tab = state.tabs ? state.tabs->ActiveTab() : nullptr;
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(0x0D131F));
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, wf, static_cast<float>(top_h)), m_brDynamic.Get());
    }

    // v3.4.0: Compact sleek dark slate nav bar with subtle top glass hairline
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(0x131B29));
        m_rt->FillRectangle(D2D1::RectF(0, tab_h, wf, chrome_h), m_brDynamic.Get());
    } else {
        m_rt->FillRectangle(D2D1::RectF(0, tab_h, wf, chrome_h), m_brNav.Get());
    }
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.08f));
        m_rt->DrawLine({0, tab_h + 0.5f}, {wf, tab_h + 0.5f}, m_brDynamic.Get(), 1.0f);
    }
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

    // URL bar pill + HTTPS lock icon + crisp 1.5px accent focus ring
    const float pill_left = lay.url_pill.left;
    const float pill_right = lay.url_pill.right;
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(pill_left, lay.url_pill.top, pill_right, lay.url_pill.bottom), 12.0f * s, 12.0f * s);
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(0x182233u, 0.96f));
        m_rt->FillRoundedRectangle(pill, m_brDynamic.Get());
    } else {
        m_rt->FillRoundedRectangle(pill, m_brPill.Get());
    }
    ID2D1Brush* pill_border = (active_tab && active_tab->is_private)
        ? m_brPrivate.Get()
        : (state.url_focused ? m_brAccent.Get() : m_brPillBorder.Get());
    m_rt->DrawRoundedRectangle(pill, pill_border, state.url_focused ? 1.5f : 1.0f);

    DrawSecurityIcon(state.url_security,
                     D2D1::RectF(pill_left + 8.0f * s, lay.url_pill.top, pill_left + 28.0f * s, lay.url_pill.bottom));

    // Unfocused URL domain highlighting (cached split & drawing effects)
    if (!state.url_focused && !state.show_native_start && !state.active_url_text.empty() && m_textFormat && m_dwrite) {
        if (m_cachedUrlText != state.active_url_text) {
            m_cachedUrlText = state.active_url_text;
            const auto parts = SplitUrlForDomainHighlight(WideToUtf8(state.active_url_text));
            m_cachedUrlPrefLen = static_cast<UINT32>(Utf8ToWide(parts.prefix).size());
            m_cachedUrlDomLen = static_cast<UINT32>(Utf8ToWide(parts.domain).size());
            m_cachedUrlLayoutPtr = nullptr;
        }
        const float tx_l = lay.url_edit.left;
        const float tx_r = lay.url_edit.right;
        const float tx_w = std::max<float>(20.0f, tx_r - tx_l);
        const float tx_h = lay.url_pill.Height();
        if (IDWriteTextLayout* ul = GetOrCreateTextLayout(state.active_url_text, m_textFormat.Get(), tx_w, tx_h)) {
            if (ul != m_cachedUrlLayoutPtr) {
                const UINT32 total_len = static_cast<UINT32>(state.active_url_text.size());
                if (m_cachedUrlPrefLen > 0) ul->SetDrawingEffect(m_brMuted.Get(), {0, m_cachedUrlPrefLen});
                if (m_cachedUrlDomLen > 0) ul->SetDrawingEffect(m_brText.Get(), {m_cachedUrlPrefLen, m_cachedUrlDomLen});
                if (m_cachedUrlPrefLen + m_cachedUrlDomLen < total_len) {
                    ul->SetDrawingEffect(m_brMuted.Get(), {m_cachedUrlPrefLen + m_cachedUrlDomLen, total_len - (m_cachedUrlPrefLen + m_cachedUrlDomLen)});
                }
                m_cachedUrlLayoutPtr = ul;
            }
            m_rt->DrawTextLayout({tx_l, lay.url_pill.top}, ul, m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Pixel-snapped 1px divider separating Page Actions from Browser Tools
    if (lay.toolbar_divider_x > pill_right) {
        m_rt->DrawLine({lay.toolbar_divider_x, lay.nav_bar_y + 10.0f * s},
                       {lay.toolbar_divider_x, chrome_h - 10.0f * s}, m_brPillBorder.Get(), 1.0f);
    }

    const float bar_l = static_cast<float>(lay.left_rail_w);
    // Bookmarks Bar strip
    if (state.show_bookmarks_bar) {
        const float by1 = static_cast<float>(lay.bookmarks_bar_y);
        const float by2 = by1 + static_cast<float>(lay.bookmarks_bar_h);
        m_rt->FillRectangle(D2D1::RectF(bar_l, by1, wf, by2), m_brNav.Get());
        m_rt->DrawLine({bar_l, SnapHalfPx(by2 - 1.0f)}, {wf, SnapHalfPx(by2 - 1.0f)}, m_brPillBorder.Get(), 1.0f);
        if ((!state.bookmarks || state.bookmarks->empty()) && m_textFormat) {
            m_rt->DrawTextW(L"Bookmarks Bar (Ctrl+D to bookmark any page, Ctrl+Shift+B to hide)", 64,
                                  m_textFormat.Get(), D2D1::RectF(bar_l + 12.0f * s, by1, wf - 12.0f * s, by2), m_brMuted.Get());
        }
    }

    // Update Available / Live Updating Progress Bar banner (v2.7.4: clean, minimalistic, smooth 60fps)
    if (state.has_update_banner) {
        const float uy1 = static_cast<float>(lay.update_bar_y);
        const float uy2 = uy1 + static_cast<float>(lay.update_bar_h);
        const float ucy = (uy1 + uy2) * 0.5f;
        if (state.update_in_progress && m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x141E2Eu));
            m_rt->FillRectangle(D2D1::RectF(bar_l, uy1, wf, uy2), m_brDynamic.Get());
            m_brDynamic->SetColor(D2D1::ColorF(0x243247u));
            m_rt->DrawLine({bar_l, SnapHalfPx(uy2 - 1.0f)}, {wf, SnapHalfPx(uy2 - 1.0f)}, m_brDynamic.Get(), 1.0f);
        } else {
            m_rt->FillRectangle(D2D1::RectF(bar_l, uy1, wf, uy2), m_brUpdateBg.Get());
            m_rt->DrawLine({bar_l, SnapHalfPx(uy2 - 1.0f)}, {wf, SnapHalfPx(uy2 - 1.0f)}, m_brOk.Get(), 1.0f);
        }

        if (state.update_in_progress) {
            const float smooth_pct = std::clamp(state.update_anim_percent, 0.0f, 100.0f);
            const float frac = smooth_pct / 100.0f;
            const float pct_w = 38.0f * s;
            const float bar_w = std::min<float>(176.0f * s, std::max<float>(72.0f * s, (wf - bar_l) * 0.24f));
            const float pct_r = wf - 14.0f * s;
            const float pct_l = pct_r - pct_w;
            const float tr_r = pct_l - 10.0f * s;
            const float tr_l = tr_r - bar_w;
            const float tr_h = 4.5f * s;
            const float tr_t = ucy - tr_h * 0.5f;
            const float tr_b = tr_t + tr_h;

            // Subtle accent dot + clean status text on the left
            m_rt->FillEllipse(D2D1::Ellipse({bar_l + 18.0f * s, ucy}, 3.0f * s, 3.0f * s), m_brAccent.Get());
            const std::wstring umsg = state.update_stage_text.empty()
                ? (L"Updating BrowseBai " + state.update_tag + L"...")
                : state.update_stage_text;
            if (m_textFormat) {
                const float msg_l = bar_l + 28.0f * s;
                const float msg_w = std::max<float>(20.0f, tr_l - msg_l - 12.0f * s);
                if (IDWriteTextLayout* utl = GetOrCreateTextLayout(umsg, m_textFormat.Get(), msg_w, uy2 - uy1)) {
                    m_rt->DrawTextLayout({msg_l, uy1}, utl, m_brText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
                                    D2D1::RectF(msg_l, uy1, tr_l - 12.0f * s, uy2), m_brText.Get());
                }
            }

            // Minimalistic 4.5px rounded track + smooth interpolated fill
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(tr_l, tr_t, tr_r, tr_b), tr_h * 0.5f, tr_h * 0.5f),
                m_brPill.Get());
            if (frac > 0.002f) {
                const float fill_w = std::max<float>(tr_h, bar_w * frac);
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(tr_l, tr_t, std::min<float>(tr_r, tr_l + fill_w), tr_b), tr_h * 0.5f, tr_h * 0.5f),
                    m_brAccent.Get());
            }

            // Crisp percentage readout
            if (m_badgeFormat) {
                const int disp_pct = std::clamp(static_cast<int>(std::lround(smooth_pct)), 0, 100);
                wchar_t pct_buf[16];
                const int pct_len = std::swprintf(pct_buf, 16, L"%d%%", disp_pct);
                if (pct_len > 0) m_rt->DrawTextW(pct_buf, static_cast<UINT32>(pct_len), m_badgeFormat.Get(),
                                D2D1::RectF(pct_l, uy1, pct_r, uy2), m_brMuted.Get());
            }
        } else {
            std::wstring umsg = !state.update_error_text.empty()
                ? (L"Update failed: " + state.update_error_text)
                : (L"New BrowseBai update available: " + state.update_tag + L"  (SHA-256 verified)");
            if (m_textFormat) {
                m_rt->DrawTextW(umsg.c_str(), static_cast<UINT32>(umsg.size()), m_textFormat.Get(),
                                      D2D1::RectF(bar_l + 14.0f * s, uy1, wf - 284.0f * s, uy2), m_brText.Get());
            }
        }
    }

    // Inline Site Permission Request banner
    if (state.has_perm_banner) {
        const float ry1 = static_cast<float>(lay.perm_bar_y);
        const float ry2 = ry1 + static_cast<float>(lay.perm_bar_h);
        m_rt->FillRectangle(D2D1::RectF(bar_l, ry1, wf, ry2), m_brTabActive.Get());
        m_rt->DrawLine({bar_l, SnapHalfPx(ry2 - 1.0f)}, {wf, SnapHalfPx(ry2 - 1.0f)}, m_brWarn.Get(), 1.0f);
        if (m_textFormat) {
            m_rt->DrawTextW(state.perm_prompt_text.c_str(), static_cast<UINT32>(state.perm_prompt_text.size()),
                                  m_textFormat.Get(), D2D1::RectF(bar_l + 14.0f * s, ry1, wf - 246.0f * s, ry2), m_brText.Get());
        }
    }

    // Auto-detected extension prompt banner
    if (state.has_prompt_bar && state.detected_extensions && !state.detected_extensions->empty()) {
        const float py1 = static_cast<float>(lay.prompt_bar_y);
        const float py2 = py1 + static_cast<float>(lay.prompt_bar_h);
        m_rt->FillRectangle(D2D1::RectF(bar_l, py1, wf, py2), m_brPromptBg.Get());
        m_rt->DrawLine({bar_l, SnapHalfPx(py2 - 1.0f)}, {wf, SnapHalfPx(py2 - 1.0f)}, m_brAccent.Get(), 1.0f);
        const auto& first = state.detected_extensions->front();
        std::wstring msg = L"Extension detected (" + Utf8ToWide(first.source) + L"): " + Utf8ToWide(first.name);
        if (state.detected_extensions->size() > 1) {
            msg += L"  (+" + std::to_wstring(state.detected_extensions->size() - 1) + L" more)";
        }
        if (m_textFormat) {
            m_rt->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_textFormat.Get(),
                                  D2D1::RectF(bar_l + 14.0f * s, py1, wf - 246.0f * s, py2), m_brText.Get());
        }
    }

    const int active_idx = state.tabs ? state.tabs->ActiveIndex() : -1;

    auto draw_h_tab = [&](const HitRegion& hreg) {
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

            const auto& tab = state.tabs->Tabs()[hreg.index];
            const bool active = (hreg.index == active_idx);
            const bool tab_hovered = hovered ||
                ((state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                 state.hover.index == hreg.index);
            if (active) {
                // Design 3: Clean Frosted Glass active tab pill with glass rim & subtle bottom accent bar
                const D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                m_rt->FillRoundedRectangle(trr, m_brTabActive.Get());
                const bool is_dragged = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                if (is_dragged && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x020617u, 0.42f));
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(hreg.rect.left - 1.5f * s, hreg.rect.top + 1.5f * s,
                                                      hreg.rect.right + 1.5f * s, hreg.rect.bottom + 3.0f * s),
                                          10.0f * s, 10.0f * s),
                        m_brDynamic.Get());
                    m_rt->FillRoundedRectangle(trr, m_brTabActive.Get());
                }
                m_rt->DrawRoundedRectangle(trr, is_dragged ? m_brAccent.Get() : (tab->is_private ? m_brPrivate.Get() : m_brPillBorder.Get()), is_dragged ? 1.5f : 1.1f);
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xFFFFFFu, 0.12f));
                    m_rt->DrawLine({hreg.rect.left + 10.0f * s, hreg.rect.top + 0.8f},
                                   {hreg.rect.right - 10.0f * s, hreg.rect.top + 0.8f}, m_brDynamic.Get(), 1.0f);
                }
                const uint32_t tab_glow_rgb = tab->is_private ? 0xA855F7u : m_accentRgb;
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(tab_glow_rgb, 0.22f));
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(hreg.rect.left + 6.0f * s, hreg.rect.bottom - 5.5f * s,
                                        hreg.rect.right - 6.0f * s, hreg.rect.bottom - 0.5f * s),
                            2.5f * s, 2.5f * s),
                        m_brDynamic.Get());
                }
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(hreg.rect.left + 8.0f * s, hreg.rect.bottom - 2.3f * s,
                                    hreg.rect.right - 8.0f * s, hreg.rect.bottom),
                        1.15f * s, 1.15f * s),
                    tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
                if (state.is_dragging_tab && state.drag_tab_index == hreg.index) {
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(hreg.rect.left - 3.0f * s, hreg.rect.top + 3.0f * s,
                                        hreg.rect.left - 0.5f * s, hreg.rect.bottom - 3.0f * s),
                            1.2f * s, 1.2f * s),
                        m_brAccent.Get());
                }
            } else {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(hreg.rect, 9.0f * s, 9.0f * s);
                if (tab_hovered && m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0x233046u, std::clamp(0.55f + 0.45f * m_hoverAlpha, 0.45f, 1.0f)));
                    m_rt->FillRoundedRectangle(rr, m_brDynamic.Get());
                    m_brDynamic->SetColor(D2D1::ColorF(0x455B7Au, std::clamp(0.45f + 0.55f * m_hoverAlpha, 0.35f, 1.0f)));
                    m_rt->DrawRoundedRectangle(rr, m_brDynamic.Get(), 1.0f);
                } else {
                    m_rt->FillRoundedRectangle(rr, m_brTabHover.Get());
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x2B3A52u, 0.45f));
                        m_rt->DrawRoundedRectangle(rr, m_brDynamic.Get(), 1.0f);
                        const bool next_is_active = (hreg.index + 1 == active_idx);
                        const bool next_is_hovered = ((state.hover.kind == HitKind::Tab || state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                                                      state.hover.index == hreg.index + 1);
                        if (!next_is_active && !next_is_hovered && hreg.index + 1 < static_cast<int>(state.tabs->Tabs().size())) {
                            const float div_x = SnapHalfPx(hreg.rect.right + 1.5f * s);
                            m_brDynamic->SetColor(D2D1::ColorF(0x334155u, 0.65f));
                            m_rt->DrawLine({div_x, hreg.rect.top + 6.0f * s}, {div_x, hreg.rect.bottom - 6.0f * s}, m_brDynamic.Get(), 1.0f);
                        }
                    }
                }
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
                IDWriteTextFormat* tfmt = (active && m_tabActiveFormat) ? m_tabActiveFormat.Get() : m_textFormat.Get();
                const float tw = std::max<float>(4.0f, text_rc.right - text_rc.left);
                const float th = std::max<float>(4.0f, text_rc.bottom - text_rc.top);
                if (IDWriteTextLayout* tl = GetOrCreateTextLayout(label, tfmt, tw, th)) {
                    m_rt->DrawTextLayout({text_rc.left, text_rc.top}, tl, active ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    if (tw > 28.0f * s) {
                        DrawTabFadeMask(D2D1::RectF(text_rc.right - 14.0f * s, text_rc.top + 3.0f * s, text_rc.right, text_rc.bottom - 3.0f * s), active, tab_hovered);
                    }
                } else {
                    m_rt->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), tfmt,
                                    text_rc, active ? m_brText.Get() : m_brMuted.Get());
                }
                if (tab->auto_refresh_sec > 0) {
                    m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.left + 6.0f * s, hreg.rect.top + 6.0f * s}, 2.4f * s, 2.4f * s), m_brAccent.Get());
                }
            }
    };
    const HitRegion* dragged_tab_hreg = nullptr;

    // Pass 1: tabs + toolbar + prompt + find controls
    for (const auto& hreg : m_hits) {
        if (hreg.kind == HitKind::TabClose || hreg.kind == HitKind::TabMute ||
            hreg.kind == HitKind::SidebarCollapse) continue;
        if (state.vertical_tabs_enabled && (hreg.kind == HitKind::Tab || hreg.kind == HitKind::NewTab)) continue;
        if (hreg.kind == HitKind::UrlBar) continue;

        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::Tab && state.tabs && hreg.index >= 0 &&
            hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            if (state.is_dragging_tab && state.drag_tab_index == hreg.index) {
                dragged_tab_hreg = &hreg;
            } else {
                draw_h_tab(hreg);
            }
        } else if (hreg.kind == HitKind::NewTab) {
            if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabHover.Get());
            DrawGlyph(hreg.kind, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
        } else if (hreg.kind == HitKind::TabScrollLeft || hreg.kind == HitKind::TabScrollRight) {
            if (m_brFadeIdle) {
                const float fade_w = 18.0f * s;
                D2D1_RECT_F frc = (hreg.kind == HitKind::TabScrollLeft)
                    ? D2D1::RectF(hreg.rect.right, hreg.rect.top, hreg.rect.right + fade_w, hreg.rect.bottom)
                    : D2D1::RectF(hreg.rect.left - fade_w, hreg.rect.top, hreg.rect.left, hreg.rect.bottom);
                if (hreg.kind == HitKind::TabScrollLeft) {
                    m_brFadeIdle->SetStartPoint({frc.right, frc.top});
                    m_brFadeIdle->SetEndPoint({frc.left, frc.top});
                } else {
                    m_brFadeIdle->SetStartPoint({frc.left, frc.top});
                    m_brFadeIdle->SetEndPoint({frc.right, frc.top});
                }
                m_rt->FillRectangle(frc, m_brFadeIdle.Get());
            }
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brTabActive.Get() : m_brNav.Get());
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (m_badgeFormat) {
                const wchar_t* ch = (hreg.kind == HitKind::TabScrollLeft) ? L"\u2039" : L"\u203A";
                m_rt->DrawTextW(ch, 1, m_badgeFormat.Get(), hreg.rect, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::Minimize || hreg.kind == HitKind::Maximize || hreg.kind == HitKind::Close) {
            if (hovered) {
                m_rt->FillRectangle(hreg.rect, hreg.kind == HitKind::Close ? m_brDanger.Get() : m_brTabHover.Get());
            }
            DrawGlyph(hreg.kind, hreg.rect, m_brText.Get());
        } else if (hreg.kind == HitKind::Back || hreg.kind == HitKind::Forward || hreg.kind == HitKind::Reload ||
                   hreg.kind == HitKind::Home || hreg.kind == HitKind::Bookmark ||
                   hreg.kind == HitKind::SplitViewToggle ||
                   hreg.kind == HitKind::Downloads || hreg.kind == HitKind::Extensions ||
                   hreg.kind == HitKind::AppMenu) {
            const bool enabled = (hreg.kind == HitKind::Back) ? (active_tab && active_tab->can_go_back)
                               : (hreg.kind == HitKind::Forward) ? (active_tab && active_tab->can_go_forward)
                               : true;
            const bool pressed = (enabled && state.pressed_kind == hreg.kind && state.pressed_index == hreg.index);
            const bool flyout_open =
                (hreg.kind == HitKind::Bookmark && state.active_ext_popup_id == L"__flyout:bookmarks") ||
                (hreg.kind == HitKind::Downloads && state.active_ext_popup_id == L"__flyout:downloads") ||
                (hreg.kind == HitKind::Extensions && state.active_ext_popup_id == L"__flyout:extensions") ||
                (hreg.kind == HitKind::AppMenu && state.app_menu_open);
            const D2D1_ROUNDED_RECT bpill = D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s);
            if (pressed && m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(kThemeTokens.pressed_bg));
                m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                m_rt->DrawRoundedRectangle(bpill, m_brPillBorder.Get(), 1.0f);
            } else if ((hovered && enabled) || flyout_open) {
                m_rt->FillRoundedRectangle(bpill, m_brTabActive.Get());
                m_rt->DrawRoundedRectangle(bpill, flyout_open ? m_brAccent.Get() : m_brPillBorder.Get(), flyout_open ? 1.25f : 1.0f);
            } else if (hreg.kind == HitKind::SplitViewToggle && state.has_split_view && m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(m_accentRgb, 0.16f));
                m_rt->FillRoundedRectangle(bpill, m_brDynamic.Get());
                m_rt->DrawRoundedRectangle(bpill, m_brAccent.Get(), 1.0f);
            }
            bool flag = false;
            if (hreg.kind == HitKind::Bookmark) flag = state.active_bookmarked;
            else if (hreg.kind == HitKind::SplitViewToggle) flag = state.has_split_view;
            else if (hreg.kind == HitKind::Reload) flag = (active_tab && active_tab->is_loading);
            else if (hreg.kind == HitKind::Extensions) flag = (state.detected_extensions && !state.detected_extensions->empty());
            else if (hreg.kind == HitKind::AppMenu) flag = state.update_available;
            if (hreg.kind == HitKind::Downloads && state.tabs && state.tabs->LatestDownload()) {
                const auto* dl_top = state.tabs->LatestDownload();
                const bool dl_active = (dl_top->status == DownloadStatus::InProgress || dl_top->status == DownloadStatus::Paused);
                const bool dl_done = (dl_top->status == DownloadStatus::Completed);
                D2D1_RECT_F icon_rc = hreg.rect;
                if (dl_active) {
                    icon_rc.top -= 1.5f * s;
                    icon_rc.bottom -= 1.5f * s;
                }
                DrawGlyph(hreg.kind, icon_rc, dl_active ? m_brAccent.Get() : (enabled ? m_brText.Get() : m_brMuted.Get()), flag);
                if (dl_active) {
                    const float frac = ComputeDownloadProgressFraction(dl_top->bytes_received, dl_top->total_bytes, false);
                    const float bx1 = hreg.rect.left + 5.0f * s;
                    const float bx2 = hreg.rect.right - 5.0f * s;
                    const float by2 = hreg.rect.bottom - 2.5f * s;
                    const float by1 = by2 - 2.5f * s;
                    const float track_w = std::max<float>(4.0f * s, bx2 - bx1);
                    if (m_brDynamic) {
                        m_brDynamic->SetColor(D2D1::ColorF(0x0F172Au, 0.90f));
                        m_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx1, by1, bx2, by2), 1.25f * s, 1.25f * s), m_brDynamic.Get());
                    }
                    const float fill_w = std::max<float>(3.0f * s, track_w * frac);
                    m_rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(bx1, by1, std::min<float>(bx2, bx1 + fill_w), by2), 1.25f * s, 1.25f * s),
                        dl_top->status == DownloadStatus::Paused ? m_brWarn.Get() : m_brAccent.Get());
                } else if (dl_done) {
                    m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.right - 6.0f * s, hreg.rect.top + 6.0f * s}, 2.6f * s, 2.6f * s), m_brOk.Get());
                }
            } else {
                DrawGlyph(hreg.kind, hreg.rect, enabled ? m_brText.Get() : m_brMuted.Get(), flag);
            }

        } else if (hreg.kind == HitKind::BookmarkBarItem && state.bookmarks &&
                   hreg.index >= 0 && hreg.index < static_cast<int>(state.bookmarks->size())) {
            const auto& bm = (*state.bookmarks)[static_cast<size_t>(hreg.index)];
            if (hovered) {
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brTabActive.Get());
            }
            float bm_ico_off = 0.0f;
            if (state.bookmark_icons && hreg.index < static_cast<int>(state.bookmark_icons->size())) {
                if (ID2D1Bitmap* bm_bmp = GetOrUploadQuickLinkIcon((*state.bookmark_icons)[static_cast<size_t>(hreg.index)])) {
                    const float bsz = 14.0f * s;
                    const float bx_i = hreg.rect.left + 7.0f * s;
                    const float by_i = (hreg.rect.top + hreg.rect.bottom - bsz) * 0.5f;
                    m_rt->DrawBitmap(bm_bmp, D2D1::RectF(bx_i, by_i, bx_i + bsz, by_i + bsz), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    bm_ico_off = 18.0f * s;
                }
            }
            const std::wstring& lbl = bm.title.empty() ? bm.url : bm.title;
            if (m_textFormat) {
                const float bml = hreg.rect.left + 8.0f * s + bm_ico_off;
                const float bmw = std::max<float>(4.0f, (hreg.rect.right - 8.0f * s) - bml);
                const float bmh = std::max<float>(4.0f, hreg.rect.bottom - hreg.rect.top);
                if (IDWriteTextLayout* btl = GetOrCreateTextLayout(lbl, m_textFormat.Get(), bmw, bmh)) {
                    m_rt->DrawTextLayout({bml, hreg.rect.top}, btl, hovered ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_textFormat.Get(),
                                    D2D1::RectF(bml, hreg.rect.top, hreg.rect.right - 8.0f * s, hreg.rect.bottom),
                                    hovered ? m_brText.Get() : m_brMuted.Get());
                }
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
        } else if (hreg.kind == HitKind::ExtensionsOverflow) {
            const bool pressed = (state.pressed_kind == hreg.kind);
            if (hovered || pressed) {
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(pressed ? kThemeTokens.pressed_bg : kThemeTokens.hover_bg));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                }
            }
            if (m_badgeFormat) {
                m_rt->DrawTextW(L"\u00BB", 1, m_badgeFormat.Get(), hreg.rect, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::ZoomReset) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s),
                                             hovered ? m_brTabActive.Get() : m_brNav.Get());
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            const int pct = static_cast<int>(std::lround(state.active_zoom * 100.0));
            wchar_t zbuf[16];
            const int zlen = std::swprintf(zbuf, 16, L"%d%%", pct);
            if (m_badgeFormat && zlen > 0) {
                m_rt->DrawTextW(zbuf, static_cast<UINT32>(zlen), m_badgeFormat.Get(),
                                      hreg.rect, m_brAccent.Get());
            }
        } else if (hreg.kind == HitKind::ShieldToggle) {
            DrawShieldBadge(hreg.rect, state.shield_enabled, state.blocked_count, hovered, lay.shield_pill_compact);
            if (state.active_site_has_permissions && m_brOk) {
                m_rt->FillEllipse(D2D1::Ellipse({hreg.rect.left + 19.0f * s, hreg.rect.top + 7.5f * s}, 2.6f * s, 2.6f * s), m_brOk.Get());
            }
        } else if (hreg.kind == HitKind::TabGroupPill) {
            if (m_brDynamic) {
                m_brDynamic->SetColor(D2D1::ColorF(hreg.color_rgb ? hreg.color_rgb : 0x818CF8u));
                m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 6.0f * s, 6.0f * s), m_brDynamic.Get());
                if (m_badgeFormat) {
                    const std::wstring& glbl = hreg.group_label.empty() ? hreg.group_name : hreg.group_label;
                    m_rt->DrawTextW(glbl.c_str(), static_cast<UINT32>(glbl.size()),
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

    if (dragged_tab_hreg) {
        draw_h_tab(*dragged_tab_hreg);
    }

    // Pass 2: Tab close and cached speaker mute overlays (horizontal mode only)
    if (!state.vertical_tabs_enabled) for (const auto& hreg : m_hits) {
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);
        if (hreg.kind == HitKind::TabClose) {
            if (hovered) {
                const float cr = (hreg.rect.bottom - hreg.rect.top) * 0.5f;
                if (m_brDynamic) {
                    m_brDynamic->SetColor(D2D1::ColorF(0xE11D48u, 0.85f));
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDynamic.Get());
                } else {
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, cr, cr), m_brDanger.Get());
                }
            }
            DrawGlyph(HitKind::TabClose, hreg.rect, hovered ? m_brText.Get() : m_brMuted.Get());
        } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                   hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            const auto& tab = state.tabs->Tabs()[hreg.index];
            if (hovered) m_rt->FillRoundedRectangle(D2D1::RoundedRect(hreg.rect, 5.0f * s, 5.0f * s), m_brTabHover.Get());
            DrawGlyph(HitKind::TabMute, hreg.rect, m_brAccent.Get(), tab->is_muted);
        }
    }
    if (state.show_detach_cue && state.is_dragging_tab && m_brDynamic && m_badgeFormat) {
        const float cue_w = 152.0f * s;
        const float cue_h = 22.0f * s;
        const float cx = (state.drag_tab_x >= 0.0f) ? (state.drag_tab_x + 76.0f * s) : (wf * 0.5f);
        const float x1 = std::clamp(cx - cue_w * 0.5f, 8.0f * s, std::max<float>(8.0f * s, wf - cue_w - 8.0f * s));
        const float y1 = std::max<float>(tab_h + 6.0f * s, chrome_h - cue_h - 6.0f * s);
        const D2D1_ROUNDED_RECT crr = D2D1::RoundedRect(D2D1::RectF(x1, y1, x1 + cue_w, y1 + cue_h), 11.0f * s, 11.0f * s);
        m_brDynamic->SetColor(D2D1::ColorF(0x0F172Au, 0.94f));
        m_rt->FillRoundedRectangle(crr, m_brDynamic.Get());
        m_rt->DrawRoundedRectangle(crr, m_brAccent.Get(), 1.2f);
        m_rt->DrawTextW(L"Detach to new window", 20, m_badgeFormat.Get(), crr.rect, m_brAccent.Get());
    }
}

void ChromeRenderer::DrawLeftSidebar(const ChromeRenderState& state, const ChromeLayoutResult& lay, int left_w, int rail_top_y, int rail_h) {
    const float s = m_metrics.scale;
    if (left_w <= 0) return;
    const float lwf = static_cast<float>(left_w);
    const float lhf = static_cast<float>(rail_h);
    if (m_brDynamic) {
        m_brDynamic->SetColor(D2D1::ColorF(kThemeTokens.rail_bg));
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, lwf, lhf), m_brDynamic.Get());
    }
    m_rt->DrawLine({SnapHalfPx(lwf - 1.0f), 0.0f}, {SnapHalfPx(lwf - 1.0f), lhf}, m_brPillBorder.Get(), 1.0f);

    const bool compact_rail = state.sidebar_collapsed || (lwf < 140.0f * s);
    if (!compact_rail && m_badgeFormat) {
        m_rt->DrawTextW(L"TABS", 4, m_badgeFormat.Get(),
                        D2D1::RectF(12.0f * s, 10.0f * s, lwf - 40.0f * s, 34.0f * s), m_brMuted.Get());
    }
    if (!compact_rail) {
        const D2D1_ROUNDED_RECT fr = D2D1::RoundedRect(
            D2D1::RectF(8.0f * s, 42.0f * s, lwf - 8.0f * s, 68.0f * s), 8.0f * s, 8.0f * s);
        if (m_brDynamic) {
            m_brDynamic->SetColor(D2D1::ColorF(0x1E293Bu));
            m_rt->FillRoundedRectangle(fr, m_brDynamic.Get());
        }
        m_rt->DrawRoundedRectangle(fr, state.vert_filter_focused ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
        if (state.vert_tab_filter.empty() && !state.vert_filter_focused && m_subFormat) {
            m_rt->DrawTextW(L"Filter tabs...", 14, m_subFormat.Get(),
                            D2D1::RectF(16.0f * s, 42.0f * s, lwf - 14.0f * s, 68.0f * s), m_brMuted.Get());
        }
    }

    const int active_idx = state.tabs ? state.tabs->ActiveIndex() : -1;
    for (const auto& hreg : m_hits) {
        if (hreg.kind != HitKind::SidebarCollapse && hreg.kind != HitKind::Tab &&
            hreg.kind != HitKind::NewTab) continue;
        D2D1_RECT_F local = hreg.rect;
        local.top -= static_cast<float>(rail_top_y);
        local.bottom -= static_cast<float>(rail_top_y);
        const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);

        if (hreg.kind == HitKind::SidebarCollapse) {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(local, 7.0f * s, 7.0f * s);
            if (hovered) m_rt->FillRoundedRectangle(rr, m_brTabActive.Get());
            m_rt->DrawRoundedRectangle(rr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (m_badgeFormat) {
                const wchar_t* sym = state.sidebar_collapsed ? L"\u00BB" : L"\u00AB";
                m_rt->DrawTextW(sym, 1, m_badgeFormat.Get(), local, hovered ? m_brAccent.Get() : m_brMuted.Get());
            }
        } else if (hreg.kind == HitKind::NewTab) {
            const D2D1_ROUNDED_RECT nr = D2D1::RoundedRect(local, 8.0f * s, 8.0f * s);
            m_rt->FillRoundedRectangle(nr, hovered ? m_brTabActive.Get() : m_brNav.Get());
            m_rt->DrawRoundedRectangle(nr, hovered ? m_brAccent.Get() : m_brPillBorder.Get(), 1.0f);
            if (compact_rail) {
                DrawGlyph(HitKind::NewTab, local, hovered ? m_brAccent.Get() : m_brText.Get());
            } else if (m_badgeFormat) {
                m_rt->DrawTextW(L"+  New Tab", 10, m_badgeFormat.Get(), local, hovered ? m_brAccent.Get() : m_brText.Get());
            }
        } else if (hreg.kind == HitKind::Tab && state.tabs && hreg.index >= 0 &&
                   hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
            const auto& tab = state.tabs->Tabs()[hreg.index];
            const bool active = (hreg.index == active_idx);
            const bool tab_hov = hovered ||
                ((state.hover.kind == HitKind::TabClose || state.hover.kind == HitKind::TabMute) &&
                 state.hover.index == hreg.index);
            const D2D1_ROUNDED_RECT vr = D2D1::RoundedRect(local, 8.0f * s, 8.0f * s);
            if (active) {
                m_rt->FillRoundedRectangle(vr, m_brTabActive.Get());
                const bool v_drag = (state.is_dragging_tab && state.drag_tab_index == hreg.index);
                m_rt->DrawRoundedRectangle(vr, v_drag ? m_brAccent.Get() : (tab->is_private ? m_brPrivate.Get() : m_brPillBorder.Get()), v_drag ? 1.5f : 1.0f);
                m_rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(local.left, local.top + 6.0f * s, local.left + 3.0f * s, local.bottom - 6.0f * s), 1.5f * s, 1.5f * s),
                    tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
            } else if (tab_hov) {
                m_rt->FillRoundedRectangle(vr, m_brTabHover.Get());
                m_rt->DrawRoundedRectangle(vr, m_brPillBorder.Get(), 1.0f);
            }
            const float isz = 16.0f * s;
            const bool is_grid_tile = (local.right - local.left) < 76.0f * s;
            const float ix = (compact_rail || is_grid_tile) ? ((local.left + local.right - isz) * 0.5f) : (local.left + 10.0f * s);
            const float iy = (local.top + local.bottom - isz) * 0.5f;
            if (ID2D1Bitmap* bmp = GetOrUploadFavicon(tab->id, tab->favicon)) {
                m_rt->DrawBitmap(bmp, D2D1::RectF(ix, iy, ix + isz, iy + isz));
            } else if (m_badgeFormat) {
                wchar_t ch = tab->title.empty() ? L'N' : tab->title[0];
                m_rt->DrawTextW(&ch, 1, m_badgeFormat.Get(), D2D1::RectF(ix, iy, ix + isz, iy + isz),
                                tab->is_private ? m_brPrivate.Get() : m_brAccent.Get());
            }
            if (compact_rail && (tab->is_playing_audio || tab->is_muted)) {
                m_rt->FillEllipse(D2D1::Ellipse({local.right - 7.0f * s, local.bottom - 7.0f * s}, 3.2f * s, 3.2f * s),
                                  tab->is_muted ? m_brMuted.Get() : m_brAccent.Get());
            }
            if (!compact_rail && !is_grid_tile && m_textFormat) {
                const float right_pad = (tab->is_playing_audio || tab->is_muted) ? 48.0f * s : 26.0f * s;
                m_scratchLabel.clear();
                if (tab->is_private) m_scratchLabel.append(L"[P] ");
                m_scratchLabel.append(tab->title.empty() ? L"New Tab" : tab->title);
                const float vt_l = ix + isz + 8.0f * s;
                const float vt_r = local.right - right_pad;
                IDWriteTextFormat* vfmt = (active && m_tabActiveFormat) ? m_tabActiveFormat.Get() : m_textFormat.Get();
                if (IDWriteTextLayout* vtl = GetOrCreateTextLayout(m_scratchLabel, vfmt, std::max<float>(4.0f, vt_r - vt_l), std::max<float>(4.0f, local.bottom - local.top))) {
                    m_rt->DrawTextLayout({vt_l, local.top}, vtl, (active || tab_hov) ? m_brText.Get() : m_brMuted.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                } else {
                    m_rt->DrawTextW(m_scratchLabel.c_str(), static_cast<UINT32>(m_scratchLabel.size()), vfmt,
                                    D2D1::RectF(vt_l, local.top, vt_r, local.bottom),
                                    (active || tab_hov) ? m_brText.Get() : m_brMuted.Get());
                }
                if (tab->auto_refresh_sec > 0) {
                    m_rt->FillEllipse(D2D1::Ellipse({local.left + 6.0f * s, local.top + 6.0f * s}, 2.4f * s, 2.4f * s), m_brAccent.Get());
                }
            }
        }
    }
    if (!compact_rail) {
        for (const auto& hreg : m_hits) {
            if (hreg.kind != HitKind::TabClose && hreg.kind != HitKind::TabMute) continue;
            D2D1_RECT_F local = hreg.rect;
            local.top -= static_cast<float>(rail_top_y);
            local.bottom -= static_cast<float>(rail_top_y);
            const bool hovered = (hreg.kind == state.hover.kind && hreg.index == state.hover.index);
            if (hreg.kind == HitKind::TabClose) {
                if (hovered) {
                    const float cr = (local.bottom - local.top) * 0.5f;
                    m_rt->FillRoundedRectangle(D2D1::RoundedRect(local, cr, cr), m_brDanger.Get());
                }
                DrawGlyph(HitKind::TabClose, local, hovered ? m_brText.Get() : m_brMuted.Get());
            } else if (hreg.kind == HitKind::TabMute && state.tabs && hreg.index >= 0 &&
                       hreg.index < static_cast<int>(state.tabs->Tabs().size())) {
                const auto& tab = state.tabs->Tabs()[hreg.index];
                DrawGlyph(HitKind::TabMute, local, m_brAccent.Get(), tab->is_muted);
            }
        }
    }
}

} // namespace browsebai
