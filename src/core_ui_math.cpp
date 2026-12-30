#include "core_logic.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace browsebai {

namespace {

inline char FoldLowerAsciiUi(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool ContainsLowerNeedle(std::string_view haystack, std::string_view lower_needle) noexcept {
    if (lower_needle.empty()) return true;
    if (haystack.size() < lower_needle.size()) return false;
    const size_t limit = haystack.size() - lower_needle.size();
    const char first = lower_needle[0];
    for (size_t i = 0; i <= limit; ++i) {
        if (FoldLowerAsciiUi(haystack[i]) != first) continue;
        size_t j = 1;
        while (j < lower_needle.size() && FoldLowerAsciiUi(haystack[i + j]) == lower_needle[j]) {
            ++j;
        }
        if (j == lower_needle.size()) return true;
    }
    return false;
}

inline wchar_t FoldLowerAsciiW(wchar_t c) noexcept {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

bool ContainsCaseInsensitiveW(std::wstring_view haystack, std::wstring_view needle) noexcept {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    const size_t limit = haystack.size() - needle.size();
    const wchar_t first = FoldLowerAsciiW(needle[0]);
    for (size_t i = 0; i <= limit; ++i) {
        if (FoldLowerAsciiW(haystack[i]) != first) continue;
        size_t j = 1;
        while (j < needle.size() && FoldLowerAsciiW(haystack[i + j]) == FoldLowerAsciiW(needle[j])) {
            ++j;
        }
        if (j == needle.size()) return true;
    }
    return false;
}

} // namespace

bool MatchesTabFilterW(std::wstring_view title, std::wstring_view url, std::wstring_view query) {
    size_t s = 0;
    size_t e = query.size();
    while (s < e && (query[s] == L' ' || query[s] == L'\t' || query[s] == L'\r' || query[s] == L'\n')) ++s;
    while (e > s && (query[e - 1] == L' ' || query[e - 1] == L'\t' || query[e - 1] == L'\r' || query[e - 1] == L'\n')) --e;
    const std::wstring_view trimmed = query.substr(s, e - s);
    if (trimmed.empty()) return true;
    return ContainsCaseInsensitiveW(title, trimmed) || ContainsCaseInsensitiveW(url, trimmed);
}

std::string FormatBytes(int64_t bytes) {
    if (bytes <= 0) return "0 B";
    static constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    char buf[32]{};
    if (unit == 0) std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    else std::snprintf(buf, sizeof(buf), "%.1f %s", val, kUnits[unit]);
    return buf;
}


double ClampZoomFactor(double factor) {
    if (!std::isfinite(factor)) return 1.0;
    return std::clamp(factor, 0.25, 3.0);
}


int ComputeProgressPercent(int64_t received, int64_t total) {
    if (received <= 0 || total <= 0) return 0;
    if (received >= total) return 100;
    return static_cast<int>((received * 100LL) / total);
}


float LerpTabX(float current, float target, float alpha) {
    const float diff = target - current;
    if (std::abs(diff) < 0.5f) return target;
    return current + diff * std::clamp(alpha, 0.05f, 1.0f);
}



AccentPalette GetAccentPalette(std::string_view accent_id) {
    const std::string id = ToLowerAscii(Trim(accent_id));
    if (id == "indigo")  return {"indigo",  "Indigo",  0x818CF8u, "#818cf8", "#a5b4fc"};
    if (id == "emerald") return {"emerald", "Emerald", 0x34D399u, "#34d399", "#6ee7b7"};
    if (id == "amber")   return {"amber",   "Amber",   0xFBBF24u, "#fbbf24", "#fde68a"};
    if (id == "rose")    return {"rose",    "Rose",    0xFB7185u, "#fb7185", "#fda4af"};
    if (id == "neon")    return {"neon",    "Neon",    0x22D3EEu, "#22d3ee", "#c084fc"};
    if (id == "frost")   return {"frost",   "Frost",   0x7DD3FCu, "#7dd3fc", "#bae6fd"};
    if (id == "violet")  return {"violet",  "Violet",  0xA855F7u, "#a855f7", "#c084fc"};
    return {"cyan", "Cyan", 0x38BDF8u, "#38bdf8", "#7dd3fc"};
}


std::string NormalizeAccentId(std::string_view accent_id) {
    return std::string(GetAccentPalette(accent_id).id);
}



ScaledDimensions ComputeScaledIconSize(uint32_t w, uint32_t h, uint32_t max_dim) {
    if (w == 0 || h == 0 || max_dim == 0) return {0, 0};
    if (w <= max_dim && h <= max_dim) return {w, h};
    if (w >= h) {
        const uint32_t nh = std::max<uint32_t>(1u, static_cast<uint32_t>((static_cast<uint64_t>(h) * max_dim) / w));
        return {max_dim, nh};
    }
    const uint32_t nw = std::max<uint32_t>(1u, static_cast<uint32_t>((static_cast<uint64_t>(w) * max_dim) / h));
    return {nw, max_dim};
}


bool ShouldThrottleEvent(uint64_t now_ms, uint64_t last_ms, uint64_t min_interval_ms) {
    if (last_ms == 0 || now_ms < last_ms) return false;
    return (now_ms - last_ms) < min_interval_ms;
}



float ClampSplitRatio(float ratio) {
    if (!std::isfinite(ratio)) return 0.5f;
    return std::clamp(ratio, 0.25f, 0.75f);
}



bool StepNavProgress(NavProgressState& st, bool is_loading, float dt_sec) {
    const float dt = std::clamp(dt_sec, 0.001f, 0.05f);
    if (is_loading) {
        if (st.progress < 0.08f) st.progress = 0.08f;
        // Asymptotic ease-out toward 88% while loading
        const float ease = 1.0f - std::exp(-dt * 3.4f);
        st.progress += (0.88f - st.progress) * ease;
        st.alpha = std::min(1.0f, st.alpha + dt * 12.0f);
        st.shimmer += dt * 1.45f;
        if (st.shimmer > 1.0f) st.shimmer -= 1.0f;
        return true;
    }

    if (st.progress <= 0.0f && st.alpha <= 0.0f) {
        st.progress = 0.0f;
        st.alpha = 0.0f;
        st.shimmer = 0.0f;
        return false;
    }

    if (st.progress < 1.0f) {
        st.progress = std::min(1.0f, st.progress + dt * 6.4f);
        st.alpha = 1.0f;
        return true;
    }

    st.alpha = std::max(0.0f, st.alpha - dt * 5.6f);
    if (st.alpha <= 0.005f) {
        st.progress = 0.0f;
        st.alpha = 0.0f;
        st.shimmer = 0.0f;
        return false;
    }
    return true;
}

bool ShouldInvalidateLoadingBar(bool had_bar, bool bar_anim, bool active_loading) noexcept {
    return had_bar || bar_anim || active_loading;
}


float ComputeExpSmoothAlpha(float dt_sec, float rate) {
    const float dt = std::clamp(dt_sec, 0.001f, 0.05f);
    return std::clamp(1.0f - std::exp(-dt * rate), 0.001f, 1.0f);
}



int ComputeNextMruTabId(const std::vector<int>& mru_ids, int active_id, bool reverse) {
    if (mru_ids.size() <= 1) return active_id;
    size_t idx = 0;
    bool found = false;
    for (size_t i = 0; i < mru_ids.size(); ++i) {
        if (mru_ids[i] == active_id) {
            idx = i;
            found = true;
            break;
        }
    }
    if (!found) return mru_ids.front();
    const size_t n = mru_ids.size();
    const size_t next = reverse ? ((idx + n - 1) % n) : ((idx + 1) % n);
    return mru_ids[next];
}



std::string_view GetTimeOfDayGreeting(int hour_24) {
    if (hour_24 >= 5 && hour_24 < 12) return "Good morning, let's explore";
    if (hour_24 >= 12 && hour_24 < 18) return "Good afternoon, let's explore";
    return "Good evening, let's explore";
}


bool ShouldThrottleSnapshotPush(uint64_t now_ms, uint64_t last_push_ms, bool force) {
    if (force || last_push_ms == 0 || now_ms < last_push_ms) return false;
    return (now_ms - last_push_ms) < 120ULL;
}



std::string FormatStartDatePill(int day_of_week, int month, int day, int hour_24, int minute) {
    static constexpr const char* kDays[7] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };
    static constexpr const char* kMonths[12] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    const int d_idx = (day_of_week >= 0 && day_of_week < 7) ? day_of_week : 0;
    const int m_idx = (month >= 1 && month <= 12) ? (month - 1) : 0;
    const int h_clamped = std::clamp(hour_24, 0, 23);
    const int min_clamped = std::clamp(minute, 0, 59);
    const bool pm = (h_clamped >= 12);
    int h12 = h_clamped % 12;
    if (h12 == 0) h12 = 12;

    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "%s, %s %d \xC2\xB7 %d:%02d %s",
                  kDays[d_idx], kMonths[m_idx], std::clamp(day, 1, 31),
                  h12, min_clamped, pm ? "PM" : "AM");
    return std::string(buf);
}



