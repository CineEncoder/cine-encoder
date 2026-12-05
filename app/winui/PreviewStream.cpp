// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "PreviewStream.h"
#include "core/probing.h"
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <mutex>
#include <utility>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace winrt::CineEncoder::implementation
{
namespace
{
using Windows::Foundation::TimeSpan;
using namespace Windows::Media::Core;
using namespace Windows::Media::MediaProperties;
using Windows::Storage::Streams::Buffer;

constexpr AVRational ticks{1, 10000000};

void require(int code, const char *operation)
{
    if (code >= 0)
        return;
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, message, sizeof(message));
    throw std::runtime_error(std::string(operation) + ": " + message);
}

struct StreamDecoder
{
    std::shared_ptr<std::atomic<bool>> cancelled;
    AVFormatContext *input = nullptr;
    AVCodecContext *codec = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
    SwsContext *scaler = nullptr;
    SwrContext *resampler = nullptr;
    AVStream *stream = nullptr;
    bool draining = false, readStarted = false;
    int width = 0, height = 0, sampleRate = 0;
    int64_t origin = 0, target = 0, nextTimestamp = 0;
    TimeSpan frameDuration{333333};

    ~StreamDecoder()
    {
        swr_free(&resampler);
        sws_freeContext(scaler);
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&input);
    }

    bool open(const std::string &path, AVMediaType kind)
    {
        input = avformat_alloc_context();
        if (!input)
            throw std::bad_alloc();
        input->interrupt_callback = {[](void *opaque)
            {
                return int(static_cast<StreamDecoder *>(opaque)->cancelled->load());
            },
            this};
        cine::configureInputProbing(input);
        require(avformat_open_input(&input, path.c_str(), nullptr, nullptr), "Open preview");
        require(avformat_find_stream_info(input, nullptr), "Read preview streams");
        const AVCodec *decoder = nullptr;
        const int index = av_find_best_stream(input, kind, -1, -1, &decoder, 0);
        if (index == AVERROR_STREAM_NOT_FOUND)
            return false;
        require(index, "Select preview stream");
        stream = input->streams[index];
        if (stream->codecpar->codec_id == AV_CODEC_ID_AV1)
        {
            decoder = avcodec_find_decoder_by_name("libdav1d");
            if (!decoder)
                decoder = avcodec_find_decoder_by_name("libaom-av1");
            if (!decoder)
                throw std::runtime_error("This FFmpeg build has no software AV1 decoder for preview.");
        }
        codec = avcodec_alloc_context3(decoder);
        frame = av_frame_alloc();
        packet = av_packet_alloc();
        if (!codec || !frame || !packet)
            throw std::bad_alloc();
        require(
            avcodec_parameters_to_context(codec, stream->codecpar), "Configure preview decoder");
        codec->thread_count = 4;
        require(avcodec_open2(codec, decoder, nullptr), "Open preview decoder");
        if (input->start_time != AV_NOPTS_VALUE)
            origin = av_rescale_q(input->start_time, AV_TIME_BASE_Q, ticks);
        if (kind == AVMEDIA_TYPE_VIDEO)
        {
            if (codec->width < 1 || codec->height < 1)
                throw std::runtime_error("Invalid preview dimensions");
            const double scale = std::min({1.0, 960.0 / codec->width, 540.0 / codec->height});
            width = std::max(2, int(codec->width * scale) & ~1);
            height = std::max(2, int(codec->height * scale) & ~1);
            const auto rate = av_guess_frame_rate(input, stream, nullptr);
            if (rate.num > 0 && rate.den > 0)
                frameDuration = TimeSpan{av_rescale_q(1, av_inv_q(rate), ticks)};
        }
        else
            sampleRate = codec->sample_rate;
        return true;
    }

    void seek(TimeSpan position)
    {
        if (!readStarted && position.count() == 0)
            return;
        const auto timestamp = av_rescale_q(position.count() + origin, ticks, stream->time_base);
        require(
            av_seek_frame(input, stream->index, timestamp, AVSEEK_FLAG_BACKWARD), "Seek preview");
        avcodec_flush_buffers(codec);
        swr_free(&resampler);
        draining = false;
        target = nextTimestamp = position.count();
    }

    bool readFrame()
    {
        readStarted = true;
        av_frame_unref(frame);
        while (!cancelled->load())
        {
            const int result = avcodec_receive_frame(codec, frame);
            if (result == AVERROR_EOF)
                return false;
            if (result != AVERROR(EAGAIN))
            {
                require(result, "Decode preview frame");
                return true;
            }
            if (draining)
                return false;
            int read;
            do
            {
                av_packet_unref(packet);
                read = av_read_frame(input, packet);
            } while (read >= 0 && packet->stream_index != stream->index);
            if (read == AVERROR_EOF)
            {
                draining = true;
                require(avcodec_send_packet(codec, nullptr), "Flush preview decoder");
            }
            else
            {
                require(read, "Read preview packet");
                require(avcodec_send_packet(codec, packet), "Send preview packet");
            }
        }
        return false;
    }

    MediaStreamSample sample()
    {
        while (readFrame())
        {
            const auto pts = frame->best_effort_timestamp;
            const auto timestamp = pts == AV_NOPTS_VALUE
                                       ? nextTimestamp
                                       : av_rescale_q(pts, stream->time_base, ticks) - origin;
            auto duration = width
                                ? frameDuration
                                : TimeSpan{av_rescale_q(frame->nb_samples, {1, sampleRate}, ticks)};
#if LIBAVUTIL_VERSION_MAJOR >= 58
            if (width && frame->duration > 0)
                duration = TimeSpan{av_rescale_q(frame->duration, stream->time_base, ticks)};
#endif
            nextTimestamp = timestamp + duration.count();
            if (timestamp < target)
                continue;

            Buffer buffer{nullptr};
            if (width)
            {
                const auto size = uint32_t(width * height * 3 / 2);
                buffer = Buffer(size);
                scaler = sws_getCachedContext(scaler, frame->width, frame->height,
                    static_cast<AVPixelFormat>(frame->format), width, height, AV_PIX_FMT_NV12,
                    SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
                if (!scaler)
                    throw std::bad_alloc();
                auto *pixels = buffer.data();
                uint8_t *planes[] = {pixels, pixels + width * height, nullptr, nullptr};
                int strides[] = {width, width, 0, 0};
                require(sws_scale(scaler, frame->data, frame->linesize, 0, frame->height, planes,
                            strides),
                    "Scale preview frame");
                buffer.Length(size);
            }
            else
            {
                if (!resampler)
                {
                    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                    require(swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_S16, sampleRate,
                                &frame->ch_layout, static_cast<AVSampleFormat>(frame->format),
                                frame->sample_rate, 0, nullptr),
                        "Configure preview audio");
                    require(swr_init(resampler), "Open preview audio converter");
                }
                const int capacity = swr_get_out_samples(resampler, frame->nb_samples);
                require(capacity, "Size preview audio sample");
                buffer = Buffer(uint32_t(capacity * 4));
                auto *samples = buffer.data();
                const int count = swr_convert(resampler, &samples, capacity,
                    const_cast<const uint8_t **>(frame->extended_data), frame->nb_samples);
                require(count, "Convert preview audio");
                if (!count)
                    continue;
                buffer.Length(uint32_t(count * 4));
            }
            auto result = MediaStreamSample::CreateFromBuffer(buffer, TimeSpan{timestamp});
            result.Duration(duration);
            result.KeyFrame(true);
            return result;
        }
        return nullptr;
    }
};

