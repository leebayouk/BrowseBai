#include "adblock_engine.hpp"
#include "config.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

namespace browsebai {

namespace {

bool DownloadTextHttps(const std::wstring& host, const std::wstring& path,
                       INTERNET_PORT port, std::string& out_body) {
    out_body.clear();
    HINTERNET hSession = WinHttpOpen(L"BrowseBai/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    bool ok = false;
    if (hRequest) {
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
        DWORD timeout = 15000;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
        WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));

        if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hRequest, nullptr)) {
            DWORD status = 0;
            DWORD status_size = sizeof(status);
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                    const size_t prev = out_body.size();
                    out_body.resize(prev + avail);
                    DWORD read = 0;
                    if (!WinHttpReadData(hRequest, out_body.data() + prev, avail, &read)) {
                        out_body.resize(prev);
                        break;
                    }
                    out_body.resize(prev + read);
                }
                ok = !out_body.empty();
            }
        }
        WinHttpCloseHandle(hRequest);
    }
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool DownloadFullHttpsUrl(const std::wstring& full_url, std::string& out_body) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(full_url.c_str(), 0, 0, &uc)) return false;
    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    return DownloadTextHttps(host, path, uc.nPort, out_body);
}

std::string ReadFileUtf8(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

AdblockEngine::~AdblockEngine() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_handle) {
        browsebai_adblock_destroy(m_handle);
        m_handle = nullptr;
    }
}

bool AdblockEngine::RebuildFromText(const std::string& combined_rules) {
    AdblockHandle* next = browsebai_adblock_create(combined_rules.c_str());
    if (!next) return false;

    const size_t lines = static_cast<size_t>(std::count(combined_rules.begin(), combined_rules.end(), '\n'));
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_handle) {
        browsebai_adblock_destroy(m_handle);
    }
    m_handle = next;
    m_ruleLines.store(lines, std::memory_order_relaxed);
    return true;
}

bool AdblockEngine::LoadFromDisk() {
    std::string combined;
    const auto bundled = GetExeDir() / L"filters" / L"default_filters.txt";
    combined += ReadFileUtf8(bundled);
    combined += "\n";

    const auto user_filters = GetAppDataDir() / L"filters";
    std::error_code ec;
    if (std::filesystem::exists(user_filters, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(user_filters, ec)) {
            if (entry.is_regular_file() && entry.path().extension() == L".txt") {
                combined += ReadFileUtf8(entry.path());
                combined += "\n";
            }
        }
    }
    return RebuildFromText(combined);
}

bool AdblockEngine::SyncOnlineLists(std::wstring& status_out, const std::string& custom_url) {
    struct ListSource {
        const wchar_t* filename;
        const wchar_t* host;
        const wchar_t* path;
    };

    static constexpr ListSource kSources[] = {
        {L"easylist.txt", L"easylist.to", L"/easylist/easylist.txt"},
        {L"easyprivacy.txt", L"easylist.to", L"/easylist/easyprivacy.txt"},
        {L"ubo_filters.txt", L"raw.githubusercontent.com", L"/uBlockOrigin/uAssets/master/filters/filters.txt"},
        {L"ubo_unbreak.txt", L"raw.githubusercontent.com", L"/uBlockOrigin/uAssets/master/filters/unbreak.txt"},
        {L"ubo_badware.txt", L"raw.githubusercontent.com", L"/uBlockOrigin/uAssets/master/filters/badware.txt"},
    };

    const auto dir = GetAppDataDir() / L"filters";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    int total = 5;
    int downloaded = 0;
    for (const auto& src : kSources) {
        std::string body;
        if (DownloadTextHttps(src.host, src.path, INTERNET_DEFAULT_HTTPS_PORT, body)) {
            std::ofstream out(dir / src.filename, std::ios::binary | std::ios::trunc);
            if (out.is_open()) {
                out.write(body.data(), static_cast<std::streamsize>(body.size()));
                ++downloaded;
            }
        }
    }

    if (!custom_url.empty()) {
        ++total;
        std::string body;
        if (DownloadFullHttpsUrl(Utf8ToWide(custom_url), body)) {
            std::ofstream out(dir / L"custom_list.txt", std::ios::binary | std::ios::trunc);
            if (out.is_open()) {
                out.write(body.data(), static_cast<std::streamsize>(body.size()));
                ++downloaded;
            }
        }
    }

    if (downloaded == 0) {
        status_out = L"Filter sync failed (check internet connection).";
        return false;
    }

    LoadFromDisk();
    status_out = L"Updated " + std::to_wstring(downloaded) + L"/" + std::to_wstring(total) +
                 L" filter lists (" + std::to_wstring(LoadedRuleLines()) + L" rules active).";
    return true;
}

BlockCheckResult AdblockEngine::CheckRequest(const std::string& url,
                                             const std::string& source_url,
                                             const std::string& req_type) const {
    BlockCheckResult out;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_handle) return out;

    const auto dec = browsebai_adblock_check(m_handle, url.c_str(), source_url.c_str(), req_type.c_str());
    out.blocked = dec.blocked;
    if (dec.redirect_data_uri) {
        out.redirect_data_uri = dec.redirect_data_uri;
        browsebai_adblock_free_string(dec.redirect_data_uri);
    }
    return out;
}

CosmeticInjection AdblockEngine::GetCosmetics(const std::string& url) const {
    CosmeticInjection out;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_handle) return out;

    const auto res = browsebai_adblock_cosmetic(m_handle, url.c_str());
    out.generichide = res.generichide;
    if (res.hide_css) {
        out.hide_css = res.hide_css;
        browsebai_adblock_free_string(res.hide_css);
    }
    if (res.injected_script) {
        out.injected_script = res.injected_script;
        browsebai_adblock_free_string(res.injected_script);
    }
    return out;
}

} // namespace browsebai
