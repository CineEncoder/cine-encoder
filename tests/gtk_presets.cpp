// SPDX-License-Identifier: GPL-3.0-or-later
#include "gtk/presets.h"
#include "gtk/timecode.h"
#include "core/media.h"
#include "core/encoding_choices.h"
#include "core/worker.h"
#include <glib.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavutil/mastering_display_metadata.h>
}
namespace fs = std::filesystem;

void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

struct Media
{
    AVFormatContext *context = nullptr;

    explicit Media(const std::string &path)
    {
        require(avformat_open_input(&context, path.c_str(), nullptr, nullptr) >= 0,
            "Cannot open encoded output");
        require(avformat_find_stream_info(context, nullptr) >= 0, "Cannot inspect encoded output");
    }

    ~Media()
    {
        avformat_close_input(&context);
    }
};

void verifyHdr(const std::string &path)
{
    Media media(path);
    const AVCodec *codec = nullptr;
    const int index = av_find_best_stream(media.context, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    require(index >= 0, "HDR video missing");
    auto freeCodec = [](AVCodecContext *p)
    {
        avcodec_free_context(&p);
    };
    std::unique_ptr<AVCodecContext, decltype(freeCodec)> decoder(
        avcodec_alloc_context3(codec), freeCodec);
    require(
        avcodec_parameters_to_context(decoder.get(), media.context->streams[index]->codecpar) >= 0,
        "HDR decoder parameters failed");
    require(avcodec_open2(decoder.get(), codec, nullptr) >= 0, "HDR decoder failed");
    auto freeFrame = [](AVFrame *p)
    {
        av_frame_free(&p);
    };
    auto freePacket = [](AVPacket *p)
    {
        av_packet_free(&p);
    };
    std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(), freeFrame);
    std::unique_ptr<AVPacket, decltype(freePacket)> packet(av_packet_alloc(), freePacket);
    bool draining = false;
    for (;;)
    {
        const int status = avcodec_receive_frame(decoder.get(), frame.get());
        if (status >= 0)
            break;
        require(status == AVERROR(EAGAIN) && !draining, "Cannot decode HDR frame");
        int read;
        do
        {
            av_packet_unref(packet.get());
            read = av_read_frame(media.context, packet.get());
        } while (read >= 0 && packet->stream_index != index);
        draining = read == AVERROR_EOF;
        require(draining || read >= 0, "Cannot read HDR packet");
        require(avcodec_send_packet(decoder.get(), draining ? nullptr : packet.get()) >= 0,
            "Cannot send HDR packet");
    }
    const auto *display =
        av_frame_get_side_data(frame.get(), AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    const auto *light = av_frame_get_side_data(frame.get(), AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    require(display && light, "Saved HDR preset lost mastering metadata");
    const auto *md = reinterpret_cast<const AVMasteringDisplayMetadata *>(display->data);
    const auto *cl = reinterpret_cast<const AVContentLightMetadata *>(light->data);
    require(std::abs(av_q2d(md->max_luminance) - 1000) < 0.001 &&
                std::abs(av_q2d(md->min_luminance) - 0.005) < 0.0001,
        "Wrong HDR luminance");
    require(std::abs(av_q2d(md->display_primaries[0][0]) - 0.68) < 0.0001 && cl->MaxCLL == 1000 &&
                cl->MaxFALL == 400,
        "Wrong HDR primaries/light levels");
}

int main()
{
    gchar *temporary = g_dir_make_tmp("cine-preset-test-XXXXXX", nullptr);
    if (!temporary)
        return 1;
    const fs::path directory(temporary);
    g_free(temporary);
    int result = 0;
    try
    {
        const auto ini = (directory / "settings.ini").u8string();
        cine::gtk::WorkspaceState workspace;
        workspace.mediaDirectory = (directory / fs::u8path("Видео")).u8string();
        workspace.selectedPreset = "system:ProRes HQ";
        workspace.geometry = {-1600, 40, 1280, 800, true};
        std::ofstream(ini) << "[Workspace]\nwindowX=-1600\nwindowY=40\n";
        workspace.save(ini);
        cine::gtk::Settings{}.save(ini);
        cine::gtk::WorkspaceState savedWorkspace;
        savedWorkspace.load(ini);
        auto expectedGeometry = workspace.geometry;
        expectedGeometry.x = expectedGeometry.y = 0;
        std::ifstream input(ini);
        const std::string iniText{std::istreambuf_iterator<char>(input), {}};
        require(iniText.find("windowX") == std::string::npos &&
                    iniText.find("windowY") == std::string::npos,
            "GTK still saves window coordinates");
        require(savedWorkspace.geometry.values() == expectedGeometry.values() &&
                    savedWorkspace.selectedPreset == workspace.selectedPreset &&
                    savedWorkspace.mediaDirectory == workspace.mediaDirectory,
            "GTK window geometry or workspace state did not survive saving settings");
        double seconds = 0;
        require(cine::gtk::parseTimecode("01:02:03.456", seconds) &&
                    std::abs(seconds - 3723.456) < 0.0001,
            "Cannot parse timecode");
        require(cine::gtk::timecode(seconds) == "01:02:03.456", "Timecode formatting failed");
        for (const auto *text : {"nan", "inf", "-1", "1:60", "00:10:99", "0:0:0:0", "1:", "abc"})
            require(!cine::gtk::parseTimecode(text, seconds), "Invalid timecode accepted");
        const auto video = (directory / "input.y4m").u8string();
        {
            std::ofstream file(video, std::ios::binary);
            file << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
            for (int n = 0; n < 50; ++n)
                file << "FRAME\n"
                     << std::string(160 * 90, char(60 + n * 2))
                     << std::string(160 * 90 / 2, char(128));
        }
        auto execute = [&](cine::Job &job)
        {
            cine::Worker worker;
            worker.startJob(job);
            if (!worker.wait(20000) || worker.result() != cine::Worker::Success)
                throw std::runtime_error(job.video.codec + ": " + worker.errorString());
        };
        for (size_t i = 0; i < cine::gtk::codecs().size(); ++i)
        {
            const auto &preset = cine::gtk::codecs()[i];
            const auto &codec = preset.video.codec;
            if (preset.video.mode == cine::Job::StreamMode::Copy ||
                codec.find("_qsv") != std::string::npos ||
                codec.find("_nvenc") != std::string::npos ||
                codec.find("_vaapi") != std::string::npos || !cine::codecUnavailableReason(int(i)).empty())
                continue;
            cine::gtk::Settings settings;
            settings.codec = int(i);
            settings.duration = 0.12;
            if (codec == "libx265")
            {
                settings.speed = "ultrafast";
                settings.videoOptions = "x265-params=pools=1:frame-threads=1";
            }
            if (codec == "libsvtav1")
            {
                settings.speed = "12";
                settings.videoOptions = "svtav1-params=lp=2";
            }
            if (codec == "dnxhd")
            {
                settings.width = 256;
                settings.height = 128;
            }
            cine::Job job;
            job.inputs.emplace_back(video);
            job.streams = {{0, cine::Job::MediaType::Video, 0}};
            job.format = "null";
            settings.apply(job);
            execute(job);
        }
        const auto audio = (directory / "audio.wav").u8string();
        {
            std::ofstream wav(audio, std::ios::binary);
            auto little = [&](uint32_t value, int bytes)
            {
                for (int i = 0; i < bytes; ++i)
                    wav.put(char(value >> (8 * i)));
            };
            wav << "RIFF";
            little(36 + 4800 * 4, 4);
            wav << "WAVEfmt ";
            little(16, 4);
            little(1, 2);
            little(2, 2);
            little(48000, 4);
            little(48000 * 4, 4);
            little(4, 2);
            little(16, 2);
            wav << "data";
            little(4800 * 4, 4);
            wav << std::string(4800 * 4, '\0');
        }
        for (const std::string codec : {"aac", "libopus", "libmp3lame", "ac3", "eac3", "dca",
                 "flac", "pcm_s16le", "pcm_s24le", "pcm_s32le", "libvorbis"})
        {
            if (!cine::encoderAvailable(codec))
                continue;
            cine::gtk::Settings settings;
            settings.audio = codec;
            if (codec == "dca")
                settings.audioBitrate = 768;
            cine::Job job;
            job.inputs.emplace_back(audio);
            job.streams = {{0, cine::Job::MediaType::Audio, 0}};
            job.format = "null";
            settings.apply(job);
            execute(job);
        }
        // A saved preset must retain the options that determine the actual output.
        cine::gtk::Settings original;
        original.codec = 3;
        original.width = 128;
        original.height = 72;
        original.fps = 15;
        original.title = "Фильм = test; quoted \"title\"";
        original.videoOptions = "threads=1\npreset=ultrafast";
        original.author = "Автор";
        original.performer = "Исполнитель";
        original.year = "2026";
        original.description = "Description";
        original.level = "3.1";
        original.squarePixels = true;
        original.colorPrimaries = "bt709";
        original.colorTransfer = "bt709";
        original.colorSpace = "bt709";
        original.colorRange = "tv";
        original.save((directory / "presets.xml").u8string(), "Тест");
        cine::gtk::Settings restored;
        restored.load((directory / "presets.xml").u8string(), "Тест");
        cine::Job job;
        job.inputs.emplace_back(video);
        job.streams = {{0, cine::Job::MediaType::Video, 0}};
        job.output = (directory / "saved.mkv").u8string();
        restored.apply(job);
        execute(job);
        const auto info = cine::probe(job.output);
        if (info.tracks[0].width != 128 || info.tracks[0].height != 72 ||
            info.metadata.at("title") != original.title)
            throw std::runtime_error("Saved preset did not preserve output settings");
        {
            Media media(job.output);
            const auto *params = media.context->streams[0]->codecpar;
            require(params->level == 31 && params->color_primaries == AVCOL_PRI_BT709 &&
                        params->color_range == AVCOL_RANGE_MPEG,
                "Saved level/color tags lost");
            require(av_dict_get(media.context->metadata, "artist", nullptr, 0) &&
                        std::string(
                            av_dict_get(media.context->metadata, "artist", nullptr, 0)->value) ==
                            original.author,
                "Author metadata lost");
        }
        for (const char *mode : {"bitrate", "cbr", "vbr", "qp"})
        {
            cine::gtk::Settings s;
            s.rateMode = mode;
            s.bitrate = 0.2;
            s.maxRate = 0.3;
            s.bufferSize = 0.6;
            s.speed = "ultrafast";
            cine::Job encoded;
            encoded.inputs.emplace_back(video);
            encoded.streams = {{0, cine::Job::MediaType::Video, 0}};
            encoded.output = (directory / (std::string(mode) + ".mkv")).u8string();
            s.apply(encoded);
            execute(encoded);
            require(
                cine::probe(encoded.output).duration > 1.9, "Rate-control encode was incomplete");
        }
        for (const char *mode : {"simple", "interpolate", "mci", "blend"})
        {
            cine::gtk::Settings s;
            s.fps = 40;
            s.frameRateMode = mode;
            s.speed = "ultrafast";
            s.cropLeft = 8;
            s.cropRight = 8;
            s.cropTop = 4;
            s.cropBottom = 6;
            s.save((directory / "presets.xml").u8string(), mode);
            cine::gtk::Settings loaded;
            loaded.load((directory / "presets.xml").u8string(), mode);
            cine::Job encoded;
            encoded.inputs.emplace_back(video);
            encoded.streams = {{0, cine::Job::MediaType::Video, 0}};
            encoded.output = (directory / (std::string(mode) + ".mkv")).u8string();
            loaded.apply(encoded);
            execute(encoded);
            const auto result = cine::probe(encoded.output);
            require(result.duration > 1.8 && result.tracks[0].fps == 40 &&
                        result.tracks[0].width == 144 && result.tracks[0].height == 80,
                "Saved crop/frame interpolation settings failed");
        }
        if (avfilter_get_by_name("zscale"))
        {
            cine::gtk::Settings s;
            s.colorPrimaries = "bt2020";
            s.colorTransfer = "bt2020-10";
            s.colorSpace = "bt2020nc";
            s.convertPrimaries = s.convertTransfer = s.convertSpace = true;
            s.speed = "ultrafast";
            s.save((directory / "presets.xml").u8string(), "color");
            cine::gtk::Settings loaded;
            loaded.load((directory / "presets.xml").u8string(), "color");
            cine::Job encoded;
            encoded.inputs.emplace_back(job.output);
            encoded.streams = {{0, cine::Job::MediaType::Video, 0}};
            encoded.output = (directory / "color.mkv").u8string();
            loaded.apply(encoded);
            execute(encoded);
            Media media(encoded.output);
            const auto *params = media.context->streams[0]->codecpar;
            require(params->color_primaries == AVCOL_PRI_BT2020 &&
                        params->color_trc == AVCOL_TRC_BT2020_10 &&
                        params->color_space == AVCOL_SPC_BT2020_NCL,
                "Color conversion failed");
        }
        if (cine::encoderAvailable("libx265"))
        {
            cine::gtk::Settings s;
            s.codec = 1;
            s.level = "3.1";
            s.masteringPreset = "display-p3";
            s.maxContentLight = 1000;
            s.maxFrameLight = 400;
            s.colorPrimaries = "bt2020";
            s.colorTransfer = "smpte2084";
            s.colorSpace = "bt2020nc";
            s.speed = "ultrafast";
            s.duration = 0.12;
            s.videoOptions = "x265-params=pools=1:frame-threads=1";
            s.save((directory / "presets.xml").u8string(), "HDR");
            cine::gtk::Settings loaded;
            loaded.load((directory / "presets.xml").u8string(), "HDR");
            cine::Job encoded;
            encoded.inputs.emplace_back(video);
            encoded.streams = {{0, cine::Job::MediaType::Video, 0}};
            encoded.output = (directory / "hdr.mkv").u8string();
            loaded.apply(encoded);
            execute(encoded);
            verifyHdr(encoded.output);
        }
        // Container HDR editing is available with other encoders and stream copy.
        cine::gtk::Settings native;
        native.codec = 3;
        native.masteringPreset = "display-p3";
        native.maxContentLight = 1000;
        native.maxFrameLight = 400;
        native.speed = "ultrafast";
        cine::Job tagged;
        tagged.inputs.emplace_back(video);
        tagged.streams = {{0, cine::Job::MediaType::Video, 0}};
        tagged.output = (directory / "native-hdr.mkv").u8string();
        native.apply(tagged);
        execute(tagged);
        {
            Media media(tagged.output);
            const auto hdr = cine::readHdr(media.context->streams[0]);
            require(hdr.maxLuminance == 1000 && hdr.maxCll == 1000 && hdr.maxFall == 400,
                "GTK HDR metadata still depends on libx265");
        }
        native.codec = 29;
        native.maxContentLight = 2000;
        native.speed.clear();
        cine::Job copied;
        copied.inputs.emplace_back(tagged.output);
        copied.streams = tagged.streams;
        copied.output = (directory / "native-hdr-copy.mkv").u8string();
        native.apply(copied);
        execute(copied);
        {
            Media media(copied.output);
            const auto hdr = cine::readHdr(media.context->streams[0]);
            require(hdr.maxCll == 2000 && hdr.maxFall == 400,
                "GTK HDR edit in stream-copy mode failed");
        }
        std::cout << "PASS: GTK codec presets, rate control, crop, interpolation, color/HDR, saved "
                     "presets and timecodes\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(directory);
    return result;
}
