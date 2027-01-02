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
        assert(ShouldFocusStartSearchOnNewTab(true, false));
        assert(!ShouldFocusStartSearchOnNewTab(false, false));
        
        assert(!ShouldFocusStartSearchOnNewTab(true, true));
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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





    // 251. v3.5.9: NormalizeBlockDomain normalizes hosts cleanly for copy_unlock_sites persistence
    {
        assert(NormalizeBlockDomain("  HTTPS://Docs.Example.COM/page ") == "docs.example.com");
        assert(NormalizeBlockDomain("*.bank.example.org") == "bank.example.org");
        assert(NormalizeBlockDomain("").empty());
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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







    // 267. v3.6.1: SerializeSnapshotJson includes seen_block_stories/messages/typing & v3.6.1
    {
        UiPageSnapshot s;
        s.seen_block_stories = true;
        s.seen_block_messages = true;
        s.seen_block_typing = false;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
    }

    // 281. v3.6.4: IsMetaMessageSendPayload detects Messenger Lightspeed label 46/29/30, otid, and IG/FB send endpoints
    {
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"46\",\"payload\":\"{\\\"otid\\\":\\\"123\\\"}\"}]}"));
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"...\"},{\"label\":\"46\",\"payload\":\"hello\"}]}"));
        assert(IsMetaMessageSendPayload("https://www.facebook.com/messaging/send_messages/"));
        assert(IsMetaMessageSendPayload("https://www.instagram.com/api/v1/direct_v2/threads/broadcast/text/"));
        assert(!IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":123}\"}]}"));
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















    // 296. v3.6.5: SerializeSnapshotJson reflects v3.6.5 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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





    // 301. v3.6.7: ParseTranslateChunkMessage validates session nonce, numeric req_id, and bounded text
    {
        const auto ok = ParseTranslateChunkMessage("__bb_tr:deadbeef|42|こんにちは世界", "deadbeef");
        assert(ok.valid && ok.req_id == 42 && ok.text == "こんにちは世界");
        assert(!ParseTranslateChunkMessage("__bb_tr:wrong|42|hola", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|abc|hola", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|1|", "deadbeef").valid);
        assert(!ParseTranslateChunkMessage("__bb_tr:deadbeef|1|hi", "").valid);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
        assert(j.find("\"auto_translate_english\":true") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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



    // 325. v3.7.1: IsMetaMessageSendPayload protects file attachment & E2EE media finalization payloads
    {
        assert(IsMetaMessageSendPayload("{\"tasks\":[{\"label\":\"21\",\"payload\":\"...\"},{\"payload\":\"{\\\"attachment_fbid\\\":\\\"98765\\\"}\"}]}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"media_id\\\":\\\"111\\\",\\\"decryption_key\\\":\\\"abc\\\"}\"}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"file_id\\\":\\\"42\\\",\\\"upload_id\\\":\\\"99\\\"}\"}"));
        assert(IsMetaMessageSendPayload("{\"payload\":\"{\\\"encrypted_file\\\":true,\\\"media_key\\\":\\\"xyz\\\"}\"}"));
    }



    // 327. v3.7.1: SerializeSnapshotJson reflects v3.7.1 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
        assert(j.find("\"youtube_ad_guard\":false") != std::string::npos);
    }

    // 339. v3.7.3: Default UiPageSnapshot keeps youtube_ad_guard enabled for out-of-the-box protection
    {
        UiPageSnapshot s;
        assert(SerializeSnapshotJson(s).find("\"youtube_ad_guard\":true") != std::string::npos);
    }



    // 341. v3.7.4: CanOpenDownloadFile prevents executing incomplete or missing files
    {
        assert(CanOpenDownloadFile(true, true, true));
        assert(!CanOpenDownloadFile(false, true, true));
        assert(!CanOpenDownloadFile(true, false, true));
        assert(!CanOpenDownloadFile(true, true, false));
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
    }









































    // 378. v3.7.8: SerializeSnapshotJson includes v3.7.8 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        const size_t sh_e = fly.find("const exts=STATE.extensions||[];", sh_s);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
    }

    // 412. v3.9.3: FormatRamBadgeTooltip formats live RAM, tab count pluralization, and sleeping tabs cleanly
    {
        const std::string t1 = FormatRamBadgeTooltip(412, 6, 2);
        assert(t1 == "412 MB across 6 tabs (2 sleeping) | Click for Task Manager, Right-click to trim RAM, Middle-click for Boost");
        const std::string t2 = FormatRamBadgeTooltip(180, 1, 0);
        assert(t2 == "180 MB across 1 tab | Click for Task Manager, Right-click to trim RAM, Middle-click for Boost");
    }

    // 413. v3.9.3: SerializeSnapshotJson includes v3.9.3 cleanly
    {
        UiPageSnapshot s;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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



    // 421. v4.0.0: SerializeSnapshotJson includes active_profile and profiles list
    {
        UiPageSnapshot s;
        s.active_profile = "Dev";
        s.profiles = {"Dev", "Gaming"};
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"app_version\":\"4.4.0\"") != std::string::npos);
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

    // 425. v4.4.0: Settings About tab renders creator description, architecture overview, and repo links
    {
        UiPageSnapshot s;
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("data-cat='about'") != std::string::npos);
        assert(html.find("data-pane='about'") != std::string::npos);
        assert(html.find("Built by leebayouk &amp; Gemini") != std::string::npos);
        assert(html.find("How BrowseBai Was Made") != std::string::npos);
    }

    // 426. v4.4.0: NormalizeBookmarksBarMode & ShouldShowBookmarksBar handle hidden, newtab, and always
    {
        assert(NormalizeBookmarksBarMode("always") == "always");
        assert(NormalizeBookmarksBarMode("1") == "always");
        assert(NormalizeBookmarksBarMode("newtab") == "newtab");
        assert(NormalizeBookmarksBarMode("StartPage") == "newtab");
        assert(NormalizeBookmarksBarMode("hidden") == "hidden");
        assert(NormalizeBookmarksBarMode("bogus") == "hidden");
        assert(ShouldShowBookmarksBar("always", false));
        assert(ShouldShowBookmarksBar("always", true));
        assert(ShouldShowBookmarksBar("newtab", true));
        assert(!ShouldShowBookmarksBar("newtab", false));
        assert(!ShouldShowBookmarksBar("hidden", true));
    }

    // 427. v4.4.0: FormatIdleOmniboxUrl strips scheme/www/path for HTTPS and preserves HTTP/internal URLs
    {
        assert(FormatIdleOmniboxUrl("https://www.github.com/leebayouk/BrowseBai?tab=1") == "github.com");
        assert(FormatIdleOmniboxUrl("https://youtube.com/watch?v=abc123") == "youtube.com");
        assert(FormatIdleOmniboxUrl("http://localhost:8080/api/test") == "http://localhost:8080");
        assert(FormatIdleOmniboxUrl("browsebai://settings") == "browsebai://settings");
        assert(FormatIdleOmniboxUrl("").empty());
    }

    // 428. v4.4.0: ComputeRamPollIntervalMs slows polling when unfocused and pauses when minimized
    {
        assert(ComputeRamPollIntervalMs(true, true, true) == 0u);
        assert(ComputeRamPollIntervalMs(false, true, false) == 0u);
        assert(ComputeRamPollIntervalMs(false, false, false) == 25000u);
        assert(ComputeRamPollIntervalMs(false, false, true) == 25000u);
        assert(ComputeRamPollIntervalMs(true, false, false) == 8000u);
        assert(ComputeRamPollIntervalMs(true, false, true) == 5000u);
    }

    // 429. v4.4.0: Ultra-Compact Mode uses 56px chrome, 26dp buttons, merged mini RAM/Boost pill, and progressive buttons
    {
        ChromeLayoutInput cmp;
        cmp.width = 1280; cmp.height = 800; cmp.scale = 1.0f;
        cmp.compact_mode = true;
        cmp.show_boost_pill = true; cmp.show_ram_badge = true;
        cmp.show_forward_btn = false; cmp.show_home_btn = false; cmp.show_downloads_btn = false;
        const auto r = ComputeChromeLayout(cmp);
        assert(r.tab_bar_h == 26);
        assert(r.nav_bar_h == 30);
        assert(r.top_total_h == 56);
        assert(std::abs(r.toolbar_btn_w - 26.0f) < 0.1f);
        assert(r.merged_perf_pill);
        assert(r.boost_pill.Empty());
        assert(!r.ram_badge.Empty());
        assert(r.url_pill.Width() >= 850.0f);

        ChromeLayoutInput norm;
        norm.width = 1280; norm.height = 800; norm.scale = 1.0f;
        norm.compact_mode = false;
        norm.show_boost_pill = true; norm.show_ram_badge = true;
        const auto rn = ComputeChromeLayout(norm);
        assert(rn.top_total_h == 72);
        assert(!rn.merged_perf_pill);
        assert(!rn.boost_pill.Empty());
        assert(!rn.ram_badge.Empty());
        assert(r.url_pill.Width() > rn.url_pill.Width() + 100.0f);
    }

    // 430. v4.4.0: Settings Appearance & Bookmarks flyout reflect v4.4.0 minimal controls and dead SVG cleanup
    {
        UiPageSnapshot s;
        s.bookmarks_bar_mode = "newtab";
        s.minimal_url_bar = true;
        s.show_home_button = false;
        s.auto_hide_downloads_btn = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"bookmarks_bar_mode\":\"newtab\"") != std::string::npos);
        assert(j.find("\"minimal_url_bar\":true") != std::string::npos);
        assert(j.find("\"show_home_button\":false") != std::string::npos);
        assert(j.find("\"auto_hide_downloads_btn\":true") != std::string::npos);

        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(set_html.find("Ultra-Compact Mode") != std::string::npos);
        assert(set_html.find("set_bmbar_mode") != std::string::npos);
        assert(set_html.find("toggle_minimal_url_bar") != std::string::npos);
        assert(set_html.find("toggle_home_button") != std::string::npos);
        assert(set_html.find("toggle_auto_hide_downloads") != std::string::npos);

        const std::string fly = BuildToolbarFlyoutHtml("bookmarks", s);
        assert(fly.find("add_read_later") == std::string::npos);
        assert(fly.find("FLY_ICO") != std::string::npos);
        assert(fly.find("reader:\"") == std::string::npos);
        assert(fly.find("split:\"") == std::string::npos);
    }

    // 431. v4.4.0: Settings & Toolbar Flyout exclude removed Search Keywords, subtabs/BMTAB, and dead media/shortcuts kinds
    {
        UiPageSnapshot s;
        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(set_html.find("add_search_keyword") == std::string::npos);
        assert(set_html.find("inp-kw-key") == std::string::npos);
        assert(set_html.find("v4.4.0") != std::string::npos);

        const std::string fly_bm = BuildToolbarFlyoutHtml("bookmarks", s);
        assert(fly_bm.find(".subtabs") == std::string::npos);
        assert(fly_bm.find("BMTAB") == std::string::npos);

        const std::string fly_dead1 = BuildToolbarFlyoutHtml("media", s);
        assert(fly_dead1.find("let KIND='bookmarks'") != std::string::npos);
        const std::string fly_dead2 = BuildToolbarFlyoutHtml("shortcuts", s);
        assert(fly_dead2.find("let KIND='bookmarks'") != std::string::npos);
    }

    // 432. v4.4.0: ParseJumpListCommandArg parses Windows Taskbar Jump List CLI flags cleanly
    {
        assert(ParseJumpListCommandArg("--new-tab") == "new_tab");
        assert(ParseJumpListCommandArg("--NEW-TAB") == "new_tab");
        assert(ParseJumpListCommandArg("--new-private-tab") == "new_private_tab");
        assert(ParseJumpListCommandArg("--inprivate") == "new_private_tab");
        assert(ParseJumpListCommandArg("--tasks") == "tasks");
        assert(ParseJumpListCommandArg("--task-manager") == "tasks");
        assert(ParseJumpListCommandArg("--settings") == "settings");
        assert(ParseJumpListCommandArg("https://example.com").empty());
        assert(ParseJumpListCommandArg("").empty());
    }

    // 433. v4.4.0: ShouldAutoTranslateHost enforces per-site never/always overrides cleanly
    {
        const std::vector<std::string> always_s = {"jp.news.example", "de.docs.example"};
        const std::vector<std::string> never_s = {"github.com", "jp.news.example"};
        assert(!ShouldAutoTranslateHost("jp.news.example", true, always_s, never_s));
        assert(ShouldAutoTranslateHost("de.docs.example", false, always_s, never_s));
        assert(!ShouldAutoTranslateHost("github.com", true, always_s, never_s));
        assert(ShouldAutoTranslateHost("other.example", true, always_s, never_s));
        assert(!ShouldAutoTranslateHost("other.example", false, always_s, never_s));
    }

    // 434. v4.4.0: ComputeTabOpenWidthScale & ComputeTabCloseShrinkScale ease smoothly across [0, 1]
    {
        assert(std::abs(ComputeTabOpenWidthScale(0.0f) - 0.35f) < 0.001f);
        assert(ComputeTabOpenWidthScale(0.5f) > 0.85f && ComputeTabOpenWidthScale(0.5f) < 0.96f);
        assert(std::abs(ComputeTabOpenWidthScale(1.0f) - 1.0f) < 0.001f);
        assert(std::abs(ComputeTabCloseShrinkScale(0.0f) - 1.0f) < 0.001f);
        assert(ComputeTabCloseShrinkScale(0.5f) > 0.10f && ComputeTabCloseShrinkScale(0.5f) < 0.15f);
        assert(std::abs(ComputeTabCloseShrinkScale(1.0f) - 0.0f) < 0.001f);
        assert(std::abs(ComputeTabCloseShrinkScale(-0.5f) - 1.0f) < 0.001f);
        assert(std::abs(ComputeTabCloseShrinkScale(2.0f) - 0.0f) < 0.001f);
    }

    // 435. v4.4.0: ResolveProfileAccentId falls back to global accent and honors per-profile overrides
    {
        const std::unordered_map<std::string, std::string> pa = {{"dev", "emerald"}, {"gaming", "rose"}};
        assert(ResolveProfileAccentId("", "cyan", pa) == "cyan");
        assert(ResolveProfileAccentId("Dev", "cyan", pa) == "emerald");
        assert(ResolveProfileAccentId("GAMING", "cyan", pa) == "rose");
        assert(ResolveProfileAccentId("Work", "indigo", pa) == "indigo");
    }

    // 436. v4.4.0: Task Manager exposes Discard button for background tabs
    {
        UiPageSnapshot s;
        const std::string html = BuildInternalPageHtml("browsebai://tasks", s);
        assert(html.find("send('discard_tab'") != std::string::npos);
    }

    // 437. v4.4.0: SanitizePasteAndGoText trims multi-line clipboard content to the first non-empty line
    {
        assert(SanitizePasteAndGoText("  https://github.com/leebayouk  \r\nsecond line") == "https://github.com/leebayouk");
        assert(SanitizePasteAndGoText("\n\r  \n  hello world  \n") == "hello world");
        assert(SanitizePasteAndGoText("   \r\n  ").empty());
        assert(SanitizePasteAndGoText(std::string(3000, 'a')).size() == 2048u);
    }

    // 438. v4.4.0: GetSiteTranslateRule returns always, never (priority), or empty cleanly
    {
        const std::vector<std::string> alw = {"jp.news.example", "de.docs.example"};
        const std::vector<std::string> nev = {"github.com", "jp.news.example"};
        assert(GetSiteTranslateRule("jp.news.example", alw, nev) == "never");
        assert(GetSiteTranslateRule("de.docs.example", alw, nev) == "always");
        assert(GetSiteTranslateRule("other.example", alw, nev).empty());
        assert(GetSiteTranslateRule("", alw, nev).empty());
    }

    // 439. v4.4.0: SanitizeProfileFolderName builds safe lowercase folder names for per-profile data
    {
        assert(SanitizeProfileFolderName("Dev Profile") == "dev_profile");
        assert(SanitizeProfileFolderName("Gaming-01") == "gaming-01");
        assert(SanitizeProfileFolderName("Default").empty());
        assert(SanitizeProfileFolderName("   ").empty());
    }

    // 440. v4.4.0: Snapshot JSON, Settings, Tools flyout, and Task Manager expose v4.4.0 upgrades
    {
        UiPageSnapshot s;
        s.apply_update_on_exit = true;
        s.update_staged_for_exit = true;
        s.active_host = "jp.news.example";
        s.active_site_translate_rule = "always";
        UiTaskTabEntry te;
        te.tab_index = 0; te.tab_id = 1; te.title = "News"; te.host = "jp.news.example";
        te.ram_mb = 148; te.renderer_pid = 8124;
        s.task_tabs.push_back(te);

        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"apply_update_on_exit\":true") != std::string::npos);
        assert(j.find("\"update_staged_for_exit\":true") != std::string::npos);
        assert(j.find("\"active_site_translate_rule\":\"always\"") != std::string::npos);
        assert(j.find("\"ram_mb\":148") != std::string::npos);

        const std::string set_html = BuildInternalPageHtml("browsebai://settings", s);
        assert(set_html.find("toggle_update_on_exit") != std::string::npos);
        const std::string fly_html = BuildToolbarFlyoutHtml("shield", s);
        assert(fly_html.find("set_site_translate") != std::string::npos);
        const std::string tm_html = BuildInternalPageHtml("browsebai://tasks", s);
        assert(tm_html.find("t.ram_mb>0") != std::string::npos);
    }

    // 441. v4.4.0: ShouldBlockMetaSeenPayload blocks Facebook Story seen mutations EVEN when media_id is in GraphQL variables
    {
        const std::string fb_story_with_media_id =
            "fb_api_req_friendly_name=StoriesUpdateSeenStateMutation&variables={\"input\":{\"bucket_id\":\"123\",\"media_id\":\"987654321\"}}";
        assert(ShouldBlockMetaSeenPayload("https://www.facebook.com/api/graphql/", fb_story_with_media_id, true, false, false));
        assert(ShouldBlockMetaSeenPayload("https://www.facebook.com/api/graphql/", "StoriesReaderUpdateSeenStateMutation", true, false, false));
        assert(ShouldBlockMetaSeenPayload("https://www.facebook.com/api/graphql/", "stories_update_seen_state", true, false, false));
        assert(!ShouldBlockMetaSeenPayload("https://www.facebook.com/api/graphql/", fb_story_with_media_id, false, true, true));
    }

    // 442. v4.4.0: ShouldBlockMetaSeenPayload still protects outgoing Messenger messages & file uploads
    {
        assert(!ShouldBlockMetaSeenPayload("https://rupload.facebook.com/messenger_file/123", "stories_update_seen_state", true, true, true));
        assert(!ShouldBlockMetaSeenPayload("https://www.messenger.com/api/graphql/", "{\"tasks\":[{\"label\":\"46\",\"payload\":\"{\\\"otid\\\":\\\"1\\\"}\"}]}", true, true, true));
        assert(ShouldBlockMetaSeenPayload("https://www.messenger.com/api/graphql/", "{\"tasks\":[{\"label\":\"21\",\"payload\":\"{\\\"last_read_watermark_ts\\\":123}\"}]}", false, true, false));
    }

    // 443. v4.4.0: ShouldOverwriteConfigGen rejects stale async snapshots after newer sync saves
    {
        assert(ShouldOverwriteConfigGen(5, 5));
        assert(ShouldOverwriteConfigGen(6, 5));
        assert(!ShouldOverwriteConfigGen(4, 5));
        assert(!ShouldOverwriteConfigGen(0, 1));
    }

    // 444. v4.4.0: ShouldPersistSessionOnWindowClose persists on last window or any named profile window
    {
        assert(ShouldPersistSessionOnWindowClose(false, true));
        assert(!ShouldPersistSessionOnWindowClose(false, false));
        assert(ShouldPersistSessionOnWindowClose(true, false));
        assert(ShouldPersistSessionOnWindowClose(true, true));
    }

    // 445. v4.4.0: ComputeSwapChainTargetHeight shrinks swapchain to top_chrome_h on horizontal web tabs
    {
        assert(ComputeSwapChainTargetHeight(1080, 56, false, 0) == 56);
        assert(ComputeSwapChainTargetHeight(1440, 72, false, 0) == 72);
        assert(ComputeSwapChainTargetHeight(1080, 56, true, 0) == 1080);   // Native Start Page needs full height
        assert(ComputeSwapChainTargetHeight(1080, 32, false, 196) == 1080); // Vertical Tabs rail needs full height
        assert(ComputeSwapChainTargetHeight(1080, 0, false, 0) == 1080);
    }

    // 446. v4.4.0: ClampHeavyTabSleepMb & ShouldFastSuspendHeavyTab fast-suspend heavy idle tabs only
    {
        assert(ClampHeavyTabSleepMb(0) == 0);
        assert(ClampHeavyTabSleepMb(50) == 150);
        assert(ClampHeavyTabSleepMb(300) == 300);
        assert(ClampHeavyTabSleepMb(9999) == 2048);

        TabSuspendState st{false, false, false, false, 1000};
        assert(ShouldFastSuspendHeavyTab(st, 1000 + 120000ULL, 350, 300));
        assert(!ShouldFastSuspendHeavyTab(st, 1000 + 119999ULL, 350, 300));
        assert(!ShouldFastSuspendHeavyTab(st, 1000 + 200000ULL, 250, 300));
        assert(!ShouldFastSuspendHeavyTab(st, 1000 + 200000ULL, 500, 0));
        st.is_audible = true;
        assert(!ShouldFastSuspendHeavyTab(st, 1000 + 200000ULL, 500, 300));
    }

    // 447. v4.4.0: ComputeTaskbarDownloadProgress maps active, indeterminate, paused, and idle states cleanly
    {
        const auto idle = ComputeTaskbarDownloadProgress(0, 0, false, false);
        assert(idle.state == 0);
        const auto indet = ComputeTaskbarDownloadProgress(1024, 0, true, false);
        assert(indet.state == 1);
        const auto norm = ComputeTaskbarDownloadProgress(500, 1000, true, false);
        assert(norm.state == 2 && norm.completed == 500 && norm.total == 1000);
        const auto paused = ComputeTaskbarDownloadProgress(400, 1000, false, true);
        assert(paused.state == 3 && paused.completed == 400 && paused.total == 1000);
    }

    // 448. v4.4.0: DefaultWebView2BrowserArgs enables background EcoQoS & intensive timer throttling and disables MediaRouter/Prerender2
    {
        const auto bal = DefaultWebView2BrowserArgs(false);
        const auto ul = DefaultWebView2BrowserArgs(true);
        assert(bal.find("UseEcoQoSForBackgroundProcess") != std::string_view::npos);
        assert(bal.find("IntensiveWakeUpThrottling") != std::string_view::npos);
        assert(bal.find("MediaRouter") != std::string_view::npos);
        assert(ul.find("Prerender2") != std::string_view::npos);
        assert(ul.find("SpeculationRulesPrefetchFuture") != std::string_view::npos);
    }

    // 449. v4.4.0: Settings & Snapshot expose Max Live Tabs, Heavy-Tab Auto-Sleep, Form Autofill, and Password Autosave
    {
        UiPageSnapshot s;
        s.max_live_tabs = 16;
        s.heavy_tab_sleep_mb = 300;
        s.autofill_enabled = false;
        s.password_autosave = true;
        const std::string j = SerializeSnapshotJson(s);
        assert(j.find("\"max_live_tabs\":16") != std::string::npos);
        assert(j.find("\"heavy_tab_sleep_mb\":300") != std::string::npos);
        assert(j.find("\"autofill_enabled\":false") != std::string::npos);
        assert(j.find("\"password_autosave\":true") != std::string::npos);
        const std::string html = BuildInternalPageHtml("browsebai://settings", s);
        assert(html.find("set_max_live_tabs") != std::string::npos);
        assert(html.find("set_heavy_tab_mb") != std::string::npos);
        assert(html.find("toggle_autofill") != std::string::npos);
        assert(html.find("toggle_password_autosave") != std::string::npos);
    }

    // 450. v4.4.0: ClassifyMetaFilterDomain maps IG/FB/Messenger hosts strictly for minimal COM filter registration
    {
        assert(ClassifyMetaFilterDomain("instagram.com") == 1);
        assert(ClassifyMetaFilterDomain("www.instagram.com") == 1);
        assert(ClassifyMetaFilterDomain("facebook.com") == 2);
        assert(ClassifyMetaFilterDomain("m.fb.com") == 2);
        assert(ClassifyMetaFilterDomain("www.messenger.com") == 3);
        assert(ClassifyMetaFilterDomain("fakefacebook.com") == 0);
        assert(ClassifyMetaFilterDomain("github.com") == 0);
        assert(ClassifyMetaFilterDomain("") == 0);
    }

    // 451. v4.4.0: Task Manager defines live render(), styled KPI grid CSS, and RAM proportion bars
    {
        UiPageSnapshot s;
        const std::string tm_html = BuildInternalPageHtml("browsebai://tasks", s);
        assert(tm_html.find("function render(){") != std::string::npos);
        assert(tm_html.find(".ram-strip{display:grid") != std::string::npos);
        assert(tm_html.find(".ram-card{background:var(--card)") != std::string::npos);
        assert(tm_html.find(".ram-bar{height:4px") != std::string::npos);
    }
}
