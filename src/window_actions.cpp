#include "browser_window.hpp"
#include <algorithm>

namespace browsebai {

UiPageSnapshot BrowserWindow::BuildSnapshot() const {
    UiPageSnapshot s;
    s.app_version = kAppVersionUtf8;
    s.active_profile = m_profileName;
    s.profiles = m_config.profiles;
    s.search_engine = m_config.search_engine;
    s.custom_search_url = m_config.custom_search_url;
    s.accent_color = ResolveProfileAccentId(m_profileName, m_config.accent_color, m_config.profile_accents);
    s.memory_mode = NormalizeMemoryMode(m_config.memory_mode);
    s.start_bg_preset = NormalizeStartBgPreset(m_config.start_bg_preset);
    s.start_card_style = NormalizeStartCardStyle(m_config.start_card_style);
    s.chrome_theme = NormalizeChromeTheme(m_config.chrome_theme);
    s.chrome_corner_style = NormalizeChromeCornerStyle(m_config.chrome_corner_style);
    s.start_header_style = NormalizeStartHeaderStyle(m_config.start_header_style);
    s.show_start_clock = m_config.show_start_clock;
    s.show_start_quick_links = m_config.show_start_quick_links;
    s.start_wallpaper_path = WideToUtf8(m_config.start_wallpaper_path);
    s.start_grid_cols = NormalizeStartGridCols(m_config.start_grid_cols);
    s.start_wallpaper_dim = NormalizeWallpaperDim(m_config.start_wallpaper_dim);
    const std::wstring& eff_dl = ActiveDownloadDir().empty() ? m_config.custom_download_dir : ActiveDownloadDir();
    s.custom_download_dir = WideToUtf8(eff_dl);
    s.idle_suspend_minutes = m_config.idle_suspend_minutes;
    s.hard_discard_minutes = m_config.hard_discard_minutes;
    s.max_live_tabs = ClampMaxLiveTabs(m_config.max_live_tabs);
    s.heavy_tab_sleep_mb = ClampHeavyTabSleepMb(m_config.heavy_tab_sleep_mb);
    s.autofill_enabled = m_config.autofill_enabled;
    s.password_autosave = m_config.password_autosave;
    s.prefer_dark_web = m_config.prefer_dark_web;
    s.restore_session = m_config.restore_session;
    s.clear_on_exit = m_config.clear_on_exit;
    s.default_zoom = ClampDefaultZoom(m_config.default_zoom);
    for (const auto& [zh, zf] : m_config.zoom_by_host) {
        s.site_zooms.push_back({zh, zf});
    }
    std::sort(s.site_zooms.begin(), s.site_zooms.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    s.auto_detect_extensions = m_config.auto_detect_extensions;
    s.show_bookmarks_bar = (m_config.bookmarks_bar_mode != "hidden");
    s.bookmarks_bar_mode = NormalizeBookmarksBarMode(m_config.bookmarks_bar_mode);
    s.minimal_url_bar = m_config.minimal_url_bar;
    s.show_home_button = m_config.show_home_button;
    s.auto_hide_downloads_btn = m_config.auto_hide_downloads_btn;
    s.ui_sounds_enabled = m_config.ui_sounds_enabled;
    s.vertical_tabs_enabled = m_config.vertical_tabs_enabled;
    s.compact_mode = m_config.compact_mode;
    s.auto_install_updates = m_config.auto_install_updates;
    s.apply_update_on_exit = m_config.apply_update_on_exit;
    s.update_staged_for_exit = m_updateStagedForExit;
    s.seen_block_stories = m_config.seen_block_stories;
    s.seen_block_messages = m_config.seen_block_messages;
    s.seen_block_typing = m_config.seen_block_typing;
    s.youtube_ad_guard = m_config.youtube_ad_guard;
    s.auto_translate_english = m_config.auto_translate_english;
    s.translate_target_lang = NormalizeTranslateLangCode(m_config.translate_target_lang);
s.boost_mode = m_config.boost_mode;
    s.open_tabs = m_tabs ? m_tabs->Tabs().size() : 0;
    s.suspended_tabs = m_tabs ? m_tabs->SuspendedTabCount() : 0;
    s.discarded_tabs = m_tabs ? m_tabs->DiscardedTabCount() : 0;
    s.total_ram_mb = m_cachedRamMb;
    s.open_windows = GetOpenWindowCount();
    if (!m_defaultBrowserQueried) {
        RefreshDefaultBrowserStatusCache();
    }
    s.default_browser_registered = m_cachedDefaultBrowser.registered;
    s.is_default_browser = m_cachedDefaultBrowser.is_default_https || m_cachedDefaultBrowser.is_default_http;
    if (m_tabs) {
        const auto& tabs = m_tabs->Tabs();
        const int ai = m_tabs->ActiveIndex();
        s.task_tabs.reserve(tabs.size());
        for (int ti = 0; ti < static_cast<int>(tabs.size()); ++ti) {
            const auto& t = tabs[static_cast<size_t>(ti)];
            if (!t) continue;
            UiTaskTabEntry te;
            te.tab_index = ti;
            te.tab_id = t->id;
            te.title = WideToUtf8(t->title.empty() ? L"New Tab" : t->title);
            te.host = (!t->is_internal_page && !t->is_native_start)
                ? (!t->cached_page_host.empty() ? t->cached_page_host : ExtractHost(WideToUtf8(t->url)))
                : std::string{};
            te.active = (ti == ai);
            te.is_protected = m_tabs->IsTabProtectedFromSleep(t.get());
            te.suspended = t->is_suspended;
            te.discarded = t->is_discarded;
            te.low_mem = t->low_mem_target;
            te.is_private = t->is_private;
            te.audible = t->is_playing_audio;
            te.ram_mb = t->ram_mb;
            te.renderer_pid = t->renderer_pid;
            s.task_tabs.push_back(std::move(te));
        }
        const auto* active_t = m_tabs->ActiveTab();
        if (active_t && active_t->url == kTasksUrlW) {
            s.processes = m_tabs->CollectProcessList();
        }
    }

    s.quick_links.reserve(m_config.quick_links.size());
    for (const auto& ql : m_config.quick_links) {
        s.quick_links.push_back({WideToUtf8(ql.title), WideToUtf8(ql.url)});
    }
    const auto& bms = ActiveBookmarks();
    s.bookmarks.reserve(bms.size());
    for (const auto& bm : bms) {
        s.bookmarks.push_back({WideToUtf8(bm.title), WideToUtf8(bm.url)});
    }
    const auto& hist = ActiveHistory();
    s.history.reserve(hist.size());
    for (const auto& h : hist) {
        s.history.push_back({WideToUtf8(h.title), WideToUtf8(h.url)});
    }
    s.extensions.reserve(m_cachedExtensions.size());
    for (const auto& e : m_cachedExtensions) {
        const std::string eid = WideToUtf8(e.id);
        const bool is_pinned = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid) != m_config.pinned_extensions.end();
        s.extensions.push_back({eid, WideToUtf8(e.name), e.enabled, is_pinned});
    }
    for (const auto& d : m_detectedExtensions) {
        s.detected_extensions.push_back({d.key, d.name, d.source, WideToUtf8(d.folder_path.wstring())});
    }
    if (m_tabs) {
        for (const auto& d : m_tabs->Downloads()) {
            std::string st = "in_progress";
            if (d->status == DownloadStatus::Paused) st = "paused";
            else if (d->status == DownloadStatus::Completed) st = "completed";
            else if (d->status == DownloadStatus::Interrupted) st = "interrupted";
            s.downloads.push_back({d->id, WideToUtf8(d->filename), WideToUtf8(d->url),
                                   d->bytes_received, d->total_bytes, st, d->speed_bps, d->eta_seconds});
        }
    }
    s.update_status = m_updateInProgress ? WideToUtf8(m_updateStageText) : WideToUtf8(m_lastUpdate.message);
    s.update_available = m_lastUpdate.update_available;
    s.update_in_progress = m_updateInProgress;
    s.update_percent = m_updatePercent;
    for (const auto& [pkey, allow] : m_config.site_permissions) {
        const size_t bar = pkey.find('|');
        std::string host = (bar == std::string::npos) ? pkey : pkey.substr(0, bar);
        std::string kind = (bar == std::string::npos) ? "" : std::string(PermissionKindDisplayName(pkey.substr(bar + 1)));
        s.permissions.push_back({pkey, host, kind, allow});
    }
    s.latest_tag = m_lastUpdate.latest_tag;
    s.banner_notice = WideToUtf8(m_bannerNotice);
    s.settings_cat_target = m_settingsCatTarget;
    s.settings_cat_seq = m_settingsCatSeq;
    if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr) {
        s.active_bookmarked = m_tabs->IsActiveTabBookmarked();
        s.active_bookmarkable = (!tab->is_internal_page && !tab->is_native_start && !tab->url.empty());
        s.active_title = WideToUtf8(tab->title);
        s.active_url = WideToUtf8(tab->url);
        s.active_host = ExtractHost(s.active_url);
        s.active_site_protected = m_tabs->IsActiveSiteProtected();
        s.active_site_translate_rule = GetSiteTranslateRule(s.active_host, m_config.translate_always_sites, m_config.translate_never_sites);
        s.active_zoom_pct = static_cast<int>(std::lround(m_tabs->ActiveZoomFactor() * 100.0));
    }
    s.never_sleep_sites.assign(m_config.never_sleep_sites.begin(), m_config.never_sleep_sites.end());
    std::sort(s.never_sleep_sites.begin(), s.never_sleep_sites.end());
    return s;
}

