#include "config.hpp"
#include "core_logic.hpp"
#include "chrome_layout.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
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

std::atomic<uint64_t>& ConfigSaveGen() {
    static std::atomic<uint64_t> s_gen{0};
    return s_gen;
}

bool WriteFileDurableAtomic(const std::filesystem::path& tmp, const std::filesystem::path& dst, const std::string& bytes) {
    std::error_code ec;
    HANDLE hf = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;
    const char* ptr = bytes.data();
    size_t remaining = bytes.size();
    bool write_ok = true;
    while (remaining > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(hf, ptr, chunk, &written, nullptr) || written == 0) {
            write_ok = false;
            break;
        }
        ptr += written;
        remaining -= written;
    }
    if (write_ok) {
        FlushFileBuffers(hf);
    }
    CloseHandle(hf);
    if (!write_ok) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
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
        } else if (line.starts_with("max_live_tabs=")) {
            try { cfg.max_live_tabs = ClampMaxLiveTabs(static_cast<size_t>(std::stoull(line.substr(14)))); } catch (...) {}
        } else if (line.starts_with("heavy_tab_sleep_mb=")) {
            try { cfg.heavy_tab_sleep_mb = ClampHeavyTabSleepMb(std::stoull(line.substr(19))); } catch (...) {}
        } else if (line.starts_with("autofill_enabled=")) {
            cfg.autofill_enabled = (line.substr(17) != "0");
        } else if (line.starts_with("password_autosave=")) {
            cfg.password_autosave = (line.substr(18) == "1");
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
            if (cfg.bookmarks_bar_mode == "hidden" && cfg.show_bookmarks_bar) cfg.bookmarks_bar_mode = "always";
        } else if (line.starts_with("bookmarks_bar_mode=")) {
            cfg.bookmarks_bar_mode = NormalizeBookmarksBarMode(line.substr(19));
            cfg.show_bookmarks_bar = (cfg.bookmarks_bar_mode != "hidden");
        } else if (line.starts_with("minimal_url_bar=")) {
            cfg.minimal_url_bar = (line.substr(16) != "0");
        } else if (line.starts_with("show_home_button=")) {
            cfg.show_home_button = (line.substr(17) != "0");
        } else if (line.starts_with("auto_hide_downloads=")) {
            cfg.auto_hide_downloads_btn = (line.substr(20) == "1");
        } else if (line.starts_with("auto_update=")) {
            cfg.auto_install_updates = (line.substr(12) != "0");
        } else if (line.starts_with("update_on_exit=")) {
            cfg.apply_update_on_exit = (line.substr(15) == "1");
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
        } else if (line.starts_with("profile=")) {
            const std::string pn = NormalizeProfileName(line.substr(8));
            if (!pn.empty() && cfg.profiles.size() < 12) {
                const std::string pn_l = ToLowerAscii(pn);
                const bool dup = std::any_of(cfg.profiles.begin(), cfg.profiles.end(),
                                             [&](const std::string& p) { return ToLowerAscii(p) == pn_l; });
                if (!dup) cfg.profiles.push_back(pn);
            }
        } else if (line.starts_with("profile_accent=")) {
            const std::string rest = line.substr(15);
            const size_t eq = rest.find('=');
            if (eq != std::string::npos && eq > 0) {
                const std::string p = ToLowerAscii(NormalizeProfileName(rest.substr(0, eq)));
                if (!p.empty()) cfg.profile_accents[p] = NormalizeAccentId(rest.substr(eq + 1));
            }
        } else if (line.starts_with("tr_always=")) {
            const std::string h = NormalizeProtectedHost(line.substr(10));
            if (!h.empty() && std::find(cfg.translate_always_sites.begin(), cfg.translate_always_sites.end(), h) == cfg.translate_always_sites.end()) {
                cfg.translate_always_sites.push_back(h);
            }
        } else if (line.starts_with("tr_never=")) {
            const std::string h = NormalizeProtectedHost(line.substr(9));
            if (!h.empty() && std::find(cfg.translate_never_sites.begin(), cfg.translate_never_sites.end(), h) == cfg.translate_never_sites.end()) {
                cfg.translate_never_sites.push_back(h);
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

    std::ostringstream out;
    {
        out << "suspend_min=" << ClampIdleMinutes(cfg.idle_suspend_minutes) << "\n";
        out << "hard_discard_min=" << ClampIdleMinutes(cfg.hard_discard_minutes) << "\n";
        out << "max_live_tabs=" << ClampMaxLiveTabs(cfg.max_live_tabs) << "\n";
        out << "heavy_tab_sleep_mb=" << ClampHeavyTabSleepMb(cfg.heavy_tab_sleep_mb) << "\n";
        out << "autofill_enabled=" << (cfg.autofill_enabled ? "1" : "0") << "\n";
        out << "password_autosave=" << (cfg.password_autosave ? "1" : "0") << "\n";
        out << "prefer_dark=" << (cfg.prefer_dark_web ? "1" : "0") << "\n";
        out << "restore_session=" << (cfg.restore_session ? "1" : "0") << "\n";
        out << "clear_on_exit=" << (cfg.clear_on_exit ? "1" : "0") << "\n";
        out << "auto_detect_ext=" << (cfg.auto_detect_extensions ? "1" : "0") << "\n";
        out << "ql_custom=" << (cfg.quick_links_customized ? "1" : "0") << "\n";
        out << "never_sleep_custom=" << (cfg.never_sleep_customized ? "1" : "0") << "\n";
        out << "bookmarks_bar=" << (cfg.show_bookmarks_bar ? "1" : "0") << "\n";
        out << "bookmarks_bar_mode=" << NormalizeBookmarksBarMode(cfg.bookmarks_bar_mode) << "\n";
        out << "minimal_url_bar=" << (cfg.minimal_url_bar ? "1" : "0") << "\n";
        out << "show_home_button=" << (cfg.show_home_button ? "1" : "0") << "\n";
        out << "auto_hide_downloads=" << (cfg.auto_hide_downloads_btn ? "1" : "0") << "\n";
        out << "auto_update=" << (cfg.auto_install_updates ? "1" : "0") << "\n";
        out << "update_on_exit=" << (cfg.apply_update_on_exit ? "1" : "0") << "\n";
        out << "seen_block_stories=" << (cfg.seen_block_stories ? "1" : "0") << "\n";
        out << "seen_block_messages=" << (cfg.seen_block_messages ? "1" : "0") << "\n";
        out << "seen_block_typing=" << (cfg.seen_block_typing ? "1" : "0") << "\n";
        out << "yt_ad_guard=" << (cfg.youtube_ad_guard ? "1" : "0") << "\n";
        out << "auto_translate_en=" << (cfg.auto_translate_english ? "1" : "0") << "\n";
        out << "translate_lang=" << NormalizeTranslateLangCode(cfg.translate_target_lang) << "\n";
        out << "boost_mode=" << (cfg.boost_mode ? "1" : "0") << "\n";
        out << "ui_sounds=" << (cfg.ui_sounds_enabled ? "1" : "0") << "\n";
        out << "vertical_tabs=" << (cfg.vertical_tabs_enabled ? "1" : "0") << "\n";
        out << "sidebar_collapsed=" << (cfg.sidebar_collapsed ? "1" : "0") << "\n";
        out << "compact_ui=" << (cfg.compact_mode ? "1" : "0") << "\n";
        out << "start_bg=" << NormalizeStartBgPreset(cfg.start_bg_preset) << "\n";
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
for (const auto& pf : cfg.profiles) {
            const std::string pn = NormalizeProfileName(pf);
            if (!pn.empty()) out << "profile=" << pn << "\n";
        }
        for (const auto& [pk, acc] : cfg.profile_accents) {
            out << "profile_accent=" << sanitize(pk) << "=" << NormalizeAccentId(acc) << "\n";
        }
        for (const auto& h : cfg.translate_always_sites) {
            out << "tr_always=" << sanitize(h) << "\n";
        }
        for (const auto& h : cfg.translate_never_sites) {
            out << "tr_never=" << sanitize(h) << "\n";
        }
        for (const auto& bm : cfg.bookmarks) {
            out << "bm=" << sanitize(WideToUtf8(bm.title)) << "\t" << sanitize(WideToUtf8(bm.url)) << "\n";
        }
        const size_t max_hist = 150;
        const size_t start = cfg.history.size() > max_hist ? cfg.history.size() - max_hist : 0;
        for (size_t i = start; i < cfg.history.size(); ++i) {
            out << "hist=" << sanitize(WideToUtf8(cfg.history[i].title)) << "\t" << sanitize(WideToUtf8(cfg.history[i].url)) << "\n";
        }
    }
    (void)ec;
    WriteFileDurableAtomic(tmp, dst, out.str());
}

} // namespace

