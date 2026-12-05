// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/queue.h"
#include "queue_feedback.h"
#include <cmath>
#include <unordered_set>
#include <utility>

namespace cine::macos
{
inline std::string latestInspectionHeading(const std::string &log,
    const std::unordered_set<std::string> &headings, std::string fallback)
{
    if (headings.size() < 2)
        return fallback;
    std::size_t offset = std::string::npos;
    for (std::size_t end = log.size(); end > 0;)
    {
        if (log[end - 1] == '\n')
            --end;
        const auto separator = end ? log.rfind('\n', end - 1) : std::string::npos;
        const auto begin = separator == std::string::npos ? 0 : separator + 1;
        auto line = log.substr(begin, end - begin);
        if (headings.count(line))
        {
            offset = begin;
            fallback = std::move(line);
            break;
        }
        end = begin;
    }
    // Paths and backend errors may themselves contain a newline.
    for (const auto &heading : headings)
        if (heading.find('\n') != std::string::npos)
            for (auto at = log.rfind(heading); at != std::string::npos &&
                 (offset == std::string::npos || at > offset); at = at ? log.rfind(heading, at - 1) : std::string::npos)
            {
                const auto end = at + heading.size();
                if ((at == 0 || log[at - 1] == '\n') &&
                    (heading.back() == '\n' || end == log.size() || log[end] == '\n'))
                {
                    offset = at;
                    fallback = heading;
                    break;
                }
            }
    return fallback;
}

inline std::string queueSourceDetails(const QueueEntry &entry, const std::string &folder = {})
{
    auto details = entry.trimEnabled ? queueRangeSummary(entry.trimStart, entry.trimEnd) : std::string{};
    const auto append = [&](const std::string &part) {
        if (!part.empty())
            details += (details.empty() ? "" : " · ") + part;
    };
    append(folder);
    append(queueSourceFormat(entry.info));
    const auto duration = entry.info.duration;
    append(std::isfinite(duration) && duration > 0 ? timecode(duration) : "—");
    return details;
}

struct QueueRowFeedback
{
    std::string state;
    std::string details;
};

inline QueueRowFeedback queueRowFeedback(const QueueEntry &entry, const EncodingSettings &settings,
    bool busy, bool active, bool stopping, bool paused)
{
    const bool validate = !busy && !entry.complete && entry.ready && !entry.loading;
    const bool range = !busy && !entry.complete && entry.ready && entry.trimEnabled &&
        entry.trimEnd <= entry.trimStart;
    const bool crop = validate && hasInvalidCrop(entry, settings);
    const bool noOutput = validate && !hasEnabledOutputTrack(entry, settings);
    const bool needsVideo = validate && needsVideoForTwoPass(entry, settings);
    const bool canEnableVideo = needsVideo && canEnableVideoForTwoPass(entry, settings);
    const auto audio = validate ? audioContainerHint(entry, settings) : std::string{};
    const auto subtitle = validate ? subtitleContainerHint(entry, settings) : std::string{};
    QueueRowFeedback result{active && stopping ? "Stopping…" : active && paused ? "Paused" :
        range ? "Invalid range" : crop ? "Invalid crop" : noOutput ? "No output tracks" :
        needsVideo ? (canEnableVideo ? "Video track needed" : "Check two-pass") :
        !audio.empty() ? "Check audio" : !subtitle.empty() ? "Check subtitles" : entry.state, {}};
    result.state = ui::tr(result.state.c_str());

    auto add = [&](const std::string &message) {
        if (!message.empty())
            result.details += (result.details.empty() ? "" : "\n") + message;
    };
    if (range)
        add(ui::tr("Out must be after In."));
    if (noOutput)
        add(noOutputTracksHint(entry, settings));
    else if (needsVideo)
        add(ui::tr(canEnableVideo ? twoPassVideoHint : twoPassRateControlHint));
    if (crop)
        add(ui::tr(invalidCropHint));
    add(audio);
    add(subtitle);
    add(entry.inspectionError);
    return result;
}
}
