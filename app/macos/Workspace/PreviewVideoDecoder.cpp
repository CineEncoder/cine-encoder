// SPDX-License-Identifier: GPL-3.0-or-later
#include "PreviewVideoDecoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>
#include <tuple>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

namespace cine::macos
{
bool previewIsAttachedPicture(int disposition)
{
    return (disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
}

namespace
{
void check(int result, const char *operation)
{
    if (result >= 0)
        return;
    char detail[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(result, detail, sizeof(detail));
    throw std::runtime_error(std::string(operation) + ": " + detail);
}

int quarterTurns(const AVStream *stream, const AVFrame *frame)
{
    const uint8_t *data = nullptr;
    std::size_t size = 0;
    if (const auto *side = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX))
    {
        data = side->data;
        size = side->size;
    }
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 30, 100)
    else if (const auto *side = av_packet_side_data_get(stream->codecpar->coded_side_data,
                 stream->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX))
    {
        data = side->data;
        size = side->size;
    }
#endif
#if LIBAVFORMAT_VERSION_MAJOR < 61
    if (!data)
        data = av_stream_get_side_data(stream, AV_PKT_DATA_DISPLAYMATRIX, &size);
#endif
    int32_t matrix[9];
    if (!data || size < sizeof(matrix))
        return 0;
    std::memcpy(matrix, data, sizeof(matrix));
    const double rotation = av_display_rotation_get(matrix);
    if (!std::isfinite(rotation))
        return 0;
    const int turns = int(std::lround(rotation / 90));
    return std::abs(rotation - turns * 90) < 1 ? (turns + 4) % 4 : 0;
}

void rotateFrame(PreviewVideoFrame &frame, int turns)
{
    if (!turns)
        return;
    const int w = frame.width, h = frame.height;
    if (turns % 2)
        std::swap(frame.width, frame.height);
    std::vector<uint8_t> rotated(frame.bgra.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const int dx = turns == 1 ? y : turns == 2 ? w - 1 - x : h - 1 - y;
            const int dy = turns == 1 ? w - 1 - x : turns == 2 ? h - 1 - y : x;
            std::memcpy(rotated.data() + (dy * frame.width + dx) * 4,
                frame.bgra.data() + (y * w + x) * 4, 4);
        }
    frame.bgra.swap(rotated);
}

int scalerMatrix(AVColorSpace space)
{
    switch (space)
    {
        case AVCOL_SPC_BT709: return SWS_CS_ITU709;
        case AVCOL_SPC_FCC: return SWS_CS_FCC;
        case AVCOL_SPC_BT470BG: return SWS_CS_ITU601;
        case AVCOL_SPC_SMPTE170M: return SWS_CS_SMPTE170M;
        case AVCOL_SPC_SMPTE240M: return SWS_CS_SMPTE240M;
        case AVCOL_SPC_BT2020_NCL: return SWS_CS_BT2020;
        default: return SWS_CS_DEFAULT;
    }
}
}

namespace
{
struct Reader
{
    std::shared_ptr<std::atomic_bool> cancelled;
    AVFormatContext *input = nullptr;
    AVCodecContext *codec = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
    AVStream *stream = nullptr;
    double origin = 0, target = 0, next = 0;
    bool draining = false;

    ~Reader()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        avformat_close_input(&input);
    }