struct PreviewDecoders
{
    // Separate readers let MediaStreamSource request either track independently.
    StreamDecoder video, audio;
    MediaStreamSample firstVideoSample{nullptr};
    std::mutex mutex;
    std::atomic<unsigned> generation{0};
};

fire_and_forget supplySample(MediaStreamSource source, MediaStreamSourceSampleRequest request,
    std::shared_ptr<PreviewDecoders> decoders)
{
    MediaStreamSourceSampleRequestDeferral deferral{nullptr};
    try
    {
        deferral = request.GetDeferral();
        const auto generation = decoders->generation.load();
        co_await resume_background();
        std::lock_guard<std::mutex> lock(decoders->mutex);
        if (generation == decoders->generation && !decoders->video.cancelled->load())
        {
            auto &decoder = request.StreamDescriptor().try_as<VideoStreamDescriptor>()
                                ? decoders->video
                                : decoders->audio;
            auto sample = &decoder == &decoders->video && decoders->firstVideoSample
                ? std::exchange(decoders->firstVideoSample, nullptr) : decoder.sample();
            if (generation == decoders->generation && !decoders->video.cancelled->load())
                request.Sample(sample);
        }
    }
    catch (...)
    {
        if (!decoders->video.cancelled->load())
            try
            {
                source.NotifyError(MediaStreamSourceErrorStatus::DecodeError);
            }
            catch (...)
            {
            }
    }
    try
    {
        if (deferral)
            deferral.Complete();
    }
    catch (...)
    {
    }
}

