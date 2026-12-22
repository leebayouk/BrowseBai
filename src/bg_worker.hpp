#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#endif

namespace browsebai {

class BackgroundWorker {
public:
    explicit BackgroundWorker(size_t thread_count = 1, bool init_com = false)
        : m_initCom(init_com) {
        if (thread_count == 0) thread_count = 1;
        m_threads.reserve(thread_count);
        for (size_t i = 0; i < thread_count; ++i) {
            m_threads.emplace_back([this]() { RunLoop(); });
        }
    }

    ~BackgroundWorker() {
        Shutdown();
    }

    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;

    bool Enqueue(std::function<void()> task) {
        if (!task) return false;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_stopping) return false;
            m_queue.push_back(std::move(task));
        }
        m_cv.notify_one();
        return true;
    }

    size_t PendingCount() const {
        std::lock_guard<std::mutex> lk(m_mutex);
        return m_queue.size();
    }

    void Shutdown() {
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_stopping) return;
            m_stopping = true;
        }
        m_cv.notify_all();
        for (auto& t : m_threads) {
            if (t.joinable()) t.join();
        }
        m_threads.clear();
    }

private:
    void RunLoop() {
#ifdef _WIN32
        // Keep background workers off foreground performance cores so UI & rendering stay responsive
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#ifdef THREAD_POWER_THROTTLING_EXECUTION_SPEED
        {
            THREAD_POWER_THROTTLING_STATE tpts{};
            tpts.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
            tpts.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
            tpts.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
            SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &tpts, sizeof(tpts));
        }
#endif
        bool com_ok = false;
        if (m_initCom) {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            com_ok = SUCCEEDED(hr);
        }
#endif
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(m_mutex);
                m_cv.wait(lk, [this]() { return m_stopping || !m_queue.empty(); });
                if (m_queue.empty()) {
                    if (m_stopping) break;
                    continue;
                }
                task = std::move(m_queue.front());
                m_queue.pop_front();
            }
            if (task) {
                try {
                    task();
                } catch (...) {
                }
            }
        }
#ifdef _WIN32
        if (com_ok) CoUninitialize();
#endif
    }

    bool m_initCom = false;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void()>> m_queue;
    bool m_stopping = false;
    std::vector<std::thread> m_threads;
};

inline BackgroundWorker& GlobalBgWorker() {
    static BackgroundWorker s_worker(2, true);
    return s_worker;
}

inline BackgroundWorker& GlobalConfigWorker() {
    static BackgroundWorker s_cfgWorker(1, false);
    return s_cfgWorker;
}

inline void ShutdownGlobalWorkers() {
    GlobalBgWorker().Shutdown();
    GlobalConfigWorker().Shutdown();
}

} // namespace browsebai
