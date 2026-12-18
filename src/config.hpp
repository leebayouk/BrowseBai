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
    uint64_t idle_suspend_minutes = 10;
    std::string search_engine = "duckduckgo";
    std::wstring home_url = L"https://duckduckgo.com/";
    std::unordered_set<std::string> whitelisted_hosts;
    std::vector<BookmarkItem> bookmarks;
    std::vector<HistoryItem> history;
};

std::filesystem::path GetAppDataDir();
std::filesystem::path GetExeDir();
AppConfig LoadConfig();
void SaveConfig(const AppConfig& cfg);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

} // namespace browsebai