fire_and_forget startStream(MediaStreamSource source, MediaStreamSourceStartingRequest request,
    std::shared_ptr<PreviewDecoders> decoders)
{
    MediaStreamSourceStartingRequestDeferral deferral{nullptr};
    try
    {
        const auto position = request.StartPosition();
        if (!position)
            co_return;
        deferral = request.GetDeferral();
        ++decoders->generation;
        co_await resume_background();
        std::lock_guard<std::mutex> lock(decoders->mutex);
        if (!decoders->video.cancelled->load())
        {
            if (!decoders->firstVideoSample || position.Value().count() != 0)
            {
                decoders->firstVideoSample = nullptr;
                decoders->video.seek(position.Value());
            }
            if (decoders->audio.stream)
                decoders->audio.seek(position.Value());
            request.SetActualStartPosition(position.Value());
        }
    }
    catch (...)
    {
        if (!decoders->video.cancelled->load())
            try
            {
                source.NotifyError(MediaStreamSourceErrorStatus::Other);
            }
            catch (...)
            {
            }
    }
    try
    {
        if (deferral)
            deferral.Complete();
    }
    catch (...)
    {
    }
}
} // namespace

Windows::Foundation::IAsyncOperation<MediaSource> openPreviewStream(
    std::string path, std::shared_ptr<std::atomic<bool>> cancelled)
{
    co_await resume_background();
    auto decoders = std::make_shared<PreviewDecoders>();
    auto &video = decoders->video;
    auto &audio = decoders->audio;
    video.cancelled = audio.cancelled = cancelled;
    if (!video.open(path, AVMEDIA_TYPE_VIDEO))
        throw std::runtime_error("No video stream for FFmpeg preview");
    if (video.stream->codecpar->codec_id == AV_CODEC_ID_AV1)
    {
        decoders->firstVideoSample = video.sample();
        if (!decoders->firstVideoSample)
            throw std::runtime_error("No decodable AV1 frame for preview.");
    }
    VideoStreamDescriptor picture(VideoEncodingProperties::CreateUncompressed(
        MediaEncodingSubtypes::Nv12(), video.width, video.height));
    MediaStreamSource source{nullptr};
    if (audio.open(path, AVMEDIA_TYPE_AUDIO))
    {
        AudioStreamDescriptor sound(AudioEncodingProperties::CreatePcm(audio.sampleRate, 2, 16));
        source = MediaStreamSource(picture, sound);
    }
    else
        source = MediaStreamSource(picture);
    if (video.input->duration > 0)
        source.Duration(TimeSpan{av_rescale_q(video.input->duration, AV_TIME_BASE_Q, ticks)});
    source.CanSeek(
        video.input->pb && (video.input->pb->seekable & AVIO_SEEKABLE_NORMAL) &&
        (!audio.stream || (audio.input->pb && (audio.input->pb->seekable & AVIO_SEEKABLE_NORMAL))));
    source.BufferTime(std::chrono::milliseconds(150));
    source.Starting(
        [decoders](auto const &sender, auto const &args)
        {
            startStream(sender, args.Request(), decoders);
        });
    source.SampleRequested(
        [decoders](auto const &sender, auto const &args)
        {
            supplySample(sender, args.Request(), decoders);
        });
    co_return MediaSource::CreateFromMediaStreamSource(source);
}
} // namespace winrt::CineEncoder::implementation
