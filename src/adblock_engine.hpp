#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>

#include "adblock_ffi.h"

namespace browsebai {

struct BlockCheckResult {
    bool blocked = false;
    std::string redirect_data_uri;
};

struct CosmeticInjection {
    std::string hide_css;
    std::string injected_script;
    bool generichide = false;
};

class AdblockEngine {
public:
    AdblockEngine() = default;
    ~AdblockEngine();

    AdblockEngine(const AdblockEngine&) = delete;
    AdblockEngine& operator=(const AdblockEngine&) = delete;

    bool LoadFromDisk();
    bool SyncOnlineLists(std::wstring& status_out, const std::string& custom_url = {});

    BlockCheckResult CheckRequest(const std::string& url,
                                  const std::string& source_url,
                                  const std::string& req_type) const;

    CosmeticInjection GetCosmetics(const std::string& url) const;

    size_t LoadedRuleLines() const { return m_ruleLines.load(std::memory_order_relaxed); }

private:
    bool RebuildFromText(const std::string& combined_rules);

    mutable std::mutex m_mutex;
    AdblockHandle* m_handle = nullptr;
    std::atomic<size_t> m_ruleLines{0};
};

} // namespace browsebai
