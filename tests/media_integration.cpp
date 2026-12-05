// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/worker.h"
#include "core/media.h"
#include "queue_feedback.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <memory>
#include <random>
#include <stdexcept>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
namespace fs = std::filesystem;
using cine::Job;
using cine::Worker;
using Type = Job::MediaType;
using Options = Job::StreamOptions;

void require(bool condition, const std::string &message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct TempDir
{
    fs::path path;

    TempDir()
    {
        std::random_device random;
        for (int i = 0; i < 100; ++i)
        {
            auto candidate =
                fs::temp_directory_path() / ("cine-media-test-" + std::to_string(random()));
            if (fs::create_directory(candidate))
            {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("Cannot create test directory");
    }

    ~TempDir()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }

    std::string file(const std::string &name) const
    {
        return (path / fs::u8path(name)).u8string();
    }
};

void fixtures(const std::string &video, const std::string &audio, const std::string &subtitles)
{
    std::ofstream y4m(fs::u8path(video), std::ios::binary);
    y4m << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
    for (int n = 0; n < 50; ++n)
        y4m << "FRAME\n"
            << std::string(160 * 90, char(32 + n * 3)) << std::string(160 * 90 / 2, char(128));
    std::ofstream wav(fs::u8path(audio), std::ios::binary);
    auto little = [&](uint32_t value, int bytes)
    {
        for (int i = 0; i < bytes; ++i)
            wav.put(char(value >> (8 * i)));
    };
    wav << "RIFF";
    little(36 + 48000 * 2 * 4, 4);
    wav << "WAVEfmt ";
    little(16, 4);
    little(1, 2);
    little(2, 2);
    little(48000, 4);
    little(48000 * 4, 4);
    little(4, 2);
    little(16, 2);
    wav << "data";
    little(48000 * 2 * 4, 4);
    for (int n = 0; n < 96000; ++n)
    {
        int16_t value = int16_t(1000 * std::sin(n * 440.0 * 6.283185307 / 48000));
        little(uint16_t(value), 2);
        little(uint16_t(value), 2);
    }
    std::ofstream srt(fs::u8path(subtitles));
    srt << "1\n00:00:00,100 --> 00:00:00,700\nFirst caption\n\n2\n00:00:00,800 --> "
           "00:00:01,800\nSecond caption\n";
}

struct Media
{
    AVFormatContext *context = nullptr;

    explicit Media(const std::string &path)
    {
        require(avformat_open_input(&context, path.c_str(), nullptr, nullptr) >= 0, "Open output");
        require(avformat_find_stream_info(context, nullptr) >= 0, "Probe output");
    }

    ~Media()
    {
        avformat_close_input(&context);
    }
};

void delayedAudioTs(
    const std::string &videoPath, const std::string &audioPath, const std::string &outputPath)
{
    Media video(videoPath), audio(audioPath);
    AVFormatContext *raw = nullptr;
    require(avformat_alloc_output_context2(&raw, nullptr, "mpegts", outputPath.c_str()) >= 0 && raw,
        "Create delayed-audio TS");
    auto releaseOutput = [](AVFormatContext *context)
    {
        if (context->pb)
            avio_closep(&context->pb);
        avformat_free_context(context);
    };
    std::unique_ptr<AVFormatContext, decltype(releaseOutput)> output(raw, releaseOutput);
    for (auto *input : {video.context, audio.context})
    {
        auto *stream = avformat_new_stream(raw, nullptr);
        require(stream, "Create TS track");
        require(avcodec_parameters_copy(stream->codecpar, input->streams[0]->codecpar) >= 0,
            "Copy TS track parameters");
        stream->codecpar->codec_tag = 0;
        stream->time_base = input->streams[0]->time_base;
    }
    require(avio_open(&raw->pb, outputPath.c_str(), AVIO_FLAG_WRITE) >= 0, "Open TS fixture");
    require(avformat_write_header(raw, nullptr) >= 0, "Write TS fixture header");
    auto releasePacket = +[](AVPacket *packet)
    {
        av_packet_free(&packet);
    };
    using Packet = std::unique_ptr<AVPacket, decltype(releasePacket)>;
    std::vector<Packet> packets;
    for (int index = 0; index < 2; ++index)
    {
        auto *input = index ? audio.context : video.context;
        const auto timeBase = input->streams[0]->time_base;
        const int64_t origin =
            input->streams[0]->start_time == AV_NOPTS_VALUE ? 0 : input->streams[0]->start_time;
        for (;;)
        {
            Packet packet(av_packet_alloc(), releasePacket);
            require(bool(packet), "Allocate TS fixture packet");
            const int result = av_read_frame(input, packet.get());
            if (result == AVERROR_EOF)
                break;
            require(result >= 0, "Read TS fixture packet");
            if (packet->stream_index != 0)
                continue;
            const int factor = index ? 1 : 6;
            if (packet->pts != AV_NOPTS_VALUE)
                packet->pts = (packet->pts - origin) * factor;
            if (packet->dts != AV_NOPTS_VALUE)
                packet->dts = (packet->dts - origin) * factor;
            packet->duration *= factor;
            av_packet_rescale_ts(packet.get(), timeBase, raw->streams[index]->time_base);
            const int64_t delay = index ? av_rescale_q(8 * AV_TIME_BASE, AV_TIME_BASE_Q,
                                              raw->streams[index]->time_base)
                                        : 0;
            if (packet->pts != AV_NOPTS_VALUE)
                packet->pts += delay;
            if (packet->dts != AV_NOPTS_VALUE)
                packet->dts += delay;
            packet->stream_index = index;
            packet->pos = -1;
            packets.push_back(std::move(packet));
        }
    }
    std::stable_sort(packets.begin(), packets.end(),
        [&](const Packet &a, const Packet &b)
        {
            return av_compare_ts(a->dts, raw->streams[a->stream_index]->time_base, b->dts,
                       raw->streams[b->stream_index]->time_base) < 0;
        });
    for (auto &packet : packets)
        require(av_interleaved_write_frame(raw, packet.get()) >= 0, "Write TS fixture packet");
    require(av_write_trailer(raw) >= 0, "Finish TS fixture");
}

int frames(const std::string &path)
{
    Media media(path);
    const AVCodec *codec = nullptr;
    int index = av_find_best_stream(media.context, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    require(index >= 0, "Video stream missing");
    AVCodecContext *decoder = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(decoder, media.context->streams[index]->codecpar);
    require(avcodec_open2(decoder, codec, nullptr) >= 0, "Open output decoder");
    AVFrame *frame = av_frame_alloc();
    AVPacket *packet = av_packet_alloc();
    int count = 0;
    auto drain = [&]
    {
        int result;
        while ((result = avcodec_receive_frame(decoder, frame)) >= 0)
        {
            ++count;
            av_frame_unref(frame);
        }
        require(result == AVERROR_EOF || result == AVERROR(EAGAIN), "Decode output frame");
    };
    while (av_read_frame(media.context, packet) >= 0)
    {
        if (packet->stream_index == index)
        {
            require(avcodec_send_packet(decoder, packet) >= 0, "Decode output packet");
            drain();
        }
        av_packet_unref(packet);
    }
    require(avcodec_send_packet(decoder, nullptr) >= 0, "Flush output decoder");
    drain();
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&decoder);
    return count;
}

void execute(const Job &job)
{
    Worker worker;
    int lastProgress = -1;
    worker.onProgress = [&](int percent, float)
    {
        lastProgress = percent;
    };
    worker.startJob(job);
    require(worker.wait(30000), "Encoding timed out");
    require(worker.result() == Worker::Success, worker.errorString());
    require(lastProgress == 100, "Final progress is missing");
}

int main(int argc, char **argv)
{
    try
    {
        const bool av1Fixture = argc == 2 && std::string_view(argv[1]) == "--write-av1-preview-fixtures";
        if (av1Fixture || (argc == 2 && std::string_view(argv[1]) == "--write-fixtures"))
        {
            const std::string video = "Source A.y4m", audio = "External audio.wav";
            fixtures(video, audio, "captions.srt");
            Job source;
            source.inputs = {Job::Input(video), Job::Input(audio)};
            source.streams = {{0, Type::Video, 0}, {1, Type::Audio, 0}};
            source.video = av1Fixture ? Options("libsvtav1", "yuv420p10le", {{"preset", "12"}}) : Options("mpeg4");
            source.output = "Source B.mkv";
            execute(source);
            return 0;
        }
        TempDir dir;
        const auto video = dir.file("видео 'input'.y4m"), audio = dir.file("audio input.wav"),
                   subtitles = dir.file("captions.srt"), combined = dir.file("combined.mkv");
        fixtures(video, audio, subtitles);
        const auto checkXdcam = [&](const std::string &input, bool forceOddRate = false,
                                    bool useMatroska = false)
        {
            const auto &presets = cine::codecs();
            const auto preset = std::find_if(presets.begin(), presets.end(),
                [](const auto &item) { return item.name == "XDCAM HD422"; });
            require(preset != presets.end(), "XDCAM HD422 preset is missing");
            cine::EncodingSettings xdcam;
            xdcam.selectSystemPreset(int(preset - presets.begin()));
            require(xdcam.container == "mxf" && xdcam.audio == "pcm_s24le" &&
                    xdcam.sampleRate == 48000 && xdcam.subtitle == "none",
                "XDCAM must default to MXF with 48 kHz PCM audio");
            if (useMatroska)
            {
                xdcam.container = "mkv";
                xdcam.audio = "copy";
                xdcam.sampleRate = 0;
            }
            xdcam.duration = 1;
            if (forceOddRate)
                xdcam.videoFilter = "fps=119/4";
            Job job;
            job.inputs.emplace_back(input);
            job.streams = {{0, Type::Video, 0}, {0, Type::Audio, 0, true}};
            xdcam.apply(job);
            job.output = dir.file("xdcam." + xdcam.container);
            execute(job);
            const auto result = cine::probe(job.output);
            require(std::any_of(result.tracks.begin(), result.tracks.end(), [](const auto &track)
                { return track.type == Type::Video && track.codec == "mpeg2video" && track.pixelFormat == "yuv422p"; }),
                "XDCAM did not produce MPEG-2 4:2:2 video");
            if (forceOddRate)
                require(std::any_of(result.tracks.begin(), result.tracks.end(), [](const auto &track)
                    { return track.type == Type::Video && std::abs(track.fps - 30) < 0.05; }),
                    "XDCAM did not normalize an unsupported output frame rate");
            require(std::abs(result.duration - 1) < 0.15, "XDCAM changed the duration of the selected range");
        };
        if (argc == 3 && std::string_view(argv[1]) == "--check-xdcam")
        {
            checkXdcam(argv[2]);
            checkXdcam(argv[2], false, true);
            return 0;
        }
        checkXdcam(video, true);
        checkXdcam(video, true, true);
        for (size_t i = 0; i < cine::codecs().size(); ++i)
        {
            const auto &preset = cine::codecs()[i];
            if (preset.video.codec != "libvpx-vp9" && preset.video.codec != "vp9_qsv" &&
                preset.video.codec != "libsvtav1" && preset.video.codec != "av1_nvenc")
                continue;
            cine::EncodingSettings web;
            web.selectSystemPreset(int(i));
            require(web.container == "webm" && web.audio == "libopus", "Web preset did not select WebM and Opus");
            if (preset.video.codec == "vp9_qsv" || !cine::codecUnavailableReason(int(i)).empty())
                continue;
            web.duration = 0.2;
            if (preset.video.codec == "av1_nvenc")
            {
                web.width = 256;
                web.height = 144;
            }
            Job delivery;
            delivery.inputs.emplace_back(video);
            delivery.inputs.emplace_back(audio);
            delivery.streams = {{0, Type::Video, 0}, {1, Type::Audio, 0}};
            delivery.output = dir.file("web-" + std::to_string(i) + ".webm");
            web.apply(delivery);
            execute(delivery);
            const auto tracks = cine::probe(delivery.output).tracks;
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Audio && track.codec == "opus"; }),
                "WebM export did not contain Opus audio");
        }
        const auto &presets = cine::codecs();
        const auto hevc12 = std::find_if(presets.begin(), presets.end(), [](const auto &preset)
            { return preset.video.codec == "libx265" && preset.video.pixelFormat == "yuv420p12le"; });
        require(hevc12 != presets.end(), "HEVC Main 12 preset is missing");
        const int hevc12Index = int(hevc12 - presets.begin());
        cine::EncodingSettings hevc;
        hevc.selectSystemPreset(hevc12Index);
        require(hevc.container == "mp4" && hevc.audio == "aac", "HEVC Main 12 must default to MP4 and AAC");
        if (cine::codecUnavailableReason(hevc12Index).empty() && cine::encoderAvailable("aac"))
        {
            hevc.duration = 0.2;
            Job delivery;
            delivery.inputs.emplace_back(video);
            delivery.inputs.emplace_back(audio);
            delivery.streams = {{0, Type::Video, 0}, {1, Type::Audio, 0}};
            delivery.output = dir.file("hevc-main12." + hevc.container);
            hevc.apply(delivery);
            execute(delivery);
            const auto tracks = cine::probe(delivery.output).tracks;
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Video && track.codec == "hevc" && track.pixelFormat == "yuv420p12le"; }),
                "MP4 export did not preserve 12-bit HEVC video");
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Audio && track.codec == "aac"; }),
                "MP4 export did not contain AAC audio");
        }
        for (const auto *name : {"ProRes HQ", "DNxHR HQ", "XAVC 4:2:2"})
        {
            const auto preset = std::find_if(presets.begin(), presets.end(),
                [&](const auto &item) { return item.name == name; });
            require(preset != presets.end(), "Editing preset is missing");
            const int index = int(preset - presets.begin());
            cine::EncodingSettings editing;
            editing.selectSystemPreset(index);
            require(editing.container == "mov" && editing.audio == "pcm_s24le" &&
                    editing.sampleRate == 48000 && editing.channels == 0,
                "Editing preset must default to MOV with 48 kHz PCM and source channel count");
            if (!cine::codecUnavailableReason(index).empty() || !cine::encoderAvailable("pcm_s24le"))
                continue;
            editing.width = 256;
            editing.height = 144;
            editing.duration = 0.2;
            Job delivery;
            delivery.inputs.emplace_back(video);
            delivery.inputs.emplace_back(audio);
            delivery.streams = {{0, Type::Video, 0}, {1, Type::Audio, 0}};
            delivery.output = dir.file("editing-" + std::to_string(index) + ".mov");
            editing.apply(delivery);
            execute(delivery);
            const auto tracks = cine::probe(delivery.output).tracks;
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Audio && track.codec == "pcm_s24le" &&
                         track.sampleRate == 48000 && track.channels == 2; }),
                "MOV export did not contain 48 kHz 24-bit PCM with the source channel count");
        }
        const auto ffv1 = std::find_if(presets.begin(), presets.end(),
            [](const auto &preset) { return preset.video.codec == "ffv1"; });
        require(ffv1 != presets.end(), "FFV1 preset is missing");
        const int ffv1Index = int(ffv1 - presets.begin());
        cine::EncodingSettings archive;
        archive.selectSystemPreset(ffv1Index);
        require(archive.container == "mkv" && archive.audio == "flac" &&
                archive.rateMode == "auto", "FFV1 preset must default to MKV and FLAC");
        if (cine::codecUnavailableReason(ffv1Index).empty() && cine::encoderAvailable("flac"))
        {
            archive.duration = 0.2;
            Job delivery;
            delivery.inputs.emplace_back(video);
            delivery.inputs.emplace_back(audio);
            delivery.streams = {{0, Type::Video, 0}, {1, Type::Audio, 0}};
            delivery.output = dir.file("archive." + archive.container);
            archive.apply(delivery);
            require(delivery.video.options.at("level") == "3" &&
                    delivery.video.options.at("slicecrc") == "1", "FFV1 v3 settings are missing");
            execute(delivery);
            const auto tracks = cine::probe(delivery.output).tracks;
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Video && track.codec == "ffv1" && track.pixelFormat == "yuv420p"; }),
                "Archive did not preserve the source pixel format in FFV1");
            require(std::any_of(tracks.begin(), tracks.end(), [](const auto &track)
                { return track.type == Type::Audio && track.codec == "flac" && track.channels == 2; }),
                "Archive did not contain FLAC audio with the source channel count");
        }
        auto videoJob = [&](const std::string &output, const std::string &codec)
        {
            Job job;
            job.inputs.emplace_back(video);
            job.streams = {{0, Type::Video, 0}};
            job.video = Options(codec);
            job.output = output;
            return job;
        };
        auto job = videoJob(combined, "mpeg4");
        job.inputs[0].start = 0.4;
        job.inputs.emplace_back(audio);
        job.inputs.emplace_back(subtitles);
        job.streams.emplace_back(1, Type::Audio);
        job.streams.emplace_back(2, Type::Subtitle);
        job.video.options["b"] = "200000";
        job.video.filter = "scale=128:72,fps=15";
        job.video.pixelFormat = "yuv420p";
        job.audio = Options("aac", {}, {{"b", "96k"}});
        job.audio.filter = "aresample=44100";
        job.audio.channels = 1;
        job.subtitle = Options("ass");
        job.copyMetadata = job.copyChapters = false;
        job.metadata["title"] = "Library test";
        job.streams[1].metadata["language"] = "eng";
        job.streams[1].disposition = AV_DISPOSITION_DEFAULT;
        job.maxVideoFrames = 18;
        job.duration = 1.2;
        execute(job);
        auto info = cine::probe(combined);
        require(info.tracks[0].pixelFormat == "yuv420p" &&
                    info.sourceVideoFormat == "MPEG-4 4:2:0 8 bit" &&
                    cine::sourceVideoFormat(info) == "MPEG-4 4:2:0 8 bit",
            "Source codec, chroma sampling or bit depth was not probed");
        require(
            info.tracks.size() == 3 && info.tracks[0].width == 128 && info.tracks[0].height == 72,
            "Video filter or stream selection");
        require(info.tracks[1].sampleRate == 44100 && info.tracks[1].channels == 1 &&
                    info.tracks[1].language == "eng",
            "Audio filter/metadata");
        require(info.tracks[2].codec == "ass" && info.metadata["title"] == "Library test",
            "Subtitle conversion/metadata");
        require(frames(combined) == 18 && info.duration > 1.1 && info.duration < 1.3,
            "Trim/frame limit");
        std::cout << "PASS: transcode, filters, trim, external streams, probe\n";

        Job remux;
        remux.inputs.emplace_back(combined);
        remux.streams = {{0, Type::Video, 0}, {0, Type::Audio}, {0, Type::Subtitle}};
        remux.subtitle = Options("mov_text");
        remux.muxOptions["movflags"] = "+write_colr";
        remux.output = dir.file("remux.mp4");
        execute(remux);
        require(
            frames(remux.output) == 18 && cine::probe(remux.output).tracks[2].codec == "mov_text",
            "Remux/subtitle conversion");
        remux.subtitle = Options();
        remux.output = dir.file("copied.mkv");
        remux.muxOptions.clear();
        execute(remux);
        require(frames(remux.output) == 18, "Stream copy");
        Job track;
        track.inputs.emplace_back(combined);
        track.streams = {{0, Type::Audio, 0}};
        track.audio = Options("flac");
        track.output = dir.file("track.flac");
        execute(track);
        require(cine::probe(track.output).tracks[0].codec == "flac", "Audio extraction");
        track.streams = {{0, Type::Subtitle, 0}};
        track.subtitle = Options("webvtt");
        track.output = dir.file("track.vtt");
        execute(track);
        require(cine::probe(track.output).tracks[0].codec == "webvtt", "Subtitle extraction");
        std::cout << "PASS: remux, stream copy, audio/subtitle extraction\n";

        auto transportVideo = videoJob(dir.file("transport-video.ts"), "mpeg2video");
        execute(transportVideo);
        Job transportAudio;
        transportAudio.inputs.emplace_back(audio);
        transportAudio.streams = {{0, Type::Audio, 0}};
        transportAudio.audio = Options("aac");
        transportAudio.output = dir.file("transport-audio.aac");
        execute(transportAudio);
        const auto delayed = dir.file("delayed-audio.ts");
        delayedAudioTs(transportVideo.output, transportAudio.output, delayed);
        info = cine::probe(delayed);
        require(info.tracks.size() == 2 && info.tracks[1].sampleRate == 48000 &&
                    info.tracks[1].channels == 2,
            "Delayed TS audio was not fully probed");
        Job delayedCopy;
        delayedCopy.inputs.emplace_back(delayed);
        delayedCopy.streams = {{0, Type::Video, 0}, {0, Type::Audio, 0}};
        delayedCopy.output = dir.file("delayed-audio.mkv");
        execute(delayedCopy);
        info = cine::probe(delayedCopy.output);
        require(info.tracks.size() == 2 && info.tracks[1].codec == "aac" &&
                    info.tracks[1].sampleRate == 48000 && info.tracks[1].channels == 2,
            "Delayed AAC was lost during TS remux");
        std::cout << "PASS: delayed TS AAC probing and lossless audio remux\n";

        const std::string title = "Название = \"original\"; A B \\ path";
        track.streams = {{0, Type::Audio, 7, true}, {0, Type::Audio, 0}, {0, Type::Audio, 0}};
        track.audio = Options();
        track.streams[0].metadata["title"] = "missing";
        track.streams[1].metadata = {{"title", title}, {"language", "rus"}};
        track.streams[1].disposition = 0;
        track.streams[2].metadata = {{"title", "Second track"}, {"language", "eng"}};
        track.streams[2].disposition = AV_DISPOSITION_DEFAULT;
        track.metadata["title"] = title;
        track.output = dir.file("selected tracks.mkv");
        execute(track);
        info = cine::probe(track.output);
        require(info.tracks.size() == 2 && info.tracks[0].title == title &&
                    info.tracks[1].title == "Second track" && info.metadata["title"] == title,
            "Selection metadata/UTF-8");
        require(!(info.tracks[0].disposition & 1) && (info.tracks[1].disposition & 1),
            "Track dispositions");
        std::cout << "PASS: optional/repeated tracks, Unicode, metadata and dispositions\n";

        for (const std::string codec : {"mpeg4", "libx264", "libx265", "libvpx-vp9"})
        {
            if (!cine::encoderAvailable(codec))
            {
                std::cout << "SKIP: " << codec << '\n';
                continue;
            }
            auto pass = videoJob({}, codec);
            pass.video.options["b"] = "200000";
            pass.format = "null";
            pass.duration = 1;
            pass.passLogPrefix = dir.file(codec + "-stats");
            pass.video.pass = Job::Pass::First;
            if (codec == "libx264" || codec == "libx265")
                pass.video.options["preset"] = "ultrafast";
            if (codec == "libx265")
                pass.video.options["x265-params"] = "pools=1:frame-threads=1";
            if (codec == "libvpx-vp9")
                pass.video.options["speed"] = "4";
            execute(pass);
            pass.format.clear();
            pass.output = dir.file(codec + ".mkv");
            pass.video.pass = Job::Pass::Second;
            execute(pass);
            require(frames(pass.output) == 25, "Two-pass frame count for " + codec);
            if (codec == "libx264")
                require(
                    cine::sourceVideoFormat(cine::probe(pass.output)) == "H.264/AVC 4:2:0 8 bit",
                    "H.264 source description does not match its actual pixel format");
        }
        auto deep = videoJob(dir.file("source-10bit.mkv"), "ffv1");
        deep.video.pixelFormat = "yuv422p10le";
        deep.duration = 0.12;
        execute(deep);
        require(cine::sourceVideoFormat(cine::probe(deep.output)) == "FFV1 4:2:2 10 bit",
            "10-bit 4:2:2 source was described as an 8-bit source");
        cine::MediaInfo description;
        cine::Track cover;
        cover.type = Type::Video;
        cover.codec = "mjpeg";
        cover.pixelFormat = "yuvj420p";
        cover.disposition = AV_DISPOSITION_ATTACHED_PIC;
        description.tracks.push_back(cover);
        description.format = "M4A";
        cine::Track audioTrack;
        audioTrack.type = Type::Audio;
        audioTrack.codec = "aac";
        audioTrack.channels = 2;
        audioTrack.sampleRate = 48000;
        description.tracks.push_back(audioTrack);
        require(cine::sourceFileDetails(description) == "M4A · AAC · 2 channels · 48000 Hz",
            "Cover art replaced the audio properties in the source header");
        cine::Track source;
        source.type = Type::Video;
        source.codec = "hevc";
        source.pixelFormat = "yuv444p12le";
        description.tracks.push_back(source);
        require(cine::sourceVideoFormat(description) == "H.265/HEVC 4:4:4 12 bit",
            "Cover art was mistaken for the source video");
        source.codec = "h264";
        source.pixelFormat = "gbrp";
        source.disposition = AV_DISPOSITION_DEFAULT;
        description.tracks.push_back(source);
        require(cine::sourceVideoFormat(description) == "H.264/AVC RGB 8 bit",
            "Default RGB video stream was not described correctly");
        source.pixelFormat.clear();
        description.tracks = {source};
        require(cine::sourceVideoFormat(description) == "H.264/AVC",
            "Missing source pixel format invented chroma or bit depth");
        require(cine::sourceVideoFormat(cine::probe(audio)) == "No video",
            "Audio-only source was described as video");
        std::cout << "PASS: two-pass encoding\n";
        const auto image = cine::thumbnail(combined, 0.6, 144);
        require(image.width == 144 && image.height == 81 && image.pixels.size() == 144 * 81 * 3,
            "Thumbnail dimensions");
        if (cine::encoderAvailable("png"))
        {
            const auto png = dir.file("preview.png");
            cine::savePng(image, png);
            require(cine::probe(png).tracks[0].width == 144, "PNG export");
            std::cout << "PASS: PNG thumbnail export\n";
        }
        else
            std::cout << "SKIP: PNG thumbnail export: PNG encoder unavailable\n";
        require(
            !cine::thumbnail(combined, 10, 480, true).pixels.empty(), "Late thumbnail fallback");
        bool rejected = false;
        try
        {
            cine::thumbnail(audio, 0, 144);
        }
        catch (...)
        {
            rejected = true;
        }
        require(rejected, "Audio thumbnail should fail");
        rejected = false;
        try
        {
            cine::thumbnail(combined, 0, 0);
        }
        catch (...)
        {
            rejected = true;
        }
        require(rejected, "Zero width should fail");
        std::cout << "PASS: RGB thumbnails and errors\n";

        Worker worker;
        auto bad = videoJob(dir.file("error.mkv"), "mpeg4");
        bad.video.options["b"] = "invalid-bitrate-diagnostic";
        worker.startJob(bad);
        require(worker.wait(5000), "Error timeout");
        require(worker.result() == Worker::Failed &&
                    worker.errorString().find("invalid-bitrate-diagnostic") != std::string::npos,
            "Library diagnostics missing");
        require(!fs::exists(fs::u8path(bad.output)), "Invalid job created an output");
        bad.video.options["b"] = "200000";
        worker.startJob(bad);
        require(worker.wait(5000) && worker.result() == Worker::Success, worker.errorString());
        bad.output = video;
        const auto size = fs::file_size(fs::u8path(video));
        worker.startJob(bad);
        require(
            worker.wait(5000) && worker.result() == Worker::Failed, "Input path must be protected");
        require(fs::file_size(fs::u8path(video)) == size, "Source file changed");
        const auto alias = dir.file("hardlink.y4m");
        fs::create_hard_link(fs::u8path(video), fs::u8path(alias));
        bad.output = alias;
        worker.startJob(bad);
        require(
            worker.wait(5000) && worker.result() == Worker::Failed, "Hardlink input protection");
        bad.output = dir.file("missing.mkv");
        bad.video.codec = "missing_encoder";
        worker.startJob(bad);
        require(worker.wait(5000) && worker.result() == Worker::Failed &&
                    worker.errorString().find("invalid-bitrate-diagnostic") == std::string::npos,
            "Stale library diagnostics");
        bad.streams[0].input = 7;
        worker.startJob(bad);
        require(
            worker.wait(5000) && worker.result() == Worker::Failed, "Invalid selection accepted");
        std::cout << "PASS: errors, diagnostics, source/hardlink protection, reuse\n";

        std::mutex mutex;
        std::condition_variable condition;
        bool paused = false;
        std::atomic<bool> pauseOnce{true};
        worker.onProgress = [&](int percent, float)
        {
            if (percent < 100 && pauseOnce.exchange(false))
            {
                worker.pause();
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    paused = true;
                }
                condition.notify_one();
            }
        };
        auto pausing = videoJob(dir.file("paused.mkv"), "mpeg4");
        worker.startJob(pausing);
        {
            std::unique_lock<std::mutex> lock(mutex);
            require(condition.wait_for(lock, std::chrono::seconds(5),
                        [&]
                        {
                            return paused;
                        }),
                "Pause not reached");
        }
        require(!worker.wait(50), "Pause did not suspend encoding");
        worker.cancel();
        require(worker.wait(5000) && worker.result() == Worker::Cancelled,
            "Cancel did not wake paused worker");
        worker.startJob(pausing, true);
        require(!worker.wait(50), "Initially paused job ran");
        worker.resume();
        require(
            worker.wait(5000) && worker.result() == Worker::Success && frames(pausing.output) == 50,
            "Resume/reuse failed");
        std::cout << "PASS: pause, resume, cancel, initially paused job\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
