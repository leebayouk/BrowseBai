#include "config.hpp"
#include "core_logic.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace browsebai {

std::vector<QuickLinkItem> DefaultQuickLinks() {
    return {
        {L"YouTube", L"https://www.youtube.com/"},
        {L"GitHub", L"https://github.com/leebayouk"},
        {L"Reddit", L"https://www.reddit.com/"},
        {L"Twitch", L"https://www.twitch.tv/"},
        {L"Wikipedia", L"https://en.wikipedia.org/"},
    };
}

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
        cfg.quick_links = DefaultQuickLinks();
        return cfg;
    }

    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("suspend_min=")) {
            try { cfg.idle_suspend_minutes = std::stoull(line.substr(12)); } catch (...) {}
        } else if (line.starts_with("tracking_level=")) {
            try { cfg.tracking_prevention_level = NormalizeTrackingLevel(std::stoi(line.substr(15))); } catch (...) {}
        } else if (line.starts_with("prefer_dark=")) {
            cfg.prefer_dark_web = (line.substr(12) != "0");
        } else if (line.starts_with("restore_session=")) {
            cfg.restore_session = (line.substr(16) == "1");
        } else if (line.starts_with("clear_on_exit=")) {
            cfg.clear_on_exit = (line.substr(14) == "1");
        } else if (line.starts_with("ext_dl_handoff=")) {
            cfg.external_downloader_handoff = (line.substr(15) == "1");
        } else if (line.starts_with("auto_detect_ext=")) {
            cfg.auto_detect_extensions = (line.substr(16) != "0");
        } else if (line.starts_with("ql_custom=")) {
            cfg.quick_links_customized = (line.substr(10) == "1");
        } else if (line.starts_with("bookmarks_bar=")) {
            cfg.show_bookmarks_bar = (line.substr(14) == "1");
        } else if (line.starts_with("auto_update=")) {
            cfg.auto_install_updates = (line.substr(12) != "0");
        } else if (line.starts_with("search_engine=")) {
            const std::string eng = line.substr(14);
            if (!eng.empty()) cfg.search_engine = eng;
        } else if (line.starts_with("dismiss_ext=")) {
            const auto k = line.substr(12);
            if (!k.empty()) cfg.dismissed_extensions.insert(k);
        } else if (line.starts_with("perm=")) {
            const auto body = line.substr(5);
            const auto eq = body.rfind('=');
            if (eq != std::string::npos && eq > 0) {
                cfg.site_permissions[body.substr(0, eq)] = (body.substr(eq + 1) == "allow");
            }
        } else if (line.starts_with("pin_ext=")) {
            const auto id = line.substr(8);
            if (!id.empty() && std::find(cfg.pinned_extensions.begin(), cfg.pinned_extensions.end(), id) == cfg.pinned_extensions.end()) {
                cfg.pinned_extensions.push_back(id);
            }
        } else if (line.starts_with("ql=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                cfg.quick_links.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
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
    if (!cfg.quick_links_customized && cfg.quick_links.empty()) {
        cfg.quick_links = DefaultQuickLinks();
    }
    cfg.home_url = L"browsebai://newtab";
    return cfg;
}

void SaveConfig(const AppConfig& cfg) {
    const auto dir = GetAppDataDir();
    const auto tmp = dir / L"config.ini.tmp";
    const auto dst = dir / L"config.ini";

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return;

        out << "suspend_min=" << cfg.idle_suspend_minutes << "\n";
        out << "tracking_level=" << NormalizeTrackingLevel(cfg.tracking_prevention_level) << "\n";
        out << "prefer_dark=" << (cfg.prefer_dark_web ? "1" : "0") << "\n";
        out << "restore_session=" << (cfg.restore_session ? "1" : "0") << "\n";
        out << "clear_on_exit=" << (cfg.clear_on_exit ? "1" : "0") << "\n";
        out << "ext_dl_handoff=" << (cfg.external_downloader_handoff ? "1" : "0") << "\n";
        out << "auto_detect_ext=" << (cfg.auto_detect_extensions ? "1" : "0") << "\n";
        out << "ql_custom=" << (cfg.quick_links_customized ? "1" : "0") << "\n";
        out << "bookmarks_bar=" << (cfg.show_bookmarks_bar ? "1" : "0") << "\n";
        out << "auto_update=" << (cfg.auto_install_updates ? "1" : "0") << "\n";
        out << "search_engine=" << cfg.search_engine << "\n";
        out << "home=browsebai://newtab\n";
        for (const auto& k : cfg.dismissed_extensions) {
            out << "dismiss_ext=" << k << "\n";
        }
        for (const auto& [pkey, allow] : cfg.site_permissions) {
            out << "perm=" << pkey << "=" << (allow ? "allow" : "block") << "\n";
        }
        for (const auto& id : cfg.pinned_extensions) {
            out << "pin_ext=" << id << "\n";
        }
        for (const auto& ql : cfg.quick_links) {
            std::string t = WideToUtf8(ql.title);
            std::replace(t.begin(), t.end(), '\t', ' ');
            std::replace(t.begin(), t.end(), '\n', ' ');
            out << "ql=" << t << "\t" << WideToUtf8(ql.url) << "\n";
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
        const size_t max_hist = 150;
        const size_t start = cfg.history.size() > max_hist ? cfg.history.size() - max_hist : 0;
        for (size_t i = start; i < cfg.history.size(); ++i) {
            std::string t = WideToUtf8(cfg.history[i].title);
            std::replace(t.begin(), t.end(), '\t', ' ');
            std::replace(t.begin(), t.end(), '\n', ' ');
            out << "hist=" << t << "\t" << WideToUtf8(cfg.history[i].url) << "\n";
        }
        out.flush();
        if (!out.good()) return;
    }

    MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

} // namespace browsebai