void BrowserWindow::HandleInternalUiAction(const std::string& action, const std::string& value) {
    if (!m_tabs) return;
    m_bannerNotice.clear();

    if (action == "open_internal") {
        const std::wstring target = Utf8ToWide(value);
        if (target == kExtensionsUrlW) RefreshExtensionsAndMaybeDetect(false);
        if (target == kSettingsUrlW) { RefreshCachedRamMbAsync(); RefreshDefaultBrowserStatusCache(); }
        if (target == kTasksUrlW) { RefreshCachedRamMbAsync(); m_tabs->RefreshTabRamAttributionAsync(); }
        m_tabs->OpenOrFocusInternalTab(target);
        return;
    }
    if (action == "toggle_active_bookmark") {
        m_tabs->ToggleActiveTabBookmark();
        RebuildBookmarkIcons();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "open_ext_popup") {
        const std::wstring eid = Utf8ToWide(value);
        std::wstring ename = eid;
        bool enabled = true;
        for (const auto& e : m_cachedExtensions) {
            if (e.id == eid) { ename = e.name; enabled = e.enabled; break; }
        }
        const auto info = GetCachedExtensionLaunchInfo(eid, ename);
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const auto ext_lay = m_renderer.ComputeLayout(BuildRenderState(), MeasureEditTextHeight());
        POINT anc{rc.right - static_cast<LONG>(std::lround(44.0f * m_renderer.Metrics().scale)),
                  ext_lay.nav_bar_y + ext_lay.nav_bar_h + 4};
        ClientToScreen(m_hwnd, &anc);
        m_tabs->OpenExtensionPopup(m_hInst, anc.x, anc.y, eid, ename, enabled, info.url, m_renderer.Metrics().scale);
        return;
    }
    if (action == "nav") {
        const std::wstring target = Utf8ToWide(value);
        if (target == kExtensionsUrlW) RefreshExtensionsAndMaybeDetect(false);
        m_tabs->NavigateActive(target);
        return;
    }
    if (action == "open_url") { m_tabs->CreateTab(Utf8ToWide(value), true, false); return; }
    if (action == "reopen_tab") { m_tabs->ReopenClosedTab(); return; }
    if (action == "new_tab") { m_tabs->CreateTab(m_config.home_url, true, false); return; }
    if (action == "new_private_tab") { m_tabs->CreateTab(m_config.home_url, true, true); return; }
    if (action == "open_updates") {
        m_tabs->NavigateActive(kSettingsUrlW);
        StartUpdateCheckAsync(true);
        return;
    }
    if (action == "add_quick_link") {
        const size_t tab = value.find('\t');
        if (tab != std::string::npos) {
            std::string title = value.substr(0, tab);
            std::string raw_url = value.substr(tab + 1);
            std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
            m_config.quick_links.push_back({Utf8ToWide(title), Utf8ToWide(url)});
            m_config.quick_links_customized = true;
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "edit_quick_link") {
        const size_t t1 = value.find('\t');
        const size_t t2 = (t1 == std::string::npos) ? std::string::npos : value.find('\t', t1 + 1);
        if (t1 != std::string::npos && t2 != std::string::npos) {
            try {
                const size_t idx = std::stoull(value.substr(0, t1));
                if (idx < m_config.quick_links.size()) {
                    std::string title = value.substr(t1 + 1, t2 - t1 - 1);
                    std::string raw_url = value.substr(t2 + 1);
                    std::string url = NormalizeAddressInputWithCustom(raw_url, m_config.search_engine, m_config.custom_search_url);
                    m_config.quick_links[idx] = {Utf8ToWide(title), Utf8ToWide(url)};
                    m_config.quick_links_customized = true;
                    ScheduleConfigSave();
                    m_tabs->PushSnapshotToInternalTabs();
                }
            } catch (...) {}
        }
        return;
    }
    if (action == "delete_quick_link") {
        try {
            const size_t idx = std::stoull(value);
            if (idx < m_config.quick_links.size()) {
                m_config.quick_links.erase(m_config.quick_links.begin() + static_cast<ptrdiff_t>(idx));
                m_config.quick_links_customized = true;
                ScheduleConfigSave();
                m_tabs->PushSnapshotToInternalTabs();
            }
        } catch (...) {}
        return;
    }
    if (action == "reset_quick_links") {
        m_config.quick_links = DefaultQuickLinks();
        m_config.quick_links_customized = false;
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }

    if (action == "set_accent") {
        const std::string norm_acc = NormalizeAccentId(value);
        if (!m_profileName.empty()) {
            m_config.profile_accents[ToLowerAscii(m_profileName)] = norm_acc;
        } else {
            m_config.accent_color = norm_acc;
        }
        ApplyAccentColor();
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_search") {
        if (ToLowerAscii(Trim(value)) == "custom" && m_config.custom_search_url.empty()) {
            m_bannerNotice = L"Enter and save a Custom Search Engine URL (with %s) below first.";
            ShowToast(m_bannerNotice);
            m_tabs->PushSnapshotToInternalTabs();
            return;
        }
        m_config.search_engine = NormalizeSearchEngineId(value, !m_config.custom_search_url.empty());
        ScheduleConfigSave();
        m_bannerNotice = L"Search engine updated to " + Utf8ToWide(std::string(GetSearchEngineName(m_config.search_engine))) + L".";
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }

    if (action == "set_custom_search") {
        const std::string norm = NormalizeCustomSearchUrl(value);
        if (norm.empty() && !Trim(value).empty()) {
            m_bannerNotice = L"Custom search URL must start with http(s):// and include %s.";
            ShowToast(m_bannerNotice);
        } else {
            m_config.custom_search_url = norm;
            if (!norm.empty()) m_config.search_engine = "custom";
            else if (m_config.search_engine == "custom") m_config.search_engine = "google";
            ScheduleConfigSave();
            m_bannerNotice = norm.empty() ? L"Custom search URL cleared." : L"Custom search engine saved and activated.";
            ShowToast(m_bannerNotice);
        }
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_seen_stories") {
        m_config.seen_block_stories = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncMetaSeenBlockerToTabs();
        ShowToast(m_config.seen_block_stories ? L"Hide Story Seen enabled (IG & FB)." : L"Hide Story Seen disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_seen_messages") {
        m_config.seen_block_messages = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncMetaSeenBlockerToTabs();
        ShowToast(m_config.seen_block_messages ? L"Hide Read Receipts enabled (IG & Messenger)." : L"Hide Read Receipts disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_seen_typing") {
        m_config.seen_block_typing = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncMetaSeenBlockerToTabs();
        ShowToast(m_config.seen_block_typing ? L"Hide Typing Indicator enabled (IG & Messenger)." : L"Hide Typing Indicator disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
if (action == "set_suspend") {
        try { m_config.idle_suspend_minutes = std::stoull(value); } catch (...) {}
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_discard") {
        try { m_config.hard_discard_minutes = std::stoull(value); } catch (...) {}
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_max_live_tabs") {
        try { m_config.max_live_tabs = ClampMaxLiveTabs(static_cast<size_t>(std::stoull(value))); } catch (...) {}
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->EnforceLiveTabCapNow();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_heavy_tab_mb") {
        try { m_config.heavy_tab_sleep_mb = ClampHeavyTabSleepMb(std::stoull(value)); } catch (...) {}
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_autofill") {
        m_config.autofill_enabled = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->ApplyProfilePreferences();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_password_autosave") {
        m_config.password_autosave = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->ApplyProfilePreferences();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "create_profile") {
        const std::string pn = NormalizeProfileName(value);
        if (pn.empty()) {
            ShowToast(L"Enter a valid profile name (letters, numbers, spaces, - _).");
            return;
        }
        const std::string pn_l = ToLowerAscii(pn);
        const bool exists = std::any_of(m_config.profiles.begin(), m_config.profiles.end(),
                                        [&](const std::string& p) { return ToLowerAscii(p) == pn_l; });
        if (!exists && m_config.profiles.size() < 12) {
            m_config.profiles.push_back(pn);
            ScheduleConfigSave();
        }
        LaunchNewWindow(m_config.home_url, false, nullptr, nullptr, &pn);
        m_sounds.Play(UiSoundKind::TabOpen);
        ShowToast(L"Opened isolated profile: " + Utf8ToWide(pn));
        m_tabs->PushSnapshotToInternalTabs(true);
        return;
    }
    if (action == "open_profile") {
        const std::string pn = NormalizeProfileName(value);
        LaunchNewWindow(m_config.home_url, false, nullptr, nullptr, &pn);
        m_sounds.Play(UiSoundKind::TabOpen);
        ShowToast(pn.empty() ? L"Opened Default profile window." : (L"Opened profile: " + Utf8ToWide(pn)));
        return;
    }
    if (action == "delete_profile") {
        const std::string pn = NormalizeProfileName(value);
        if (pn.empty()) return;
        const std::string pn_l = ToLowerAscii(pn);
        std::erase_if(m_config.profiles, [&](const std::string& p) { return ToLowerAscii(p) == pn_l; });
        m_config.profile_accents.erase(pn_l);
        DeleteProfileLocalData(pn);
        if (ToLowerAscii(m_profileName) == pn_l) {
            m_tabs->DeleteCurrentProfile();
        }
        ScheduleConfigSave();
        m_sounds.Play(UiSoundKind::Click);
        ShowToast(L"Removed profile: " + Utf8ToWide(pn));
        m_tabs->PushSnapshotToInternalTabs(true);
        return;
    }
    if (action == "set_memory_mode") {
        m_config.memory_mode = NormalizeMemoryMode(value);
        ScheduleConfigSave();
        if (m_config.memory_mode == "ultralight") {
            if (m_tabs->ActiveExtensionPopupId().empty()) {
                m_tabs->DestroyPooledFlyout();
            }
            m_tabs->EvictStalePooledController(true);
            TrimHostWorkingSet();
            RefreshCachedRamMbAsync();
            m_bannerNotice = L"Memory Mode set to Ultra-Light (standby pools disabled).";
        } else {
            m_bannerNotice = L"Memory Mode set to Balanced.";
        }
        ShowToast(m_bannerNotice);
        m_tabs->PushSnapshotToInternalTabs(true);
        return;
    }
    if (action == "discard_all_bg" || action == "trim_ram_now") {
        const size_t n = m_tabs->DiscardAllBackgroundTabs();
        m_renderer.TrimCaches();
        TrimSharedGpuMemory();
        TrimHostWorkingSet();
        RefreshCachedRamMbAsync();
        m_ramTrimFlash = true;
        if (m_hwnd) {
            SetTimer(m_hwnd, kRamFlashTimerId, 650, nullptr);
            SetTimer(m_hwnd, kRamBurstTimerId, 1500, nullptr);
        }
        m_bannerNotice = n > 0
            ? (L"Discarded " + std::to_wstring(n) + L" background tab(s) and trimmed RAM + GPU caches.")
            : L"Trimmed host RAM and GPU caches.";
        ShowToast(m_bannerNotice);
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_default_zoom") {
        try {
            const int pct = std::clamp(std::stoi(value), 50, 200);
            m_tabs->SetDefaultZoom(static_cast<double>(pct) / 100.0);
            LayoutControls();
            InvalidateAllChrome();
        } catch (...) {}
        return;
    }
    if (action == "clear_site_zoom") {
        m_tabs->ClearSiteZoom(value);
        LayoutControls();
        InvalidateAllChrome();
        return;
    }
    if (action == "clear_site_data") {
        m_tabs->ClearActiveSiteData([this](bool ok) {
            m_bannerNotice = ok ? L"Cleared cookies and storage for this site." : L"Cannot clear data on this page.";
            ShowToast(m_bannerNotice);
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        });
        return;
    }
    if (action == "refresh_tasks") {
        RefreshCachedRamMbAsync();
        m_tabs->RefreshTabRamAttributionAsync();
        m_tabs->PushSnapshotToInternalTabs(true);
        return;
    }
    if (action == "discard_tab") {
        try {
            const int tidx = std::stoi(value);
            if (m_tabs->DiscardTab(tidx)) {
                m_sounds.Play(UiSoundKind::Click);
                ShowToast(L"Tab discarded and RAM reclaimed.");
            }
        } catch (...) {}
        return;
    }
    if (action == "set_site_translate") {
        if (const auto* tab = m_tabs ? m_tabs->ActiveTab() : nullptr; tab && !tab->cached_page_host.empty()) {
            const std::string host = NormalizeProtectedHost(tab->cached_page_host);
            auto erase_from = [&](std::vector<std::string>& vec) {
                vec.erase(std::remove(vec.begin(), vec.end(), host), vec.end());
            };
            erase_from(m_config.translate_always_sites);
            erase_from(m_config.translate_never_sites);
            if (value == "always") {
                m_config.translate_always_sites.push_back(host);
                m_tabs->TranslateActiveTabToEnglish();
                ShowToast(L"Always auto-translate: " + Utf8ToWide(host));
            } else if (value == "never") {
                m_config.translate_never_sites.push_back(host);
                ShowToast(L"Never auto-translate: " + Utf8ToWide(host));
            } else {
                ShowToast(L"Reset translate rule for " + Utf8ToWide(host));
            }
            ScheduleConfigSave();
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "sleep_tab") {
        try {
            if (m_tabs->SleepTab(std::stoi(value))) ShowToast(L"Tab put to sleep to free RAM.");
        } catch (...) {}
        return;
    }
    if (action == "toggle_tab_protect") {
        try {
            const bool prot = m_tabs->ToggleSiteProtectedForTab(std::stoi(value));
            ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management.");
        } catch (...) {}
        return;
    }
    if (action == "close_tab_idx") {
        try {
            m_tabs->CloseTab(std::stoi(value));
            m_tabs->PushSnapshotToInternalTabs(true);
        } catch (...) {}
        return;
    }
    if (action == "kill_process") {
        try {
            const uint32_t pid = static_cast<uint32_t>(std::stoul(value));
            if (m_tabs->TerminateProcessByPid(pid)) {
                ShowToast(L"Ended WebView2 process " + std::to_wstring(pid) + L".");
                RefreshCachedRamMbAsync();
                m_tabs->RefreshTabRamAttributionAsync();
                m_tabs->PushSnapshotToInternalTabs(true);
            }
        } catch (...) {}
        return;
    }
    if (action == "toggle_site_never_sleep") {
        if (m_tabs) {
            const bool prot = m_tabs->ToggleSiteProtectedForTab(m_tabs->ActiveIndex());
            m_sounds.Play(UiSoundKind::Click);
            ShowToast(prot ? L"Site protected from RAM trimming and sleep." : L"Site returned to automatic RAM management.");
        }
        return;
    }
    if (action == "add_never_sleep") {
        const std::string host = NormalizeProtectedHost(value);
        if (!host.empty()) {
            m_config.never_sleep_sites.insert(host);
            m_config.never_sleep_customized = true;
            ScheduleConfigSave();
            ShowToast(L"Protected " + Utf8ToWide(host) + L" from RAM trimming.");
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "remove_never_sleep") {
        const std::string host = NormalizeProtectedHost(value);
        if (!host.empty()) {
            m_config.never_sleep_sites.erase(host);
            m_config.never_sleep_customized = true;
            ScheduleConfigSave();
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
if (action == "open_find_bar") {
        OpenFindBar();
        return;
    }
if (action == "trigger_pip") {
        m_sounds.Play(UiSoundKind::Click);
        m_tabs->TriggerActivePictureInPicture();
        return;
    }
    if (action == "print_page") {
        m_sounds.Play(UiSoundKind::Click);
        m_tabs->ShowPrintDialog();
        return;
    }
    if (action == "translate_active_tab") {
        m_sounds.Play(UiSoundKind::Click);
        m_tabs->TranslateActiveTabToEnglish();
        ShowToast(L"Translating page to " + Utf8ToWide(NormalizeTranslateLangCode(m_config.translate_target_lang)) + L" (click again to restore)...");
        return;
    }
if (action == "set_translate_lang") {
        m_config.translate_target_lang = NormalizeTranslateLangCode(value);
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncAutoTranslateToTabs();
        ShowToast(L"Translation language set to " + Utf8ToWide(m_config.translate_target_lang) + L".");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
if (action == "toggle_yt_ad_guard") {
        m_config.youtube_ad_guard = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncYouTubeAdGuardToTabs();
        ShowToast(m_config.youtube_ad_guard ? L"YouTube Ad Guard enabled." : L"YouTube Ad Guard disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_boost_mode") {
        m_config.boost_mode = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        SetHostEcoQoS(false);
        m_tabs->ApplyBoostMode();
        SyncRamPollTimer();
        InvalidateAllChrome();
        ShowToast(m_config.boost_mode ? L"Boost Mode enabled (HighQoS & fast prewarm)." : L"Boost Mode disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_auto_translate") {
        m_config.auto_translate_english = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncAutoTranslateToTabs();
        ShowToast(m_config.auto_translate_english ? L"Auto-Translate to English enabled." : L"Auto-Translate to English disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_seen_all") {
        const bool on = (value == "1" || value == "true");
        m_config.seen_block_stories = on;
        m_config.seen_block_messages = on;
        m_config.seen_block_typing = on;
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->SyncMetaSeenBlockerToTabs();
        InvalidateAllChrome();
        ShowToast(on ? L"Social Seen Blocker enabled (Stories, Seen & Typing)." : L"Social Seen Blocker disabled.");
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "zoom_out") {
        m_tabs->AdjustZoom(-0.10);
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "zoom_reset") {
        m_tabs->ResetZoom();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "zoom_in") {
        m_tabs->AdjustZoom(0.10);
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
if (action == "jump_tab") {
        try { m_tabs->ActivateTab(std::stoi(value)); } catch (...) {}
        LayoutControls();
        InvalidateAllChrome();
        return;
    }
    if (action == "toggle_tab_mute") {
        try { m_tabs->ToggleTabMute(std::stoi(value)); } catch (...) {}
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_default_browser") {
        const bool ok = RegisterDefaultBrowserUser(true);
        RefreshDefaultBrowserStatusCache();
        m_sounds.Play(UiSoundKind::Click);
        m_bannerNotice = ok
            ? L"Registered BrowseBai for HTTP/HTTPS and .html/.pdf. Select BrowseBai in Windows Default Apps."
            : L"Could not write per-user browser registration keys.";
        ShowToast(m_bannerNotice);
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "unregister_default_browser") {
        UnregisterDefaultBrowserUser();
        RefreshDefaultBrowserStatusCache();
        m_sounds.Play(UiSoundKind::Click);
        m_bannerNotice = L"Removed BrowseBai per-user default browser registration.";
        ShowToast(m_bannerNotice);
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_darkweb") {
        m_config.prefer_dark_web = (value == "1");
        ScheduleConfigSave();
        m_tabs->ApplyProfilePreferences();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_restore") {
        m_config.restore_session = (value == "1");
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_autodetect") {
        m_config.auto_detect_extensions = (value == "1");
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_clear_exit") {
        m_config.clear_on_exit = (value == "1");
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "clear_data_now") {
        m_tabs->ClearBrowsingDataNow([this, alive = m_alive](bool ok) {
            if (!alive->load(std::memory_order_acquire)) return;
            m_bannerNotice = ok ? L"Cleared cookies, cache, DOM storage, and download history."
                                : L"Could not clear browsing data.";
            ShowToast(m_bannerNotice);
            if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        });
        return;
    }
    if (action == "check_update") { StartUpdateCheckAsync(true); return; }
    if (action == "pick_start_wallpaper") {
        const auto img = BrowseOpenImage(m_hwnd);
        if (!img.empty()) {
            m_config.start_wallpaper_path = img.wstring();
            StartWallpaperDecodeAsync();
            m_sounds.Play(UiSoundKind::Notify);
            m_bannerNotice = L"Start Page wallpaper updated: " + img.filename().wstring();
            ScheduleConfigSave();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "set_start_grid_cols") {
        try { m_config.start_grid_cols = NormalizeStartGridCols(std::stoi(value)); } catch (...) { m_config.start_grid_cols = 4; }
        ScheduleConfigSave();
        m_renderer.MarkHitsDirty();
        StartTabAnimTimer();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_wallpaper_dim") {
        m_config.start_wallpaper_dim = NormalizeWallpaperDim(value);
        ScheduleConfigSave();
        if (m_config.start_wallpaper_path.empty()) {
            m_bannerNotice = L"Wallpaper dimmer saved (choose a custom Start Page wallpaper to preview).";
        }
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "clear_start_wallpaper") {
        m_config.start_wallpaper_path.clear();
        StartWallpaperDecodeAsync();
        m_sounds.Play(UiSoundKind::Click);
        m_bannerNotice = L"Cleared custom Start Page wallpaper.";
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "dismiss_banner") {
        m_bannerNotice.clear();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
if (action == "toggle_compact_mode") {
        m_config.compact_mode = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
        ShowToast(m_config.compact_mode ? L"Compact mode enabled." : L"Standard density restored.");
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_vertical_tabs") {
        m_config.vertical_tabs_enabled = (value == "1" || value == "true");
        if (!m_config.vertical_tabs_enabled) ClearVertTabFilter();
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        StartTabAnimTimer();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_start_bg") {
        m_config.start_bg_preset = NormalizeStartBgPreset(value);
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
if (action == "set_start_card_style") {
        m_config.start_card_style = NormalizeStartCardStyle(value);
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_chrome_theme") {
        m_config.chrome_theme = NormalizeChromeTheme(value);
        m_sounds.Play(UiSoundKind::Click);
        ApplyChromeTheme();
        ScheduleConfigSave();
        InvalidateAllChrome();
        if (m_tabs) m_tabs->PushSnapshotToInternalTabs(true);
        return;
    }
    if (action == "set_chrome_corner_style") {
        m_config.chrome_corner_style = NormalizeChromeCornerStyle(value);
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "set_start_header_style") {
        m_config.start_header_style = NormalizeStartHeaderStyle(value);
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_start_clock") {
        m_config.show_start_clock = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_start_ql") {
        m_config.show_start_quick_links = (value == "1" || value == "true");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_ui_sounds") {
        m_config.ui_sounds_enabled = (value == "1" || value == "true");
        m_sounds.SetEnabled(m_config.ui_sounds_enabled);
        if (m_config.ui_sounds_enabled) m_sounds.Play(UiSoundKind::Notify);
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "test_ui_sound") {
        m_sounds.PlayForce(UiSoundKind::Notify);
        return;
    }
    if (action == "set_bmbar_mode") {
        m_config.bookmarks_bar_mode = NormalizeBookmarksBarMode(value);
        m_config.show_bookmarks_bar = (m_config.bookmarks_bar_mode != "hidden");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_minimal_url_bar") {
        m_config.minimal_url_bar = (value == "1");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_home_button") {
        m_config.show_home_button = (value == "1");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_auto_hide_downloads") {
        m_config.auto_hide_downloads_btn = (value == "1");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_bmbar") {
        m_config.show_bookmarks_bar = (value == "1");
        m_config.bookmarks_bar_mode = m_config.show_bookmarks_bar ? "always" : "hidden";
        ScheduleConfigSave();
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_autoupdate") {
        m_config.auto_install_updates = (value == "1");
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "toggle_update_on_exit") {
        m_config.apply_update_on_exit = (value == "1");
        m_sounds.Play(UiSoundKind::Click);
        ScheduleConfigSave();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "apply_update") {
        StartUpdateDownloadAsync();
        return;
    }
    if (action == "delete_bookmark") {
        auto& bms = ActiveBookmarks();
        std::vector<std::string> bm_urls;
        bm_urls.reserve(bms.size());
        for (const auto& bm : bms) {
            bm_urls.push_back(WideToUtf8(bm.url));
        }
        const int idx = ResolveBookmarkDeleteIndex(value, bm_urls);
        if (idx >= 0 && static_cast<size_t>(idx) < bms.size()) {
            bms.erase(bms.begin() + idx);
            SaveActiveBookmarks();
            RebuildBookmarkIcons();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "clear_history") {
        ActiveHistory().clear();
        m_autoPoolDirty = true;
        SaveActiveProfileData();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "refresh_extensions_quiet") {
        RefreshExtensionsAndMaybeDetect(false);
        return;
    }
    if (action == "scan_extensions") {
        m_bannerNotice = L"Scanning PC for extensions...";
        m_tabs->PushSnapshotToInternalTabs();
        RefreshExtensionsAndMaybeDetect(true);
        return;
    }
    if (action == "enable_detected") { try { EnableDetectedAt(std::stoull(value)); } catch (...) {} return; }
    if (action == "disable_detected") { try { DisableDetectedAt(std::stoull(value)); } catch (...) {} return; }
    if (action == "enable_all_detected") {
        auto all = std::move(m_detectedExtensions);
        m_detectedExtensions.clear();
        LayoutControls();
        InvalidateAllChrome();
        for (const auto& ext : all) {
            const auto folder = ext.folder_path;
            m_tabs->InstallExtensionFromFolder(folder, [this, alive = m_alive, folder](bool ok, const std::wstring& msg) {
                if (!alive->load(std::memory_order_acquire)) return;
                m_bannerNotice = msg;
                if (ok) RememberSavedExtensionFolder(folder);
                RefreshExtensionsAndMaybeDetect(false);
            });
        }
        return;
    }
    if (action == "disable_all_detected") {
        for (const auto& ext : m_detectedExtensions) {
            m_config.dismissed_extensions.insert(ext.key);
        }
        m_detectedExtensions.clear();
        ScheduleConfigSave();
        m_bannerNotice = L"Dismissed all detected extensions.";
        LayoutControls();
        InvalidateAllChrome();
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "install_store") {
        const size_t sep = value.find("::");
        const std::string store_str = (sep == std::string::npos) ? "chrome" : value.substr(0, sep);
        const std::string url_or_id = (sep == std::string::npos) ? value : value.substr(sep + 2);
        const ExtensionStoreKind store = (store_str == "edge")
            ? ExtensionStoreKind::EdgeAddons
            : ExtensionStoreKind::ChromeWebStore;

        StartStoreExtensionInstall(url_or_id, store, true);
        return;
    }
    if (action == "install_ext_zip") {
        const auto zip_path = BrowseForPath(m_hwnd, false);
        if (!zip_path.empty()) {
            m_bannerNotice = L"Extracting extension archive in background...";
            m_tabs->PushSnapshotToInternalTabs();
            // Async ZIP extraction so the UI thread never freezes
            GlobalBgWorker().Enqueue([alive = m_alive, hwnd = m_hwnd, zip_path]() {
                if (!alive->load(std::memory_order_acquire)) return;
                PostOwnedMessage(hwnd, WM_APP_STORE_RESULT, std::make_unique<StoreDownloadResult>(UnpackExtensionZipFile(zip_path)), alive);
            });
        }
        return;
    }
    if (action == "install_ext_folder") {
        const auto folder_path = BrowseForPath(m_hwnd, true);
        if (!folder_path.empty()) {
            m_tabs->InstallExtensionFromFolder(folder_path, [this, alive = m_alive, folder_path](bool ok, const std::wstring& msg) {
                if (!alive->load(std::memory_order_acquire)) return;
                m_bannerNotice = msg;
                if (ok) RememberSavedExtensionFolder(folder_path);
                RefreshExtensionsAndMaybeDetect(false);
            });
        }
        return;
    }
    if (action == "toggle_ext") {
        const size_t sep = value.find("::");
        if (sep != std::string::npos) {
            const std::wstring id = Utf8ToWide(value.substr(0, sep));
            const bool enable = (value.substr(sep + 2) == "1");
            m_tabs->SetExtensionEnabledById(id, enable, [this, alive = m_alive](bool, const std::wstring& msg) {
                if (!alive->load(std::memory_order_acquire)) return;
                m_bannerNotice = msg;
                RefreshExtensionsAndMaybeDetect(false);
            });
        }
        return;
    }
    if (action == "pin_ext") {
        const size_t sep = value.find("::");
        if (sep != std::string::npos) {
            const std::string eid = value.substr(0, sep);
            const bool pin = (value.substr(sep + 2) == "1");
            auto it = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), eid);
            if (pin && it == m_config.pinned_extensions.end()) {
                m_config.pinned_extensions.push_back(eid);
            } else if (!pin && it != m_config.pinned_extensions.end()) {
                m_config.pinned_extensions.erase(it);
            }
            ScheduleConfigSave();
            RebuildPinnedExtensionBadges();
            LayoutControls();
            InvalidateAllChrome();
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "remove_ext") {
        const std::wstring target_id_w = Utf8ToWide(value);
        std::string removed_name;
        for (const auto& e : m_cachedExtensions) {
            if (e.id == target_id_w) { removed_name = WideToUtf8(e.name); break; }
        }
        m_tabs->RemoveExtensionById(target_id_w, [this, alive = m_alive, value, target_id_w, removed_name](bool ok, const std::wstring& msg) {
            if (!alive->load(std::memory_order_acquire)) return;
            if (ok) {
                m_config.dismissed_extensions.insert("id:" + ToLowerAscii(value));
                if (!removed_name.empty()) {
                    m_config.dismissed_extensions.insert("name:" + ToLowerAscii(removed_name));
                }
                auto pit = std::find(m_config.pinned_extensions.begin(), m_config.pinned_extensions.end(), value);
                if (pit != m_config.pinned_extensions.end()) m_config.pinned_extensions.erase(pit);
                ForgetSavedExtensionFolder(value, removed_name);
                PurgeStagedExtensionFiles(value, removed_name);
                m_renderer.PruneExtensionIcon(target_id_w);
                ScheduleConfigSave();
            }
            m_bannerNotice = msg;
            RefreshExtensionsAndMaybeDetect(false);
        });
        return;
    }
    if (action == "import_bookmarks") {
        const auto path = BrowseOpenHtml(m_hwnd);
        if (!path.empty()) {
            std::ifstream in(path, std::ios::binary);
            if (in.is_open()) {
                std::ostringstream ss;
                ss << in.rdbuf();
                const auto imported = ImportBookmarksNetscapeHtml(ss.str());
                size_t added = 0;
                auto& bms = ActiveBookmarks();
                for (const auto& item : imported) {
                    const std::wstring wurl = Utf8ToWide(item.url);
                    const bool dup = std::any_of(bms.begin(), bms.end(),
                                                 [&](const BookmarkItem& b) { return b.url == wurl; });
                    if (!dup) {
                        bms.push_back({Utf8ToWide(item.title), wurl});
                        ++added;
                    }
                }
                SaveActiveBookmarks();
                LayoutControls();
                InvalidateAllChrome();
                RebuildBookmarkIcons();
                m_bannerNotice = L"Imported " + std::to_wstring(added) + L" new bookmarks.";
                m_tabs->PushSnapshotToInternalTabs();
            }
        }
        return;
    }
    if (action == "export_bookmarks") {
        const auto path = BrowseSaveHtml(m_hwnd, L"Export BrowseBai Bookmarks", L"BrowseBai-Bookmarks.html");
        if (!path.empty()) {
            const auto& bms = ActiveBookmarks();
            std::vector<BookmarkExportItem> items;
            items.reserve(bms.size());
            for (const auto& b : bms) {
                items.push_back({WideToUtf8(b.title), WideToUtf8(b.url)});
            }
            const std::string html = ExportBookmarksNetscapeHtml(items);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            const bool ok = out.is_open();
            if (ok) out.write(html.data(), static_cast<std::streamsize>(html.size()));
            m_bannerNotice = ok ? (L"Exported " + std::to_wstring(items.size()) + L" bookmarks to HTML.")
                                : L"Failed to export bookmarks file.";
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "dl_retry") {
        try {
            if (m_tabs->RetryDownloadById(std::stoi(value))) ShowToast(L"Retrying download...");
        } catch (...) {}
        return;
    }
    if (action == "pick_download_dir") {
        const auto dir = BrowseSelectFolder(m_hwnd, L"Select Download Folder");
        if (!dir.empty()) {
            ActiveDownloadDir() = dir.wstring();
            SaveActiveProfileData();
            m_bannerNotice = L"Download folder set to: " + dir.filename().wstring();
            ShowToast(m_bannerNotice);
            m_tabs->PushSnapshotToInternalTabs();
        }
        return;
    }
    if (action == "reset_download_dir") {
        ActiveDownloadDir().clear();
        SaveActiveProfileData();
        m_bannerNotice = L"Reset download folder to default.";
        ShowToast(m_bannerNotice);
        m_tabs->PushSnapshotToInternalTabs();
        return;
    }
    if (action == "dl_open") { try { m_tabs->OpenDownloadFileById(std::stoi(value)); } catch (...) {} return; }
    if (action == "dl_pause") { try { m_tabs->ToggleDownloadPauseById(std::stoi(value)); } catch (...) {} return; }
    if (action == "dl_folder") { try { m_tabs->OpenDownloadFolderById(std::stoi(value)); } catch (...) {} return; }
    if (action == "dl_dismiss") {
        try {
            m_tabs->DismissDownloadById(std::stoi(value));
            SyncTaskbarDownloadProgress();
            LayoutControls();
            InvalidateAllChrome();
        } catch (...) {}
        return;
    }
}

void BrowserWindow::OpenQuickSwitcher() {
    if (!m_tabs || m_isFullscreen) return;
    if (m_quickSwitcher.IsVisible()) {
        m_quickSwitcher.Hide();
        return;
    }
    m_appMenu.Hide();
    m_ctxMenu.Hide();
    HideAutocomplete();
    const float sc = m_renderer.Metrics().scale;
    const uint32_t acc = ActiveAccentRgb();

    m_quickSwitcher.Show(
        m_hInst, m_hwnd, sc, acc,
        [this](const std::wstring& q_w, int filter_mode) -> std::vector<QuickSwitcherRow> {
            const std::string q = WideToUtf8(q_w);
            struct Scored { int score; QuickSwitcherRow row; };
            std::vector<Scored> items;
            if (m_tabs && filter_mode != 3) {
                const auto& tabs = m_tabs->Tabs();
                for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
                    const auto& t = tabs[static_cast<size_t>(i)];
                    if (!t) continue;
                    if (filter_mode == 1 && !t->is_playing_audio && !t->is_muted) continue;
                    if (filter_mode == 2 && !t->is_suspended && !t->is_discarded) continue;
                    const std::string tu = WideToUtf8(t->title);
                    const std::string uu = WideToUtf8(t->url);
                    const int sc_v = ScoreQuickSwitcherMatch(q, tu, uu);
                    if (sc_v > 0) {
                        std::wstring bdg = (i == m_tabs->ActiveIndex()) ? L"Active"
                            : (t->is_discarded ? L"Discarded" : (t->is_suspended ? L"Sleeping" : (t->is_playing_audio ? L"Audio" : L"Tab")));
                        items.push_back({sc_v + 40, {t->title.empty() ? L"New Tab" : t->title, t->url, bdg, i, 0}});
                    }
                }
                for (const auto& ot : CollectAllOpenWindowTabs(m_hwnd)) {
                    if (filter_mode == 1 && !ot.is_playing_audio && !ot.is_muted) continue;
                    if (filter_mode == 2 && !ot.is_suspended && !ot.is_discarded) continue;
                    const int sc_v = ScoreQuickSwitcherMatch(q, WideToUtf8(ot.title), WideToUtf8(ot.url));
                    if (sc_v > 0) {
                        std::wstring bdg = ot.profile_name.empty() ? L"Window" : Utf8ToWide(ot.profile_name);
                        items.push_back({sc_v + 32, {ot.title.empty() ? L"New Tab" : ot.title, ot.url, bdg, ot.tab_index, 0, ot.hwnd}});
                    }
                }
                if (filter_mode == 0) {
                    const auto& closed = m_tabs->ClosedTabs();
                    for (int i = static_cast<int>(closed.size()) - 1; i >= 0 && i >= static_cast<int>(closed.size()) - 5; --i) {
                        const std::string uu = WideToUtf8(closed[static_cast<size_t>(i)]);
                        const int sc_v = ScoreQuickSwitcherMatch(q, uu, "recently closed");
                        if (sc_v > 0 && !q.empty()) {
                            items.push_back({sc_v + 15, {L"Reopen: " + closed[static_cast<size_t>(i)], closed[static_cast<size_t>(i)], L"Closed", i, 1}});
                        }
                    }
                }
            }
            if (filter_mode == 0 || filter_mode == 3) {
                const auto& bms = ActiveBookmarks();
                for (int i = 0; i < static_cast<int>(bms.size()); ++i) {
                    const auto& bm = bms[static_cast<size_t>(i)];
                    const int sc_v = ScoreQuickSwitcherMatch(q, WideToUtf8(bm.title), WideToUtf8(bm.url));
                    if (sc_v > 0 && (!q.empty() || filter_mode == 3 || i < 3)) {
                        items.push_back({sc_v + 20, {bm.title.empty() ? bm.url : bm.title, bm.url, L"Bookmark", i, 2}});
                    }
                }
            }
            static const std::pair<const wchar_t*, int> kCmds[] = {
                {L"Toggle Vertical Tabs", 101},
                {L"Toggle Compact Mode", 102},
                {L"New InPrivate Tab", 103},
                {L"Reopen Closed Tab", 104},
                {L"Mute / Unmute Active Tab", 106},
                {L"Protect Active Site (Never Sleep)", 107},
                {L"Open Settings", 108},
                {L"Open Downloads", 109},
                {L"Trim Background Tab RAM Now", 110},
                {L"Open Task Manager (Shift+Esc)", 111},
                {L"Close Duplicate Tabs", 112},
                {L"Toggle Boost Mode (HighQoS)", 119},
            };
            if (filter_mode == 0) {
                for (const auto& [lbl, cid] : kCmds) {
                    const int sc_v = ScoreQuickSwitcherMatch(q, WideToUtf8(lbl), "command action");
                    if (sc_v > 0 && (!q.empty() || cid <= 103)) {
                        items.push_back({sc_v + 10, {lbl, L"Quick Command", L"Command", cid, 3}});
                    }
                }
            }
            std::stable_sort(items.begin(), items.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });
            std::vector<QuickSwitcherRow> out;
            out.reserve(std::min<size_t>(8, items.size()));
            for (size_t i = 0; i < items.size() && out.size() < 8; ++i) {
                out.push_back(std::move(items[i].row));
            }
            return out;
        },
        [this](const QuickSwitcherRow& row) {
            if (!m_tabs) return;
            if (row.kind == 0) {
                if (row.target_hwnd && row.target_hwnd != m_hwnd) {
                    FocusWindowAndTab(row.target_hwnd, row.payload_id);
                    return;
                }
                m_tabs->ActivateTab(row.payload_id);
            } else if (row.kind == 1) {
                m_tabs->CreateTab(row.subtitle, true, false);
            } else if (row.kind == 2 && row.payload_id >= 0 && row.payload_id < static_cast<int>(ActiveBookmarks().size())) {
                m_tabs->CreateTab(ActiveBookmarks()[static_cast<size_t>(row.payload_id)].url, true, false);
            } else if (row.kind == 3) {
                if (row.payload_id == 101) ToggleVerticalTabs();
                else if (row.payload_id == 102) HandleInternalUiAction("toggle_compact_mode", m_config.compact_mode ? "0" : "1");
                else if (row.payload_id == 103) m_tabs->CreateTab(m_config.home_url, true, true);
                else if (row.payload_id == 104) m_tabs->ReopenClosedTab();
                else if (row.payload_id == 106) {
                    if (m_tabs->ActiveIndex() >= 0) m_tabs->ToggleTabMute(m_tabs->ActiveIndex());
                } else if (row.payload_id == 107) {
                    HandleInternalUiAction("toggle_site_never_sleep", "");
                } else if (row.payload_id == 108) {
                    m_tabs->OpenOrFocusInternalTab(kSettingsUrlW);
                } else if (row.payload_id == 109) {
                    m_tabs->OpenOrFocusInternalTab(kDownloadsUrlW);
                } else if (row.payload_id == 110) {
                    HandleInternalUiAction("trim_ram_now", "");
                } else if (row.payload_id == 111) {
                    m_tabs->OpenOrFocusInternalTab(kTasksUrlW);
                } else if (row.payload_id == 112) {
                    const size_t closed_dups = m_tabs->CloseDuplicateTabs();
                    ShowToast(closed_dups > 0 ? (L"Closed " + std::to_wstring(closed_dups) + L" duplicate tab(s).") : L"No duplicate tabs found.");
                } else if (row.payload_id == 119) {
                    HandleInternalUiAction("toggle_boost_mode", m_config.boost_mode ? "0" : "1");
                }
            }
            SetFocus(m_hwnd);
        });
}

} // namespace browsebai
