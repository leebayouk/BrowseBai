#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace browsebai {

inline bool ShouldEvictCacheEntry(size_t current_size, size_t max_entries, bool key_exists) noexcept {
    return !key_exists && max_entries > 0 && current_size >= max_entries;
}

template <typename T, typename DispatchFn>
bool TransferOwnedPayload(std::unique_ptr<T> payload, bool alive, DispatchFn&& dispatch) {
    if (!payload || !alive) return false;
    T* raw = payload.release();
    if (!dispatch(raw)) {
        delete raw;
        return false;
    }
    return true;
}

#ifdef _WIN32
template <typename T>
bool PostOwnedMessage(HWND hwnd, UINT msg, std::unique_ptr<T> payload,
                      const std::shared_ptr<std::atomic<bool>>& alive = nullptr,
                      WPARAM wp = 0) {
    const bool is_alive = hwnd != nullptr && (!alive || alive->load(std::memory_order_acquire));
    return TransferOwnedPayload(std::move(payload), is_alive, [hwnd, msg, wp](T* raw) {
        return PostMessageW(hwnd, msg, wp, reinterpret_cast<LPARAM>(raw)) != FALSE;
    });
}
#endif

} // namespace browsebai
