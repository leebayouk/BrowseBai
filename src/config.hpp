#pragma once
// bb-internal-rev: 386-leebayouk

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core_logic.hpp"

namespace browsebai {

struct BookmarkItem {
    std::wstring title;
    std::wstring url;
};

struct HistoryItem {
    std::wstring title;
    std::wstring url;
};

struct QuickLinkItem {
    std::wstring title;
    std::wstring url;
};

struct SavedWorkspace {
    std::wstring name;
    std::vector<std::wstring> urls;
};

struct SavedDownloadItem {
    std::wstring filename;
    std::wstring url;
    std::wstring save_path;
    int64_t total_bytes = 0;
};

struct AppConfig {
    uint64_t idle_suspend_minutes = 10; // 0 = off
    uint64_t hard_discard_minutes = 30; // 0 = off (Stage 2 full controller close)
    bool prefer_dark_web = true;
    bool restore_session = false;
    bool clear_on_exit = false;
    bool auto_detect_extensions = true;
    bool quick_links_customized = false;
    bool never_sleep_customized = false;
    bool show_bookmarks_bar = false;
    bool auto_install_updates = true;
    bool seen_block_stories = false;
    bool seen_block_messages = false;
    bool seen_block_typing = false;
    bool youtube_ad_guard = true;
    bool auto_translate_english = false;
    std::string translate_target_lang = "en";
    bool mouse_gestures = true;
    bool boost_mode = false;
    bool ui_sounds_enabled = true;
    bool vertical_tabs_enabled = false;
    bool sidebar_collapsed = false;
    bool compact_mode = false;
    std::string search_engine = "google";
    std::string custom_search_url;
    std::string accent_color = "cyan";
    std::string memory_mode = "balanced";
    std::string chrome_theme = "oled";
    std::string start_bg_preset = "obsidian";
    std::string snow_intensity = "normal";
    std::string start_card_style = "glass";
    std::string chrome_corner_style = "rounded";
    std::string start_header_style = "logo";
    bool show_start_clock = true;
    bool show_start_quick_links = true;
    std::wstring start_wallpaper_path;
    int start_grid_cols = 4;
    std::string start_wallpaper_dim = "medium";
    std::wstring custom_download_dir;
    std::string last_update_attempt_tag;
    std::wstring home_url = L"browsebai://newtab";
    std::unordered_set<std::string> dismissed_extensions;
    std::unordered_set<std::string> never_sleep_sites;
    std::unordered_set<std::string> dark_mode_sites;
    std::unordered_set<std::string> copy_unlock_sites;
    std::unordered_map<std::string, bool> site_permissions;
    double default_zoom = 1.0;
    std::unordered_map<std::string, double> zoom_by_host;
    std::vector<std::string> pinned_extensions;
    std::vector<std::wstring> saved_extension_folders;
    std::vector<QuickLinkItem> quick_links;
    std::vector<BookmarkItem> bookmarks;
    uint64_t bookmarks_gen = 1;
    std::vector<HistoryItem> history;
    std::vector<SavedDownloadItem> saved_downloads;
    std::vector<std::wstring> session_tabs;
    std::vector<SearchKeywordRule> search_keywords;
    std::vector<BookmarkItem> reading_list;
    std::vector<SavedWorkspace> workspaces;
};

std::vector<QuickLinkItem> DefaultQuickLinks();
std::unordered_set<std::string> DefaultNeverSleepSites();
std::filesystem::path GetAppDataDir();
std::filesystem::path GetExeDir();
AppConfig LoadConfig();
void SaveConfig(const AppConfig& cfg);
bool ExportConfigBackup(const AppConfig& cfg, const std::filesystem::path& dest_path);
bool ImportConfigBackup(const std::filesystem::path& src_path, AppConfig& out_cfg);
std::string LoadScratchpadText();
void SaveScratchpadText(const std::string& text_utf8);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace browsebai
