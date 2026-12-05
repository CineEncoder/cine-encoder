// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/job.h"
#include "core/media.h"
#include "core/worker.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
extern "C"
{
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}
namespace fs = std::filesystem;
using cine::Job;

void require(bool value, const char *message)
{
    if (!value)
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
            const auto candidate =
                fs::temp_directory_path() / ("cine-hdr-test-" + std::to_string(random()));
            if (fs::create_directory(candidate))
            {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("Cannot create HDR test directory");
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

struct Media
{
    AVFormatContext *ptr = nullptr;

    explicit Media(const std::string &path)
    {
        require(
            avformat_open_input(&ptr, path.c_str(), nullptr, nullptr) >= 0, "Cannot open HDR file");
    }

    ~Media()
    {
        avformat_close_input(&ptr);
    }
};

void execute(const Job &job)
{
    cine::Worker worker;
    worker.startJob(job);
    require(worker.wait(30000), "HDR encoding timed out");
    if (worker.result() != cine::Worker::Success)
        throw std::runtime_error(worker.errorString());
}

void verify(const cine::HdrMetadata &actual, const cine::HdrMetadata &expected)
{
    require(actual.chromaticity && actual.minLuminance && actual.maxLuminance && actual.maxCll &&
                actual.maxFall,
        "HDR fields missing");
    for (int i = 0; i < 8; ++i)
        require(std::abs((*actual.chromaticity)[i] - (*expected.chromaticity)[i]) < 0.00002,
            "Wrong HDR chromaticity");
    require(std::abs(*actual.minLuminance - *expected.minLuminance) < 0.0001 &&
                std::abs(*actual.maxLuminance - *expected.maxLuminance) < 0.0001,
        "Wrong HDR luminance");
    require(actual.maxCll == expected.maxCll && actual.maxFall == expected.maxFall,
        "Wrong HDR light levels");
}

void verifyContainer(const std::string &path, const cine::HdrMetadata &expected)
{
    Media media(path);
    // Inspect the container header before find_stream_info can merge bitstream SEI.
    require(media.ptr->nb_streams > 0, "HDR output has no streams");
    verify(cine::readHdr(media.ptr->streams[0]), expected);
}

std::vector<uint8_t> packets(const std::string &path)
{
    Media media(path);
    AVPacket *packet = av_packet_alloc();
    require(packet, "Cannot allocate packet");
    std::vector<uint8_t> result;
    while (av_read_frame(media.ptr, packet) >= 0)
    {
        if (packet->stream_index == 0)
            result.insert(result.end(), packet->data, packet->data + packet->size);
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    return result;
}

void verifyBitstream(const std::string &path, const cine::HdrMetadata &expected)
{
    Media media(path);
    require(avformat_find_stream_info(media.ptr, nullptr) >= 0, "Cannot inspect encoded video");
    const AVCodec *codec = avcodec_find_decoder(media.ptr->streams[0]->codecpar->codec_id);
    auto freeCodec = [](AVCodecContext *p)
    {
        avcodec_free_context(&p);
    };
    std::unique_ptr<AVCodecContext, decltype(freeCodec)> decoder(
        avcodec_alloc_context3(codec), freeCodec);
    require(decoder &&
                avcodec_parameters_to_context(decoder.get(), media.ptr->streams[0]->codecpar) >= 0,
        "Cannot configure decoder");
    // Ignore container metadata: the raw HEVC stream must itself carry HDR SEI.
    require(avcodec_open2(decoder.get(), codec, nullptr) >= 0, "Cannot open decoder");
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
            read = av_read_frame(media.ptr, packet.get());
        } while (read >= 0 && packet->stream_index != 0);
        draining = read == AVERROR_EOF;
        require(draining || read >= 0, "Cannot read HDR packet");
        require(avcodec_send_packet(decoder.get(), draining ? nullptr : packet.get()) >= 0,
            "Cannot send HDR packet");
    }
    verify(cine::readHdr(frame.get()), expected);
}

int main()
{
    try
    {
        TempDir dir;
        const auto input = dir.file("исходник.y4m");
        {
            std::ofstream file(fs::u8path(input), std::ios::binary);
            file << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
            for (int i = 0; i < 12; ++i)
                file << "FRAME\n"
                     << std::string(160 * 90, char(40 + i * 5))
                     << std::string(160 * 90 / 2, char(128));
        }
        const auto hdr = cine::HdrMetadata::fromX265(
            "G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50)", "1000,400");
        Job job;
        job.inputs.emplace_back(input);
        job.streams = {{0, Job::MediaType::Video, 0}};
        job.video = Job::StreamOptions("mpeg4", "yuv420p", {{"b", "200000"}});
        job.video.hdr = hdr;
        job.output = dir.file("container.mkv");
        execute(job);
        verifyContainer(job.output, hdr);
        const auto original = job.output;
        Job remux;
        remux.inputs.emplace_back(original);
        remux.streams = job.streams;
        remux.video.hdr.maxLuminance = 2000;
        remux.video.hdr.maxCll = 1800;
        remux.video.hdr.maxFall = 600;
        remux.output = dir.file("edited.mkv");
        execute(remux);
        auto edited = hdr;
        edited.overlay(remux.video.hdr);
        verifyContainer(remux.output, edited);
        require(packets(original) == packets(remux.output),
            "HDR edit changed compressed video packets");
        verifyContainer(original, hdr);
        const Job::StreamOptions hevcEncoder("libx265", "yuv420p10le",
            {{"preset", "ultrafast"}, {"x265-params", "pools=1:frame-threads=1"}});
        if (const auto unavailable = cine::videoEncoderUnavailableReason(hevcEncoder); unavailable.empty())
        {
            Job hevc;
            hevc.inputs.emplace_back(original);
            hevc.streams = job.streams;
            hevc.video = hevcEncoder;
            hevc.video.options["color_primaries"] = "bt2020";
            hevc.video.options["color_trc"] = "smpte2084";
            hevc.video.options["colorspace"] = "bt2020nc";
            hevc.output = dir.file("hevc.mp4");
            execute(hevc);
            verifyContainer(hevc.output, hdr);
            // Remux to an elementary stream so the decoder cannot read container HDR.
            Job raw;
            raw.inputs.emplace_back(hevc.output);
            raw.streams = job.streams;
            raw.output = dir.file("video.hevc");
            execute(raw);
            verifyBitstream(raw.output, hdr);
            Job copy;
            copy.inputs.emplace_back(hevc.output);
            copy.streams = job.streams;
            copy.output = dir.file("roundtrip.mkv");
            execute(copy);
            verifyContainer(copy.output, hdr);
            hevc.video.hdr.maxLuminance = 2000;
            hevc.video.hdr.maxCll = 1800;
            hevc.video.hdr.maxFall = 600;
            hevc.video.pass = Job::Pass::First;
            hevc.video.options["b"] = "200000";
            hevc.passLogPrefix = dir.file("stats");
            hevc.format = "null";
            hevc.output.clear();
            execute(hevc);
            hevc.video.pass = Job::Pass::Second;
            hevc.format.clear();
            hevc.output = dir.file("two-pass.mkv");
            execute(hevc);
            verifyContainer(hevc.output, edited);
            raw.inputs[0].path = hevc.output;
            raw.output = dir.file("two-pass.hevc");
            execute(raw);
            verifyBitstream(raw.output, edited);
            std::cout << "PASS: 10-bit HEVC SEI, MP4 and two-pass HDR\n";
        }
        else
            std::cout << "SKIP: 10-bit HEVC HDR: " << unavailable << '\n';
        for (const char *display : {"bad", "G(1,2)B(3,4)R(90000,6)WP(7,8)L(100,200)"})
        {
            bool rejected = false;
            try
            {
                cine::HdrMetadata::fromX265(display, "1000,400");
            }
            catch (const std::exception &)
            {
                rejected = true;
            }
            require(rejected, "Invalid HDR metadata accepted");
        }
        std::cout << "PASS: native HDR MKV editing without re-encoding, source preservation and validation\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
