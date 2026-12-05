// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Workspace/WorkspaceGeometry.h"
#include <cstdio>

int main()
{
    using namespace cine::macos;
    struct Case
    {
        WorkspaceFrame original, workArea, expected;
    };
    const Case cases[] = {
        {{50, 90, 1160, 630}, {0, 24, 1600, 850}, {50, 90, 1160, 630}},
        {{1700, 400, 1440, 850}, {0, 30, 1024, 740}, {0, 30, 1024, 740}},
        {{350, -700, 800, 630}, {-1280, 20, 1280, 850}, {-800, 20, 800, 630}},
        {{70, 100, 1160, 630}, {10, 20, 600, 500}, {10, -40, 620, 560}},
    };
    for (const auto &value : cases)
    {
        const auto result = fitWorkspaceFrame(value.original, value.workArea, 620, 560);
        if (result.x != value.expected.x || result.y != value.expected.y ||
            result.width != value.expected.width || result.height != value.expected.height)
        {
            std::fputs("Unexpected restored workspace frame\n", stderr);
            return 1;
        }
    }
    if (!usesCompactWorkspace(1099) || usesCompactWorkspace(1100) || usesCompactWorkspace(1101))
    {
        std::fputs("Unexpected compact workspace breakpoint\n", stderr);
        return 1;
    }
    if (widePaneDragWidth(260, 560, 25, 200, 460) != 285 ||
        widePaneDragWidth(260, 560, 400, 200, 460) != 360 ||
        widePaneDragWidth(260, 560, -400, 200, 460) != 200 ||
        widePaneDragWidth(195, 430, -30, 200, 460) != 195 ||
        widePaneDragWidth(260, 430, 40, 200, 460) != 260)
    {
        std::fputs("Unexpected wide workspace divider limit\n", stderr);
        return 1;
    }
    const auto normal = queueDividerLimits(509, 9);
    const auto shortPane = queueDividerLimits(389, 9);
    const auto empty = queueDividerLimits(0, 9);
    if (normal.minimum != 215 || normal.maximum != 335 ||
        shortPane.minimum <= 0 || shortPane.maximum >= 380 ||
        shortPane.maximum - shortPane.minimum < 23.99 ||
        empty.minimum != 0 || empty.maximum != 0)
    {
        std::fputs("Unexpected Queue/Preview divider limits\n", stderr);
        return 1;
    }
    if (resizedQueueDivider(230, 509, 609, 9) != 276 ||
        resizedQueueDivider(300, 609, 509, 9) != 250 ||
        resizedQueueDivider(430, 609, 509, 9) != 335 ||
        resizedQueueDivider(0, 0, 0, 0) != 0)
    {
        std::fputs("Unexpected Queue/Preview divider after resizing\n", stderr);
        return 1;
    }
}