    void open(const std::string &path, std::shared_ptr<std::atomic_bool> flag, AVMediaType type)
    {
        cancelled = flag ? std::move(flag) : std::make_shared<std::atomic_bool>(false);
        input = avformat_alloc_context();
        frame = av_frame_alloc();
        packet = av_packet_alloc();
        if (!input || !frame || !packet)
            throw std::bad_alloc();
        input->interrupt_callback = {[](void *opaque) {
            return int(static_cast<Reader *>(opaque)->cancelled->load());
        }, this};
        check(avformat_open_input(&input, path.c_str(), nullptr, nullptr), "Open preview");
        check(avformat_find_stream_info(input, nullptr), "Read preview streams");
        const AVCodec *decoder = nullptr;
        int index = av_find_best_stream(input, type, -1, -1, &decoder, 0);
        if (index == AVERROR_STREAM_NOT_FOUND && type == AVMEDIA_TYPE_AUDIO)
            return;
        check(index, "Select preview stream");
        if (type == AVMEDIA_TYPE_VIDEO && (input->streams[index]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        {
            index = -1;
            // A demuxer can report cover art as its best video stream.
            // Use decodable motion video if the file contains it.
            for (unsigned i = 0; i < input->nb_streams; ++i)
            {
                const auto *candidate = input->streams[i];
                if (candidate->codecpar->codec_type != AVMEDIA_TYPE_VIDEO ||
                    (candidate->disposition & AV_DISPOSITION_ATTACHED_PIC))
                    continue;
                const auto *candidateDecoder = avcodec_find_decoder(candidate->codecpar->codec_id);
                if (candidateDecoder && (index < 0 || (candidate->disposition & AV_DISPOSITION_DEFAULT)))
                {
                    index = int(i);
                    decoder = candidateDecoder;
                    if (candidate->disposition & AV_DISPOSITION_DEFAULT)
                        break;
                }
            }
            if (index < 0)
                throw std::runtime_error("No motion video to preview");
        }
        stream = input->streams[index];
        codec = avcodec_alloc_context3(decoder);
        if (!codec)
            throw std::bad_alloc();
        check(avcodec_parameters_to_context(codec, stream->codecpar), "Configure preview decoder");
        codec->thread_count = type == AVMEDIA_TYPE_VIDEO ? 4 : 1;
        check(avcodec_open2(codec, decoder, nullptr), "Open preview decoder");
        if (input->start_time != AV_NOPTS_VALUE)
            origin = input->start_time / double(AV_TIME_BASE);
    }

    void seek(double seconds)
    {
        const double micros = (seconds + origin) * AV_TIME_BASE;
        if (!std::isfinite(micros) || seconds < 0 || micros >= double(INT64_MAX) || micros <= double(INT64_MIN))
            throw std::invalid_argument("Invalid preview position");
        const auto timestamp = av_rescale_q(std::llround(micros), AV_TIME_BASE_Q, stream->time_base);
        check(av_seek_frame(input, stream->index, timestamp, AVSEEK_FLAG_BACKWARD), "Seek preview");
        avcodec_flush_buffers(codec);
        draining = false;
        target = next = seconds;
    }

    bool interrupted(const std::atomic_bool *superseded) const
    {
        return cancelled->load() || (superseded && superseded->load());
    }

    bool receive(const std::atomic_bool *superseded)
    {
        while (!interrupted(superseded))
        {
            const int status = avcodec_receive_frame(codec, frame);
            if (status == AVERROR_EOF)
                return false;
            if (status != AVERROR(EAGAIN))
            {
                check(status, "Decode preview frame");
                return true;
            }
            if (draining)
                return false;
            int result;
            do
            {
                av_packet_unref(packet);
                result = av_read_frame(input, packet);
            } while (result >= 0 && packet->stream_index != stream->index && !interrupted(superseded));
            if (interrupted(superseded))
                return false;
            if (result == AVERROR_EOF)
                draining = true;
            else
                check(result, "Read preview packet");
            check(avcodec_send_packet(codec, draining ? nullptr : packet), "Send preview packet");
            av_packet_unref(packet);
        }
        return false;
    }

    double timestamp() const
    {
        const auto pts = frame->best_effort_timestamp;
        return pts == AV_NOPTS_VALUE ? next : pts * av_q2d(stream->time_base) - origin;
    }
};
}

struct PreviewVideoDecoder::State : Reader
{
    AVFrame *seekTail = av_frame_alloc();
    std::optional<double> bufferedSeconds;
    double seekTailSeconds = 0, interval = 1.0 / 30;
    SwsContext *scaler = nullptr;
    std::tuple<int, int, int, int, int, int, int> scalerSettings{};

