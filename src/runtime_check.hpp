#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace browsebai {

struct RuntimeDependencyItem {
    std::string id;
    std::string name;
    std::string detail;
    std::string installer_url;
    std::string fallback_page_url;
    bool installed = false;
    bool critical = true;
};

struct RuntimeScanReport {
    std::vector<RuntimeDependencyItem> items;
    bool all_ok = true;
    int missing_count = 0;
    int missing_critical_count = 0;
};

// Pure-logic builders, validators & formatters (tested cross-platform in BrowseBaiTests)
RuntimeScanReport BuildRuntimeScanReport(std::vector<RuntimeDependencyItem> items);
std::string FormatMissingRuntimePrompt(const RuntimeScanReport& report);
std::string FormatRuntimeVersionTag(std::string_view raw_ver);
bool IsValidPeExecutablePrefix(const uint8_t* data, size_t len);
bool IsAcceptableInstallerExitCode(uint32_t exit_code);
std::string FormatRuntimeDiagnosticsText(const RuntimeScanReport& report,
                                         std::string_view app_version,
                                         uint64_t total_ram_mb);

#ifdef _WIN32
bool HasLocalWebView2LoaderDll();
RuntimeScanReport ScanPcRuntimeDependencies();
bool InstallRuntimeDependencyById(const std::string& dep_id, HWND owner, std::wstring& status_out);
bool InstallMissingRuntimesNow(const RuntimeScanReport& report, HWND owner, std::wstring& summary_out);
bool PromptAndInstallMissingRuntimes(const RuntimeScanReport& report, HWND owner, std::wstring& summary_out);
#endif

} // namespace browsebai
