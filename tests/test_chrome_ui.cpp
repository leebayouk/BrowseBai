#include <cassert>
#include <cstdlib>
#include <iostream>
#undef assert
#define assert(expr)                                                                                   \
    do {                                                                                               \
        if (!(expr)) {                                                                                 \
            std::cerr << "Test assertion failed at " << __FILE__ << ":" << __LINE__ << ": " #expr "\n"; \
            std::abort();                                                                              \
        }                                                                                              \
    } while (0)
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "core_logic.hpp"
#include "bg_worker.hpp"
#include "internal_pages.hpp"
#include "ui_sounds.hpp"
#include "runtime_check.hpp"
#include "chrome_layout.hpp"

using namespace browsebai;

#include "test_suites.hpp"

void RunChromeUiSuites() {
    // 100. Audit fix: Settings render() re-applies live search filter & runtime rows carry set-row
    {
        UiPageSnapshot sp;
        const std::string st100 = BuildInternalPageHtml(kSettingsUrl, sp);
        assert(st100.find("if(sq && sq.value.trim()) applySettingsFilter();") != std::string::npos);
        assert(st100.find("<div class='row set-row' style='padding:6px 0'>") != std::string::npos);
    }

    
    // 101. v2.5.0: ComputeTabStripScrollStep clamps horizontal scroll chevron steps cleanly
    {
        assert(ComputeTabStripScrollStep(0.0f, -180.0f, 400.0f) == 0.0f);
        assert(ComputeTabStripScrollStep(100.0f, 180.0f, 400.0f) == 280.0f);
        assert(ComputeTabStripScrollStep(300.0f, 180.0f, 400.0f) == 400.0f);
        assert(ComputeTabStripScrollStep(50.0f, 100.0f, 0.0f) == 0.0f);
    }

    // 103. v2.5.0: SelectLruEvictionIndex picks least-recently-used cache slot
    {
        assert(SelectLruEvictionIndex({}) == 0);
        assert(SelectLruEvictionIndex({50, 12, 99, 13}) == 1);
        assert(SelectLruEvictionIndex({10, 20, 30}) == 0);
        assert(SelectLruEvictionIndex({100, 90, 80, 5}) == 3);
    }

    // 104. v2.5.0: Version string bumped to 2.5.0 in UiPageSnapshot & Settings page
    {
        UiPageSnapshot s250;
        assert(s250.app_version == "3.5.3");
        const std::string j250 = SerializeSnapshotJson(s250);
        assert(j250.find("\"app_version\":\"3.5.3\"") != std::string::npos);
    }

    // 106. v2.5.0: All 6 toolbar flyouts still emit clean escJsAttr & render()
    {
        UiPageSnapshot sp;
        for (std::string_view fk : {"bookmarks", "history", "downloads", "extensions", "shield", "media"}) {
            const std::string html = BuildToolbarFlyoutHtml(fk, sp);
            assert(html.find("function escJsAttr(s)") != std::string::npos);
            assert(html.find("render();") != std::string::npos);
        }
    }

    
    // 107. v2.5.1: ComputeDownloadProgressFraction handles active, indeterminate, completed, and overflow bounds
    {
        assert(ComputeDownloadProgressFraction(0, 0, true) == 1.0f);
        assert(std::abs(ComputeDownloadProgressFraction(500, 1000, false) - 0.5f) < 0.001f);
        assert(ComputeDownloadProgressFraction(1500, 1000, false) == 1.0f);
        assert(ComputeDownloadProgressFraction(0, 1000, false) == 0.0f);
        assert(ComputeDownloadProgressFraction(1024, 0, false) > 0.1f);
    }

    // 108. v2.5.1: Bottom download bar removed (bottom_h == 0 when has_download_bar=false)
    {
        ChromeLayoutInput in;
        in.width = 1280; in.height = 800; in.scale = 1.0f;
        in.has_download_bar = false;
        const auto r = ComputeChromeLayout(in);
        assert(r.bottom_h == 0);
        assert(r.viewport.bottom == 800.0f);
    }

    
    // 109. v2.5.2: ShouldSuppressPopupReopen prevents WA_INACTIVE + WM_LBUTTONUP double-toggle bounce
    {
        assert(!ShouldSuppressPopupReopen(1000, 0, 260));
        assert(ShouldSuppressPopupReopen(1000, 1000, 260));
        assert(ShouldSuppressPopupReopen(1150, 1000, 260));
        assert(ShouldSuppressPopupReopen(1260, 1000, 260));
        assert(!ShouldSuppressPopupReopen(1261, 1000, 260));
        assert(!ShouldSuppressPopupReopen(900, 1000, 260));
    }

    // 110. v2.5.2: Removed features (Workspaces, Tasks, Reader Mode, Mute All, Sleep Background) are absent from UI
    {
        UiPageSnapshot sp;
        const std::string st252 = BuildInternalPageHtml(kSettingsUrl, sp);
        assert(st252.find("browsebai://tasks") != std::string::npos);
        assert(st252.find("switch_workspace") == std::string::npos);
        assert(st252.find("sleep_trim_ram") == std::string::npos);
        const std::string sh252 = BuildToolbarFlyoutHtml("shield", sp);
        assert(sh252.find("toggle_reader_mode") == std::string::npos);
        const std::string me252 = BuildToolbarFlyoutHtml("media", sp);
        assert(me252.find("toggle_mute_all") == std::string::npos);
        assert(me252.find("sleep_trim_ram") == std::string::npos);
    }

    
    // 111. v2.6.0: Standard horizontal chrome height parity (34 + 38 = 72px at 100%, 90px at 125%, 108px at 150%)
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            ChromeLayoutInput in;
            in.width = 1280; in.height = 800; in.scale = sc;
            in.vertical_tabs_enabled = false;
            in.compact_mode = false;
            const auto r = ComputeChromeLayout(in);
            assert(r.tab_bar_h == static_cast<int>(std::lround(34.0f * sc)));
            assert(r.nav_bar_h == static_cast<int>(std::lround(38.0f * sc)));
            assert(r.top_total_h == r.tab_bar_h + r.nav_bar_h);
            assert(r.rail_top_y == r.top_total_h);
        }
    }

    // 112. v2.6.0: Compact horizontal & vertical chrome heights stay strictly aligned with viewport.top
    {
        ChromeLayoutInput h_cmp;
        h_cmp.width = 1280; h_cmp.height = 800; h_cmp.scale = 1.0f;
        h_cmp.compact_mode = true;
        const auto hr = ComputeChromeLayout(h_cmp);
        assert(hr.tab_bar_h == 30 && hr.nav_bar_h == 34 && hr.top_total_h == 64);
        assert(hr.viewport.top == 64.0f);

        ChromeLayoutInput v_cmp = h_cmp;
        v_cmp.vertical_tabs_enabled = true;
        v_cmp.sidebar_width_px = 196;
        const auto vr = ComputeChromeLayout(v_cmp);
        assert(vr.tab_bar_h == 0 && vr.nav_bar_h == 36 && vr.rail_top_y == 36);
        assert(vr.viewport.top == 36.0f && vr.viewport.left == 196.0f);
    }

    // 113. v2.6.0: Popup toggle bounce suppression handles exact boundary timestamps and clock safety
    {
        assert(!ShouldSuppressPopupReopen(0, 0, 260));
        assert(ShouldSuppressPopupReopen(5000, 4740, 260));
        assert(!ShouldSuppressPopupReopen(5001, 4740, 260));
        assert(ShouldSuppressPopupReopen(5000, 4820, 180));
        assert(!ShouldSuppressPopupReopen(5001, 4820, 180));
    }

    // 114. v2.6.0: Download icon progress fraction never returns NaN or out-of-range values
    {
        for (int64_t r : {-10LL, 0LL, 1LL, 250LL, 1000LL, 5000LL}) {
            for (int64_t t : {-5LL, 0LL, 1000LL}) {
                const float f = ComputeDownloadProgressFraction(r, t, false);
                assert(std::isfinite(f) && f >= 0.0f && f <= 1.0f);
            }
        }
    }

    
    // 115. v2.7.0: NormalizeCustomSearchUrl & FormatSearchQueryUrl & ResolveSearchTemplate
    {
        assert(NormalizeCustomSearchUrl("https://kagi.com/search?q=%s") == "https://kagi.com/search?q=%s");
        assert(NormalizeCustomSearchUrl("  http://localhost:8080/s?q=%s  ") == "http://localhost:8080/s?q=%s");
        assert(NormalizeCustomSearchUrl("https://example.com/no-placeholder").empty());
        assert(NormalizeCustomSearchUrl("javascript:alert(%s)").empty());
        assert(NormalizeCustomSearchUrl("https://a.com/?q=%s\n").empty());
        assert(ResolveSearchTemplate("custom", "https://kagi.com/search?q=%s") == "https://kagi.com/search?q=%s");
        assert(ResolveSearchTemplate("custom", "invalid") == "https://www.google.com/search?q=");
        assert(FormatSearchQueryUrl("https://kagi.com/search?q=%s&lang=en", "c++ 20") == "https://kagi.com/search?q=c%2B%2B+20&lang=en");
        assert(GetSearchEngineName("custom") == "Custom");
    }

    // 116. v2.7.0: @ Search Shortcuts (ResolveBangSearchUrl & NormalizeAddressInputWithCustom)
    {
        assert(ResolveBangSearchUrl("@yt lofi beats") == "https://www.youtube.com/results?search_query=lofi+beats");
        assert(ResolveBangSearchUrl("@gh BrowseBai") == "https://github.com/search?q=BrowseBai");
        assert(ResolveBangSearchUrl("@rd valorant") == "https://www.reddit.com/search/?q=valorant");
        assert(ResolveBangSearchUrl("@w Direct2D") == "https://en.wikipedia.org/wiki/Special:Search?search=Direct2D");
        assert(ResolveBangSearchUrl("@unknown query").empty());
        assert(ResolveBangSearchUrl("@yt ").empty());
        assert(NormalizeAddressInputWithCustom("@gh webview2", "google", "") == "https://github.com/search?q=webview2");
        assert(NormalizeAddressInputWithCustom("hello world", "custom", "https://kagi.com/search?q=%s") == "https://kagi.com/search?q=hello+world");
        assert(NormalizeAddressInputWithCustom("github.com", "custom", "https://kagi.com/search?q=%s") == "https://github.com");
    }

    // 117. v2.7.0: FindInlineAutocompleteUrl returns clean prefix-matched domain completion
    {
        std::vector<AutocompleteCandidate> cands = {
            {"GitHub", "https://github.com/leebayouk/BrowseBai", true, -1},
            {"YouTube", "https://www.youtube.com/", false, -1},
        };
        assert(FindInlineAutocompleteUrl("git", cands) == "github.com");
        assert(FindInlineAutocompleteUrl("github.com/lee", cands) == "github.com/leebayouk/BrowseBai");
        assert(FindInlineAutocompleteUrl("you", cands) == "youtube.com");
        assert(FindInlineAutocompleteUrl("g", cands).empty());
        assert(FindInlineAutocompleteUrl("@yt", cands).empty());
        assert(FindInlineAutocompleteUrl("git hub", cands).empty());
    }

    // 118. v2.7.0: Unified Omnibox Pill places bookmark_btn & zoom_pill strictly inside url_pill
    {
        ChromeLayoutInput in;
        in.width = 1280; in.height = 800; in.scale = 1.0f;
        in.show_zoom_pill = true;
        const auto r = ComputeChromeLayout(in);
        assert(r.bookmark_btn.left >= r.url_pill.left && r.bookmark_btn.right <= r.url_pill.right);
        assert(r.zoom_pill.left >= r.url_pill.left && r.zoom_pill.right <= r.bookmark_btn.left);
        assert(r.url_edit.right <= r.zoom_pill.left);
        assert(r.url_pill.right <= r.toolbar_divider_x);
    }

    // 119. v2.7.0: IsSameOriginHost fast-path check & ClampReorderIndex safety
    {
        assert(IsSameOriginHost("https://github.com/assets/app.js", "github.com"));
        assert(IsSameOriginHost("https://www.github.com/api", "github.com"));
        assert(!IsSameOriginHost("https://doubleclick.net/ad.js", "github.com"));
        assert(!IsSameOriginHost("https://github.com/a", ""));
        assert(ClampReorderIndex(0, 0) == -1);
        assert(ClampReorderIndex(5, -2) == 0);
        assert(ClampReorderIndex(5, 99) == 4);
        assert(ClampReorderIndex(5, 2) == 2);
    }

    // 120. v2.7.0: IsValidBackupFileContent validates portable backup files
    {
        assert(IsValidBackupFileContent("search_engine=google\naccent_color=cyan\n"));
        assert(IsValidBackupFileContent("bookmark=GitHub\thttps://github.com\r\n"));
        assert(!IsValidBackupFileContent(""));
        assert(!IsValidBackupFileContent("<html>not a backup</html>"));
    }

    // 121. v2.7.0: Settings page & JSON expose custom_search_url, strip_tracking_params, and Backup/Restore actions
    {
        UiPageSnapshot s270;
        s270.search_engine = "custom";
        s270.custom_search_url = "https://kagi.com/search?q=%s";
        s270.strip_tracking_params = true;
        const std::string j270 = SerializeSnapshotJson(s270);
        assert(j270.find("\"custom_search_url\":\"https://kagi.com/search?q=%s\"") != std::string::npos);
        assert(j270.find("\"strip_tracking_params\":true") != std::string::npos);
        const std::string st270 = BuildInternalPageHtml(kSettingsUrl, s270);
        assert(st270.find("set_custom_search") != std::string::npos);
        assert(st270.find("toggle_strip_tracking") != std::string::npos);
        assert(st270.find("export_backup") != std::string::npos);
        assert(st270.find("import_backup") != std::string::npos);
    }

    // 122. v2.7.0: Unified Omnibox stays valid on narrow vertical+compact windows with Zoom pill active
    {
        ChromeLayoutInput in;
        in.width = 480; in.height = 600; in.scale = 1.0f;
        in.vertical_tabs_enabled = true;
        in.compact_mode = true;
        in.show_zoom_pill = true;
        in.blocked_count = 9;
        in.pinned_ext_count = 4;
        const auto r = ComputeChromeLayout(in);
        assert(r.url_pill.right <= r.toolbar_divider_x);
        assert(r.url_edit.left >= r.url_pill.left);
        assert(r.url_edit.right <= r.url_pill.right);
        assert(r.bookmark_btn.right <= r.url_pill.right);
    }

    
    // 123. v2.7.1: FindInlineAutocompleteUrl never traps trailing spaces or multi-word searches
    {
        std::vector<AutocompleteCandidate> cands = {
            {"GitHub", "https://github.com/leebayouk/BrowseBai", true, -1},
        };
        assert(FindInlineAutocompleteUrl("git ", cands).empty());
        assert(FindInlineAutocompleteUrl("git\t", cands).empty());
        assert(FindInlineAutocompleteUrl("git status", cands).empty());
        assert(FindInlineAutocompleteUrl("github.com", cands).empty()); // exact match = no suffix
    }

    // 124. v2.7.1: StripTrackingParams preserves normal query params while removing trackers
    {
        assert(StripTrackingParams("https://example.com/watch?v=abc&utm_source=x&fbclid=123") == "https://example.com/watch?v=abc");
        assert(StripTrackingParams("https://example.com/auth?code=999&state=xyz") == "https://example.com/auth?code=999&state=xyz");
    }

    // 125. v2.7.1: ClampReorderIndex stays strictly in-bounds during fast bookmark drags
    {
        assert(ClampReorderIndex(1, 0) == 0);
        assert(ClampReorderIndex(1, 5) == 0);
        assert(ClampReorderIndex(4, 3) == 3);
    }

    
    // 126. v2.7.2: ClampTabDragTargetIndex keeps pinned tabs in pinned range and normal tabs in normal range
    {
        assert(ClampTabDragTargetIndex(0, 3, 5, 2, true) == 1);   // pinned cannot cross into normal
        assert(ClampTabDragTargetIndex(1, 0, 5, 2, true) == 0);   // pinned moves within pinned
        assert(ClampTabDragTargetIndex(3, 0, 5, 2, false) == 2);  // normal cannot cross into pinned
        assert(ClampTabDragTargetIndex(2, 4, 5, 2, false) == 4);  // normal moves within normal
        assert(ClampTabDragTargetIndex(0, 0, 1, 0, false) == -1); // single tab cannot reorder
    }

    
    // 127. v2.7.3: ComputeDraggedTabX tracks pointer 1:1 and clamps inside tab strip bounds
    {
        assert(ComputeDraggedTabX(250.0f, 40.0f, 8.0f, 900.0f) == 210.0f);
        assert(ComputeDraggedTabX(10.0f, 40.0f, 8.0f, 900.0f) == 8.0f);
        assert(ComputeDraggedTabX(1100.0f, 40.0f, 8.0f, 900.0f) == 900.0f);
        assert(ComputeDraggedTabX(100.0f, 20.0f, 50.0f, 20.0f) == 50.0f);
    }

    
    // 128. v2.7.4: StepSmoothPercent eases smoothly without overshoot and snaps cleanly
    {
        float p = 0.0f;
        const float p1 = StepSmoothPercent(p, 50.0f, 0.016f, 10.0f);
        assert(p1 > 0.0f && p1 < 50.0f);
        for (int k = 0; k < 120; ++k) p = StepSmoothPercent(p, 50.0f, 0.016f, 10.0f);
        assert(p == 50.0f);
        assert(StepSmoothPercent(99.9f, 100.0f, 0.016f, 10.0f) == 100.0f);
        assert(StepSmoothPercent(10.0f, 150.0f, 0.016f, 10.0f) <= 100.0f);
        assert(StepSmoothPercent(-5.0f, -10.0f, 0.016f, 10.0f) == 0.0f);
    }

    // 129. v2.7.4: Sleek 32px Update Banner height stays consistent across DPI scales
    {
        ChromeLayoutInput in;
        in.width = 1280; in.height = 800; in.scale = 1.0f;
        in.has_update_banner = true;
        const auto r = ComputeChromeLayout(in);
        assert(r.update_bar_h == 32);
        assert(r.top_total_h == r.tab_bar_h + r.nav_bar_h + 32);
    }

    
    // 130. v2.7.5: ShouldSkipHoverHitTest paces 1000Hz mouse hover checks cleanly to ~125Hz
    {
        assert(!ShouldSkipHoverHitTest(1.000, 0.0, 0.008));
        assert(ShouldSkipHoverHitTest(1.002, 1.000, 0.008));
        assert(ShouldSkipHoverHitTest(1.0079, 1.000, 0.008));
        assert(!ShouldSkipHoverHitTest(1.008, 1.000, 0.008));
        assert(!ShouldSkipHoverHitTest(0.900, 1.000, 0.008));
    }

    // 131. v2.7.5: IsBlockedAdOrTrackerUrl fast-path handles both lowercase & mixed-case page_host
    {
        assert(!IsBlockedAdOrTrackerUrl("https://cdn.github.com/app.js", "github.com"));
        assert(!IsBlockedAdOrTrackerUrl("https://cdn.github.com/app.js", "GitHub.COM"));
        assert(IsBlockedAdOrTrackerUrl("https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js", "github.com"));
        assert(IsBlockedAdOrTrackerUrl("https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js", "GitHub.COM"));
    }

    
    // 132. v2.8.0: NormalizeProtectedHost extracts clean lowercase hosts from URLs and raw domains
    {
        assert(NormalizeProtectedHost("https://gemini.google.com/app/123") == "gemini.google.com");
        assert(NormalizeProtectedHost("  WWW.Discord.COM  ") == "discord.com");
        assert(NormalizeProtectedHost("music.youtube.com") == "music.youtube.com");
        assert(NormalizeProtectedHost("localhost").empty());
        assert(NormalizeProtectedHost("not a host").empty());
    }

    // 133. v2.8.0: IsHostProtectedFromSleep supports exact host and subdomain matching
    {
        const std::unordered_set<std::string> prot = {"gemini.google.com", "discord.com", "music.youtube.com"};
        assert(IsHostProtectedFromSleep("gemini.google.com", prot));
        assert(IsHostProtectedFromSleep("www.discord.com", prot));
        assert(IsHostProtectedFromSleep("ptb.discord.com", prot));
        assert(!IsHostProtectedFromSleep("google.com", prot));
        assert(!IsHostProtectedFromSleep("youtube.com", prot));
        assert(!IsHostProtectedFromSleep("example.com", prot));
    }

    // 134. v2.8.0: ComputeDraggedTabY tracks vertical pointer 1:1 and clamps inside sidebar bounds
    {
        assert(ComputeDraggedTabY(240.0f, 12.0f, 80.0f, 600.0f) == 228.0f);
        assert(ComputeDraggedTabY(50.0f, 12.0f, 80.0f, 600.0f) == 80.0f);
        assert(ComputeDraggedTabY(700.0f, 12.0f, 80.0f, 600.0f) == 600.0f);
    }

    // 135. v2.8.0: ComputeActiveIndexAfterCloseWithParent returns focus to parent tab when active child closes
    {
        assert(ComputeActiveIndexAfterCloseWithParent(3, 3, 1, 4) == 1);
        assert(ComputeActiveIndexAfterCloseWithParent(3, 3, -1, 4) == 3);
        assert(ComputeActiveIndexAfterCloseWithParent(0, 3, 1, 4) == 0);
        assert(ComputeActiveIndexAfterCloseWithParent(0, 0, 0, 0) == -1);
    }

    // 136. v2.8.0: FormatCollapsedGroupLabel appends hidden tab count cleanly
    {
        assert(FormatCollapsedGroupLabel("Work", 3) == "Work 3");
        assert(FormatCollapsedGroupLabel("Dev", 0) == "Dev");
    }

    // 137. v2.8.0: ScoreQuickSwitcherMatch ranks exact > prefix > substring > fuzzy > non-match
    {
        const int s_exact = ScoreQuickSwitcherMatch("github", "GitHub", "https://github.com");
        const int s_pref = ScoreQuickSwitcherMatch("git", "GitHub", "https://github.com");
        const int s_sub = ScoreQuickSwitcherMatch("hub", "GitHub", "https://github.com");
        const int s_fuzzy = ScoreQuickSwitcherMatch("ghb", "GitHub", "https://github.com");
        const int s_none = ScoreQuickSwitcherMatch("zzzz", "GitHub", "https://github.com");
        assert(s_exact > s_pref && s_pref > s_sub && s_sub > s_fuzzy && s_fuzzy > 0 && s_none == 0);
        assert(ScoreQuickSwitcherMatch("", "Anything", "") > 0);
    }

    // 138. v2.8.0: Settings & Shield Flyout expose RAM Guard exceptions (never_sleep_sites) & Clear Site Data & Reload
    {
        UiPageSnapshot s280;
        s280.active_site_protected = true;
        s280.never_sleep_sites = {"discord.com", "gemini.google.com"};
        const std::string j280 = SerializeSnapshotJson(s280);
        assert(j280.find("\"active_site_protected\":true") != std::string::npos);
        assert(j280.find("\"never_sleep_sites\":[\"discord.com\",\"gemini.google.com\"]") != std::string::npos);
        const std::string set_html = BuildInternalPageHtml(kSettingsUrl, s280);
        assert(set_html.find("add_never_sleep") != std::string::npos);
        assert(set_html.find("remove_never_sleep") != std::string::npos);
        const std::string sh_html = BuildToolbarFlyoutHtml("shield", s280);
        assert(sh_html.find("toggle_site_never_sleep") != std::string::npos);
        assert(sh_html.find("Clear Site Data &amp; Reload") != std::string::npos);
    }

    // 139. v2.8.0: Downloads Flyout exposes live speed badge & Retry button
    {
        UiPageSnapshot s280;
        const std::string dl_html = BuildToolbarFlyoutHtml("downloads", s280);
        assert(dl_html.find("dl_retry") != std::string::npos);
        assert(dl_html.find("liveSpd") != std::string::npos);
    }

    // 140. v2.8.0: Tracking strip preserves clean URLs for Ctrl+Shift+C Quick Copy
    {
        assert(StripTrackingParams("https://gemini.google.com/app?utm_source=x&fbclid=y") == "https://gemini.google.com/app");
    }

    
    // 141. v2.8.1: ApplyDragSwapHysteresis prevents micro-twitch swap oscillation at tab boundaries
    {
        // Moving right (0 -> 1) across boundary 200 with 16px deadzone
        assert(ApplyDragSwapHysteresis(0, 1, 205.0f, 200.0f, 16.0f) == 0); // inside deadzone -> hold
        assert(ApplyDragSwapHysteresis(0, 1, 215.9f, 200.0f, 16.0f) == 0); // still inside deadzone -> hold
        assert(ApplyDragSwapHysteresis(0, 1, 216.0f, 200.0f, 16.0f) == 1); // crossed -> swap
        // Moving left (2 -> 1) across boundary 200 with 16px deadzone
        assert(ApplyDragSwapHysteresis(2, 1, 195.0f, 200.0f, 16.0f) == 2); // inside deadzone -> hold
        assert(ApplyDragSwapHysteresis(2, 1, 184.0f, 200.0f, 16.0f) == 1); // crossed -> swap
    }

    // 142. v2.8.1: ApplyDragSwapHysteresis edge cases (same index, invalid index, negative deadzone)
    {
        assert(ApplyDragSwapHysteresis(1, 1, 150.0f, 150.0f, 16.0f) == 1);
        assert(ApplyDragSwapHysteresis(-1, 2, 150.0f, 150.0f, 16.0f) == 2);
        assert(ApplyDragSwapHysteresis(0, 1, 200.0f, 200.0f, -5.0f) == 1);
    }

    
    // 143. v2.9.0: ShouldDetachDraggedTab triggers only on horizontal multi-tab downward pull
    {
        assert(!ShouldDetachDraggedTab(60.0f, 34.0f, 1.0f, 3, false));  // 26px < 42px
        assert(ShouldDetachDraggedTab(76.0f, 34.0f, 1.0f, 3, false));   // 42px >= 42px -> detach
        assert(!ShouldDetachDraggedTab(90.0f, 34.0f, 1.0f, 1, false));  // single tab -> never detach
        assert(!ShouldDetachDraggedTab(90.0f, 34.0f, 1.0f, 3, true));   // vertical tabs -> never detach
        assert(!ShouldDetachDraggedTab(90.0f, 51.0f, 1.5f, 3, false));  // scaled threshold 63px
        assert(ShouldDetachDraggedTab(115.0f, 51.0f, 1.5f, 3, false));
    }

    // 144. v2.9.0: BuildFileUrlFromPath encodes Windows paths cleanly to file:/// URLs
    {
        assert(BuildFileUrlFromPath("C:\\Users\\Lee\\My Report #1.pdf") == "file:///C:/Users/Lee/My%20Report%20%231.pdf");
        assert(BuildFileUrlFromPath("\"D:\\docs\\index.html\"") == "file:///D:/docs/index.html");
        assert(BuildFileUrlFromPath("   ").empty());
    }

    // 145. v2.9.0: ParseInternetShortcutUrl extracts URL= from Windows .url shortcut files
    {
        const std::string ini = "[InternetShortcut]\r\nURL=https://github.com/leebayouk/BrowseBai\r\nIconIndex=0\r\n";
        assert(ParseInternetShortcutUrl(ini) == "https://github.com/leebayouk/BrowseBai");
        assert(ParseInternetShortcutUrl("[InternetShortcut]\nurl=http://example.com\n") == "http://example.com");
        assert(ParseInternetShortcutUrl("[InternetShortcut]\nURL=javascript:alert(1)\n").empty());
    }

    // 146. v2.9.0: IsSupportedDroppedFileExt allows web, media, docs, images, and .url only
    {
        assert(IsSupportedDroppedFileExt("C:\\test\\doc.PDF"));
        assert(IsSupportedDroppedFileExt("C:\\test\\page.html"));
        assert(IsSupportedDroppedFileExt("C:\\test\\link.url"));
        assert(IsSupportedDroppedFileExt("C:\\test\\photo.webp"));
        assert(!IsSupportedDroppedFileExt("C:\\test\\malware.exe"));
        assert(!IsSupportedDroppedFileExt("C:\\test\\noext"));
    }

    // 147. v2.9.0: HasSavedPermissionsForHost matches case-insensitively on host|kind keys
    {
        const std::unordered_map<std::string, bool> perms = {
            {"meet.google.com|camera", true},
            {"discord.com|microphone", true},
        };
        assert(HasSavedPermissionsForHost("meet.google.com", perms));
        assert(HasSavedPermissionsForHost("MEET.GOOGLE.COM", perms));
        assert(!HasSavedPermissionsForHost("google.com", perms));
        assert(!HasSavedPermissionsForHost("", perms));
    }

    // 148. v2.9.0: NormalizeTabGroupName trims whitespace and enforces 24-char cap
    {
        assert(NormalizeTabGroupName("  Work  ") == "Work");
        assert(NormalizeTabGroupName("   ").empty());
        assert(NormalizeTabGroupName("ABCDEFGHIJKLMNOPQRSTUVWXYZ012345").size() == 24);
    }

    // 149. v2.9.0: ClampReorderIndex works cleanly for Start Page Quick Link drag-to-reorder
    {
        assert(ClampReorderIndex(6, 0) == 0);
        assert(ClampReorderIndex(6, 5) == 5);
        assert(ClampReorderIndex(6, 9) == 5);
    }

    
    // 150. v3.0.0: BackgroundWorker executes all queued jobs and joins cleanly on Shutdown
    {
        std::atomic<int> sum{0};
        {
            BackgroundWorker worker(2, false);
            for (int k = 1; k <= 20; ++k) {
                const bool enq_ok = worker.Enqueue([&sum, k]() { sum.fetch_add(k, std::memory_order_relaxed); });
                assert(enq_ok);
            }
            worker.Shutdown();
            const bool post_shutdown_enq = worker.Enqueue([]() {});
            assert(!post_shutdown_enq);
        }
        assert(sum.load() == 210);
    }

    // 151. v3.0.0: Single-pass Ad Shield host matchers (IsBlockedAdOrTrackerHost / IsCustomBlockedHost)
    {
        assert(IsBlockedAdOrTrackerHost("pagead2.googlesyndication.com", "github.com"));
        assert(!IsBlockedAdOrTrackerHost("cdn.github.com", "github.com"));
        assert(!IsBlockedAdOrTrackerHost("cdn.github.com", "GitHub.COM"));
        const std::unordered_set<std::string> cust = {"ads.example.net"};
        assert(IsCustomBlockedHost("sub.ads.example.net", "news.org", cust));
        assert(!IsCustomBlockedHost("ads.example.net", "ads.example.net", cust));
    }

    // 152. v3.0.0: ShouldPaintRegion accurately clips dirty rects for Paint() region skipping
    {
        const int top_strip[4] = {0, 0, 1280, 36};
        assert(ShouldPaintRegion(0, 0, 1280, 72, top_strip));
        assert(!ShouldPaintRegion(0, 72, 1280, 800, top_strip));
        assert(!ShouldPaintRegion(0, 40, 224, 800, top_strip));
        assert(ShouldPaintRegion(0, 72, 1280, 800, nullptr));
    }

    // 153. v3.0.0: FormatProcessKindLabel maps WebView2 process kind codes cleanly
    {
        assert(FormatProcessKindLabel(0) == "BrowseBai Engine");
        assert(FormatProcessKindLabel(1) == "BrowseBai Tab Renderer");
        assert(FormatProcessKindLabel(4) == "BrowseBai GPU");
        assert(FormatProcessKindLabel(99) == "BrowseBai Helper");
    }

    // 154. v3.0.0: ClampDroppedUrlFileBytes enforces 16 KB cap on dropped .url shortcuts
    {
        assert(ClampDroppedUrlFileBytes(256) == 256);
        assert(ClampDroppedUrlFileBytes(16384) == 16384);
        assert(ClampDroppedUrlFileBytes(10 * 1024 * 1024) == 16384);
    }

    // 155. v3.0.0: EscapeCommandLineArg safely quotes args and strips embedded quotes/newlines
    {
        assert(EscapeCommandLineArg("https://example.com/a") == "\"https://example.com/a\"");
        assert(EscapeCommandLineArg("a\"b\r\nc") == "\"abc\"");
    }

    // 156. v3.0.0: browsebai://tasks is a recognized internal URL
    {
        assert(IsInternalPageUrl(kTasksUrl));
        assert(IsInternalPageUrl("BROWSEBAI://TASKS"));
        assert(NormalizeAddressInput("browsebai://tasks") == "browsebai://tasks");
    }

    // 157. v3.0.0: Task Manager HTML & JSON serialize task_tabs, processes, and open_windows
    {
        UiPageSnapshot s300;
        s300.open_windows = 2;
        s300.task_tabs.push_back({0, 1, "Gemini", "gemini.google.com", true, true, false, false, false, false});
        s300.processes.push_back({4242, "Renderer", 112, true});
        const std::string j300 = SerializeSnapshotJson(s300);
        assert(j300.find("\"open_windows\":2") != std::string::npos);
        assert(j300.find("\"task_tabs\":[") != std::string::npos);
        assert(j300.find("\"processes\":[") != std::string::npos);
        assert(j300.find("\"pid\":4242") != std::string::npos);
        const std::string tm_html = BuildInternalPageHtml(kTasksUrl, s300);
        assert(tm_html.find("BrowseBai Task Manager") != std::string::npos);
        assert(tm_html.find("kill_process") != std::string::npos);
        assert(tm_html.find("sleep_tab") != std::string::npos);
        assert(tm_html.find("toggle_tab_protect") != std::string::npos);
    }

    
    // 158. v3.1.0: StepSmoothScroll eases smoothly toward target and snaps cleanly near target
    {
        const float sc1 = StepSmoothScroll(0.0f, 100.0f, 0.016f, 18.0f);
        assert(sc1 > 15.0f && sc1 < 45.0f);
        const float sc2 = StepSmoothScroll(sc1, 100.0f, 0.016f, 18.0f);
        assert(sc2 > sc1 && sc2 < 100.0f);
        assert(StepSmoothScroll(99.7f, 100.0f, 0.016f, 18.0f) == 100.0f);
    }

    // 159. v3.1.0: ShouldShowDetachCue activates cleanly between 22px and 42px downward drag
    {
        assert(!ShouldShowDetachCue(50.0f, 34.0f, 1.0f, 3, false));
        assert(ShouldShowDetachCue(56.0f, 34.0f, 1.0f, 3, false));
        assert(ShouldShowDetachCue(70.0f, 34.0f, 1.0f, 3, false));
        assert(!ShouldShowDetachCue(76.0f, 34.0f, 1.0f, 3, false));
        assert(!ShouldShowDetachCue(60.0f, 34.0f, 1.0f, 1, false));
        assert(!ShouldShowDetachCue(60.0f, 34.0f, 1.0f, 3, true));
    }

    // 160. v3.1.0: FormatProcessKindLabel brands all process types as BrowseBai
    {
        for (int k = 0; k <= 8; ++k) {
            assert(FormatProcessKindLabel(k).starts_with("BrowseBai "));
        }
    }

    // 161. v3.1.0: Task Manager HTML renders BrowseBai Engine Processes section
    {
        UiPageSnapshot s310;
        const std::string tm_html = BuildInternalPageHtml(kTasksUrl, s310);
        assert(tm_html.find("BrowseBai Engine Processes") != std::string::npos);
        assert(tm_html.find("Live tabs and BrowseBai engine processes") != std::string::npos);
    }

    
    // 162. v3.1.1: ShouldRetryWebViewEnvError retries sharing/lock/state errors up to max_retries
    {
        assert(ShouldRetryWebViewEnvError(0x80070020u, 0, 4));  // ERROR_SHARING_VIOLATION
        assert(ShouldRetryWebViewEnvError(0x80070021u, 2, 4));  // ERROR_LOCK_VIOLATION
        assert(ShouldRetryWebViewEnvError(0x8007139Fu, 3, 4));  // ERROR_INVALID_STATE
        assert(!ShouldRetryWebViewEnvError(0x80070020u, 4, 4)); // retries exhausted
        assert(!ShouldRetryWebViewEnvError(0x80070020u, -1, 4));
        assert(!ShouldRetryWebViewEnvError(0x80070002u, 0, 4)); // ERROR_FILE_NOT_FOUND -> do not retry
        assert(!ShouldRetryWebViewEnvError(0x00000000u, 0, 4)); // S_OK -> do not retry
    }

    // 163. v3.1.1: ComputeWebViewEnvRetryDelayMs uses bounded backoff delays
    {
        assert(ComputeWebViewEnvRetryDelayMs(0) == 250u);
        assert(ComputeWebViewEnvRetryDelayMs(1) == 250u);
        assert(ComputeWebViewEnvRetryDelayMs(2) == 350u);
        assert(ComputeWebViewEnvRetryDelayMs(3) == 500u);
        assert(ComputeWebViewEnvRetryDelayMs(10) == 500u);
    }

    
    // 164. v3.1.2: kMaxStartQuickLinks is 16 and ComputeStartPageContentHeight scales cleanly across 1..4 rows
    {
        assert(kMaxStartQuickLinks == 16);
        assert(std::abs(ComputeStartPageContentHeight(7, true, 1.0f) - 382.0f) < 0.01f);   // 2 rows (8 tiles)
        assert(ComputeStartPageContentHeight(11, true, 1.0f) > ComputeStartPageContentHeight(7, true, 1.0f)); // 3 rows
        assert(ComputeStartPageContentHeight(16, false, 1.0f) > ComputeStartPageContentHeight(11, true, 1.0f)); // 4 rows
    }

    // 165. v3.1.2: ComputeQuickLinkDropIndex maps 2D grid coordinates across columns and rows cleanly
    {
        // Grid at (100, 300), card 150x54, gap 14 -> step_x=164, step_y=68, 4 cols, 10 items
        assert(ComputeQuickLinkDropIndex(120.0f, 320.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 10) == 0);
        assert(ComputeQuickLinkDropIndex(290.0f, 320.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 10) == 1);
        assert(ComputeQuickLinkDropIndex(120.0f, 390.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 10) == 4);
        assert(ComputeQuickLinkDropIndex(290.0f, 460.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 10) == 9);
        assert(ComputeQuickLinkDropIndex(999.0f, 999.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 10) == 9); // clamped
        assert(ComputeQuickLinkDropIndex(120.0f, 320.0f, 100.0f, 300.0f, 150.0f, 54.0f, 14.0f, 4, 1) == -1);
    }

    // 166. v3.1.2: StepQuickLinkAnimPos eases smoothly toward target and snaps within 0.35px
    {
        const float q1 = StepQuickLinkAnimPos(0.0f, 164.0f, 0.016f, 22.0f);
        assert(q1 > 30.0f && q1 < 90.0f);
        const float q2 = StepQuickLinkAnimPos(q1, 164.0f, 0.016f, 22.0f);
        assert(q2 > q1 && q2 < 164.0f);
        assert(StepQuickLinkAnimPos(163.8f, 164.0f, 0.016f, 22.0f) == 164.0f);
    }

    
    // 167. v3.2.0: ComputePopupFadeAlpha eases monotonically from 48 to 255 over 90ms
    {
        const uint8_t a0 = ComputePopupFadeAlpha(0, 90);
        const uint8_t a45 = ComputePopupFadeAlpha(45, 90);
        const uint8_t a90 = ComputePopupFadeAlpha(90, 90);
        assert(a0 == 48u);
        assert(a45 > 160u && a45 < 235u);
        assert(a90 == 255u);
        assert(ComputePopupFadeAlpha(150, 90) == 255u);
    }

    // 168. v3.2.0: NormalizeStartGridCols & ComputeStartPageContentHeight support 4 and 5 columns
    {
        assert(NormalizeStartGridCols(4) == 4);
        assert(NormalizeStartGridCols(5) == 5);
        assert(NormalizeStartGridCols(3) == 4);
        assert(NormalizeStartGridCols(9) == 4);
        // 10 items + Add tile = 11 slots -> 3 rows in 4-col vs 3 rows in 5-col; 16 items -> 4 rows in 4-col vs 4 rows in 5-col
        // 9 items + Add tile = 10 slots -> 3 rows in 4-col vs 2 rows in 5-col!
        assert(ComputeStartPageContentHeight(9, true, 1.0f, 5) < ComputeStartPageContentHeight(9, true, 1.0f, 4));
    }

    // 169. v3.2.0: NormalizeWallpaperDim & ResolveWallpaperDimAlpha handle light/medium/deep cleanly
    {
        assert(NormalizeWallpaperDim("LIGHT") == "light");
        assert(NormalizeWallpaperDim("deep") == "deep");
        assert(NormalizeWallpaperDim("invalid") == "medium");
        assert(ResolveWallpaperDimAlpha("light") < ResolveWallpaperDimAlpha("medium"));
        assert(ResolveWallpaperDimAlpha("medium") < ResolveWallpaperDimAlpha("deep"));
    }

    // 170. v3.2.0: SerializeFaviconBbic / DeserializeFaviconBbic round-trip & reject corrupt inputs
    {
        std::vector<uint8_t> px(16u * 16u * 4u, 0xABu);
        std::vector<uint8_t> blob;
        const bool ser_ok = SerializeFaviconBbic(16, 16, px, blob);
        assert(ser_ok);
        assert(blob.size() == 12u + px.size());
        uint32_t rw = 0, rh = 0;
        std::vector<uint8_t> out_px;
        const bool deser_ok = DeserializeFaviconBbic(blob, rw, rh, out_px);
        assert(deser_ok);
        assert(rw == 16 && rh == 16 && out_px == px);
        // Reject corrupted magic & truncated buffers
        blob[0] = 'X';
        const bool bad_magic = DeserializeFaviconBbic(blob, rw, rh, out_px);
        assert(!bad_magic);
        blob[0] = 'B';
        blob.pop_back();
        const bool bad_trunc = DeserializeFaviconBbic(blob, rw, rh, out_px);
        assert(!bad_trunc);
        const bool bad_zero = SerializeFaviconBbic(0, 16, px, blob);
        const bool bad_huge = SerializeFaviconBbic(128, 128, px, blob);
        assert(!bad_zero && !bad_huge);
    }

    // 171. v3.2.0: Settings HTML & JSON serialize start_grid_cols and start_wallpaper_dim
    {
        UiPageSnapshot s320;
        s320.start_grid_cols = 5;
        s320.start_wallpaper_dim = "deep";
        const std::string j320 = SerializeSnapshotJson(s320);
        assert(j320.find("\"start_grid_cols\":5") != std::string::npos);
        assert(j320.find("\"start_wallpaper_dim\":\"deep\"") != std::string::npos);
        const std::string st320 = BuildInternalPageHtml(kSettingsUrl, s320);
        assert(st320.find("set_start_grid_cols") != std::string::npos);
        assert(st320.find("set_wallpaper_dim") != std::string::npos);
    }

    
    // 172. v3.2.0: Optimized FilterAutocompleteSuggestions preserves bookmark boost, dedup, and stable tie order
    {
        const std::vector<AutocompleteCandidate> pool320 = {
            {"GitHub Home", "https://github.com/leebayouk", false},
            {"GitHub Dup", "HTTPS://GITHUB.COM/leebayouk", false},
            {"GitHub Bookmark", "https://github.com/explore", true},
            {"Unrelated Site", "https://example.org", true},
        };
        const auto res320 = FilterAutocompleteSuggestions("  GitHub ", pool320, 4);
        assert(res320.size() == 2);
        assert(res320[0].url == "https://github.com/explore");   // bookmark +20 boost wins
        assert(res320[1].url == "https://github.com/leebayouk"); // duplicate case-variant deduplicated
    }

    // 173. v3.2.0: Zero-alloc MatchesTabFilter, HasSavedPermissionsForHost, and IsCustomBlockedHost case folding
    {
        assert(MatchesTabFilter("BrowseBai Release", "https://github.com", "BROWSEBAI"));
        assert(MatchesTabFilter("Title", "https://Docs.Microsoft.COM/wv2", "microsoft.com"));
        assert(!MatchesTabFilter("Title", "https://example.com", "notfound"));
        const std::unordered_map<std::string, bool> perms = {{"Meet.Google.Com|camera", true}};
        assert(HasSavedPermissionsForHost("meet.google.com", perms));
        assert(!HasSavedPermissionsForHost("google.com", perms));
        const std::unordered_set<std::string> custom = {"tracker.net"};
        assert(IsCustomBlockedHost("sub.tracker.net", "News.Org", custom));
        assert(!IsCustomBlockedHost("tracker.net", "TRACKER.NET", custom));
    }

    
    // 174. v3.2.0: AppendJsonEscaped preserves XSS escaping (< > &) identically to JsonEscape
    {
        std::string buf = "prefix:";
        AppendJsonEscaped(buf, "a\"b\\c\n\t\x01</script>&");
        assert(buf == "prefix:a\\\"b\\\\c\\n\\t\\u0001\\u003c/script\\u003e\\u0026");
        assert(JsonEscape("</script>&") == "\\u003c/script\\u003e\\u0026");
    }

    // 175. v3.2.0: ShouldPruneFaviconCache bounds on-disk favicon cache count cleanly
    {
        assert(kMaxFaviconCacheFiles == 256u);
        assert(!ShouldPruneFaviconCache(0));
        assert(!ShouldPruneFaviconCache(256));
        assert(ShouldPruneFaviconCache(257));
        assert(!ShouldPruneFaviconCache(10, 0));
    }

    
    // 176. v3.2.1: ComputeAnimTimerIntervalMs adapts cleanly to 60Hz, 75Hz, 120Hz/144Hz, and drag mode
    {
        assert(ComputeAnimTimerIntervalMs(60, false) == 12u);
        assert(ComputeAnimTimerIntervalMs(75, false) == 10u);
        assert(ComputeAnimTimerIntervalMs(120, false) == 10u);
        assert(ComputeAnimTimerIntervalMs(144, false) == 10u);
        assert(ComputeAnimTimerIntervalMs(60, true) == 10u);
    }

    // 177. v3.2.1: ComputeExpSmoothAlpha stays frame-rate independent on fast 240Hz frames without 0.05 floor jump
    {
        const float a240 = ComputeExpSmoothAlpha(0.002f, 18.0f);
        assert(a240 > 0.03f && a240 < 0.04f);
        const float a60 = ComputeExpSmoothAlpha(0.016f, 18.0f);
        assert(a60 > a240);
    }

    
    // 178. v3.2.2: Snappier StepSidebarAnimWidth and StepSmoothScroll settle smoothly at higher rates
    {
        bool moving_sb = false;
        const float w1 = StepSidebarAnimWidth(52.0f, 224.0f, 0.016f, moving_sb);
        assert(moving_sb && w1 > 105.0f && w1 < 130.0f);
        const float sc_fast = StepSmoothScroll(0.0f, 100.0f, 0.016f, 24.0f);
        assert(sc_fast > 28.0f && sc_fast < 40.0f);
    }

    // 179. v3.2.2: Snappier 75ms ComputePopupFadeAlpha reaches >85% opacity by 38ms and 255 at 75ms
    {
        assert(ComputePopupFadeAlpha(0, 75) == 48u);
        assert(ComputePopupFadeAlpha(38, 75) > 220u && ComputePopupFadeAlpha(38, 75) < 255u);
        assert(ComputePopupFadeAlpha(75, 75) == 255u);
    }

    
    // 180. v3.2.3: FormatRuntimeVersionTag normalizes leading v/V and rejects empty/0.0.0.0
    {
        assert(FormatRuntimeVersionTag("159.0.4402.72") == "v159.0.4402.72");
        assert(FormatRuntimeVersionTag("v14.52.37029.00") == "v14.52.37029.00");
        assert(FormatRuntimeVersionTag("VV1.0.4402.50 ") == "v1.0.4402.50");
        assert(FormatRuntimeVersionTag("0.0.0.0").empty());
        assert(FormatRuntimeVersionTag("   ").empty());
    }

    // 181. v3.2.3: IsValidPeExecutablePrefix & IsAcceptableInstallerExitCode validate installer safety
    {
        const uint8_t mz[4] = {'M', 'Z', 0x90, 0x00};
        const uint8_t html[4] = {'<', '!', 'D', 'O'};
        assert(IsValidPeExecutablePrefix(mz, sizeof(mz)));
        assert(!IsValidPeExecutablePrefix(html, sizeof(html)));
        assert(!IsValidPeExecutablePrefix(mz, 1));
        assert(!IsValidPeExecutablePrefix(nullptr, 4));
        assert(IsAcceptableInstallerExitCode(0u));
        assert(IsAcceptableInstallerExitCode(3010u));
        assert(IsAcceptableInstallerExitCode(1641u));
        assert(!IsAcceptableInstallerExitCode(1602u));
        assert(!IsAcceptableInstallerExitCode(1223u));
    }

    // 182. v3.2.3: FormatRuntimeDiagnosticsText emits version, status, RAM, and per-item health
    {
        const auto rep323 = BuildRuntimeScanReport({
            {"webview2", "Microsoft Edge WebView2 Evergreen Runtime", "Installed (v159.0.4402.72)", "", "", true, true},
            {"profile_storage", "Profile & Local Cache Storage", "Writable (%LocalAppData%\\BrowseBai)", "", "", true, true},
        });
        const std::string diag = FormatRuntimeDiagnosticsText(rep323, "3.2.3", 142u);
        assert(diag.find("BrowseBai v3.2.3") != std::string::npos);
        assert(diag.find("All Checks Passed") != std::string::npos);
        assert(diag.find("142 MB") != std::string::npos);
        assert(diag.find("[OK] Profile & Local Cache Storage") != std::string::npos);
    }

    // 183. v3.2.3: NormalizeSearchEngineId validates search engines and blocks empty custom engine
    {
        assert(NormalizeSearchEngineId("Google", false) == "google");
        assert(NormalizeSearchEngineId("brave", false) == "brave");
        assert(NormalizeSearchEngineId("custom", false) == "google");
        assert(NormalizeSearchEngineId("custom", true) == "custom");
        assert(NormalizeSearchEngineId("unknown_xyz", true) == "google");
    }

    // 184. v3.2.3: IsSafeExternalDownloaderUrl enforces http/https and rejects shell-injection quotes/control chars
    {
        assert(IsSafeExternalDownloaderUrl("https://cdn.example.com/file.zip?token=abc"));
        assert(IsSafeExternalDownloaderUrl("http://downloads.site.org/a.iso"));
        assert(!IsSafeExternalDownloaderUrl("file:///C:/Windows/calc.exe"));
        assert(!IsSafeExternalDownloaderUrl("javascript:alert(1)"));
        assert(!IsSafeExternalDownloaderUrl("https://example.com/a\" & calc.exe"));
        assert(!IsSafeExternalDownloaderUrl("https://example.com/a\ncmd"));
    }

    // 185. v3.2.3: Settings HTML & JSON include dismissible banner, Cosmetic Ad Hiding, Copy Diagnostics, and category routing
    {
        UiPageSnapshot s323;
        s323.cosmetic_hiding_enabled = true;
        s323.settings_cat_target = "system";
        s323.settings_cat_seq = 2;
        const std::string j323 = SerializeSnapshotJson(s323);
        assert(j323.find("\"settings_cat_target\":\"system\"") != std::string::npos);
        assert(j323.find("\"settings_cat_seq\":2") != std::string::npos);
        const std::string html323 = BuildInternalPageHtml(kSettingsUrl, s323);
        assert(html323.find("dismiss_banner") != std::string::npos);
        assert(html323.find("toggle_cosmetic") != std::string::npos);
        assert(html323.find("copy_runtime_diag") != std::string::npos);
        assert(html323.find("window.__bbSelectCat") != std::string::npos);
    }

    
    // 186. v3.3.0: SerializeSessionTabRecord / ParseSessionTabRecord round-trip pinned tabs, groups, colors & collapsed state
    {
        SessionTabRecord in;
        in.url = "https://github.com/leebayouk/BrowseBai";
        in.pinned = true;
        in.group_name = "Work";
        in.group_color_rgb = 0x38BDF8u;
        in.group_collapsed = true;
        const std::string line = SerializeSessionTabRecord(in);
        const SessionTabRecord out = ParseSessionTabRecord(line);
        assert(out.url == in.url);
        assert(out.pinned == true);
        assert(out.group_name == "Work");
        assert(out.group_color_rgb == 0x38BDF8u);
        assert(out.group_collapsed == true);
    }

    // 187. v3.3.0: ParseSessionTabRecord stays backward-compatible with legacy plain-URL session lines
    {
        const SessionTabRecord legacy = ParseSessionTabRecord("https://youtube.com/watch?v=1");
        assert(legacy.url == "https://youtube.com/watch?v=1");
        assert(!legacy.pinned && legacy.group_name.empty() && legacy.group_color_rgb == 0u && !legacy.group_collapsed);
        const SessionTabRecord plain_in{"https://example.com", false, "", 0, false};
        assert(SerializeSessionTabRecord(plain_in) == "https://example.com");
    }

    // 188. v3.3.0: FindDuplicateTabIndices deduplicates case/trailing-slash URLs and preserves active tab
    {
        const std::vector<std::string> urls = {
            "https://GitHub.com/",
            "https://example.com/a",
            "https://github.com",
            "browsebai://newtab",
            "browsebai://newtab",
            "https://example.com/a/",
        };
        const auto dups = FindDuplicateTabIndices(urls, 2);
        assert(dups.size() == 2);
        assert(dups[0] == 0);
        assert(dups[1] == 5);
    }

    // 189. v3.3.0: IsPointInWindowTabDropZone checks horizontal tab strip & vertical tab rail bounds
    {
        assert(IsPointInWindowTabDropZone(200, 120, 100, 100, 1100, 800, false, 60));
        assert(!IsPointInWindowTabDropZone(200, 200, 100, 100, 1100, 800, false, 60));
        assert(IsPointInWindowTabDropZone(180, 400, 100, 100, 1100, 800, true, 220));
        assert(!IsPointInWindowTabDropZone(400, 400, 100, 100, 1100, 800, true, 220));
        assert(!IsPointInWindowTabDropZone(50, 120, 100, 100, 1100, 800, false, 60));
    }

    // 190. v3.3.0: SerializeSessionTabRecord strips control characters cleanly
    {
        SessionTabRecord dirty{"https://a.com\t\r\n", false, "Dev\tTeam", 0x10B981u, true};
        const std::string enc = SerializeSessionTabRecord(dirty);
        assert(enc.find('\r') == std::string::npos && enc.find('\n') == std::string::npos);
        const SessionTabRecord parsed = ParseSessionTabRecord(enc);
        assert(parsed.url == "https://a.com" && parsed.group_name == "DevTeam" && parsed.group_color_rgb == 0x10B981u);
    }

    
    // 191. v3.3.0: Zero-alloc MatchesTabFilterW filters wide tab titles and URLs case-insensitively
    {
        assert(MatchesTabFilterW(L"BrowseBai Release v3.3.0", L"https://github.com/leebayouk/BrowseBai", L""));
        assert(MatchesTabFilterW(L"BrowseBai Release v3.3.0", L"https://github.com/leebayouk/BrowseBai", L"   "));
        assert(MatchesTabFilterW(L"BrowseBai Release v3.3.0", L"https://github.com/leebayouk/BrowseBai", L"  browsebai "));
        assert(MatchesTabFilterW(L"Docs", L"https://Docs.Microsoft.COM/WebView2", L"MICROSOFT.COM"));
        assert(!MatchesTabFilterW(L"YouTube", L"https://youtube.com", L"discord"));
    }

    // 192. v3.3.0: MatchesTabFilterW handles edge lengths (query longer than title/url) safely
    {
        assert(!MatchesTabFilterW(L"Hi", L"a.b", L"longer_query_string"));
        assert(MatchesTabFilterW(L"Exact", L"", L"EXACT"));
    }

    
    // 193. v3.3.1: CleanContextMenuLabel strips Win32 & mnemonics while preserving &&
    {
        assert(CleanContextMenuLabel("Save &link as") == "Save link as");
        assert(CleanContextMenuLabel("Copy && Paste") == "Copy & Paste");
        assert(CleanContextMenuLabel("  &Inspect  ") == "Inspect");
    }

    // 194. v3.3.1: ShouldHideBuiltinContextMenuName filters redundant openLinkInNewWindow / openLinkInNewTab
    {
        assert(ShouldHideBuiltinContextMenuName("openLinkInNewWindow"));
        assert(ShouldHideBuiltinContextMenuName("OpenLinkInNewTab"));
        assert(!ShouldHideBuiltinContextMenuName("saveLinkAs"));
        assert(!ShouldHideBuiltinContextMenuName("inspectElement"));
    }

    // 195. v3.3.1: ExtractDroppedWebUrl extracts http/https links from single and multi-line OLE payloads
    {
        assert(ExtractDroppedWebUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ") == "https://www.youtube.com/watch?v=dQw4w9WgXcQ");
        assert(ExtractDroppedWebUrl("https://github.com/leebayouk/BrowseBai\r\nBrowseBai Repo") == "https://github.com/leebayouk/BrowseBai");
        assert(ExtractDroppedWebUrl("javascript:alert(1)").empty());
        assert(ExtractDroppedWebUrl("not a url at all").empty());
    }

    // 196. v3.3.1: DeriveShortcutTitleFromUrl builds concise display titles for dropped Start Page shortcuts
    {
        assert(DeriveShortcutTitleFromUrl("https://www.youtube.com/watch?v=123") == "Youtube");
        assert(DeriveShortcutTitleFromUrl("https://github.com/leebayouk/BrowseBai") == "Github");
        assert(DeriveShortcutTitleFromUrl("") == "Shortcut");
    }

    // 197. v3.3.1: ExtractDroppedWebUrl rejects control chars and embedded spaces
    {
        assert(ExtractDroppedWebUrl("https://example.com/has space").empty());
        assert(ExtractDroppedWebUrl("http://site.org/video.mp4?id=9") == "http://site.org/video.mp4?id=9");
    }

    
    // 198. v3.3.2: DoesExeVersionSatisfyTag verifies installed PE version matches or exceeds release tag
    {
        assert(DoesExeVersionSatisfyTag("3.3.2", "v3.3.2"));
        assert(DoesExeVersionSatisfyTag("3.4.0", "v3.3.2"));
        assert(!DoesExeVersionSatisfyTag("3.3.1", "v3.3.2"));
        assert(!DoesExeVersionSatisfyTag("3.2.3", "v3.3.1"));
        assert(!DoesExeVersionSatisfyTag("", "v3.3.2"));
    }

    // 199. v3.3.2: ShouldAutoInstallUpdate blocks repeat bootloops on same tag while allowing newer tags
    {
        assert(!ShouldAutoInstallUpdate("3.3.1", "v3.3.2", "v3.3.2", true));
        assert(ShouldAutoInstallUpdate("3.3.1", "v3.3.2", "v3.3.1", true));
        assert(!ShouldAutoInstallUpdate("3.3.2", "v3.3.2", "", true));
    }

    
    // 200. v3.4.0: FormatShieldPillLabel formats full and compact shield pills cleanly
    {
        assert(FormatShieldPillLabel(true, 14, false) == "Shield: Active (14 blocked)");
        assert(FormatShieldPillLabel(true, 0, false) == "Shield: Active");
        assert(FormatShieldPillLabel(false, 14, false) == "Shield: Paused");
        assert(FormatShieldPillLabel(true, 14, true) == "Shield: 14 Blocked");
        assert(FormatShieldPillLabel(true, 1500, true) == "Shield: 999+ Blocked");
    }

    // 201. v3.5.0: ComputeChromeLayout places minimal icon-only shield_pill inside url_pill without overlapping edit or zoom
    {
        ChromeLayoutInput wide;
        wide.width = 1440; wide.height = 900; wide.scale = 1.0f;
        wide.shield_enabled = true; wide.blocked_count = 14; wide.show_zoom_pill = true;
        const auto wr = ComputeChromeLayout(wide);
        assert(wr.shield_pill_compact);
        assert(std::abs(wr.shield_pill.Width() - 24.0f) < 0.01f);
        assert(wr.shield_pill.left > wr.url_pill.left && wr.shield_pill.right <= wr.zoom_pill.left);
        assert(wr.url_edit.right <= wr.shield_pill.left);

        ChromeLayoutInput narrow = wide;
        narrow.width = 640; narrow.pinned_ext_count = 4;
        const auto nr = ComputeChromeLayout(narrow);
        assert(nr.shield_pill_compact);
        assert(nr.shield_pill.left >= nr.url_pill.left && nr.shield_pill.right <= nr.zoom_pill.left);
        assert(nr.url_edit.right <= nr.shield_pill.left);
    }

    // 202. v3.4.3: ComputeStartBottomDockLayout centers single Recent Tabs pill cleanly on desktop
    {
        const auto d = ComputeStartBottomDockLayout(1280.0f, 760.0f, 440.0f, 1.0f);
        assert(d.show_dock);
        assert(std::abs((d.recent_btn.left + d.recent_btn.right) * 0.5f - 640.0f) < 0.01f);
        assert(d.recent_btn.top >= 440.0f);
    }

    // 203. v3.4.3: ComputeStartBottomDockLayout stays visible & centered on medium widths
    {
        const auto d = ComputeStartBottomDockLayout(520.0f, 700.0f, 420.0f, 1.0f);
        assert(d.show_dock);
        assert(std::abs((d.recent_btn.left + d.recent_btn.right) * 0.5f - 260.0f) < 0.01f);
    }

    // 204. v3.4.0: ComputeStartBottomDockLayout hides dock safely when viewport is too short for the shortcut grid
    {
        const auto d = ComputeStartBottomDockLayout(1280.0f, 360.0f, 330.0f, 1.0f);
        assert(!d.show_dock);
    }

    
    // 205. v3.4.1: ExtractPeFileVersionFromBytes parses VS_FIXEDFILEINFO from raw PE .rsrc bytes without LoadLibraryEx
    {
        std::vector<uint8_t> pe(512, 0);
        pe[0] = 'M'; pe[1] = 'Z';
        pe[0x3C] = 0x80;
        pe[0x80] = 'P'; pe[0x81] = 'E';
        pe[0x86] = 1;
        pe[0x94] = 0x10;
        const size_t sh = 0xA8;
        pe[sh] = '.'; pe[sh + 1] = 'r'; pe[sh + 2] = 's'; pe[sh + 3] = 'r'; pe[sh + 4] = 'c';
        pe[sh + 16] = 128;
        pe[sh + 20] = 0x00; pe[sh + 21] = 0x01;
        const size_t vi = 0x110;
        auto wr32 = [&](size_t off, uint32_t v) {
            pe[off] = static_cast<uint8_t>(v & 0xFFu);
            pe[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
            pe[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
            pe[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        };
        wr32(vi + 0, 0xFEEF04BDu);
        wr32(vi + 4, 0x00010000u);
        wr32(vi + 8, (3u << 16) | 4u);
        wr32(vi + 12, (1u << 16) | 0u);
        wr32(vi + 32, 0x00040004u);
        assert(ExtractPeFileVersionFromBytes(pe.data(), pe.size()) == "3.4.1");
        assert(DoesExeVersionSatisfyTag(ExtractPeFileVersionFromBytes(pe.data(), pe.size()), "v3.4.1"));
        assert(!DoesExeVersionSatisfyTag(ExtractPeFileVersionFromBytes(pe.data(), pe.size()), "v3.4.2"));
    }

    // 206. v3.4.1: ExtractPeFileVersionFromBytes safely rejects invalid/truncated/non-PE payloads
    {
        const uint8_t junk[64]{'N', 'O', 'P', 'E'};
        assert(ExtractPeFileVersionFromBytes(nullptr, 0).empty());
        assert(ExtractPeFileVersionFromBytes(junk, sizeof(junk)).empty());
        std::vector<uint8_t> mz_only(128, 0);
        mz_only[0] = 'M'; mz_only[1] = 'Z';
        assert(ExtractPeFileVersionFromBytes(mz_only.data(), mz_only.size()).empty());
    }

    // 207. v3.4.1: ComputeStartPageGridLayout computes consistent compact 42px pill metrics & centering
    {
        const auto g4 = ComputeStartPageGridLayout(1280.0f, 760.0f, 6, true, 1.0f, 4);
        assert(g4.cols == 4 && g4.card_h == 42.0f && g4.gap == 10.0f);
        assert(g4.sb_y == g4.base_y + 78.0f && g4.grid_y == g4.sb_y + 66.0f);
        assert(g4.grid_bottom_y > g4.grid_y);
        assert(std::abs((g4.left_x + g4.max_cw * 0.5f) - g4.cx_mid) < 0.01f);

        const auto g5 = ComputeStartPageGridLayout(1440.0f, 800.0f, 9, true, 1.0f, 5);
        assert(g5.cols == 5 && g5.max_cw == 780.0f);
        assert(g5.grid_bottom_y - g5.grid_y < (42.0f * 3.0f));
    }

    // 208. v3.4.1: ComputeStartPageGridLayout stays safely inside narrow viewports and scales with DPI
    {
        const auto gn = ComputeStartPageGridLayout(420.0f, 480.0f, 4, true, 1.25f, 4);
        assert(gn.left_x >= 0.0f && gn.sb_x >= 0.0f && gn.card_w > 0.0f);
        assert(gn.card_h == 42.0f * 1.25f);
    }

    
    // 209. v3.4.3: Single Recent Tabs bottom pill uses sleek 156x34 dimensions & scales cleanly with DPI
    {
        const auto d = ComputeStartBottomDockLayout(1920.0f, 1080.0f, 520.0f, 1.0f);
        assert(d.show_dock);
        assert(std::abs(d.recent_btn.Width() - 156.0f) < 0.01f);
        assert(std::abs(d.recent_btn.Height() - 34.0f) < 0.01f);
        const auto d_hidpi = ComputeStartBottomDockLayout(1920.0f, 1080.0f, 520.0f, 1.5f);
        assert(d_hidpi.show_dock && std::abs(d_hidpi.recent_btn.Height() - 51.0f) < 0.01f);
    }

    // 210. v3.5.0: Minimal icon-only Shield button keeps constant compact 24px*scale width regardless of blocked count
    {
        ChromeLayoutInput li;
        li.width = 1440; li.height = 900; li.scale = 1.0f;
        li.shield_enabled = true; li.blocked_count = 0;
        const auto r0 = ComputeChromeLayout(li);
        assert(r0.shield_pill_compact && std::abs(r0.shield_pill.Width() - 24.0f) < 0.01f);

        li.blocked_count = 250;
        const auto r250 = ComputeChromeLayout(li);
        assert(r250.shield_pill_compact && std::abs(r250.shield_pill.Width() - 24.0f) < 0.01f);

        li.scale = 1.5f;
        const auto r_hidpi = ComputeChromeLayout(li);
        assert(r_hidpi.shield_pill_compact && std::abs(r_hidpi.shield_pill.Width() - 36.0f) < 0.01f);
    }

    // 211. v3.4.2: Toolbar right tools stay compact (3 core buttons) with Split View in App Menu
    {
        ChromeLayoutInput li;
        li.width = 1280; li.height = 800; li.scale = 1.0f;
        li.pinned_ext_count = 2;
        const auto r = ComputeChromeLayout(li);
        assert(r.visible_pinned_ext_count == 2 && !r.has_overflow_ext);
        assert(r.url_pill.Width() >= 600.0f);
    }

    }
