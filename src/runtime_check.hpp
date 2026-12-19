#pragma once

#include <string>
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

// Pure-logic builders & prompt formatter (tested cross-platform in BrowseBaiTests)
RuntimeScanReport BuildRuntimeScanReport(std::vector<RuntimeDependencyItem> items);
std::string FormatMissingRuntimePrompt(const RuntimeScanReport& report);

#ifdef _WIN32
RuntimeScanReport ScanPcRuntimeDependencies();
bool InstallRuntimeDependencyById(const std::string& dep_id, HWND owner, std::wstring& status_out);
bool PromptAndInstallMissingRuntimes(const RuntimeScanReport& report, HWND owner, std::wstring& summary_out);
#endif

} // namespace browsebai
