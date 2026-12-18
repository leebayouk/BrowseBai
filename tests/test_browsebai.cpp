#include <cassert>
#include <iostream>
#include <string>

#include "core_logic.hpp"

using namespace browsebai;

int main() {
    assert(NormalizeAddressInput("youtube.com") == "https://youtube.com");
    assert(NormalizeAddressInput("https://github.com/leebayouk") == "https://github.com/leebayouk");
    assert(NormalizeAddressInput("localhost:8080") == "http://localhost:8080");
    assert(NormalizeAddressInput("fast browser windows") == "https://duckduckgo.com/?q=fast+browser+windows");
    assert(NormalizeAddressInput("   ") == "https://duckduckgo.com/");

    assert(ExtractHost("https://www.YouTube.com/watch?v=123") == "youtube.com");
    assert(ExtractHost("http://sub.example.org:8080/path?x=1") == "sub.example.org");

    assert(IsNewerVersion("1.0.0", "v1.0.1"));
    assert(IsNewerVersion("v1.0.0", "v1.2.0"));
    assert(!IsNewerVersion("1.2.0", "v1.2.0"));
    assert(!IsNewerVersion("1.2.0", "v1.1.9"));
    assert(!ParseSemVer("not-a-version").has_value());

    const std::string sums =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  BrowseBai-v1.0.1-win64.zip\n"
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210 *other.zip\n";
    auto h = ParseSha256SumsForFile(sums, "BrowseBai-v1.0.1-win64.zip");
    assert(h.has_value());
    assert(*h == "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    assert(!ParseSha256SumsForFile(sums, "missing.zip").has_value());

    TabSuspendState bg_idle{false, false, false, false, 1000};
    assert(ShouldSuspendTab(bg_idle, 601000, 600000));
    assert(!ShouldSuspendTab(bg_idle, 500000, 600000));
    TabSuspendState active_tab{true, false, false, false, 1000};
    assert(!ShouldSuspendTab(active_tab, 9999999, 600000));

    std::cout << "All BrowseBai pure-logic tests passed.\n";
    return 0;
}
