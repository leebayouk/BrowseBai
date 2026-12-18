#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

#include "core_logic.hpp"

using namespace browsebai;

int main() {
    // 1. Address normalization & search engines
    assert(NormalizeAddressInput("youtube.com") == "https://youtube.com");
    assert(NormalizeAddressInput("https://github.com/leebayouk") == "https://github.com/leebayouk");
    assert(NormalizeAddressInput("localhost:8080") == "http://localhost:8080");
    assert(NormalizeAddressInput("192.168.1.1/admin") == "http://192.168.1.1/admin");
    assert(NormalizeAddressInput("fast browser windows") == "https://duckduckgo.com/?q=fast+browser+windows");
    assert(NormalizeAddressInput("browsebai", GetSearchEngineTemplate("google")) == "https://www.google.com/search?q=browsebai");
    assert(NormalizeAddressInput("browsebai", GetSearchEngineTemplate("brave")) == "https://search.brave.com/search?q=browsebai");
    assert(NormalizeAddressInput("browsebai", GetSearchEngineTemplate("bing")) == "https://www.bing.com/search?q=browsebai");
    assert(NormalizeAddressInput("browsebai", GetSearchEngineTemplate("startpage")) == "https://www.startpage.com/sp/search?query=browsebai");
    assert(NormalizeAddressInput("   ") == "browsebai://newtab");
    assert(NormalizeAddressInput("browsebai://newtab") == "browsebai://newtab");
    assert(NormalizeAddressInput("about:blank") == "about:blank");

    // 2. Host extraction
    assert(ExtractHost("https://www.YouTube.com/watch?v=123") == "youtube.com");
    assert(ExtractHost("http://sub.example.org:8080/path?x=1") == "sub.example.org");
    assert(ExtractHost("https://user@www.github.com/leebayouk") == "github.com");

    // 3. SemVer comparison
    assert(IsNewerVersion("1.0.2", "v1.1.0"));
    assert(IsNewerVersion("v1.0.0", "v1.2.0"));
    assert(IsNewerVersion("1.0.1", "v2.0.0-beta.1"));
    assert(!IsNewerVersion("1.2.0", "v1.2.0"));
    assert(!IsNewerVersion("1.2.0", "v1.1.9"));
    assert(!ParseSemVer("not-a-version").has_value());

    // 4. SHA256SUMS parsing
    const std::string sums =
        "# comment line\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  BrowseBai-v1.1.0-win64.zip\n"
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210 *dist/other.zip\n";
    auto h1 = ParseSha256SumsForFile(sums, "BrowseBai-v1.1.0-win64.zip");
    assert(h1.has_value() && *h1 == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    auto h2 = ParseSha256SumsForFile(sums, "other.zip");
    assert(h2.has_value() && *h2 == "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210");
    assert(!ParseSha256SumsForFile(sums, "missing.zip").has_value());

    // 5. Idle tab suspension logic (including 0 = Off and audible guard)
    TabSuspendState bg_idle{false, false, false, false, 1000};
    assert(ShouldSuspendTab(bg_idle, 601000, 600000));
    assert(!ShouldSuspendTab(bg_idle, 500000, 600000));
    assert(!ShouldSuspendTab(bg_idle, 9999999, 0));
    TabSuspendState active_tab{true, false, false, false, 1000};
    assert(!ShouldSuspendTab(active_tab, 9999999, 600000));
    TabSuspendState audible_tab{false, false, true, false, 1000};
    assert(!ShouldSuspendTab(audible_tab, 9999999, 600000));

    // 6. Data URI decoding
    auto js_uri = DecodeDataUri("data:application/javascript;base64,dmFyIHg9MTs=");
    assert(js_uri.has_value() && js_uri->mime_type == "application/javascript");
    assert(std::string(js_uri->bytes.begin(), js_uri->bytes.end()) == "var x=1;");
    auto txt_uri = DecodeDataUri("data:text/plain,hello%20world");
    assert(txt_uri.has_value() && std::string(txt_uri->bytes.begin(), txt_uri->bytes.end()) == "hello world");
    assert(!DecodeDataUri("https://example.com").has_value());

    // 7. Byte formatting
    assert(FormatBytes(0) == "0 B");
    assert(FormatBytes(512) == "512 B");
    assert(FormatBytes(1024) == "1.0 KB");
    assert(FormatBytes(1048576) == "1.0 MB");

    // 8. Zoom clamping & restorable URL check
    assert(std::abs(ClampZoomFactor(0.1) - 0.25) < 1e-6);
    assert(std::abs(ClampZoomFactor(5.0) - 3.0) < 1e-6);
    assert(std::abs(ClampZoomFactor(std::numeric_limits<double>::quiet_NaN()) - 1.0) < 1e-6);
    assert(IsRestorableTabUrl("https://youtube.com/watch?v=1"));
    assert(!IsRestorableTabUrl("browsebai://newtab"));
    assert(!IsRestorableTabUrl("about:blank"));

    // 9. Start page HTML generation
    StartPageStats stats{"brave", 1234, 85000, 3};
    std::string html = BuildStartPageHtml(stats);
    assert(html.find("Brave Search") != std::string::npos);
    assert(html.find("1234") != std::string::npos);
    assert(html.find("85000") != std::string::npos);
    assert(html.find("https://search.brave.com/search?q=") != std::string::npos);

    std::cout << "All BrowseBai pure-logic tests passed (9 suites).\n";
    return 0;
}
