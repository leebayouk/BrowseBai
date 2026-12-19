#pragma once

#include <windows.h>
#include <cstdint>

#include "core_logic.hpp"

namespace browsebai {

class PopupFadeAnimator {
public:
    static constexpr UINT_PTR kFadeTimerId = 99;

    void Begin(HWND hwnd, uint64_t duration_ms = 90) {
        if (!hwnd) return;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_LAYERED) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
        m_durationMs = (duration_ms == 0) ? 90 : duration_ms;
        m_startMs = GetTickCount64();
        m_active = true;
        SetLayeredWindowAttributes(hwnd, 0, ComputePopupFadeAlpha(0, m_durationMs), LWA_ALPHA);
        SetTimer(hwnd, kFadeTimerId, 16, nullptr);
    }

    bool HandleTimer(HWND hwnd, WPARAM wp) {
        if (wp != kFadeTimerId) return false;
        if (!hwnd || !m_active) {
            if (hwnd) KillTimer(hwnd, kFadeTimerId);
            m_active = false;
            return true;
        }
        const uint64_t now = GetTickCount64();
        const uint64_t elapsed = (now >= m_startMs) ? (now - m_startMs) : m_durationMs;
        const uint8_t alpha = ComputePopupFadeAlpha(elapsed, m_durationMs);
        SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
        if (alpha >= 255) {
            KillTimer(hwnd, kFadeTimerId);
            m_active = false;
        }
        return true;
    }

    void Stop(HWND hwnd) {
        if (m_active && hwnd) {
            KillTimer(hwnd, kFadeTimerId);
        }
        m_active = false;
    }

private:
    uint64_t m_startMs = 0;
    uint64_t m_durationMs = 90;
    bool m_active = false;
};

} // namespace browsebai
