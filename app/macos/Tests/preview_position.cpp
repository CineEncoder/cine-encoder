// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Workspace/PreviewPosition.h"
#include "../Workspace/PreviewStartupWatchdog.h"

#include <cstdio>
#include <limits>

int main()
{
    constexpr double duration = 10.0004;
    struct Case { double requested, duration, playhead, decoder; };
    const Case cases[] = {
        Case{duration, duration, duration, 9.9994},
        Case{42, duration, duration, 9.9994},
        Case{9.9999, duration, 9.9999, 9.9994},
        Case{0.00005, duration, 0.00005, 0.00005},
        Case{0.0004, 0.0004, 0.0004, 0},
        Case{-1, duration, 0, 0},
        Case{std::numeric_limits<double>::quiet_NaN(), duration, 0, 0}};
    for (const auto &test : cases)
    {
        const auto result = cine::macos::previewSeek(test.requested, test.duration);
        if (result.playhead != test.playhead || std::abs(result.decoderPosition - test.decoder) > 1e-12)
        {
            std::fputs("Unexpected preview seek position\n", stderr);
            return 1;
        }
    }
    using cine::macos::PreviewWait;
    using namespace std::chrono_literals;
    cine::macos::PreviewStartupWatchdog watchdog;
    const cine::macos::PreviewStartupWatchdog::Clock::time_point start{};
    if (watchdog.poll(PreviewWait::Open, start) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Open, start + 7999ms) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Open, start + 8s) != PreviewWait::Open ||
        watchdog.poll(PreviewWait::Frame, start + 8s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Frame, start + 10s) != PreviewWait::Frame ||
        watchdog.poll(PreviewWait::None, start + 11s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Frame, start + 40s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Frame, start + 42s) != PreviewWait::Frame ||
        watchdog.poll(PreviewWait::Seek, start + 42s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Seek, start + 49s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::None, start + 49s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Seek, start + 49s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Seek, start + 56s) != PreviewWait::None ||
        watchdog.poll(PreviewWait::Seek, start + 57s) != PreviewWait::Seek)
    {
        std::fputs("Unexpected preview startup deadline\n", stderr);
        return 1;
    }
}
