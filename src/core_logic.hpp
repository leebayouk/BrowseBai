#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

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
std::string_view GetSearchEngineHomeUrl(std::string_view engine_id);
std::string_view GetSearchEngineName(std::string_view engine_id);

bool IsInternalPageUrl(std::string_view url);
std::string Trim(std::string_view sv);
std::string ToLowerAscii(std::string_view sv);
bool ShouldShowCustomErrorPage(int http_status_code, bool non_catastrophic_error);
bool ShouldRetryExtensionPopupLoad(std::string_view url, bool ext_enabled, bool already_retried, bool used_fallback);
bool ShouldDeferExtensionNavigation(std::string_view url, bool extensions_waking);
bool IsBenignPopupNavError(int web_error_status);
std::string BuildExtensionLoadingPopupHtml(std::string_view ext_name, std::string_view accent_hex = "#38bdf8");
std::string NormalizeBlockDomain(std::string_view raw_input);
bool IsCustomBlockedUrl(std::string_view request_url, std::string_view page_host,
                        const std::unordered_set<std::string>& custom_domains);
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
                                          bool is_muted, uint32_t accent_rgb);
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
std::string ExtractPeFileVersionFromBytes(const uint8_t* data, size_t size);


bool IsBlockedAdOrTrackerUrl(std::string_view request_url, std::string_view page_host);
std::string StripTrackingParams(std::string_view url);
float ClampSplitRatio(float ratio);

std::string ExtractReleaseTagFromRedirectUrl(std::string_view location_url);
std::string SanitizeCacheFilename(std::string_view host);
std::string FormatUpdateErrorSummary(std::string_view raw_log);
uint32_t ParseUpdatedFromPidArg(std::string_view arg);
bool IsValidPeHeader(const uint8_t* data, size_t size);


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


std::string ComputeExtensionIdFromPublicKey(const uint8_t* key_data, size_t key_size);
std::string Base64EncodeBytes(const uint8_t* data, size_t size);
std::string ExtractCrxPublicKeyBase64(const uint8_t* crx_data, size_t crx_size, std::string_view expected_ext_id = {});
std::string InjectManifestKey(std::string_view manifest_json, std::string_view key_b64);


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



std::string NormalizeIdmExtensions(std::string_view raw_csv);
bool ShouldHandoffDownloadToIdm(std::string_view filename, std::string_view url,
                                int64_t total_bytes, int min_size_mb,
                                std::string_view allowed_exts_csv);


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


int ComputeActiveIndexAfterClose(int active_index, int closed_index, int new_count);
int ResolveBookmarkDeleteIndex(std::string_view value, const std::vector<std::string>& urls);
float ComputeSplitRatioFromPointer(float pointer_x, float viewport_left, float viewport_width);
bool ShouldShowZoomPill(double active_zoom, double baseline_zoom);


bool ShouldPersistZoomEvent(bool is_navigating, bool is_loading, bool is_internal,
                            uint64_t now_ms, uint64_t suppress_until_ms);


bool IsSafeArchiveEntryPath(std::string_view entry_path);
bool ValidateZipCentralDirectory(const uint8_t* cd_data, size_t cd_size,
                                 uint32_t expected_entries, std::string* bad_entry_out = nullptr);
bool ValidateZipArchiveBytes(const uint8_t* data, size_t size, std::string* bad_entry_out = nullptr);
bool ValidateZipFilePaths(const std::filesystem::path& zip_path, std::string* bad_entry_out = nullptr);


float ComputeTabStripScrollStep(float current_scroll, float delta, float max_scroll);
size_t SelectLruEvictionIndex(const std::vector<uint64_t>& last_used_stamps);


float ComputeDownloadProgressFraction(int64_t bytes_received, int64_t total_bytes, bool completed);


bool ShouldSuppressPopupReopen(uint64_t now_ms, uint64_t last_closed_ms, uint64_t window_ms = 260);


std::string NormalizeCustomSearchUrl(std::string_view raw_url);
std::string ResolveSearchTemplate(std::string_view engine_id, std::string_view custom_url);
std::string FormatSearchQueryUrl(std::string_view tpl, std::string_view query);
std::string ResolveBangSearchUrl(std::string_view raw_input);
std::string NormalizeAddressInputWithCustom(std::string_view raw_input,
                                            std::string_view engine_id,
                                            std::string_view custom_search_url);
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
inline constexpr int kMaxStartQuickLinks = 16;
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

struct UiRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float Width() const { return right > left ? (right - left) : 0.0f; }
    float Height() const { return bottom > top ? (bottom - top) : 0.0f; }
};

struct StartBottomDockLayout {
    UiRectF dock_outer{};
    UiRectF recent_btn{};
    UiRectF downloads_btn{};
    UiRectF shield_pill{};
    bool show_dock = false;
    bool show_shield = false;
};

std::string FormatShieldPillLabel(bool enabled, int blocked_count, bool compact = false);
StartBottomDockLayout ComputeStartBottomDockLayout(float start_w, float start_h,
                                                   float grid_bottom_y, float scale);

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

StartPageGridLayout ComputeStartPageGridLayout(float vp_w, float area_h, int ql_count,
                                               bool show_add, float scale, int requested_cols);

} // namespace browsebai
