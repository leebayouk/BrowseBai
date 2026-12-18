#pragma once

#include <filesystem>
#include <string>

namespace browsebai {

struct UpdateCheckResult {
    bool checked = false;
    bool update_available = false;
    int http_status = 0;
    std::string latest_tag;
    std::string zip_asset_name;
    std::string zip_download_url;
    std::string sums_download_url;
    std::wstring message;
};

UpdateCheckResult CheckForGitHubUpdate();

bool ComputeFileSha256Hex(const std::filesystem::path& file_path, std::string& hex_out);

bool DownloadAndApplyUpdate(const UpdateCheckResult& info, std::wstring& status_out);

} // namespace browsebai
