// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/encoding_choices.h"
#include <algorithm>
#include <stdexcept>

namespace cine::macos
{
template <class Entries>
bool queueUsesVideoCodec(const Entries &entries, const EncodingSettings &settings)
{
    if (!settings.includesTrack(Job::MediaType::Video))
        return false;
    return std::any_of(entries.begin(), entries.end(), [](const auto &entry) {
        return !entry->complete && std::any_of(entry->tracks.begin(), entry->tracks.end(), [](const auto &track) {
            return track.enabled && track.track.type == Job::MediaType::Video;
        });
    });
}

// Apply a group of UI edits as a unit. Keep the last usable configuration if
// parsing or a requested codec change fails.
inline EncodingSettings editedExportSettings(const EncodingSettings &current, const Job::Options &edits)
{
    auto next = current;
    next.assign(edits);
    if (next.codec != current.codec)
        if (const auto reason = codecUnavailableReason(next.codec); !reason.empty())
            throw std::runtime_error(reason);
    // Same fallback as the GTK audio selector.
    if (next.audio != current.audio && next.audio == "dca" && next.audioBitrate < 384)
        next.audioBitrate = 768;
    constrainEncodingSettings(next);
    return next;
}
}