AppConfig LoadConfig() {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    return LoadConfigUnlocked();
}

uint64_t NextConfigSaveGen() noexcept {
    return ConfigSaveGen().fetch_add(1, std::memory_order_acq_rel) + 1;
}

void SaveConfig(const AppConfig& cfg) {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    ConfigSaveGen().fetch_add(1, std::memory_order_acq_rel);
    SaveConfigUnlocked(cfg);
}

void SaveConfigIfLatest(const AppConfig& cfg, uint64_t gen) {
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    if (!ShouldOverwriteConfigGen(gen, ConfigSaveGen().load(std::memory_order_acquire))) {
        return;
    }
    SaveConfigUnlocked(cfg);
}

namespace {
std::unordered_map<std::string, std::shared_ptr<ProfileLocalData>>& SharedProfileStore() {
    static std::unordered_map<std::string, std::shared_ptr<ProfileLocalData>> s_store;
    return s_store;
}
std::unordered_map<std::string, uint64_t>& ProfileSaveGens() {
    static std::unordered_map<std::string, uint64_t> s_gens;
    return s_gens;
}
void SaveProfileLocalDataUnlocked(const std::string& safe, const ProfileLocalData& data) {
    std::error_code ec;
    const auto dir = GetAppDataDir() / L"Profiles" / Utf8ToWide(safe);
    std::filesystem::create_directories(dir, ec);
    const auto tmp = dir / L"profile_data.ini.tmp";
    const auto dst = dir / L"profile_data.ini";
    std::ostringstream out;
    if (!data.custom_download_dir.empty()) {
        out << "download_dir=" << SanitizeConfigValue(Trim(WideToUtf8(data.custom_download_dir))) << "\n";
    }
    for (const auto& st : data.session_tabs) {
        out << "session=" << SanitizeConfigValue(WideToUtf8(st)) << "\n";
    }
    for (const auto& bm : data.bookmarks) {
        out << "bm=" << SanitizeConfigValue(WideToUtf8(bm.title)) << "\t"
            << SanitizeConfigValue(WideToUtf8(bm.url)) << "\n";
    }
    const size_t max_hist = 150;
    const size_t start = data.history.size() > max_hist ? data.history.size() - max_hist : 0;
    for (size_t i = start; i < data.history.size(); ++i) {
        out << "hist=" << SanitizeConfigValue(WideToUtf8(data.history[i].title)) << "\t"
            << SanitizeConfigValue(WideToUtf8(data.history[i].url)) << "\n";
    }
    WriteFileDurableAtomic(tmp, dst, out.str());
}
} // namespace

