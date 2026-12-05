// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/settings.h"
#include "core/encoding_choices.h"
#include "core/files.h"
#include "core/media.h"
#include "core/timecode.h"
#include "localization.h"
#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cine
{
inline std::string queueStartErrorText(const char *message)
{
    const std::string_view detail{message};
    constexpr std::string_view missingEncoder = "Encoder is not installed: ";
    constexpr std::string_view invalidRange = "Invalid trim range: ";
    constexpr std::string_view oneAudioTrack = "Select one audio track for .";
    constexpr std::string_view exportSuffix = " export";
    if (detail.substr(0, missingEncoder.size()) == missingEncoder)
        return ui::formatText("Encoder is not installed: {}", {detail.substr(missingEncoder.size())});
    if (detail.substr(0, invalidRange.size()) == invalidRange)
        return ui::formatText("Fix the source range for {}.", {detail.substr(invalidRange.size())});
    if (detail.size() > oneAudioTrack.size() + exportSuffix.size() &&
        detail.substr(0, oneAudioTrack.size()) == oneAudioTrack &&
        detail.substr(detail.size() - exportSuffix.size()) == exportSuffix)
        return ui::formatText("Select one audio track for .{} export.",
            {detail.substr(oneAudioTrack.size(), detail.size() - oneAudioTrack.size() - exportSuffix.size())});
    if (detail == "Two-pass encoding needs a selected video track")
        return ui::tr("Two-pass encoding needs a selected video track.");
    if (detail == "Audio filters, resampling and channel changes require an audio encoder")
        return ui::tr("Audio filters, resampling and channel changes require an audio encoder.");
    return ui::tr(message);
}

template <class Entries>
auto queueSourceFolders(const Entries &entries)
{
    std::unordered_map<unsigned, std::string> folders;
    using Path = std::filesystem::path;
    std::unordered_map<std::string, std::vector<std::pair<unsigned, Path>>> names;
    for (const auto &entry : entries)
    {
        const auto path = std::filesystem::u8path(entry->path);
        names[path.filename().u8string()].emplace_back(entry->id, path.parent_path());
    }
    for (const auto &group : names)
    {
        const auto &sources = group.second;
        if (sources.size() < 2)
            continue;
        for (const auto &[id, folder] : sources)
        {
            std::size_t depth = 1;
            for (const auto &[otherId, otherFolder] : sources)
            {
                if (id == otherId || folder == otherFolder)
                    continue;
                auto a = folder;
                auto b = otherFolder;
                std::size_t matching = 0;
                while (a.has_filename() && b.has_filename() && a.filename() == b.filename())
                {
                    ++matching;
                    a = a.parent_path();
                    b = b.parent_path();
                }
                depth = std::max(depth, matching + 1);
            }
            Path suffix;
            auto ancestor = folder;
            for (std::size_t level = 0; level < depth; ++level)
            {
                if (!ancestor.has_filename())
                {
                    suffix = folder;
                    break;
                }
                suffix = suffix.empty() ? ancestor.filename() : ancestor.filename() / suffix;
                ancestor = ancestor.parent_path();
            }
            folders.emplace(id, suffix.u8string());
        }
    }
    return folders;
}

inline std::string externalTrackErrorMessage(std::string_view name, const std::string &detail)
{
    return ui::formatText("Could not add external tracks from {}.", {name}) + " " + ui::tr(detail.c_str());
}

inline std::string previewFailureHeading(const std::string &path)
{
    return path.empty() ? ui::tr("Preview unavailable") : ui::formatText("Preview unavailable for {}", {path});
}

inline std::string queueJobPosition(std::size_t total, std::size_t waiting)
{
    return std::string(ui::tr("Job")) + " " + std::to_string(total - waiting) + "/" + std::to_string(total);
}

inline std::string queueCountText(std::size_t count, const char *singular, const char *plural)
{
    return ui::format(count == 1 ? singular : plural, {count});
}

inline std::string deferredSourceSummary(std::size_t count)
{
    return queueCountText(count, "{} file to add after this run", "{} files to add after this run");
}

inline std::string sourceAddSummary(std::size_t added, std::size_t duplicates, std::size_t unavailable,
    std::size_t skipped = 0)
{
    std::string summary;
    if (added)
        summary = queueCountText(added, "Added {} file", "Added {} files");
    if (duplicates)
    {
        if (added)
            summary += " · ";
        summary += queueCountText(duplicates, "Skipped {} file already in the queue", "Skipped {} files already in the queue");
    }
    if (unavailable)
    {
        if (!summary.empty())
            summary += " · ";
        summary += queueCountText(unavailable, "{} file unavailable", "{} files unavailable");
    }
    if (skipped)
    {
        if (!summary.empty())
            summary += " · ";
        summary += queueCountText(skipped, "{} non-file item skipped", "{} non-file items skipped");
    }
    return summary;
}

template <class Entries>
auto findUnreadableSource(const Entries &entries)
{
    return std::find_if(entries.begin(), entries.end(),
        [](const auto &entry) { return !entry->ready && !entry->loading; });
}

inline std::string exportFrameRateSummary(double fps)
{
    if (fps <= 0)
        return ui::tr("Source");
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << fps << " fps";
    return text.str();
}

inline std::string exportContainerCaption(const EncodingSettings &settings)
{
    return ui::formatText(settings.audioOnly() ? "Audio · {}" : "Output: {}", {"." + settings.container});
}

inline std::string exportAudioSummary(const EncodingSettings &settings, std::string codecLabel)
{
    if (settings.usesAudioBitrate())
        codecLabel += " · " + std::to_string(settings.audioBitrate) + " kbit/s";
    if (settings.audio != "none" && settings.audio != "copy")
    {
        if (settings.sampleRate > 0)
            codecLabel += " · " + std::to_string(settings.sampleRate) + " Hz";
        if (settings.channels > 0)
            codecLabel += " · " + ui::formatText(settings.channels == 1 ? "{} channel" : "{} channels",
                {std::to_string(settings.channels)});
    }
    return codecLabel;
}

inline std::string resizeSettingsSummary(const EncodingSettings &settings)
{
    if (settings.width && settings.height)
        return ui::format("Resize to {} × {} px.", {std::size_t(settings.width), std::size_t(settings.height)});
    if (settings.width)
        return ui::format("Width: {} px. Height follows the aspect ratio after cropping.", {std::size_t(settings.width)});
    if (settings.height)
        return ui::format("Height: {} px. Width follows the aspect ratio after cropping.", {std::size_t(settings.height)});
    return ui::tr("No resizing. Set one dimension to resize proportionally or set both for a fixed size.");
}

inline std::string exportSizeSummary(const EncodingSettings &settings)
{
    if (!settings.width && !settings.height)
        return ui::tr("No resize requested");
    const auto dimension = [](int pixels)
    {
        return pixels ? std::to_string(pixels) : std::string(ui::tr("Auto"));
    };
    return dimension(settings.width) + " × " + dimension(settings.height) + " px";
}

inline std::string exportSettingsDetails(const EncodingSettings &settings, std::string_view video,
    std::string audio, std::string_view subtitles)
{
    auto details = std::string(ui::tr("Queue defaults")) + "\n" + exportContainerCaption(settings);
    const auto audioDetails = ui::formatText("Audio: {}", {exportAudioSummary(settings, std::move(audio))});
    if (settings.audioOnly())
        return details + "\n" + ui::tr("Audio-only export") + "\n" + audioDetails;

    if (!video.empty())
        details += "\n" + ui::formatText("Video: {}", {video});
    return details + "\n" + ui::formatText("Size: {}", {exportSizeSummary(settings)}) +
        "\n" + ui::formatText("Frame rate: {}", {exportFrameRateSummary(settings.fps)}) +
        "\n" + audioDetails + "\n" + ui::formatText("Subtitles: {}", {subtitles});
}

inline constexpr auto twoPassVideoHint = "Enable a video track or turn off two-pass encoding.";
inline constexpr auto twoPassRateControlHint = "Turn off two-pass encoding in Rate control.";
inline std::string timecodeInputHint(const char *field, double duration)
{
    return ui::formatText("Enter a time for {} between 00:00:00.000 and {} (HH:MM:SS.mmm or seconds).",
        {ui::tr(field), timecode(duration)});
}

inline const char *sourceRangeHint(bool selected, bool loading, bool available)
{
    if (!selected)
        return ui::tr("Select a source in the queue to set its range.");
    if (loading)
        return ui::tr("Inspecting source…");
    return ui::tr(available ? "Queue defaults apply to this file" : "A source duration is required to set a range.");
}

inline std::string sourceDefaultRangeSummary(const EncodingSettings &settings)
{
    if (settings.start <= 0 && settings.duration <= 0)
        return ui::tr("Queue defaults · No time trim");
    return settings.duration > 0
        ? ui::formatText("Queue defaults · Start at {} · Duration {}", {timecode(settings.start), timecode(settings.duration)})
        : ui::formatText("Queue defaults · Start at {} · Automatic duration", {timecode(settings.start)});
}

inline std::string sourceSelectedRangeSummary(double start, double end)
{
    return ui::formatText("{} – {} · Duration {}", {timecode(start), timecode(end), timecode(end - start)});
}

inline const char *sourceTracksHint(bool selected, bool loading)
{
    if (!selected)
        return ui::tr("Select a source in the queue to view its tracks.");
    return ui::tr(loading ? "Inspecting source tracks…" : "No tracks are available for this source.");
}

inline std::string audioCodecName(const std::string &codec)
{
    const auto key = codec == "opus" ? "libopus" : codec == "mp3" ? "libmp3lame"
                     : codec == "vorbis" ? "libvorbis" : codec == "dts" ? "dca" : codec;
    const auto &choices = audioCodecChoices();
    const auto choice = std::find_if(choices.begin(), choices.end(), [&](const auto &option)
    {
        return option.first == key;
    });
    return choice == choices.end() ? codec : choice->second;
}

inline std::string subtitleCodecName(const std::string &codec)
{
    const auto &choices = subtitleCodecChoices();
    const auto key = codec == "subrip" ? "srt" : codec;
    const auto choice = std::find_if(choices.begin(), choices.end(), [&](const auto &option)
    {
        return option.first == key;
    });
    return choice == choices.end() ? codec : choice->second;
}

inline std::string sourceTrackFormat(const Track &track)
{
    if (track.type == Job::MediaType::Subtitle)
        return subtitleCodecName(track.codec);
    auto format = track.type == Job::MediaType::Audio ? audioCodecName(track.codec) : videoCodecName(track.codec);
    if (track.type == Job::MediaType::Video && track.width > 0 && track.height > 0)
        format += " · " + std::to_string(track.width) + " × " + std::to_string(track.height);
    if (track.type == Job::MediaType::Audio && track.channels > 0)
        format += " · " + queueCountText(track.channels, "{} channel", "{} channels");
    if (track.type == Job::MediaType::Audio && track.sampleRate > 0)
        format += " · " + std::to_string(track.sampleRate) + " Hz";
    return format;
}

template <class Entry>
const char *noOutputTracksHint(const Entry &entry, const EncodingSettings &settings);

inline const Track *firstAudioTrack(const MediaInfo &info)
{
    const auto audio = std::find_if(info.tracks.begin(), info.tracks.end(),
        [](const Track &track) { return track.type == Job::MediaType::Audio; });
    return audio != info.tracks.end() ? &*audio : nullptr;
}

inline std::string sourceFileDetails(const MediaInfo &info)
{
    if (const auto *video = primaryVideoTrack(info))
        return info.format + " · " + std::to_string(video->width) + " × " + std::to_string(video->height) +
            " · " + videoCodecName(video->codec);
    const auto *audio = firstAudioTrack(info);
    return audio ? info.format + " · " + sourceTrackFormat(*audio) : info.format;
}

inline std::string queueSourceFormat(const MediaInfo &info)
{
    if (info.sourceVideoFormat == "No video")
    {
        if (const auto *audio = firstAudioTrack(info))
            return sourceTrackFormat(*audio);
        return ui::tr("No video");
    }
    return info.sourceVideoFormat;
}

template <class Entry>
std::string subtitleContainerHint(const Entry &entry, const EncodingSettings &settings)
{
    if (!settings.includesTrack(Job::MediaType::Subtitle))
        return {};
    const bool copy = settings.subtitle == "copy";
    for (const auto &selection : entry.tracks)
    {
        if (!selection.enabled || selection.track.type != Job::MediaType::Subtitle)
            continue;
        const auto &codec = copy ? selection.track.codec : settings.subtitle;
        if (!containerCodecUnsupported(settings.container, codec, copy))
            continue;
        const auto remedy = settings.container == "mp4" && selection.track.codec == "subrip" &&
                                    encoderAvailable("mov_text")
            ? "Choose MP4 timed text or use another container."
            : "Choose a different subtitle encoder or container.";
        return ui::formatText(copy ? "The .{} container cannot copy {} subtitles."
                                   : "The .{} container cannot store {} subtitles.",
                   {settings.container, subtitleCodecName(codec)}) + " " + ui::tr(remedy);
    }
    return {};
}

template <class Entry>
bool tooManyAudioTracks(const Entry &entry, const EncodingSettings &settings)
{
    return settings.singleAudioTrackOnly() && settings.includesTrack(Job::MediaType::Audio) &&
        std::count_if(entry.tracks.begin(), entry.tracks.end(), [](const auto &track)
            { return track.enabled && track.track.type == Job::MediaType::Audio; }) > 1;
}

template <class Entry>
std::string audioContainerHint(const Entry &entry, const EncodingSettings &settings)
{
    if (settings.audio == "none")
        return {};
    if (tooManyAudioTracks(entry, settings))
        return ui::formatText("Select one audio track for .{} export.", {settings.container});
    const bool copy = settings.audio == "copy";
    for (const auto &selection : entry.tracks)
    {
        if (!selection.enabled || selection.track.type != Job::MediaType::Audio)
            continue;
        const auto &codec = copy ? selection.track.codec : settings.audio;
        if (containerCodecUnsupported(settings.container, codec, copy))
            return ui::formatText(copy ? "The .{} container cannot copy {} audio."
                                       : "The .{} container cannot store {} audio.",
                       {settings.container, audioCodecName(codec)}) + " " +
                ui::tr("Choose a different audio codec or container.");
    }
    return {};
}

inline constexpr auto audioCopyProcessingHint =
    "Choose an audio encoder or clear audio filters, sample rate and channel overrides.";

template <class Entry>
bool hasAudioCopyProcessingConflict(const Entry &entry, const EncodingSettings &settings)
{
    return settings.audioCopyConflictsWithProcessing() &&
        std::any_of(entry.tracks.begin(), entry.tracks.end(), [](const auto &selection)
        { return selection.enabled && selection.track.type == Job::MediaType::Audio; });
}

template <class Entry>
std::string sourceTrackExportSummary(const Entry &entry, const EncodingSettings &settings)
{
    const auto count = [&](Job::MediaType type)
    {
        return settings.includesTrack(type) ? std::count_if(entry.tracks.begin(), entry.tracks.end(),
            [type](const auto &track) { return track.enabled && track.track.type == type; }) : 0;
    };
    const auto video = count(Job::MediaType::Video);
    const auto audio = count(Job::MediaType::Audio);
    const auto subtitles = count(Job::MediaType::Subtitle);
    if (!video && !audio && !subtitles)
        return std::string(ui::tr("No tracks will be exported.")) + " " + noOutputTracksHint(entry, settings);
    auto summary = settings.audioOnly()
        ? std::string(ui::tr("Audio-only export")) + " · " + queueCountText(audio, "{} track", "{} tracks")
        : ui::format("In export · Video: {} · Audio: {} · Subtitles: {}",
              {std::size_t(video), std::size_t(audio), std::size_t(subtitles)});
    if (const auto hint = audioContainerHint(entry, settings); !hint.empty())
        summary += "\n" + hint;
    if (const auto hint = subtitleContainerHint(entry, settings); !hint.empty())
        summary += "\n" + hint;
    if (hasAudioCopyProcessingConflict(entry, settings))
        summary += std::string("\n") + ui::tr(audioCopyProcessingHint);
    return summary;
}

inline double queueDisplayProgress(const std::string &state, double progress)
{
    return state == "Cancelled" ? 0.0 : progress;
}

inline bool queueEntryHasError(const std::string &state)
{
    return state == "Failed" || state == "Save failed" || state == "Unreadable" ||
           state == "No media tracks";
}

inline std::string queueEtaText(double seconds, bool twoPass)
{
    if (!std::isfinite(seconds) || seconds <= 0)
        return ui::tr("Estimating…");
    const auto estimate = timecode(std::ceil(seconds));
    return ui::tr(twoPass ? "Pass ETA " : "ETA ") + estimate.substr(0, estimate.find('.'));
}

inline std::string queueTimingText(double seconds, bool twoPass, double speed)
{
    auto timing = queueEtaText(seconds, twoPass);
    if (std::isfinite(speed) && speed > 0)
    {
        std::ostringstream rate;
        rate.imbue(std::locale::classic());
        rate << std::fixed << std::setprecision(2) << speed << "×";
        timing += " · " + rate.str();
    }
    return timing;
}

inline constexpr auto queueDropHint = "Drop local media files onto the queue. Open folders in the Media Browser.";

template <class Entry>
bool hasRetainedOutput(const Entry &entry)
{
    return entry.state == "Save failed" && !entry.output.empty();
}

template <class Entry>
bool hasOutputFile(const Entry &entry, bool complete)
{
    return (complete && !entry.output.empty()) || hasRetainedOutput(entry);
}

template <class Entry>
const char *queueOutputPathLabel(const Entry &entry, bool complete)
{
    return ui::tr(hasRetainedOutput(entry) ? "Encoded file kept at: " : complete ? "Output: " : "Planned output: ");
}

template <class Entry>
const char *queueCopyOutputLabel(const Entry &entry, bool complete)
{
    return ui::tr(hasRetainedOutput(entry) ? "Copy recovered file path" :
        complete ? "Copy output path" : "Copy planned output path");
}

template <class Entry>
const char *queueCopiedOutputStatus(const Entry &entry, bool complete)
{
    return ui::tr(hasRetainedOutput(entry) ? "Recovered file path copied" :
        complete ? "Output path copied" : "Planned output path copied");
}

template <class Entry>
std::filesystem::path queueDestination(const Entry &entry, const EncodingSettings &settings,
    bool complete, bool batchActive)
{
    namespace fs = std::filesystem;
    if (hasOutputFile(entry, complete) || (batchActive && !entry.output.empty()))
        return fs::u8path(entry.output);
    const auto input = fs::u8path(entry.path);
    const auto folder = settings.outputDirectory.empty() ? input.parent_path()
                                                         : fs::u8path(settings.outputDirectory);
    return folder / fs::u8path(settings.outputNaming.stem(input) + "." + settings.container);
}

template <class Entries, class IsComplete>
auto queueDestinations(const Entries &entries, const EncodingSettings &settings, bool batchActive,
    IsComplete isComplete)
{
    namespace fs = std::filesystem;
    std::unordered_map<unsigned, fs::path> destinations;
    std::set<std::string> reserved;
    if (!batchActive)
        for (const auto &entry : entries)
            reserved.insert(entry->inputs.begin(), entry->inputs.end());
    for (const auto &entry : entries)
    {
        const bool complete = isComplete(*entry);
        if (batchActive || complete)
        {
            destinations.emplace(entry->id, queueDestination(*entry, settings, complete, batchActive));
            continue;
        }
        std::error_code error;
        const auto input = fs::u8path(entry->path);
        auto folder = settings.outputDirectory.empty() ? input.parent_path()
                                                       : fs::absolute(fs::u8path(settings.outputDirectory), error);
        if (error)
            folder = fs::u8path(settings.outputDirectory);
        const auto planned = reserveOutputPath(folder, input, settings.container, reserved, &error, settings.outputNaming);
        destinations.emplace(entry->id, hasRetainedOutput(*entry) ? fs::u8path(entry->output) : fs::u8path(planned));
    }
    return destinations;
}

inline std::string queueRangeSummary(double start, double end)
{
    return end > start ? ui::formatText("Range · {}", {timecode(end - start)}) : ui::tr("Invalid range");
}

inline std::string queueRangeDetails(double start, double end)
{
    auto details = ui::formatText("Range: {} – {}", {timecode(start), timecode(end)});
    if (end > start)
        details += "\n" + ui::formatText("Selected duration: {}", {timecode(end - start)});
    return details;
}

inline const char *outputFolderIssue(const std::string &folder)
{
    if (folder.empty())
        return nullptr;
    std::error_code error;
    const auto status = std::filesystem::status(std::filesystem::u8path(folder), error);
    if (std::filesystem::is_directory(status))
        return nullptr;
    if (status.type() == std::filesystem::file_type::not_found)
        return ui::tr("Output folder does not exist. Choose another folder or use source folders.");
    if (!error && std::filesystem::exists(status))
        return ui::tr("Output path points to a file. Choose a folder or use source folders.");
    return ui::tr("Output folder is unavailable. Choose another folder or use source folders.");
}

inline std::string outputPickerFolder(const std::string &folder, const std::string &source)
{
    namespace fs = std::filesystem;
    if (!folder.empty())
    {
        std::error_code error;
        auto candidate = fs::absolute(fs::u8path(folder), error);
        while (!error && !candidate.empty())
        {
            std::error_code statusError;
            if (fs::is_directory(candidate, statusError))
                return candidate.u8string();
            const auto parent = candidate.parent_path();
            if (parent == candidate)
                break;
            candidate = parent;
        }
    }
    const auto sourceFolder = fs::u8path(source).parent_path().u8string();
    return outputFolderIssue(sourceFolder) ? "" : sourceFolder;
}

template <class Entry>
bool hasEnabledOutputTrack(const Entry &entry, const EncodingSettings &settings)
{
    return std::any_of(entry.tracks.begin(), entry.tracks.end(),
        [&](const auto &selection) { return selection.enabled && settings.includesTrack(selection.track.type); });
}

template <class Entry>
bool canEnableVideoForTwoPass(const Entry &entry, const EncodingSettings &settings)
{
    return !settings.audioOnly() && std::any_of(entry.tracks.begin(), entry.tracks.end(), [](const auto &selection)
        { return selection.track.type == Job::MediaType::Video; });
}

template <class Entry>
bool needsVideoForTwoPass(const Entry &entry, const EncodingSettings &settings)
{
    return settings.twoPass && (settings.audioOnly() ||
           std::none_of(entry.tracks.begin(), entry.tracks.end(), [](const auto &selection)
               { return selection.enabled && selection.track.type == Job::MediaType::Video; }));
}

template <class Entry>
const char *trackExportSettingsTarget(const Entry &entry, const EncodingSettings &settings)
{
    if (tooManyAudioTracks(entry, settings))
        return nullptr;
    if (hasAudioCopyProcessingConflict(entry, settings))
        return "audio";
    if (!audioContainerHint(entry, settings).empty())
        return "audio";
    if (!subtitleContainerHint(entry, settings).empty())
        return "subtitle";
    if (hasEnabledOutputTrack(entry, settings))
        return nullptr;
    for (const auto type : {Job::MediaType::Audio, Job::MediaType::Subtitle})
        if (!settings.includesTrack(type) &&
            std::any_of(entry.tracks.begin(), entry.tracks.end(),
                [type](const auto &track) { return track.enabled && track.track.type == type; }))
            return type == Job::MediaType::Audio ? "audio" : "subtitle";
    return nullptr;
}

template <class Entry>
const char *noOutputTracksHint(const Entry &entry, const EncodingSettings &settings)
{
    if (settings.audioOnly() && settings.includesTrack(Job::MediaType::Audio))
        return std::any_of(entry.tracks.begin(), entry.tracks.end(), [](const auto &selection)
            { return selection.track.type == Job::MediaType::Audio; })
            ? ui::tr("Enable an audio track in Source Tracks.")
            : ui::tr("Add an audio track in Source Tracks or choose a source with audio.");
    const bool selected = std::any_of(entry.tracks.begin(), entry.tracks.end(),
        [](const auto &selection) { return selection.enabled; });
    return ui::tr(selected ? "Include a selected track type in Export Settings."
                           : "Enable at least one track in Source Tracks.");
}

inline constexpr auto invalidCropHint = "Crop removes the entire frame. Reduce the crop values in Crop & trim.";

template <class Entry>
bool hasInvalidCrop(const Entry &entry, const EncodingSettings &settings)
{
    if (!settings.hasCrop())
        return false;
    return std::any_of(entry.tracks.begin(), entry.tracks.end(), [&](const auto &selection)
    {
        const auto &track = selection.track;
        return selection.enabled && track.type == Job::MediaType::Video &&
            settings.includesTrack(track.type) && settings.cropRemovesFrame(track.width, track.height);
    });
}

inline std::string invalidCropForSource(const std::string &path)
{
    return std::string(ui::tr(invalidCropHint)) + " · " + std::filesystem::u8path(path).filename().u8string();
}

template <class Entries, class IsComplete>
std::string queuedCropHint(const Entries &entries, const EncodingSettings &settings, IsComplete isComplete)
{
    const auto invalid = std::find_if(entries.begin(), entries.end(), [&](const auto &entry)
    {
        return !isComplete(*entry) && entry->ready && !entry->loading && hasInvalidCrop(*entry, settings);
    });
    return invalid == entries.end() ? std::string{} : invalidCropForSource((*invalid)->path);
}

enum class QueueStartEditor { Tracks, Range, Crop, Unreadable, Audio, Subtitle, RateControl };

struct QueueStartTarget
{
    unsigned id = 0;
    QueueStartEditor editor = QueueStartEditor::Tracks;
};

// Both frontends validate again at startup. This describes what users can fix
// directly in the queue before they attempt to encode.
template <class Entries, class IsComplete>
std::string queueStartHint(const Entries &entries, const EncodingSettings &settings, IsComplete isComplete,
    QueueStartTarget *target = nullptr)
{
    if (target)
        *target = {};
    bool unfinished = false;
    bool inspecting = false;
    for (const auto &entry : entries)
    {
        if (isComplete(*entry))
            continue;
        unfinished = true;
        if (entry->loading)
            inspecting = true;
        else if (!entry->ready)
        {
            if (target)
                *target = {entry->id, QueueStartEditor::Unreadable};
            return std::string(ui::tr("Remove unreadable sources to start the queue.")) + " · " +
                   std::filesystem::u8path(entry->path).filename().u8string();
        }
        else if (entry->trimEnabled && entry->trimEnd <= entry->trimStart)
        {
            if (target && entry->info.duration > 0)
                *target = {entry->id, QueueStartEditor::Range};
            return ui::formatText("Fix the source range for {}.", {std::filesystem::u8path(entry->path).filename().u8string()}) +
                   " " + ui::tr("Out must be after In.");
        }
        else if (hasInvalidCrop(*entry, settings))
        {
            if (target)
                *target = {entry->id, QueueStartEditor::Crop};
            return invalidCropForSource(entry->path);
        }
        else if (!hasEnabledOutputTrack(*entry, settings))
        {
            if (target)
            {
                const auto *field = trackExportSettingsTarget(*entry, settings);
                *target = {entry->id, !field ? QueueStartEditor::Tracks :
                    std::string_view(field) == "audio" ? QueueStartEditor::Audio : QueueStartEditor::Subtitle};
            }
            return std::string(noOutputTracksHint(*entry, settings)) + " · " +
                   std::filesystem::u8path(entry->path).filename().u8string();
        }
        else if (needsVideoForTwoPass(*entry, settings))
        {
            const bool canEnableVideo = canEnableVideoForTwoPass(*entry, settings);
            if (target)
                *target = {entry->id, canEnableVideo ? QueueStartEditor::Tracks : QueueStartEditor::RateControl};
            return std::string(ui::tr(canEnableVideo ? twoPassVideoHint : twoPassRateControlHint)) + " · " +
                   std::filesystem::u8path(entry->path).filename().u8string();
        }
        else if (hasAudioCopyProcessingConflict(*entry, settings))
        {
            if (target)
                *target = {entry->id, QueueStartEditor::Audio};
            return ui::tr(audioCopyProcessingHint);
        }
        if (!entry->loading && settings.audioOnly())
            if (const auto hint = audioContainerHint(*entry, settings); !hint.empty())
            {
                if (target)
                    *target = {entry->id, tooManyAudioTracks(*entry, settings)
                        ? QueueStartEditor::Tracks : QueueStartEditor::Audio};
                return hint + " · " + std::filesystem::u8path(entry->path).filename().u8string();
            }
    }
    if (inspecting)
        return ui::tr("Inspecting sources…");
    if (!unfinished)
        return ui::tr(entries.empty() ? "Add files to start the queue." : "All queued files are complete.");
    return {};
}
inline bool queueJobFailed(const std::string &state)
{
    return state == "Failed" || state == "Save failed";
}

template <class Entry>
std::string queueJobLogHeading(const Entry &entry)
{
    if (entry.state == "Failed")
        return "Encoding failed for " + entry.path;
    if (entry.state == "Save failed")
        return "Could not save the export for " + entry.path;
    if (entry.state == "Unreadable" && !entry.inspectionError.empty())
        return entry.path + ": " + entry.inspectionError;
    return {};
}

template <class Entries>
auto findFailedJob(const Entries &entries)
{
    return std::find_if(entries.begin(), entries.end(),
        [](const auto &entry) { return queueJobFailed(entry->state); });
}

template <class Entries>
std::string queueFailureSummary(const Entries &entries)
{
    const auto failures = std::count_if(entries.begin(), entries.end(),
        [](const auto &entry) { return queueJobFailed(entry->state); });
    if (!failures)
        return {};
    return queueCountText(failures, "{} job failed", "{} jobs failed");
}

template <class Entries, class IsComplete>
std::string queueBatchSummary(bool stopped, const Entries &entries, std::size_t completedBefore,
    IsComplete isComplete)
{
    std::string status = ui::tr(stopped ? "Queue stopped" : "Queue finished");
    const auto completed = std::size_t(std::count_if(entries.begin(), entries.end(),
        [&](const auto &entry) { return isComplete(*entry); }));
    if (completed > completedBefore)
    {
        const auto added = completed - completedBefore;
        status += " · " + queueCountText(added, "{} job completed", "{} jobs completed");
    }
    if (const auto failures = queueFailureSummary(entries); !failures.empty())
        status += " · " + failures;
    const auto cancelled = std::count_if(entries.begin(), entries.end(),
        [](const auto &entry) { return entry->state == "Cancelled"; });
    if (cancelled)
        status += " · " + queueCountText(cancelled, "{} job cancelled", "{} jobs cancelled");
    if (stopped)
    {
        const auto waiting = std::count_if(entries.begin(), entries.end(),
            [&](const auto &entry) { return !isComplete(*entry) && entry->state == "Ready"; });
        if (waiting)
            status += " · " + queueCountText(waiting, "{} job waiting", "{} jobs waiting");
    }
    return status;
}

template <class Entries, class IsComplete>
std::string queueHeadingText(const Entries &entries, IsComplete isComplete)
{
    if (entries.empty())
        return ui::tr("Queue");
    const auto complete = std::count_if(entries.begin(), entries.end(),
        [&](const auto &entry) { return isComplete(*entry); });
    const auto total = std::to_string(entries.size());
    auto heading = std::string(ui::tr("Queue")) + " · ";
    if (complete && ui::language == ui::Language::Source)
        heading += std::to_string(complete) + " of " + total + " complete";
    else if (complete)
        heading += queueCountText(complete, "Completed: {}", "Completed: {}") + "/" + total;
    else
        heading += queueCountText(entries.size(), "{} job", "{} jobs");
    if (const auto failures = queueFailureSummary(entries); !failures.empty())
        heading += " · " + failures;
    const auto cancelled = std::count_if(entries.begin(), entries.end(),
        [](const auto &entry) { return entry->state == "Cancelled"; });
    if (cancelled)
        heading += " · " + queueCountText(cancelled, "{} job cancelled", "{} jobs cancelled");
    return heading;
}
} // namespace cine
