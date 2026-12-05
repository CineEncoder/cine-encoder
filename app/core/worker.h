// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "job.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <limits>
#include <mutex>
#include <thread>

namespace cine
{
// Callbacks run on encoding/library threads. Set them before startJob(); never
// touch GUI objects from them. Read result/error only after wait() or !isRunning().
class Worker
{
public:
    enum Result
    {
        Success,
        Failed,
        Cancelled
    };

    Worker() = default;
    ~Worker();
    Worker(const Worker &) = delete;
    Worker &operator=(const Worker &) = delete;
    std::function<void(int, float)> onProgress;
    std::function<void(const std::string &)> onLog;
    void startJob(const Job &job, bool paused = false);
    bool wait(unsigned long milliseconds = std::numeric_limits<unsigned long>::max());

    bool isRunning() const
    {
        return m_running.load();
    }

    void pause();
    void resume();
    void cancel();
    bool checkpoint(std::chrono::steady_clock::time_point *activeStart = nullptr);

    bool isCancelled() const
    {
        return m_cancelled.load();
    }

    Result result() const
    {
        return m_result;
    }

    const std::string &errorString() const
    {
        return m_error;
    }

    double encodingSpeed() const
    {
        return m_encodingSpeed.load();
    }

    void progress(int percent, float remaining, double speed = 0) noexcept;
    void log(const std::string &message) noexcept;

private:
    std::thread m_thread;
    std::atomic<bool> m_cancelled{false}, m_running{false};
    std::atomic<double> m_encodingSpeed{0};
    std::mutex m_mutex;
    std::condition_variable m_resume, m_finished;
    bool m_paused = false;
    Result m_result = Success;
    std::string m_error;
};
} // namespace cine
