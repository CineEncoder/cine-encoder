// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace cine::macos
{
inline double finitePosition(double seconds, double duration)
{
    return std::isfinite(seconds) ? std::clamp(seconds, 0.0, duration) : 0.0;
}

struct PreviewSeek
{
    double playhead;
    double decoderPosition;
};

inline PreviewSeek previewSeek(double seconds, double duration)
{
    const double playhead = finitePosition(seconds, duration);
    // Match GTK: the exclusive Out point stays exact, but decoding occurs
    // just inside the media so the preview can still show its final frame.
    return {playhead, std::min(playhead, std::max(0.0, duration - 0.001))};
}
}