    ~State()
    {
        sws_freeContext(scaler);
        av_frame_free(&seekTail);
    }
};

PreviewVideoDecoder::PreviewVideoDecoder(
    const std::string &path, std::shared_ptr<std::atomic_bool> cancelled)
    : state_(std::make_unique<State>())
{
    auto &s = *state_;
    if (!s.seekTail)
        throw std::bad_alloc();
    s.open(path, std::move(cancelled), AVMEDIA_TYPE_VIDEO);
    const auto rate = av_guess_frame_rate(s.input, s.stream, nullptr);
    if (rate.num > 0 && rate.den > 0)
        s.interval = av_q2d(av_inv_q(rate));
}

PreviewVideoDecoder::~PreviewVideoDecoder() = default;

void PreviewVideoDecoder::seek(double seconds)
{
    auto &s = *state_;
    s.seek(seconds);
    s.bufferedSeconds.reset();
    av_frame_unref(s.seekTail);
}

bool PreviewVideoDecoder::read(PreviewVideoFrame &out, const std::atomic_bool *superseded,
    PreviewFrameSize bounds, double playbackPosition)
{
    auto &s = *state_;
    if (bounds.width < 1 || bounds.height < 1)
        throw std::invalid_argument("Invalid preview surface size");
    const double target = std::max(s.target, playbackPosition);
    while (!s.interrupted(superseded))
    {
        const auto buffered = std::exchange(s.bufferedSeconds, std::nullopt);
        if (buffered)
            av_frame_unref(s.seekTail);
        const bool finalSeekFrame = !buffered && !s.receive(superseded);
        if (finalSeekFrame)
        {
            if (s.interrupted(superseded) || !s.seekTail->buf[0])
                return false;
            av_frame_move_ref(s.frame, s.seekTail);
        }
        double seconds = finalSeekFrame ? s.seekTailSeconds : buffered.value_or(s.timestamp());
        s.next = seconds + s.interval;
        if (!finalSeekFrame && seconds + 0.000001 < target)
        {
            // A seek into the trailing interval should still display the last
            // video frame (in particular when audio runs longer than video).
            av_frame_unref(s.seekTail);
            av_frame_move_ref(s.seekTail, s.frame);
            s.seekTailSeconds = seconds;
            continue;
        }
        AVFrame *frame = s.frame;
        if (playbackPosition > s.target && seconds > playbackPosition + 0.000001 &&
            s.seekTail->buf[0] && s.seekTailSeconds >= s.target)
        {
            // The playhead falls between two timestamps. Present the due frame
            // and keep the future one for the next read (also for variable FPS).
            s.bufferedSeconds = seconds;
            frame = s.seekTail;
            seconds = s.seekTailSeconds;
        }
        else
            av_frame_unref(s.seekTail);
        const int w = frame->width, h = frame->height;
        if (w < 1 || h < 1)
            throw std::runtime_error("Invalid preview dimensions");
        // AppKit displays the decoded bitmap with square pixels. Convert
        // anamorphic frames to their display geometry before applying the cap.
        const auto aspect = av_guess_sample_aspect_ratio(s.input, s.stream, frame);
        const double pixelAspect = aspect.num > 0 && aspect.den > 0 ? av_q2d(aspect) : 1.0;
        const double displayWidth = w * pixelAspect;
        const int turns = quarterTurns(s.stream, frame);
        const int maxWidth = turns % 2 ? bounds.height : bounds.width;
        const int maxHeight = turns % 2 ? bounds.width : bounds.height;
        const double scale = std::min({1.0, maxWidth / displayWidth, maxHeight / double(h)});
        out.width = std::clamp(int(std::lround(displayWidth * scale)), 1, maxWidth);
        out.height = std::clamp(int(std::lround(h * scale)), 1, maxHeight);
        out.seconds = std::max(0.0, seconds);
        s.scaler = sws_getCachedContext(s.scaler, w, h, static_cast<AVPixelFormat>(frame->format),
            out.width, out.height, AV_PIX_FMT_BGRA, w > out.width || h > out.height ? SWS_AREA : SWS_BILINEAR,
            nullptr, nullptr, nullptr);
        if (!s.scaler)
            throw std::runtime_error("Configure preview scaler");
        const auto format = static_cast<AVPixelFormat>(frame->format);
        const auto *description = av_pix_fmt_desc_get(format);
        const auto space = frame->colorspace == AVCOL_SPC_UNSPECIFIED ?
            s.stream->codecpar->color_space : frame->colorspace;
        const auto range = frame->color_range == AVCOL_RANGE_UNSPECIFIED ?
            s.stream->codecpar->color_range : frame->color_range;
        const int matrix = scalerMatrix(space);
        const bool fullRange = range == AVCOL_RANGE_JPEG ||
            (range == AVCOL_RANGE_UNSPECIFIED && description &&
                std::strncmp(description->name, "yuvj", 4) == 0);
        const auto settings = std::make_tuple(w, h, frame->format,
            out.width, out.height, matrix, static_cast<int>(range));
        if (s.scalerSettings != settings && description && description->nb_components >= 3 &&
            !(description->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)))
        {
            const int *coefficients = sws_getCoefficients(matrix);
            check(sws_setColorspaceDetails(s.scaler, coefficients, int(fullRange),
                coefficients, 1, 0, 1 << 16, 1 << 16), "Set preview scaler color settings");
        }
        s.scalerSettings = settings;
        const int stride = out.width * 4;
        out.bgra.resize(std::size_t(stride) * out.height + AV_INPUT_BUFFER_PADDING_SIZE);
        uint8_t *planes[4]{out.bgra.data()};
        const int strides[4]{stride};
        check(sws_scale(s.scaler, frame->data, frame->linesize, 0, h, planes, strides),
            "Scale preview frame");
        out.bgra.resize(std::size_t(stride) * out.height);
        rotateFrame(out, turns);
        return true;
    }
    return false;
}

struct PreviewAudioDecoder::State : Reader
{
    SwrContext *resampler = nullptr;
    AVChannelLayout layout{};
    AVSampleFormat format = AV_SAMPLE_FMT_NONE;
    int rate = 0;
    bool hasAudioClock = false;
    ~State()
    {
        swr_free(&resampler);
        av_channel_layout_uninit(&layout);
    }
};

PreviewAudioDecoder::PreviewAudioDecoder(
    const std::string &path, std::shared_ptr<std::atomic_bool> cancelled)
    : state_(std::make_unique<State>())
{
    state_->open(path, std::move(cancelled), AVMEDIA_TYPE_AUDIO);
}

PreviewAudioDecoder::~PreviewAudioDecoder() = default;

bool PreviewAudioDecoder::available() const
{
    return state_->stream != nullptr;
}

void PreviewAudioDecoder::seek(double seconds)
{
    if (!available())
        return;
    state_->seek(seconds);
    swr_free(&state_->resampler);
    state_->hasAudioClock = false;
}

bool PreviewAudioDecoder::read(PreviewAudioBlock &out, const std::atomic_bool *superseded)
{
    auto &s = *state_;
    while (available() && s.receive(superseded))
    {
        const auto *frame = s.frame;
        const int rate = frame->sample_rate;
        if (rate <= 0 || frame->nb_samples <= 0)
            continue;
        const auto format = static_cast<AVSampleFormat>(frame->format);
        if (!s.resampler || s.rate != rate || s.format != format ||
            av_channel_layout_compare(&s.layout, &frame->ch_layout) != 0)
        {
            swr_free(&s.resampler);
            av_channel_layout_uninit(&s.layout);
            check(av_channel_layout_copy(&s.layout, &frame->ch_layout), "Read preview audio layout");
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            check(swr_alloc_set_opts2(&s.resampler, &stereo, AV_SAMPLE_FMT_S16, rate,
                &s.layout, format, rate, 0, nullptr), "Configure preview audio");
            check(swr_init(s.resampler), "Open preview audio converter");
            s.rate = rate;
            s.format = format;
        }
        double seconds = s.timestamp();
        // Containers such as Matroska round PCM timestamps to whole
        // milliseconds. Keep adjacent blocks contiguous on the sample
        // clock, but preserve discontinuities larger than one stream tick.
        const double tolerance = std::max(av_q2d(s.stream->time_base), 0.5 / rate);
        if (s.hasAudioClock && std::abs(seconds - s.next) <= tolerance)
            seconds = s.next;
        s.next = seconds + frame->nb_samples / double(rate);
        s.hasAudioClock = true;
        const int capacity = swr_get_out_samples(s.resampler, frame->nb_samples);
        check(capacity, "Size preview audio block");
        if (!capacity)
            continue;
        out.stereo.resize(std::size_t(capacity) * 2);
        auto *samples = reinterpret_cast<uint8_t *>(out.stereo.data());
        const int count = swr_convert(s.resampler, &samples, capacity,
            const_cast<const uint8_t **>(frame->extended_data), frame->nb_samples);
        check(count, "Convert preview audio");
        const int skip = int(std::ceil(std::clamp((s.target - seconds) * rate - 1e-6, 0.0, double(count))));
        if (count <= skip)
            continue;
        out.stereo.resize(std::size_t(count) * 2);
        out.stereo.erase(out.stereo.begin(), out.stereo.begin() + std::size_t(skip) * 2);
        out.sampleRate = rate;
        out.seconds = seconds + skip / double(rate);
        return true;
    }
    return false;
}
}
