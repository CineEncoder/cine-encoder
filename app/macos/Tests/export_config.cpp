// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Workspace/ExportConfig.h"
#include "../Workspace/DisplayUTF8.h"
#include "../Workspace/QueueRowFeedback.h"
#include "../Diagnostics/LogLineBoundaries.h"

#include "core/files.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>
#include <stdexcept>

namespace
{
void require(bool result, const char *message)
{
    if (!result)
        throw std::runtime_error(message);
}
// Exercise the route AppKit invokes and compare with the direct Job route
// used by GTK for software video export. This does not instantiate either UI.
enum class SubtitleFixture { Absent, Omit, Copy };

void checkQueueOutput(const cine::EncodingSettings &initial, bool externalAudio,
    SubtitleFixture subtitleMode = SubtitleFixture::Absent)
{
    const bool attachSubtitles = subtitleMode != SubtitleFixture::Absent;
    const bool includeSubtitles = subtitleMode == SubtitleFixture::Copy;
    namespace fs = std::filesystem;
    struct Fixture
    {
        fs::path directory = cine::temporaryDirectory(fs::temp_directory_path());
        ~Fixture()
        {
            std::error_code error;
            fs::remove_all(directory, error);
        }
    } fixture;
    const auto input = fixture.directory / "source.y4m";
    {
        std::ofstream source(input, std::ios::binary);
        source << "YUV4MPEG2 W96 H64 F25:1 Ip A1:1 C420jpeg\n";
        for (int frame = 0; frame < 50; ++frame)
            source << "FRAME\n" << std::string(96 * 64, char(48 + frame)) << std::string(96 * 32, char(128));
        require(bool(source), "Could not create the export fixture");
    }
    const auto sound = fixture.directory / "dialogue.wav";
    const auto unused = fixture.directory / "unused.wav";
    const auto captions = fixture.directory / "captions.srt";
    if (externalAudio)
    {
        constexpr unsigned sampleRate = 48000, bytes = 57600 * 2;
        std::ofstream wav(sound, std::ios::binary);
        const auto le = [&](unsigned value, unsigned width) {
            for (unsigned i = 0; i < width; ++i)
                wav.put(static_cast<char>(value >> (8 * i)));
        };
        wav << "RIFF";
        le(36 + bytes, 4);
        wav << "WAVEfmt ";
        le(16, 4);
        le(1, 2);
        le(1, 2);
        le(sampleRate, 4);
        le(sampleRate * 2, 4);
        le(2, 2);
        le(16, 2);
        wav << "data";
        le(bytes, 4);
        wav << std::string(bytes, '\0');
        wav.close();
        require(bool(wav), "Could not create the audio fixture");
        fs::copy_file(sound, unused);
        std::ofstream srt(captions);
        srt << "1\n00:00:00,500 --> 00:00:00,700\nTest caption\n\n";
        srt.close();
        require(bool(srt), "Could not create the subtitle fixture");
    }
    const auto settings = cine::macos::editedExportSettings(initial,
        {{"container", "mkv"}, {"width", "64"}, {"height", "48"}, {"speed", "ultrafast"},
         {"audio", externalAudio ? "copy" : "none"}, {"subtitle", includeSubtitles ? "copy" : "none"},
         {"cutToShortest", externalAudio ? "1" : "0"}, {"title", "Cross-frontend fixture"}});

    cine::Queue queue;
    queue.addFiles({input.u8string()});
    require(queue.entries().size() == 1, "Fixture was not enqueued");
    auto &row = *queue.entries().front();
    const auto pollUntil = [&](const auto &done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        do
        {
            queue.poll();
            if (done())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error("Queue fixture timed out: " + queue.takeLog());
    };
    pollUntil([&] { return !row.loading; });
    require(row.ready, "Queue fixture could not be inspected");
    if (externalAudio)
    {
        std::vector<std::string> inputs{sound.u8string(), unused.u8string()};
        if (attachSubtitles)
            inputs.push_back(captions.u8string());
        queue.addExternal(row.id, inputs);
        pollUntil([&] { return !row.loading; });
        require(row.inputs.size() == inputs.size() + 1 && row.tracks.size() == row.inputs.size(),
            "External track inspection differed");
        row.tracks[1].track.language = "eng";
        row.tracks[1].track.title = "Dialogue";
        row.tracks[1].track.disposition |= 1;
        row.tracks[2].enabled = false;
        if (attachSubtitles)
        {
            require(row.tracks[3].track.type == cine::Job::MediaType::Subtitle, "SRT was not inspected as subtitles");
            row.tracks[3].track.language = "fra";
            row.tracks[3].track.title = "Captions";
        }
    }
    row.trimEnabled = true;
    row.trimStart = attachSubtitles ? 0.0 : 0.4;
    row.trimEnd = 1.4;
    queue.start(settings);
    pollUntil([&] { return !queue.busy(); });
    if (!row.complete)
        throw std::runtime_error("Queue fixture did not produce an export: " + queue.takeLog());

    cine::Job direct;
    direct.inputs.emplace_back(input.u8string());
    direct.streams.emplace_back(0, cine::Job::MediaType::Video, 0);
    if (externalAudio)
    {
        direct.inputs.emplace_back(sound.u8string());
        direct.inputs.emplace_back(unused.u8string());
        if (attachSubtitles)
            direct.inputs.emplace_back(captions.u8string());
        cine::Job::StreamMapping audio(1, cine::Job::MediaType::Audio, 0);
        audio.metadata = {{"language", "eng"}, {"title", "Dialogue"}};
        audio.disposition = 1;
        direct.streams.push_back(audio);
        if (includeSubtitles)
        {
            cine::Job::StreamMapping subtitle(3, cine::Job::MediaType::Subtitle, 0);
            subtitle.metadata = {{"language", "fra"}, {"title", "Captions"}};
            direct.streams.push_back(subtitle);
        }
    }
    settings.apply(direct);
    for (auto &source : direct.inputs)
        source.start = row.trimStart;
    // The 1.2-second WAV, not the shorter subtitle stream, caps the range.
    const double expectedDuration = attachSubtitles ? 1.2 : externalAudio ? 0.8 : 1.0;
    direct.duration = expectedDuration;
    direct.output = (fixture.directory / "direct.mkv").u8string();
    cine::Worker worker;
    worker.startJob(direct);
    require(worker.wait(15000), "Direct export timed out");
    if (worker.result() != cine::Worker::Success)
        throw std::runtime_error("Direct export failed: " + worker.errorString());

    const auto queued = cine::probe(row.output), reference = cine::probe(direct.output);
    const std::size_t expectedTracks = includeSubtitles ? 3 : externalAudio ? 2 : 1;
    require(queued.tracks.size() == expectedTracks && reference.tracks.size() == expectedTracks,
        "Stream mapping differed");
    if (externalAudio)
        for (const auto *info : {&queued, &reference})
        {
            const auto &audio = info->tracks[1];
            require(audio.type == cine::Job::MediaType::Audio && audio.codec == "pcm_s16le" &&
                audio.language == "eng" && audio.title == "Dialogue" && (audio.disposition & 1),
                "Selected external audio or track metadata differed");
        }
    if (includeSubtitles)
        for (const auto *info : {&queued, &reference})
        {
            const auto &subtitle = info->tracks[2];
            require(subtitle.type == cine::Job::MediaType::Subtitle && subtitle.codec == "subrip" &&
                subtitle.language == "fra" && subtitle.title == "Captions",
                "External subtitles or their metadata differed");
        }
    require(queued.tracks.front().codec == reference.tracks.front().codec &&
        queued.tracks.front().width == 64 && queued.tracks.front().height == 48 &&
        reference.tracks.front().width == 64 && reference.tracks.front().height == 48,
        "The two routes did not produce matching video");
    require(std::abs(queued.duration - reference.duration) < 0.001 &&
        std::abs(queued.duration - expectedDuration) <= 0.041, "The two routes did not apply matching trim");
    require(queued.metadata.at("title") == "Cross-frontend fixture" &&
        queued.metadata.at("title") == reference.metadata.at("title"), "Output metadata differed");
}

}

int main()
{
    try
    {
        const cine::EncodingSettings initial;
        const auto audio = cine::macos::editedExportSettings(initial,
            {{"audio", "dca"}, {"audioBitrate", "192"}, {"title", "Cine Encoder\nExample"}});
        require(audio.audioBitrate == 768, "DTS selection did not use the GTK fallback");
        require(initial.audioBitrate == 192, "An edit mutated the input settings");
        auto reloaded = initial;
        reloaded.assign(audio.values());
        require(reloaded.values() == audio.values(), "Settings did not round trip");

        bool rejected = false;
        try
        {
            cine::macos::editedExportSettings(initial, {{"audioBitrate", "-1"}});
        }
        catch (const std::runtime_error &)
        {
            rejected = true;
        }
        require(rejected, "Invalid audio bitrate was accepted");

        cine::QueueEntry entry;
        entry.ready = true;
        entry.state = "Ready";
        cine::Track video{};
        video.type = cine::Job::MediaType::Video;
        video.width = 320;
        video.height = 240;
        entry.tracks.push_back({video, 0, true});
        const auto state = [&](const cine::EncodingSettings &settings, bool busy = false) {
            return cine::macos::queueRowFeedback(entry, settings, busy, false, false, false).state;
        };
        require(state(initial) == "Ready", "Valid entry should be ready");
        const std::unordered_set<std::string> headings{"first: unreadable", "later: unreadable",
            "file\nname: unreadable"};
        const std::string diagnostics = "first: unreadable\nlater: unreadable\nfile\nname: unreadable\n";
        require(cine::macos::latestInspectionHeading(diagnostics, headings, "first: unreadable") ==
            "file\nname: unreadable", "Inspection diagnostic did not follow delivery order for a multiline path");
        require(cine::macos::latestInspectionHeading(
            "first: unreadable\nlater: unreadable\ncontext: first: unreadable\n", headings, "first: unreadable") ==
            "later: unreadable", "Inspection diagnostic accepted a partial match instead of the latest record");
        require(cine::macos::repairDisplayUTF8("A\xc3\xa9\xff\xf0\x9f\x8e\xac") == "Aé�🎬",
            "Display repair lost valid text around an invalid byte");
        require(cine::macos::repairDisplayUTF8(std::string_view("\0\xed\xa0\x80\xe2\x82", 6)) ==
            "������", "Display repair accepted NUL, a surrogate or truncated UTF-8");
        constexpr std::u16string_view log = u"A\rB\r\nC\u2029D\n";
        constexpr auto finishes = [](std::size_t index) {
            constexpr std::u16string_view history = u"A\rB\r\nC\u2029D\n";
            return cine::macos::finishesLogLine(history[index],
                index + 1 < history.size() ? history[index + 1] : 0);
        };
        using cine::macos::firstLogDelimiter;
        static_assert(firstLogDelimiter(0, log.size(), finishes) == 1);
        static_assert(firstLogDelimiter(3, log.size(), finishes) == 4);
        static_assert(firstLogDelimiter(5, log.size(), finishes) == 6);
        static_assert(firstLogDelimiter(7, log.size(), finishes) == 8);
        static_assert(firstLogDelimiter(3, 4, finishes) == 4);
        static_assert(cine::macos::startsLogDelimiter(log[3], log[2]) &&
            !cine::macos::startsLogDelimiter(log[4], log[3]));
        entry.info.sourceVideoFormat.clear();
        require(cine::macos::queueSourceDetails(entry) == "—", "Unknown duration should use a dash");
        require(cine::macos::queueSourceDetails(entry, "camera/footage") == "camera/footage · —",
            "Folder disambiguation should preserve the missing-duration placeholder");
        entry.info.duration = 10;
        entry.info.sourceVideoFormat = "H.264/AVC";
        entry.trimEnabled = true;
        entry.trimStart = 2;
        entry.trimEnd = 6;
        require(cine::macos::queueSourceDetails(entry, "camera/footage") ==
            cine::queueRangeSummary(2, 6) + " · camera/footage · H.264/AVC · " + cine::timecode(10),
            "Expected range, folder, format and duration in GTK order");
        entry.trimEnd = entry.trimStart;
        require(state(initial) == "Invalid range", "Invalid range was not visible on the row");
        require(state(initial, true) == "Ready", "An active batch should not show edit warnings");
        entry.trimEnabled = false;
        auto cropped = initial;
        cropped.cropLeft = 320;
        require(state(cropped) == "Invalid crop", "Crop removing the entire frame was not shown");
        entry.tracks.front().enabled = false;
        require(state(initial) == "No output tracks", "Disabling the last track was not shown");
        entry.complete = true;
        entry.state = "Completed";
        require(state(initial) == "Completed", "Completed job should not show edit warnings");

        cine::QueueEntry audioOnly;
        cine::Track audioTrack{};
        audioTrack.type = cine::Job::MediaType::Audio;
        audioOnly.tracks.push_back({audioTrack, 0, true});
        auto excluded = initial;
        excluded.audio = "none";
        const auto *target = cine::trackExportSettingsTarget(audioOnly, excluded);
        require(target && std::string_view(target) == "audio", "Excluded audio must link to audio settings");
        excluded.audio = "copy";
        require(!cine::trackExportSettingsTarget(audioOnly, excluded), "An included track needs no shortcut");
        std::vector<const cine::QueueEntry *> pending{&audioOnly};
        require(!cine::macos::queueUsesVideoCodec(pending, initial), "Audio-only queue did not bypass the video codec");
        cine::Track videoTrack{};
        videoTrack.type = cine::Job::MediaType::Video;
        audioOnly.tracks.push_back({videoTrack, 0, false});
        require(!cine::macos::queueUsesVideoCodec(pending, initial), "Disabled video track required a video codec");
        audioOnly.tracks.back().enabled = true;
        require(cine::macos::queueUsesVideoCodec(pending, initial), "Enabled video track did not require a video codec");
        auto wavSettings = initial;
        wavSettings.container = "wav";
        require(!cine::macos::queueUsesVideoCodec(pending, wavSettings),
            "WAV required a video codec for a track excluded by the container");
        audioOnly.complete = true;
        require(!cine::macos::queueUsesVideoCodec(pending, initial), "Completed video job blocked the remaining queue");
        cine::QueueEntry unfinishedVideo;
        unfinishedVideo.tracks.push_back({videoTrack, 0, true});
        pending.push_back(&unfinishedVideo);
        require(cine::macos::queueUsesVideoCodec(pending, initial),
            "A completed first job masked the video requirements of a later job");

        if (cine::codecUnavailableReason(initial.codec).empty())
        {
            const auto audioOutput = cine::macos::editedExportSettings(initial, {{"container", "wav"}});
            require(audioOutput.audioOnly() && audioOutput.codec == initial.codec,
                "Switching to WAV replaced the saved video codec");
            const auto videoOutput = cine::macos::editedExportSettings(audioOutput, {{"container", "mkv"}});
            require(!videoOutput.audioOnly() && videoOutput.codec == initial.codec && videoOutput.container == "mkv",
                "Returning from WAV did not restore the same video codec");
            checkQueueOutput(initial, false);
            checkQueueOutput(initial, true);
            checkQueueOutput(initial, true, SubtitleFixture::Omit);
            checkQueueOutput(initial, true, SubtitleFixture::Copy);
            const auto edited = cine::macos::editedExportSettings(initial,
                {{"container", "mkv"}, {"rateMode", "bitrate"}, {"bitrate", "8"},
                    {"twoPass", "1"}, {"audio", "copy"}, {"subtitle", "none"}, {"width", "1280"},
                    {"height", "720"}, {"title", "Match GTK"}, {"start", "0.5"}, {"duration", "1.5"}});
            cine::Job job;
            job.inputs.emplace_back("input.mkv");
            job.streams.emplace_back(0, cine::Job::MediaType::Video, 0);
            edited.apply(job);
            require(edited.twoPass, "GTK's ABR two-pass state was lost");
            require(job.video.codec == "libx264" && job.video.options.at("b") == "8000000",
                "Unexpected normalized video encoder or bitrate");
            require(job.video.filter.find("scale=1280:720") != std::string::npos,
                "Resize did not make it to the job");
            require(job.metadata.at("title") == "Match GTK" && job.inputs.front().start == 0.5 &&
                job.duration == 1.5, "Metadata or trim did not make it to the job");
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
