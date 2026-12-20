#include "test_suites.hpp"
#include "chrome_layout.hpp"
#include "core_logic.hpp"
#include "win_msg_util.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace browsebai;

void RunV350HygieneSuites() {
    // 212. v3.5.0: TransferOwnedPayload transfers ownership on success and cleans up on failure/dead target (zero leaks)
    {
        struct Tracked {
            int* destroyed_counter;
            int value;
            Tracked(int* c, int v) : destroyed_counter(c), value(v) {}
            ~Tracked() { ++(*destroyed_counter); }
        };
        int destroyed = 0;

        bool called = false;
        assert(!TransferOwnedPayload(std::make_unique<Tracked>(&destroyed, 1), false, [&](Tracked*) {
            called = true;
            return true;
        }));
        assert(!called && destroyed == 1);

        assert(!TransferOwnedPayload(std::make_unique<Tracked>(&destroyed, 2), true, [&](Tracked*) {
            return false;
        }));
        assert(destroyed == 2);

        Tracked* received = nullptr;
        assert(TransferOwnedPayload(std::make_unique<Tracked>(&destroyed, 42), true, [&](Tracked* raw) {
            received = raw;
            return true;
        }));
        assert(received != nullptr && received->value == 42 && destroyed == 2);
        delete received;
        assert(destroyed == 3);

        assert(!TransferOwnedPayload(std::unique_ptr<Tracked>{}, true, [&](Tracked*) { return true; }));
    }

    // 213. v3.5.0: ShouldEvictCacheEntry enforces bounded Direct2D icon caches without evicting existing keys
    {
        assert(!ShouldEvictCacheEntry(0, 64, false));
        assert(!ShouldEvictCacheEntry(63, 64, false));
        assert(ShouldEvictCacheEntry(64, 64, false));
        assert(!ShouldEvictCacheEntry(64, 64, true));
        assert(ShouldEvictCacheEntry(128, 128, false));
        assert(!ShouldEvictCacheEntry(128, 0, false));
    }

    // 214. v3.5.0: Minimal icon-only Shield maximizes URL edit width across wide & narrow DPI scales
    {
        for (float sc : {1.0f, 1.25f, 1.5f}) {
            ChromeLayoutInput li;
            li.width = 1280; li.height = 800; li.scale = sc;
            li.shield_enabled = true; li.blocked_count = 999;
            const auto r = ComputeChromeLayout(li);
            assert(r.shield_pill_compact);
            assert(std::abs(r.shield_pill.Width() - 24.0f * sc) < 0.01f);
            assert(r.url_edit.right <= r.shield_pill.left);
            assert(r.url_edit.Width() > 500.0f);
        }
    }

    // 215. v3.5.0: core_extensions ZIP validation rejects traversal and accepts safe nested paths
    {
        assert(IsSafeArchiveEntryPath("BrowseBai.exe"));
        assert(IsSafeArchiveEntryPath("assets/icon.png"));
        assert(!IsSafeArchiveEntryPath("../escape.exe"));
        assert(!IsSafeArchiveEntryPath("C:/Windows/System32/cmd.exe"));
        assert(!IsSafeArchiveEntryPath("\\\\server\\share\\file.dll"));
    }

    // 216. v3.5.0: core_extensions Base64 & extension ID derivation stay deterministic
    {
        const uint8_t key[8] = {0x30, 0x06, 0x02, 0x01, 0x01, 0x02, 0x01, 0x02};
        const std::string id1 = ComputeExtensionIdFromPublicKey(key, sizeof(key));
        const std::string id2 = ComputeExtensionIdFromPublicKey(key, sizeof(key));
        assert(id1.size() == 32 && id1 == id2 && IsValidExtensionId(id1));
        assert(!Base64EncodeBytes(key, sizeof(key)).empty());
    }

    // 217. v3.5.0: Hover tooltip label for icon-only Shield still reports exact blocked counts
    {
        assert(FormatShieldPillLabel(true, 0, false) == "Shield: Active");
        assert(FormatShieldPillLabel(true, 1, false) == "Shield: Active (1 blocked)");
        assert(FormatShieldPillLabel(false, 5, false) == "Shield: Paused");
    }
}