ProfileLocalData LoadProfileLocalData(const std::string& profile_name) {
    ProfileLocalData data;
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return data;
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    const auto file = GetAppDataDir() / L"Profiles" / Utf8ToWide(safe) / L"profile_data.ini";
    std::ifstream in(file);
    if (!in.is_open()) return data;
    std::string raw_line;
    bool first = true;
    while (std::getline(in, raw_line)) {
        const std::string line(StripConfigLineEndingAndBom(raw_line, first));
        first = false;
        if (line.starts_with("download_dir=")) {
            data.custom_download_dir = Utf8ToWide(Trim(line.substr(13)));
        } else if (line.starts_with("session=")) {
            const auto u = line.substr(8);
            if (!u.empty()) data.session_tabs.push_back(Utf8ToWide(u));
        } else if (line.starts_with("bm=")) {
            const auto body = line.substr(3);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                data.bookmarks.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        } else if (line.starts_with("hist=")) {
            const auto body = line.substr(5);
            const auto tab = body.find('\t');
            if (tab != std::string::npos) {
                data.history.push_back({Utf8ToWide(body.substr(0, tab)), Utf8ToWide(body.substr(tab + 1))});
            }
        }
    }
    return data;
}

std::shared_ptr<ProfileLocalData> GetSharedProfileLocalData(const std::string& profile_name) {
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return nullptr;
    auto& store = SharedProfileStore();
    if (auto it = store.find(safe); it != store.end() && it->second) {
        return it->second;
    }
    auto ptr = std::make_shared<ProfileLocalData>(LoadProfileLocalData(profile_name));
    store[safe] = ptr;
    return ptr;
}

uint64_t NextProfileSaveGen(const std::string& profile_name) {
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return 0;
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    return ++ProfileSaveGens()[safe];
}

void SaveProfileLocalData(const std::string& profile_name, const ProfileLocalData& data) {
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return;
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    ++ProfileSaveGens()[safe];
    SaveProfileLocalDataUnlocked(safe, data);
}

void SaveProfileLocalDataIfLatest(const std::string& profile_name, const ProfileLocalData& data, uint64_t gen) {
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return;
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    const uint64_t latest = ProfileSaveGens()[safe];
    if (!ShouldOverwriteConfigGen(gen, latest)) return;
    SaveProfileLocalDataUnlocked(safe, data);
}

void DeleteProfileLocalData(const std::string& profile_name) {
    const std::string safe = SanitizeProfileFolderName(profile_name);
    if (safe.empty()) return;
    SharedProfileStore().erase(safe);
    std::lock_guard<std::mutex> lk(ConfigIoMutex());
    ++ProfileSaveGens()[safe];
    std::error_code ec;
    std::filesystem::remove_all(GetAppDataDir() / L"Profiles" / Utf8ToWide(safe), ec);
}

} // namespace browsebai
