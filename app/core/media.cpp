// SPDX-License-Identifier: GPL-3.0-or-later
#include "media.h"
#include "hardware_device.h"
#include "probing.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <map>
#include <mutex>
#include <stdexcept>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace cine
{
namespace
{
void check(int result, const char *operation)
{
    if (result >= 0)
        return;
    char error[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(result, error, sizeof(error));
    throw std::runtime_error(std::string(operation) + ": " + error);
}

template <class T> T *allocated(T *p)
{
    if (!p)
        throw std::bad_alloc();
    return p;
}

struct Input
{
    AVFormatContext *ptr = allocated(avformat_alloc_context());
    const std::atomic<bool> *cancelled;
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(30);

    explicit Input(const std::atomic<bool> *cancelled) : cancelled(cancelled)
    {
        ptr->interrupt_callback = {[](void *opaque)
            {
                auto &self = *static_cast<Input *>(opaque);
                return int((self.cancelled && self.cancelled->load()) ||
                           std::chrono::steady_clock::now() > self.deadline);
            },
            this};
    }

    void open(const std::string &path)
    {
        configureInputProbing(ptr);
        check(avformat_open_input(&ptr, path.c_str(), nullptr, nullptr), "Open media");
        check(avformat_find_stream_info(ptr, nullptr), "Read media streams");
    }

    ~Input()
    {
        avformat_close_input(&ptr);
    }
};

struct Codec
{
    AVCodecContext *ptr;

    ~Codec()
    {
        avcodec_free_context(&ptr);
    }
};

struct Frame
{
    AVFrame *ptr = allocated(av_frame_alloc());

    ~Frame()
    {
        av_frame_free(&ptr);
    }
};

struct Packet
{
    AVPacket *ptr = allocated(av_packet_alloc());

    ~Packet()
    {
        av_packet_free(&ptr);
    }
};

std::string tag(AVDictionary *metadata, const char *name)
{
    const auto *entry = av_dict_get(metadata, name, nullptr, 0);
    return entry ? entry->value : "";
}
} // namespace

MediaInfo probe(const std::string &path, const std::atomic<bool> *cancelled)
{
    Input input(cancelled);
    input.open(path);
    MediaInfo info;
    info.format =
        input.ptr->iformat->long_name ? input.ptr->iformat->long_name : input.ptr->iformat->name;
    if (input.ptr->duration != AV_NOPTS_VALUE)
        info.duration = double(input.ptr->duration) / AV_TIME_BASE;
    const AVDictionaryEntry *entry = nullptr;
    while ((entry = av_dict_get(input.ptr->metadata, "", entry, AV_DICT_IGNORE_SUFFIX)))
        info.metadata[entry->key] = entry->value;
    int video = 0, audio = 0, subtitle = 0;
    for (unsigned n = 0; n < input.ptr->nb_streams; ++n)
    {
        auto *stream = input.ptr->streams[n];
        auto *params = stream->codecpar;
        Track track;
        switch (params->codec_type)
        {
            case AVMEDIA_TYPE_VIDEO:
                track.type = Job::MediaType::Video;
                track.ordinal = video++;
                break;
            case AVMEDIA_TYPE_AUDIO:
                track.type = Job::MediaType::Audio;
                track.ordinal = audio++;
                break;
            case AVMEDIA_TYPE_SUBTITLE:
                track.type = Job::MediaType::Subtitle;
                track.ordinal = subtitle++;
                break;
            default:
                continue;
        }
        track.index = int(n);
        track.codec = avcodec_get_name(params->codec_id);
        if (track.type == Job::MediaType::Video)
            if (const auto *format = av_get_pix_fmt_name(static_cast<AVPixelFormat>(params->format)))
                track.pixelFormat = format;
        track.title = tag(stream->metadata, "title");
        track.language = tag(stream->metadata, "language");
        track.width = params->width;
        track.height = params->height;
        track.channels = params->ch_layout.nb_channels;
        track.sampleRate = params->sample_rate;
        auto fps = av_guess_frame_rate(input.ptr, stream, nullptr);
        track.fps = fps.num && fps.den ? av_q2d(fps) : 0;
        track.disposition = stream->disposition;
        info.tracks.push_back(track);
    }
    info.sourceVideoFormat = cine::sourceVideoFormat(info);
    return info;
}

void validateExternalTracks(const MediaInfo &info)
{
    if (std::none_of(info.tracks.begin(), info.tracks.end(),
            [](const auto &track) { return track.type != Job::MediaType::Video; }))
        throw std::runtime_error("This file contains no audio or subtitle tracks.");
}

std::string videoCodecName(const std::string &codec)
{
    static const std::map<std::string, std::string> names = {{"h264", "H.264/AVC"},
        {"hevc", "H.265/HEVC"}, {"av1", "AV1"}, {"vp9", "VP9"}, {"vp8", "VP8"}, {"mpeg4", "MPEG-4"},
        {"mpeg2video", "MPEG-2"}, {"mpeg1video", "MPEG-1"}, {"prores", "ProRes"},
        {"dnxhd", "DNxHD/HR"}, {"mjpeg", "Motion JPEG"}, {"ffv1", "FFV1"},
        {"rawvideo", "Raw video"}};
    const auto name = names.find(codec);
    return name == names.end() ? codec : name->second;
}

const Track *primaryVideoTrack(const MediaInfo &info)
{
    const Track *video = nullptr;
    for (const auto &track : info.tracks)
    {
        if (track.type != Job::MediaType::Video ||
            (track.disposition & AV_DISPOSITION_ATTACHED_PIC))
            continue;
        if (!video || (track.disposition & AV_DISPOSITION_DEFAULT))
            video = &track;
        if (track.disposition & AV_DISPOSITION_DEFAULT)
            break;
    }
    return video;
}

std::string sourceVideoFormat(const MediaInfo &info)
{
    const auto *video = primaryVideoTrack(info);
    if (!video)
        return info.tracks.empty() ? "—" : "No video";
    auto text = videoCodecName(video->codec);
    const auto *format = av_pix_fmt_desc_get(av_get_pix_fmt(video->pixelFormat.c_str()));
    if (!format || format->nb_components == 0)
        return text;
    const int depth = format->comp[0].depth;
    bool uniformDepth = true;
    for (int n = 1; n < format->nb_components; ++n)
        uniformDepth = uniformDepth && format->comp[n].depth == depth;
    if (!uniformDepth ||
        (format->flags & (AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_HWACCEL)))
        return text + " " + video->pixelFormat;
    if (format->flags & AV_PIX_FMT_FLAG_RGB)
        text += " RGB";
    else if (format->nb_components < 3)
        text += " Grayscale";
    else
    {
        const auto chroma = std::to_string(4 >> format->log2_chroma_w);
        text += " 4:" + chroma + ":" + (format->log2_chroma_h ? "0" : chroma);
    }
    text += " " + std::to_string(depth) + " bit";
    if (format->flags & AV_PIX_FMT_FLAG_FLOAT)
        text += " float";
    if (format->flags & AV_PIX_FMT_FLAG_ALPHA)
        text += " + alpha";
    return text;
}

Image thumbnail(const std::string &path, double seconds, int width, bool keyframesOnly,
    const std::atomic<bool> *cancelled)
{
    if (width < 1 || width > 16384 || !std::isfinite(seconds))
        throw std::runtime_error("Invalid thumbnail size or position");
    Input input(cancelled);
    input.open(path);
    const AVCodec *codec = nullptr;
    const int index = av_find_best_stream(input.ptr, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    check(index, "Find thumbnail video stream");
    Codec decoder{allocated(avcodec_alloc_context3(codec))};
    check(avcodec_parameters_to_context(decoder.ptr, input.ptr->streams[index]->codecpar),
        "Configure thumbnail decoder");
    if (keyframesOnly)
        decoder.ptr->skip_frame = AVDISCARD_NONKEY;
    check(avcodec_open2(decoder.ptr, codec, nullptr), "Open thumbnail decoder");
    const int64_t origin = input.ptr->start_time == AV_NOPTS_VALUE ? 0 : input.ptr->start_time;
    const int64_t target = origin + llround(std::max(0.0, seconds) * AV_TIME_BASE);
    if (seconds > 0)
        check(avformat_seek_file(input.ptr, -1, INT64_MIN, target, target, 0), "Seek thumbnail");
    Frame frame;
    Packet packet;
    Image image;
    bool draining = false;
    while (true)
    {
        if (cancelled && cancelled->load())
            throw std::runtime_error("Thumbnail cancelled");
        int result = avcodec_receive_frame(decoder.ptr, frame.ptr);
        if (result == AVERROR_EOF)
            break;
        if (result == AVERROR(EAGAIN))
        {
            if (draining)
                break;
            do
            {
                av_packet_unref(packet.ptr);
                result = av_read_frame(input.ptr, packet.ptr);
            } while (result >= 0 && packet.ptr->stream_index != index);
            if (result == AVERROR_EOF)
            {
                draining = true;
                check(avcodec_send_packet(decoder.ptr, nullptr), "Flush thumbnail decoder");
            }
            else
            {
                check(result, "Read thumbnail packet");
                check(avcodec_send_packet(decoder.ptr, packet.ptr), "Decode thumbnail packet");
            }
            continue;
        }
        check(result, "Receive thumbnail frame");
        image.width = width;
        image.height = std::max(1, int(av_rescale(width, frame.ptr->height, frame.ptr->width)));
        if (image.height > 16384)
            throw std::runtime_error("Thumbnail is too large");
        image.pixels.resize(size_t(width) * image.height * 3);
        std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scale(
            allocated(sws_getContext(frame.ptr->width, frame.ptr->height,
                static_cast<AVPixelFormat>(frame.ptr->format), width, image.height,
                AV_PIX_FMT_RGB24, SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr)),
            sws_freeContext);
        uint8_t *destination[4] = {image.pixels.data(), nullptr, nullptr, nullptr};
        int lines[4] = {width * 3, 0, 0, 0};
        check(sws_scale(scale.get(), frame.ptr->data, frame.ptr->linesize, 0, frame.ptr->height,
                  destination, lines),
            "Scale thumbnail");
        const int64_t pts = frame.ptr->best_effort_timestamp;
        const bool reached =
            pts == AV_NOPTS_VALUE ||
            av_rescale_q(pts, input.ptr->streams[index]->time_base, AV_TIME_BASE_Q) >= target;
        av_frame_unref(frame.ptr);
        if (reached)
            break;
    }
    if (image.pixels.empty())
        throw std::runtime_error("No decoded video frame");
    return image;
}

Image queueThumbnail(const std::string &path, const MediaInfo &info,
    const std::atomic<bool> *cancelled)
{
    for (const auto &track : info.tracks)
    {
        if (track.type != Job::MediaType::Video || track.width <= 0 || track.height <= 0 ||
            (track.disposition & AV_DISPOSITION_ATTACHED_PIC))
            continue;
        const int width = std::clamp(int(int64_t{96} * track.width / track.height), 1, 144);
        try
        {
            return thumbnail(path, info.duration / 2, width, false, cancelled);
        }
        catch (const std::runtime_error &)
        {
            if (info.duration > 0 && !(cancelled && cancelled->load()))
                try
                {
                    return thumbnail(path, 0, width, false, cancelled);
                }
                catch (const std::runtime_error &)
                {
                }
            return {};
        }
    }
    return {};
}

void savePng(const Image &image, const std::string &path)
{
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() != size_t(image.width) * image.height * 3)
        throw std::runtime_error("Invalid thumbnail image");
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!codec)
        throw std::runtime_error("PNG encoder unavailable");
    Codec encoder{allocated(avcodec_alloc_context3(codec))};
    encoder.ptr->width = image.width;
    encoder.ptr->height = image.height;
    encoder.ptr->pix_fmt = AV_PIX_FMT_RGB24;
    encoder.ptr->time_base = {1, 1};
    check(avcodec_open2(encoder.ptr, codec, nullptr), "Open PNG encoder");
    Frame frame;
    frame.ptr->format = AV_PIX_FMT_RGB24;
    frame.ptr->width = image.width;
    frame.ptr->height = image.height;
    check(av_frame_get_buffer(frame.ptr, 32), "Allocate PNG frame");
    for (int y = 0; y < image.height; ++y)
        std::memcpy(frame.ptr->data[0] + y * frame.ptr->linesize[0],
            image.pixels.data() + size_t(y) * image.width * 3, image.width * 3);
    check(avcodec_send_frame(encoder.ptr, frame.ptr), "Encode PNG");
    Packet packet;
    check(avcodec_receive_packet(encoder.ptr, packet.ptr), "Receive PNG");
    std::ofstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char *>(packet.ptr->data), packet.ptr->size);
    file.close();
    if (!file)
        throw std::runtime_error("Cannot save thumbnail");
}

