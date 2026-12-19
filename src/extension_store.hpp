#pragma once

#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#include "core_logic.hpp"

namespace browsebai {

struct DetectedExtension {
    std::string key;
    std::string name;
    std::string source;
    std::filesystem::path folder_path;
};

struct StoreDownloadResult {
    bool ok = false;
    std::string extension_id;
    std::filesystem::path unpacked_dir;
    std::wstring message;
};

// Copies an unpacked extension into %LOCALAPPDATA%\BrowseBai\Extensions\staged_<name>
// while stripping Chromium's reserved "_metadata" folder so WebView2 AddBrowserExtension succeeds.
std::filesystem::path FindManifestFolder(const std::filesystem::path& root);
std::filesystem::path LocateExtensionManifestDir(const std::wstring& ext_id, const std::wstring& ext_name = L"");
std::filesystem::path PrepareCleanExtensionFolder(const std::filesystem::path& source_manifest_dir);
StoreDownloadResult UnpackExtensionZipFile(const std::filesystem::path& zip_path);

StoreDownloadResult DownloadExtensionFromStore(const std::string& url_or_id,
                                               ExtensionStoreKind default_store);

void PurgeStagedExtensionFiles(const std::string& ext_id, const std::string& ext_name);
void SyncNativeMessagingHostsToEdge();
struct ExtensionDiskMeta {
    std::wstring display_name;
    bool has_key = false;
    bool found = false;
};
ExtensionDiskMeta ResolveExtensionDiskMetadata(const std::wstring& ext_id, const std::wstring& fallback_name = L"");
ExtensionDiskMeta ResolveFolderExtensionMeta(const std::filesystem::path& folder_path);
struct ExtensionLaunchInfo {
    std::wstring url;
    bool is_popup = false;
};
ExtensionLaunchInfo FindExtensionLaunchInfo(const std::wstring& ext_id, const std::wstring& ext_name);
std::wstring FindExtensionLaunchUrl(const std::wstring& ext_id, const std::wstring& ext_name);
bool LoadExtensionIconPbgra(const std::wstring& ext_id, const std::wstring& ext_name,
                            uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra);
bool LoadCachedFaviconPbgra(const std::string& host,
                            uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra);
void SaveCachedFaviconPbgra(const std::string& host,
                            uint32_t w, uint32_t h, const std::vector<uint8_t>& bgra);
bool LoadQuickLinkFaviconPbgra(const std::string& host,
                               uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_bgra);
std::vector<std::string> FetchWebSearchSuggestions(const std::string& query, size_t max_results = 5);

std::vector<DetectedExtension> ScanLocalExtensions(
    const std::vector<std::wstring>& installed_names_or_ids,
    const std::unordered_set<std::string>& dismissed_keys);

} // namespace browsebai