std::string NormalizeMemoryMode(std::string_view raw_mode) {
    const std::string m = ToLowerAscii(Trim(raw_mode));
    if (m == "ultralight" || m == "ultra-light" || m == "ultra") return "ultralight";
    return "balanced";
}


bool ShouldEvictHiddenFlyout(uint64_t now_ms, uint64_t hidden_at_ms, bool is_ultralight) {
    if (hidden_at_ms == 0 || now_ms < hidden_at_ms) return false;
    const uint64_t threshold_ms = is_ultralight ? 30000ULL : 90000ULL;
    return (now_ms - hidden_at_ms) >= threshold_ms;
}


bool ShouldRecycleClosedTabController(bool is_private, bool has_pooled, bool is_ultralight) {
    if (is_private || has_pooled || is_ultralight) return false;
    return true;
}



std::string ClassifyAutocompleteKind(bool is_bookmark, std::string_view url) {
    if (is_bookmark) return "bookmark";
    const std::string ul = ToLowerAscii(Trim(url));
    if (ul.starts_with("http://") || ul.starts_with("https://") ||
        ul.starts_with("browsebai://") || ul.starts_with("file://")) {
        return "url";
    }
    return "search";
}


TabHoverStatusInfo DescribeTabHoverStatus(bool is_active, bool is_discarded, bool is_suspended,
                                          bool is_pinned, bool is_private, bool is_playing_audio,
                                          bool is_muted, uint32_t accent_rgb, bool is_low_mem) {
    if (is_discarded) return {"Discarded (0 MB RAM)", 0x94A3B8u};
    if (is_suspended) return {"Sleeping (Low RAM)", 0xF59E0Bu};
    if (is_muted) return {"Audio Muted", 0xF43F5Eu};
    if (is_playing_audio) return {"Playing Audio", 0x10B981u};
    if (is_private) return {"InPrivate Tab", 0xA855F7u};
    if (is_pinned) return {is_low_mem ? "Pinned (Low Mem)" : "Pinned Tab", accent_rgb};
    if (is_active) return {"Active Tab", accent_rgb};
    if (is_low_mem) return {"Low Mem", 0x38BDF8u};
    return {"Background Tab", 0x94A3B8u};
}



std::string NormalizeStartBgPreset(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "slate" || id == "indigo" || id == "emerald" || id == "crimson" ||
        id == "obsidian" || id == "winter" || id == "aurora" || id == "sakura" || id == "forest") {
        return id;
    }
    return "winter";
}


StartBgPreset GetStartBgPreset(std::string_view id) {
    const std::string norm = NormalizeStartBgPreset(id);
    if (norm == "slate") return {"slate", "Frosted Slate", 0x111826u, 0x000000u, 0.16f};
    if (norm == "indigo") return {"indigo", "Midnight Indigo", 0x0F132Au, 0x6366F1u, 0.22f};
    if (norm == "emerald") return {"emerald", "Aurora Emerald", 0x0B1B1Au, 0x10B981u, 0.20f};
    if (norm == "crimson") return {"crimson", "Crimson Dusk", 0x1D1119u, 0xF43F5Eu, 0.19f};
    if (norm == "obsidian") return {"obsidian", "Obsidian OLED", 0x06080Du, 0x000000u, 0.10f};
    if (norm == "aurora") return {"aurora", "Northern Aurora", 0x091821u, 0x2DD4BFu, 0.24f};
    if (norm == "sakura") return {"sakura", "Midnight Sakura", 0x1A101Eu, 0xF472B6u, 0.21f};
    if (norm == "forest") return {"forest", "Nordic Pine", 0x0A1713u, 0x34D399u, 0.20f};
    return {"winter", "Winter Snow", 0x0B1526u, 0x7DD3FCu, 0.24f};
}

std::string NormalizeSnowIntensity(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "off" || id == "gentle" || id == "heavy") return id;
    return "normal";
}

size_t ResolveSnowParticleCount(std::string_view intensity) noexcept {
    if (intensity == "off") return 0;
    if (intensity == "gentle") return 28;
    if (intensity == "heavy") return 84;
    return kStartSnowParticleCount;
}

std::string NormalizeStartCardStyle(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "solid" || id == "outline") return id;
    return "glass";
}

std::string NormalizeChromeCornerStyle(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "sharp" || id == "pill") return id;
    return "rounded";
}

float ResolveChromeCornerRadius(std::string_view corner_style, float base_px, float height_px, float scale) noexcept {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const float max_r = std::max<float>(0.0f, height_px * 0.5f);
    if (corner_style == "sharp") {
        return std::min<float>(max_r, std::min<float>(base_px, 3.0f) * s);
    }
    if (corner_style == "pill") {
        return max_r;
    }
    return std::min<float>(max_r, base_px * s);
}

