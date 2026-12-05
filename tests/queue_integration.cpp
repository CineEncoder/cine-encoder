// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/queue.h"
#include "core/files.h"
#include "core/timecode.h"
#include "queue_feedback.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <thread>
namespace fs = std::filesystem;

void require(bool value, const std::string &message)
{
    if (!value)
        throw std::runtime_error(message);
}

void until(cine::Queue &queue, const std::function<bool()> &done)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
    do
    {
        queue.poll();
        if (done())
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Queue timed out: " + queue.takeLog());
}

void fixture(const fs::path &path)
{
    std::ofstream file(path, std::ios::binary);
    file << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
    for (int n = 0; n < 100; ++n)
        file << "FRAME\n"
             << std::string(160 * 90, char(32 + n % 60 * 3))
             << std::string(160 * 90 / 2, char(128));
}

std::string read(const fs::path &path)
{
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
}

int main()
{
    const auto directory = cine::temporaryDirectory(fs::temp_directory_path());
    int result = 0;
    try
    {
        double parsed = 0;
        require(cine::parseTimecode("01:02:03.456", parsed) && std::abs(parsed - 3723.456) < 0.001,
            "Timecode parse");
        require(cine::parseTimecode(" 2:03.125 ", parsed) && parsed == 123.125,
            "Pasted timecode with surrounding spaces was not accepted");
        for (const auto *text : {"1:60", "nan", "inf", "-1", "1e100", "1:", "1:2:3:4"})
            require(!cine::parseTimecode(text, parsed), "Invalid timecode accepted");
        cine::EncodingSettings settings;
        {
            cine::OutputNaming naming{true, false, "Премьера", "_final"};
            const auto preferences = (directory / "output-naming.xml").u8string();
            naming.save(preferences);
            cine::OutputNaming restored;
            restored.load(preferences);
            require(restored.valid() && restored.useCustomName && !restored.useTimestamp &&
                    restored.customName == naming.customName && restored.suffix == naming.suffix,
                "Output naming preferences did not round-trip");
            std::set<std::string> reserved;
            const auto input = directory / "source.mp4";
            const auto first = cine::reserveOutputPath(directory, input, "mkv", reserved, nullptr, restored);
            const auto second = cine::reserveOutputPath(directory, input, "mkv", reserved, nullptr, restored);
            require(fs::u8path(first).filename().u8string() == "Премьера_final.mkv" &&
                    fs::u8path(second).filename().u8string() == "Премьера_final_2.mkv",
                "Custom output names did not receive unique destinations");
            restored.useTimestamp = true;
            const auto timestamp = restored.stem(input).substr(restored.customName.size());
            require(timestamp.size() == 16 && timestamp.front() == '_' && timestamp[7] == '_' &&
                    timestamp.find_first_not_of("_0123456789") == std::string::npos,
                "Output timestamp did not use a filename-safe date and time");
            restored.customName = "../outside";
            require(!restored.valid(), "Output naming accepted a path separator");
            restored.customName.clear();
            const auto *nameIssue = restored.validationError();
            require(nameIssue && std::string_view(nameIssue) == "Enter a custom filename.",
                "An empty custom name did not receive a specific message");
            restored.customName = "export";
            restored.suffix = "/invalid";
            require(restored.valid(), "Timestamp mode validated the unused manual suffix");
            restored.useTimestamp = false;
            const auto *suffixIssue = restored.validationError();
            require(suffixIssue && std::string_view(suffixIssue) == "Enter a valid custom suffix.",
                "An invalid suffix did not receive a specific message");
        }
        settings.speed = "ultrafast";
        settings.rateMode = "bitrate";
        settings.bitrate = 0.2;
        settings.twoPass = true;
        settings.videoOptions = "threads=1\n#quoted=\\\"value\"";
        settings.title = "Фильм = test\nsecond line";
        settings.cropLeft = 8;
        settings.cropRight = 8;
        settings.cropTop = 4;
        settings.cropBottom = 6;
        settings.author = "Автор";
        settings.masteringDisplay = "";
        const auto preset = directory / fs::u8path("настройки.xml");
        settings.save(preset.u8string());
        cine::EncodingSettings restored;
        restored.load(preset.u8string());
        require(restored.values() == settings.values(), "Preset round-trip changed fields");
        auto invalid = settings.values();
        invalid["codec"] = "999";
        try
        {
            restored.assign(invalid);
            throw std::logic_error("Invalid codec accepted");
        }
        catch (const std::runtime_error &)
        {
        }
        require(
            restored.values() == settings.values(), "Invalid preset partially changed settings");
        invalid = settings.values();
        invalid["quality"] = "nan";
        try
        {
            restored.assign(invalid);
            throw std::logic_error("NaN accepted");
        }
        catch (const std::runtime_error &)
        {
        }
        settings.videoOptions = "threads=1";
        settings.save(preset.u8string());
        restored.load(preset.u8string());
        require(restored.values() == settings.values(), "Atomic preset replacement failed");
        settings.title = "Queue test";
        const auto first = directory / fs::u8path("тест input.y4m"),
                   second = directory / "second.y4m";
        fixture(first);
        fixture(second);
        const auto existing = directory / fs::u8path("тест input_encoded.mkv");
        {
            std::ofstream file(existing);
            file << "keep";
        }
        cine::Queue queue;
        require(cine::queueTimingText(6.2, true, 1.25) == "Pass ETA 00:00:07 · 1.25×" &&
                    cine::queueTimingText(0, false, 0) == "Estimating…",
            "Queue timing did not distinguish measured speed from estimates");
        require(cine::outputPickerFolder((directory / "missing" / "export").u8string(), "") ==
                    directory.u8string() &&
                    cine::outputPickerFolder(first.u8string(), "") == directory.u8string() &&
                    cine::outputPickerFolder("", first.u8string()) == directory.u8string(),
            "The output folder picker did not find the nearest existing folder");
        require(queue.addFiles({first.u8string(), second.u8string(), first.u8string()}) == 1,
            "Duplicate input was not reported");
        require(queue.entries().size() == 2, "Duplicate input accepted");
        until(queue,
            [&]
            {
                return queue.entries()[0]->ready && queue.entries()[1]->ready;
            });
        const auto firstId = queue.entries()[0]->id, secondId = queue.entries()[1]->id;

        auto *entry = queue.find(firstId);
        entry->trimEnabled = true;
        entry->trimStart = 1;
        entry->trimEnd = 2.6;
        entry = queue.find(secondId);
        entry->trimEnabled = true;
        entry->trimStart = 0.4;
        entry->trimEnd = 1.2;
        queue.move(secondId, -1);
        require(queue.entries()[0]->id == secondId, "Queue reorder failed");
        queue.move(secondId, 1);
        const auto planned = cine::queueDestinations(queue.entries(), settings, false,
            [](const auto &job) { return job.complete; });
        require(planned.at(firstId) != existing, "Planned output did not account for an existing destination");
        queue.start(settings);
        require(planned.at(firstId) == fs::u8path(queue.find(firstId)->output) &&
                    planned.at(secondId) == fs::u8path(queue.find(secondId)->output),
            "Planned output paths did not match the reserved destinations");
        queue.pause(true);
        require(queue.busy() && queue.paused(), "Queue did not pause");
        require(cine::queueJobPosition(queue.activeBatchSize(), queue.waitingJobs()) == "Job 1/2",
            "Active job position does not reflect the current batch");
        require(queue.activeId() == firstId && queue.find(secondId)->progress == 0,
            "Queue progress is not associated with the active task");
        queue.pause(false);
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        require(queue.find(firstId)->complete && queue.find(secondId)->complete, queue.takeLog());
        require(queue.activeId() == 0 && queue.find(firstId)->progress == 1 &&
                    queue.find(secondId)->progress == 1,
            "Completed tasks did not retain 100% progress");
        require(read(existing) == "keep", "Existing output overwritten");
        auto info = cine::probe(queue.find(firstId)->output);
        require(std::abs(info.duration - 1.6) < 0.06 && info.tracks[0].width == 144 &&
                    info.tracks[0].height == 80,
            "Trim/crop output differs from UI settings");
        require(std::abs(cine::probe(queue.find(secondId)->output).duration - 0.8) < 0.06,
            "Trim range leaked between files");
        const auto nextSource = directory / "next-batch.y4m";
        fs::copy_file(first, nextSource);
        queue.addFiles({nextSource.u8string()});
        until(queue, [&] { return queue.entries().back()->ready; });
        queue.start(settings);
        require(queue.activeBatchSize() == 1 && queue.waitingJobs() == 0 &&
                    cine::queueJobPosition(queue.activeBatchSize(), queue.waitingJobs()) == "Job 1/1",
            "Completed jobs from a previous batch changed the new batch position");
        queue.stop();
        until(queue, [&] { return !queue.busy(); });

        const auto firstOutput = fs::u8path(queue.find(firstId)->output);
        const auto secondOutput = fs::u8path(queue.find(secondId)->output);
        queue.removeCompleted();
        require(queue.entries().size() == 1 && fs::u8path(queue.entries().front()->path) == nextSource &&
                    fs::exists(firstOutput) && fs::exists(secondOutput),
            "Removing completed jobs changed unfinished jobs or removed their exports");

        queue.clear();
        queue.addFiles({first.u8string(), second.u8string()});
        until(queue, [&] { return queue.entries()[0]->ready && queue.entries()[1]->ready; });
        auto namedSettings = settings;
        namedSettings.outputNaming = {true, false, "output", "_final"};
        const auto namingPath = (directory / "batch-naming.xml").u8string();
        namedSettings.outputNaming.save(namingPath);
        namedSettings.outputNaming = {};
        namedSettings.outputNaming.load(namingPath);
        const auto occupied = directory / "output_final.mkv";
        std::ofstream(occupied) << "keep custom output";
        const auto namedDestinations = cine::queueDestinations(queue.entries(), namedSettings, false,
            [](const auto &job) { return job.complete; });
        queue.start(namedSettings);
        until(queue, [&] { return !queue.busy(); });
        for (size_t i = 0; i < queue.entries().size(); ++i)
        {
            const auto &job = queue.entries()[i];
            const auto expected = directory / ("output_final_" + std::to_string(i + 2) + ".mkv");
            require(job->complete && namedDestinations.at(job->id) == expected &&
                    fs::u8path(job->output) == expected && fs::is_regular_file(expected),
                "Saved custom naming did not match the planned and published destinations");
        }
        require(read(occupied) == "keep custom output", "Custom naming overwrote an existing output");

        // Pace both passes so progress can be observed and cancelled partway through pass two.
        queue.clear();
        queue.addFiles({first.u8string(), second.u8string()});
        until(queue,
            [&]
            {
                return queue.entries()[0]->ready && queue.entries()[1]->ready;
            });
        for (const auto &item : queue.entries())
        {
            item->trimEnabled = true;
            item->trimEnd = 1;
        }
        auto progressSettings = settings;
        progressSettings.videoFilter = "realtime";
        queue.start(progressSettings);
        auto *active = queue.entries()[0].get();
        auto *waiting = queue.entries()[1].get();
        until(queue,
            [&]
            {
                require(active->progress >= 0 && active->progress <= 1,
                    "Task progress is outside its range");
                require(
                    waiting->progress == 0, "Waiting task inherited the active task's progress");
                return active->state == "Pass 2/2" && active->progress > 0.5 &&
                       active->progress < 1;
            });
        queue.pause(true);
        const auto partial = active->progress;
        queue.stop();
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        require(active->state == "Cancelled" && active->progress >= partial &&
                    active->progress < 1 && waiting->state == "Ready" && waiting->progress == 0,
            "Cancellation lost task progress or modified a waiting task");
        const auto heading = [&]
        {
            return cine::queueHeadingText(queue.entries(), [](const auto &job) { return job.complete; });
        };
        require(heading() == "Queue · 2 jobs · 1 job cancelled",
            "Queue header did not distinguish the cancelled job from the waiting job");
        queue.start(progressSettings);
        queue.pause(true);
        require(heading() == "Queue · 2 jobs", "Retry did not clear the cancelled count");
        require(active->progress == 0 && waiting->progress == 0,
            "Retrying tasks did not reset their progress");
        queue.stop();
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        queue.clear();
        queue.addFiles({first.u8string(), second.u8string()});
        until(queue,
            [&]
            {
                return queue.entries()[0]->ready && queue.entries()[1]->ready;
            });
        entry = queue.entries()[0].get();
        const auto collisionId = entry->id;
        queue.start(settings);
        const auto collision = fs::u8path(entry->output);
        {
            std::ofstream file(collision);
            file << "created concurrently";
        }
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        require(read(collision) == "created concurrently", "A concurrent output was overwritten");
        const auto *recovery = queue.find(collisionId);
        require(recovery->state == "Save failed" && fs::is_regular_file(fs::u8path(recovery->output)),
            "Completed output was lost on publication failure");
        require(!recovery->complete && cine::hasRetainedOutput(*recovery) &&
                    cine::hasOutputFile(*recovery, recovery->complete) &&
                    cine::queueDestination(*recovery, settings, recovery->complete, false) ==
                        fs::u8path(recovery->output),
            "The queue hides the output kept for recovery");
        require(std::string_view(cine::queueCopyOutputLabel(*recovery, recovery->complete)) == "Copy recovered file path" &&
                    std::string_view(cine::queueCopiedOutputStatus(*recovery, recovery->complete)) == "Recovered file path copied",
            "The recovery path command and confirmation did not identify the retained file");
        require(cine::queueHeadingText(queue.entries(), [](const auto &job) { return job.complete; }) ==
                    "Queue · 1 of 2 complete · 1 job failed",
            "The queue heading did not distinguish published and failed jobs");
        queue.clear();
        queue.addFiles({first.u8string()});
        until(queue,
            [&]
            {
                return queue.entries()[0]->ready;
            });
        entry = queue.entries()[0].get();
        entry->trimEnabled = true;
        entry->trimStart = 2;
        entry->trimEnd = 1;
        try
        {
            queue.start(settings);
            throw std::logic_error("Invalid trim accepted");
        }
        catch (const std::runtime_error &)
        {
        }
        require(!queue.busy(), "Invalid batch started encoding");
        entry->trimEnabled = false;
        queue.start(settings);
        queue.pause(true);
        const auto cancelledOutput = entry->output;
        queue.stop();
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        require(entry->state == "Cancelled" && !fs::exists(fs::u8path(cancelledOutput)),
            "Cancel published output");
        auto previewSettings = settings;
        previewSettings.outputDirectory = (fs::u8path(cancelledOutput).parent_path() / "another export").u8string();
        require(cine::queueDestination(*entry, previewSettings, entry->complete, queue.busy()).parent_path() ==
                    fs::u8path(previewSettings.outputDirectory),
            "The queue displayed the cancelled output reservation after changing the destination");

        cine::Worker pacing;
        pacing.pause();
        std::thread resume([&]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(160));
                pacing.resume();
            });
        const auto pauseStart = std::chrono::steady_clock::now();
        auto activeStart = pauseStart;
        const bool resumed = pacing.checkpoint(&activeStart);
        const auto pauseEnd = std::chrono::steady_clock::now();
        resume.join();
        require(resumed && pauseEnd - activeStart < std::chrono::milliseconds(40),
            "A paused checkpoint counted as encoding time");

        // External audio, selected track metadata and shortest-source duration.
        const auto audio = directory / "audio.wav";
        {
            std::ofstream wav(audio, std::ios::binary);
            auto little = [&](uint32_t value, int count)
            {
                for (int n = 0; n < count; ++n)
                    wav.put(char(value >> (8 * n)));
            };
            wav << "RIFF";
            little(36 + 48000 * 2, 4);
            wav << "WAVEfmt ";
            little(16, 4);
            little(1, 2);
            little(1, 2);
            little(48000, 4);
            little(96000, 4);
            little(2, 2);
            little(16, 2);
            wav << "data";
            little(96000, 4);
            wav << std::string(96000, '\0');
        }
        const auto audioInfo = cine::probe(audio.u8string());
        require(cine::sourceFileDetails(audioInfo).find("PCM 16-bit · 1 channel · 48000 Hz") != std::string::npos,
            "The audio-only source header omitted the WAV track details");
        require(cine::queueSourceFormat(audioInfo) == "PCM 16-bit · 1 channel · 48000 Hz",
            "The queue did not describe the input audio track");
        queue.addExternal(entry->id, {second.u8string()});
        until(queue, [&] { return entry->loading == 0; });
        require(entry->ready && entry->inputs.size() == 1 && entry->tracks.size() == 1,
            "An external file without audio or subtitles changed the source");
        const auto externalError = queue.takeExternalTrackError();
        require(externalError.path == second.u8string() &&
                    externalError.detail.find("no audio or subtitle tracks") != std::string::npos &&
                    queue.takeExternalTrackError().detail.empty(),
            "External track rejection did not expose a single actionable error");
        queue.addExternal(entry->id, {audio.u8string()});
        until(queue,
            [&]
            {
                return entry->loading == 0;
            });
        require(entry->tracks.size() == 2, "External audio was not added");
        entry->tracks[1].track.language = "rus";
        settings.cutToShortest = true;
        queue.start(settings);
        until(queue,
            [&]
            {
                return !queue.busy();
            });
        require(entry->complete, queue.takeLog());
        info = cine::probe(entry->output);
        require(
            info.tracks.size() == 2 && info.duration <= 1.05 && info.tracks[1].language == "rus",
            "External track selection or duration failed");
        const auto subtitles = directory / "captions.srt";
        std::ofstream(subtitles) << "1\n00:00:00,100 --> 00:00:00,800\nTest caption\n\n";
        auto subtitleSettings = settings;
        subtitleSettings.cutToShortest = false;
        for (const auto *mode : {"copy", "none", "mov_text"})
        {
            const bool timedText = std::string_view(mode) == "mov_text";
            if (timedText && !cine::encoderAvailable(mode))
                continue;
            queue.clear();
            queue.addFiles({first.u8string()});
            until(queue, [&] { return queue.entries().front()->ready; });
            auto &source = *queue.entries().front();
            queue.addExternal(source.id, {subtitles.u8string()});
            until(queue, [&] { return source.loading == 0; });
            require(source.tracks.size() == 2 &&
                        source.tracks.back().track.type == cine::Job::MediaType::Subtitle,
                "External SRT track was not added");
            require(cine::sourceTrackFormat(source.tracks.back().track) == "SubRip (SRT)",
                "The source track format did not use the SubRip (SRT) label");
            subtitleSettings.subtitle = mode;
            subtitleSettings.container = timedText ? "mp4" : "mkv";
            const bool copy = subtitleSettings.subtitle == "copy";
            const bool includesSubtitles = copy || timedText;
            if (copy)
            {
                auto incompatible = subtitleSettings;
                incompatible.container = "mp4";
                const auto warning = cine::sourceTrackExportSummary(source, incompatible);
                require(warning.find(
                            "The .mp4 container cannot copy SubRip (SRT) subtitles.") != std::string::npos,
                    "The source track summary did not warn about an incompatible subtitle format");
                if (cine::encoderAvailable("mov_text"))
                    require(warning.find("Choose MP4 timed text") != std::string::npos,
                        "The subtitle warning did not name the available MP4 encoder");
                if (cine::encoderAvailable("ass"))
                {
                    incompatible.subtitle = "ass";
                    require(cine::subtitleContainerHint(source, incompatible).find("cannot store ASS") !=
                                std::string::npos,
                        "The warning did not check the selected subtitle encoder");
                }
            }
            require(cine::sourceTrackExportSummary(source, subtitleSettings) ==
                        (includesSubtitles ? "In export · Video: 1 · Audio: 0 · Subtitles: 1"
                              : "In export · Video: 1 · Audio: 0 · Subtitles: 0"),
                "The source track summary does not match the subtitle export mode");
            queue.start(subtitleSettings);
            until(queue, [&] { return !queue.busy(); });
            require(source.complete, queue.takeLog());
            const auto exported = cine::probe(source.output);
            const auto subtitleCount = std::count_if(exported.tracks.begin(), exported.tracks.end(),
                [](const auto &track) { return track.type == cine::Job::MediaType::Subtitle; });
            require(subtitleCount == (includesSubtitles ? 1 : 0),
                "The output does not match the subtitle export mode");
            if (timedText)
            {
                require(fs::u8path(source.output).extension() == ".mp4" &&
                            std::any_of(exported.tracks.begin(), exported.tracks.end(),
                                [](const auto &track) { return track.codec == "mov_text"; }),
                    "SRT-to-MP4 conversion did not publish a timed text track");
                std::cout << "PASS: External SRT converted to timed text in MP4\n";
            }
        }
        const auto commentaryAudio = directory / "commentary.wav";
        fs::copy_file(audio, commentaryAudio);
        for (size_t index = 0; index < cine::codecs().size(); ++index)
        {
            const auto &preset = cine::codecs()[index];
            if (preset.audioEncoder.empty() || !cine::encoderAvailable(preset.audioEncoder))
                continue;
            queue.clear();
            queue.addFiles({first.u8string()});
            until(queue, [&] { return queue.entries().front()->ready; });
            auto &source = *queue.entries().front();
            auto presetSettings = settings;
            presetSettings.selectSystemPreset(int(index));
            const auto presetPath = directory / ("audio-preset-" + preset.audioContainer + ".xml");
            presetSettings.save(presetPath.u8string());
            cine::EncodingSettings audioSettings;
            audioSettings.load(presetPath.u8string());
            require(audioSettings.values() == presetSettings.values() && audioSettings.audioOnly(),
                "Saving and loading an audio-only preset changed its settings");
            auto invalidCodec = audioSettings.values();
            invalidCodec["codec"] = std::to_string(index);
            try
            {
                audioSettings.assign(invalidCodec);
                throw std::logic_error("An audio-only preset index was accepted as a video codec");
            }
            catch (const std::runtime_error &)
            {
            }
            require(audioSettings.values() == presetSettings.values(),
                "Rejecting an invalid video codec changed the audio preset settings");
            const auto startHint = [&]
            {
                return cine::queueStartHint(queue.entries(), audioSettings,
                    [](const auto &entry) { return entry.complete; });
            };
            require(startHint().find("Add an audio track in Source Tracks") == 0,
                "A source without audio did not explain how to enable audio export");
            std::vector<std::string> external{audio.u8string(), subtitles.u8string()};
            const bool multipleTracks = !audioSettings.singleAudioTrackOnly();
            if (multipleTracks)
                external.push_back(commentaryAudio.u8string());
            queue.addExternal(source.id, external);
            until(queue, [&] { return source.loading == 0; });
            const auto audioTrack = std::find_if(source.tracks.begin(), source.tracks.end(),
                [](const auto &track) { return track.track.type == cine::Job::MediaType::Audio; });
            require(audioTrack != source.tracks.end(), "External audio was not found");
            require(cine::sourceTrackFormat(audioTrack->track) == "PCM 16-bit · 1 channel · 48000 Hz",
                "The WAV source track did not show its codec label, channel count and sample rate");
            if (!multipleTracks)
            {
                source.tracks.push_back(*audioTrack);
                require(startHint().find("Select one audio track") == 0 &&
                        cine::trackExportSettingsTarget(source, audioSettings) == nullptr,
                    "Multiple selected tracks did not point to the source selection");
                source.tracks.pop_back();
            }
            require(startHint().empty(), "A valid selection of audio tracks did not clear the start hint");
            if (audioSettings.container == "flac")
            {
                audioSettings.audio = "pcm_s16le";
                cine::QueueStartTarget target;
                const auto hint = cine::queueStartHint(queue.entries(), audioSettings,
                    [](const auto &entry) { return entry.complete; }, &target);
                require(hint.find("The .flac container cannot store PCM 16-bit audio.") == 0 &&
                        target.id == source.id && target.editor == cine::QueueStartEditor::Audio,
                    "An incompatible audio codec did not point to the blocked job's audio settings");
                audioSettings.audio = preset.audioEncoder;
            }
            require(cine::sourceTrackExportSummary(source, audioSettings) ==
                        (multipleTracks ? "Audio-only export · 2 tracks" : "Audio-only export · 1 track"),
                "The audio preset did not exclude non-audio tracks");
            auto audioOverride = audioSettings;
            audioOverride.sampleRate = 48000;
            audioOverride.channels = 1;
            const auto audioSummary = cine::exportAudioSummary(audioOverride, "Audio codec");
            require(audioSummary.find(" · 48000 Hz · 1 channel") != std::string::npos,
                "The export summary omitted the audio processing overrides");
            audioOverride.audio = "copy";
            require(cine::exportAudioSummary(audioOverride, "Copy selected tracks") == "Copy selected tracks",
                "The export summary showed audio processing overrides for stream copy");
            queue.start(audioSettings);
            until(queue, [&] { return !queue.busy(); });
            require(source.complete, queue.takeLog());
            const auto exported = cine::probe(source.output);
            require(fs::u8path(source.output).extension() == "." + preset.audioContainer &&
                        exported.tracks.size() == (multipleTracks ? 2u : 1u) &&
                        std::all_of(exported.tracks.begin(), exported.tracks.end(), [&](const auto &track)
                        {
                            return track.type == cine::Job::MediaType::Audio && track.codec == preset.audioEncoder;
                        }),
                "The audio preset emitted unexpected streams or format");
        }
        queue.clear();
        queue.addFiles({second.u8string()});
        queue.clear();
        require(queue.entries().empty(), "Clear while inspecting failed");
        std::cout << "PASS: portable settings, queue, inspection, two passes, crop/trim, "
                     "pause/cancel, external audio, Unicode and no-clobber publication\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(directory);
    return result;
}