bool encoderAvailable(const std::string &name)
{
    return avcodec_find_encoder_by_name(name.c_str()) != nullptr;
}

std::vector<std::string> encoderPixelFormats(const std::string &name)
{
    const auto *codec = avcodec_find_encoder_by_name(name.c_str());
    if (!codec)
        return {};
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *configs = nullptr;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0,
            &configs, nullptr) < 0)
        return {};
    const auto *formats = static_cast<const AVPixelFormat *>(configs);
#else
    const auto *formats = codec->pix_fmts;
#endif
    std::vector<std::string> result;
    if (formats)
        for (const auto *format = formats; *format != AV_PIX_FMT_NONE; ++format)
            if (const auto *name = av_get_pix_fmt_name(*format))
                result.emplace_back(name);
    return result;
}

std::string videoEncoderUnavailableReason(const Job::StreamOptions &video)
{
    if (video.mode != Job::StreamMode::Encode)
        return {};
    if (!encoderAvailable(video.codec))
        return "Encoder is not installed: " + video.codec;
#ifdef __linux__
    const auto hardware = hardwareEncoderDeviceType(video.codec);
    if (hardware != AV_HWDEVICE_TYPE_NONE)
    {
        // Preset lists are refreshed frequently. Probe each device only once
        // for the lifetime of the process, rather than once per codec variant.
        static std::mutex probeMutex;
        static std::map<std::pair<AVHWDeviceType, std::string>, std::string> reasons;
        const auto *device = hardwareEncoderDeviceName(hardware);
        const auto key = std::make_pair(hardware, std::string(device ? device : ""));
        std::lock_guard<std::mutex> lock(probeMutex);
        auto [entry, inserted] = reasons.try_emplace(key);
        if (inserted)
        {
            AVBufferRef *context = nullptr;
            const int result = av_hwdevice_ctx_create(&context, hardware, device, nullptr, 0);
            av_buffer_unref(&context);
            if (result < 0)
            {
                char detail[AV_ERROR_MAX_STRING_SIZE]{};
                av_strerror(result, detail, sizeof(detail));
                entry->second = hardwareEncoderDeviceOperation(hardware, device) + ": " + detail;
            }
        }
        if (!entry->second.empty())
            return entry->second;
    }
#endif
    if (video.codec == "av1_nvenc")
    {
        static const bool available = []
        {
            const auto *codec = avcodec_find_encoder_by_name("av1_nvenc");
            auto *context = avcodec_alloc_context3(codec);
            if (!context)
                return false;
            context->width = 256;
            context->height = 144;
            context->pix_fmt = AV_PIX_FMT_P010LE;
            context->time_base = {1, 25};
            context->framerate = {25, 1};
            const int result = avcodec_open2(context, codec, nullptr);
            avcodec_free_context(&context);
            return result >= 0;
        }();
        if (!available)
            return "AV1 NVENC requires a compatible NVIDIA GPU and driver.";
    }
    if (video.pixelFormat.empty())
        return {};
    const auto formats = encoderPixelFormats(video.codec);
    if (formats.empty() || std::find(formats.begin(), formats.end(), video.pixelFormat) != formats.end())
        return {};
    std::string message = video.codec + " does not support " + video.pixelFormat +
                          " in this FFmpeg build. Supported pixel formats: ";
    for (const auto &format : formats)
        message += (format == formats.front() ? "" : ", ") + format;
    return message;
}
} // namespace cine
