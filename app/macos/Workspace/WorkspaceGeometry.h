// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>

namespace cine::macos
{
inline constexpr double compactWorkspaceWidth = 1100;
inline constexpr double wideLibraryMinimum = 200;
inline constexpr double wideExportMinimum = 225;
inline constexpr double wideQueueMinimumWidth = 460;

inline constexpr bool usesCompactWorkspace(double contentWidth)
{
    return contentWidth < compactWorkspaceWidth;
}

inline constexpr double widePaneDragWidth(double side, double queue, double delta,
    double sideMinimum, double queueMinimum)
{
    return std::clamp(side + delta, std::min(sideMinimum, side),
        side + std::max(0.0, queue - queueMinimum));
}

struct WorkspaceFrame
{
    double x, y, width, height;
};

struct QueueDividerLimits
{
    double minimum, maximum;
};

inline constexpr QueueDividerLimits queueDividerLimits(double height, double divider)
{
    constexpr double queueMinimum = 215;
    constexpr double previewMinimum = 165;
    const double available = std::max(0.0, height - divider);
    // Keep some divider travel even if a banner or a small window makes
    // the preferred minimums impossible to satisfy together.
    const double travel = std::min(24.0, available / 2);
    const double scale = std::min(1.0, (available - travel) / (queueMinimum + previewMinimum));
    return {queueMinimum * scale, available - previewMinimum * scale};
}

inline constexpr double resizedQueueDivider(double oldQueue, double oldHeight, double height, double divider)
{
    const double oldAvailable = oldHeight - divider;
    const double fraction = oldAvailable > 0 ? std::clamp(oldQueue / oldAvailable, 0.0, 1.0) : 0.46;
    const auto limits = queueDividerLimits(height, divider);
    return std::clamp(std::max(0.0, height - divider) * fraction, limits.minimum, limits.maximum);
}

inline WorkspaceFrame fitWorkspaceFrame(WorkspaceFrame frame, WorkspaceFrame area,
    double minimumWidth, double minimumHeight)
{
    const double top = frame.y + frame.height;
    frame.width = std::max(minimumWidth, std::min(frame.width, area.width));
    frame.height = std::max(minimumHeight, std::min(frame.height, area.height));
    frame.x = std::clamp(frame.x, area.x, area.x + std::max(0.0, area.width - frame.width));
    const double lowestTop = area.y + std::min(frame.height, area.height);
    frame.y = std::clamp(top, lowestTop, area.y + area.height) - frame.height;
    return frame;
}
}
