#pragma once
// bb-internal-rev: 440-leebayouk

#include <cstdint>
#include <filesystem>
#include <memory>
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

struct SavedDownloadItem {
    std::wstring filename;
    std::wstring url;
    std::wstring save_path;
    int64_t total_bytes = 0;
};

struct AppConfig {
    uint64_t idle_suspend_minutes = 10; // 0 = off
    uint64_t hard_discard_minutes = 30; // 0 = off (Stage 2 full controller close)
    size_t max_live_tabs = 10; // 0 = unlimited; LRU auto-discard cap (4..32)
    uint64_t heavy_tab_sleep_mb = 300; // 0 = off; fast-suspend idle bg tabs over threshold
    bool autofill_enabled = true;
    bool password_autosave = false;
    bool prefer_dark_web = true;
    bool restore_session = false;
    bool clear_on_exit = false;
    bool auto_detect_extensions = true;
    bool quick_links_customized = false;
    bool never_sleep_customized = false;
    bool show_bookmarks_bar = false;
    std::string bookmarks_bar_mode = "hidden"; // hidden | newtab | always
    bool minimal_url_bar = true;
    bool show_home_button = true;
    bool auto_hide_downloads_btn = false;
    bool auto_install_updates = true;
    bool apply_update_on_exit = false;
    bool seen_block_stories = false;
    bool seen_block_messages = false;
    bool seen_block_typing = false;
    bool youtube_ad_guard = true;
    bool auto_translate_english = false;
    std::string translate_target_lang = "en";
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
    std::vector<std::string> profiles;
    std::unordered_map<std::string, std::string> profile_accents;
    std::vector<std::string> translate_always_sites;
    std::vector<std::string> translate_never_sites;
};

std::vector<QuickLinkItem> DefaultQuickLinks();
std::unordered_set<std::string> DefaultNeverSleepSites();
std::filesystem::path GetAppDataDir();
std::filesystem::path GetExeDir();
struct ProfileLocalData {
    std::vector<BookmarkItem> bookmarks;
    std::vector<HistoryItem> history;
    std::vector<std::wstring> session_tabs;
    std::wstring custom_download_dir;
};

AppConfig LoadConfig();
uint64_t NextConfigSaveGen() noexcept;
void SaveConfig(const AppConfig& cfg);
void SaveConfigIfLatest(const AppConfig& cfg, uint64_t gen);
ProfileLocalData LoadProfileLocalData(const std::string& profile_name);
std::shared_ptr<ProfileLocalData> GetSharedProfileLocalData(const std::string& profile_name);
uint64_t NextProfileSaveGen(const std::string& profile_name);
void SaveProfileLocalData(const std::string& profile_name, const ProfileLocalData& data);
void SaveProfileLocalDataIfLatest(const std::string& profile_name, const ProfileLocalData& data, uint64_t gen);
void DeleteProfileLocalData(const std::string& profile_name);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace browsebai
