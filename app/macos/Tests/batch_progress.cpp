// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Workspace/BatchProgress.h"
#include "../../queue_feedback.h"

#include <cstdio>
#include <limits>

int main()
{
    using cine::macos::activeJobSummary;
    if (activeJobSummary("Job 2/3", "Pass 2/2", 0.75, "0:05 · 2x", "source.mov") !=
            "Job 2/3 · Pass 2/2 · 75% · 0:05 · 2x · source.mov" ||
        activeJobSummary("Job 2/3", "Paused", 0.75, {}, "source.mov") !=
            "Job 2/3 · Paused · 75% · source.mov" ||
        activeJobSummary("Job 2/3", "Stopping…", std::numeric_limits<double>::quiet_NaN(), {}, "source.mov") !=
            "Job 2/3 · Stopping… · 0% · source.mov")
    {
        std::fputs("Unexpected active-job summary\n", stderr);
        return 1;
    }
    struct JobResult
    {
        std::string state;
        bool complete;
    };
    const JobResult old{"Completed", true}, completed{"Completed", true},
        cancelled{"Cancelled", false}, waiting{"Ready", false};
    const std::vector<const JobResult *> stoppedBatch{&old, &completed, &cancelled, &waiting};
    if (cine::queueBatchSummary(true, stoppedBatch,
            1, [](const JobResult &job) { return job.complete; }) !=
        "Queue stopped · 1 job completed · 1 job cancelled · 1 job waiting")
    {
        std::fputs("Unexpected stopped-batch summary\n", stderr);
        return 1;
    }
    return 0;
}