std::string NormalizeStartHeaderStyle(std::string_view raw_id) {
    const std::string id = ToLowerAscii(Trim(raw_id));
    if (id == "greeting" || id == "hidden") return id;
    return "logo";
}

bool IsStartBgSnowEnabled(std::string_view preset_id) noexcept {
    if (preset_id.size() < 6) return false;
    size_t s = 0, e = preset_id.size();
    while (s < e && (preset_id[s] == ' ' || preset_id[s] == '\t')) ++s;
    while (e > s && (preset_id[e - 1] == ' ' || preset_id[e - 1] == '\t')) --e;
    if (e - s != 6) return false;
    static constexpr char kWinter[7] = "winter";
    for (size_t i = 0; i < 6; ++i) {
        char c = preset_id[s + i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c != kWinter[i]) return false;
    }
    return true;
}

bool ShouldAnimateStartSnow(bool is_winter_preset, bool show_native_start,
                            bool is_minimized, bool is_fullscreen) noexcept {
    return is_winter_preset && show_native_start && !is_minimized && !is_fullscreen;
}

StartBgEffectKind ResolveStartBgEffect(std::string_view preset_id) noexcept {
    auto eq_ci = [&](std::string_view target) noexcept {
        size_t s = 0, e = preset_id.size();
        while (s < e && (preset_id[s] == ' ' || preset_id[s] == '\t')) ++s;
        while (e > s && (preset_id[e - 1] == ' ' || preset_id[e - 1] == '\t')) --e;
        if (e - s != target.size()) return false;
        for (size_t i = 0; i < target.size(); ++i) {
            char c = preset_id[s + i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            if (c != target[i]) return false;
        }
        return true;
    };
    if (eq_ci("sakura"))   return StartBgEffectKind::Sakura;
    if (eq_ci("aurora"))   return StartBgEffectKind::Aurora;
    if (eq_ci("forest"))   return StartBgEffectKind::Fireflies;
    if (eq_ci("slate"))    return StartBgEffectKind::Bokeh;
    if (eq_ci("indigo"))   return StartBgEffectKind::Starfield;
    if (eq_ci("emerald"))  return StartBgEffectKind::EmeraldMotes;
    if (eq_ci("crimson"))  return StartBgEffectKind::Embers;
    if (eq_ci("obsidian")) return StartBgEffectKind::OledDust;
    return StartBgEffectKind::Snow;
}

bool ShouldAnimateStartBgEffect(bool show_native_start, bool is_minimized, bool is_fullscreen,
                                bool is_window_active, bool effect_enabled) noexcept {
    return show_native_start && !is_minimized && !is_fullscreen && is_window_active && effect_enabled;
}

bool ShouldShowDownloadDoneBadge(uint64_t completed_at_ms, uint64_t now_ms, uint64_t duration_ms) noexcept {
    if (completed_at_ms == 0 || duration_ms == 0 || now_ms < completed_at_ms) return false;
    return (now_ms - completed_at_ms) < duration_ms;
}

float ComputeDownloadDoneFadeAlpha(uint64_t completed_at_ms, uint64_t now_ms, uint64_t duration_ms) noexcept {
    if (!ShouldShowDownloadDoneBadge(completed_at_ms, now_ms, duration_ms)) return 0.0f;
    const uint64_t elapsed = now_ms - completed_at_ms;
    const uint64_t hold_ms = (duration_ms * 4ULL) / 5ULL;
    if (elapsed <= hold_ms) return 1.0f;
    const uint64_t fade_span = std::max<uint64_t>(1ULL, duration_ms - hold_ms);
    const float t = static_cast<float>(elapsed - hold_ms) / static_cast<float>(fade_span);
    return std::clamp(1.0f - t, 0.0f, 1.0f);
}

bool ShouldAutoHideDownloadFlyout(bool is_auto_peek, bool pointer_inside_popup) noexcept {
    return is_auto_peek && !pointer_inside_popup;
}

ModalRectPx ClampPopupRectToWorkArea(int desired_left, int desired_top, int width, int height,
                                     int work_l, int work_t, int work_r, int work_b,
                                     int margin) noexcept {
    const int w = std::max(1, width);
    const int h = std::max(1, height);
    const int m = std::max(0, margin);
    int left = desired_left;
    int top = desired_top;
    if (left + w > work_r - m) left = work_r - w - m;
    if (left < work_l + m) left = work_l + m;
    if (top + h > work_b - m) top = work_b - h - m;
    if (top < work_t + m) top = work_t + m;
    return {left, top, w, h};
}

int ClassifyRamBadgeLevel(uint64_t ram_mb) noexcept {
    if (ram_mb >= 1000ULL) return 2;
    if (ram_mb >= 500ULL) return 1;
    return 0;
}

float ComputeHoverCardStatusPillWidth(float card_w, float pad_x, float scale, size_t label_len, bool has_protected_badge) noexcept {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const float reserved_right = has_protected_badge ? (74.0f * s) : 0.0f;
    const float max_w = std::max<float>(40.0f * s, card_w - pad_x * 2.0f - reserved_right);
    const float min_w = std::min<float>(60.0f * s, max_w);
    const float ideal_w = static_cast<float>(label_len) * 6.8f * s + 22.0f * s;
    return std::clamp(ideal_w, min_w, max_w);
}


bool MatchesTabFilter(std::string_view title, std::string_view url, std::string_view query) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty()) return true;
    return ContainsLowerNeedle(title, q) || ContainsLowerNeedle(url, q);
}


CoverCropRect ComputeCoverCropRect(float img_w, float img_h, float dest_w, float dest_h) {
    if (img_w <= 0.0f || img_h <= 0.0f || dest_w <= 0.0f || dest_h <= 0.0f) {
        return {0.0f, 0.0f, std::max<float>(1.0f, img_w), std::max<float>(1.0f, img_h)};
    }
    const float img_aspect = img_w / img_h;
    const float dst_aspect = dest_w / dest_h;
    if (img_aspect > dst_aspect) {
        const float crop_w = img_h * dst_aspect;
        return {(img_w - crop_w) * 0.5f, 0.0f, crop_w, img_h};
    }
    const float crop_h = img_w / dst_aspect;
    return {0.0f, (img_h - crop_h) * 0.5f, img_w, crop_h};
}


float StepSidebarAnimWidth(float current_w, float target_w, float dt_sec, bool& moving_out) {
    const float diff = target_w - current_w;
    if (std::abs(diff) <= 0.25f) {
        moving_out = false;
        return target_w;
    }
    const float alpha = ComputeExpSmoothAlpha(dt_sec, 26.0f);
    const float next_w = current_w + diff * alpha;
    if (std::abs(target_w - next_w) <= 0.25f) {
        moving_out = false;
        return target_w;
    }
    moving_out = true;
    return next_w;
}



