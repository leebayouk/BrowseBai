#pragma once
// bb-internal-rev: 130-leebayouk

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
    uint64_t idle_suspend_minutes = 10; // 0 = off
    int tracking_prevention_level = 2;  // 0=Off, 1=Basic, 2=Balanced, 3=Strict
    bool prefer_dark_web = true;
    bool restore_session = true;
    bool clear_on_exit = false;
    bool external_downloader_handoff = false;
    bool auto_detect_extensions = true;
    std::string search_engine = "duckduckgo";
    std::wstring home_url = L"browsebai://newtab";
    std::unordered_set<std::string> dismissed_extensions;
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
