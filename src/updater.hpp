#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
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

struct UpdateProgressInfo {
    int percent = 0;         // 0..100
    int64_t bytes_received = 0;
    int64_t total_bytes = 0;
    std::wstring stage_text;
    bool finished = false;
    bool success = false;
    bool needs_relaunch = false;
};

using UpdateProgressCallback = std::function<void(const UpdateProgressInfo&)>;

UpdateCheckResult CheckForGitHubUpdate();

bool ComputeFileSha256Hex(const std::filesystem::path& file_path, std::string& hex_out);
std::wstring ConsumeLastUpdateErrorLog();
bool LaunchUpdatedBrowseBai(uint32_t old_pid);

bool DownloadAndApplyUpdate(const UpdateCheckResult& info,
                            std::wstring& status_out,
                            const UpdateProgressCallback& on_progress = nullptr,
                            bool stage_for_exit_only = false);
bool HasStagedUpdateForExit();
bool ApplyStagedUpdateOnExit();

} // namespace browsebai