double ClampDefaultZoom(double factor) {
    return std::clamp(std::round(factor * 100.0) / 100.0, 0.50, 2.00);
}


double ResolveZoomForHost(const std::string& host, double default_zoom,
                          const std::unordered_map<std::string, double>& zoom_by_host) {
    const double def_z = ClampDefaultZoom(default_zoom);
    if (!host.empty()) {
        auto it = zoom_by_host.find(host);
        if (it != zoom_by_host.end()) {
            return ClampZoomFactor(it->second);
        }
    }
    return def_z;
}


std::string FormatDownloadSpeed(double bytes_per_sec) {
    if (!std::isfinite(bytes_per_sec) || bytes_per_sec < 1.0) return {};
    char buf[48]{};
    if (bytes_per_sec >= 1024.0 * 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.1f MB/s", bytes_per_sec / (1024.0 * 1024.0));
    } else if (bytes_per_sec >= 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.0f KB/s", bytes_per_sec / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f B/s", bytes_per_sec);
    }
    return buf;
}


std::string FormatEtaSeconds(int64_t seconds) {
    if (seconds <= 0) return {};
    if (seconds < 60) {
        return std::to_string(seconds) + "s left";
    }
    const int64_t mins = seconds / 60;
    const int64_t secs = seconds % 60;
    if (mins < 60) {
        return std::to_string(mins) + "m " + std::to_string(secs) + "s left";
    }
    const int64_t hrs = mins / 60;
    const int64_t rem_m = mins % 60;
    return std::to_string(hrs) + "h " + std::to_string(rem_m) + "m left";
}


int64_t ComputeDownloadEtaSeconds(int64_t bytes_received, int64_t total_bytes, double bytes_per_sec) {
    if (total_bytes <= 0 || bytes_received >= total_bytes || !std::isfinite(bytes_per_sec) || bytes_per_sec < 1.0) return -1;
    const double rem = static_cast<double>(total_bytes - bytes_received);
    const int64_t eta = static_cast<int64_t>(std::ceil(rem / bytes_per_sec));
    return std::clamp<int64_t>(eta, 1, 86400 * 7);
}



int ComputeActiveIndexAfterClose(int active_index, int closed_index, int new_count) {
    if (new_count <= 0) return -1;
    if (closed_index < active_index) {
        return std::clamp(active_index - 1, 0, new_count - 1);
    }
    return std::clamp(active_index, 0, new_count - 1);
}


float ComputeSplitRatioFromPointer(float pointer_x, float viewport_left, float viewport_width) {
    const float w = std::max<float>(1.0f, viewport_width);
    return ClampSplitRatio((pointer_x - viewport_left) / w);
}


bool ShouldShowZoomPill(double active_zoom, double baseline_zoom) {
    return std::abs(active_zoom - baseline_zoom) > 0.01;
}



bool ShouldPersistZoomEvent(bool is_navigating, bool is_loading, bool is_internal,
                            uint64_t now_ms, uint64_t suppress_until_ms) {
    if (is_navigating || is_loading || is_internal) return false;
    if (suppress_until_ms > 0 && now_ms < suppress_until_ms) return false;
    return true;
}



float ComputeTabStripScrollStep(float current_scroll, float delta, float max_scroll) {
    if (max_scroll <= 0.0f) return 0.0f;
    return std::clamp(current_scroll + delta, 0.0f, max_scroll);
}


size_t SelectLruEvictionIndex(const std::vector<uint64_t>& last_used_stamps) {
    if (last_used_stamps.empty()) return 0;
    size_t best_idx = 0;
    uint64_t best_stamp = last_used_stamps[0];
    for (size_t i = 1; i < last_used_stamps.size(); ++i) {
        if (last_used_stamps[i] < best_stamp) {
            best_stamp = last_used_stamps[i];
            best_idx = i;
        }
    }
    return best_idx;
}



float ComputeDownloadProgressFraction(int64_t bytes_received, int64_t total_bytes, bool completed) {
    if (completed) return 1.0f;
    if (total_bytes > 0) {
        return std::clamp(static_cast<float>(bytes_received) / static_cast<float>(total_bytes), 0.0f, 1.0f);
    }
    return bytes_received > 0 ? 0.30f : 0.18f;
}



bool ShouldSuppressPopupReopen(uint64_t now_ms, uint64_t last_closed_ms, uint64_t window_ms) {
    return last_closed_ms > 0 && now_ms >= last_closed_ms && (now_ms - last_closed_ms) <= window_ms;
}



int ClampReorderIndex(size_t count, int target_idx) {
    if (count == 0) return -1;
    return std::clamp(target_idx, 0, static_cast<int>(count) - 1);
}


int ClampTabDragTargetIndex(int drag_index, int target_index, int tab_count, int pinned_count, bool dragged_is_pinned) {
    if (tab_count <= 1 || drag_index < 0 || drag_index >= tab_count || target_index < 0) return -1;
    const int clamped_pinned = std::clamp(pinned_count, 0, tab_count);
    const int min_idx = dragged_is_pinned ? 0 : clamped_pinned;
    const int max_idx = dragged_is_pinned ? std::max<int>(0, clamped_pinned - 1) : (tab_count - 1);
    if (min_idx > max_idx) return drag_index;
    return std::clamp(target_index, min_idx, max_idx);
}


float ComputeDraggedTabX(float pointer_x, float grab_offset_x, float min_x, float max_x) {
    if (max_x <= min_x) return min_x;
    return std::clamp(pointer_x - grab_offset_x, min_x, max_x);
}


float StepSmoothPercent(float current, float target, float dt_sec, float rate) {
    const float clamped_target = std::clamp(target, 0.0f, 100.0f);
    const float clamped_cur = std::clamp(current, 0.0f, 100.0f);
    if (std::abs(clamped_target - clamped_cur) <= 0.15f) return clamped_target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = clamped_cur + (clamped_target - clamped_cur) * alpha;
    return (std::abs(clamped_target - next) <= 0.15f) ? clamped_target : std::clamp(next, 0.0f, 100.0f);
}


bool ShouldSkipHoverHitTest(double now_sec, double last_sec, double min_interval_sec) {
    return last_sec > 0.0 && now_sec >= last_sec && (now_sec - last_sec) < min_interval_sec;
}



float ComputeDraggedTabY(float pointer_y, float grab_offset_y, float min_y, float max_y) {
    if (max_y <= min_y) return min_y;
    return std::clamp(pointer_y - grab_offset_y, min_y, max_y);
}


int ComputeActiveIndexAfterCloseWithParent(int active_index, int closed_index, int parent_index_after_erase, int new_count) {
    if (new_count <= 0) return -1;
    if (active_index == closed_index && parent_index_after_erase >= 0 && parent_index_after_erase < new_count) {
        return parent_index_after_erase;
    }
    return ComputeActiveIndexAfterClose(active_index, closed_index, new_count);
}


