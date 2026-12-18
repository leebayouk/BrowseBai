#pragma once
// bb-internal-rev: 100-leebayouk

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace browsebai {

struct BookmarkItem {
    std::wstring title;
    std::wstring url;
};

struct HistoryItem {
    std::wstring title;
    std::wstring url;
};

struct AppConfig {
    bool adblock_enabled = true;
    uint64_t idle_suspend_minutes = 10; // 0 = never suspend
    bool restore_session = true;
    bool clear_on_exit = false;
    bool external_downloader_handoff = false;
    uint64_t total_ads_blocked = 0;
    std::string search_engine = "duckduckgo";
    std::string custom_filter_url;
    std::wstring home_url = L"browsebai://newtab";
    std::unordered_set<std::string> whitelisted_hosts;
    std::vector<BookmarkItem> bookmarks;
    std::vector<HistoryItem> history;
    std::vector<std::wstring> session_tabs;
};

std::filesystem::path GetAppDataDir();
std::filesystem::path GetExeDir();
AppConfig LoadConfig();
void SaveConfig(const AppConfig& cfg);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace browsebai
