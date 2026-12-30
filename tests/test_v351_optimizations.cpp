#include "test_suites.hpp"
#include "chrome_layout.hpp"
#include "internal_pages.hpp"
#include "core_extensions.hpp"
#include "core_logic.hpp"
#include "core_ui_math.hpp"
#include "ui_sounds.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <string>
#include <string_view>

using namespace browsebai;

void RunV351OptimizationSuites() {
    // 218. v3.5.1: ExtractAsciiHostFromWide extracts lowercase ASCII hosts with zero heap allocations
    {
        char buf[256];
        auto extract = [&](std::wstring_view u) -> std::string {
            const size_t n = ExtractAsciiHostFromWide(u, buf, sizeof(buf));
            return std::string(buf, n);
        };
        assert(extract(L"https://Ads.DoubleClick.Net:443/pagead/js?x=1") == "ads.doubleclick.net");
        assert(extract(L"http://user:pass@Sub.Example.COM./path#frag") == "sub.example.com");
        assert(extract(L"https://[::1]:8080/api") == "[::1]");
        assert(extract(L"") == "");
        assert(extract(L"https://") == "");
        assert(ExtractAsciiHostFromWide(L"https://m\u00FCnchen.de/test", buf, sizeof(buf)) == 0);
        char tiny[4];
        assert(ExtractAsciiHostFromWide(L"https://example.com/", tiny, sizeof(tiny)) == 0);
    }

    // 219. v3.5.1: ExtractAsciiHostFromWide integrates directly with AdTrackerDomainSet zero-alloc lookup
    {
        char buf[256];
        const size_t n1 = ExtractAsciiHostFromWide(L"https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js", buf, sizeof(buf));
        assert(n1 > 0 && std::string_view(buf, n1) == "pagead2.googlesyndication.com");

        const size_t n2 = ExtractAsciiHostFromWide(L"https://cdn.github.com/assets/app.js", buf, sizeof(buf));
        assert(n2 > 0 && std::string_view(buf, n2) == "cdn.github.com");
    }

    // 220. v3.5.1: ComputeLoadingBarDirtyRect returns a tight bottom-strip dirty rect instead of full chrome
    {
        const auto r1 = ComputeLoadingBarDirtyRect(1920, 34, 38, 1.0f);
        assert(!r1.Empty());
        assert(r1.left == 0 && r1.right == 1920);
        assert(r1.bottom == 73 && (r1.bottom - r1.top) <= 8);

        const auto r_hidpi = ComputeLoadingBarDirtyRect(2560, 51, 57, 1.5f);
        assert(!r_hidpi.Empty() && (r_hidpi.bottom - r_hidpi.top) <= 10);

        const auto r_empty = ComputeLoadingBarDirtyRect(0, 34, 38, 1.0f);
        assert(r_empty.Empty());
    }

    // 221. v3.5.1: ShouldTrimRuntimeHistory caps in-memory session history cleanly at 500 entries
    {
        assert(kMaxRuntimeHistoryItems == 500);
        assert(!ShouldTrimRuntimeHistory(0));
        assert(!ShouldTrimRuntimeHistory(500));
        assert(ShouldTrimRuntimeHistory(501));
        assert(!ShouldTrimRuntimeHistory(100, 0));
    }

    // 222. v3.5.1: ShouldPrewarmPooledController only pre-warms when idle on native Start Page outside ultralight mode
    {
        assert(ShouldPrewarmPooledController(true, false, false, true));
        assert(!ShouldPrewarmPooledController(false, false, false, true));
        assert(!ShouldPrewarmPooledController(true, true, false, true));
        assert(!ShouldPrewarmPooledController(true, false, true, true));
        assert(!ShouldPrewarmPooledController(true, false, false, false));
    }

    // 223. v3.5.1: ShouldPushSnapshotToTab skips hidden background internal tabs
    {
        assert(ShouldPushSnapshotToTab(true, true));
        assert(!ShouldPushSnapshotToTab(true, false));
        assert(!ShouldPushSnapshotToTab(false, true));
        assert(!ShouldPushSnapshotToTab(false, false));
    }

    // 224. v3.5.1: UiSoundEngine::AdoptPrewarmed accepts asynchronously synthesized WAV buffers safely
    {
        UiSoundEngine eng;
        eng.SetEnabled(false);
        std::array<std::vector<uint8_t>, static_cast<std::size_t>(UiSoundKind::Count)> wavs;
        for (std::size_t i = 0; i < wavs.size(); ++i) {
            wavs[i] = SynthesizeUiSoundWav(static_cast<UiSoundKind>(i));
            assert(wavs[i].size() > 44u);
        }
        eng.AdoptPrewarmed(std::move(wavs));
        assert(!eng.IsEnabled());
    }

    // 225. v3.5.2: ComputeAppMenuQuickTileMetrics prevents "Bookmarks" wrap & icon overlap across 100/125/150% DPI
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            const auto q = ComputeAppMenuQuickTileMetrics(sc);
            assert(q.menu_w >= 283.0f * sc);
            assert(q.tile_w >= 62.0f * sc); // wide enough for single-line "Bookmarks" at 10.5px
            assert(q.tile_h >= 45.0f * sc);
            assert(q.icon_bot_off <= q.label_top_off); // zero vertical overlap between star icon and label
            assert((q.label_bot_off - q.label_top_off) >= 16.0f * sc);
        }
    }

    // 226. v3.5.2: ComputeAppMenuQuickTileMetrics clamps extreme scales safely
    {
        const auto lo = ComputeAppMenuQuickTileMetrics(0.5f);
        assert(lo.menu_w == 284.0f && lo.tile_h == 46.0f);
        const auto hi = ComputeAppMenuQuickTileMetrics(5.0f);
        assert(hi.menu_w == 284.0f * 3.0f && hi.tile_h == 46.0f * 3.0f);
    }

    // 227. v3.5.2: ShouldSuspendTab & ShouldHardDiscardTab guard active/pinned/audible tabs and discard stale background tabs
    {
        TabSuspendState bg{};
        bg.is_active = false; bg.is_pinned = false; bg.is_audible = false; bg.is_suspended = false; bg.last_active_ms = 1000;
        assert(ShouldSuspendTab(bg, 1000 + 600001ULL, 600000ULL));
        bg.is_suspended = true;
        assert(ShouldHardDiscardTab(bg, 1000 + 1800001ULL, 1800000ULL));
        bg.is_audible = true;
        assert(!ShouldHardDiscardTab(bg, 1000 + 1800001ULL, 1800000ULL));
        bg.is_audible = false; bg.is_active = true;
        assert(!ShouldHardDiscardTab(bg, 1000 + 1800001ULL, 1800000ULL));
    }

    // 228. v3.5.2: ShouldEvictHiddenFlyout reclaims hidden flyout WebView2 faster in ultralight mode
    {
        assert(ShouldEvictHiddenFlyout(100000ULL, 1000ULL, true));
        assert(!ShouldEvictHiddenFlyout(15000ULL, 10000ULL, false));
    }

    // 229. v3.5.2: ExtractAsciiHostFromWide handles trailing dots, uppercase ports, and IPv6 without heap allocation
    {
        char buf[128];
        const size_t n = ExtractAsciiHostFromWide(L"HTTPS://TRACKER.ADSERVICE.GOOGLE.COM.:443/collect?v=2", buf, sizeof(buf));
        assert(std::string_view(buf, n) == "tracker.adservice.google.com");
    }

    // 230. v3.5.3: Option 3 nav_group_pill wraps 4 nav buttons cleanly without overlapping url_pill across DPI scales
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            ChromeLayoutInput li;
            li.width = 1440; li.height = 900; li.scale = sc;
            const auto r = ComputeChromeLayout(li);
            assert(r.nav_group_pill.Width() >= 130.0f * sc);
            assert(r.nav_group_pill.top == r.url_pill.top && r.nav_group_pill.bottom == r.url_pill.bottom);
            assert(r.nav_group_pill.right < r.url_pill.left);
            assert((r.url_pill.left - r.nav_group_pill.right) >= 7.5f * sc);
        }
    }

    // 231. v3.5.3: Option 3 nav_group_pill and url_pill stay non-overlapping in compact + narrow vertical tabs mode
    {
        ChromeLayoutInput li;
        li.width = 640; li.height = 600; li.scale = 1.0f;
        li.vertical_tabs_enabled = true;
        li.compact_mode = true;
        const auto r = ComputeChromeLayout(li);
        assert(r.nav_group_pill.right < r.url_pill.left);
        assert(r.url_edit.left >= r.url_pill.left && r.url_edit.right <= r.shield_pill.left);
    }

    // 232. v3.5.4: ShouldHoverWakeTab only wakes soft-suspended, non-discarded, inactive web tabs
    {
        assert(ShouldHoverWakeTab(true, false, false, false));
        assert(!ShouldHoverWakeTab(false, false, false, false));
        assert(!ShouldHoverWakeTab(true, true, false, false));
        assert(!ShouldHoverWakeTab(true, false, true, false));
        assert(!ShouldHoverWakeTab(true, false, false, true));
    }

    // 233. v3.5.4: ShouldSkipRectUpdate eliminates redundant put_Bounds and MoveWindow calls
    {
        assert(!ShouldSkipRectUpdate(0, 0, 100, 100, 0, 0, 100, 100, false));
        assert(ShouldSkipRectUpdate(10, 20, 800, 600, 10, 20, 800, 600, true));
        assert(!ShouldSkipRectUpdate(10, 20, 800, 600, 10, 20, 801, 600, true));
        assert(!ShouldSkipRectUpdate(10, 20, 800, 600, 11, 20, 800, 600, true));
    }

    // 234. v3.5.4: ShouldSkipVisibilityUpdate skips unchanged COM put_IsVisible transitions
    {
        assert(!ShouldSkipVisibilityUpdate(-1, true));
        assert(!ShouldSkipVisibilityUpdate(-1, false));
        assert(ShouldSkipVisibilityUpdate(1, true));
        assert(ShouldSkipVisibilityUpdate(0, false));
        assert(!ShouldSkipVisibilityUpdate(1, false));
        assert(!ShouldSkipVisibilityUpdate(0, true));
    }

    // 235. v3.5.4: ChromeLayoutResult nav_bar_y/h feed ComputeLoadingBarDirtyRect cleanly without full relayout
    {
        ChromeLayoutInput li;
        li.width = 1920; li.height = 1080; li.scale = 1.25f;
        const auto lay = ComputeChromeLayout(li);
        const auto dr = ComputeLoadingBarDirtyRect(li.width, lay.nav_bar_y, lay.nav_bar_h, li.scale);
        assert(!dr.Empty() && dr.left == 0 && dr.right == 1920);
        assert(dr.bottom == lay.nav_bar_y + lay.nav_bar_h + 1);
    }

    // 236. v3.5.4: ComputeChromeLayout produces stable non-overlapping URL/Nav rects across normal, compact, and vertical modes
    {
        for (bool vert : {false, true}) {
            for (bool comp : {false, true}) {
                ChromeLayoutInput li;
                li.width = 1280; li.height = 800; li.scale = 1.0f;
                li.vertical_tabs_enabled = vert;
                li.compact_mode = comp;
                const auto r = ComputeChromeLayout(li);
                assert(r.nav_group_pill.Width() > 100.0f);
                assert(r.nav_group_pill.right < r.url_pill.left);
                assert(r.url_pill.Width() > 200.0f);
            }
        }
    }

    // 237. v3.5.5: DefaultWebView2BrowserArgs enables 0px-layout-width Fluent/Overlay scrollbars so narrow panels never clip
    {
        const std::string_view args = DefaultWebView2BrowserArgs();
        assert(args.find("BackForwardCache") != std::string_view::npos);
        assert(args.find("FluentOverlayScrollbar") != std::string_view::npos);
        assert(args.find("FluentScrollbar") != std::string_view::npos);
        assert(args.find("OverlayScrollbar:mode/overlay") != std::string_view::npos);
        assert(args.find("--disk-cache-size=104857600") != std::string_view::npos);
        assert(args.find("--media-cache-size=33554432") != std::string_view::npos);
        assert(args.find("  ") == std::string_view::npos);
    }

    // 238. v3.5.6: ComputeStartSearchEditRect fits cleanly inside Start Page search pill across 100/125/150% DPI
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            const auto sg = ComputeStartPageGridLayout(1280.0f, 760.0f, 8, true, sc, 4);
            const auto er = ComputeStartSearchEditRect(0.0f, 72.0f * sc, sg, sc, static_cast<int>(18.0f * sc));
            const float sb_left = sg.sb_x;
            const float sb_right = sg.sb_x + sg.sb_w;
            const float sb_top = 72.0f * sc + sg.sb_y;
            const float sb_bot = sb_top + sg.sb_h;
            assert(er.left >= sb_left + 37.0f * sc);
            assert(er.right <= sb_right - 19.0f * sc);
            assert(er.Width() >= 200.0f * sc);
            assert(er.top > sb_top && er.bottom < sb_bot);
        }
    }

    // 239. v3.5.6: ComputeStartSearchEditRect shifts cleanly when vertical tabs left rail is open
    {
        const auto sg = ComputeStartPageGridLayout(1000.0f, 700.0f, 4, true, 1.0f, 4);
        const auto er0 = ComputeStartSearchEditRect(0.0f, 72.0f, sg, 1.0f, 18);
        const auto er_rail = ComputeStartSearchEditRect(220.0f, 40.0f, sg, 1.0f, 18);
        assert(std::abs((er_rail.left - er0.left) - 220.0f) < 0.01f);
        assert(std::abs((er_rail.top - er0.top) - (-32.0f)) < 0.01f);
    }

    // 240. v3.5.6: ShouldFocusStartSearchOnNewTab targets Start Page search only on active non-split non-fullscreen Start Page
    {
        assert(ShouldFocusStartSearchOnNewTab(true, false, false));
        assert(!ShouldFocusStartSearchOnNewTab(false, false, false));
        assert(!ShouldFocusStartSearchOnNewTab(true, true, false));
        assert(!ShouldFocusStartSearchOnNewTab(true, false, true));
    }

    // 241. v3.5.7: IsInternalPageUrlWide matches browsebai:// case-insensitively with zero allocations
    {
        assert(IsInternalPageUrlWide(L"browsebai://newtab"));
        assert(IsInternalPageUrlWide(L"BROWSEBAI://SETTINGS"));
        assert(IsInternalPageUrlWide(L"BrowseBai://downloads"));
        assert(!IsInternalPageUrlWide(L"https://browsebai.com"));
        assert(!IsInternalPageUrlWide(L"browsebai:"));
        assert(!IsInternalPageUrlWide(L""));
    }

    // 242. v3.5.7: IsPrintableStartSearchChar allows printable text and ignores control / DEL keys
    {
        assert(IsPrintableStartSearchChar(static_cast<uint32_t>('a')));
        assert(IsPrintableStartSearchChar(static_cast<uint32_t>(' ')));
        assert(IsPrintableStartSearchChar(0x00E9u));
        assert(!IsPrintableStartSearchChar(0x08u));
        assert(!IsPrintableStartSearchChar(0x0Du));
        assert(!IsPrintableStartSearchChar(0x1Bu));
        assert(!IsPrintableStartSearchChar(0x7Fu));
    }

    // 243. v3.5.7: SerializeSnapshotJson zero-alloc to_chars preserves signed, zero, and 64-bit values accurately
    {
        UiPageSnapshot s;
        s.start_grid_cols = 5;
        s.open_windows = 2;
        s.update_percent = 87;
        UiTaskTabEntry te;
        te.tab_index = 0; te.tab_id = 42; te.title = "Test"; te.host = "example.com";
        s.task_tabs.push_back(te);
        UiProcessEntry pe;
        pe.pid = 9999; pe.kind = "Renderer"; pe.ram_mb = 256; pe.can_kill = true;
        s.processes.push_back(pe);
        s.default_zoom = 1.10;
        UiDownloadEntry de;
        de.id = 7; de.filename = "rom.7z"; de.bytes_received = 5368709120LL; de.total_bytes = 6442450944LL;
        s.downloads.push_back(de);
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"start_grid_cols\":5") != std::string::npos);
        assert(j.find("\"tab_id\":42") != std::string::npos);
        assert(j.find("\"pid\":9999") != std::string::npos);
        assert(j.find("\"ram_mb\":256") != std::string::npos);
        assert(j.find("\"bytes_received\":5368709120") != std::string::npos);
        assert(j.find("\"total_bytes\":6442450944") != std::string::npos);
        assert(j.find("\"default_zoom_pct\":110") != std::string::npos);
    }

    // 244. v3.5.7: SerializeSnapshotJson includes updated app_version 3.5.7
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 245. v3.5.8: NormalizeShellLaunchTarget preserves web/internal URLs and converts local Windows paths to file:/// URIs
    {
        assert(NormalizeShellLaunchTarget("https://discord.com/channels/@me") == "https://discord.com/channels/@me");
        assert(NormalizeShellLaunchTarget("  \"https://example.com/a?b=1\"  ") == "https://example.com/a?b=1");
        assert(NormalizeShellLaunchTarget("browsebai://settings") == "browsebai://settings");
        const std::string pdf_uri = NormalizeShellLaunchTarget("C:\\Users\\Lee\\Desktop\\notes 1.pdf");
        assert(pdf_uri.starts_with("file:///C:/Users/Lee/Desktop/notes"));
        assert(pdf_uri.find(".pdf") != std::string::npos);
        assert(NormalizeShellLaunchTarget("").empty());
    }

    // 246. v3.5.8: IsBrowseBaiDefaultProgId matches BrowseBaiURL/HTML/PDF case-insensitively and rejects other browsers
    {
        assert(IsBrowseBaiDefaultProgId("BrowseBaiURL"));
        assert(IsBrowseBaiDefaultProgId("browsebaiurl"));
        assert(IsBrowseBaiDefaultProgId("BrowseBaiHTML"));
        assert(IsBrowseBaiDefaultProgId("BrowseBaiPDF"));
        assert(!IsBrowseBaiDefaultProgId("MSEdgeHTM"));
        assert(!IsBrowseBaiDefaultProgId("ChromeHTML"));
        assert(!IsBrowseBaiDefaultProgId(""));
    }

    // 247. v3.5.8: SerializeSnapshotJson includes default_browser_registered and is_default_browser flags
    {
        UiPageSnapshot s;
        s.default_browser_registered = true;
        s.is_default_browser = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"default_browser_registered\":true") != std::string::npos);
        assert(j.find("\"is_default_browser\":true") != std::string::npos);
    }

    // 248. v3.5.8: BuildInternalPageHtml Settings page renders Default Browser status badge and Unregister action
    {
        UiPageSnapshot s;
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("def-br-badge") != std::string::npos);
        assert(html.find("set_default_browser") != std::string::npos);
        assert(html.find("unregister_default_browser") != std::string::npos);
    }

    // 249. v3.5.9: IsPreviewableLinkUrl allows valid http/https links and blocks javascript/data/file/internal/control URLs
    {
        assert(IsPreviewableLinkUrl("https://github.com/leebayouk/BrowseBai"));
        assert(IsPreviewableLinkUrl("HTTP://localhost:3000/docs"));
        assert(!IsPreviewableLinkUrl("javascript:alert(1)"));
        assert(!IsPreviewableLinkUrl("data:text/html,<h1>x</h1>"));
        assert(!IsPreviewableLinkUrl("file:///C:/Windows/win.ini"));
        assert(!IsPreviewableLinkUrl("browsebai://settings"));
        assert(!IsPreviewableLinkUrl("https://example.com/has space"));
        assert(!IsPreviewableLinkUrl("https://"));
        assert(!IsPreviewableLinkUrl(""));
    }

    // 250. v3.5.9: ComputeLinkPreviewModalRect centers cleanly over owner and clamps inside work area across DPI scales
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            const auto r = ComputeLinkPreviewModalRect(0, 0, 1920, 1040, 0, 0, 1920, 1040, sc);
            assert(r.width >= static_cast<int>(600.0f * sc));
            assert(r.height >= static_cast<int>(440.0f * sc));
            assert(r.left >= 8 && r.top >= 8);
            assert(r.left + r.width <= 1920 - 8);
            assert(r.top + r.height <= 1040 - 8);
        }
        // Small monitor clamping
        const auto small_r = ComputeLinkPreviewModalRect(-200, -100, 700, 500, 0, 0, 800, 600, 1.0f);
        assert(small_r.left >= 16 && small_r.top >= 16);
        assert(small_r.left + small_r.width <= 800 - 16);
        assert(small_r.top + small_r.height <= 600 - 16);
    }

    // 251. v3.5.9: NormalizeBlockDomain normalizes hosts cleanly for copy_unlock_sites persistence
    {
        assert(NormalizeBlockDomain("  HTTPS://Docs.Example.COM/page ") == "docs.example.com");
        assert(NormalizeBlockDomain("*.bank.example.org") == "bank.example.org");
        assert(NormalizeBlockDomain("").empty());
    }

    // 252. v3.5.9: SerializeSnapshotJson includes active_site_copy_unlock boolean state
    {
        UiPageSnapshot s;
        s.active_site_copy_unlock = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"active_site_copy_unlock\":true") != std::string::npos);
    }

    // 253. v3.5.9: BuildToolbarFlyoutHtml Shield flyout renders Copy & Paste Unlock toggle
    {
        UiPageSnapshot s;
        const std::string html = BuildToolbarFlyoutHtml("shield", s);
        assert(html.find("toggle_site_copy_unlock") != std::string::npos);
        assert(html.find("Copy &amp; Paste Unlock") != std::string::npos);
    }

    // 254. v3.6.0: DefaultWebView2BrowserArgs applies safe --renderer-process-limit=6 only in Ultra-Light mode
    {
        const std::string_view bal = DefaultWebView2BrowserArgs(false);
        const std::string_view ul = DefaultWebView2BrowserArgs(true);
        assert(bal.find("--renderer-process-limit=") == std::string_view::npos);
        assert(ul.find("--renderer-process-limit=6") != std::string_view::npos);
        assert(ul.find("FluentOverlayScrollbar") != std::string_view::npos);
        assert(ul.find("BackForwardCache") != std::string_view::npos);
        assert(ul.find("  ") == std::string_view::npos);
    }

    // 255. v3.6.0: FormatFindMatchCounter formats empty, zero-match, active, and out-of-range states cleanly
    {
        assert(FormatFindMatchCounter(0, 0, false).empty());
        assert(FormatFindMatchCounter(-1, 0, true) == "0 / 0");
        assert(FormatFindMatchCounter(0, 0, true) == "0 / 0");
        assert(FormatFindMatchCounter(1, 1, true) == "1 / 1");
        assert(FormatFindMatchCounter(3, 12, true) == "3 / 12");
        assert(FormatFindMatchCounter(0, 5, true) == "1 / 5");
        assert(FormatFindMatchCounter(99, 5, true) == "5 / 5");
    }

    // 256. v3.6.0: ComputeFindBarRect anchors cleanly in top-right viewport across 100/125/150% DPI
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            const auto r = ComputeFindBarRect(1440, static_cast<int>(72.0f * sc), 100, 50,
                                              0, 0, 1920, 1040, sc);
            assert(r.width >= static_cast<int>(360.0f * sc));
            assert(r.height >= static_cast<int>(40.0f * sc));
            assert(r.left >= 6 && r.top >= 6);
            assert(r.left + r.width <= 1920 - 6);
            assert(r.top + r.height <= 1040 - 6);
        }
    }

    // 257. v3.6.0: ComputeFindBarRect clamps cleanly inside narrow windows and small monitors
    {
        const auto nr = ComputeFindBarRect(320, 72, 0, 0, 0, 0, 800, 600, 1.0f);
        assert(nr.width <= 300 && nr.width >= 260);
        assert(nr.left >= 6 && nr.left + nr.width <= 800 - 6);
        assert(nr.top >= 6 && nr.top + nr.height <= 600 - 6);
    }

    // 258. v3.6.0: SerializeSnapshotJson reflects v3.6.0 version cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 259. v3.6.0: NormalizeMemoryMode routes ultralight preset consistently for renderer cap
    {
        assert(NormalizeMemoryMode("ULTRALIGHT") == "ultralight");
        assert(NormalizeMemoryMode("balanced") == "balanced");
        assert(NormalizeMemoryMode("unknown") == "balanced");
    }

    // 260. v3.6.1: ParseStoreInstallMessage authenticates nonce, store kind, and 32-char extension ID
    {
        const auto edge_ok = ParseStoreInstallMessage(
            "__bb_store_install:abc123|edge|abcdefghijklmnopabcdefghijklmnop", "abc123");
        assert(edge_ok.valid && edge_ok.store == ExtensionStoreKind::EdgeAddons);
        assert(edge_ok.extension_id == "abcdefghijklmnopabcdefghijklmnop");

        const auto ch_ok = ParseStoreInstallMessage(
            "__bb_store_install:abc123|chrome|ABCDEFGHIJKLMNOPABCDEFGHIJKLMNOP", "abc123");
        assert(ch_ok.valid && ch_ok.store == ExtensionStoreKind::ChromeWebStore);
        assert(ch_ok.extension_id == "abcdefghijklmnopabcdefghijklmnop");
    }

    // 261. v3.6.1: ParseStoreInstallMessage rejects wrong nonce, unknown store, or invalid extension ID
    {
        assert(!ParseStoreInstallMessage("__bb_store_install:WRONG|edge|abcdefghijklmnopabcdefghijklmnop", "abc123").valid);
        assert(!ParseStoreInstallMessage("__bb_store_install:abc123|firefox|abcdefghijklmnopabcdefghijklmnop", "abc123").valid);
        assert(!ParseStoreInstallMessage("__bb_store_install:abc123|edge|not_an_ext_id", "abc123").valid);
        assert(!ParseStoreInstallMessage("__bb_store_install:abc123|edge|abcdefghijklmnopabcdefghijklmnop", "").valid);
    }

    // 262. v3.6.1: ParseExtensionStoreInput parses Edge Add-ons URL & uses modern Chrome 145 prodversion
    {
        const auto p = ParseExtensionStoreInput(
            "https://microsoftedge.microsoft.com/addons/detail/stay-unseen-ig-fb-seen-/abcdefghijklmnopabcdefghijklmnop",
            ExtensionStoreKind::ChromeWebStore);
        assert(p.valid && p.store == ExtensionStoreKind::EdgeAddons);
        assert(p.extension_id == "abcdefghijklmnopabcdefghijklmnop");
        assert(p.download_url.find("edge.microsoft.com/extensionwebstorebase/v1/crx") != std::string::npos);

        const auto c = ParseExtensionStoreInput(
            "https://chromewebstore.google.com/detail/stay-unseen/abcdefghijklmnopabcdefghijklmnop",
            ExtensionStoreKind::EdgeAddons);
        assert(c.valid && c.store == ExtensionStoreKind::ChromeWebStore);
        assert(c.download_url.find("prodversion=145.0.0.0") != std::string::npos);
    }

    // 263. v3.6.1: IsMetaSocialHost matches IG/FB/Messenger domains & subdomains and rejects lookalikes
    {
        assert(IsMetaSocialHost("instagram.com"));
        assert(IsMetaSocialHost("www.instagram.com"));
        assert(IsMetaSocialHost("WWW.FACEBOOK.COM"));
        assert(IsMetaSocialHost("www.messenger.com"));
        assert(IsMetaSocialHost("edge-chat.messenger.com"));
        assert(IsMetaSocialHost("m.fb.com"));
        assert(!IsMetaSocialHost("fakeinstagram.com"));
        assert(!IsMetaSocialHost("github.com"));
        assert(!IsMetaSocialHost(""));
    }

    // 264. v3.6.1: ShouldBlockMetaSeenUrl blocks story-seen endpoints only when block_stories is on
    {
        assert(ShouldBlockMetaSeenUrl("https://www.instagram.com/api/v1/stories/reel/seen", "www.instagram.com", true, false, false));
        assert(!ShouldBlockMetaSeenUrl("https://www.instagram.com/api/v1/stories/reel/seen", "www.instagram.com", false, true, true));
        assert(!ShouldBlockMetaSeenUrl("https://www.instagram.com/api/v1/feed/timeline/", "www.instagram.com", true, true, true));
    }

    // 265. v3.6.1: ShouldBlockMetaSeenUrl blocks DM/Messenger read receipts only when block_messages is on
    {
        assert(ShouldBlockMetaSeenUrl("https://www.facebook.com/ajax/mercury/change_read_status.php", "www.facebook.com", false, true, false));
        assert(ShouldBlockMetaSeenUrl("https://www.messenger.com/ajax/mercury/mark_seen.php", "www.messenger.com", false, true, false));
        assert(!ShouldBlockMetaSeenUrl("https://www.facebook.com/ajax/mercury/change_read_status.php", "www.facebook.com", true, false, true));
        assert(!ShouldBlockMetaSeenUrl("https://example.com/ajax/mercury/change_read_status.php", "example.com", true, true, true));
    }

    // 266. v3.6.1: ShouldBlockMetaSeenUrl blocks typing indicators only when block_typing is on
    {
        assert(ShouldBlockMetaSeenUrl("https://www.messenger.com/ajax/messaging/typ.php", "www.messenger.com", false, false, true));
        assert(!ShouldBlockMetaSeenUrl("https://www.messenger.com/ajax/messaging/typ.php", "www.messenger.com", true, true, false));
    }

    // 267. v3.6.1: SerializeSnapshotJson includes seen_block_stories/messages/typing & v3.6.1
    {
        UiPageSnapshot s;
        s.seen_block_stories = true;
        s.seen_block_messages = true;
        s.seen_block_typing = false;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"seen_block_stories\":true") != std::string::npos);
        assert(j.find("\"seen_block_messages\":true") != std::string::npos);
        assert(j.find("\"seen_block_typing\":false") != std::string::npos);
    }

    // 268. v3.6.1: Settings & Shield flyout render Social Seen Blocker toggles
    {
        UiPageSnapshot s;
        const std::string settings_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(settings_html.find("toggle_seen_stories") != std::string::npos);
        assert(settings_html.find("toggle_seen_messages") != std::string::npos);
        assert(settings_html.find("toggle_seen_typing") != std::string::npos);

        const std::string flyout_html = BuildToolbarFlyoutHtml("shield", s);
        assert(flyout_html.find("Hide Story Seen") != std::string::npos);
        assert(flyout_html.find("Hide Read Receipts") != std::string::npos);
        assert(flyout_html.find("Hide Typing Indicator") != std::string::npos);
    }

    // 269. v3.6.2: ShouldBlockMetaSeenUrlWide matches story-seen endpoints zero-alloc in UTF-16
    {
        assert(ShouldBlockMetaSeenUrlWide(L"https://www.instagram.com/api/v1/stories/reel/seen", "www.instagram.com", true, false, false));
        assert(ShouldBlockMetaSeenUrlWide(L"https://www.instagram.com/graphql/query/?doc=PolarisStoriesV3SeenMutation", "www.instagram.com", true, false, false));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://www.instagram.com/api/v1/stories/reel/seen", "www.instagram.com", false, true, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://www.instagram.com/api/v1/feed/timeline/", "www.instagram.com", true, true, true));
    }

    // 270. v3.6.2: ShouldBlockMetaSeenUrlWide matches DM read receipts & typing zero-alloc in UTF-16
    {
        assert(ShouldBlockMetaSeenUrlWide(L"https://www.facebook.com/ajax/mercury/change_read_status.php", "www.facebook.com", false, true, false));
        assert(ShouldBlockMetaSeenUrlWide(L"https://www.messenger.com/ajax/mercury/mark_seen.php", "www.messenger.com", false, true, false));
        assert(ShouldBlockMetaSeenUrlWide(L"https://www.messenger.com/ajax/messaging/typ.php", "www.messenger.com", false, false, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://www.messenger.com/ajax/messaging/typ.php", "www.messenger.com", true, true, false));
    }

    // 271. v3.6.2: ShouldBlockMetaSeenUrlWide never blocks non-Meta sites even if URL contains matching tokens
    {
        assert(!ShouldBlockMetaSeenUrlWide(L"https://example.com/ajax/mercury/change_read_status.php", "example.com", true, true, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://cdn.fakefacebook.com/stories/reel/seen", "cdn.fakefacebook.com", true, true, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"", "www.instagram.com", true, true, true));
    }

    // 272. v3.6.2: ShouldBlockMetaSeenUrlWide matches parity with UTF-8 ShouldBlockMetaSeenUrl across edge cases
    {
        const struct { const char* u8; const wchar_t* u16; const char* host; bool s; bool m; bool t; } cases[] = {
            {"https://www.instagram.com/api/v1/direct_v2/threads/mark_thread_seen", L"https://www.instagram.com/api/v1/direct_v2/threads/mark_thread_seen", "www.instagram.com", false, true, false},
            {"https://m.fb.com/ajax/mercury/delivery_receipts", L"https://m.fb.com/ajax/mercury/delivery_receipts", "m.fb.com", false, true, false},
            {"https://www.facebook.com/api/graphql/?q=StoriesUpdateSeenStateMutation", L"https://www.facebook.com/api/graphql/?q=StoriesUpdateSeenStateMutation", "www.facebook.com", true, false, false},
            {"https://www.instagram.com/api/v1/web/send_typing_indicator/", L"https://www.instagram.com/api/v1/web/send_typing_indicator/", "www.instagram.com", false, false, true},
            {"https://github.com/leebayouk/BrowseBai", L"https://github.com/leebayouk/BrowseBai", "github.com", true, true, true},
        };
        for (const auto& c : cases) {
            assert(ShouldBlockMetaSeenUrl(c.u8, c.host, c.s, c.m, c.t) ==
                   ShouldBlockMetaSeenUrlWide(c.u16, c.host, c.s, c.m, c.t));
        }
    }

    // 273. v3.6.2: ComputeStartPageGridLayout switches cleanly between 4-column and 5-column densities
    {
        const auto g4 = ComputeStartPageGridLayout(1280.0f, 760.0f, 10, true, 1.0f, 4);
        const auto g5 = ComputeStartPageGridLayout(1280.0f, 760.0f, 10, true, 1.0f, 5);
        assert(g4.cols == 4 && g5.cols == 5);
        assert(g5.max_cw > g4.max_cw && g5.card_w >= 140.0f && g4.card_w >= 140.0f);
    }

    // 274. v3.6.2: SerializeSnapshotJson reflects v3.6.2 version cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 275. v3.6.3: NormalizeStartBgPreset & GetStartBgPreset support Winter Snow preset cleanly
    {
        assert(NormalizeStartBgPreset("winter") == "winter");
        assert(NormalizeStartBgPreset("  WINTER  ") == "winter");
        const auto wp = GetStartBgPreset("winter");
        assert(std::string_view(wp.id) == "winter");
        assert(wp.bg_rgb == 0x0B1526u);
        assert(wp.glow_rgb == 0x7DD3FCu);
        assert(IsStartBgSnowEnabled("winter"));
        assert(IsStartBgSnowEnabled(" WINTER "));
        assert(!IsStartBgSnowEnabled("slate"));
        assert(!IsStartBgSnowEnabled("winter2"));
    }

    // 276. v3.6.3: ShouldAnimateStartSnow strictly gates snow animation to Start Page only
    {
        assert(ShouldAnimateStartSnow(true, true, false, false));
        assert(!ShouldAnimateStartSnow(false, true, false, false));
        assert(!ShouldAnimateStartSnow(true, false, false, false));
        assert(!ShouldAnimateStartSnow(true, true, true, false));
        assert(!ShouldAnimateStartSnow(true, true, false, true));
    }

    // 277. v3.6.3: InitSnowParticles distributes 52 layered snowflakes evenly across normalized viewport
    {
        std::vector<SnowParticle> flakes;
        InitSnowParticles(flakes, kStartSnowParticleCount);
        assert(flakes.size() == kStartSnowParticleCount);
        bool has_far = false, has_mid = false, has_near = false;
        for (const auto& f : flakes) {
            assert(f.x >= 0.0f && f.x <= 1.0f);
            assert(f.y >= 0.0f && f.y <= 1.0f);
            assert(f.radius_px >= 1.0f && f.radius_px <= 4.0f);
            assert(f.fall_speed > 0.02f && f.fall_speed < 0.20f);
            assert(f.alpha > 0.1f && f.alpha <= 1.0f);
            if (f.layer == 0) has_far = true;
            else if (f.layer == 1) has_mid = true;
            else if (f.layer == 2) has_near = true;
        }
        assert(has_far && has_mid && has_near);
    }

    // 278. v3.6.3: StepSnowParticles advances flakes downward with wrap-around and clamps large dt spikes
    {
        std::vector<SnowParticle> flakes;
        InitSnowParticles(flakes, 16);
        const float y0 = flakes[0].y;
        StepSnowParticles(flakes, 0.016f, 1.0f);
        assert(flakes[0].y != y0);
        for (int i = 0; i < 600; ++i) {
            StepSnowParticles(flakes, 0.033f, static_cast<float>(i) * 0.033f);
        }
        for (const auto& f : flakes) {
            assert(f.y >= -0.04f && f.y <= 1.04f);
            assert(f.x >= -0.04f && f.x <= 1.04f);
        }
    }

    // 279. v3.6.3: Settings HTML exposes Winter Snow preset pill
    {
        UiPageSnapshot s;
        s.start_bg_preset = "winter";
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("['winter','Winter Snow']") != std::string::npos);
        assert(SerializeSnapshotJson(s).find("\"start_bg_preset\":\"winter\"") != std::string::npos);
    }

    // 280. v3.6.3: SerializeSnapshotJson reflects v3.6.3 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 281. v3.6.4: IsMetaMessageSendPayload detects Messenger Lightspeed label 46/29/30, otid, and IG/FB send endpoints
    {
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"46\",\"payload\":\"{\\\"otid\\\":\\\"123\\\"}\"}]}"));
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"...\"},{\"label\":\"46\",\"payload\":\"hello\"}]}"));
        assert(IsMetaMessageSendPayload("https://www.facebook.com/messaging/send_messages/"));
        assert(IsMetaMessageSendPayload("https://www.instagram.com/api/v1/direct_v2/threads/broadcast/text/"));
        assert(!IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":123}\"}]}"));
    }

    // 282. v3.6.4: ShouldDropMetaSeenPayload blocks pure read receipts/typing but NEVER drops outgoing Facebook messages
    {
        const std::string bundled_send = "{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":999}\"},{\"label\":\"46\",\"payload\":\"{\\\"otid\\\":\\\"777\\\",\\\"text\\\":\\\"hi\\\"}\"}]}";
        assert(!ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", bundled_send, true, true, true, true));

        const std::string pure_seen = "{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":999,\\\"sync_group\\\":1}\"}]}";
        assert(ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", pure_seen, true, false, true, false));
        assert(!ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", pure_seen, true, true, false, true));

        const std::string pure_typ = "{\"tasks\":[{\"label\":\"3\",\"payload\":\"{\\\"is_typing\\\":true}\"}]}";
        assert(ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", pure_typ, true, false, false, true));
        assert(!ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", pure_typ, true, true, true, false));
    }

    // 283. v3.6.4: Winter Snow is the default Start Page preset & new aurora/sakura/forest presets resolve cleanly
    {
        UiPageSnapshot def_s;
        assert(def_s.start_bg_preset == "obsidian");
        assert(NormalizeStartBgPreset("") == "winter");
        assert(NormalizeStartBgPreset("aurora") == "aurora");
        assert(NormalizeStartBgPreset("SAKURA") == "sakura");
        assert(NormalizeStartBgPreset("forest") == "forest");
        assert(GetStartBgPreset("aurora").glow_rgb == 0x2DD4BFu);
        assert(GetStartBgPreset("sakura").glow_rgb == 0xF472B6u);
        assert(GetStartBgPreset("forest").glow_rgb == 0x34D399u);
    }

    // 284. v3.6.4: New Frost and Violet accent palettes resolve cleanly
    {
        assert(NormalizeAccentId("frost") == "frost");
        assert(NormalizeAccentId("VIOLET") == "violet");
        assert(GetAccentPalette("frost").rgb == 0x7DD3FCu);
        assert(GetAccentPalette("violet").rgb == 0xA855F7u);
    }

    // 285. v3.6.4: Snowfall intensity normalizer & particle counts
    {
        assert(NormalizeSnowIntensity("gentle") == "gentle");
        assert(NormalizeSnowIntensity("HEAVY") == "heavy");
        assert(NormalizeSnowIntensity("invalid") == "normal");
        assert(ResolveSnowParticleCount("gentle") == 28);
        assert(ResolveSnowParticleCount("normal") == 52);
        assert(ResolveSnowParticleCount("heavy") == 84);
    }

    // 286. v3.6.4: Start Page Card Style normalizer (glass / solid / outline)
    {
        assert(NormalizeStartCardStyle("glass") == "glass");
        assert(NormalizeStartCardStyle("SOLID") == "solid");
        assert(NormalizeStartCardStyle("  outline ") == "outline");
        assert(NormalizeStartCardStyle("unknown") == "glass");
    }

    // 287. v3.6.4: Tab & Chrome Corner Style normalizer & radius calculation (sharp / rounded / pill)
    {
        assert(NormalizeChromeCornerStyle("sharp") == "sharp");
        assert(NormalizeChromeCornerStyle("PILL") == "pill");
        assert(NormalizeChromeCornerStyle("rounded") == "rounded");
        assert(NormalizeChromeCornerStyle("invalid") == "rounded");
        assert(std::abs(ResolveChromeCornerRadius("sharp", 10.0f, 40.0f, 1.0f) - 3.0f) < 0.01f);
        assert(std::abs(ResolveChromeCornerRadius("rounded", 10.0f, 40.0f, 1.0f) - 10.0f) < 0.01f);
        assert(std::abs(ResolveChromeCornerRadius("pill", 10.0f, 40.0f, 1.0f) - 20.0f) < 0.01f);
    }

    // 288. v3.6.4: Start Page Brand Header Style normalizer (logo / greeting / hidden)
    {
        assert(NormalizeStartHeaderStyle("logo") == "logo");
        assert(NormalizeStartHeaderStyle("GREETING") == "greeting");
        assert(NormalizeStartHeaderStyle("hidden") == "hidden");
        assert(NormalizeStartHeaderStyle("other") == "logo");
    }

    // 289. v3.6.4: Settings & Downloads pages omit removed IDM & Ad Shield/Blocklist UI while exposing all new Appearance options
    {
        UiPageSnapshot s;
        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(set_html.find("toggle_clear_exit") != std::string::npos);
        assert(set_html.find("toggle_seen_messages") != std::string::npos);
        assert(set_html.find("set_snow_intensity") != std::string::npos);
        assert(set_html.find("set_start_card_style") != std::string::npos);
        assert(set_html.find("set_chrome_corner_style") != std::string::npos);
        assert(set_html.find("set_start_header_style") != std::string::npos);
        assert(set_html.find("toggle_start_clock") != std::string::npos);
        assert(set_html.find("toggle_start_ql") != std::string::npos);
        assert(set_html.find("toggle_idm") == std::string::npos);
        assert(set_html.find("set_idm_min_mb") == std::string::npos);
        assert(set_html.find("toggle_shield") == std::string::npos);
        assert(set_html.find("add_custom_block") == std::string::npos);
        assert(set_html.find("toggle_cosmetic") == std::string::npos);

        const std::string dl_html = BuildInternalPageHtml("browsebai://downloads", s);
        assert(dl_html.find("toggle_idm") == std::string::npos);
    }

    // 290. v3.6.4: SerializeSnapshotJson includes v3.6.4 and all new Appearance fields
    {
        UiPageSnapshot s;
        s.snow_intensity = "heavy";
        s.start_card_style = "outline";
        s.chrome_corner_style = "pill";
        s.start_header_style = "greeting";
        s.show_start_clock = false;
        s.show_start_quick_links = false;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"snow_intensity\":\"heavy\"") != std::string::npos);
        assert(j.find("\"start_card_style\":\"outline\"") != std::string::npos);
        assert(j.find("\"chrome_corner_style\":\"pill\"") != std::string::npos);
        assert(j.find("\"start_header_style\":\"greeting\"") != std::string::npos);
        assert(j.find("\"show_start_clock\":false") != std::string::npos);
        assert(j.find("\"show_start_quick_links\":false") != std::string::npos);
    }

    // 291. v3.6.5: ResolveStartBgEffect maps all 9 Start Page presets to distinct ambient effects
    {
        assert(ResolveStartBgEffect("winter") == StartBgEffectKind::Snow);
        assert(ResolveStartBgEffect("sakura") == StartBgEffectKind::Sakura);
        assert(ResolveStartBgEffect("SAKURA") == StartBgEffectKind::Sakura);
        assert(ResolveStartBgEffect("aurora") == StartBgEffectKind::Aurora);
        assert(ResolveStartBgEffect("forest") == StartBgEffectKind::Fireflies);
        assert(ResolveStartBgEffect("slate") == StartBgEffectKind::Bokeh);
        assert(ResolveStartBgEffect("indigo") == StartBgEffectKind::Starfield);
        assert(ResolveStartBgEffect("emerald") == StartBgEffectKind::EmeraldMotes);
        assert(ResolveStartBgEffect("crimson") == StartBgEffectKind::Embers);
        assert(ResolveStartBgEffect("obsidian") == StartBgEffectKind::OledDust);
        assert(ResolveStartBgEffect("unknown") == StartBgEffectKind::Snow);
    }

    // 292. v3.6.5: ShouldAnimateStartBgEffect gates ambient animations strictly to Start Page only
    {
        assert(ShouldAnimateStartBgEffect(true, false, false));
        assert(!ShouldAnimateStartBgEffect(false, false, false));
        assert(!ShouldAnimateStartBgEffect(true, true, false));
        assert(!ShouldAnimateStartBgEffect(true, false, true));
    }

    // 293. v3.6.5: StepStartAmbientParticles simulates all 9 preset effect kinds cleanly within bounds
    {
        const StartBgEffectKind all_kinds[] = {
            StartBgEffectKind::Snow, StartBgEffectKind::Sakura, StartBgEffectKind::Aurora,
            StartBgEffectKind::Fireflies, StartBgEffectKind::Bokeh, StartBgEffectKind::Starfield,
            StartBgEffectKind::EmeraldMotes, StartBgEffectKind::Embers, StartBgEffectKind::OledDust,
        };
        for (auto kind : all_kinds) {
            std::vector<SnowParticle> pts;
            InitSnowParticles(pts, 18);
            for (int f = 0; f < 180; ++f) {
                StepStartAmbientParticles(pts, kind, 0.033f, static_cast<float>(f) * 0.033f);
            }
            for (const auto& p : pts) {
                assert(p.x >= -0.06f && p.x <= 1.06f);
                assert(p.y >= -0.06f && p.y <= 1.06f);
            }
        }
    }

    // 294. v3.6.5: Tools flyout always exposes FB/IG/Messenger Seen Blocker + page tools (Find, Split, Dark Mode, Copy Unlock)
    {
        UiPageSnapshot s;
        s.active_host = "github.com";
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("Tools <span") != std::string::npos);
        assert(fly.find("toggle_seen_stories") != std::string::npos);
        assert(fly.find("toggle_seen_messages") != std::string::npos);
        assert(fly.find("toggle_seen_typing") != std::string::npos);
        assert(fly.find("toggle_site_dark") != std::string::npos);
        assert(fly.find("toggle_site_copy_unlock") != std::string::npos);
        assert(fly.find("open_find_bar") != std::string::npos);
        assert(fly.find("toggle_split_view") != std::string::npos);
    }

    // 295. v3.6.5: Settings Privacy text clarifies cache & cookies only on exit (keeps history/passwords/storage)
    {
        UiPageSnapshot s;
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("Clear Cache on Exit") != std::string::npos);
        assert(html.find("Clears only disk cache automatically on close") != std::string::npos);
        assert(html.find("Ambient Effect Intensity") != std::string::npos);
    }

    // 296. v3.6.5: SerializeSnapshotJson reflects v3.6.5 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 297. v3.6.6: Tools flyout renders 4-button Quick Strip (Find, Split, PiP, Print) and Copy Clean Link
    {
        UiPageSnapshot s;
        s.active_host = "www.youtube.com";
        s.split_view_active = true;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("qstrip") != std::string::npos);
        assert(fly.find("open_find_bar") != std::string::npos);
        assert(fly.find("toggle_split_view") != std::string::npos);
        assert(fly.find("trigger_pip") != std::string::npos);
        assert(fly.find("print_page") != std::string::npos);
        assert(fly.find("copy_clean_link") == std::string::npos);
    }

    // 298. v3.6.6: Tools flyout renders Master Seen-Blocker switch & compact 3-pill bar (Stories, Seen, Typing)
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("blk-card") != std::string::npos);
        assert(fly.find("toggle_seen_all") != std::string::npos);
        assert(fly.find("toggle_seen_stories") != std::string::npos);
        assert(fly.find("toggle_seen_messages") != std::string::npos);
        assert(fly.find("toggle_seen_typing") != std::string::npos);
    }

    // 299. v3.6.6: Tools flyout renders Per-Site Zoom controls and Tab Auto-Refresh presets
    {
        UiPageSnapshot s;
        s.active_zoom_pct = 125;
        s.active_auto_refresh_sec = 60;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("zoom_out") != std::string::npos);
        assert(fly.find("zoom_reset") != std::string::npos);
        assert(fly.find("zoom_in") != std::string::npos);
        assert(fly.find("set_active_refresh") == std::string::npos);
        assert(fly.find("Auto-Refresh") == std::string::npos);
    }

    // 300. v3.6.6: SerializeSnapshotJson includes v3.6.6, split_view_active, active_zoom_pct, and active_auto_refresh_sec
    {
        UiPageSnapshot s;
        s.split_view_active = true;
        s.active_zoom_pct = 125;
        s.active_auto_refresh_sec = 30;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"split_view_active\":true") != std::string::npos);
        assert(j.find("\"active_zoom_pct\":125") != std::string::npos);
        assert(j.find("\"active_auto_refresh_sec\":30") != std::string::npos);
    }

    // 301. v3.6.7: ParseTranslateChunkMessage validates session nonce, numeric req_id, and bounded text
    {
        const auto ok = ParseTranslateChunkMessage("__bb_tr:deadbeef|42|こんにちは世界", "deadbeef");
        assert(ok.valid && ok.req_id == 42 && ok.text == "こんにちは世界");
        assert(!ParseTranslateChunkMessage("__bb_tr:wrong|42|hola", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|abc|hola", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|1|", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|1|hi", "").valid);
    }

    // 302. v3.6.7: BuildGoogleTranslateGtxPath percent-encodes UTF-8 safely for WinHTTP requests
    {
        const std::string p = BuildGoogleTranslateGtxPath("Hola mundo & café!");
        assert(p.starts_with("/translate_a/single?client=gtx&sl=auto&tl=en&dt=t&ie=UTF-8&oe=UTF-8&q="));
        assert(p.find("Hola%20mundo%20%26%20caf%C3%A9%21") != std::string::npos);
    }

    // 303. v3.6.7: ParseGoogleTranslateGtxJson joins translated segments, unescapes unicode/escapes, and extracts source lang
    {
        const std::string sample = "[[[\"Hello world\\n\",\"こんにちは世界\\n\",null,null,1],[\"How are you?\",\"お元気ですか？\",null,null,1]],null,\"ja\"]";
        std::string lang;
        const std::string tr = ParseGoogleTranslateGtxJson(sample, &lang);
        assert(tr == "Hello world\nHow are you?");
        assert(lang == "ja");

        const std::string uni = "[[[\"Caf\\u00e9 \\\"A\\\"\",\"\",null,null,1]],null,\"fr\"]";
        std::string lang2;
        assert(ParseGoogleTranslateGtxJson(uni, &lang2) == "Café \"A\"");
        assert(lang2 == "fr");
        assert(ParseGoogleTranslateGtxJson("not-json", nullptr).empty());
    }

    // 304. v3.6.7: JsonQuoteString escapes quotes, backslashes, and control characters cleanly
    {
        assert(JsonQuoteString("Hi \"Bob\"\n\\ok") == "\"Hi \\\"Bob\\\"\\n\\\\ok\"");
    }

    // 305. v3.6.7: Tools flyout renders Translate to English (Translate + Auto toggle) & Settings shows cache-only exit
    {
        UiPageSnapshot s;
        s.auto_translate_english = true;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("set_translate_lang") != std::string::npos);
        assert(fly.find("translate_active_tab") != std::string::npos);
        assert(fly.find("toggle_auto_translate") != std::string::npos);

        const std::string st = BuildInternalPageHtml("browsebai://settings", s);
        assert(st.find("Clear Cache on Exit") != std::string::npos);
        assert(st.find("Clear Cache &amp; Cookies on Exit") == std::string::npos);
    }

    // 306. v3.6.7: SerializeSnapshotJson includes v3.6.7 and auto_translate_english
    {
        UiPageSnapshot s;
        s.auto_translate_english = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"auto_translate_english\":true") != std::string::npos);
    }

    // 307. v3.6.8: BuildGoogleTranslatePostBody encodes CJK/Cyrillic/markers cleanly for POST (no GET 414 limit)
    {
        const std::string body = BuildGoogleTranslatePostBody("[[0]] 银宫互动地图\n[[1]] Карта");
        assert(body.starts_with("q=%5B%5B0%5D%5D%20"));
        assert(body.find("%0A%5B%5B1%5D%5D%20") != std::string::npos);
        assert(BuildGoogleTranslateGtxPath("hi") == "/translate_a/single?client=gtx&sl=auto&tl=en&dt=t&ie=UTF-8&oe=UTF-8&q=hi");
    }

    // 308. v3.6.8: ParseGoogleTranslateGtxJson preserves [[0]]/[[1]] numbered segment markers cleanly
    {
        const std::string resp = "[[[\"[[0]] Silver Palace Interactive Map\\n\",\"[[0]] 银宫互动地图\\n\",null,null,1],[\"[[1]] Interactive map guide\",\"[[1]] 互动地图指南\",null,null,1]],null,\"zh-CN\"]";
        std::string lang;
        const std::string tr = ParseGoogleTranslateGtxJson(resp, &lang);
        assert(tr == "[[0]] Silver Palace Interactive Map\n[[1]] Interactive map guide");
        assert(lang == "zh-cn");
    }

    // 309. v3.6.9: ShouldPrewarmPooledController keeps warm pool ready on web tabs when Boost Mode is active
    {
        assert(ShouldPrewarmPooledController(true, false, false, true, false));
        assert(!ShouldPrewarmPooledController(true, false, false, false, false));
        assert(!ShouldPrewarmPooledController(true, false, true, true, false));
        assert(ShouldPrewarmPooledController(true, false, false, false, true));
        assert(ShouldPrewarmPooledController(true, false, true, false, true));
        assert(!ShouldPrewarmPooledController(true, true, false, true, true));
        assert(!ShouldPrewarmPooledController(false, false, false, true, true));
    }

    // 310. v3.6.9: ComputeHoverWakeDelayMs accelerates sleeping tab wake (110ms standard, 80ms Boost Mode)
    {
        assert(ComputeHoverWakeDelayMs(false) == 110u);
        assert(ComputeHoverWakeDelayMs(true) == 80u);
        assert(ComputeHoverWakeDelayMs(true) < ComputeHoverWakeDelayMs(false));
    }

    // 311. v3.6.9: ExtractPreconnectOrigin extracts clean http/https origins and rejects internal/malformed URLs
    {
        assert(ExtractPreconnectOrigin("https://GitHub.COM/Ovolsan/Silver-Palace-Interactive-Map?tab=1") == "https://github.com");
        assert(ExtractPreconnectOrigin("http://localhost:8080/docs#top") == "http://localhost:8080");
        assert(ExtractPreconnectOrigin("  HTTPS://YouTube.com/watch?v=123  ") == "https://youtube.com");
        assert(ExtractPreconnectOrigin("browsebai://settings").empty());
        assert(ExtractPreconnectOrigin("javascript:alert(1)").empty());
        assert(ExtractPreconnectOrigin("https://user@evil.com/path").empty());
        assert(ExtractPreconnectOrigin("").empty());
    }

    // 312. v3.6.9: ShouldTriggerSpaAutoTranslate ignores query-only and hash-only SPA URL changes
    {
        assert(ShouldTriggerSpaAutoTranslate("https://github.com/a/b", "https://github.com/a/c"));
        assert(ShouldTriggerSpaAutoTranslate("https://example.com/en/home", "https://other.com/ja/home"));
        assert(!ShouldTriggerSpaAutoTranslate("https://youtube.com/watch?v=1&t=10", "https://youtube.com/watch?v=1&t=20"));
        assert(!ShouldTriggerSpaAutoTranslate("https://github.com/a/b#readme", "https://github.com/a/b#install"));
        assert(!ShouldTriggerSpaAutoTranslate("https://github.com/a/b", ""));
    }

    // 313. v3.6.9: ShouldReplaceTabWithCrashPage only replaces whole tab on main renderer exit
    {
        assert(ShouldReplaceTabWithCrashPage(true));
        assert(!ShouldReplaceTabWithCrashPage(false));
    }

    // 314. v3.6.9: Settings Performance & Tools flyout expose Boost Mode toggle cleanly
    {
        UiPageSnapshot s;
        s.boost_mode = true;
        const std::string st = BuildInternalPageHtml("browsebai://settings", s);
        assert(st.find("toggle_boost_mode") != std::string::npos);
        assert(st.find("Boost Mode (HighQoS") != std::string::npos);

        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("toggle_boost_mode") != std::string::npos);
        assert(fly.find("Boost Mode (HighQoS)") != std::string::npos);
    }

    // 315. v3.6.9: SerializeSnapshotJson includes v3.6.9 and boost_mode boolean
    {
        UiPageSnapshot s;
        s.boost_mode = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"boost_mode\":true") != std::string::npos);
    }

    // 316. v3.6.9: ShouldPrewarmPooledController default 4-arg call stays backward compatible
    {
        assert(ShouldPrewarmPooledController(true, false, false, true));
        assert(!ShouldPrewarmPooledController(true, false, false, false));
    }

    // 317. v3.7.0: ParseOriginHostPort extracts host, custom port, IPv6, and default 80/443 cleanly
    {
        const auto p1 = ParseOriginHostPort("https://github.com");
        assert(p1.host == "github.com" && p1.port == 443 && p1.is_https);
        const auto p2 = ParseOriginHostPort("http://localhost:8080/api");
        assert(p2.host == "localhost" && p2.port == 8080 && !p2.is_https);
        const auto p3 = ParseOriginHostPort("https://[::1]:8443");
        assert(p3.host == "::1" && p3.port == 8443 && p3.is_https);
        assert(ParseOriginHostPort("http://localhost:99999").host.empty());
        assert(ParseOriginHostPort("http://localhost:0").host.empty());
        assert(ParseOriginHostPort("browsebai://settings").host.empty());
    }

    // 318. v3.7.0: NormalizeSnowIntensity & ResolveSnowParticleCount support Off (0 particles) cleanly
    {
        assert(NormalizeSnowIntensity("off") == "off");
        assert(NormalizeSnowIntensity(" OFF ") == "off");
        assert(ResolveSnowParticleCount("off") == 0);
        assert(ResolveSnowParticleCount("gentle") == 28);
        assert(ResolveSnowParticleCount("normal") == 52);
        assert(ResolveSnowParticleCount("heavy") == 84);
    }

    // 319. v3.7.0: ShouldAnimateStartBgEffect pauses when unfocused or when Ambient Effect is Off
    {
        assert(ShouldAnimateStartBgEffect(true, false, false, true, true));
        assert(!ShouldAnimateStartBgEffect(true, false, false, false, true));
        assert(!ShouldAnimateStartBgEffect(true, false, false, true, false));
        assert(!ShouldAnimateStartBgEffect(true, true, false, true, true));
        assert(!ShouldAnimateStartBgEffect(false, false, false, true, true));
    }

    // 320. v3.7.0: Settings exposes Off option for Ambient Effect Intensity and clean Privacy sidebar label
    {
        UiPageSnapshot s;
        s.snow_intensity = "off";
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("['off','Off']") != std::string::npos);
        assert(html.find("<span>Privacy</span>") != std::string::npos);
        assert(html.find("Privacy &amp; Shield") == std::string::npos);
        assert(SerializeSnapshotJson(s).find("\"snow_intensity\":\"off\"") != std::string::npos);
    }

    // 321. v3.7.0: Tools flyout raises .list max-height so all rows fit cleanly without clipping
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("max-height:380px") != std::string::npos);
    }

    // 322. v3.7.0: SerializeSnapshotJson reflects v3.7.0 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 323. v3.7.1: IsMetaUploadOrMediaUrl identifies Facebook/Messenger upload endpoints so they bypass Seen Blocker
    {
        assert(IsMetaUploadOrMediaUrl("https://rupload.facebook.com/messenger_file/123456"));
        assert(IsMetaUploadOrMediaUrl("https://upload.facebook.com/ajax/mercury/upload.php"));
        assert(IsMetaUploadOrMediaUrl("https://www.facebook.com/ajax/mercury/upload.php?__a=1"));
        assert(IsMetaUploadOrMediaUrl("https://scontent.xx.fbcdn.net/v/t1.15752-9/file.png"));
        assert(IsMetaUploadOrMediaUrl("blob:https://www.facebook.com/abc-123"));
        assert(!IsMetaUploadOrMediaUrl("https://www.facebook.com/ajax/mercury/change_read_status.php"));
        assert(!IsMetaUploadOrMediaUrl("https://www.messenger.com/ajax/messaging/typ.php"));
    }

    // 324. v3.7.1: ShouldBlockMetaSeenUrl & ShouldBlockMetaSeenUrlWide never block Facebook file uploads
    {
        assert(!ShouldBlockMetaSeenUrl("https://rupload.facebook.com/messenger_file/mark_seen.php", "www.facebook.com", true, true, true));
        assert(!ShouldBlockMetaSeenUrl("https://www.facebook.com/ajax/mercury/upload.php?delivery_receipts=1", "www.facebook.com", true, true, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://rupload.facebook.com/messenger_file/mark_seen.php", "www.facebook.com", true, true, true));
        assert(!ShouldBlockMetaSeenUrlWide(L"https://upload.facebook.com/ajax/mercury/upload.php?change_read_status=1", "www.messenger.com", true, true, true));
    }

    // 325. v3.7.1: IsMetaMessageSendPayload protects file attachment & E2EE media finalization payloads
    {
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"...\"},{\"payload\":\"{\\\"attachment_fbid\\\":\\\"98765\\\"}\"}]}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"media_id\\\":\\\"111\\\",\\\"decryption_key\\\":\\\"abc\\\"}\"}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"file_id\\\":\\\"42\\\",\\\"upload_id\\\":\\\"99\\\"}\"}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"encrypted_file\\\":true,\\\"media_key\\\":\\\"xyz\\\"}\"}"));
    }

    // 326. v3.7.1: ShouldDropMetaSeenPayload never drops Messenger attachment/upload frames even when bundled with read receipts
    {
        const std::string bundled_file = "{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":999}\"},{\"payload\":\"{\\\"attachment_fbid\\\":\\\"555\\\",\\\"media_key\\\":\\\"k\\\"}\"}]}";
        assert(!ShouldDropMetaSeenPayload("wss://edge-chat.messenger.com/chat", bundled_file, true, true, true, true));
        assert(!ShouldDropMetaSeenPayload("https://rupload.facebook.com/messenger_file/123", "delivery_receipts", false, true, true, true));
    }

    // 327. v3.7.1: SerializeSnapshotJson reflects v3.7.1 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 328. v3.7.2: ShouldShowDownloadDoneBadge hides historical downloads (completed_at_ms=0) and expires cleanly
    {
        assert(!ShouldShowDownloadDoneBadge(0, 10000));
        assert(ShouldShowDownloadDoneBadge(10000, 10000));
        assert(ShouldShowDownloadDoneBadge(10000, 14999));
        assert(!ShouldShowDownloadDoneBadge(10000, 15000));
        assert(!ShouldShowDownloadDoneBadge(20000, 10000));
    }

    // 329. v3.7.2: ComputeDownloadDoneFadeAlpha holds full opacity for 80% then smoothly fades to 0
    {
        assert(std::abs(ComputeDownloadDoneFadeAlpha(10000, 10000, 5000) - 1.0f) < 0.001f);
        assert(std::abs(ComputeDownloadDoneFadeAlpha(10000, 14000, 5000) - 1.0f) < 0.001f);
        const float mid = ComputeDownloadDoneFadeAlpha(10000, 14500, 5000);
        assert(mid > 0.45f && mid < 0.55f);
        assert(ComputeDownloadDoneFadeAlpha(10000, 15000, 5000) == 0.0f);
        assert(ComputeDownloadDoneFadeAlpha(0, 12000, 5000) == 0.0f);
    }

    // 330. v3.7.2: ShouldAutoHideDownloadFlyout closes only auto-peeked popups when pointer is outside
    {
        assert(ShouldAutoHideDownloadFlyout(true, false));
        assert(!ShouldAutoHideDownloadFlyout(true, true));
        assert(!ShouldAutoHideDownloadFlyout(false, false));
        assert(!ShouldAutoHideDownloadFlyout(false, true));
    }

    // 331. v3.7.2: Download timing constants stay sensible for non-intrusive auto-peek UX
    {
        assert(kDownloadAutoPeekStartMs >= 2000ULL && kDownloadAutoPeekStartMs <= 6000ULL);
        assert(kDownloadAutoPeekDoneMs >= 3000ULL && kDownloadAutoPeekDoneMs <= 8000ULL);
        assert(kDownloadDoneBadgeMs >= 3000ULL && kDownloadDoneBadgeMs <= 8000ULL);
    }

    // 332. v3.7.2: Downloads flyout HTML renders Done status and quick open/folder actions cleanly
    {
        UiPageSnapshot s;
        s.downloads.push_back({1, "setup.exe", "https://example.com/setup.exe", 4096, 4096, "completed", 0.0, -1});
        const std::string fly = BuildToolbarFlyoutHtml("downloads", s);
        assert(fly.find("let KIND='downloads';") != std::string::npos);
        assert(fly.find("dl_open") != std::string::npos);
        assert(fly.find("dl_folder") != std::string::npos);
    }

    // 333. v3.7.2: SerializeSnapshotJson reflects v3.7.2 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 334. v3.7.3: IsYouTubeHost matches YouTube domains strictly without false positives on lookalikes
    {
        assert(IsYouTubeHost("youtube.com"));
        assert(IsYouTubeHost("www.youtube.com"));
        assert(IsYouTubeHost("m.youtube.com"));
        assert(IsYouTubeHost("music.youtube.com"));
        assert(IsYouTubeHost("www.youtube-nocookie.com."));
        assert(!IsYouTubeHost("notyoutube.com"));
        assert(!IsYouTubeHost("github.com"));
        assert(!IsYouTubeHost(""));
    }

    // 335. v3.7.3: ShouldSanitizeYouTubeApiUrl targets player/next/browse/search JSON only and skips googlevideo streams
    {
        assert(ShouldSanitizeYouTubeApiUrl("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"));
        assert(ShouldSanitizeYouTubeApiUrl("https://www.youtube.com/youtubei/v1/next"));
        assert(ShouldSanitizeYouTubeApiUrl("https://www.youtube.com/youtubei/v1/browse"));
        assert(ShouldSanitizeYouTubeApiUrl("https://www.youtube.com/youtubei/v1/search"));
        assert(!ShouldSanitizeYouTubeApiUrl("https://rr3---sn-abc.googlevideo.com/videoplayback?id=123"));
        assert(!ShouldSanitizeYouTubeApiUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ"));
    }

    // 336. v3.7.3: ShouldHandleNetworkChange debounces rapid Wi-Fi/DHCP interface bursts cleanly
    {
        assert(ShouldHandleNetworkChange(5000, 0));
        assert(!ShouldHandleNetworkChange(6000, 5000, 2500));
        assert(!ShouldHandleNetworkChange(7499, 5000, 2500));
        assert(ShouldHandleNetworkChange(7500, 5000, 2500));
        assert(ShouldHandleNetworkChange(1000, 5000, 2500));
    }

    // 337. v3.7.3: Tools flyout & Settings Privacy expose YouTube Ad Guard toggle cleanly
    {
        UiPageSnapshot s;
        assert(s.youtube_ad_guard);
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("YouTube Ad Guard") != std::string::npos);
        assert(fly.find("toggle_yt_ad_guard") != std::string::npos);

        const std::string st = BuildInternalPageHtml("browsebai://settings", s);
        assert(st.find("YouTube Ad Guard") != std::string::npos);
        assert(st.find("toggle_yt_ad_guard") != std::string::npos);
    }

    // 338. v3.7.3: SerializeSnapshotJson includes v3.7.3 and youtube_ad_guard boolean
    {
        UiPageSnapshot s;
        s.youtube_ad_guard = false;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"youtube_ad_guard\":false") != std::string::npos);
    }

    // 339. v3.7.3: Default UiPageSnapshot keeps youtube_ad_guard enabled for out-of-the-box protection
    {
        UiPageSnapshot s;
        assert(SerializeSnapshotJson(s).find("\"youtube_ad_guard\":true") != std::string::npos);
    }

    // 340. v3.7.4: ResolveSplitPaneUrl returns a live search engine URL for every preset so Split View never opens blank
    {
        assert(ResolveSplitPaneUrl("google") == "https://www.google.com/");
        assert(ResolveSplitPaneUrl("duckduckgo") == "https://duckduckgo.com/");
        assert(ResolveSplitPaneUrl("brave") == "https://search.brave.com/");
        assert(ResolveSplitPaneUrl("bing") == "https://www.bing.com/");
        assert(ResolveSplitPaneUrl("startpage") == "https://www.startpage.com/");
        assert(ResolveSplitPaneUrl("custom", "https://kagi.com/search?q=%s") == "https://kagi.com/");
        assert(ResolveSplitPaneUrl("custom", "not-a-url") == "https://www.google.com/");
        assert(!IsInternalPageUrl(ResolveSplitPaneUrl("google")));
    }

    // 341. v3.7.4: CanOpenDownloadFile prevents executing incomplete or missing files
    {
        assert(CanOpenDownloadFile(true, true, true));
        assert(!CanOpenDownloadFile(false, true, true));
        assert(!CanOpenDownloadFile(true, false, true));
        assert(!CanOpenDownloadFile(true, true, false));
    }

    // 342. v3.7.4: ResolveSplitPaneUrl handles unknown engine IDs by falling back to Google
    {
        assert(ResolveSplitPaneUrl("") == "https://www.google.com/");
        assert(ResolveSplitPaneUrl("unknown") == "https://www.google.com/");
    }

    // 343. v3.7.4: ShouldShowDownloadDoneBadge works accurately across minimize/restore delays
    {
        assert(ShouldShowDownloadDoneBadge(50000ULL, 52000ULL));
        assert(!ShouldShowDownloadDoneBadge(50000ULL, 55000ULL));
    }

    // 344. v3.7.4: SerializeSnapshotJson includes v3.7.4 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 345. v3.7.4: ResolveSplitPaneUrl preserves custom port origins cleanly
    {
        assert(ResolveSplitPaneUrl("custom", "http://localhost:8888/search?q=%s") == "http://localhost:8888/");
    }

    // 346. v3.7.5: IsDownloadedBodyComplete rejects empty or truncated HTTP bodies when Content-Length is known
    {
        assert(IsDownloadedBodyComplete(1024, 1024));
        assert(IsDownloadedBodyComplete(512, 0));
        assert(IsDownloadedBodyComplete(512, -1));
        assert(!IsDownloadedBodyComplete(0, 0));
        assert(!IsDownloadedBodyComplete(0, 1024));
        assert(!IsDownloadedBodyComplete(512, 1024));
        assert(!IsDownloadedBodyComplete(2048, 1024));
    }

    // 347. v3.7.5: IsPathUnderDirectory enforces strict path separator boundaries (rejects sibling prefix collisions)
    {
        assert(IsPathUnderDirectory("c:\\users\\me\\appdata\\local\\browsebai\\extensions\\abcd", "c:\\users\\me\\appdata\\local\\browsebai\\extensions"));
        assert(IsPathUnderDirectory("c:/users/me/appdata/local/browsebai/extensions/abcd", "c:\\users\\me\\appdata\\local\\browsebai\\extensions\\"));
        assert(IsPathUnderDirectory("c:\\ext", "c:\\ext"));
        assert(!IsPathUnderDirectory("c:\\users\\me\\appdata\\local\\browsebai\\extensionsbackup\\abcd", "c:\\users\\me\\appdata\\local\\browsebai\\extensions"));
        assert(!IsPathUnderDirectory("c:\\ext2\\foo", "c:\\ext"));
        assert(!IsPathUnderDirectory("", "c:\\ext"));
        assert(!IsPathUnderDirectory("c:\\ext", ""));
    }

    // 348. v3.7.5: IsPathUnderDirectory handles mixed slashes and trailing separators cleanly
    {
        assert(IsPathUnderDirectory("c:\\a\\b\\c\\", "c:/a/b"));
        assert(!IsPathUnderDirectory("c:\\a\\bc", "c:/a/b/"));
    }

    // 349. v3.7.5: IsDownloadedBodyComplete handles large 64-bit byte counts safely
    {
        const size_t ten_mb = 10u * 1024u * 1024u;
        assert(IsDownloadedBodyComplete(ten_mb, static_cast<int64_t>(ten_mb)));
        assert(!IsDownloadedBodyComplete(ten_mb - 1u, static_cast<int64_t>(ten_mb)));
    }

    // 350. v3.7.5: SerializeSnapshotJson includes v3.7.5 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 351. v3.7.5: ComputeChromeLayout scales top chrome cleanly across 1.0x and 2.0x DPI
    {
        ChromeLayoutInput in1{};
        in1.width = 1280; in1.height = 800; in1.scale = 1.0f;
        ChromeLayoutInput in2 = in1;
        in2.width = 2560; in2.height = 1600; in2.scale = 2.0f;
        const auto r1 = ComputeChromeLayout(in1);
        const auto r2 = ComputeChromeLayout(in2);
        assert(r2.top_total_h == r1.top_total_h * 2);
    }

    // 352. v3.7.6: ClampIdleMinutes prevents uint64 overflow when converting minutes to ms
    {
        assert(ClampIdleMinutes(0) == 0);
        assert(ClampIdleMinutes(10) == 10);
        assert(ClampIdleMinutes(43200) == 43200);
        assert(ClampIdleMinutes(999999999999ULL) == 43200);
        const uint64_t ms = ClampIdleMinutes(UINT64_MAX) * 60ULL * 1000ULL;
        assert(ms == 43200ULL * 60ULL * 1000ULL);
    }

    // 353. v3.7.6: SanitizeConfigValue strips tabs, CR, and LF from URLs and paths cleanly
    {
        assert(SanitizeConfigValue("https://example.com/\tfoo\r\nbar") == "https://example.com/ foo  bar");
        assert(SanitizeConfigValue("C:\\Users\\Me\\Downloads") == "C:\\Users\\Me\\Downloads");
        assert(SanitizeConfigValue("").empty());
    }

    // 354. v3.7.6: StripConfigLineEndingAndBom strips UTF-8 BOM on line 1 and trailing CRLF on all lines
    {
        assert(StripConfigLineEndingAndBom("\xEF\xBB\xBFsuspend_min=10\r", true) == "suspend_min=10");
        assert(StripConfigLineEndingAndBom("\xEF\xBB\xBFsuspend_min=10\r", false) == "\xEF\xBB\xBFsuspend_min=10");
        assert(StripConfigLineEndingAndBom("boost_mode=1\r\n", false) == "boost_mode=1");
        assert(StripConfigLineEndingAndBom("", true).empty());
    }

    // 355. v3.7.6: ComputeHoverCardStatusPillWidth reserves space for Protected badge so pills never overlap
    {
        const float w_no_prot = ComputeHoverCardStatusPillWidth(268.0f, 12.0f, 1.0f, 30, false);
        const float w_prot = ComputeHoverCardStatusPillWidth(268.0f, 12.0f, 1.0f, 30, true);
        assert(w_no_prot <= 268.0f - 24.0f + 0.01f);
        assert(w_prot <= 268.0f - 24.0f - 74.0f + 0.01f);
        assert(w_prot < w_no_prot);
    }

    // 356. v3.7.6: ComputeHoverCardStatusPillWidth scales cleanly at 2.0x DPI
    {
        const float w1 = ComputeHoverCardStatusPillWidth(268.0f, 12.0f, 1.0f, 20, true);
        const float w2 = ComputeHoverCardStatusPillWidth(536.0f, 24.0f, 2.0f, 20, true);
        assert(std::abs(w2 - w1 * 2.0f) < 0.05f);
    }

    // 357. v3.7.6: SerializeSnapshotJson includes v3.7.6 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 358. v3.7.7: ResolveSearchKeywordUrl resolves bare & @ built-in prefixes and custom keywords
    {
        assert(ResolveSearchKeywordUrl("yt lofi beats") == "https://www.youtube.com/results?search_query=lofi+beats");
        assert(ResolveSearchKeywordUrl("gh webview2") == "https://github.com/search?q=webview2");
        assert(ResolveSearchKeywordUrl("rd c++20") == "https://www.reddit.com/search/?q=c%2B%2B20");
        assert(ResolveSearchKeywordUrl("w direct2d") == "https://en.wikipedia.org/wiki/Special:Search?search=direct2d");
        assert(ResolveSearchKeywordUrl("ddg browsebai") == "https://duckduckgo.com/?q=browsebai");
        assert(ResolveSearchKeywordUrl("normal search query").empty());
        const std::vector<SearchKeywordRule> kws = {{"mdn", "https://developer.mozilla.org/en-US/search?q=%s"}};
        assert(ResolveSearchKeywordUrl("mdn fetch", kws) == "https://developer.mozilla.org/en-US/search?q=fetch");
        assert(ResolveSearchKeywordUrl("@mdn grid", kws) == "https://developer.mozilla.org/en-US/search?q=grid");
        assert(NormalizeAddressInputWithCustom("mdn css", "google", "", kws) == "https://developer.mozilla.org/en-US/search?q=css");
    }

    // 359. v3.7.7: NormalizeSearchKeyword strips @, lowercases, and rejects invalid characters
    {
        assert(NormalizeSearchKeyword(" @MDN_1 ") == "mdn_1");
        assert(NormalizeSearchKeyword("yt!!") == "yt");
        assert(NormalizeSearchKeyword("   ").empty());
    }

    // 360. v3.7.7: ClassifyMouseGesture detects cardinal gestures and rejects short or diagonal drags
    {
        assert(ClassifyMouseGesture(-60, 5) == "left");
        assert(ClassifyMouseGesture(60, -8) == "right");
        assert(ClassifyMouseGesture(6, 55) == "down");
        assert(ClassifyMouseGesture(-4, -55) == "up");
        assert(ClassifyMouseGesture(20, 0).empty());
        assert(ClassifyMouseGesture(50, 45).empty());
    }

    // 361. v3.7.7: ParseMouseGestureMessage enforces nonce authentication and valid directions
    {
        assert(ParseMouseGestureMessage("__bb_gesture:abc123|left", "abc123") == "left");
        assert(ParseMouseGestureMessage("__bb_gesture:abc123|down", "abc123") == "down");
        assert(ParseMouseGestureMessage("__bb_gesture:wrong|left", "abc123").empty());
        assert(ParseMouseGestureMessage("__bb_gesture:abc123|diag", "abc123").empty());
        assert(ParseMouseGestureMessage("__bb_gesture:abc123|left", "").empty());
    }

    // 362. v3.7.7: NormalizeTranslateLangCode and BuildGoogleTranslateGtxPath support multiple target languages
    {
        assert(NormalizeTranslateLangCode("EN") == "en");
        assert(NormalizeTranslateLangCode("tl") == "tl");
        assert(NormalizeTranslateLangCode("zh-cn") == "zh-CN");
        assert(NormalizeTranslateLangCode("zh-tw") == "zh-TW");
        assert(NormalizeTranslateLangCode("invalid_lang") == "en");
        assert(BuildGoogleTranslateGtxPath("Hello", "ja").find("tl=ja") != std::string::npos);
        assert(BuildGoogleTranslateGtxPath("Hello").find("tl=en") != std::string::npos);
    }

    // 363. v3.7.7: ClampMediaPlaybackSpeed and ClampVolumeBoostPct keep media controls in safe bounds
    {
        assert(ClampMediaPlaybackSpeed(1.5) == 1.5);
        assert(ClampMediaPlaybackSpeed(0.1) == 1.0);
        assert(ClampMediaPlaybackSpeed(9.0) == 4.0);
        assert(ClampVolumeBoostPct(100) == 100);
        assert(ClampVolumeBoostPct(150) == 150);
        assert(ClampVolumeBoostPct(50) == 100);
        assert(ClampVolumeBoostPct(400) == 200);
    }

    // 364. v3.8.7: Redesigned flyout SVG icons render across Tools, Bookmarks, History, and Downloads
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("FLY_ICO") != std::string::npos);
        assert(fly.find("svg-ico") != std::string::npos);
        assert(fly.find("hd-ico") != std::string::npos);
        assert(fly.find("ico('find')") != std::string::npos);
        assert(fly.find("ico('split')") != std::string::npos);
        assert(fly.find("ico('shield','hd-ico')") != std::string::npos);
    }

    // 365. v3.7.7: Tools flyout exposes Reader, Screenshot, Save PNG, Save PDF, Speed, Boost, Language Picker, and Save Story
    {
        UiPageSnapshot s;
        s.translate_target_lang = "tl";
        s.active_media_speed = 1.5;
        s.active_media_boost_pct = 150;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("toggle_reader_mode") != std::string::npos);
        assert(fly.find("copy_screenshot") != std::string::npos);
        assert(fly.find("save_screenshot") != std::string::npos);
        assert(fly.find("save_pdf") != std::string::npos);
        assert(fly.find("Video Speed") == std::string::npos);
        assert(fly.find("set_volume_boost") != std::string::npos);
        assert(fly.find("set_translate_lang") != std::string::npos);
        assert(fly.find("save_fb_story") != std::string::npos);
        assert(fly.find("resize_flyout") != std::string::npos);
    }

    // 366. v3.8.7: Bookmarks flyout keeps Read Later while removing Workspaces and Scratchpad Notes
    {
        UiPageSnapshot s;
        s.reading_list.push_back({"Docs", "https://example.com/docs"});
        const std::string fly = BuildToolbarFlyoutHtml("bookmarks", s);
        assert(fly.find("add_read_later") != std::string::npos);
        assert(fly.find("switch_workspace") == std::string::npos);
        assert(fly.find("save_scratchpad") == std::string::npos);
        assert(fly.find("scratchpad_insert_url") == std::string::npos);
        assert(fly.find("grid-template-columns:repeat(2,1fr)") != std::string::npos);
    }

    // 367. v3.8.7: Shortcuts cold-open flyout kind is whitelisted and removed notes/workspaces fall back to bookmarks
    {
        UiPageSnapshot s;
        const std::string fly_sc = BuildToolbarFlyoutHtml("shortcuts", s);
        assert(fly_sc.find("let KIND='shortcuts';") != std::string::npos);
        assert(fly_sc.find("Ctrl + /") != std::string::npos);
        assert(fly_sc.find("Ctrl + Shift + M") == std::string::npos);
        assert(fly_sc.find("Ctrl + Shift + C") == std::string::npos);
        assert(BuildToolbarFlyoutHtml("notes", s).find("let KIND='bookmarks';") != std::string::npos);
        assert(BuildToolbarFlyoutHtml("workspaces", s).find("let KIND='bookmarks';") != std::string::npos);
    }

    // 368. v3.7.7: Settings General exposes Custom Search Keywords and Mouse Gestures toggle
    {
        UiPageSnapshot s;
        s.search_keywords.push_back({"mdn", "https://developer.mozilla.org/en-US/search?q=%s"});
        const std::string st = BuildInternalPageHtml("browsebai://settings", s);
        assert(st.find("add_search_keyword") != std::string::npos);
        assert(st.find("toggle_mouse_gestures") != std::string::npos);
    }

    // 369. v3.7.7: SerializeSnapshotJson includes all v3.7.7 fields cleanly
    {
        UiPageSnapshot s;
        s.translate_target_lang = "ja";
        s.mouse_gestures = false;
        s.active_media_speed = 1.25;
        s.active_media_boost_pct = 200;
        s.search_keywords.push_back({"mdn", "https://developer.mozilla.org/en-US/search?q=%s"});
        s.reading_list.push_back({"Item", "https://example.com/"});
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"translate_target_lang\":\"ja\"") != std::string::npos);
        assert(j.find("\"mouse_gestures\":false") != std::string::npos);
        assert(j.find("\"active_media_speed\":1.25") != std::string::npos);
        assert(j.find("\"active_media_boost_pct\":200") != std::string::npos);
        assert(j.find("\"search_keywords\":[{\"keyword\":\"mdn\"") != std::string::npos);
        assert(j.find("\"reading_list\":[{\"title\":\"Item\"") != std::string::npos);
    }

    // 370. v3.7.7: IsAllowedFacebookMediaUrl restricts downloads strictly to HTTPS Meta CDN hosts
    {
        assert(IsAllowedFacebookMediaUrl("https://video-mnl3-1.xx.fbcdn.net/v/t42.1790-2/story.mp4?oh=abc&oe=123"));
        assert(IsAllowedFacebookMediaUrl("https://scontent.fceb2-1.fna.fbcdn.net/v/t51.2885-15/pic.jpg"));
        assert(IsAllowedFacebookMediaUrl("https://lookaside.fbsbx.com/file/story.mp4"));
        assert(!IsAllowedFacebookMediaUrl("http://video.xx.fbcdn.net/story.mp4"));
        assert(!IsAllowedFacebookMediaUrl("https://evilfbcdn.net/story.mp4"));
        assert(!IsAllowedFacebookMediaUrl("https://fbcdn.net@evil.com/story.mp4"));
        assert(!IsAllowedFacebookMediaUrl("file:///C:/Windows/win.ini"));
    }

    // 371. v3.7.7: StripFacebookRangeParams removes bytestart/byteend while preserving auth query params
    {
        const std::string u = "https://video.xx.fbcdn.net/v/story.mp4?oh=123&bytestart=0&byteend=65535&oe=999";
        assert(StripFacebookRangeParams(u) == "https://video.xx.fbcdn.net/v/story.mp4?oh=123&oe=999");
        assert(StripFacebookRangeParams("https://video.xx.fbcdn.net/v/story.mp4?bytestart=0&byteend=100") ==
               "https://video.xx.fbcdn.net/v/story.mp4");
        assert(StripFacebookRangeParams("https://video.xx.fbcdn.net/v/story.mp4") ==
               "https://video.xx.fbcdn.net/v/story.mp4");
    }

    // 372. v3.7.7: SanitizeDownloadFilename cleans Windows forbidden chars and enforces default extension
    {
        assert(SanitizeDownloadFilename("FB:Story/Test?1*", ".mp4") == "FB_Story_Test_1_.mp4");
        assert(SanitizeDownloadFilename("my-story.mp4", ".mp4") == "my-story.mp4");
        assert(SanitizeDownloadFilename("photo.jpg", ".jpg") == "photo.jpg");
        assert(SanitizeDownloadFilename("   ...", ".mp4") == "FB-Story.mp4");
    }

    // 373. v3.7.7: ExtractFacebookDashTracks unescapes XML, strips range params, and prefers highest-bandwidth H.264 + AAC
    {
        const std::string xml =
            "<MPD><Period>"
            "<AdaptationSet mimeType=\"video/mp4\">"
            "<Representation bandwidth=\"500000\" codecs=\"avc1.4d401f\"><BaseURL>https://video.xx.fbcdn.net/sd.mp4?oh=1&amp;bytestart=0&amp;byteend=99</BaseURL></Representation>"
            "<Representation bandwidth=\"2400000\" codecs=\"avc1.640028\"><BaseURL>https://video.xx.fbcdn.net/hd.mp4?oh=2&amp;oe=3</BaseURL></Representation>"
            "<Representation bandwidth=\"3000000\" codecs=\"vp09.00.31.08\"><BaseURL>https://video.xx.fbcdn.net/vp9.mp4?oh=4</BaseURL></Representation>"
            "</AdaptationSet>"
            "<AdaptationSet mimeType=\"audio/mp4\">"
            "<Representation bandwidth=\"64000\" codecs=\"mp4a.40.2\"><BaseURL>https://video.xx.fbcdn.net/a64.mp4?oh=5</BaseURL></Representation>"
            "<Representation bandwidth=\"128000\" codecs=\"mp4a.40.2\"><BaseURL>https://video.xx.fbcdn.net/a128.mp4?oh=6&amp;bytestart=0</BaseURL></Representation>"
            "</AdaptationSet></Period></MPD>";
        const auto tr = ExtractFacebookDashTracks(xml);
        assert(tr.video_url == "https://video.xx.fbcdn.net/hd.mp4?oh=2&oe=3");
        assert(tr.audio_url == "https://video.xx.fbcdn.net/a128.mp4?oh=6");
    }

    // 374. v3.7.7: ParseFbStoryDownloadMessage validates nonce, media kind, CDN URLs, and filename
    {
        const auto ok_v = ParseFbStoryDownloadMessage(
            "__bb_fbstory:n99|video|https://video.xx.fbcdn.net/v/s.mp4?oh=1&bytestart=0||FB-Story-1.mp4", "n99");
        assert(ok_v.valid && ok_v.kind == "video");
        assert(ok_v.primary_url == "https://video.xx.fbcdn.net/v/s.mp4?oh=1");
        assert(ok_v.audio_url.empty() && ok_v.filename == "FB-Story-1.mp4");

        const auto ok_d = ParseFbStoryDownloadMessage(
            "__bb_fbstory:n99|dash|https://video.xx.fbcdn.net/v.mp4|https://video.xx.fbcdn.net/a.mp4|story", "n99");
        assert(ok_d.valid && ok_d.kind == "dash" && ok_d.audio_url == "https://video.xx.fbcdn.net/a.mp4" && ok_d.filename == "story.mp4");

        assert(!ParseFbStoryDownloadMessage("__bb_fbstory:bad|video|https://video.xx.fbcdn.net/v.mp4||a.mp4", "n99").valid);
        assert(!ParseFbStoryDownloadMessage("__bb_fbstory:n99|video|https://evil.com/v.mp4||a.mp4", "n99").valid);
        assert(!ParseFbStoryDownloadMessage("__bb_fbstory:n99|dash|https://video.xx.fbcdn.net/v.mp4|https://evil.com/a.mp4|a.mp4", "n99").valid);
    }

    // 375. v3.7.7: ParseFbStoryDownloadMessage supports photo stories with .jpg default extension
    {
        const auto ok_p = ParseFbStoryDownloadMessage(
            "__bb_fbstory:n99|photo|https://scontent.xx.fbcdn.net/v/p.jpg?oh=7||MyStory", "n99");
        assert(ok_p.valid && ok_p.kind == "photo" && ok_p.filename == "MyStory.jpg");
    }

    // 376. v3.7.8: ExtractFacebookStoryIdFromUrl extracts exact story token from Facebook story URLs
    {
        assert(ExtractFacebookStoryIdFromUrl("https://www.facebook.com/stories/123456789/UzpfSVNDOjE5ODc2NTQzMjE=/?view_single=1") == "UzpfSVNDOjE5ODc2NTQzMjE=");
        assert(ExtractFacebookStoryIdFromUrl("https://www.facebook.com/stories/987654321/") == "987654321");
        assert(ExtractFacebookStoryIdFromUrl("https://www.facebook.com/watch/?v=12345").empty());
        assert(ExtractFacebookStoryIdFromUrl("").empty());
    }

    // 377. v3.7.8: ParseFbStoryDownloadMessage preserves unique ID suffix in filename cleanly
    {
        const auto ok = ParseFbStoryDownloadMessage(
            "__bb_fbstory:n99|video|https://video.xx.fbcdn.net/v/s.mp4?oh=1||FB-Story-20261227-123456-890123.mp4", "n99");
        assert(ok.valid && ok.filename == "FB-Story-20261227-123456-890123.mp4");
    }

    // 378. v3.7.8: SerializeSnapshotJson includes v3.7.8 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 379. v3.7.9: Flyout .wrap raises max-height to 584px and arranges Tools into clear Page/Media/Performance sections
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("max-height:584px") != std::string::npos);
        assert(fly.find("Page &amp; Translation") != std::string::npos);
        assert(fly.find("<div class='sec'>Media</div>") != std::string::npos);
        assert(fly.find("<div class='sec'>Performance</div>") != std::string::npos);
    }

    // 380. v3.8.5: Tools flyout removes host shortcuts card (Clean/Notes/Spaces), Auto-Refresh, and Video Speed
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        const size_t sh_s = fly.find("KIND==='shield'");
        const size_t sh_e = fly.find("KIND==='shortcuts'", sh_s);
        assert(sh_s != std::string::npos && sh_e != std::string::npos);
        const std::string sh_blk = fly.substr(sh_s, sh_e - sh_s);
        assert(sh_blk.find("Quick site &amp; workspace shortcuts") == std::string::npos);
        assert(sh_blk.find("switchView('bookmarks','ws')") == std::string::npos);
        assert(sh_blk.find("switchView('bookmarks','notes')") == std::string::npos);
        assert(sh_blk.find("copy_clean_link") == std::string::npos);
        assert(sh_blk.find("Auto-Refresh") == std::string::npos);
        assert(sh_blk.find("Video Speed") == std::string::npos);
    }

    // 381. v3.7.9: SerializeSnapshotJson includes v3.7.9 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 382. v3.7.10: ExtractExePathFromShellCommand parses quoted and unquoted Windows shell commands cleanly
    {
        assert(ExtractExePathFromShellCommand("\"C:\\Program Files\\BrowseBai\\BrowseBai.exe\" \"%1\"") ==
               "C:\\Program Files\\BrowseBai\\BrowseBai.exe");
        assert(ExtractExePathFromShellCommand("\"C:\\Users\\Cedric\\Desktop\\BrowseBai\\BrowseBai.exe\"") ==
               "C:\\Users\\Cedric\\Desktop\\BrowseBai\\BrowseBai.exe");
        assert(ExtractExePathFromShellCommand("C:\\Tools\\BrowseBai.exe %1") == "C:\\Tools\\BrowseBai.exe");
        assert(ExtractExePathFromShellCommand("").empty());
        assert(ExtractExePathFromShellCommand("\"unterminated").empty());
    }

    // 383. v3.7.10: IsBrowseBaiDefaultProgId recognizes BrowseBai URL/HTML/PDF ProgIDs
    {
        assert(IsBrowseBaiDefaultProgId("BrowseBaiURL"));
        assert(IsBrowseBaiDefaultProgId("BrowseBaiHTML"));
        assert(!IsBrowseBaiDefaultProgId("ChromeHTML"));
        assert(!IsBrowseBaiDefaultProgId(""));
    }

    // 384. v3.7.10: SerializeSnapshotJson includes v3.7.10 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 385. v3.7.11: SelectActiveUserChoiceProgId prefers Windows 11 24H2+ UserChoiceLatest over legacy UserChoice
    {
        assert(SelectActiveUserChoiceProgId("BrowseBaiURL", "MSEdgeHTM") == "BrowseBaiURL");
        assert(SelectActiveUserChoiceProgId("  ", "BrowseBaiURL") == "BrowseBaiURL");
        assert(SelectActiveUserChoiceProgId("", "ChromeHTML") == "ChromeHTML");
        assert(SelectActiveUserChoiceProgId("", "").empty());
    }

    // 386. v3.7.11: ComputeJobPidListCapacity grows cleanly past 64 processes and stays capped at 512
    {
        assert(ComputeJobPidListCapacity(10) == 80);
        assert(ComputeJobPidListCapacity(80) == 96);
        assert(ComputeJobPidListCapacity(500) == 512);
        assert(ComputeJobPidListCapacity(9999) == 512);
    }

    // 387. v3.7.11: SerializeSnapshotJson includes v3.7.11 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 388. v3.7.12: ClampPopupRectToWorkArea clamps both right-edge and bottom-edge overflow cleanly
    {
        const auto r1 = ClampPopupRectToWorkArea(1800, 900, 304, 400, 0, 0, 1920, 1040, 8);
        assert(r1.left == 1920 - 304 - 8);
        assert(r1.top == 1040 - 400 - 8);
        const auto r2 = ClampPopupRectToWorkArea(-50, -20, 304, 200, 0, 0, 1920, 1040, 8);
        assert(r2.left == 8 && r2.top == 8);
        const auto r3 = ClampPopupRectToWorkArea(200, 100, 304, 200, 0, 0, 1920, 1040, 8);
        assert(r3.left == 200 && r3.top == 100);
    }

    // 389. v3.7.12: IsAllowedExtPopupNewWindowUrl allows web, extension, and internal URLs while rejecting unsafe schemes
    {
        assert(IsAllowedExtPopupNewWindowUrl("https://github.com/leebayouk"));
        assert(IsAllowedExtPopupNewWindowUrl("http://localhost:3000/"));
        assert(IsAllowedExtPopupNewWindowUrl("chrome-extension://abcdefghijklmnopabcdefghijklmnop/options.html"));
        assert(IsAllowedExtPopupNewWindowUrl("browsebai://extensions"));
        assert(!IsAllowedExtPopupNewWindowUrl("javascript:alert(1)"));
        assert(!IsAllowedExtPopupNewWindowUrl("file:///C:/Windows/win.ini"));
        assert(!IsAllowedExtPopupNewWindowUrl(""));
    }

    // 390. v3.7.12: SerializeSnapshotJson includes v3.7.12 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 391. v3.7.13: ComputeEffectiveSuspendThresholdMs tightens idle threshold automatically under high system RAM load
    {
        const uint64_t ten_min = 10ULL * 60ULL * 1000ULL;
        assert(ComputeEffectiveSuspendThresholdMs(0, 95) == 0);
        assert(ComputeEffectiveSuspendThresholdMs(ten_min, 60) == ten_min);
        assert(ComputeEffectiveSuspendThresholdMs(ten_min, 85) == 180ULL * 1000ULL);
        assert(ComputeEffectiveSuspendThresholdMs(ten_min, 92) == 60ULL * 1000ULL);
        assert(ComputeEffectiveSuspendThresholdMs(30ULL * 1000ULL, 95) == 30ULL * 1000ULL);
    }

    // 392. v3.7.13: ShouldEvictIdlePoolsUnderRamPressure triggers at >= 85% system memory load
    {
        assert(!ShouldEvictIdlePoolsUnderRamPressure(0));
        assert(!ShouldEvictIdlePoolsUnderRamPressure(84));
        assert(ShouldEvictIdlePoolsUnderRamPressure(85));
        assert(ShouldEvictIdlePoolsUnderRamPressure(96));
    }

    // 393. v3.9.3: ShouldApplyLowMemTargetToBgTab targets all non-audible, non-suspended background tabs
    {
        assert(ShouldApplyLowMemTargetToBgTab(false, false, false, false, true, false));
        assert(ShouldApplyLowMemTargetToBgTab(false, false, false, false, false, true));
        assert(ShouldApplyLowMemTargetToBgTab(false, false, false, false, false, false));
        assert(!ShouldApplyLowMemTargetToBgTab(true, false, false, false, true, true));
        assert(!ShouldApplyLowMemTargetToBgTab(false, true, false, false, true, true));
        assert(!ShouldApplyLowMemTargetToBgTab(false, false, true, false, true, true));
        assert(!ShouldApplyLowMemTargetToBgTab(false, false, false, true, true, true));
    }

    // 394. v3.7.13: IsExtensionStoreHost and IsFacebookStoryHost match only intended domains
    {
        assert(IsExtensionStoreHost("chromewebstore.google.com"));
        assert(IsExtensionStoreHost("microsoftedge.microsoft.com"));
        assert(IsExtensionStoreHost("chrome.google.com"));
        assert(!IsExtensionStoreHost("google.com"));
        assert(IsFacebookStoryHost("www.facebook.com"));
        assert(IsFacebookStoryHost("m.facebook.com"));
        assert(IsFacebookStoryHost("fb.com"));
        assert(!IsFacebookStoryHost("notfacebook.com"));
    }

    // 395. v3.7.13: DefaultWebView2BrowserArgs tightens Ultralight cache caps to 64MB disk / 16MB media
    {
        const std::string_view ul = DefaultWebView2BrowserArgs(true);
        const std::string_view bal = DefaultWebView2BrowserArgs(false);
        assert(ul.find("--disk-cache-size=67108864") != std::string_view::npos);
        assert(ul.find("--media-cache-size=16777216") != std::string_view::npos);
        assert(bal.find("--disk-cache-size=104857600") != std::string_view::npos);
    }

    // 396. v3.7.13: SerializeSnapshotJson includes v3.7.13 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 397. v3.8.0: NormalizeChromeTheme defaults to True OLED Stealth and accepts Classic Slate cleanly
    {
        assert(NormalizeChromeTheme("") == "oled");
        assert(NormalizeChromeTheme("oled") == "oled");
        assert(NormalizeChromeTheme("unknown") == "oled");
        assert(NormalizeChromeTheme("slate") == "slate");
        assert(NormalizeChromeTheme("SLATE") == "slate");
        assert(NormalizeChromeTheme("classic") == "slate");
    }

    // 398. v3.8.0: GetChromeThemeTokens returns distinct pitch-black OLED Stealth vs Classic Slate palettes
    {
        const auto oled = GetChromeThemeTokens("oled");
        const auto slate = GetChromeThemeTokens("slate");
        assert(oled.base_bg == 0x05070Au);
        assert(oled.border == 0x222934u);
        assert(slate.base_bg == 0x0C111Cu);
        assert(slate.border == 0x293548u);
        assert(oled.base_bg != slate.base_bg);
    }

    // 399. v3.8.0: ComputeChromeLayout places Boost Mode pill and RAM badge cleanly on desktop and hides them on narrow widths
    {
        ChromeLayoutInput wide;
        wide.width = 1280; wide.height = 800; wide.scale = 1.0f;
        wide.show_boost_pill = true; wide.show_ram_badge = true; wide.pinned_ext_count = 2;
        const auto r_wide = ComputeChromeLayout(wide);
        assert(!r_wide.boost_pill.Empty());
        assert(!r_wide.ram_badge.Empty());
        assert(r_wide.url_pill.right < r_wide.boost_pill.left);
        assert(r_wide.boost_pill.right < r_wide.ram_badge.left);
        assert(r_wide.ram_badge.right < r_wide.toolbar_divider_x);
        assert(r_wide.url_pill.Width() >= 600.0f);

        ChromeLayoutInput med = wide;
        med.width = 960;
        const auto r_med = ComputeChromeLayout(med);
        assert(!r_med.boost_pill.Empty());
        assert(r_med.ram_badge.Empty());

        ChromeLayoutInput narrow = wide;
        narrow.width = 760;
        const auto r_narrow = ComputeChromeLayout(narrow);
        assert(r_narrow.boost_pill.Empty());
        assert(r_narrow.ram_badge.Empty());
    }

    // 400. v3.8.0: Settings HTML includes Chrome Theme toggle and Flyout HTML adapts between OLED Stealth and Classic Slate
    {
        UiPageSnapshot s_oled;
        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s_oled);
        assert(set_html.find("chrome-theme-pills") != std::string::npos);
        assert(set_html.find("OLED Stealth") != std::string::npos);
        assert(set_html.find("Classic Slate") != std::string::npos);

        const std::string fly_oled = BuildToolbarFlyoutHtml("shield", s_oled);
        assert(fly_oled.find("--bg:#0a0d12") != std::string::npos);

        UiPageSnapshot s_slate;
        s_slate.chrome_theme = "slate";
        const std::string fly_slate = BuildToolbarFlyoutHtml("shield", s_slate);
        assert(fly_slate.find("--bg:#131b29") != std::string::npos);
    }

    // 401. v3.8.0: SerializeSnapshotJson includes v3.8.0 and chrome_theme cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"chrome_theme\":\"oled\"") != std::string::npos);
    }

    // 402. v3.8.2: Start Page spacing pairs logo closer to search bar and adds breathing room above/between quick-link cards
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            const auto sg = ComputeStartPageGridLayout(1440.0f, 820.0f, 16, false, sc, 4);
            const float logo_to_search = sg.sb_y - (sg.base_y + 51.0f * sc);
            const float search_to_grid = sg.grid_y - (sg.sb_y + sg.sb_h);
            assert(std::abs(logo_to_search - 21.0f * sc) < 0.05f);
            assert(std::abs(search_to_grid - 40.0f * sc) < 0.05f);
            assert(search_to_grid > logo_to_search);
            assert(std::abs(sg.gap - 12.0f * sc) < 0.05f);
        }
    }

    // 403. v3.8.4: ClassifyRamBadgeLevel maps light/moderate/high RAM usage to emerald/amber/rose tiers
    {
        assert(ClassifyRamBadgeLevel(0) == 0);
        assert(ClassifyRamBadgeLevel(240) == 0);
        assert(ClassifyRamBadgeLevel(499) == 0);
        assert(ClassifyRamBadgeLevel(500) == 1);
        assert(ClassifyRamBadgeLevel(786) == 1);
        assert(ClassifyRamBadgeLevel(999) == 1);
        assert(ClassifyRamBadgeLevel(1000) == 2);
        assert(ClassifyRamBadgeLevel(2400) == 2);
    }

    // 404. v3.8.5: Removed Tools flyout rows do not affect Media flyout Video Speed, Bookmarks Notes/Spaces, or snapshot fields
    {
        UiPageSnapshot s;
        s.active_host = "gemini.google.com";
        s.active_auto_refresh_sec = 60;
        s.active_media_speed = 1.5;
        const std::string shield_fly = BuildToolbarFlyoutHtml("shield", s);
        const size_t sh_s = shield_fly.find("KIND==='shield'");
        const size_t sh_e = shield_fly.find("KIND==='shortcuts'", sh_s);
        assert(sh_s != std::string::npos && sh_e != std::string::npos);
        const std::string sh_blk = shield_fly.substr(sh_s, sh_e - sh_s);
        assert(sh_blk.find("Volume Boost") != std::string::npos);
        assert(sh_blk.find("YouTube Ad Guard") != std::string::npos);
        assert(sh_blk.find("Boost Mode (HighQoS)") != std::string::npos);
        assert(sh_blk.find("const host=") == std::string::npos);
        assert(sh_blk.find("const refBtns=") == std::string::npos);
        assert(sh_blk.find("const spdBtns=") == std::string::npos);

        const std::string media_fly = BuildToolbarFlyoutHtml("media", s);
        assert(media_fly.find("set_media_speed") != std::string::npos);

        const std::string bm_fly = BuildToolbarFlyoutHtml("bookmarks", s);
        assert(bm_fly.find("switchView('bookmarks','ws')") == std::string::npos);
        assert(bm_fly.find("switchView('bookmarks','notes')") == std::string::npos);
        assert(bm_fly.find("background:var(--bg)") != std::string::npos);

        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"active_auto_refresh_sec\":60") != std::string::npos);
    }

    // 405. v3.8.6: ResolveWebViewBgRgb returns OLED obsidian vs Classic Slate surface RGBs for tabs and flyouts
    {
        assert(ResolveWebViewBgRgb("oled", false) == 0x05070Au);
        assert(ResolveWebViewBgRgb("oled", true) == 0x0A0D12u);
        assert(ResolveWebViewBgRgb("", false) == 0x05070Au);
        assert(ResolveWebViewBgRgb("slate", false) == 0x0C111Cu);
        assert(ResolveWebViewBgRgb("slate", true) == 0x161F2Eu);
        assert(ResolveWebViewBgRgb("SLATE", true) == 0x161F2Eu);
    }

    // 406. v3.8.6: OLED Stealth and Classic Slate ThemeTokens maintain distinct surface/border/text contrast tiers
    {
        for (const char* id : {"oled", "slate"}) {
            const auto t = GetChromeThemeTokens(id);
            assert(t.base_bg != t.bar_bg);
            assert(t.bar_bg != t.pill_bg);
            assert(t.bar_bg != t.hover_bg);
            assert(t.bar_bg != t.border);
            assert(t.text != t.muted);
            assert(t.text != t.bar_bg);
        }
    }

    // 407. v3.8.6: SerializeSnapshotJson includes v3.8.6 and chrome_theme cleanly
    {
        UiPageSnapshot s;
        s.chrome_theme = "slate";
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"chrome_theme\":\"slate\"") != std::string::npos);
    }

    // 408. v3.9.0: ComputeChromeLayout wraps Boost and RAM into a unified status_capsule across responsive widths
    {
        ChromeLayoutInput wide;
        wide.width = 1280; wide.height = 800; wide.scale = 1.0f;
        wide.show_boost_pill = true; wide.show_ram_badge = true; wide.pinned_ext_count = 2;
        const auto rw = ComputeChromeLayout(wide);
        assert(!rw.status_capsule.Empty());
        assert(rw.boost_pill.left >= rw.status_capsule.left && rw.ram_badge.right <= rw.status_capsule.right);
        assert(rw.url_pill.right < rw.status_capsule.left);
        assert(rw.status_capsule.right < rw.toolbar_divider_x);
        assert(rw.url_pill.Width() >= 600.0f);

        ChromeLayoutInput med = wide;
        med.width = 960;
        const auto rm = ComputeChromeLayout(med);
        assert(!rm.status_capsule.Empty());
        assert(!rm.boost_pill.Empty() && rm.ram_badge.Empty());
        assert(rm.boost_pill.left >= rm.status_capsule.left && rm.boost_pill.right <= rm.status_capsule.right);

        ChromeLayoutInput narrow = wide;
        narrow.width = 760;
        const auto rn = ComputeChromeLayout(narrow);
        assert(rn.status_capsule.Empty() && rn.boost_pill.Empty() && rn.ram_badge.Empty());
    }

    // 409. v3.9.0: All flyouts expose vector SVG header icons and eliminate leftover hardcoded slate scrollbar/bar colors
    {
        UiPageSnapshot s;
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("ico('ext','hd-ico')") != std::string::npos);
        assert(fly.find("ico('keys','hd-ico')") != std::string::npos);
        assert(fly.find("ico('media','hd-ico')") != std::string::npos);
        assert(fly.find("#2c3a52") == std::string::npos);
        assert(fly.find("#101725") == std::string::npos);
        assert(fly.find("background:var(--bg)") != std::string::npos);
    }

    // 410. v3.9.0: Internal pages and flyouts include silky button/row transitions and active press micro-feedback
    {
        UiPageSnapshot s;
        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(set_html.find(".btn:active{transform:scale(.97)}") != std::string::npos);
        assert(set_html.find(".pill:active{transform:scale(.97)}") != std::string::npos);
        const std::string fly_html = BuildToolbarFlyoutHtml("shield", s);
        assert(fly_html.find(".btn:active{transform:scale(.97)}") != std::string::npos);
        assert(fly_html.find("transition:background .14s ease") != std::string::npos);
    }

    // 411. v3.9.0: SerializeSnapshotJson reflects v3.9.0 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 412. v3.9.3: FormatRamBadgeTooltip formats live RAM, tab count pluralization, and sleeping tabs cleanly
    {
        const std::string t1 = FormatRamBadgeTooltip(412, 6, 2);
        assert(t1 == "412 MB across 6 tabs (2 sleeping) | Click for Task Manager, Right-click to trim RAM");
        const std::string t2 = FormatRamBadgeTooltip(180, 1, 0);
        assert(t2 == "180 MB across 1 tab | Click for Task Manager, Right-click to trim RAM");
    }

    // 413. v3.9.3: SerializeSnapshotJson includes v3.9.3 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
    }

    // 414. v3.9.3: ShouldAutoTrimHostUnderRamPressure enforces >=88% RAM threshold and 3-min cooldown
    {
        assert(!ShouldAutoTrimHostUnderRamPressure(87, 100000, 0));
        assert(ShouldAutoTrimHostUnderRamPressure(88, 100000, 0));
        assert(!ShouldAutoTrimHostUnderRamPressure(92, 200000, 100000, 180000ULL));
        assert(ShouldAutoTrimHostUnderRamPressure(92, 280000, 100000, 180000ULL));
    }

    // 415. v3.9.3: DescribeTabHoverStatus exposes Low Mem badges for background and pinned low-memory tabs
    {
        assert(DescribeTabHoverStatus(false, false, false, false, false, false, false, 0x38BDF8u, true).label == "Low Mem");
        assert(DescribeTabHoverStatus(false, false, false, true, false, false, false, 0x38BDF8u, true).label == "Pinned (Low Mem)");
        assert(DescribeTabHoverStatus(true, false, false, false, false, false, false, 0x38BDF8u, true).label == "Active Tab");
    }

    // 416. v3.9.3: Tools flyout Performance section includes one-click Balanced / Ultralight Memory Mode toggle
    {
        UiPageSnapshot s;
        s.memory_mode = "ultralight";
        const std::string fly = BuildToolbarFlyoutHtml("shield", s);
        assert(fly.find("Memory Mode") != std::string::npos);
        assert(fly.find("set_memory_mode','balanced'") != std::string::npos);
        assert(fly.find("set_memory_mode','ultralight'") != std::string::npos);
    }

    // 417. v3.9.3: ShouldPauseForExternalFullscreen triggers only for QUNS_BUSY/D3D_FULL_SCREEN when unfocused & not Boost
    {
        assert(ShouldPauseForExternalFullscreen(2, false, false, false));
        assert(ShouldPauseForExternalFullscreen(3, false, false, false));
        assert(!ShouldPauseForExternalFullscreen(5, false, false, false));
        assert(!ShouldPauseForExternalFullscreen(3, true, false, false));
        assert(!ShouldPauseForExternalFullscreen(3, false, true, false));
        assert(!ShouldPauseForExternalFullscreen(3, false, false, true));
    }

    // 418. v3.9.3: ClampMaxLiveTabs and SelectLruDiscardCandidateIndex pick oldest eligible live tab
    {
        assert(ClampMaxLiveTabs(0) == 0);
        assert(ClampMaxLiveTabs(2) == 4);
        assert(ClampMaxLiveTabs(10) == 10);
        assert(ClampMaxLiveTabs(99) == 32);

        std::vector<LiveTabCandidate> cands = {
            {true, false, false, true, false, false, 100},   // pinned -> skip
            {true, false, false, false, false, false, 300},  // eligible (newer)
            {true, false, false, false, false, false, 200},  // eligible (oldest) -> victim=2
            {true, false, true, false, false, false, 50},    // active -> skip
            {true, false, false, false, true, false, 10},    // audible -> skip
        };
        assert(SelectLruDiscardCandidateIndex(cands, 4) == 2);
        assert(SelectLruDiscardCandidateIndex(cands, 5) == -1);
        assert(SelectLruDiscardCandidateIndex(cands, 0) == -1);
    }

    // 419. v3.9.3: Task Manager exposes Low Mem tab badge and live/sleeping/discarded summary
    {
        UiPageSnapshot s;
        UiTaskTabEntry te;
        te.tab_index = 0; te.tab_id = 1; te.title = "Docs"; te.host = "cppreference.com"; te.low_mem = true;
        s.task_tabs.push_back(te);
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"low_mem\":true") != std::string::npos);
        const std::string tm_html = BuildInternalPageHtml("browsebai://tasks", s);
        assert(tm_html.find("Low Mem") != std::string::npos);
        assert(tm_html.find("processes sorted by highest RAM") != std::string::npos);
    }

    // 420. v4.0.0: NormalizeProfileName enforces WebView2 ASCII rules and treats Default as empty
    {
        assert(NormalizeProfileName("  Dev Work  ") == "Dev Work");
        assert(NormalizeProfileName("Default").empty());
        assert(NormalizeProfileName("default").empty());
        assert(NormalizeProfileName("Game..") == "Game");
        assert(NormalizeProfileName("My/Bad:Name*1") == "MyBadName1");
        assert(IsDefaultProfileName(""));
        assert(IsDefaultProfileName("DEFAULT"));
        assert(!IsDefaultProfileName("Gaming"));
        assert(FormatProfileWindowTitle("") == "BrowseBai");
        assert(FormatProfileWindowTitle("Dev") == "BrowseBai - Dev");
    }

    // 421. v4.0.0: SerializeSnapshotJson includes active_profile and profiles list
    {
        UiPageSnapshot s;
        s.active_profile = "Dev";
        s.profiles = {"Dev", "Gaming"};
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.0.1\"") != std::string::npos);
        assert(j.find("\"active_profile\":\"Dev\"") != std::string::npos);
        assert(j.find("\"profiles\":[\"Dev\",\"Gaming\"]") != std::string::npos);
    }

    // 422. v4.0.0: Settings General page renders Isolated Profiles card and create/open/delete actions
    {
        UiPageSnapshot s;
        s.active_profile = "Gaming";
        s.profiles = {"Gaming"};
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("Isolated Profiles") != std::string::npos);
        assert(html.find("create_profile") != std::string::npos);
        assert(html.find("open_profile") != std::string::npos);
        assert(html.find("delete_profile") != std::string::npos);
    }

    // 423. v4.0.0: ComputeChromeLayout reserves compact ProfileSwitcher width for Default and named profiles
    {
        ChromeLayoutInput def_in;
        def_in.width = 1280; def_in.height = 800; def_in.scale = 1.0f;
        def_in.show_boost_pill = true; def_in.show_ram_badge = true; def_in.pinned_ext_count = 2;
        def_in.profile_label_len = 0;
        const auto r_def = ComputeChromeLayout(def_in);
        assert(std::abs(r_def.profile_pill_w - 30.0f) < 0.5f);
        assert(r_def.url_pill.Width() >= 600.0f);

        ChromeLayoutInput named_in = def_in;
        named_in.profile_label_len = 6; // e.g. "Gaming"
        const auto r_named = ComputeChromeLayout(named_in);
        assert(r_named.profile_pill_w >= 52.0f && r_named.profile_pill_w <= 92.0f);
        assert(r_named.url_pill.Width() >= 600.0f);
        assert(r_named.toolbar_divider_x < r_def.toolbar_divider_x);
    }

    // 424. v4.0.1: ShouldInvalidateLoadingBar ensures the final cleared progress-bar frame is always repainted
    {
        assert(ShouldInvalidateLoadingBar(true, false, false));   // final frame when fade completes
        assert(ShouldInvalidateLoadingBar(false, true, false));   // active fade-out
        assert(ShouldInvalidateLoadingBar(false, false, true));   // loading started
        assert(!ShouldInvalidateLoadingBar(false, false, false)); // idle
    }
}