std::string FormatCollapsedGroupLabel(std::string_view group_name, int hidden_count) {
    std::string out(group_name);
    if (hidden_count > 0) {
        out.push_back(' ');
        out.append(std::to_string(hidden_count));
    }
    return out;
}


int ScoreQuickSwitcherMatch(std::string_view query, std::string_view title, std::string_view subtitle) {
    const std::string q = ToLowerAscii(Trim(query));
    if (q.empty()) return 10;
    const std::string t = ToLowerAscii(title);
    const std::string sub = ToLowerAscii(subtitle);
    if (t == q) return 1000;
    if (t.starts_with(q)) return 800;
    if (sub.starts_with(q)) return 650;
    if (t.find(q) != std::string::npos) return 500;
    if (sub.find(q) != std::string::npos) return 350;
    size_t qi = 0;
    for (size_t i = 0; i < t.size() && qi < q.size(); ++i) {
        if (t[i] == q[qi]) ++qi;
    }
    if (qi == q.size()) return 200;
    qi = 0;
    for (size_t i = 0; i < sub.size() && qi < q.size(); ++i) {
        if (sub[i] == q[qi]) ++qi;
    }
    if (qi == q.size()) return 120;
    return 0;
}


int ApplyDragSwapHysteresis(int current_idx, int candidate_idx, float probe_pos, float boundary_pos, float deadzone_px) {
    if (current_idx < 0 || candidate_idx < 0 || current_idx == candidate_idx) return candidate_idx;
    const float dz = std::max<float>(0.0f, deadzone_px);
    if (candidate_idx > current_idx) {
        return (probe_pos >= boundary_pos + dz) ? candidate_idx : current_idx;
    }
    return (probe_pos <= boundary_pos - dz) ? candidate_idx : current_idx;
}



bool ShouldDetachDraggedTab(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs) {
    if (vertical_tabs || tab_count <= 1) return false;
    const float threshold = 42.0f * std::max<float>(1.0f, scale);
    return pointer_y >= (tab_strip_bottom_y + threshold);
}


std::string NormalizeTabGroupName(std::string_view raw_name) {
    std::string s = Trim(raw_name);
    if (s.size() > 24) s.resize(24);
    return Trim(s);
}



bool ShouldPaintRegion(int reg_left, int reg_top, int reg_right, int reg_bottom, const int dirty_ltrb[4]) {
    if (!dirty_ltrb) return true;
    const int dl = dirty_ltrb[0];
    const int dt = dirty_ltrb[1];
    const int dr = dirty_ltrb[2];
    const int db = dirty_ltrb[3];
    if (dr <= dl || db <= dt) return true;
    return !(reg_right <= dl || reg_left >= dr || reg_bottom <= dt || reg_top >= db);
}


std::string_view FormatProcessKindLabel(int kind_code) {
    switch (kind_code) {
        case 0: return "BrowseBai Engine";
        case 1: return "BrowseBai Tab Renderer";
        case 2: return "BrowseBai Utility";
        case 3: return "BrowseBai Sandbox";
        case 4: return "BrowseBai GPU";
        case 5: return "BrowseBai Plugin";
        case 6: return "BrowseBai Broker";
        default: return "BrowseBai Helper";
    }
}


size_t ClampDroppedUrlFileBytes(size_t file_size) {
    constexpr size_t kMaxUrlShortcutBytes = 16384;
    return std::min<size_t>(file_size, kMaxUrlShortcutBytes);
}


