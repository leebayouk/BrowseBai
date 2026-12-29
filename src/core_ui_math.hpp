#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace browsebai {

inline constexpr int kMaxStartQuickLinks = 16;

struct UiRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float Width() const { return right > left ? (right - left) : 0.0f; }
    float Height() const { return bottom > top ? (bottom - top) : 0.0f; }
};

struct StartBottomDockLayout {
    UiRectF recent_btn{};
    bool show_dock = false;
};

struct StartPageGridLayout {
    int cols = 4;
    float max_cw = 660.0f;
    float cx_mid = 0.0f;
    float left_x = 0.0f;
    float base_y = 0.0f;
    float sb_w = 540.0f;
    float sb_x = 0.0f;
    float sb_y = 0.0f;
    float sb_h = 44.0f;
    float grid_y = 0.0f;
    float gap = 10.0f;
    float card_w = 150.0f;
    float card_h = 42.0f;
    float grid_bottom_y = 0.0f;
};

std::string FormatShieldPillLabel(bool enabled, int blocked_count, bool compact = false);
StartBottomDockLayout ComputeStartBottomDockLayout(float start_w, float start_h,
                                                   float grid_bottom_y, float scale);
StartPageGridLayout ComputeStartPageGridLayout(float vp_w, float area_h, int ql_count,
                                               bool show_add, float scale, int requested_cols);

struct LoadingBarDirtyRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    bool Empty() const { return right <= left || bottom <= top; }
};

LoadingBarDirtyRect ComputeLoadingBarDirtyRect(int client_w, int nav_bar_y, int nav_bar_h, float scale);

struct AppMenuQuickTileMetrics {
    float menu_w = 284.0f;
    float tile_w = 63.25f;
    float tile_h = 46.0f;
    float icon_top_off = 5.0f;
    float icon_bot_off = 23.0f;
    float label_top_off = 24.0f;
    float label_bot_off = 42.0f;
};

AppMenuQuickTileMetrics ComputeAppMenuQuickTileMetrics(float scale);
UiRectF ComputeStartSearchEditRect(float start_vp_left, float start_vp_top,
                                   const StartPageGridLayout& sg, float scale, int edit_text_h);

struct ModalRectPx {
    int left = 0;
    int top = 0;
    int width = 760;
    int height = 560;
};

ModalRectPx ComputeLinkPreviewModalRect(int owner_l, int owner_t, int owner_r, int owner_b,
                                        int work_l, int work_t, int work_r, int work_b,
                                        float scale);
std::string FormatFindMatchCounter(int active_match_1based, int match_count, bool has_query);
ModalRectPx ComputeFindBarRect(int owner_client_w, int top_chrome_h,
                               int owner_screen_x, int owner_screen_y,
                               int work_l, int work_t, int work_r, int work_b,
                               float scale);
ModalRectPx ClampPopupRectToWorkArea(int desired_left, int desired_top, int width, int height,
                                     int work_l, int work_t, int work_r, int work_b,
                                     int margin = 8) noexcept;
int ClassifyRamBadgeLevel(uint64_t ram_mb) noexcept;

struct SnowParticle {
    float x = 0.0f;
    float y = 0.0f;
    float radius_px = 2.0f;
    float fall_speed = 0.08f;
    float drift_amp = 0.015f;
    float drift_freq = 1.0f;
    float phase = 0.0f;
    float alpha = 0.6f;
    uint8_t layer = 1;
};

inline constexpr size_t kStartSnowParticleCount = 52;
void InitSnowParticles(std::vector<SnowParticle>& out, size_t count = kStartSnowParticleCount);
void StepSnowParticles(std::vector<SnowParticle>& particles, float dt_sec, float elapsed_sec) noexcept;
enum class StartBgEffectKind : uint8_t {
    Snow = 0,
    Sakura,
    Aurora,
    Fireflies,
    Bokeh,
    Starfield,
    EmeraldMotes,
    Embers,
    OledDust,
};
void StepStartAmbientParticles(std::vector<SnowParticle>& particles, StartBgEffectKind kind,
                               float dt_sec, float elapsed_sec) noexcept;

} // namespace browsebai
