#pragma once

#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#include "core_logic.hpp"

namespace browsebai {

struct DetectedExtension {
    std::string key;       // unique normalized path key
    std::string name;      // human-readable name from manifest.json or folder
    std::string source;    // "BrowseBai", "Edge", "Chrome", or "Brave"
    std::filesystem::path folder_path;
};

struct StoreDownloadResult {
    bool ok = false;
    std::string extension_id;
    std::filesystem::path unpacked_dir;
    std::wstring message;
};

// Downloads a CRX3/CRX2 extension from Chrome Web Store or Microsoft Edge Add-ons,
// strips the CRX header, and extracts it into %LOCALAPPDATA%\BrowseBai\Extensions\<id>.
StoreDownloadResult DownloadExtensionFromStore(const std::string& url_or_id,
                                               ExtensionStoreKind default_store);

// Scans BrowseBai\Extensions and local Edge/Chrome/Brave extension directories for
// manifest.json packages not already dismissed or installed.
std::vector<DetectedExtension> ScanLocalExtensions(
    const std::vector<std::wstring>& installed_names_or_ids,
    const std::unordered_set<std::string>& dismissed_keys);

} // namespace browsebai
