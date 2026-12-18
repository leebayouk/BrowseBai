#include "config.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace browsebai {

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::filesystem::path GetAppDataDir() {
    PWSTR path = nullptr;
    std::filesystem::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)) && path) {
        result = std::filesystem::path(path) / L"BrowseBai";
        CoTaskMemFree(path);
    } else {
        result = GetExeDir() / L"Data";
    }
    std::error_code ec;
    std::filesystem::create_directories(result, ec);
    return result;
}

std::filesystem::path GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

AppConfig LoadConfig() {
    AppConfig cfg;
    const auto file = GetAppDataDir() / L"config.ini";
    std::ifstream in(file);
    if (!in.is_open()) {
        return cfg;
    }

    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("adblock=")) {
            cfg.adblock_enabled = (line.substr(8) != "0");
        } else if (line.starts_with("suspend_min=")) {
            try { cfg.idle_suspend_minutes = std::stoull(line.substr(12)); } catch (...) {}
        } else if (line.starts_with("restore_session=")) {
            cfg.restore_session = (line.substr(16) != "0");
        } else if (line.starts_with("clear_on_exit=")) {
            cfg.clear_on_exit = (line.substr(14) == "1");
        } else if (line.starts_with("ext_dl_handoff=")) {
            cfg.external_downloader_handoff = (line.substr(15) == "1");
        } else if (line.starts_with("total_blocked=")) {
            try { cfg.total_ads_blocked = std::stoull(line.substr(14)); } catch (...) {}
        } else if (line.starts_with("search_engine=")) {
            const std::string eng = line.substr(14);
            if (!eng.empty()) cfg.search_engine = eng;
        } else if (line.starts_with("custom_filter_url=")) {
            cfg.custom_filter_url = line.substr(18);
        } else if (line.starts_with("home=")) {
            const auto h = line.substr(5);
            if (!h.empty()) cfg.home_url = Utf8ToWide(h);
        } else if (line.starts_with("allow=")) {
            const std::string host = line.substr(6);
            if (!host.empty()) cfg.whitelisted_hosts.insert(host);
        } else if (line.starts_with("session=")) {
            const auto u = line.substr(8);
            if (!u.empty()) cfg.session_tabs.push_back(Utf8ToWide(u));
        } else if (line.starts_with("bm=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                cfg.bookmarks.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        } else if (line.starts_with("hist=")) {
            const auto body = line.substr(5);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                cfg.history.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        }
    }
    return cfg;
}

void SaveConfig(const AppConfig& cfg) {
    const auto file = GetAppDataDir() / L"config.ini";
    std::ofstream out(file, std::ios::trunc);
    if (!out.is_open()) return;

    out << "adblock=" << (cfg.adblock_enabled ? "1" : "0") << "\n";
    out << "suspend_min=" << cfg.idle_suspend_minutes << "\n";
    out << "restore_session=" << (cfg.restore_session ? "1" : "0") << "\n";
    out << "clear_on_exit=" << (cfg.clear_on_exit ? "1" : "0") << "\n";
    out << "ext_dl_handoff=" << (cfg.external_downloader_handoff ? "1" : "0") << "\n";
    out << "total_blocked=" << cfg.total_ads_blocked << "\n";
    out << "search_engine=" << cfg.search_engine << "\n";
    if (!cfg.custom_filter_url.empty()) {
        out << "custom_filter_url=" << cfg.custom_filter_url << "\n";
    }
    out << "home=" << WideToUtf8(cfg.home_url) << "\n";
    for (const auto& host : cfg.whitelisted_hosts) {
        out << "allow=" << host << "\n";
    }
    for (const auto& st : cfg.session_tabs) {
        out << "session=" << WideToUtf8(st) << "\n";
    }
    for (const auto& bm : cfg.bookmarks) {
        std::string t = WideToUtf8(bm.title);
        std::replace(t.begin(), t.end(), '\t', ' ');
        std::replace(t.begin(), t.end(), '\n', ' ');
        out << "bm=" << t << "\t" << WideToUtf8(bm.url) << "\n";
    }
    const size_t max_hist = 100;
    const size_t start = cfg.history.size() > max_hist ? cfg.history.size() - max_hist : 0;
    for (size_t i = start; i < cfg.history.size(); ++i) {
        std::string t = WideToUtf8(cfg.history[i].title);
        std::replace(t.begin(), t.end(), '\t', ' ');
        std::replace(t.begin(), t.end(), '\n', ' ');
        out << "hist=" << t << "\t" << WideToUtf8(cfg.history[i].url) << "\n";
    }
}

} // namespace browsebai
