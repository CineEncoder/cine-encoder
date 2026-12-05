// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

namespace cine::macos
{
inline std::string activeJobSummary(const std::string &position, const std::string &state,
    double progress, const std::string &timing, const std::string &sourceName)
{
    const double fraction = std::isfinite(progress) ? std::clamp(progress, 0.0, 1.0) : 0.0;
    auto summary = position + " · " + state + " · " +
        std::to_string(static_cast<int>(fraction * 100)) + "%";
    if (!timing.empty())
        summary += " · " + timing;
    if (!sourceName.empty())
        summary += " · " + sourceName;
    return summary;
}
}
