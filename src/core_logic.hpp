#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core_extensions.hpp"
#include "core_ui_math.hpp"

namespace browsebai {

inline constexpr std::string_view kNewTabUrl = "browsebai://newtab";
inline constexpr std::string_view kSettingsUrl = "browsebai://settings";
inline constexpr std::string_view kBookmarksUrl = "browsebai://bookmarks";
inline constexpr std::string_view kHistoryUrl = "browsebai://history";
inline constexpr std::string_view kExtensionsUrl = "browsebai://extensions";
inline constexpr std::string_view kDownloadsUrl = "browsebai://downloads";
inline constexpr std::string_view kTasksUrl = "browsebai://tasks";

inline constexpr wchar_t kNewTabUrlW[] = L"browsebai://newtab";
inline constexpr wchar_t kSettingsUrlW[] = L"browsebai://settings";
inline constexpr wchar_t kBookmarksUrlW[] = L"browsebai://bookmarks";
inline constexpr wchar_t kHistoryUrlW[] = L"browsebai://history";
inline constexpr wchar_t kExtensionsUrlW[] = L"browsebai://extensions";
inline constexpr wchar_t kDownloadsUrlW[] = L"browsebai://downloads";
inline constexpr wchar_t kTasksUrlW[] = L"browsebai://tasks";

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

struct ParsedGitHubRelease {
    bool valid = false;
    std::string tag_name;
    std::string release_name;
    std::string zip_asset_name;
    std::string zip_download_url;
    std::string sums_download_url;
};

enum class ExtensionStoreKind {
    ChromeWebStore,
    EdgeAddons,
};

struct ParsedStoreRequest {
    bool valid = false;
    ExtensionStoreKind store = ExtensionStoreKind::ChromeWebStore;
    std::string extension_id;
    std::string download_url;
};

std::string_view GetSearchEngineTemplate(std::string_view engine_id);
std::string_view GetSearchEngineName(std::string_view engine_id);
std::string ResolveSplitPaneUrl(std::string_view engine_id, std::string_view custom_search_url = "");
bool CanOpenDownloadFile(bool is_completed, bool has_save_path, bool file_exists) noexcept;
bool IsDownloadedBodyComplete(size_t received_bytes, int64_t expected_content_length) noexcept;
bool IsPathUnderDirectory(std::string_view path_lower, std::string_view dir_lower) noexcept;
uint64_t ClampIdleMinutes(uint64_t minutes) noexcept;
std::string SanitizeConfigValue(std::string_view raw);
std::string_view StripConfigLineEndingAndBom(std::string_view line, bool is_first_line) noexcept;
float ComputeHoverCardStatusPillWidth(float card_w, float pad_x, float scale, size_t label_len, bool has_protected_badge) noexcept;

bool IsInternalPageUrl(std::string_view url);
std::string Trim(std::string_view sv);
std::string ToLowerAscii(std::string_view sv);
bool ShouldShowCustomErrorPage(int http_status_code, bool non_catastrophic_error);
bool ShouldRetryExtensionPopupLoad(std::string_view url, bool ext_enabled, bool already_retried, bool used_fallback);
bool ShouldDeferExtensionNavigation(std::string_view url, bool extensions_waking);
bool IsBenignPopupNavError(int web_error_status);
std::string BuildExtensionLoadingPopupHtml(std::string_view ext_name, std::string_view accent_hex = "#38bdf8");
std::string NormalizeBlockDomain(std::string_view raw_input);
std::string_view GetTimeOfDayGreeting(int hour_24);
std::string FormatStartDatePill(int day_of_week, int month, int day, int hour_24, int minute);
std::string NormalizeMemoryMode(std::string_view raw_mode);
bool ShouldEvictHiddenFlyout(uint64_t now_ms, uint64_t hidden_at_ms, bool is_ultralight);
bool ShouldRecycleClosedTabController(bool is_private, bool has_pooled, bool is_ultralight);
struct TabHoverStatusInfo {
    std::string label;
    uint32_t color_rgb = 0x38BDF8u;
};
std::string ClassifyAutocompleteKind(bool is_bookmark, std::string_view url);
TabHoverStatusInfo DescribeTabHoverStatus(bool is_active, bool is_discarded, bool is_suspended,
                                          bool is_pinned, bool is_private, bool is_playing_audio,
                                          bool is_muted, uint32_t accent_rgb, bool is_low_mem = false);
bool ShouldThrottleSnapshotPush(uint64_t now_ms, uint64_t last_push_ms, bool force);
std::string NormalizeAddressInput(std::string_view raw_input,
                                  std::string_view search_template = "https://www.google.com/search?q=");

std::string ExtractHost(std::string_view url);

std::optional<SemVer> ParseSemVer(std::string_view text);
bool IsNewerVersion(std::string_view current_ver, std::string_view candidate_ver);

std::optional<std::string> ParseSha256SumsForFile(std::string_view sums_content,
                                                  std::string_view target_filename);
ParsedGitHubRelease ParseGitHubReleaseJson(std::string_view json);

// Extension Store URL/ID & CRX3/CRX2 binary header parser
bool IsValidExtensionId(std::string_view id);
ParsedStoreRequest ParseExtensionStoreInput(std::string_view input, ExtensionStoreKind default_store);
std::optional<size_t> FindCrxZipPayloadOffset(const uint8_t* data, size_t size);
std::string ExtractManifestName(std::string_view manifest_json);
std::string ExtractManifestDefaultLocale(std::string_view manifest_json);
std::string ExtractManifestMessageKey(std::string_view manifest_json);
std::string LookupLocaleMessage(std::string_view messages_json, std::string_view key);
struct ExtensionUiTarget {
    std::string rel_path;
    bool is_popup = false;
};
ExtensionUiTarget ExtractManifestUiTarget(std::string_view manifest_json);
std::string ExtractManifestPopupOrOptions(std::string_view manifest_json);
std::string ExtractExtensionPathFromPreferences(std::string_view prefs_json, std::string_view ext_id);
std::string ExtractManifestIconPath(std::string_view manifest_json);

bool ShouldSuspendTab(const TabSuspendState& state, uint64_t now_ms, uint64_t idle_threshold_ms);
bool ShouldHardDiscardTab(const TabSuspendState& state, uint64_t now_ms, uint64_t discard_threshold_ms);
std::string FormatBytes(int64_t bytes);
double ClampZoomFactor(double factor);
bool IsRestorableTabUrl(std::string_view url);
void AppendJsonEscaped(std::string& out, std::string_view s);
std::string JsonEscape(std::string_view s);
std::string HtmlEscape(std::string_view s);


enum class UrlSecurityKind {
    Internal,
    SecureHttps,
    InsecureHttp,
    Neutral,
};

struct AutocompleteCandidate {
    std::string title;
    std::string url;
    bool is_bookmark = false;
    int open_tab_index = -1;
};

UrlSecurityKind ClassifyUrlSecurity(std::string_view url);
std::vector<AutocompleteCandidate> FilterAutocompleteSuggestions(
    std::string_view query,
    const std::vector<AutocompleteCandidate>& pool,
    size_t max_results = 6);
int NormalizeTrackingLevel(int level); // 0=Off, 1=Basic, 2=Balanced, 3=Strict


std::string MakePermissionKey(std::string_view host, std::string_view kind);
std::string_view PermissionKindDisplayName(std::string_view kind);
int ComputeProgressPercent(int64_t received, int64_t total);
float LerpTabX(float current, float target, float alpha);


struct BookmarkExportItem {
    std::string title;
    std::string url;
};

std::string ExportBookmarksNetscapeHtml(const std::vector<BookmarkExportItem>& bookmarks);
std::vector<BookmarkExportItem> ImportBookmarksNetscapeHtml(std::string_view html);
std::string BuildErrorPageHtml(std::string_view failed_url, std::string_view error_name);


struct AccentPalette {
    std::string_view id;
    std::string_view name;
    uint32_t rgb;           // 0xRRGGBB for Direct2D ColorF
    std::string_view hex;   // "#RRGGBB" for CSS --accent
    std::string_view hover; // "#RRGGBB" for CSS --accent-hover
};

AccentPalette GetAccentPalette(std::string_view accent_id);
std::string NormalizeAccentId(std::string_view accent_id);


struct ScaledDimensions {
    uint32_t width = 0;
    uint32_t height = 0;
};

ScaledDimensions ComputeScaledIconSize(uint32_t w, uint32_t h, uint32_t max_dim = 32);
bool ShouldThrottleEvent(uint64_t now_ms, uint64_t last_ms, uint64_t min_interval_ms);
bool ShouldAutoInstallUpdate(std::string_view current_ver,
                             std::string_view latest_tag,
                             std::string_view last_attempted_tag,
                             bool auto_install_enabled);
bool DoesExeVersionSatisfyTag(std::string_view exe_file_ver, std::string_view target_tag);


float ClampSplitRatio(float ratio);

std::string ExtractReleaseTagFromRedirectUrl(std::string_view location_url);
std::string SanitizeCacheFilename(std::string_view host);
std::string FormatUpdateErrorSummary(std::string_view raw_log);


struct CrxDownloadMatch {
    bool is_crx = false;
    std::string extension_id;
    ExtensionStoreKind store = ExtensionStoreKind::ChromeWebStore;
};

CrxDownloadMatch DetectCrxExtensionDownload(std::string_view download_url,
                                            std::string_view filename,
                                            std::string_view active_tab_url);
std::string BuildExtensionFallbackPopupHtml(std::string_view ext_name,
                                            std::string_view ext_id,
                                            bool enabled,
                                            std::string_view accent_hex = "#38bdf8");




struct ExtensionIdentity {
    std::string id;
    std::string name;
    bool has_manifest_key = false;
};

bool ManifestHasPublicKey(std::string_view manifest_json);
struct SavedExtEntry {
    std::string folder;
    std::string id;
    std::string name;
};
std::vector<std::string> FindMissingSavedExtensionFolders(
    const std::vector<SavedExtEntry>& saved,
    const std::vector<ExtensionIdentity>& installed);

std::vector<std::string> FindDuplicateExtensionIds(const std::vector<ExtensionIdentity>& extensions,
                                                   std::string_view preferred_id = {});

struct NavProgressState {
    float progress = 0.0f; // 0.0 .. 1.0
    float alpha = 0.0f;    // 0.0 .. 1.0
    float shimmer = 0.0f;  // 0.0 .. 1.0
};

bool StepNavProgress(NavProgressState& st, bool is_loading, float dt_sec);
bool ShouldInvalidateLoadingBar(bool had_bar, bool bar_anim, bool active_loading) noexcept;
float ComputeExpSmoothAlpha(float dt_sec, float rate = 18.0f);
int ComputeNextMruTabId(const std::vector<int>& mru_ids, int active_id, bool reverse);
std::string UrlEncodeQueryComponent(std::string_view text);
std::vector<AutocompleteCandidate> MatchTopSites(std::string_view query, size_t max_results = 4);
std::vector<std::string> ParseGoogleSuggestJson(std::string_view json, size_t max_results = 5);

struct StartBgPreset {
    const char* id = "slate";
    const char* label = "Frosted Slate";
    uint32_t bg_rgb = 0x111826u;
    uint32_t glow_rgb = 0x000000u; // 0 = use active accent color
    float glow_alpha = 0.16f;
};

std::string NormalizeStartBgPreset(std::string_view raw_id);
StartBgPreset GetStartBgPreset(std::string_view id);
bool IsStartBgSnowEnabled(std::string_view preset_id) noexcept;
bool ShouldAnimateStartSnow(bool is_winter_preset, bool show_native_start,
                            bool is_minimized, bool is_fullscreen) noexcept;
StartBgEffectKind ResolveStartBgEffect(std::string_view preset_id) noexcept;
bool ShouldAnimateStartBgEffect(bool show_native_start, bool is_minimized, bool is_fullscreen,
                                bool is_window_active = true, bool effect_enabled = true) noexcept;
std::string NormalizeSnowIntensity(std::string_view raw_id);
size_t ResolveSnowParticleCount(std::string_view intensity) noexcept;
std::string NormalizeStartCardStyle(std::string_view raw_id);
std::string NormalizeChromeCornerStyle(std::string_view raw_id);
float ResolveChromeCornerRadius(std::string_view corner_style, float base_px, float height_px, float scale) noexcept;
std::string NormalizeStartHeaderStyle(std::string_view raw_id);





struct CoverCropRect {
    float sx = 0.0f;
    float sy = 0.0f;
    float sw = 1.0f;
    float sh = 1.0f;
};

bool MatchesTabFilter(std::string_view title, std::string_view url, std::string_view query);
bool MatchesTabFilterW(std::wstring_view title, std::wstring_view url, std::wstring_view query);
CoverCropRect ComputeCoverCropRect(float img_w, float img_h, float dest_w, float dest_h);
float StepSidebarAnimWidth(float current_w, float target_w, float dt_sec, bool& moving_out);


double ClampDefaultZoom(double factor);
double ResolveZoomForHost(const std::string& host, double default_zoom,
                          const std::unordered_map<std::string, double>& zoom_by_host);
std::string BuildCrashRecoveryHtml(std::string_view title, std::string_view url,
                                   std::string_view accent_hex = "#38bdf8");


std::string FormatDownloadSpeed(double bytes_per_sec);
std::string FormatEtaSeconds(int64_t seconds);
int64_t ComputeDownloadEtaSeconds(int64_t bytes_received, int64_t total_bytes, double bytes_per_sec);
inline constexpr uint64_t kDownloadDoneBadgeMs = 5000ULL;
inline constexpr uint64_t kDownloadAutoPeekStartMs = 3500ULL;
inline constexpr uint64_t kDownloadAutoPeekDoneMs = 4500ULL;
bool ShouldShowDownloadDoneBadge(uint64_t completed_at_ms, uint64_t now_ms,
                                 uint64_t duration_ms = kDownloadDoneBadgeMs) noexcept;
float ComputeDownloadDoneFadeAlpha(uint64_t completed_at_ms, uint64_t now_ms,
                                   uint64_t duration_ms = kDownloadDoneBadgeMs) noexcept;
bool ShouldAutoHideDownloadFlyout(bool is_auto_peek, bool pointer_inside_popup) noexcept;


int ComputeActiveIndexAfterClose(int active_index, int closed_index, int new_count);
int ResolveBookmarkDeleteIndex(std::string_view value, const std::vector<std::string>& urls);
float ComputeSplitRatioFromPointer(float pointer_x, float viewport_left, float viewport_width);
bool ShouldShowZoomPill(double active_zoom, double baseline_zoom);


bool ShouldPersistZoomEvent(bool is_navigating, bool is_loading, bool is_internal,
                            uint64_t now_ms, uint64_t suppress_until_ms);


bool ValidateZipCentralDirectory(const uint8_t* cd_data, size_t cd_size,
                                 uint32_t expected_entries, std::string* bad_entry_out = nullptr);


float ComputeTabStripScrollStep(float current_scroll, float delta, float max_scroll);
size_t SelectLruEvictionIndex(const std::vector<uint64_t>& last_used_stamps);


float ComputeDownloadProgressFraction(int64_t bytes_received, int64_t total_bytes, bool completed);


bool ShouldSuppressPopupReopen(uint64_t now_ms, uint64_t last_closed_ms, uint64_t window_ms = 260);


std::string NormalizeCustomSearchUrl(std::string_view raw_url);
std::string ResolveSearchTemplate(std::string_view engine_id, std::string_view custom_url);
std::string FormatSearchQueryUrl(std::string_view tpl, std::string_view query);
struct SearchKeywordRule {
    std::string keyword;
    std::string url_template;
};
std::string NormalizeSearchKeyword(std::string_view raw_kw);
std::string ResolveBangSearchUrl(std::string_view raw_input);
std::string ResolveSearchKeywordUrl(std::string_view raw_input,
                                    const std::vector<SearchKeywordRule>& custom_keywords = {});
std::string NormalizeAddressInputWithCustom(std::string_view raw_input,
                                            std::string_view engine_id,
                                            std::string_view custom_search_url,
                                            const std::vector<SearchKeywordRule>& custom_keywords = {});
std::string ClassifyMouseGesture(int dx, int dy, int threshold_px = 42);
std::string ParseMouseGestureMessage(std::string_view msg, std::string_view expected_nonce);
std::string NormalizeTranslateLangCode(std::string_view raw_lang);
double ClampMediaPlaybackSpeed(double speed) noexcept;
int ClampVolumeBoostPct(int pct) noexcept;
bool IsAllowedFacebookMediaUrl(std::string_view url) noexcept;
std::string StripFacebookRangeParams(std::string_view url);
std::string SanitizeDownloadFilename(std::string_view raw, std::string_view default_ext);
struct FbDashTracks {
    std::string video_url;
    std::string audio_url;
};
FbDashTracks ExtractFacebookDashTracks(std::string_view dash_xml);
struct FbStoryDownloadRequest {
    bool valid = false;
    std::string kind;
    std::string primary_url;
    std::string audio_url;
    std::string filename;
};
FbStoryDownloadRequest ParseFbStoryDownloadMessage(std::string_view msg, std::string_view expected_nonce);
std::string ExtractFacebookStoryIdFromUrl(std::string_view url);
std::string FindInlineAutocompleteUrl(std::string_view typed,
                                      const std::vector<AutocompleteCandidate>& candidates);
bool IsValidBackupFileContent(std::string_view content);
bool IsSameOriginHost(std::string_view url_a, std::string_view page_host);
int ClampReorderIndex(size_t count, int target_idx);
int ClampTabDragTargetIndex(int drag_index, int target_index, int tab_count, int pinned_count, bool dragged_is_pinned);
float ComputeDraggedTabX(float pointer_x, float grab_offset_x, float min_x, float max_x);
float StepSmoothPercent(float current, float target, float dt_sec, float rate = 10.0f);
bool ShouldSkipHoverHitTest(double now_sec, double last_sec, double min_interval_sec = 0.008);
bool IsHostProtectedFromSleep(std::string_view host, const std::unordered_set<std::string>& protected_sites);
std::string NormalizeProtectedHost(std::string_view raw_input);
float ComputeDraggedTabY(float pointer_y, float grab_offset_y, float min_y, float max_y);
int ComputeActiveIndexAfterCloseWithParent(int active_index, int closed_index, int parent_index_after_erase, int new_count);
std::string FormatCollapsedGroupLabel(std::string_view group_name, int hidden_count);
int ScoreQuickSwitcherMatch(std::string_view query, std::string_view title, std::string_view subtitle);
int ApplyDragSwapHysteresis(int current_idx, int candidate_idx, float probe_pos, float boundary_pos, float deadzone_px);
bool ShouldDetachDraggedTab(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs);
std::string BuildFileUrlFromPath(std::string_view local_path);
std::string ParseInternetShortcutUrl(std::string_view ini_content);
bool IsSupportedDroppedFileExt(std::string_view path);
bool HasSavedPermissionsForHost(std::string_view host, const std::unordered_map<std::string, bool>& site_permissions);
std::string NormalizeTabGroupName(std::string_view raw_name);
bool IsBlockedAdOrTrackerHost(std::string_view req_host, std::string_view page_host);
bool IsCustomBlockedHost(std::string_view req_host, std::string_view page_host, const std::unordered_set<std::string>& custom_domains);
bool ShouldPaintRegion(int reg_left, int reg_top, int reg_right, int reg_bottom, const int dirty_ltrb[4]);
std::string_view FormatProcessKindLabel(int kind_code);
size_t ClampDroppedUrlFileBytes(size_t file_size);
std::string EscapeCommandLineArg(std::string_view arg);
float StepSmoothScroll(float current, float target, float dt_sec, float rate = 18.0f);
bool ShouldShowDetachCue(float pointer_y, float tab_strip_bottom_y, float scale, int tab_count, bool vertical_tabs);
bool ShouldRetryWebViewEnvError(uint32_t hresult_u32, int attempt, int max_retries = 4);
uint32_t ComputeWebViewEnvRetryDelayMs(int attempt);
float ComputeStartPageContentHeight(int ql_count, bool show_add_tile, float scale, int cols = 4);
int ComputeQuickLinkDropIndex(float probe_x, float probe_y, float grid_left, float grid_top,
                              float card_w, float card_h, float gap, int cols, int ql_count);
float StepQuickLinkAnimPos(float current, float target, float dt_sec, float rate = 22.0f);
uint8_t ComputePopupFadeAlpha(uint64_t elapsed_ms, uint64_t duration_ms = 90);
int NormalizeStartGridCols(int cols);
std::string NormalizeWallpaperDim(std::string_view raw);
float ResolveWallpaperDimAlpha(std::string_view dim);
bool SerializeFaviconBbic(uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra, std::vector<uint8_t>& out_bytes);
bool DeserializeFaviconBbic(const std::vector<uint8_t>& bytes, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra);
inline constexpr size_t kMaxFaviconCacheFiles = 256;
bool ShouldPruneFaviconCache(size_t current_files, size_t max_files = kMaxFaviconCacheFiles);
uint32_t ComputeAnimTimerIntervalMs(int monitor_hz, bool high_precision_drag = false);
std::string NormalizeSearchEngineId(std::string_view raw, bool has_custom_url);
bool IsSafeExternalDownloaderUrl(std::string_view url);

struct SessionTabRecord {
    std::string url;
    bool pinned = false;
    std::string group_name;
    uint32_t group_color_rgb = 0;
    bool group_collapsed = false;
};
std::string SerializeSessionTabRecord(const SessionTabRecord& rec);
SessionTabRecord ParseSessionTabRecord(std::string_view line);
std::vector<int> FindDuplicateTabIndices(const std::vector<std::string>& urls, int active_index = -1);
bool IsPointInWindowTabDropZone(int pt_x, int pt_y, int win_left, int win_top,
                                int win_right, int win_bottom, bool vertical_tabs, int strip_px);
std::string CleanContextMenuLabel(std::string_view raw);
bool ShouldHideBuiltinContextMenuName(std::string_view name);
std::string ExtractDroppedWebUrl(std::string_view raw_text);
std::string DeriveShortcutTitleFromUrl(std::string_view url);




inline constexpr size_t kMaxRuntimeHistoryItems = 500;

size_t ExtractAsciiHostFromWide(std::wstring_view url, char* out_buf, size_t out_cap) noexcept;
bool ShouldTrimRuntimeHistory(size_t current_size, size_t max_entries = kMaxRuntimeHistoryItems) noexcept;
bool ShouldPrewarmPooledController(bool env_ready, bool has_pooled, bool is_ultralight, bool on_native_start, bool boost_mode = false) noexcept;
uint32_t ComputeHoverWakeDelayMs(bool boost_mode) noexcept;
std::string ExtractPreconnectOrigin(std::string_view url);
struct OriginHostPort {
    std::string host;
    uint16_t port = 0;
    bool is_https = false;
};
OriginHostPort ParseOriginHostPort(std::string_view origin);
bool ShouldTriggerSpaAutoTranslate(std::string_view prev_url, std::string_view next_url) noexcept;
bool ShouldReplaceTabWithCrashPage(bool is_main_render_exited) noexcept;
bool ShouldPushSnapshotToTab(bool is_internal_page, bool is_active_or_split) noexcept;
bool ShouldHoverWakeTab(bool is_suspended, bool is_discarded, bool is_active, bool is_native_start) noexcept;
bool ShouldSkipRectUpdate(int l1, int t1, int r1, int b1, int l2, int t2, int r2, int b2, bool has_prev) noexcept;
bool ShouldSkipVisibilityUpdate(int prev_visible, bool want_visible) noexcept;
std::string_view DefaultWebView2BrowserArgs(bool ultralight = false) noexcept;
bool ShouldFocusStartSearchOnNewTab(bool is_native_start, bool has_split_view, bool is_fullscreen) noexcept;
bool IsInternalPageUrlWide(std::wstring_view url) noexcept;
bool IsPrintableStartSearchChar(uint32_t ch) noexcept;
std::string NormalizeShellLaunchTarget(std::string_view raw_arg);
bool IsBrowseBaiDefaultProgId(std::string_view prog_id) noexcept;
std::string ExtractExePathFromShellCommand(std::string_view cmd);
std::string SelectActiveUserChoiceProgId(std::string_view latest_prog_id, std::string_view legacy_prog_id);
uint32_t ComputeJobPidListCapacity(uint32_t assigned_processes) noexcept;
bool IsAllowedExtPopupNewWindowUrl(std::string_view url) noexcept;
uint64_t ComputeEffectiveSuspendThresholdMs(uint64_t base_suspend_ms, uint32_t mem_load_pct) noexcept;
bool ShouldEvictIdlePoolsUnderRamPressure(uint32_t mem_load_pct) noexcept;
bool ShouldAutoTrimHostUnderRamPressure(uint32_t mem_load_pct, uint64_t now_ms,
                                        uint64_t last_auto_trim_ms, uint64_t cooldown_ms = 180000ULL) noexcept;
bool ShouldApplyLowMemTargetToBgTab(bool is_active_or_split, bool is_suspended, bool is_discarded,
                                    bool is_audible, bool is_pinned, bool is_protected) noexcept;
std::string FormatRamBadgeTooltip(uint64_t ram_mb, size_t total_tabs, size_t sleeping_tabs);
bool ShouldPauseForExternalFullscreen(int quns_state, bool is_window_active, bool is_minimized, bool boost_mode) noexcept;
size_t ClampMaxLiveTabs(size_t raw_cap) noexcept;
struct LiveTabCandidate {
    bool has_controller = false;
    bool is_native_start = false;
    bool is_active_or_split = false;
    bool is_pinned = false;
    bool is_audible = false;
    bool is_protected = false;
    uint64_t last_active_ms = 0;
};
int SelectLruDiscardCandidateIndex(const std::vector<LiveTabCandidate>& candidates, size_t max_live_tabs) noexcept;
std::string NormalizeProfileName(std::string_view raw);
bool IsDefaultProfileName(std::string_view name);
std::string FormatProfileWindowTitle(std::string_view profile_name);
bool IsExtensionStoreHost(std::string_view host) noexcept;
bool IsFacebookStoryHost(std::string_view host) noexcept;
bool IsPreviewableLinkUrl(std::string_view url) noexcept;

struct StoreInstallRequest {
    bool valid = false;
    ExtensionStoreKind store = ExtensionStoreKind::ChromeWebStore;
    std::string extension_id;
};

StoreInstallRequest ParseStoreInstallMessage(std::string_view msg, std::string_view expected_nonce);
bool IsMetaSocialHost(std::string_view host) noexcept;
bool IsYouTubeHost(std::string_view host) noexcept;
bool ShouldSanitizeYouTubeApiUrl(std::string_view url) noexcept;
bool ShouldHandleNetworkChange(uint64_t now_ms, uint64_t last_handled_ms, uint64_t cooldown_ms = 2500ULL) noexcept;
bool ShouldBlockMetaSeenUrl(std::string_view url, std::string_view page_host,
                            bool block_stories, bool block_messages, bool block_typing) noexcept;
bool ShouldBlockMetaSeenUrlWide(std::wstring_view url, std::string_view page_host,
                                bool block_stories, bool block_messages, bool block_typing) noexcept;
bool IsMetaUploadOrMediaUrl(std::string_view url) noexcept;
bool IsMetaMessageSendPayload(std::string_view payload) noexcept;
bool ShouldDropMetaSeenPayload(std::string_view url, std::string_view payload, bool is_ws,
                               bool block_stories, bool block_messages, bool block_typing) noexcept;

struct TranslateChunkRequest {
    bool valid = false;
    int req_id = 0;
    std::string text;
};

TranslateChunkRequest ParseTranslateChunkMessage(std::string_view msg, std::string_view expected_nonce);
std::string BuildGoogleTranslateGtxPath(std::string_view utf8_text, std::string_view target_lang = "en");
std::string BuildGoogleTranslatePostBody(std::string_view utf8_text);
std::string ParseGoogleTranslateGtxJson(std::string_view json, std::string* detected_lang_out = nullptr);
std::string JsonQuoteString(std::string_view utf8);

} // namespace browsebai
