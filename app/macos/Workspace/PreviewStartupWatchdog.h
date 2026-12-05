// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <optional>

namespace cine::macos
{
enum class PreviewWait { None, Open, Seek, Frame };

class PreviewStartupWatchdog
{
public:
    using Clock = std::chrono::steady_clock;

    PreviewWait poll(PreviewWait wait, Clock::time_point now)
    {
        if (wait == PreviewWait::None)
            start_.reset();
        else if (!start_ || phase_ != wait)
            start_ = now;
        phase_ = wait;
        const auto limit = std::chrono::seconds(wait == PreviewWait::Frame ? 2 : 8);
        return start_ && now - *start_ >= limit ? wait : PreviewWait::None;
    }

private:
    std::optional<Clock::time_point> start_;
    PreviewWait phase_ = PreviewWait::None;
};
}
