#include "config.hpp"
#include "core_logic.hpp"
#include "chrome_layout.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <mutex>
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

std::unordered_set<std::string> DefaultNeverSleepSites() {
    return {
        "gemini.google.com",
        "discord.com",
        "music.youtube.com",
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

std::filesystem::path GetExeDir() {
    static const std::filesystem::path s_exeDir = []() {
        std::wstring buf(MAX_PATH, L'\0');
        DWORD len = 0;
        while (true) {
            len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
            if (len == 0) return std::filesystem::path{};
            if (static_cast<size_t>(len) < buf.size() - 1) {
                buf.resize(len);
                break;
            }
            if (buf.size() >= 32768) break;
            buf.resize(buf.size() * 2);
        }
        return std::filesystem::path(buf).parent_path();
    }();
    return s_exeDir;
}

std::filesystem::path GetAppDataDir() {
    static const std::filesystem::path s_appDataDir = []() {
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
    }();
    return s_appDataDir;
}

namespace {
std::mutex& ConfigIoMutex() {
    static std::mutex s_mu;
    return s_mu;
}

AppConfig LoadConfigUnlocked() {
    AppConfig cfg;
    const auto file = GetAppDataDir() / L"config.ini";
    std::ifstream in(file);
    if (!in.is_open()) {
        cfg.quick_links = DefaultQuickLinks();
        cfg.never_sleep_sites = DefaultNeverSleepSites();
        return cfg;
    }

    cfg.bookmarks.reserve(64);
    cfg.history.reserve(150);
    cfg.saved_downloads.reserve(50);
    cfg.quick_links.reserve(8);
    std::string raw_line;
    bool first_line = true;
    while (std::getline(in, raw_line)) {
        const std::string line(StripConfigLineEndingAndBom(raw_line, first_line));
        first_line = false;
        if (line.starts_with("suspend_min=")) {
            try { cfg.idle_suspend_minutes = ClampIdleMinutes(std::stoull(line.substr(12))); } catch (...) {}
        } else if (line.starts_with("hard_discard_min=")) {
            try { cfg.hard_discard_minutes = ClampIdleMinutes(std::stoull(line.substr(17))); } catch (...) {}
        } else if (line.starts_with("prefer_dark=")) {
            cfg.prefer_dark_web = (line.substr(12) != "0");
        } else if (line.starts_with("restore_session=")) {
            cfg.restore_session = (line.substr(16) == "1");
        } else if (line.starts_with("clear_on_exit=")) {
            cfg.clear_on_exit = (line.substr(14) == "1");
        } else if (line.starts_with("auto_detect_ext=")) {
            cfg.auto_detect_extensions = (line.substr(16) != "0");
        } else if (line.starts_with("ql_custom=")) {
            cfg.quick_links_customized = (line.substr(10) == "1");
        } else if (line.starts_with("never_sleep_custom=")) {
            cfg.never_sleep_customized = (line.substr(19) == "1");
        } else if (line.starts_with("bookmarks_bar=")) {
            cfg.show_bookmarks_bar = (line.substr(14) == "1");
        } else if (line.starts_with("auto_update=")) {
            cfg.auto_install_updates = (line.substr(12) != "0");
        } else if (line.starts_with("seen_block_stories=")) {
            cfg.seen_block_stories = (line.substr(19) == "1");
        } else if (line.starts_with("seen_block_messages=")) {
            cfg.seen_block_messages = (line.substr(20) == "1");
        } else if (line.starts_with("seen_block_typing=")) {
            cfg.seen_block_typing = (line.substr(18) == "1");
        } else if (line.starts_with("yt_ad_guard=")) {
            cfg.youtube_ad_guard = (line.substr(12) != "0");
        } else if (line.starts_with("auto_translate_en=")) {
            cfg.auto_translate_english = (line.substr(18) == "1");
        } else if (line.starts_with("translate_lang=")) {
            cfg.translate_target_lang = NormalizeTranslateLangCode(line.substr(15));
        } else if (line.starts_with("mouse_gestures=")) {
            cfg.mouse_gestures = (line.substr(15) != "0");
        } else if (line.starts_with("boost_mode=")) {
            cfg.boost_mode = (line.substr(11) == "1");
        } else if (line.starts_with("ui_sounds=")) {
            cfg.ui_sounds_enabled = (line.substr(10) != "0");
        } else if (line.starts_with("vertical_tabs=")) {
            cfg.vertical_tabs_enabled = (line.substr(14) != "0");
        } else if (line.starts_with("sidebar_collapsed=")) {
            cfg.sidebar_collapsed = (line.substr(18) != "0");
        } else if (line.starts_with("compact_ui=")) {
            cfg.compact_mode = (line.substr(11) == "1" || line.substr(11) == "true");
        } else if (line.starts_with("start_bg=")) {
            cfg.start_bg_preset = NormalizeStartBgPreset(line.substr(9));
        } else if (line.starts_with("snow_intensity=")) {
            cfg.snow_intensity = NormalizeSnowIntensity(line.substr(15));
        } else if (line.starts_with("start_card_style=")) {
            cfg.start_card_style = NormalizeStartCardStyle(line.substr(17));
        } else if (line.starts_with("chrome_theme=")) {
            cfg.chrome_theme = NormalizeChromeTheme(line.substr(13));
        } else if (line.starts_with("chrome_corner_style=")) {
            cfg.chrome_corner_style = NormalizeChromeCornerStyle(line.substr(20));
        } else if (line.starts_with("start_header_style=")) {
            cfg.start_header_style = NormalizeStartHeaderStyle(line.substr(19));
        } else if (line.starts_with("show_start_clock=")) {
            cfg.show_start_clock = (line.substr(17) != "0");
        } else if (line.starts_with("show_start_ql=")) {
            cfg.show_start_quick_links = (line.substr(14) != "0");
        } else if (line.starts_with("start_wallpaper=")) {
            cfg.start_wallpaper_path = Utf8ToWide(Trim(line.substr(16)));
        } else if (line.starts_with("start_grid_cols=")) {
            try { cfg.start_grid_cols = NormalizeStartGridCols(std::stoi(line.substr(16))); } catch (...) {}
        } else if (line.starts_with("start_wallpaper_dim=")) {
            cfg.start_wallpaper_dim = NormalizeWallpaperDim(line.substr(20));
        } else if (line.starts_with("download_dir=")) {
            cfg.custom_download_dir = Utf8ToWide(Trim(line.substr(13)));
        } else if (line.starts_with("dark_site=")) {
            const std::string dom = NormalizeBlockDomain(line.substr(10));
            if (!dom.empty()) cfg.dark_mode_sites.insert(dom);
        } else if (line.starts_with("copy_unlock=")) {
            const std::string dom = NormalizeBlockDomain(line.substr(12));
            if (!dom.empty()) cfg.copy_unlock_sites.insert(dom);
        } else if (line.starts_with("never_sleep=")) {
            const auto h = NormalizeProtectedHost(line.substr(12));
            if (!h.empty()) cfg.never_sleep_sites.insert(h);
        } else if (line.starts_with("search_engine=")) {
            const std::string eng = line.substr(14);
            if (!eng.empty()) cfg.search_engine = eng;
        } else if (line.starts_with("custom_search_url=")) {
            cfg.custom_search_url = NormalizeCustomSearchUrl(line.substr(18));
        } else if (line.starts_with("accent=")) {
            cfg.accent_color = NormalizeAccentId(line.substr(7));
        } else if (line.starts_with("memory_mode=")) {
            cfg.memory_mode = NormalizeMemoryMode(line.substr(12));
        } else if (line.starts_with("last_update_attempt=")) {
            cfg.last_update_attempt_tag = line.substr(20);
        } else if (line.starts_with("dismiss_ext=")) {
            const auto k = line.substr(12);
            if (!k.empty()) cfg.dismissed_extensions.insert(k);
        } else if (line.starts_with("perm=")) {
            const auto body = line.substr(5);
            const auto eq = body.rfind('=');
            if (eq != std::string::npos && eq > 0) {
                cfg.site_permissions[body.substr(0, eq)] = (body.substr(eq + 1) == "allow");
            }
        } else if (line.starts_with("default_zoom=")) {
            try { cfg.default_zoom = ClampDefaultZoom(std::stod(line.substr(13))); } catch (...) {}
        } else if (line.starts_with("zoom=")) {
            const auto body = line.substr(5);
            const auto eq = body.rfind('=');
            if (eq != std::string::npos && eq > 0) {
                try {
                    cfg.zoom_by_host[body.substr(0, eq)] = ClampZoomFactor(std::stod(body.substr(eq + 1)));
                } catch (...) {}
            }
        } else if (line.starts_with("pin_ext=")) {
            const auto id = line.substr(8);
            if (!id.empty() && std::find(cfg.pinned_extensions.begin(), cfg.pinned_extensions.end(), id) == cfg.pinned_extensions.end()) {
                cfg.pinned_extensions.push_back(id);
            }
        } else if (line.starts_with("saved_ext=")) {
            const auto folder = Utf8ToWide(line.substr(10));
            if (!folder.empty() && std::find(cfg.saved_extension_folders.begin(), cfg.saved_extension_folders.end(), folder) == cfg.saved_extension_folders.end()) {
                cfg.saved_extension_folders.push_back(folder);
            }
        } else if (line.starts_with("ql=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                cfg.quick_links.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        } else if (line.starts_with("dl=")) {
            const auto body = line.substr(3);
            const size_t t1 = body.find('\t');
            const size_t t2 = (t1 == std::string::npos) ? std::string::npos : body.find('\t', t1 + 1);
            const size_t t3 = (t2 == std::string::npos) ? std::string::npos : body.find('\t', t2 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos && t3 != std::string::npos) {
                SavedDownloadItem s;
                s.filename = Utf8ToWide(body.substr(0, t1));
                s.url = Utf8ToWide(body.substr(t1 + 1, t2 - t1 - 1));
                s.save_path = Utf8ToWide(body.substr(t2 + 1, t3 - t2 - 1));
                try { s.total_bytes = std::stoll(body.substr(t3 + 1)); } catch (...) {}
                cfg.saved_downloads.push_back(std::move(s));
            }
        } else if (line.starts_with("session=")) {
            const auto u = line.substr(8);
            if (!u.empty()) cfg.session_tabs.push_back(Utf8ToWide(u));
        } else if (line.starts_with("kw=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                const std::string kw = NormalizeSearchKeyword(body.substr(0, tab));
                const std::string tpl = NormalizeCustomSearchUrl(body.substr(tab + 1));
                if (!kw.empty() && !tpl.empty() && cfg.search_keywords.size() < 32) {
                    cfg.search_keywords.push_back({kw, tpl});
                }
            }
        } else if (line.starts_with("rl=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos && cfg.reading_list.size() < 100) {
                cfg.reading_list.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        } else if (line.starts_with("ws=")) {
            const auto rec = ParseWorkspaceLine(line.substr(3));
            if (!rec.name.empty() && !rec.urls.empty() && cfg.workspaces.size() < 12) {
                SavedWorkspace sw;
                sw.name = Utf8ToWide(rec.name);
                for (const auto& u : rec.urls) sw.urls.push_back(Utf8ToWide(u));
                cfg.workspaces.push_back(std::move(sw));
            }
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
    if (!cfg.never_sleep_customized && cfg.never_sleep_sites.empty()) {
        cfg.never_sleep_sites = DefaultNeverSleepSites();
    }
    cfg.home_url = L"browsebai://newtab";
    return cfg;
}

void SaveConfigUnlocked(const AppConfig& cfg) {
    const auto dir = GetAppDataDir();
    const auto tmp = dir / L"config.ini.tmp";
    const auto dst = dir / L"config.ini";
    auto sanitize = [](std::string_view s) { return SanitizeConfigValue(s); };
    std::error_code ec;

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return;

        out << "suspend_min=" << ClampIdleMinutes(cfg.idle_suspend_minutes) << "\n";
        out << "hard_discard_min=" << ClampIdleMinutes(cfg.hard_discard_minutes) << "\n";
        out << "prefer_dark=" << (cfg.prefer_dark_web ? "1" : "0") << "\n";
        out << "restore_session=" << (cfg.restore_session ? "1" : "0") << "\n";
        out << "clear_on_exit=" << (cfg.clear_on_exit ? "1" : "0") << "\n";
        out << "auto_detect_ext=" << (cfg.auto_detect_extensions ? "1" : "0") << "\n";
        out << "ql_custom=" << (cfg.quick_links_customized ? "1" : "0") << "\n";
        out << "never_sleep_custom=" << (cfg.never_sleep_customized ? "1" : "0") << "\n";
        out << "bookmarks_bar=" << (cfg.show_bookmarks_bar ? "1" : "0") << "\n";
        out << "auto_update=" << (cfg.auto_install_updates ? "1" : "0") << "\n";
        out << "seen_block_stories=" << (cfg.seen_block_stories ? "1" : "0") << "\n";
        out << "seen_block_messages=" << (cfg.seen_block_messages ? "1" : "0") << "\n";
        out << "seen_block_typing=" << (cfg.seen_block_typing ? "1" : "0") << "\n";
        out << "yt_ad_guard=" << (cfg.youtube_ad_guard ? "1" : "0") << "\n";
        out << "auto_translate_en=" << (cfg.auto_translate_english ? "1" : "0") << "\n";
        out << "translate_lang=" << NormalizeTranslateLangCode(cfg.translate_target_lang) << "\n";
        out << "mouse_gestures=" << (cfg.mouse_gestures ? "1" : "0") << "\n";
        out << "boost_mode=" << (cfg.boost_mode ? "1" : "0") << "\n";
        out << "ui_sounds=" << (cfg.ui_sounds_enabled ? "1" : "0") << "\n";
        out << "vertical_tabs=" << (cfg.vertical_tabs_enabled ? "1" : "0") << "\n";
        out << "sidebar_collapsed=" << (cfg.sidebar_collapsed ? "1" : "0") << "\n";
        out << "compact_ui=" << (cfg.compact_mode ? "1" : "0") << "\n";
        out << "start_bg=" << NormalizeStartBgPreset(cfg.start_bg_preset) << "\n";
        out << "snow_intensity=" << NormalizeSnowIntensity(cfg.snow_intensity) << "\n";
        out << "start_card_style=" << NormalizeStartCardStyle(cfg.start_card_style) << "\n";
        out << "chrome_theme=" << NormalizeChromeTheme(cfg.chrome_theme) << "\n";
        out << "chrome_corner_style=" << NormalizeChromeCornerStyle(cfg.chrome_corner_style) << "\n";
        out << "start_header_style=" << NormalizeStartHeaderStyle(cfg.start_header_style) << "\n";
        out << "show_start_clock=" << (cfg.show_start_clock ? "1" : "0") << "\n";
        out << "show_start_ql=" << (cfg.show_start_quick_links ? "1" : "0") << "\n";
        out << "start_wallpaper=" << sanitize(Trim(WideToUtf8(cfg.start_wallpaper_path))) << "\n";
        out << "start_grid_cols=" << NormalizeStartGridCols(cfg.start_grid_cols) << "\n";
        out << "start_wallpaper_dim=" << NormalizeWallpaperDim(cfg.start_wallpaper_dim) << "\n";
        out << "download_dir=" << sanitize(Trim(WideToUtf8(cfg.custom_download_dir))) << "\n";
        for (const auto& h : cfg.never_sleep_sites) {
            out << "never_sleep=" << h << "\n";
        }
        for (const auto& dom : cfg.dark_mode_sites) {
            out << "dark_site=" << dom << "\n";
        }
        for (const auto& dom : cfg.copy_unlock_sites) {
            out << "copy_unlock=" << dom << "\n";
        }
        out << "search_engine=" << cfg.search_engine << "\n";
        out << "custom_search_url=" << sanitize(NormalizeCustomSearchUrl(cfg.custom_search_url)) << "\n";
        out << "accent=" << NormalizeAccentId(cfg.accent_color) << "\n";
        out << "memory_mode=" << NormalizeMemoryMode(cfg.memory_mode) << "\n";
        if (!cfg.last_update_attempt_tag.empty()) {
            out << "last_update_attempt=" << sanitize(cfg.last_update_attempt_tag) << "\n";
        }
        out << "home=browsebai://newtab\n";
        for (const auto& k : cfg.dismissed_extensions) {
            out << "dismiss_ext=" << k << "\n";
        }
        for (const auto& [pkey, allow] : cfg.site_permissions) {
            out << "perm=" << pkey << "=" << (allow ? "allow" : "block") << "\n";
        }
        {
            char dz_buf[32]{};
            std::snprintf(dz_buf, sizeof(dz_buf), "%.2f", ClampDefaultZoom(cfg.default_zoom));
            out << "default_zoom=" << dz_buf << "\n";
        }
        for (const auto& [host, z] : cfg.zoom_by_host) {
            char buf[32]{};
            std::snprintf(buf, sizeof(buf), "%.2f", ClampZoomFactor(z));
            out << "zoom=" << host << "=" << buf << "\n";
        }
        for (const auto& id : cfg.pinned_extensions) {
            out << "pin_ext=" << id << "\n";
        }
        for (const auto& folder : cfg.saved_extension_folders) {
            out << "saved_ext=" << sanitize(WideToUtf8(folder)) << "\n";
        }
        for (const auto& ql : cfg.quick_links) {
            out << "ql=" << sanitize(WideToUtf8(ql.title)) << "\t" << sanitize(WideToUtf8(ql.url)) << "\n";
        }
        const size_t max_dl = 50;
        const size_t dl_start = cfg.saved_downloads.size() > max_dl ? cfg.saved_downloads.size() - max_dl : 0;
        for (size_t i = dl_start; i < cfg.saved_downloads.size(); ++i) {
            const auto& d = cfg.saved_downloads[i];
            out << "dl=" << sanitize(WideToUtf8(d.filename)) << "\t"
                << sanitize(WideToUtf8(d.url)) << "\t"
                << sanitize(WideToUtf8(d.save_path)) << "\t" << d.total_bytes << "\n";
        }
        for (const auto& st : cfg.session_tabs) {
            out << "session=" << sanitize(WideToUtf8(st)) << "\n";
        }
        for (const auto& rule : cfg.search_keywords) {
            const std::string kw = NormalizeSearchKeyword(rule.keyword);
            const std::string tpl = NormalizeCustomSearchUrl(rule.url_template);
            if (!kw.empty() && !tpl.empty()) {
                out << "kw=" << kw << "\t" << sanitize(tpl) << "\n";
            }
        }
        for (const auto& rl : cfg.reading_list) {
            out << "rl=" << sanitize(WideToUtf8(rl.title)) << "\t" << sanitize(WideToUtf8(rl.url)) << "\n";
        }
        for (const auto& ws : cfg.workspaces) {
            WorkspaceRecord rec;
            rec.name = WideToUtf8(ws.name);
            for (const auto& u : ws.urls) rec.urls.push_back(WideToUtf8(u));
            const std::string line = SerializeWorkspaceLine(rec);
            if (!line.empty()) out << "ws=" << line << "\n";
        }
        for (const auto& bm : cfg.bookmarks) {
            out << "bm=" << sanitize(WideToUtf8(bm.title)) << "\t" << sanitize(WideToUtf8(bm.url)) << "\n";
        }
        const size_t max_hist = 150;
        const size_t start = cfg.history.size() > max_hist ? cfg.history.size() - max_hist : 0;
        for (size_t i = start; i < cfg.history.size(); ++i) {
            out << "hist=" << sanitize(WideToUtf8(cfg.history[i].title)) << "\t" << sanitize(WideToUtf8(cfg.history[i].url)) << "\n";
        }
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return;
        }
    }

    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
    }
}

} // namespace

AppConfig LoadConfig() {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    return LoadConfigUnlocked();
}

void SaveConfig(const AppConfig& cfg) {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    SaveConfigUnlocked(cfg);
}

bool ExportConfigBackup(const AppConfig& cfg, const std::filesystem::path& dest_path) {
    if (dest_path.empty()) return false;
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    SaveConfigUnlocked(cfg);
    std::error_code ec;
    const auto cfg_path = GetAppDataDir() / L"config.ini";
    if (!std::filesystem::exists(cfg_path, ec)) return false;
    return std::filesystem::copy_file(cfg_path, dest_path, std::filesystem::copy_options::overwrite_existing, ec) && !ec;
}

bool ImportConfigBackup(const std::filesystem::path& src_path, AppConfig& out_cfg) {
    std::error_code ec;
    if (src_path.empty() || !std::filesystem::exists(src_path, ec)) return false;
    const auto fsize = std::filesystem::file_size(src_path, ec);
    if (ec || fsize == 0 || fsize > 8u * 1024u * 1024u) return false;
    std::ifstream in(src_path, std::ios::binary);
    if (!in.is_open()) return false;
    std::string content(static_cast<size_t>(fsize), '\0');
    in.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (!in.good() && !in.eof()) return false;
    if (!IsValidBackupFileContent(content)) return false;

    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    const auto cfg_path = GetAppDataDir() / L"config.ini";
    const auto tmp_path = GetAppDataDir() / L"config.ini.imp";
    std::filesystem::create_directories(cfg_path.parent_path(), ec);
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.close();
        if (!out.good()) {
            std::filesystem::remove(tmp_path, ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp_path.c_str(), cfg_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp_path, ec);
        return false;
    }

    out_cfg = LoadConfigUnlocked();
    return true;
}


std::string LoadScratchpadText() {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    std::error_code ec;
    const auto p = GetAppDataDir() / L"scratchpad.txt";
    const auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0 || sz > 65536u) return {};
    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) return {};
    std::string content(static_cast<size_t>(sz), '\0');
    in.read(content.data(), static_cast<std::streamsize>(content.size()));
    return content;
}

void SaveScratchpadText(const std::string& text_utf8) {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    std::error_code ec;
    const auto dir = GetAppDataDir();
    const auto tmp = dir / L"scratchpad.txt.tmp";
    const auto dst = dir / L"scratchpad.txt";
    const size_t len = std::min<size_t>(text_utf8.size(), 65536u);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return;
        if (len > 0) out.write(text_utf8.data(), static_cast<std::streamsize>(len));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return;
        }
    }
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
    }
}

} // namespace browsebai
