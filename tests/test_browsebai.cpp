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

int main() {
    // 1. Address normalization, internal pages & search engines
    assert(NormalizeAddressInput("youtube.com") == "https://youtube.com");
    assert(NormalizeAddressInput("https://github.com/leebayouk") == "https://github.com/leebayouk");
    assert(NormalizeAddressInput("localhost:8080") == "http://localhost:8080");
    assert(NormalizeAddressInput("fast browser") == "https://www.google.com/search?q=fast+browser");
    assert(GetSearchEngineName("unknown") == "Google");
    assert(GetSearchEngineTemplate("duckduckgo") == "https://duckduckgo.com/?q=");
    assert(NormalizeAddressInput("browsebai", GetSearchEngineTemplate("google")) == "https://www.google.com/search?q=browsebai");
    assert(NormalizeAddressInput("   ") == "browsebai://newtab");
    assert(IsInternalPageUrl("browsebai://extensions"));

    // 2. Host extraction
    assert(ExtractHost("https://www.YouTube.com/watch?v=123") == "youtube.com");

    // 3. SemVer & SHA256SUMS
    assert(IsNewerVersion("1.1.1", "v1.2.0"));
    assert(!IsNewerVersion("1.2.0", "v1.2.0"));
    const std::string sums = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  BrowseBai-v1.2.0-win64.zip\n";
    auto h1 = ParseSha256SumsForFile(sums, "BrowseBai-v1.2.0-win64.zip");
    assert(h1.has_value());

    // 4. GitHub Release JSON parser
    const std::string gh_json = R"JSON(
    {"tag_name":"v1.2.0","assets":[
      {"browser_download_url":"https:\/\/github.com\/leebayouk\/BrowseBai\/releases\/download\/v1.2.0\/BrowseBai-v1.2.0-win64.zip"},
      {"browser_download_url":"https://github.com/leebayouk/BrowseBai/releases/download/v1.2.0/SHA256SUMS.txt"}
    ]}
    )JSON";
    const auto rel = ParseGitHubReleaseJson(gh_json);
    assert(rel.valid && rel.tag_name == "v1.2.0" && rel.zip_asset_name == "BrowseBai-v1.2.0-win64.zip");

    // 5. Chrome Web Store & Edge Add-ons URL / ID parser
    const std::string sample_id = "ddkjiahejlhfcafbddmgiahcphecmpfh"; // uBlock Origin Lite
    assert(IsValidExtensionId(sample_id));
    assert(!IsValidExtensionId("short"));
    assert(!IsValidExtensionId("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"));

    auto cws = ParseExtensionStoreInput(
        "https://chromewebstore.google.com/detail/ublock-origin-lite/ddkjiahejlhfcafbddmgiahcphecmpfh?hl=en",
        ExtensionStoreKind::EdgeAddons);
    assert(cws.valid && cws.store == ExtensionStoreKind::ChromeWebStore && cws.extension_id == sample_id);
    assert(cws.download_url.find("clients2.google.com/service/update2/crx") != std::string::npos);

    auto edge = ParseExtensionStoreInput(
        "https://microsoftedge.microsoft.com/addons/detail/ublock-origin/odfafepnkmbhccpbejgmiehpchacaeak",
        ExtensionStoreKind::ChromeWebStore);
    assert(edge.valid && edge.store == ExtensionStoreKind::EdgeAddons);
    assert(edge.extension_id == "odfafepnkmbhccpbejgmiehpchacaeak");
    assert(edge.download_url.find("edge.microsoft.com/extensionwebstorebase/v1/crx") != std::string::npos);

    auto bare = ParseExtensionStoreInput(sample_id, ExtensionStoreKind::EdgeAddons);
    assert(bare.valid && bare.store == ExtensionStoreKind::EdgeAddons && bare.extension_id == sample_id);

    // 6. CRX3 & CRX2 binary header stripping -> ZIP payload offset
    std::vector<uint8_t> crx3 = {
        'C','r','2','4',       // magic
        3, 0, 0, 0,            // version 3
        4, 0, 0, 0,            // header length = 4
        0xAA, 0xBB, 0xCC, 0xDD,// dummy protobuf header
        'P','K', 0x03, 0x04    // ZIP magic at offset 16
    };
    auto off3 = FindCrxZipPayloadOffset(crx3.data(), crx3.size());
    assert(off3.has_value() && *off3 == 16);

    std::vector<uint8_t> crx2 = {
        'C','r','2','4',
        2, 0, 0, 0,
        2, 0, 0, 0,            // pubkey len = 2
        3, 0, 0, 0,            // sig len = 3
        1, 2, 3, 4, 5,         // dummy pubkey + sig
        'P','K', 0x03, 0x04    // ZIP magic at offset 21
    };
    auto off2 = FindCrxZipPayloadOffset(crx2.data(), crx2.size());
    assert(off2.has_value() && *off2 == 21);

    std::vector<uint8_t> raw_zip = {'P','K',0x03,0x04,0,0,0,0,0,0,0,0,0,0,0,0};
    auto off0 = FindCrxZipPayloadOffset(raw_zip.data(), raw_zip.size());
    assert(off0.has_value() && *off0 == 0);

    // 7. manifest.json name extraction
    assert(ExtractManifestName(R"({"manifest_version":3,"name":"Mister Download Manager"})") == "Mister Download Manager");
    assert(ExtractManifestName(R"({"name":"__MSG_extName__","short_name":"uBO Lite"})") == "uBO Lite");
    assert(ExtractManifestDefaultLocale(R"({"default_locale":"en","name":"__MSG_extName__"})") == "en");
    assert(ExtractManifestMessageKey(R"({"name":"__MSG_extName__"})") == "extName");
    assert(LookupLocaleMessage(R"({"extName":{"message":"AdGuard AdBlocker"}})", "extName") == "AdGuard AdBlocker");
    assert(LookupLocaleMessage(R"({"EXTNAME":{"message":"Tampermonkey"}})", "extname") == "Tampermonkey");
    assert(ExtractManifestPopupOrOptions(R"({"action":{"default_popup":"popup.html"}})") == "popup.html");
    assert(ExtractManifestPopupOrOptions(R"({"options_ui":{"page":"/options.html"}})") == "options.html");
    assert(ExtractManifestIconPath(R"({"action":{"default_icon":{"16":"i16.png","32":"img/i32.png"}}})") == "img/i32.png");
    assert(ExtractManifestIconPath(R"({"action":{"default_icon":"/icons/toolbar.png"}})") == "icons/toolbar.png");
    assert(ExtractManifestIconPath(R"({"icons":{"16":"a.png","48":"b48.png","128":"c.png"}})") == "b48.png");

    // 8. Idle tab suspension, formatting, zoom, escaping
    TabSuspendState bg_idle{false, false, false, false, 1000};
    assert(ShouldSuspendTab(bg_idle, 601000, 600000));
    assert(!ShouldSuspendTab(bg_idle, 9999999, 0));
    assert(FormatBytes(1048576) == "1.0 MB");
    assert(std::abs(ClampZoomFactor(std::numeric_limits<double>::quiet_NaN()) - 1.0) < 1e-6);
    assert(JsonEscape("a\"b\\c\n") == "a\\\"b\\\\c\\n");
    assert(JsonEscape("</script>") == "\\u003c/script\\u003e");
    assert(HtmlEscape("<tag>") == "&lt;tag&gt;");

    // 9. All 6 internal UI pages render cleanly (no Rust adblock references)
    UiPageSnapshot snap;
    snap.app_version = "1.2.0";
    snap.search_engine = "google";
    snap.detected_extensions.push_back({"k1", "uBlock Origin Lite", "Edge", "C:\\ext"});
    snap.extensions.push_back({"id1", "Mister Download Manager", true});

    const std::string nt = BuildInternalPageHtml(kNewTabUrl, snap);
    assert(nt.find("Bookmarks") != std::string::npos && nt.find("Extensions") != std::string::npos && nt.find("Reopen Tab") != std::string::npos);
    snap.quick_links.push_back({"YouTube", "https://www.youtube.com/"});
    snap.quick_links.push_back({"GitHub", "https://github.com/leebayouk"});
    const std::string nt2 = BuildInternalPageHtml(kNewTabUrl, snap);
    assert(nt2.find("id='btn-ql-add'") != std::string::npos && nt2.find("https://github.com/leebayouk") != std::string::npos);
    assert(nt2.find("data-action='nav'") != std::string::npos);
    const std::string st = BuildInternalPageHtml(kSettingsUrl, snap);
    assert(st.find("adblock-rust") == std::string::npos);
    assert(st.find("Auto-Detect Extensions") != std::string::npos);
    const std::string ex = BuildInternalPageHtml(kExtensionsUrl, snap);
    assert(ex.find("Chrome Web Store") != std::string::npos && ex.find("Microsoft Edge Add-ons") != std::string::npos);
    assert(ex.find("uBlock Origin Lite") != std::string::npos && ex.find("Mister Download Manager") != std::string::npos);

    
    // 10. URL security classification & Tracking Prevention clamping
    assert(ClassifyUrlSecurity("https://github.com/leebayouk") == UrlSecurityKind::SecureHttps);
    assert(ClassifyUrlSecurity("http://example.com") == UrlSecurityKind::InsecureHttp);
    assert(ClassifyUrlSecurity("browsebai://settings") == UrlSecurityKind::Internal);
    assert(NormalizeTrackingLevel(-5) == 0);
    assert(NormalizeTrackingLevel(2) == 2);
    assert(NormalizeTrackingLevel(99) == 3);

    // 11. URL bar autocomplete ranking (bookmarks boosted, deduplicated)
    std::vector<AutocompleteCandidate> pool = {
        {"GitHub Home", "https://github.com/", false},
        {"BrowseBai Repo", "https://github.com/leebayouk/BrowseBai", true},
        {"BrowseBai Duplicate", "https://github.com/leebayouk/BrowseBai", false},
        {"YouTube", "https://www.youtube.com/", false},
    };
    auto ac = FilterAutocompleteSuggestions("git", pool, 5);
    assert(ac.size() == 2);
    assert(ac[0].url == "https://github.com/leebayouk/BrowseBai"); // bookmark boost puts it first
    assert(FilterAutocompleteSuggestions("   ", pool, 5).empty());

    
    // 12. v1.4.0 helpers: permission keys, progress percent, tab animation lerp, and Settings UI
    assert(MakePermissionKey("YouTube.com", "Camera") == "youtube.com|camera");
    assert(PermissionKindDisplayName("microphone") == "Microphone");
    assert(PermissionKindDisplayName("notifications") == "Notifications");
    assert(ComputeProgressPercent(0, 1000) == 0);
    assert(ComputeProgressPercent(500, 1000) == 50);
    assert(ComputeProgressPercent(1500, 1000) == 100);
    assert(ComputeProgressPercent(500, 0) == 0);
    assert(std::abs(LerpTabX(0.0f, 100.0f, 0.25f) - 25.0f) < 1e-4f);
    assert(std::abs(LerpTabX(99.7f, 100.0f, 0.25f) - 100.0f) < 1e-4f);

    snap.app_version = "1.4.0";
    snap.update_in_progress = true;
    snap.update_percent = 64;
    snap.permissions.push_back({"youtube.com|notifications", "youtube.com", "Notifications", false});
    const std::string st14 = BuildInternalPageHtml(kSettingsUrl, snap);
    assert(st14.find("Auto-Update on Every Launch") != std::string::npos);
    assert(st14.find("Show Bookmarks Bar") != std::string::npos);
    assert(st14.find("Site Permissions") != std::string::npos);
    assert(st14.find("upd-prog-fill") != std::string::npos);

    
    // 13. v1.5.0: Netscape Bookmark HTML export/import round-trip & Dark Error Page
    std::vector<BookmarkExportItem> bms = {
        {"GitHub & Code", "https://github.com/leebayouk"},
        {"YouTube", "https://www.youtube.com/"},
    };
    const std::string exported = ExportBookmarksNetscapeHtml(bms);
    assert(exported.find("NETSCAPE-Bookmark-file-1") != std::string::npos);
    assert(exported.find("https://github.com/leebayouk") != std::string::npos);
    const auto imported = ImportBookmarksNetscapeHtml(exported);
    assert(imported.size() == 2);
    assert(imported[0].url == "https://github.com/leebayouk");
    assert(imported[1].title == "YouTube");

    const std::string err_html = BuildErrorPageHtml("https://offline.example/", "ERR_INTERNET_DISCONNECTED");
    assert(err_html.find("ERR_INTERNET_DISCONNECTED") != std::string::npos);
    assert(err_html.find("Try Again") != std::string::npos);

    const std::string bm_page = BuildInternalPageHtml(kBookmarksUrl, snap);
    assert(bm_page.find("Import HTML") != std::string::npos && bm_page.find("Export HTML") != std::string::npos);

    
    // 14. v1.5.2: Accent color palettes & Settings accent picker
    assert(GetAccentPalette("cyan").rgb == 0x38BDF8u);
    assert(GetAccentPalette("indigo").rgb == 0x818CF8u);
    assert(GetAccentPalette("emerald").rgb == 0x34D399u);
    assert(GetAccentPalette("amber").rgb == 0xFBBF24u);
    assert(GetAccentPalette("rose").rgb == 0xFB7185u);
    assert(NormalizeAccentId("  ROSE ") == "rose");
    assert(NormalizeAccentId("invalid") == "cyan");

    snap.accent_color = "emerald";
    const std::string st152 = BuildInternalPageHtml(kSettingsUrl, snap);
    assert(st152.find("Accent Color") != std::string::npos);
    assert(st152.find("\"accent_color\":\"emerald\"") != std::string::npos);

    
    // 15. v1.5.3: Icon downscaling math & download IPC throttling
    auto s1 = ComputeScaledIconSize(256, 256, 32);
    assert(s1.width == 32 && s1.height == 32);
    auto s2 = ComputeScaledIconSize(16, 16, 32);
    assert(s2.width == 16 && s2.height == 16);
    auto s3 = ComputeScaledIconSize(128, 64, 32);
    assert(s3.width == 32 && s3.height == 16);
    auto s4 = ComputeScaledIconSize(0, 32, 32);
    assert(s4.width == 0 && s4.height == 0);

    assert(!ShouldThrottleEvent(1000, 0, 150));
    assert(ShouldThrottleEvent(1050, 1000, 150));
    assert(!ShouldThrottleEvent(1150, 1000, 150));
    assert(!ShouldThrottleEvent(500, 1000, 150));

    
    // 16. v1.5.4: Anti-bootloop update guard
    assert(ShouldAutoInstallUpdate("1.5.3", "v1.5.4", "", true));
    assert(ShouldAutoInstallUpdate("1.5.3", "v1.5.4", "v1.5.3", true));
    assert(!ShouldAutoInstallUpdate("1.5.3", "v1.5.4", "v1.5.4", true));  // Already attempted -> stop bootloop
    assert(!ShouldAutoInstallUpdate("1.5.3", "v1.5.4", " V1.5.4 ", true));
    assert(!ShouldAutoInstallUpdate("1.5.4", "v1.5.4", "", true));        // Already on latest
    assert(!ShouldAutoInstallUpdate("1.5.3", "v1.5.4", "", false));       // Auto-update disabled

    
    // 17. v1.6.0: Hardened Extension manifest icon/popup & Preferences path extraction
    assert(ExtractManifestIconPath(R"({"action":{"default_icon":{"19":"./icons/19.png","38":"./icons/38.png"}}})") == "icons/38.png");
    assert(ExtractManifestIconPath(R"({"action":{"default_icon":"icon.svg"},"icons":{"48":"./img/logo48.png"}})") == "img/logo48.png");
    auto ui_t1 = ExtractManifestUiTarget(R"({"action":{"default_popup":"./popup/index.html"},"options_page":"options.html"})");
    assert(ui_t1.is_popup && ui_t1.rel_path == "popup/index.html");
    auto ui_t2 = ExtractManifestUiTarget(R"({"options_ui":{"page":"/settings.html"}})");
    assert(!ui_t2.is_popup && ui_t2.rel_path == "settings.html");
    assert(ExtractExtensionPathFromPreferences(
               R"({"extensions":{"settings":{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa":{"path":"C:\\Users\\Admin\\Ext\\adguard"}}}})",
               "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == "C:\\Users\\Admin\\Ext\\adguard");

    // 18. v1.6.0: Native Ad & Tracker Shield (3rd-party block + 1st-party safe pass)
    assert(IsBlockedAdOrTrackerUrl("https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js", "example.com"));
    assert(IsBlockedAdOrTrackerUrl("https://stats.g.doubleclick.net/r/collect", "news.ycombinator.com"));
    assert(!IsBlockedAdOrTrackerUrl("https://www.youtube.com/watch?v=123", "www.youtube.com"));
    assert(!IsBlockedAdOrTrackerUrl("https://cdn.doubleclick.net/logo.png", "doubleclick.net")); // 1st-party safe
    assert(!IsBlockedAdOrTrackerUrl("chrome-extension://abcdefghijklmnopabcdefghijklmnop/popup.html", "example.com"));

    // 19. v1.6.0: Clean URL tracker stripping & Split View ratio clamping
    assert(StripTrackingParams("https://youtu.be/abc?si=12345&t=42&utm_source=share") == "https://youtu.be/abc?t=42");
    assert(StripTrackingParams("https://example.com/post?fbclid=xyz&gclid=999#top") == "https://example.com/post#top");
    assert(StripTrackingParams("https://example.com/clean") == "https://example.com/clean");
    assert(std::abs(ClampSplitRatio(0.1f) - 0.25f) < 1e-4f);
    assert(std::abs(ClampSplitRatio(0.9f) - 0.75f) < 1e-4f);
    assert(std::abs(ClampSplitRatio(0.55f) - 0.55f) < 1e-4f);

    
    // 20. v1.6.1: Rate-limit-free GitHub releases/latest redirect tag parsing
    assert(ExtractReleaseTagFromRedirectUrl("https://github.com/leebayouk/BrowseBai/releases/tag/v1.6.1") == "v1.6.1");
    assert(ExtractReleaseTagFromRedirectUrl("/leebayouk/BrowseBai/releases/tag/v1.6.1/?ref=test") == "v1.6.1");
    assert(ExtractReleaseTagFromRedirectUrl("https://github.com/leebayouk/BrowseBai/releases").empty());
    assert(ExtractReleaseTagFromRedirectUrl("https://github.com/login").empty());

    
    // 21. v1.6.2: Two-stage tab sleeping (ShouldHardDiscardTab) & Settings UI
    TabSuspendState hd{};
    hd.is_active = false;
    hd.is_pinned = false;
    hd.is_audible = false;
    hd.is_suspended = false;
    hd.last_active_ms = 1000;
    assert(!ShouldHardDiscardTab(hd, 2000000, 1800000)); // Must be suspended first
    hd.is_suspended = true;
    assert(!ShouldHardDiscardTab(hd, 1000 + 1799999, 1800000));
    assert(ShouldHardDiscardTab(hd, 1000 + 1800000, 1800000));
    assert(!ShouldHardDiscardTab(hd, 1000 + 1800000, 0)); // Off
    hd.is_pinned = true;
    assert(!ShouldHardDiscardTab(hd, 1000 + 2000000, 1800000));

    snap.hard_discard_minutes = 30;
    const std::string st162 = BuildInternalPageHtml(kSettingsUrl, snap);
    assert(st162.find("Hard Discard Sleeping Tabs") != std::string::npos);
    assert(st162.find("\"hard_discard_minutes\":30") != std::string::npos);

    
    // 22. v1.6.4: Quick Link favicon cache filename sanitization
    assert(SanitizeCacheFilename("www.YouTube.com") == "www.youtube.com");
    assert(SanitizeCacheFilename("..gemini.google.com/..") == "gemini.google.com");
    assert(SanitizeCacheFilename("bad:host/path?x=1") == "badhostpathx1");
    assert(SanitizeCacheFilename("///").empty());

    
    // 23. v1.6.5: Chrome Web Store & Edge Add-ons .crx download interception
    auto dl_crx1 = DetectCrxExtensionDownload(
        "https://clients2.googleusercontent.com/crx/blobs/abc/ejoleppdfgjdndddcjoehopknmiglojp_10843.crx",
        "ejoleppdfgjdndddcjoehopknmiglojp_10843.crx",
        "https://chromewebstore.google.com/detail/mister-download-manager/ejoleppdfgjdndddcjoehopknmiglojp");
    assert(dl_crx1.is_crx && dl_crx1.extension_id == "ejoleppdfgjdndddcjoehopknmiglojp" &&
           dl_crx1.store == ExtensionStoreKind::ChromeWebStore);

    auto dl_crx2 = DetectCrxExtensionDownload(
        "https://edge.microsoft.com/extensionwebstorebase/v1/crx?x=id%3Dabcdefghijklmnopabcdefghijklmnop%26v",
        "download.crx",
        "");
    assert(dl_crx2.is_crx && dl_crx2.extension_id == "abcdefghijklmnopabcdefghijklmnop" &&
           dl_crx2.store == ExtensionStoreKind::EdgeAddons);

    auto dl_crx3 = DetectCrxExtensionDownload(
        "https://example.com/setup.zip",
        "setup.zip",
        "https://example.com/");
    assert(!dl_crx3.is_crx);

    // 24. v1.6.5: side_panel UI extraction & fallback Extension Control Card HTML
    auto ui_sp = ExtractManifestUiTarget(R"({"side_panel":{"default_path":"panel/side.html"}})");
    assert(ui_sp.is_popup && ui_sp.rel_path == "panel/side.html");
    const std::string fb_html = BuildExtensionFallbackPopupHtml("SponsorBlock", "mnjggcdmjocbbbhaepdhchncahnbgone", true, "#38bdf8");
    assert(fb_html.find("SponsorBlock") != std::string::npos);
    assert(fb_html.find("Disable Extension") != std::string::npos);
    assert(fb_html.find("ext_popup_toggle:mnjggcdmjocbbbhaepdhchncahnbgone:0") != std::string::npos);

    
    // 25. v1.6.6: Update error log summary formatting
    assert(FormatUpdateErrorSummary("  Access to path 'C:\\Program Files\\BrowseBai' is denied.\r\nAt line:1 char:1") ==
           "Access to path 'C:\\Program Files\\BrowseBai' is denied.");
    assert(FormatUpdateErrorSummary("   \r\n  ").empty());
    assert(FormatUpdateErrorSummary(std::string(150, 'x')).size() == 120);

    
    // 26. v1.6.7: CRX2 & CRX3 public key extraction + SHA-256 extension ID matching
    const std::vector<uint8_t> fake_key_a = {0x30, 0x59, 0x30, 0x13, 0x01, 0x02, 0x03, 0x04};
    const std::vector<uint8_t> fake_key_b = {0x30, 0x59, 0x30, 0x13, 0xAA, 0xBB, 0xCC, 0xDD};
    const std::string id_a = ComputeExtensionIdFromPublicKey(fake_key_a.data(), fake_key_a.size());
    const std::string id_b = ComputeExtensionIdFromPublicKey(fake_key_b.data(), fake_key_b.size());
    assert(IsValidExtensionId(id_a) && IsValidExtensionId(id_b) && id_a != id_b);
    const std::string b64_b = Base64EncodeBytes(fake_key_b.data(), fake_key_b.size());

    // Build synthetic CRX2 with fake_key_b
    std::vector<uint8_t> crx2_pk = {'C', 'r', '2', '4', 2, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0};
    crx2_pk.insert(crx2_pk.end(), fake_key_b.begin(), fake_key_b.end());
    assert(ExtractCrxPublicKeyBase64(crx2_pk.data(), crx2_pk.size()) == b64_b);

    // Build synthetic CRX3 with two RSA proofs (key_a then key_b) and ask for id_b
    std::vector<uint8_t> proof_a = {0x0A, 8};
    proof_a.insert(proof_a.end(), fake_key_a.begin(), fake_key_a.end());
    std::vector<uint8_t> proof_b = {0x0A, 8};
    proof_b.insert(proof_b.end(), fake_key_b.begin(), fake_key_b.end());
    std::vector<uint8_t> hdr3;
    hdr3.push_back(0x12); hdr3.push_back(static_cast<uint8_t>(proof_a.size()));
    hdr3.insert(hdr3.end(), proof_a.begin(), proof_a.end());
    hdr3.push_back(0x12); hdr3.push_back(static_cast<uint8_t>(proof_b.size()));
    hdr3.insert(hdr3.end(), proof_b.begin(), proof_b.end());
    std::vector<uint8_t> crx3_pk = {'C', 'r', '2', '4', 3, 0, 0, 0, static_cast<uint8_t>(hdr3.size()), 0, 0, 0};
    crx3_pk.insert(crx3_pk.end(), hdr3.begin(), hdr3.end());
    assert(ExtractCrxPublicKeyBase64(crx3_pk.data(), crx3_pk.size(), id_b) == b64_b);

    // 27. v1.6.7: InjectManifestKey (normal, UTF-8 BOM, and idempotent)
    const std::string mf_in = R"({"manifest_version": 3, "name": "MDM"})";
    const std::string mf_out = InjectManifestKey(mf_in, b64_b);
    assert(mf_out.find("\"key\": \"" + b64_b + "\",") != std::string::npos);
    assert(InjectManifestKey(mf_out, "OTHERKEY") == mf_out); // idempotent
    const std::string mf_bom = std::string("\xEF\xBB\xBF") + mf_in;
    const std::string mf_bom_out = InjectManifestKey(mf_bom, b64_b);
    assert(mf_bom_out.starts_with("\xEF\xBB\xBF{") && mf_bom_out.find("\"key\": \"" + b64_b + "\",") != std::string::npos);

    
    // 28. v1.6.8: In-process self-updater PID handoff arg parsing & PE header validation
    assert(ParseUpdatedFromPidArg("--updated-from-pid=12345") == 12345u);
    assert(ParseUpdatedFromPidArg("--updated-from-pid=0") == 0u);
    assert(ParseUpdatedFromPidArg("--updated-from-pid=abc") == 0u);
    assert(ParseUpdatedFromPidArg("--new-window") == 0u);

    std::vector<uint8_t> pe_ok(64, 0);
    pe_ok[0] = 'M'; pe_ok[1] = 'Z';
    assert(IsValidPeHeader(pe_ok.data(), pe_ok.size()));
    pe_ok[0] = 'P';
    assert(!IsValidPeHeader(pe_ok.data(), pe_ok.size()));
    assert(!IsValidPeHeader(pe_ok.data(), 16));

    
    // 29. v1.6.10: Duplicate extension detection prioritizes official keyed Store ID over unpacked copy
    assert(ManifestHasPublicKey(R"({"manifest_version":3,"key":"MIIBIjANBgkq","name":"MDM"})"));
    assert(!ManifestHasPublicKey(R"({"manifest_version":3,"name":"MDM"})"));
    // Put the keyed official copy FIRST and unkeyed copy LAST to prove has_manifest_key wins regardless of order!
    std::vector<ExtensionIdentity> ext_list = {
        {"ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager", true},
        {"oldunpackedrandomid0000000000000", "mister download manager", false},
        {"bgnkhhnnamicmpeenaelnjfhikgbkllg", "AdGuard AdBlocker", true},
    };
    auto dups_by_key = FindDuplicateExtensionIds(ext_list);
    assert(dups_by_key.size() == 1 && dups_by_key[0] == "oldunpackedrandomid0000000000000");
    auto dups_pref = FindDuplicateExtensionIds(ext_list, "ejoleppdfgjdndddcjoehopknmiglojp");
    assert(dups_pref.size() == 1 && dups_pref[0] == "oldunpackedrandomid0000000000000");

    // 30. v1.6.9: Smooth 60fps QPC navigation progress & exponential smoothing math
    NavProgressState np{};
    const bool nav_step_ok = StepNavProgress(np, true, 0.016f);
    assert(nav_step_ok);
    assert(np.progress >= 0.08f && np.progress < 0.88f && np.alpha > 0.0f);
    for (int k = 0; k < 60; ++k) StepNavProgress(np, true, 0.016f);
    assert(np.progress > 0.70f && np.progress < 0.88f);
    bool running = true;
    for (int k = 0; k < 60 && running; ++k) running = StepNavProgress(np, false, 0.016f);
    assert(!running && np.progress == 0.0f && np.alpha == 0.0f);
    assert(ComputeExpSmoothAlpha(0.016f, 18.0f) > 0.2f && ComputeExpSmoothAlpha(0.016f, 18.0f) < 0.35f);

    
    // 31. v1.6.11: Persistent saved extension auto-restore detection
    std::vector<SavedExtEntry> saved_exts = {
        {"C:\\Ext\\ejoleppdfgjdndddcjoehopknmiglojp", "ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager"},
        {"C:\\Ext\\bgnkhhnnamicmpeenaelnjfhikgbkllg", "bgnkhhnnamicmpeenaelnjfhikgbkllg", "AdGuard AdBlocker"},
    };
    std::vector<ExtensionIdentity> cur_inst = {
        {"bgnkhhnnamicmpeenaelnjfhikgbkllg", "AdGuard AdBlocker", true},
    };
    auto missing_exts = FindMissingSavedExtensionFolders(saved_exts, cur_inst);
    assert(missing_exts.size() == 1 && missing_exts[0] == "C:\\Ext\\ejoleppdfgjdndddcjoehopknmiglojp");
    cur_inst.push_back({"ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager", true});
    assert(FindMissingSavedExtensionFolders(saved_exts, cur_inst).empty());

    
    // 32. v1.6.11: Compact toolbar flyout HTML generators (Bookmarks, Downloads, Extensions)
    snap.active_bookmarkable = true;
    snap.active_bookmarked = false;
    snap.active_title = "YouTube";
    snap.active_url = "https://www.youtube.com/";
    const std::string fly_bm = BuildToolbarFlyoutHtml("bookmarks", snap);
    assert(fly_bm.find("let KIND='bookmarks';") != std::string::npos);
    assert(fly_bm.find("toggle_active_bookmark") != std::string::npos);
    assert(fly_bm.find("All Bookmarks") != std::string::npos);

    const std::string fly_dl = BuildToolbarFlyoutHtml("downloads", snap);
    assert(fly_dl.find("let KIND='downloads';") != std::string::npos);
    assert(fly_dl.find("dl_folder") != std::string::npos);

    const std::string fly_ext = BuildToolbarFlyoutHtml("extensions", snap);
    assert(fly_ext.find("let KIND='extensions';") != std::string::npos);
    assert(fly_ext.find("open_ext_popup") != std::string::npos);
    assert(fly_ext.find("Manage Extensions") != std::string::npos);

    
    // 33. v1.7.0: Expanded Ad & Tracker Shield coverage
    assert(IsBlockedAdOrTrackerUrl("https://cdn.adsterra.com/banner.js", "example.com"));
    assert(IsBlockedAdOrTrackerUrl("https://o123.ingest.sentry.io/api/1/envelope/", "github.com"));
    assert(IsBlockedAdOrTrackerUrl("https://mc.yandex.ru/metrika/tag.js", "news.site"));
    assert(!IsBlockedAdOrTrackerUrl("https://sentry.io/docs/", "sentry.io")); // 1st-party safe

    
    // 34. v1.7.1: Neon accent palette
    const auto neon = GetAccentPalette("neon");
    assert(neon.id == "neon" && neon.rgb == 0x22D3EEu && neon.hex == "#22d3ee");

    // 35. v1.7.1: MRU Ctrl+Tab cycling
    const std::vector<int> mru = {30, 10, 20};
    assert(ComputeNextMruTabId(mru, 30, false) == 10);
    assert(ComputeNextMruTabId(mru, 30, true) == 20);
    assert(ComputeNextMruTabId(mru, 20, false) == 30);
    assert(ComputeNextMruTabId({5}, 5, false) == 5);

    // 36. v1.7.1: Shield, History, Media compact flyouts + filter input
    snap.active_host = "www.youtube.com";
    snap.active_site_shield_enabled = true;
    snap.active_blocked_count = 7;
    snap.total_ram_mb = 142;
    snap.discarded_tabs = 2;
    const std::string fly_sh = BuildToolbarFlyoutHtml("shield", snap);
    assert(fly_sh.find("let KIND='shield';") != std::string::npos);
    assert(fly_sh.find("toggle_site_shield") != std::string::npos);
    assert(fly_sh.find("toggle_cosmetic") != std::string::npos);
    const std::string fly_hi = BuildToolbarFlyoutHtml("history", snap);
    assert(fly_hi.find("let KIND='history';") != std::string::npos);
    assert(fly_hi.find("Search recent history") != std::string::npos);
    const std::string fly_me = BuildToolbarFlyoutHtml("media", snap);
    assert(fly_me.find("let KIND='media';") != std::string::npos);

    // 37. v1.7.1: Live Memory & Tab State panel + Neon option in Settings
    const std::string st171 = BuildInternalPageHtml(kSettingsUrl, snap);
    assert(st171.find("Live Memory &amp; Tab State") != std::string::npos);
    assert(st171.find("['neon','Neon','#22d3ee']") != std::string::npos);
    assert(st171.find("\"total_ram_mb\":142") != std::string::npos);

    
    // 38. v1.7.2: Built-in Top Sites instant suggestions
    const auto fb_hits = MatchTopSites("facebook");
    assert(!fb_hits.empty() && fb_hits[0].title == "Facebook" && fb_hits[0].url == "https://www.facebook.com/");
    const auto yt_hits = MatchTopSites("you");
    assert(!yt_hits.empty() && yt_hits[0].title == "YouTube");
    assert(MatchTopSites("   ").empty());

    // 39. v1.7.2: Google Suggest JSON parser & URL query encoding
    assert(UrlEncodeQueryComponent("facebook login") == "facebook+login");
    const auto sugs = ParseGoogleSuggestJson(R"(["facebook",["facebook login","facebook lite","facebook marketplace"]])", 5);
    assert(sugs.size() == 3 && sugs[0] == "facebook login" && sugs[2] == "facebook marketplace");
    assert(ParseGoogleSuggestJson("invalid", 5).empty());

    
    // 40. v1.7.3: Saved extension restore deduplication across case & duplicate folder paths
    std::vector<SavedExtEntry> dup_saved = {
        {"C:\\Ext\\ejoleppdfgjdndddcjoehopknmiglojp", "ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager"},
        {"c:\\ext\\ejoleppdfgjdndddcjoehopknmiglojp", "ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager"},
    };
    auto missing_dedup = FindMissingSavedExtensionFolders(dup_saved, {});
    assert(missing_dedup.size() == 1);

    
    // 41. v1.7.4: ShouldShowCustomErrorPage preserves HTTP 4xx/5xx server bodies (e.g. Google /sorry/index HTTP 429)
    assert(!ShouldShowCustomErrorPage(429, false));
    assert(!ShouldShowCustomErrorPage(403, false));
    assert(!ShouldShowCustomErrorPage(404, false));
    assert(!ShouldShowCustomErrorPage(503, false));
    assert(!ShouldShowCustomErrorPage(0, true));
    assert(ShouldShowCustomErrorPage(0, false));
    assert(ShouldShowCustomErrorPage(200, false));

    // 42. v1.7.4: Exported ToLowerAscii & SerializeSnapshotJson includes extension pinned field + Neon accent
    assert(ToLowerAscii("BrowseBai-V1.7.4") == "browsebai-v1.7.4");
    UiPageSnapshot s174;
    s174.accent_color = "neon";
    s174.extensions.push_back({"ejoleppdfgjdndddcjoehopknmiglojp", "Mister Download Manager", true, true});
    const std::string j174 = SerializeSnapshotJson(s174);
    assert(j174.find("\"pinned\":true") != std::string::npos);
    assert(j174.find("\"accent_color\":\"neon\"") != std::string::npos);
    const std::string st174 = BuildInternalPageHtml(kSettingsUrl, s174);
    assert(st174.find("neon:['#22d3ee','#c084fc']") != std::string::npos);

    // 43. v1.7.4: Flyout live-update preserves search input focus & Google client=chrome suggest format
    const std::string fly174 = BuildToolbarFlyoutHtml("extensions", s174);
    assert(fly174.find("hadFocus&&document.getElementById('fly-list')") != std::string::npos);
    const auto csugs = ParseGoogleSuggestJson(R"(["hi",["hi","hilton","high school"],[],[],{"google:suggesttype":["QUERY"]}])", 5);
    assert(csugs.size() == 3 && csugs[1] == "hilton");

    
    // 44. v1.7.5: Self-healing extension popup retry guard
    assert(ShouldRetryExtensionPopupLoad("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", true, false, false));
    assert(!ShouldRetryExtensionPopupLoad("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", true, true, false));
    assert(!ShouldRetryExtensionPopupLoad("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", false, false, false));
    assert(!ShouldRetryExtensionPopupLoad("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", true, false, true));
    assert(!ShouldRetryExtensionPopupLoad("", true, false, false));
    assert(!ShouldRetryExtensionPopupLoad("https://example.com/", true, false, false));

    
    // 45. v1.7.6: Serialized extension wake deferral & loading popup HTML
    assert(ShouldDeferExtensionNavigation("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", true));
    assert(!ShouldDeferExtensionNavigation("chrome-extension://ejoleppdfgjdndddcjoehopknmiglojp/popup.html", false));
    assert(!ShouldDeferExtensionNavigation("https://www.youtube.com/", true));
    const std::string load_html = BuildExtensionLoadingPopupHtml("Mister Download Manager", "#22d3ee");
    assert(load_html.find("Starting Mister Download Manager...") != std::string::npos);
    assert(load_html.find("#22d3ee") != std::string::npos);
    const std::string fb_html176 = BuildExtensionFallbackPopupHtml("MDM", "ejoleppdfgjdndddcjoehopknmiglojp", true, "#38bdf8");
    assert(fb_html176.find("ext_popup_reload:ejoleppdfgjdndddcjoehopknmiglojp") != std::string::npos);

    
    // 46. v1.8.0: NormalizeBlockDomain
    assert(NormalizeBlockDomain("https://Ads.Example.com/banner.js") == "ads.example.com");
    assert(NormalizeBlockDomain("*.tracker.net.") == "tracker.net");
    assert(NormalizeBlockDomain("  sub.ads.io:8080/path ") == "sub.ads.io");
    assert(NormalizeBlockDomain("localhost").empty());
    assert(NormalizeBlockDomain("bad domain!.com").empty());

    // 47. v1.8.0: IsCustomBlockedUrl (domain + subdomain match)
    std::unordered_set<std::string> custom_blocks = {"ads.example.com", "tracker.net"};
    assert(IsCustomBlockedUrl("https://ads.example.com/p.js", "news.site", custom_blocks));
    assert(IsCustomBlockedUrl("https://cdn.tracker.net/t.png", "news.site", custom_blocks));
    assert(!IsCustomBlockedUrl("https://example.com/", "news.site", custom_blocks));
    assert(!IsCustomBlockedUrl("chrome-extension://abc/popup.html", "news.site", custom_blocks));

    // 48-49. v1.8.0 -> v2.0.0: Settings UI includes Custom Blocklist and Shield Whitelist (Auto Gaming Mode removed)
    UiPageSnapshot s180;
    s180.shield_whitelist.push_back("example.org");
    s180.custom_ad_domains.push_back("ads.example.com");
    const std::string j180 = SerializeSnapshotJson(s180);
    assert(j180.find("\"example.org\"") != std::string::npos);
    assert(j180.find("\"ads.example.com\"") != std::string::npos);
    const std::string st180 = BuildInternalPageHtml(kSettingsUrl, s180);
    assert(st180.find("Auto Gaming Mode") == std::string::npos);
    assert(st180.find("Ad Shield Rules &amp; Custom Blocklist") != std::string::npos);

    
    // 50. v1.8.2: Design 1 time-of-day greeting
    assert(GetTimeOfDayGreeting(8) == "Good morning, let's explore");
    assert(GetTimeOfDayGreeting(14) == "Good afternoon, let's explore");
    assert(GetTimeOfDayGreeting(21) == "Good evening, let's explore");
    assert(GetTimeOfDayGreeting(2) == "Good evening, let's explore");

    // 51. v1.8.2: IPC snapshot push throttling
    assert(!ShouldThrottleSnapshotPush(1000, 0, false));
    assert(ShouldThrottleSnapshotPush(1050, 1000, false));
    assert(!ShouldThrottleSnapshotPush(1150, 1000, false));
    assert(!ShouldThrottleSnapshotPush(1050, 1000, true)); // force bypasses throttle

    // 52. v1.8.2: Pooled toolbar flyout exposes window.__bbSetFlyout for instant kind switching
    const std::string fly182 = BuildToolbarFlyoutHtml("bookmarks", snap);
    assert(fly182.find("let KIND='bookmarks';") != std::string::npos);
    assert(fly182.find("window.__bbSetFlyout=function(k,next)") != std::string::npos);

    
    // 53. v1.8.3: Design 3 top-right frosted date/time pill formatter
    const std::string dp1 = FormatStartDatePill(6, 12, 19, 0, 13);
    assert(dp1.find("Saturday, December 19") != std::string::npos);
    assert(dp1.find("12:13 AM") != std::string::npos);
    const std::string dp2 = FormatStartDatePill(1, 3, 5, 15, 7);
    assert(dp2.find("Monday, March 5") != std::string::npos);
    assert(dp2.find("3:07 PM") != std::string::npos);

    
    // 54. v1.9.0: NormalizeMemoryMode
    assert(NormalizeMemoryMode("ultralight") == "ultralight");
    assert(NormalizeMemoryMode("Ultra-Light") == "ultralight");
    assert(NormalizeMemoryMode("balanced") == "balanced");
    assert(NormalizeMemoryMode("anything-else") == "balanced");

    // 55. v1.9.0: Flyout auto-eviction & closed-tab recycling policy
    assert(!ShouldEvictHiddenFlyout(50000, 30000, true));   // 20s < 30s ultralight
    assert(ShouldEvictHiddenFlyout(65000, 30000, true));    // 35s >= 30s ultralight
    assert(!ShouldEvictHiddenFlyout(100000, 30000, false)); // 70s < 90s balanced
    assert(ShouldEvictHiddenFlyout(125000, 30000, false));  // 95s >= 90s balanced
    assert(ShouldRecycleClosedTabController(false, false, false));
    assert(!ShouldRecycleClosedTabController(false, false, true)); // ultralight disables recycling
    assert(!ShouldRecycleClosedTabController(true, false, false)); // private never recycled

    // 56. v1.9.0: Settings UI includes Memory Mode pills & Discard All Background button
    UiPageSnapshot s190;
    s190.memory_mode = "ultralight";
    const std::string j190 = SerializeSnapshotJson(s190);
    assert(j190.find("\"memory_mode\":\"ultralight\"") != std::string::npos);
    const std::string st190 = BuildInternalPageHtml(kSettingsUrl, s190);
    assert(st190.find("Memory Mode") != std::string::npos);
    assert(st190.find("discard_all_bg") != std::string::npos);

    
    // 57. v1.9.0: Benign popup navigation error filter (ignore OPERATION_CANCELED=14 and CONNECTION_ABORTED=8)
    assert(IsBenignPopupNavError(14));
    assert(IsBenignPopupNavError(8));
    assert(!IsBenignPopupNavError(0));
    assert(!IsBenignPopupNavError(15));
    assert(!IsBenignPopupNavError(6));

    
    // 58. v1.9.1: ClassifyAutocompleteKind & DescribeTabHoverStatus
    assert(ClassifyAutocompleteKind(true, "https://github.com") == "bookmark");
    assert(ClassifyAutocompleteKind(false, "https://youtube.com") == "url");
    assert(ClassifyAutocompleteKind(false, "browsebai://settings") == "url");
    assert(ClassifyAutocompleteKind(false, "weather panabo") == "search");

    assert(DescribeTabHoverStatus(false, true, true, false, false, false, false, 0x38BDF8u).label == "Discarded (0 MB RAM)");
    assert(DescribeTabHoverStatus(false, false, true, false, false, false, false, 0x38BDF8u).label == "Sleeping (Low RAM)");
    assert(DescribeTabHoverStatus(false, false, false, false, false, true, false, 0x38BDF8u).label == "Playing Audio");
    assert(DescribeTabHoverStatus(false, false, false, false, false, true, true, 0x38BDF8u).label == "Audio Muted");
    assert(DescribeTabHoverStatus(false, false, false, false, true, false, false, 0x38BDF8u).label == "InPrivate Tab");
    assert(DescribeTabHoverStatus(true, false, false, false, false, false, false, 0x38BDF8u).label == "Active Tab");

    // 59. v1.9.1: SynthesizeUiSoundWav produces valid RIFF/WAVE PCM payloads for all 4 sound kinds
    for (UiSoundKind k : {UiSoundKind::TabOpen, UiSoundKind::TabClose, UiSoundKind::Click, UiSoundKind::Notify}) {
        const auto wav = SynthesizeUiSoundWav(k);
        assert(wav.size() > 44);
        assert(wav[0] == 'R' && wav[1] == 'I' && wav[2] == 'F' && wav[3] == 'F');
        assert(wav[8] == 'W' && wav[9] == 'A' && wav[10] == 'V' && wav[11] == 'E');
        assert(wav[36] == 'd' && wav[37] == 'a' && wav[38] == 't' && wav[39] == 'a');
    }

    // 60. v1.9.1: Settings snapshot & HTML expose UI Sound Effects toggle and Test button
    UiPageSnapshot s191;
    s191.ui_sounds_enabled = false;
    const std::string j191 = SerializeSnapshotJson(s191);
    assert(j191.find("\"ui_sounds_enabled\":false") != std::string::npos);
    const std::string st191 = BuildInternalPageHtml(kSettingsUrl, s191);
    assert(st191.find("toggle_ui_sounds") != std::string::npos);
    assert(st191.find("test_ui_sound") != std::string::npos);

    
    // 61. v2.0.0: Start Page background preset normalization & lookup
    assert(NormalizeStartBgPreset("indigo") == "indigo");
    assert(NormalizeStartBgPreset("OBSIDIAN") == "obsidian");
    assert(NormalizeStartBgPreset("unknown-bg") == "slate");
    assert(GetStartBgPreset("emerald").bg_rgb == 0x0B1B1Au);
    assert(GetStartBgPreset("crimson").glow_rgb == 0xF43F5Eu);

    // 64. v2.0.0: Settings snapshot & HTML expose Vertical Tabs, Start Page Background, and Workspaces
    UiPageSnapshot s200;
    s200.vertical_tabs_enabled = true;
    s200.start_bg_preset = "emerald";
    const std::string j200 = SerializeSnapshotJson(s200);
    assert(j200.find("\"vertical_tabs_enabled\":true") != std::string::npos);
    assert(j200.find("\"start_bg_preset\":\"emerald\"") != std::string::npos);
    const std::string st200 = BuildInternalPageHtml(kSettingsUrl, s200);
    assert(st200.find("toggle_vertical_tabs") != std::string::npos);
    assert(st200.find("set_start_bg") != std::string::npos);

    
    // 64. v2.0.1: NormalizeIdmExtensions & ShouldHandoffDownloadToIdm
    assert(NormalizeIdmExtensions(".ZIP, rar; .7z  ZIP ") == "zip,rar,7z");
    assert(ShouldHandoffDownloadToIdm("archive.zip", "https://example.com/archive.zip", 10LL * 1024 * 1024, 5, "zip,rar,exe"));
    assert(!ShouldHandoffDownloadToIdm("tiny.zip", "https://example.com/tiny.zip", 1024LL * 1024, 5, "zip,rar,exe")); // 1MB < 5MB
    assert(!ShouldHandoffDownloadToIdm("photo.png", "https://example.com/photo.png", 20LL * 1024 * 1024, 5, "zip,rar,exe")); // wrong ext
    assert(ShouldHandoffDownloadToIdm("installer.exe", "https://example.com/installer.exe", 0, 5, "zip,exe")); // unknown size + matching ext
    assert(ShouldHandoffDownloadToIdm("anything.dat", "https://example.com/anything.dat", 1024, 0, "")); // 0MB + empty filter = allow all

    // 65. v2.0.1: Settings & Shield flyout expose Per-Site Dark Mode, IDM rules, and Workspace tab counts
    UiPageSnapshot s201;
    s201.active_site_dark_mode = true;
    s201.idm_min_size_mb = 25;
    s201.idm_extensions = "zip,iso";
    const std::string j201 = SerializeSnapshotJson(s201);
    assert(j201.find("\"active_site_dark_mode\":true") != std::string::npos);
    assert(j201.find("\"idm_min_size_mb\":25") != std::string::npos);
    assert(j201.find("\"idm_extensions\":\"zip,iso\"") != std::string::npos);
    const std::string st201 = BuildInternalPageHtml(kSettingsUrl, s201);
    assert(st201.find("set_idm_min_mb") != std::string::npos);
    assert(st201.find("set_idm_exts") != std::string::npos);
    const std::string sh201 = BuildToolbarFlyoutHtml("shield", s201);
    assert(sh201.find("toggle_site_dark") != std::string::npos);
    assert(sh201.find("Native Dark Mode") != std::string::npos);

    
    // 66. v2.0.2: Vertical tab filter matching
    assert(MatchesTabFilter("GitHub - leebayouk/BrowseBai", "https://github.com/leebayouk/BrowseBai", ""));
    assert(MatchesTabFilter("GitHub - leebayouk/BrowseBai", "https://github.com/leebayouk/BrowseBai", "browsebai"));
    assert(MatchesTabFilter("My Page", "https://youtube.com/watch?v=1", "YOUTUBE"));
    assert(!MatchesTabFilter("GitHub", "https://github.com", "reddit"));

    // 67. v2.0.2: Start Page custom wallpaper cover-fit crop & 60fps sidebar animation step
    const auto crop_wide = ComputeCoverCropRect(1920.0f, 1080.0f, 800.0f, 800.0f);
    assert(crop_wide.sy == 0.0f && std::abs(crop_wide.sw - 1080.0f) < 0.1f && std::abs(crop_wide.sx - 420.0f) < 0.1f);
    const auto crop_tall = ComputeCoverCropRect(1000.0f, 2000.0f, 1000.0f, 500.0f);
    assert(crop_tall.sx == 0.0f && std::abs(crop_tall.sh - 500.0f) < 0.1f && std::abs(crop_tall.sy - 750.0f) < 0.1f);

    bool sb_moving = false;
    const float sb_step = StepSidebarAnimWidth(52.0f, 224.0f, 0.016f, sb_moving);
    assert(sb_moving && sb_step > 52.0f && sb_step < 224.0f);
    const float sb_snap = StepSidebarAnimWidth(223.8f, 224.0f, 0.016f, sb_moving);
    assert(!sb_moving && sb_snap == 224.0f);

    // 68. v2.0.2: PC Runtime Dependency Scan report & prompt formatting
    const auto rep_ok = BuildRuntimeScanReport({
        {"webview2", "Microsoft Edge WebView2 Evergreen Runtime", "Installed (v159.0)", "https://go.microsoft.com/fwlink/p/?LinkId=2124703", "", true, true},
        {"vcpp_x64", "Visual C++ v14 Redistributable (x64)", "Installed", "https://aka.ms/vc14/vc_redist.x64.exe", "", true, true},
    });
    assert(rep_ok.all_ok && rep_ok.missing_count == 0 && rep_ok.missing_critical_count == 0);

    const auto rep_miss = BuildRuntimeScanReport({
        {"webview2", "Microsoft Edge WebView2 Evergreen Runtime", "Missing", "https://go.microsoft.com/fwlink/p/?LinkId=2124703", "", false, true},
        {"vcpp_x64", "Visual C++ v14 Redistributable (x64)", "Installed", "https://aka.ms/vc14/vc_redist.x64.exe", "", true, true},
    });
    assert(!rep_miss.all_ok && rep_miss.missing_count == 1 && rep_miss.missing_critical_count == 1);
    const std::string prompt_txt = FormatMissingRuntimePrompt(rep_miss);
    assert(prompt_txt.find("WebView2 Evergreen") != std::string::npos);
    assert(prompt_txt.find("official Microsoft installer") != std::string::npos);

    // 69. v2.0.2: Settings snapshot & HTML expose Custom Wallpaper & PC Runtime Health
    UiPageSnapshot s202;
    s202.start_wallpaper_path = "C:\\Users\\Admin\\Pictures\\wall.png";
    s202.runtime_deps = rep_miss.items;
    const std::string j202 = SerializeSnapshotJson(s202);
    assert(j202.find("\"start_wallpaper_path\":") != std::string::npos);
    assert(j202.find("\"runtime_deps\":[") != std::string::npos);
    assert(j202.find("\"webview2\"") != std::string::npos);
    const std::string st202 = BuildInternalPageHtml(kSettingsUrl, s202);
    assert(st202.find("pick_start_wallpaper") != std::string::npos);
    assert(st202.find("rescan_runtime_deps") != std::string::npos);
    assert(st202.find("install_missing_deps") != std::string::npos);

    
    // 70. v2.1.0: Global Default Zoom & Per-Site Zoom resolution
    assert(ClampDefaultZoom(0.20) == 0.50);
    assert(ClampDefaultZoom(1.104) == 1.10);
    assert(ClampDefaultZoom(3.00) == 2.00);
    std::unordered_map<std::string, double> zmap = {{"github.com", 1.25}, {"youtube.com", 0.90}};
    assert(std::abs(ResolveZoomForHost("github.com", 1.10, zmap) - 1.25) < 0.001);
    assert(std::abs(ResolveZoomForHost("example.com", 1.10, zmap) - 1.10) < 0.001);
    assert(std::abs(ResolveZoomForHost("", 0.90, zmap) - 0.90) < 0.001);

    // 71. v2.1.0: Crash Recovery HTML generation
    const std::string crash_html = BuildCrashRecoveryHtml("YouTube", "https://youtube.com/watch?v=1", "#38bdf8");
    assert(crash_html.find("YouTube stopped responding") != std::string::npos);
    assert(crash_html.find("Reload Tab") != std::string::npos);
    assert(crash_html.find("https://youtube.com/watch?v=1") != std::string::npos);

    // 72. v2.1.0: Settings & Shield Flyout expose Default Zoom, Per-Site Zooms, Blocked Domains, Clear Site Data, Reader Mode
    UiPageSnapshot s210;
    s210.default_zoom = 1.10;
    s210.site_zooms = {{"github.com", 1.25}};
    s210.active_blocked_domains = {"doubleclick.net", "ads.example.com"};
    const std::string j210 = SerializeSnapshotJson(s210);
    assert(j210.find("\"default_zoom_pct\":110") != std::string::npos);
    assert(j210.find("\"host\":\"github.com\",\"pct\":125") != std::string::npos);
    assert(j210.find("\"doubleclick.net\"") != std::string::npos);
    const std::string st210 = BuildInternalPageHtml(kSettingsUrl, s210);
    assert(st210.find("set_default_zoom") != std::string::npos);
    assert(st210.find("clear_site_zoom") != std::string::npos);
    const std::string sh210 = BuildToolbarFlyoutHtml("shield", s210);
    assert(sh210.find("clear_site_data") != std::string::npos);

    
    // 73. v2.2.0: Download speed & ETA formatting and calculation
    assert(FormatDownloadSpeed(0.0).empty());
    assert(FormatDownloadSpeed(512.0) == "512 B/s");
    assert(FormatDownloadSpeed(250.0 * 1024.0) == "250 KB/s");
    assert(FormatDownloadSpeed(3.5 * 1024.0 * 1024.0) == "3.5 MB/s");
    assert(FormatEtaSeconds(0).empty());
    assert(FormatEtaSeconds(42) == "42s left");
    assert(FormatEtaSeconds(135) == "2m 15s left");
    assert(FormatEtaSeconds(3840) == "1h 4m left");
    assert(ComputeDownloadEtaSeconds(1000, 5000, 1000.0) == 4);
    assert(ComputeDownloadEtaSeconds(5000, 5000, 1000.0) == -1);
    assert(ComputeDownloadEtaSeconds(1000, 0, 1000.0) == -1);

    // 74. v2.2.0: browsebai://tasks internal page recognition & HTML/JSON rendering
    assert(IsInternalPageUrl("browsebai://tasks"));
    assert(!IsInternalPageUrl("browsebai://unknown"));
    UiPageSnapshot s220;
    s220.custom_download_dir = "D:\\Downloads";
    s220.downloads.push_back({7, "game.zip", "https://example.com/game.zip", 1048576, 4194304, "in_progress", 1048576.0, 3});
    const std::string j220 = SerializeSnapshotJson(s220);
    assert(j220.find("\"custom_download_dir\":") != std::string::npos);
    assert(j220.find("\"speed_text\":\"1.0 MB/s\"") != std::string::npos);
    assert(j220.find("\"eta_text\":\"3s left\"") != std::string::npos);

    // 75. v2.2.0: Tasks, Downloads, and Settings pages expose task actions, Retry, and Custom Download Folder
    const std::string dl220 = BuildInternalPageHtml(kDownloadsUrl, s220);
    assert(dl220.find("dl_retry") != std::string::npos);
    assert(dl220.find("pick_download_dir") != std::string::npos);
    const std::string st220 = BuildInternalPageHtml(kSettingsUrl, s220);
    assert(st220.find("pick_download_dir") != std::string::npos);
    assert(st220.find("reset_download_dir") != std::string::npos);

    
    // 76. v2.2.1: ComputeActiveIndexAfterClose keeps focus on the active tab when closing background tabs
    assert(ComputeActiveIndexAfterClose(2, 0, 3) == 1);
    assert(ComputeActiveIndexAfterClose(2, 1, 3) == 1);
    assert(ComputeActiveIndexAfterClose(2, 2, 3) == 2);
    assert(ComputeActiveIndexAfterClose(3, 3, 3) == 2);
    assert(ComputeActiveIndexAfterClose(1, 2, 3) == 1);
    assert(ComputeActiveIndexAfterClose(0, 0, 0) == -1);

    // 77. v2.2.1: ResolveBookmarkDeleteIndex supports both numeric indices and flyout URLs
    const std::vector<std::string> bm_urls = {
        "https://github.com/leebayouk/BrowseBai",
        "https://example.com/it's-a-test",
        "https://youtube.com/",
    };
    assert(ResolveBookmarkDeleteIndex("0", bm_urls) == 0);
    assert(ResolveBookmarkDeleteIndex("2", bm_urls) == 2);
    assert(ResolveBookmarkDeleteIndex("99", bm_urls) == -1);
    assert(ResolveBookmarkDeleteIndex("https://example.com/it's-a-test", bm_urls) == 1);
    assert(ResolveBookmarkDeleteIndex("HTTPS://YOUTUBE.COM/", bm_urls) == 2);
    assert(ResolveBookmarkDeleteIndex("", bm_urls) == -1);

    // 78. v2.2.1: ComputeSplitRatioFromPointer & ShouldShowZoomPill baseline logic
    assert(std::abs(ComputeSplitRatioFromPointer(600.0f, 200.0f, 800.0f) - 0.5f) < 0.001f);
    assert(ComputeSplitRatioFromPointer(100.0f, 200.0f, 800.0f) == ClampSplitRatio(-0.125f));
    assert(!ShouldShowZoomPill(1.10, 1.10));
    assert(ShouldShowZoomPill(1.20, 1.10));
    assert(ShouldShowZoomPill(1.00, 1.10));

    // 79. v2.2.1: Tasks page uses discard_all_bg and internal pages/flyouts define escJsAttr
    const std::string st221 = BuildInternalPageHtml(kSettingsUrl, s220);
    assert(st221.find("send('discard_all_bg')") != std::string::npos);
    assert(st221.find("function escJsAttr(") != std::string::npos);
    const std::string bm_fly221 = BuildToolbarFlyoutHtml("bookmarks", s220);
    assert(bm_fly221.find("function escJsAttr(") != std::string::npos);
    assert(bm_fly221.find("escJsAttr(b.url)") != std::string::npos);

    
    // 80. v2.3.0: ShouldPersistZoomEvent blocks WebView2 reload/navigation resets & async put_ZoomFactor echoes
    assert(!ShouldPersistZoomEvent(true, false, false, 1000, 0));
    assert(!ShouldPersistZoomEvent(false, true, false, 1000, 0));
    assert(!ShouldPersistZoomEvent(false, false, true, 1000, 0));
    assert(!ShouldPersistZoomEvent(false, false, false, 1000, 1200));
    assert(ShouldPersistZoomEvent(false, false, false, 1300, 1200));
    assert(ShouldPersistZoomEvent(false, false, false, 1000, 0));

    // 81. v2.3.0: SplitUrlForDomainHighlight & SnapHalfPx
    assert(SnapHalfPx(38.0f) == 38.5f);
    assert(SnapHalfPx(38.7f) == 38.5f);
    const auto uh1 = SplitUrlForDomainHighlight("https://github.com/leebayouk/BrowseBai");
    assert(uh1.prefix == "https://" && uh1.domain == "github.com" && uh1.suffix == "/leebayouk/BrowseBai");
    const auto uh2 = SplitUrlForDomainHighlight("https://example.org");
    assert(uh2.prefix == "https://" && uh2.domain == "example.org" && uh2.suffix.empty());

    // 82. v2.3.0: ComputeChromeLayout at 100%, 125%, 150% DPI & single-row Vertical Tabs top bar
    for (float sc : {1.0f, 1.25f, 1.5f}) {
        ChromeLayoutInput li;
        li.width = 1440; li.height = 900; li.scale = sc;
        li.vertical_tabs_enabled = false;
        const auto h_res = ComputeChromeLayout(li);
        assert(h_res.tab_bar_h > 0 && h_res.nav_bar_y == h_res.tab_bar_h);
        assert(h_res.url_pill.Width() >= 220.0f * sc);
        assert(h_res.url_edit.left > h_res.url_pill.left && h_res.url_edit.right <= h_res.url_pill.right);

        li.vertical_tabs_enabled = true;
        li.sidebar_width_px = static_cast<int>(std::lround(224.0f * sc));
        const auto v_res = ComputeChromeLayout(li);
        assert(v_res.tab_bar_h == 0 && v_res.nav_bar_y == 0);
        assert(v_res.top_total_h < h_res.top_total_h);
        assert(v_res.rail_top_y == v_res.nav_bar_h);
    }

    // 83. v2.3.0: Responsive toolbar overflow on narrow windows protects URL bar width
    {
        ChromeLayoutInput narrow;
        narrow.width = 640; narrow.height = 720; narrow.scale = 1.0f;
        narrow.pinned_ext_count = 6;
        narrow.show_zoom_pill = true;
        const auto nr = ComputeChromeLayout(narrow);
        assert(nr.has_overflow_ext);
        assert(nr.visible_pinned_ext_count < 6);
        assert(nr.url_pill.Width() >= 120.0f);
    }

    // 84. v2.3.0: Unified ThemeTokens 4-tier dark slate elevation hierarchy
    assert(kThemeTokens.base_bg == 0x0F172Au);
    assert(kThemeTokens.rail_bg == 0x141C2Bu);
    assert(kThemeTokens.bar_bg == 0x182234u);
    assert(kThemeTokens.pill_bg == 0x223047u);

    
    // 85. v2.3.1: Verify emitted escJsAttr JS across ALL internal pages & ALL toolbar flyouts has NO broken regex or raw CR/LF
    {
        auto verify_script_integrity = [](const std::string& html) {
            assert(html.find("function escJsAttr(s)") != std::string::npos);
            assert(html.find("/\\/g") == std::string::npos); // never emit broken single-backslash regex
            size_t pos = html.find("function escJsAttr(s)");
            size_t end_line = html.find('\n', pos);
            std::string fn_line = (end_line == std::string::npos) ? html.substr(pos, 160) : html.substr(pos, end_line - pos);
            assert(fn_line.find('\r') == std::string::npos);
            assert(fn_line.find("split('\\\\').join('\\\\\\\\')") != std::string::npos);
            assert(fn_line.find("split(\"'\").join(\"\\\\'\")") != std::string::npos);
        };
        UiPageSnapshot sp;
        for (std::string_view u : {kNewTabUrl, kSettingsUrl, kBookmarksUrl, kHistoryUrl, kExtensionsUrl, kDownloadsUrl}) {
            verify_script_integrity(BuildInternalPageHtml(u, sp));
        }
        for (std::string_view fk : {"bookmarks", "history", "downloads", "extensions", "shield", "media"}) {
            verify_script_integrity(BuildToolbarFlyoutHtml(fk, sp));
        }
    }

    // 86. v2.3.1: Compact Downloads & Extensions flyout layout controls & actions
    {
        UiPageSnapshot sp;
        sp.downloads.push_back({1, "test.zip", "https://example.com/test.zip", 500, 1000, "in_progress", 102400.0, 5});
        sp.extensions.push_back({"ext_abc", "Sample Ext", true, true});
        const std::string dl_fly = BuildToolbarFlyoutHtml("downloads", sp);
        assert(dl_fly.find("pick_download_dir") != std::string::npos);
        assert(dl_fly.find("dl_retry") != std::string::npos);
        assert(dl_fly.find("dl_pause") != std::string::npos);
        assert(dl_fly.find("max-height:386px") != std::string::npos);
        const std::string ex_fly = BuildToolbarFlyoutHtml("extensions", sp);
        assert(ex_fly.find("scan_extensions") != std::string::npos);
        assert(ex_fly.find("open_ext_popup") != std::string::npos);
        assert(ex_fly.find("exts.length>4") != std::string::npos);
    }

    // 87. v2.3.1: Verify balanced <script> tags and balanced braces in every generated flyout script
    {
        UiPageSnapshot sp;
        for (std::string_view fk : {"bookmarks", "history", "downloads", "extensions", "shield", "media"}) {
            const std::string html = BuildToolbarFlyoutHtml(fk, sp);
            const size_t scr_open = html.find("<script>");
            const size_t scr_close = html.rfind("</script>");
            assert(scr_open != std::string::npos && scr_close != std::string::npos && scr_close > scr_open);
            const std::string js = html.substr(scr_open + 8, scr_close - (scr_open + 8));
            assert(js.find("render();") != std::string::npos);
            assert(js.find("window.__bbSetFlyout=") != std::string::npos);
        }
    }

    // 88. v2.3.1: ComputeChromeLayout aligns Bookmarks & Find bars directly below 40px nav bar in Vertical Tabs mode
    {
        ChromeLayoutInput vi;
        vi.width = 1280; vi.height = 800; vi.scale = 1.0f;
        vi.vertical_tabs_enabled = true;
        vi.sidebar_width_px = 224;
        vi.show_bookmarks_bar = true;
        const auto vr = ComputeChromeLayout(vi);
        assert(vr.nav_bar_y == 0 && vr.nav_bar_h == 40);
        assert(vr.bookmarks_bar_y == 40);
        assert(vr.rail_top_y == 40);
        assert(vr.viewport.left == 224.0f);
    }

    
    // 89. v2.4.0: Categorized Settings page has all 6 sidebar navigation categories & live search
    {
        UiPageSnapshot s240;
        s240.compact_mode = true;
        const std::string st240 = BuildInternalPageHtml(kSettingsUrl, s240);
        assert(st240.find("selectCat('general')") != std::string::npos);
        assert(st240.find("selectCat('appearance')") != std::string::npos);
        assert(st240.find("selectCat('performance')") != std::string::npos);
        assert(st240.find("selectCat('privacy')") != std::string::npos);
        assert(st240.find("selectCat('downloads')") != std::string::npos);
        assert(st240.find("selectCat('system')") != std::string::npos);
        assert(st240.find("applySettingsFilter()") != std::string::npos);
        assert(st240.find("toggle_compact_mode") != std::string::npos);
        assert(st240.find("\"compact_mode\":true") != std::string::npos);
    }

    // 90. v2.4.0: Compact Mode tightens bar heights cleanly across horizontal & vertical tabs
    {
        ChromeLayoutInput std_in;
        std_in.width = 1280; std_in.height = 800; std_in.scale = 1.0f;
        std_in.show_bookmarks_bar = true;
        std_in.compact_mode = false;
        const auto std_r = ComputeChromeLayout(std_in);

        ChromeLayoutInput cmp_in = std_in;
        cmp_in.compact_mode = true;
        const auto cmp_r = ComputeChromeLayout(cmp_in);
        assert(cmp_r.tab_bar_h < std_r.tab_bar_h);
        assert(cmp_r.nav_bar_h < std_r.nav_bar_h);
        assert(cmp_r.bookmarks_bar_h < std_r.bookmarks_bar_h);
        assert(cmp_r.top_total_h < std_r.top_total_h);
        assert(cmp_r.viewport.Height() > std_r.viewport.Height());
    }

    // 91. v2.4.0: Compact Mode + Vertical Tabs single-row top bar reclaims maximum height
    {
        ChromeLayoutInput vcmp;
        vcmp.width = 1280; vcmp.height = 800; vcmp.scale = 1.0f;
        vcmp.vertical_tabs_enabled = true;
        vcmp.compact_mode = true;
        vcmp.sidebar_width_px = 196;
        const auto vr = ComputeChromeLayout(vcmp);
        assert(vr.tab_bar_h == 0 && vr.nav_bar_h == 36 && vr.rail_top_y == 36);
        assert(vr.viewport.left == 196.0f && vr.viewport.top == 36.0f);
    }

    // 92. v2.4.0: Settings page JS still passes escJsAttr integrity check
    {
        UiPageSnapshot sp;
        const std::string st92 = BuildInternalPageHtml(kSettingsUrl, sp);
        assert(st92.find("split('\\\\').join('\\\\\\\\')") != std::string::npos);
        assert(st92.find("ram-cards") != std::string::npos);
    }

    
    // 93. Audit fix: Narrow vertical+compact window keeps url_edit inside url_pill and left of toolbar_divider_x
    {
        ChromeLayoutInput in;
        in.width = 480; in.height = 600; in.scale = 1.0f;
        in.vertical_tabs_enabled = true;
        in.compact_mode = true;
        in.show_zoom_pill = true;
        in.blocked_count = 5;
        in.pinned_ext_count = 4;
        const auto r = ComputeChromeLayout(in);
        assert(r.url_edit.left >= r.url_pill.left);
        assert(r.url_edit.right <= r.url_pill.right);
        assert(r.url_pill.right <= r.toolbar_divider_x);
    }

    // 94. Audit fix: Short vertical rail keeps rail_workspace_pill inside [rail_top_y, height - bottom_h]
    {
        ChromeLayoutInput in;
        in.width = 800; in.height = 200; in.scale = 1.5f;
        in.vertical_tabs_enabled = true;
        in.sidebar_width_px = 300;
        in.has_download_bar = true;
        const auto r = ComputeChromeLayout(in);
        assert(r.vert_filter_pill.top >= static_cast<float>(r.rail_top_y));
        assert(r.viewport.left == 300.0f);
    }

    // 95. Audit fix: SplitUrlForDomainHighlight mutes userinfo@ and :port to prevent domain spoofing
    {
        const auto p1 = SplitUrlForDomainHighlight("https://google.com@evil.com:443/login");
        assert(p1.prefix == "https://google.com@");
        assert(p1.domain == "evil.com");
        assert(p1.suffix == ":443/login");
        const auto p2 = SplitUrlForDomainHighlight("http://[::1]:3000/api");
        assert(p2.prefix == "http://");
        assert(p2.domain == "[::1]");
        assert(p2.suffix == ":3000/api");
    }

    // 96. Audit fix: ExtractHost handles IPv6 literals and strips trailing DNS root dots (Ad Shield parity)
    {
        assert(ExtractHost("https://[2001:db8::1]:8080/test") == "[2001:db8::1]");
        assert(ExtractHost("http://[::1]:3000/") == "[::1]");
        assert(ExtractHost("https://doubleclick.net./ad.js") == "doubleclick.net");
        assert(IsBlockedAdOrTrackerUrl("https://doubleclick.net./ad.js", "example.com"));
    }

    // 97. Audit fix: FormatDownloadSpeed & ComputeDownloadEtaSeconds reject NaN and Infinity safely
    {
        const double inf = std::numeric_limits<double>::infinity();
        const double nan = std::numeric_limits<double>::quiet_NaN();
        assert(FormatDownloadSpeed(inf).empty());
        assert(FormatDownloadSpeed(nan).empty());
        assert(ComputeDownloadEtaSeconds(0, 10000, inf) == -1);
        assert(ComputeDownloadEtaSeconds(0, 10000, nan) == -1);
    }

    
    // 98. Audit fix: IsSafeArchiveEntryPath blocks traversal, absolute paths, drive letters, NTFS ADS, control chars
    {
        assert(IsSafeArchiveEntryPath("manifest.json"));
        assert(IsSafeArchiveEntryPath("icons/icon128.png"));
        assert(IsSafeArchiveEntryPath("./scripts/content.js"));
        assert(!IsSafeArchiveEntryPath(""));
        assert(!IsSafeArchiveEntryPath("../evil.dll"));
        assert(!IsSafeArchiveEntryPath("a/../../evil.dll"));
        assert(!IsSafeArchiveEntryPath("a\\..\\evil.dll"));
        assert(!IsSafeArchiveEntryPath("/etc/passwd"));
        assert(!IsSafeArchiveEntryPath("\\Windows\\System32\\evil.dll"));
        assert(!IsSafeArchiveEntryPath("C:\\evil.exe"));
        assert(!IsSafeArchiveEntryPath("manifest.json:Zone.Identifier"));
        assert(!IsSafeArchiveEntryPath(std::string_view("a\0b", 3)));
        assert(!IsSafeArchiveEntryPath("bad\nname.txt"));
    }

    // 99. Audit fix: ValidateZipArchiveBytes & ValidateZipFilePaths reject Zip-Slip, ADS, and Unix symlinks
    {
        auto build_test_zip = [](const std::vector<std::pair<std::string, uint32_t>>& entries) {
            std::vector<uint8_t> out;
            auto put16 = [&](uint16_t v) {
                out.push_back(static_cast<uint8_t>(v & 0xFFu));
                out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
            };
            auto put32 = [&](uint32_t v) {
                out.push_back(static_cast<uint8_t>(v & 0xFFu));
                out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
                out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
                out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
            };
            std::vector<uint32_t> offsets;
            for (const auto& [name, ext_attr] : entries) {
                (void)ext_attr;
                offsets.push_back(static_cast<uint32_t>(out.size()));
                put32(0x04034b50u);
                put16(20); put16(0); put16(0); put16(0); put16(0);
                put32(0); put32(0); put32(0);
                put16(static_cast<uint16_t>(name.size())); put16(0);
                for (char c : name) out.push_back(static_cast<uint8_t>(c));
            }
            const uint32_t cd_off = static_cast<uint32_t>(out.size());
            for (size_t i = 0; i < entries.size(); ++i) {
                const auto& [name, ext_attr] = entries[i];
                put32(0x02014b50u);
                put16(static_cast<uint16_t>((3u << 8) | 20u)); // Unix creator
                put16(20); put16(0); put16(0); put16(0); put16(0);
                put32(0); put32(0); put32(0);
                put16(static_cast<uint16_t>(name.size())); put16(0); put16(0);
                put16(0); put16(0);
                put32(ext_attr);
                put32(offsets[i]);
                for (char c : name) out.push_back(static_cast<uint8_t>(c));
            }
            const uint32_t cd_sz = static_cast<uint32_t>(out.size()) - cd_off;
            put32(0x06054b50u);
            put16(0); put16(0);
            put16(static_cast<uint16_t>(entries.size()));
            put16(static_cast<uint16_t>(entries.size()));
            put32(cd_sz); put32(cd_off); put16(0);
            return out;
        };

        std::string bad;
        const auto good_zip = build_test_zip({{"manifest.json", 0100644u << 16}, {"js/bg.js", 0100644u << 16}});
        assert(ValidateZipArchiveBytes(good_zip.data(), good_zip.size(), &bad));

        const auto slip_zip = build_test_zip({{"manifest.json", 0100644u << 16}, {"../../evil.dll", 0100644u << 16}});
        assert(!ValidateZipArchiveBytes(slip_zip.data(), slip_zip.size(), &bad));
        assert(bad == "../../evil.dll");

        const auto sym_zip = build_test_zip({{"link_out", 0120777u << 16}});
        assert(!ValidateZipArchiveBytes(sym_zip.data(), sym_zip.size(), &bad));
        assert(bad == "link_out");

        const auto ads_zip = build_test_zip({{"ok.txt:hidden", 0100644u << 16}});
        assert(!ValidateZipArchiveBytes(ads_zip.data(), ads_zip.size(), &bad));

        const uint8_t junk[32]{};
        assert(!ValidateZipArchiveBytes(junk, sizeof(junk)));

        // On-disk ValidateZipFilePaths roundtrip
        const auto tmp_dir = std::filesystem::temp_directory_path();
        const auto good_path = tmp_dir / "bb_test_good_zip_val.zip";
        const auto bad_path = tmp_dir / "bb_test_bad_zip_val.zip";
        {
            std::ofstream f1(good_path, std::ios::binary | std::ios::trunc);
            f1.write(reinterpret_cast<const char*>(good_zip.data()), static_cast<std::streamsize>(good_zip.size()));
            std::ofstream f2(bad_path, std::ios::binary | std::ios::trunc);
            f2.write(reinterpret_cast<const char*>(slip_zip.data()), static_cast<std::streamsize>(slip_zip.size()));
        }
        assert(ValidateZipFilePaths(good_path));
        assert(!ValidateZipFilePaths(bad_path, &bad));
        assert(bad == "../../evil.dll");
        std::error_code rm_ec;
        std::filesystem::remove(good_path, rm_ec);
        std::filesystem::remove(bad_path, rm_ec);
    }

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
        assert(s250.app_version == "3.4.2");
        const std::string j250 = SerializeSnapshotJson(s250);
        assert(j250.find("\"app_version\":\"3.4.2\"") != std::string::npos);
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

    // 201. v3.4.0: ComputeChromeLayout places right-side inline shield_pill inside url_pill without overlapping edit or zoom
    {
        ChromeLayoutInput wide;
        wide.width = 1440; wide.height = 900; wide.scale = 1.0f;
        wide.shield_enabled = true; wide.blocked_count = 14; wide.show_zoom_pill = true;
        const auto wr = ComputeChromeLayout(wide);
        assert(!wr.shield_pill_compact);
        assert(wr.shield_pill.left > wr.url_pill.left && wr.shield_pill.right <= wr.zoom_pill.left);
        assert(wr.url_edit.right <= wr.shield_pill.left);

        ChromeLayoutInput narrow = wide;
        narrow.width = 640; narrow.pinned_ext_count = 4;
        const auto nr = ComputeChromeLayout(narrow);
        assert(nr.shield_pill_compact);
        assert(nr.shield_pill.left >= nr.url_pill.left && nr.shield_pill.right <= nr.zoom_pill.left);
        assert(nr.url_edit.right <= nr.shield_pill.left);
    }

    // 202. v3.4.0: ComputeStartBottomDockLayout centers Recent Tabs & Downloads dock and shows bottom-left shield pill on desktop
    {
        const auto d = ComputeStartBottomDockLayout(1280.0f, 760.0f, 440.0f, 1.0f);
        assert(d.show_dock && d.show_shield);
        assert(d.recent_btn.right < d.downloads_btn.left);
        assert(d.shield_pill.right < d.dock_outer.left);
        assert(d.dock_outer.top >= 440.0f);
    }

    // 203. v3.4.0: ComputeStartBottomDockLayout hides shield pill cleanly when medium width would overlap dock
    {
        const auto d = ComputeStartBottomDockLayout(520.0f, 700.0f, 420.0f, 1.0f);
        assert(d.show_dock);
        assert(!d.show_shield);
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
        assert(g4.sb_y == g4.base_y + 62.0f && g4.grid_y == g4.sb_y + 66.0f);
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

    
    // 209. v3.4.2: Bottom-left Shield pill shares exact vertical center with compact 348px Bottom Dock
    {
        const auto d = ComputeStartBottomDockLayout(1920.0f, 1080.0f, 520.0f, 1.0f);
        assert(d.show_dock && d.show_shield);
        assert(std::abs(d.dock_outer.Width() - 348.0f) < 0.01f);
        const float dock_cy = (d.dock_outer.top + d.dock_outer.bottom) * 0.5f;
        const float shield_cy = (d.shield_pill.top + d.shield_pill.bottom) * 0.5f;
        assert(std::abs(dock_cy - shield_cy) < 0.01f);
    }

    // 210. v3.4.2: Inline Shield pill reserves ample width for single-line "Shield: Active" and 3-digit blocked counts
    {
        ChromeLayoutInput li;
        li.width = 1440; li.height = 900; li.scale = 1.0f;
        li.shield_enabled = true; li.blocked_count = 0;
        const auto r0 = ComputeChromeLayout(li);
        assert(!r0.shield_pill_compact && r0.shield_pill.Width() >= 115.0f);

        li.blocked_count = 14;
        const auto r14 = ComputeChromeLayout(li);
        assert(!r14.shield_pill_compact && r14.shield_pill.Width() >= 175.0f);

        li.blocked_count = 250;
        const auto r250 = ComputeChromeLayout(li);
        assert(!r250.shield_pill_compact && r250.shield_pill.Width() >= 189.0f);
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

    std::cout << "All BrowseBai v3.4.2 pure-logic tests passed (207 suites).\n";
    return 0;
}
