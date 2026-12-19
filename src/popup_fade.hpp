#pragma once

#include <windows.h>
#include <timeapi.h>
#include <cstdint>

#include "core_logic.hpp"

namespace browsebai {

class PopupFadeAnimator {
public:
    static constexpr UINT_PTR kFadeTimerId = 99;

    void Begin(HWND hwnd, uint64_t duration_ms = 110) {
        if (!hwnd) return;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_LAYERED) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
        m_durationMs = (duration_ms == 0) ? 110 : duration_ms;
        m_startQpc = QueryQpc();
        if (!m_precisionActive) {
            timeBeginPeriod(1);
            m_precisionActive = true;
        }
        m_active = true;
        SetLayeredWindowAttributes(hwnd, 0, ComputePopupFadeAlpha(0, m_durationMs), LWA_ALPHA);
        SetTimer(hwnd, kFadeTimerId, 10, nullptr);
    }

    bool HandleTimer(HWND hwnd, WPARAM wp) {
        if (wp != kFadeTimerId) return false;
        if (!hwnd || !m_active) {
            Stop(hwnd);
            return true;
        }
        const uint64_t elapsed_ms = ElapsedMs();
        const uint8_t alpha = ComputePopupFadeAlpha(elapsed_ms, m_durationMs);
        SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
        if (alpha >= 255) {
            Stop(hwnd);
        }
        return true;
    }

    void Stop(HWND hwnd) {
        if (m_active && hwnd) {
            KillTimer(hwnd, kFadeTimerId);
        }
        if (m_precisionActive) {
            timeEndPeriod(1);
            m_precisionActive = false;
        }
        m_active = false;
    }

    ~PopupFadeAnimator() {
        if (m_precisionActive) {
            timeEndPeriod(1);
            m_precisionActive = false;
        }
    }

private:
    static int64_t QueryQpc() {
        LARGE_INTEGER v{};
        QueryPerformanceCounter(&v);
        return static_cast<int64_t>(v.QuadPart);
    }

    uint64_t ElapsedMs() const {
        static int64_t s_freq = 0;
        if (s_freq == 0) {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            s_freq = static_cast<int64_t>(f.QuadPart);
        }
        const int64_t now = QueryQpc();
        if (s_freq <= 0 || now <= m_startQpc) return 0;
        return static_cast<uint64_t>(((now - m_startQpc) * 1000LL) / s_freq);
    }

    int64_t m_startQpc = 0;
    uint64_t m_durationMs = 110;
    bool m_active = false;
    bool m_precisionActive = false;
};

} // namespace browsebai
