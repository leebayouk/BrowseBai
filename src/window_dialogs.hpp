#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <string>

namespace browsebai {

struct DefaultBrowserStatus {
    bool registered = false;
    bool is_default_https = false;
    bool is_default_http = false;
};

DefaultBrowserStatus QueryDefaultBrowserStatus();
bool RegisterDefaultBrowserUser(bool open_settings = true);
bool UnregisterDefaultBrowserUser();
std::filesystem::path BrowseForPath(HWND owner, bool pick_folder);
std::filesystem::path BrowseSaveHtml(HWND owner, const wchar_t* title, const wchar_t* default_name);
std::filesystem::path BrowseSaveBackup(HWND owner);
std::filesystem::path BrowseOpenBackup(HWND owner);
std::filesystem::path BrowseOpenHtml(HWND owner);
std::filesystem::path BrowseOpenImage(HWND owner);
std::filesystem::path BrowseSelectFolder(HWND owner, const wchar_t* title);
void SetHostEcoQoS(bool enable);
void TrimHostWorkingSet();
void CopyTextToClipboard(HWND owner, const std::wstring& text);

} // namespace browsebai
