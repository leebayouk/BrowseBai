#pragma once

#include "runtime_check.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace browsebai {

struct UiQuickLinkEntry {
    std::string title;
    std::string url;
};

struct UiBookmarkEntry {
    std::string title;
    std::string url;
};

struct UiHistoryEntry {
    std::string title;
    std::string url;
};

struct UiExtensionEntry {
    std::string id;
    std::string name;
    bool enabled = true;
    bool pinned = false;
};

struct UiDetectedExtensionEntry {
    std::string key;
    std::string name;
    std::string source;
    std::string folder_path;
};

struct UiPermissionEntry {
    std::string key;
    std::string host;
    std::string kind;
    bool allow = false;
};

struct UiMediaTabEntry {
    int tab_index = 0;
    std::string title;
    std::string url;
    bool audible = false;
    bool muted = false;
};

struct UiDownloadEntry {
    int id = 0;
    std::string filename;
    std::string url;
    int64_t bytes_received = 0;
    int64_t total_bytes = 0;
    std::string status;
    double speed_bps = 0.0;
    int64_t eta_seconds = -1;
};

struct UiTaskTabEntry {
    int tab_index = 0;
    int tab_id = 0;
    std::string title;
    std::string host;
    bool active = false;
    bool is_protected = false;
    bool suspended = false;
    bool discarded = false;
    bool is_private = false;
    bool audible = false;
};

struct UiProcessEntry {
    uint32_t pid = 0;
    std::string kind;
    uint64_t ram_mb = 0;
    bool can_kill = false;
};

struct UiPageSnapshot {
    std::string app_version = "3.6.2";
    std::string search_engine = "google";
    std::string custom_search_url;
    std::string accent_color = "cyan";
    std::string memory_mode = "balanced";
    std::string start_bg_preset = "slate";
    std::string start_wallpaper_path;
    int start_grid_cols = 4;
    std::string start_wallpaper_dim = "medium";
    std::string custom_download_dir;
    std::vector<RuntimeDependencyItem> runtime_deps;
    uint64_t idle_suspend_minutes = 10;
    uint64_t hard_discard_minutes = 30;
    int tracking_prevention_level = 2;
    bool prefer_dark_web = true;
    bool restore_session = false;
    bool clear_on_exit = false;
    bool external_downloader_handoff = false;
    int idm_min_size_mb = 5;
    std::string idm_extensions = "zip,rar,7z,exe,msi,iso,mp4,mkv,pdf,bin,tar,gz";
    bool auto_detect_extensions = true;
    bool show_bookmarks_bar = false;
    bool ui_sounds_enabled = true;
    bool vertical_tabs_enabled = false;
    bool compact_mode = false;
    bool auto_install_updates = true;
    bool ad_shield_enabled = true;
    bool strip_tracking_params = true;
    bool cosmetic_hiding_enabled = true;
    bool seen_block_stories = false;
    bool seen_block_messages = false;
    bool seen_block_typing = false;
    size_t open_tabs = 1;
    size_t suspended_tabs = 0;
    size_t discarded_tabs = 0;
    uint64_t total_ram_mb = 0;
    std::vector<UiQuickLinkEntry> quick_links;
    std::vector<UiBookmarkEntry> bookmarks;
    std::vector<UiHistoryEntry> history;
    std::vector<UiExtensionEntry> extensions;
    std::vector<UiDetectedExtensionEntry> detected_extensions;
    std::vector<UiDownloadEntry> downloads;
    std::vector<UiPermissionEntry> permissions;
    std::vector<UiMediaTabEntry> media_tabs;
    std::vector<UiTaskTabEntry> task_tabs;
    std::vector<UiProcessEntry> processes;
    size_t open_windows = 1;
    std::vector<std::string> shield_whitelist;
    std::vector<std::string> custom_ad_domains;
    std::vector<std::string> never_sleep_sites;
    std::string update_status;
    bool update_available = false;
    bool update_in_progress = false;
    int update_percent = 0;
    std::string latest_tag;
    std::string banner_notice;
    std::string settings_cat_target;
    uint64_t settings_cat_seq = 0;
    bool active_bookmarked = false;
    bool active_bookmarkable = false;
    std::string active_title;
    std::string active_url;
    std::string active_host;
    bool active_site_shield_enabled = true;
    bool active_site_dark_mode = false;
    bool active_site_copy_unlock = false;
    bool active_site_protected = false;
    bool default_browser_registered = false;
    bool is_default_browser = false;
    double default_zoom = 1.0;
    std::vector<std::pair<std::string, double>> site_zooms;
    std::vector<std::string> active_blocked_domains;
    int active_blocked_count = 0;
};

std::string SerializeSnapshotJson(const UiPageSnapshot& snap);
std::string BuildInternalPageHtml(std::string_view internal_url, const UiPageSnapshot& snap);
std::string BuildToolbarFlyoutHtml(std::string_view kind, const UiPageSnapshot& snap);

} // namespace browsebai