std::string EscapeCommandLineArg(std::string_view arg) {
    std::string out;
    out.reserve(arg.size() + 4);
    out.push_back('"');
    for (char c : arg) {
        if (c == '"' || c == '\r' || c == '\n') continue;
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}



float StepSmoothScroll(float current, float target, float dt_sec, float rate) {
    if (std::abs(target - current) <= 0.45f) return target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = current + (target - current) * alpha;
    return (std::abs(target - next) <= 0.45f) ? target : next;
}


bool ShouldShowDetachCue(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs) {
    if (vertical_tabs || tab_count <= 1) return false;
    const float s = std::max<float>(1.0f, scale);
    const float cue_y = tab_strip_bottom_y + 22.0f * s;
    const float detach_y = tab_strip_bottom_y + 42.0f * s;
    return pointer_y >= cue_y && pointer_y < detach_y;
}



bool ShouldRetryWebViewEnvError(uint32_t hresult_u32, int attempt, int max_retries) {
    if (attempt < 0 || attempt >= max_retries) return false;
    // ERROR_SHARING_VIOLATION (0x80070020), ERROR_LOCK_VIOLATION (0x80070021), ERROR_INVALID_STATE (0x8007139F)
    return hresult_u32 == 0x80070020u || hresult_u32 == 0x80070021u || hresult_u32 == 0x8007139Fu;
}


uint32_t ComputeWebViewEnvRetryDelayMs(int attempt) {
    if (attempt <= 1) return 250u;
    if (attempt == 2) return 350u;
    return 500u;
}



float ComputeStartPageContentHeight(int ql_count, bool show_add_tile, float scale, int cols) {
    const int c = NormalizeStartGridCols(cols);
    const int clamped_ql = std::clamp(ql_count, 0, kMaxStartQuickLinks);
    const int slots = std::max<int>(1, clamped_ql + (show_add_tile ? 1 : 0));
    const int rows = (slots + c - 1) / c;
    const float grid_h = static_cast<float>(rows) * 54.0f + static_cast<float>(std::max<int>(0, rows - 1)) * 14.0f;
    return (260.0f + grid_h) * std::max<float>(1.0f, scale);
}


int ComputeQuickLinkDropIndex(float probe_x, float probe_y, float grid_left, float grid_top,
                              float card_w, float card_h, float gap, int cols, int ql_count) {
    if (ql_count <= 1 || cols <= 0 || card_w <= 0.0f || card_h <= 0.0f) return -1;
    const float step_x = card_w + gap;
    const float step_y = card_h + gap;
    const int rows = (ql_count + cols - 1) / cols;
    const int col = std::clamp<int>(static_cast<int>(std::floor((probe_x - grid_left) / step_x)), 0, cols - 1);
    const int row = std::clamp<int>(static_cast<int>(std::floor((probe_y - grid_top) / step_y)), 0, std::max<int>(0, rows - 1));
    return std::clamp<int>(row * cols + col, 0, ql_count - 1);
}


float StepQuickLinkAnimPos(float current, float target, float dt_sec, float rate) {
    if (std::abs(target - current) <= 0.35f) return target;
    const float alpha = ComputeExpSmoothAlpha(dt_sec, rate);
    const float next = current + (target - current) * alpha;
    return (std::abs(target - next) <= 0.35f) ? target : next;
}



uint8_t ComputePopupFadeAlpha(uint64_t elapsed_ms, uint64_t duration_ms) {
    if (duration_ms == 0 || elapsed_ms >= duration_ms) return 255u;
    const float t = static_cast<float>(elapsed_ms) / static_cast<float>(duration_ms);
    const float inv = 1.0f - t;
    const float eased = 1.0f - inv * inv * inv;
    const int a = static_cast<int>(std::lround(48.0f + eased * 207.0f));
    return static_cast<uint8_t>(std::clamp<int>(a, 48, 255));
}


int NormalizeStartGridCols(int cols) {
    return (cols == 5) ? 5 : 4;
}


std::string NormalizeWallpaperDim(std::string_view raw) {
    const std::string low = ToLowerAscii(Trim(raw));
    if (low == "light" || low == "deep") return low;
    return "medium";
}


float ResolveWallpaperDimAlpha(std::string_view dim) {
    const std::string norm = NormalizeWallpaperDim(dim);
    if (norm == "light") return 0.34f;
    if (norm == "deep") return 0.74f;
    return 0.56f;
}


bool SerializeFaviconBbic(uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra, std::vector<uint8_t>& out_bytes) {
    out_bytes.clear();
    if (w == 0 || h == 0 || w > 64 || h > 64) return false;
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (bgra.size() != expected) return false;
    out_bytes.resize(12u + expected);
    out_bytes[0] = 'B'; out_bytes[1] = 'B'; out_bytes[2] = 'I'; out_bytes[3] = 'C';
    auto put_u32 = [&](size_t off, uint32_t v) {
        out_bytes[off + 0] = static_cast<uint8_t>(v & 0xFFu);
        out_bytes[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        out_bytes[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        out_bytes[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };
    put_u32(4, w);
    put_u32(8, h);
    std::copy(bgra.begin(), bgra.end(), out_bytes.begin() + 12);
    return true;
}


bool DeserializeFaviconBbic(const std::vector<uint8_t>& bytes, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra) {
    out_w = out_h = 0;
    out_bgra.clear();
    if (bytes.size() < 16u) return false;
    if (bytes[0] != 'B' || bytes[1] != 'B' || bytes[2] != 'I' || bytes[3] != 'C') return false;
    auto get_u32 = [&](size_t off) -> uint32_t {
        return static_cast<uint32_t>(bytes[off]) |
               (static_cast<uint32_t>(bytes[off + 1]) << 8) |
               (static_cast<uint32_t>(bytes[off + 2]) << 16) |
               (static_cast<uint32_t>(bytes[off + 3]) << 24);
    };
    const uint32_t w = get_u32(4);
    const uint32_t h = get_u32(8);
    if (w == 0 || h == 0 || w > 64 || h > 64) return false;
    const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    if (bytes.size() != 12u + expected) return false;
    out_w = w;
    out_h = h;
    out_bgra.assign(bytes.begin() + 12, bytes.end());
    return true;
}



bool ShouldPruneFaviconCache(size_t current_files, size_t max_files) {
    return max_files > 0 && current_files > max_files;
}



uint32_t ComputeAnimTimerIntervalMs(int monitor_hz, bool high_precision_drag) {
    if (high_precision_drag) return 10u;
    if (monitor_hz >= 75) return 10u;
    return 12u;
}



bool IsPointInWindowTabDropZone(int pt_x, int pt_y, int win_left, int win_top,
                                int win_right, int win_bottom, bool vertical_tabs, int strip_px) {
    if (win_right <= win_left || win_bottom <= win_top || strip_px <= 0) return false;
    if (pt_x < win_left || pt_x >= win_right || pt_y < win_top || pt_y >= win_bottom) return false;
    if (vertical_tabs) {
        return pt_x < (win_left + strip_px);
    }
    return pt_y < (win_top + strip_px);
}



std::string CleanContextMenuLabel(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '&') {
            if (i + 1 < raw.size() && raw[i + 1] == '&') {
                out.push_back('&');
                ++i;
            }
            continue;
        }
        out.push_back(raw[i]);
    }
    return Trim(out);
}

bool ShouldHideBuiltinContextMenuName(std::string_view name) {
    const std::string low = ToLowerAscii(Trim(name));
    return low == "openlinkinnewwindow" || low == "openlinkinnewtab";
}

std::string ExtractDroppedWebUrl(std::string_view raw_text) {
    // Support multi-line drag payloads (e.g. URL on first line, title on second line)
    size_t pos = 0;
    while (pos < raw_text.size()) {
        size_t eol = raw_text.find_first_of("\r\n", pos);
        std::string_view line = (eol == std::string_view::npos) ? raw_text.substr(pos) : raw_text.substr(pos, eol - pos);
        std::string trimmed = Trim(line);
        if (trimmed.size() >= 10 && trimmed.size() <= 4096) {
            const std::string low_scheme = ToLowerAscii(trimmed.substr(0, 8));
            if (low_scheme.starts_with("https://") || low_scheme.starts_with("http://")) {
                bool valid = true;
                for (unsigned char c : trimmed) {
                    if (c < 0x20 || c == 0x7F || c == ' ') { valid = false; break; }
                }
                if (valid) return trimmed;
            }
        }
        if (eol == std::string_view::npos) break;
        pos = eol + 1;
    }
    return {};
}

std::string DeriveShortcutTitleFromUrl(std::string_view url) {
    const std::string host = ExtractHost(url);
    if (host.empty()) return "Shortcut";
    std::string label = host;
    const size_t dot = label.find('.');
    if (dot != std::string::npos && dot >= 2) {
        label = label.substr(0, dot);
    }
    if (!label.empty() && label[0] >= 'a' && label[0] <= 'z') {
        label[0] = static_cast<char>(label[0] - ('a' - 'A'));
    }
    if (label.size() > 20) label.resize(20);
    return label;
}


std::string FormatShieldPillLabel(bool enabled, int blocked_count, bool compact) {
    if (!enabled) return "Shield: Paused";
    if (blocked_count > 0) {
        const std::string cnt = (blocked_count > 999) ? "999+" : std::to_string(blocked_count);
        return compact ? ("Shield: " + cnt + " Blocked")
                       : ("Shield: Active (" + cnt + " blocked)");
    }
    return "Shield: Active";
}

StartBottomDockLayout ComputeStartBottomDockLayout(float start_w, float start_h,
                                                   float grid_bottom_y, float scale) {
    StartBottomDockLayout out;
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const float pill_h = 34.0f * s;
    const float pill_bottom = start_h - 20.0f * s;
    const float pill_top = pill_bottom - pill_h;
    const float pill_w = std::min<float>(156.0f * s, start_w - 48.0f * s);
    if (pill_w >= 116.0f * s && pill_top >= grid_bottom_y + 16.0f * s) {
        const float cx = start_w * 0.5f;
        out.show_dock = true;
        out.recent_btn = {cx - pill_w * 0.5f, pill_top, cx + pill_w * 0.5f, pill_bottom};
    }
    return out;
}


StartPageGridLayout ComputeStartPageGridLayout(float vp_w, float area_h, int ql_count,
                                               bool show_add, float scale, int requested_cols) {
    StartPageGridLayout g;
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const float w = std::max<float>(320.0f, vp_w);
    const float h = std::max<float>(240.0f, area_h);
    g.cols = NormalizeStartGridCols(requested_cols);
    g.max_cw = std::min<float>((g.cols == 5 ? 780.0f : 620.0f) * s, w - 48.0f * s);
    g.cx_mid = w * 0.5f;
    g.left_x = g.cx_mid - g.max_cw * 0.5f;
    g.gap = 12.0f * s;
    g.card_w = (g.max_cw - g.gap * static_cast<float>(g.cols - 1)) / static_cast<float>(g.cols);
    g.card_h = 42.0f * s;
    g.sb_w = std::min<float>(580.0f * s, g.max_cw);
    g.sb_x = g.cx_mid - g.sb_w * 0.5f;
    g.sb_h = 44.0f * s;

    const int clamped_ql = std::clamp(ql_count, 0, kMaxStartQuickLinks);
    const int slots = std::max<int>(1, clamped_ql + (show_add ? 1 : 0));
    const int rows = (slots + g.cols - 1) / g.cols;
    const float grid_h = static_cast<float>(rows) * g.card_h +
                         static_cast<float>(std::max<int>(0, rows - 1)) * g.gap;
    const float total_content_h = 156.0f * s + grid_h;
    g.base_y = std::max<float>(24.0f * s, (h - total_content_h - 62.0f * s) * 0.44f);
    g.sb_y = g.base_y + 72.0f * s;
    g.grid_y = g.sb_y + 84.0f * s;
    g.grid_bottom_y = g.grid_y + grid_h;
    return g;
}


LoadingBarDirtyRect ComputeLoadingBarDirtyRect(int client_w, int nav_bar_y, int nav_bar_h, float scale) {
    LoadingBarDirtyRect r;
    if (client_w <= 0 || nav_bar_h <= 0) return r;
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const int bottom = nav_bar_y + nav_bar_h + 1;
    const int bar_h = std::max<int>(4, static_cast<int>(std::ceil(3.5f * s)));
    r.left = 0;
    r.top = std::max<int>(0, bottom - bar_h - 1);
    r.right = client_w;
    r.bottom = bottom;
    return r;
}


AppMenuQuickTileMetrics ComputeAppMenuQuickTileMetrics(float scale) {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    AppMenuQuickTileMetrics m;
    m.menu_w = std::round(284.0f * s);
    const float pad_x = 8.0f * s;
    const float gap = 5.0f * s;
    m.tile_w = (m.menu_w - pad_x * 2.0f - gap * 3.0f) * 0.25f;
    m.tile_h = 46.0f * s;
    m.icon_top_off = 5.0f * s;
    m.icon_bot_off = 23.0f * s;
    m.label_top_off = 24.0f * s;
    m.label_bot_off = m.tile_h - 4.0f * s;
    return m;
}


UiRectF ComputeStartSearchEditRect(float start_vp_left, float start_vp_top,
                                   const StartPageGridLayout& sg, float scale, int edit_text_h) {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const float sb_x = start_vp_left + sg.sb_x;
    const float sb_y = start_vp_top + sg.sb_y;
    const float left = sb_x + 38.0f * s;
    const float right = std::max<float>(left + 40.0f * s, sb_x + sg.sb_w - 20.0f * s);
    const float max_h = std::max<float>(14.0f, sg.sb_h - 10.0f * s);
    const float eh = std::clamp(static_cast<float>(edit_text_h), 14.0f, max_h);
    const float top = sb_y + (sg.sb_h - eh) * 0.5f;
    return {left, top, right, top + eh};
}


ModalRectPx ComputeLinkPreviewModalRect(int owner_l, int owner_t, int owner_r, int owner_b,
                                        int work_l, int work_t, int work_r, int work_b,
                                        float scale) {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const int margin = std::max<int>(8, static_cast<int>(std::lround(16.0f * s)));
    const int work_w = std::max<int>(360, work_r - work_l - margin * 2);
    const int work_h = std::max<int>(280, work_b - work_t - margin * 2);
    const int own_w = std::max<int>(360, owner_r - owner_l);
    const int own_h = std::max<int>(280, owner_b - owner_t);

    const int min_w = std::min<int>(work_w, static_cast<int>(std::lround(620.0f * s)));
    const int max_w = std::min<int>(work_w, static_cast<int>(std::lround(1060.0f * s)));
    const int min_h = std::min<int>(work_h, static_cast<int>(std::lround(460.0f * s)));
    const int max_h = std::min<int>(work_h, static_cast<int>(std::lround(780.0f * s)));

    const int target_w = std::clamp(static_cast<int>(std::lround(static_cast<float>(own_w) * 0.74f)),
                                    std::min<int>(min_w, max_w), max_w);
    const int target_h = std::clamp(static_cast<int>(std::lround(static_cast<float>(own_h) * 0.80f)),
                                    std::min<int>(min_h, max_h), max_h);

    const int cx = owner_l + own_w / 2;
    const int cy = owner_t + own_h / 2;
    int left = cx - target_w / 2;
    int top = cy - target_h / 2;
    const int max_left = std::max<int>(work_l + margin, work_r - margin - target_w);
    const int max_top = std::max<int>(work_t + margin, work_b - margin - target_h);
    left = std::clamp(left, work_l + margin, max_left);
    top = std::clamp(top, work_t + margin, max_top);
    return {left, top, target_w, target_h};
}


std::string FormatFindMatchCounter(int active_match_1based, int match_count, bool has_query) {
    if (!has_query) return {};
    if (match_count <= 0) return "0 / 0";
    const int idx = std::clamp(active_match_1based, 1, match_count);
    return std::to_string(idx) + " / " + std::to_string(match_count);
}

ModalRectPx ComputeFindBarRect(int owner_client_w, int top_chrome_h,
                               int owner_screen_x, int owner_screen_y,
                               int work_l, int work_t, int work_r, int work_b,
                               float scale) {
    const float s = std::clamp(scale, 1.0f, 3.0f);
    const int bar_w = std::min<int>(std::max<int>(260, owner_client_w - 20),
                                    static_cast<int>(std::lround(372.0f * s)));
    const int bar_h = static_cast<int>(std::lround(42.0f * s));
    const int pad_r = static_cast<int>(std::lround(14.0f * s));
    const int pad_t = static_cast<int>(std::lround(10.0f * s));
    int left = owner_screen_x + std::max<int>(8, owner_client_w - bar_w - pad_r);
    int top = owner_screen_y + std::max<int>(8, top_chrome_h + pad_t);
    const int max_l = std::max<int>(work_l + 6, work_r - bar_w - 6);
    const int max_t = std::max<int>(work_t + 6, work_b - bar_h - 6);
    left = std::clamp(left, work_l + 6, max_l);
    top = std::clamp(top, work_t + 6, max_t);
    return {left, top, bar_w, bar_h};
}


void InitSnowParticles(std::vector<SnowParticle>& out, size_t count) {
    out.clear();
    if (count == 0) return;
    out.reserve(count);
    uint32_t rng = 0x51A9F32Du;
    auto next_u01 = [&rng]() noexcept -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>((rng >> 8) & 0x00FFFFFFu) / 16777216.0f;
    };
    static constexpr float kTwoPi = 6.2831853f;
    for (size_t i = 0; i < count; ++i) {
        SnowParticle p;
        const float strata = (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        p.x = std::fmod(strata + next_u01() * 0.13f, 1.0f);
        p.y = next_u01();
        const float depth = next_u01();
        if (depth < 0.42f) {
            p.layer = 0;
            p.radius_px = 1.05f + next_u01() * 0.65f;
            p.fall_speed = 0.036f + next_u01() * 0.024f;
            p.drift_amp = 0.006f + next_u01() * 0.006f;
            p.drift_freq = 0.55f + next_u01() * 0.45f;
            p.alpha = 0.24f + next_u01() * 0.18f;
        } else if (depth < 0.80f) {
            p.layer = 1;
            p.radius_px = 1.75f + next_u01() * 0.85f;
            p.fall_speed = 0.062f + next_u01() * 0.034f;
            p.drift_amp = 0.011f + next_u01() * 0.009f;
            p.drift_freq = 0.75f + next_u01() * 0.55f;
            p.alpha = 0.44f + next_u01() * 0.22f;
        } else {
            p.layer = 2;
            p.radius_px = 2.60f + next_u01() * 0.90f;
            p.fall_speed = 0.096f + next_u01() * 0.040f;
            p.drift_amp = 0.015f + next_u01() * 0.011f;
            p.drift_freq = 0.90f + next_u01() * 0.60f;
            p.alpha = 0.64f + next_u01() * 0.22f;
        }
        p.phase = next_u01() * kTwoPi;
        out.push_back(p);
    }
}

void StepSnowParticles(std::vector<SnowParticle>& particles, float dt_sec, float elapsed_sec) noexcept {
    const float dt = std::clamp(dt_sec, 0.0f, 0.05f);
    if (dt <= 0.0f || particles.empty()) return;
    const float wind = 0.008f + 0.006f * std::sin(elapsed_sec * 0.28f);
    for (auto& p : particles) {
        p.y += p.fall_speed * dt;
        const float sway = std::sin(elapsed_sec * p.drift_freq + p.phase) * p.drift_amp;
        p.x += (wind + sway) * dt;
        if (p.y > 1.03f) {
            p.y = -0.03f;
            p.x = std::fmod(p.x + 0.371f, 1.0f);
            if (p.x < 0.0f) p.x += 1.0f;
        }
        if (p.x < -0.03f) p.x += 1.06f;
        else if (p.x > 1.03f) p.x -= 1.06f;
    }
}


void StepStartAmbientParticles(std::vector<SnowParticle>& particles, StartBgEffectKind kind,
                               float dt_sec, float elapsed_sec) noexcept {
    const float dt = std::clamp(dt_sec, 0.0f, 0.05f);
    if (dt <= 0.0f || particles.empty()) return;
    if (kind == StartBgEffectKind::Snow) {
        StepSnowParticles(particles, dt, elapsed_sec);
        return;
    }
    if (kind == StartBgEffectKind::Sakura) {
        // Gentle diagonal breeze + fluttering horizontal sway for falling cherry blossom petals
        const float wind = 0.016f + 0.009f * std::sin(elapsed_sec * 0.35f);
        for (auto& p : particles) {
            p.y += (p.fall_speed * 0.78f) * dt;
            const float flutter = std::sin(elapsed_sec * (p.drift_freq * 1.45f) + p.phase) * (p.drift_amp * 1.65f);
            p.x += (wind + flutter) * dt;
            if (p.y > 1.04f) {
                p.y = -0.04f;
                p.x = std::fmod(p.x + 0.293f, 1.0f);
                if (p.x < 0.0f) p.x += 1.0f;
            }
            if (p.x < -0.04f) p.x += 1.08f;
            else if (p.x > 1.04f) p.x -= 1.08f;
        }
        return;
    }
    if (kind == StartBgEffectKind::Embers || kind == StartBgEffectKind::EmeraldMotes || kind == StartBgEffectKind::Aurora) {
        // Soft upward-drifting glowing motes / embers
        const float speed_mul = (kind == StartBgEffectKind::Embers) ? 0.68f : 0.42f;
        for (auto& p : particles) {
            p.y -= (p.fall_speed * speed_mul) * dt;
            const float sway = std::sin(elapsed_sec * p.drift_freq + p.phase) * (p.drift_amp * 1.15f);
            p.x += sway * dt;
            if (p.y < -0.04f) {
                p.y = 1.04f;
                p.x = std::fmod(p.x + 0.417f, 1.0f);
                if (p.x < 0.0f) p.x += 1.0f;
            }
            if (p.x < -0.04f) p.x += 1.08f;
            else if (p.x > 1.04f) p.x -= 1.08f;
        }
        return;
    }
    if (kind == StartBgEffectKind::Fireflies || kind == StartBgEffectKind::Bokeh) {
        // Slow organic wandering drift for forest fireflies & frosted slate bokeh orbs
        const float mul = (kind == StartBgEffectKind::Bokeh) ? 0.20f : 0.35f;
        for (auto& p : particles) {
            p.x += std::cos(elapsed_sec * (p.drift_freq * 0.55f) + p.phase) * (p.drift_amp * mul * 2.2f) * dt;
            p.y += std::sin(elapsed_sec * (p.drift_freq * 0.45f) + p.phase * 1.7f) * (p.fall_speed * mul) * dt;
            if (p.x < -0.05f) p.x += 1.10f;
            else if (p.x > 1.05f) p.x -= 1.10f;
            if (p.y < -0.05f) p.y += 1.10f;
            else if (p.y > 1.05f) p.y -= 1.10f;
        }
        return;
    }
    // Starfield & OledDust: ultra-slow celestial drift
    const float drift = (kind == StartBgEffectKind::OledDust) ? 0.0025f : 0.0045f;
    for (auto& p : particles) {
        p.x += drift * (0.4f + 0.35f * static_cast<float>(p.layer)) * dt;
        if (p.x > 1.02f) p.x -= 1.04f;
    }
}

} // namespace browsebai
