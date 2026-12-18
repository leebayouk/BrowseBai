#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace browsebai {

inline constexpr std::string_view kNewTabUrl = "browsebai://newtab";
inline constexpr wchar_t kNewTabUrlW[] = L"browsebai://newtab";

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;

    auto operator<=>(const SemVer&) const = default;
};

struct TabSuspendState {
    bool is_active = false;
    bool is_pinned = false;
    bool is_audible = false;
    bool is_suspended = false;
    uint64_t last_active_ms = 0;
};

struct DecodedDataUri {
    std::string mime_type;
    std::vector<uint8_t> bytes;
};

struct StartPageStats {
    std::string search_engine_id = "duckduckgo";
    uint64_t total_ads_blocked = 0;
    size_t active_filter_rules = 0;
    size_t suspended_tabs = 0;
};

std::string_view GetSearchEngineTemplate(std::string_view engine_id);
std::string_view GetSearchEngineHomeUrl(std::string_view engine_id);
std::string_view GetSearchEngineName(std::string_view engine_id);

std::string NormalizeAddressInput(std::string_view raw_input,
                                  std::string_view search_template = "https://duckduckgo.com/?q=");

std::string ExtractHost(std::string_view url);

std::optional<SemVer> ParseSemVer(std::string_view text);

bool IsNewerVersion(std::string_view current_ver, std::string_view candidate_ver);

std::optional<std::string> ParseSha256SumsForFile(std::string_view sums_content,
                                                  std::string_view target_filename);

bool ShouldSuspendTab(const TabSuspendState& state, uint64_t now_ms, uint64_t idle_threshold_ms);

std::optional<DecodedDataUri> DecodeDataUri(std::string_view uri);

std::string FormatBytes(int64_t bytes);

double ClampZoomFactor(double factor);

bool IsRestorableTabUrl(std::string_view url);

std::string BuildStartPageHtml(const StartPageStats& stats);

} // namespace browsebai
