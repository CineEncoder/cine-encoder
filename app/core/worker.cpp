// SPDX-License-Identifier: GPL-3.0-or-later
#include "worker.h"
#include "hardware_device.h"
#include "media.h"
#include "probing.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <unordered_map>
#include <cstring>
#include <cstdlib>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>
#include <libavutil/avstring.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace cine
{
namespace fs = std::filesystem;

namespace
{
std::string trimmed(const std::string &text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string decimal(double value)
{
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(9) << value;
    return text.str();
}

std::string rational(AVRational value)
{
    return std::to_string(value.num) + "/" + std::to_string(value.den);
}

std::string option(const Job::Options &values, const std::string &key)
{
    const auto found = values.find(key);
    return found == values.end() ? std::string() : found->second;
}

struct LogScope;
std::mutex logMutex;
std::unordered_map<void *, LogScope *> logOwners;
thread_local LogScope *threadLogOwner = nullptr;
void libraryLog(void *context, int level, const char *format, va_list arguments);

struct LogScope
{
    Worker &worker;
    std::vector<void *> contexts;
    std::mutex errorsMutex;
    std::vector<std::string> errors;

    explicit LogScope(Worker &worker) : worker(worker)
    {
        static std::once_flag installed;
        std::call_once(installed,
            []
            {
                av_log_set_callback(libraryLog);
            });
        threadLogOwner = this;
    }

    void add(void *context)
    {
        std::lock_guard<std::mutex> lock(logMutex);
        logOwners[context] = this;
        contexts.push_back(context);
    }

    void write(int level, const std::string &message)
    {
        if (level <= AV_LOG_ERROR)
        {
            std::lock_guard<std::mutex> lock(errorsMutex);
            const std::string text = trimmed(message);
            if (!text.empty() && (errors.empty() || errors.back() != text))
            {
                errors.push_back(text);
                if (errors.size() > 8)
                    errors.erase(errors.begin());
            }
        }
        worker.log(message);
    }

    std::string errorDetails()
    {
        std::lock_guard<std::mutex> lock(errorsMutex);
        std::string result;
        for (const auto &error : errors)
        {
            if (!result.empty())
                result += '\n';
            result += error;
        }
        return result;
    }

    ~LogScope()
    {
        std::lock_guard<std::mutex> lock(logMutex);
        for (void *context : contexts)
            if (logOwners[context] == this)
                logOwners.erase(context);
        threadLogOwner = nullptr;
    }
};

void libraryLog(void *context, int level, const char *format, va_list arguments)
{
    if (level > av_log_get_level())
        return;
    LogScope *owner;
    {
        std::lock_guard<std::mutex> lock(logMutex);
        auto found = logOwners.find(context);
        owner = found == logOwners.end() ? threadLogOwner : found->second;
    }
    if (!owner)
    {
        av_log_default_callback(context, level, format, arguments);
        return;
    }
    char line[4096];
    int prefix = 1;
    av_log_format_line2(context, level, format, arguments, line, sizeof(line), &prefix);
    owner->write(level, std::string(line));
}

void check(int result, const std::string &operation)
{
    if (result >= 0)
        return;
    char message[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(result, message, sizeof(message));
    std::string error = operation + ": " + std::string(message);
    // errno alone loses the actual cause, e.g. an unsupported NVENC API version.
    if (threadLogOwner)
    {
        const std::string details = threadLogOwner->errorDetails();
        if (!details.empty())
            error += '\n' + details;
    }
    throw std::runtime_error(error);
}

template <class T> T *allocated(T *pointer)
{
    if (!pointer)
        throw std::bad_alloc();
    return pointer;
}

struct Dictionary
{
    AVDictionary *ptr = nullptr;

    ~Dictionary()
    {
        av_dict_free(&ptr);
    }

    void set(const std::string &key, const std::string &value)
    {
        check(av_dict_set(&ptr, key.c_str(), value.c_str(), 0), "Set option " + key);
    }

    void set(const Job::Options &values)
    {
        for (auto i = values.cbegin(); i != values.cend(); ++i)
            set(i->first, i->second);
    }

    void verify(const std::string &scope)
    {
        const AVDictionaryEntry *entry = av_dict_get(ptr, "", nullptr, AV_DICT_IGNORE_SUFFIX);
        if (entry)
            throw std::runtime_error((scope + ": unsupported option " + entry->key));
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

struct Frame
{
    AVFrame *ptr = allocated(av_frame_alloc());

    ~Frame()
    {
        av_frame_free(&ptr);
    }
};

struct Input
{
    AVFormatContext *format = nullptr;
    Packet packet;
    bool pending = false;
    bool eof = false;
    int64_t origin = 0; // AV_TIME_BASE units, including container start_time.

    ~Input()
    {
        avformat_close_input(&format);
    }
};

struct Output
{
    AVFormatContext *format = nullptr;

    ~Output()
    {
        if (format)
        {
            if (!(format->oformat->flags & AVFMT_NOFILE))
                avio_closep(&format->pb);
            avformat_free_context(format);
        }
    }
};

struct Stream
{
    int inputIndex = 0;
    AVStream *input = nullptr;
    AVStream *output = nullptr;
    AVCodecContext *decoder = nullptr;
    AVCodecContext *encoder = nullptr;
    AVFilterGraph *graph = nullptr;
    AVFilterContext *source = nullptr;
    AVFilterContext *sink = nullptr;
    AVBufferRef *device = nullptr;
    Job::StreamOptions options;
    HdrMetadata hdr;
    Frame decoded, filtered;
    Packet encoded;
    std::string statsIn;
    std::ofstream statsOut;
    int64_t frames = 0;
    int64_t nextPts = 0;
    bool done = false;

    ~Stream()
    {
        avfilter_graph_free(&graph);
        avcodec_free_context(&decoder);
        avcodec_free_context(&encoder);
        av_buffer_unref(&device);
    }
};

std::string layoutName(const AVChannelLayout &layout)
{
    char name[256];
    check(av_channel_layout_describe(&layout, name, sizeof(name)), "Describe audio layout");
    return std::string(name);
}

const AVPixelFormat *pixelFormats(const AVCodec *codec)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *values = nullptr;
    check(avcodec_get_supported_config(
              nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &values, nullptr),
        "Query pixel formats");
    return static_cast<const AVPixelFormat *>(values);
#else
    return codec->pix_fmts;
#endif
}

const AVSampleFormat *sampleFormats(const AVCodec *codec)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *values = nullptr;
    check(avcodec_get_supported_config(
              nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &values, nullptr),
        "Query audio formats");
    return static_cast<const AVSampleFormat *>(values);
#else
    return codec->sample_fmts;
#endif
}

const int *sampleRates(const AVCodec *codec)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *values = nullptr;
    check(avcodec_get_supported_config(
              nullptr, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &values, nullptr),
        "Query sample rates");
    return static_cast<const int *>(values);
#else
    return codec->supported_samplerates;
#endif
}

const AVRational *frameRates(const AVCodec *codec)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *values = nullptr;
    check(avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_FRAME_RATE, 0, &values, nullptr),
        "Query encoder frame rates");
    return static_cast<const AVRational *>(values);
#else
    return codec->supported_framerates;
#endif
}

// All mutable libav* objects belong to the worker thread. The GUI only touches
// the cancellation flag and the pause condition, never a codec/format context.
class Transcoder
{
public:
    Transcoder(const Job &job, Worker &worker) : job(job), worker(worker), logging(worker)
    {
    }

    void run();

private:
    const Job &job;
    Worker &worker;
    LogScope logging; // Outlives all contexts, including their close-time logs.
    std::vector<std::unique_ptr<Input>> inputs;
    std::vector<std::unique_ptr<Stream>> streams;
    Output output;
    std::chrono::steady_clock::time_point timer;

    int64_t elapsed() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - timer)
            .count();
    }

    int64_t lastProgress = -250;
    double duration = 0;
    double position = 0;

    static int interrupted(void *opaque)
    {
        return static_cast<Worker *>(opaque)->isCancelled();
    }

    void checkpoint()
    {
        if (!worker.checkpoint(&timer))
            throw std::runtime_error("Encoding cancelled");
    }

    void openInputs();
    void addStream(int inputIndex, AVStream *input, const Job::StreamOptions &options);
    void openStreams();
    void configureFilter(Stream &stream, const AVCodec *codec);
    void openEncoder(Stream &stream, const AVCodec *codec);
    void writePacket(Stream &stream, AVPacket *packet, AVRational timeBase);
    void encode(Stream &stream, AVFrame *frame);
    void filter(Stream &stream, AVFrame *frame);
    void decode(Stream &stream, AVPacket *packet);
    void subtitle(Stream &stream, AVPacket *packet);
    void copy(Stream &stream, AVPacket *packet);
    void report(double seconds);
};

void Transcoder::openInputs()
{
    for (const auto &spec : job.inputs)
    {
        checkpoint();
        std::error_code pathError;
        if (fs::equivalent(fs::u8path(spec.path), fs::u8path(job.output), pathError))
            throw std::runtime_error("The output path must differ from every input path");
        inputs.emplace_back(new Input);
        Input &input = *inputs.back();
        input.format = allocated(avformat_alloc_context());
        configureInputProbing(input.format);
        logging.add(input.format);
        input.format->interrupt_callback = {interrupted, &worker};
        Dictionary options;
        options.set(spec.options);
        check(avformat_open_input(&input.format, spec.path.c_str(), nullptr, &options.ptr),
            "Open " + spec.path);
        options.verify("Input");
        check(avformat_find_stream_info(input.format, nullptr), "Read streams from " + spec.path);
        input.origin = input.format->start_time == AV_NOPTS_VALUE ? 0 : input.format->start_time;
        input.origin += llround(spec.start * AV_TIME_BASE);
        if (spec.start > 0)
            check(avformat_seek_file(input.format, -1, INT64_MIN, input.origin, input.origin, 0),
                "Seek " + spec.path);
    }
    duration = job.duration;
    if (duration <= 0 && inputs[0]->format->duration != AV_NOPTS_VALUE)
        duration =
            std::max(0.0, double(inputs[0]->format->duration) / AV_TIME_BASE - job.inputs[0].start);
}

void Transcoder::addStream(int inputIndex, AVStream *input, const Job::StreamOptions &options)
{
    streams.emplace_back(new Stream);
    Stream &stream = *streams.back();
    stream.inputIndex = inputIndex;
    stream.input = input;
    stream.options = options;
    if (input->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
    {
        stream.hdr = readHdr(input);
        stream.hdr.overlay(options.hdr);
        stream.hdr.validate();
    }
    stream.output = allocated(avformat_new_stream(output.format, nullptr));
    stream.output->disposition = input->disposition;
    if (job.copyMetadata)
        av_dict_copy(&stream.output->metadata, input->metadata, 0);
    if (options.mode == Job::StreamMode::Copy)
    {
        check(avcodec_parameters_copy(stream.output->codecpar, input->codecpar),
            "Copy stream parameters");
        stream.output->codecpar->codec_tag = 0;
        stream.output->time_base = input->time_base;
        stream.output->avg_frame_rate = input->avg_frame_rate;
        stream.output->sample_aspect_ratio = input->sample_aspect_ratio;
#if LIBAVFORMAT_VERSION_MAJOR < 61
        // Older libavformat stores HDR/display metadata on AVStream rather
        // than in the codec parameters copied above.
        for (int i = 0; i < input->nb_side_data; ++i)
        {
            const AVPacketSideData &data = input->side_data[i];
            uint8_t *copy = allocated(av_stream_new_side_data(stream.output, data.type, data.size));
            memcpy(copy, data.data, data.size);
        }
#endif
        if (input->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
            setHdr(stream.output, stream.hdr);
        return;
    }
    const AVCodec *decoder = avcodec_find_decoder(input->codecpar->codec_id);
    if (!decoder)
        throw std::runtime_error("Decoder is not available in this FFmpeg build");
    stream.decoder = allocated(avcodec_alloc_context3(decoder));
    logging.add(stream.decoder);
    check(avcodec_parameters_to_context(stream.decoder, input->codecpar), "Configure decoder");
    stream.decoder->pkt_timebase = input->time_base;
    stream.decoder->framerate = av_guess_frame_rate(inputs[inputIndex]->format, input, nullptr);
    check(avcodec_open2(stream.decoder, decoder, nullptr), "Open decoder");
    const std::string name = options.codec;
    const AVCodec *encoder = avcodec_find_encoder_by_name(name.c_str());
    if (!encoder)
        throw std::runtime_error(("Encoder is not available: " + name));
    stream.encoder = allocated(avcodec_alloc_context3(encoder));
    logging.add(stream.encoder);
    stream.encoder->codec_type = input->codecpar->codec_type;
    if (encoder->type == AVMEDIA_TYPE_SUBTITLE)
    {
        stream.encoder->time_base = AVRational{1, 1000};
        if (stream.decoder->subtitle_header_size > 0)
        {
            stream.encoder->subtitle_header = static_cast<uint8_t *>(allocated(
                av_mallocz(stream.decoder->subtitle_header_size + AV_INPUT_BUFFER_PADDING_SIZE)));
            memcpy(stream.encoder->subtitle_header, stream.decoder->subtitle_header,
                stream.decoder->subtitle_header_size);
            stream.encoder->subtitle_header_size = stream.decoder->subtitle_header_size;
        }
    }
    else
    {
        configureFilter(stream, encoder);
    }
    openEncoder(stream, encoder);
}

void Transcoder::configureFilter(Stream &s, const AVCodec *codec)
{
    AVCodecContext *dec = s.decoder;
    AVCodecContext *enc = s.encoder;
    const bool video = dec->codec_type == AVMEDIA_TYPE_VIDEO;
    std::string description = s.options.filter;
    auto append = [&description](const std::string &filter)
    {
        if (!description.empty())
            description += ',';
        description += filter;
    };
    std::string trim = video ? "trim=start=0" : "atrim=start=0";
    if (duration > 0)
        trim += ":end=" + decimal(duration);
    description = description.empty() ? trim : trim + ',' + description;
    std::string args;
    if (video)
    {
        AVRational sar = dec->sample_aspect_ratio;
        if (!sar.num)
            sar = {1, 1};
        AVRational fps = dec->framerate;
        if (!fps.num || !fps.den)
            fps = {25, 1};
        args = "video_size=" + std::to_string(dec->width) + "x" + std::to_string(dec->height) +
               ":pix_fmt=" + std::to_string(dec->pix_fmt) +
               ":time_base=" + rational(s.input->time_base) + ":pixel_aspect=" + rational(sar) +
               ":frame_rate=" + rational(fps);
        AVPixelFormat format = dec->pix_fmt;
        const auto *formats = pixelFormats(codec);
        if (!s.options.pixelFormat.empty())
        {
            format = av_get_pix_fmt(s.options.pixelFormat.c_str());
            if (format == AV_PIX_FMT_NONE)
                throw std::runtime_error("Unknown pixel format");
        }
        else if (formats)
        {
            bool supported = false;
            for (const auto *p = formats; *p != AV_PIX_FMT_NONE; ++p)
                supported |= *p == format;
            if (!supported)
            {
                if (codec->id == AV_CODEC_ID_FFV1)
                    throw std::runtime_error("FFV1 cannot preserve the source pixel format. Select an output pixel format.");
                format = formats[0];
            }
        }
        const auto hardware = hardwareEncoderDeviceType(s.options.codec);
        if (hardware != AV_HWDEVICE_TYPE_NONE)
        {
            const auto *device = hardwareEncoderDeviceName(hardware);
            const auto operation = hardwareEncoderDeviceOperation(hardware, device);
            check(av_hwdevice_ctx_create(&s.device, hardware, device, nullptr, 0), operation);
            const bool tenBit = option(s.options.options, "profile") == "main10" ||
                                option(s.options.options, "profile") == "2" ||
                                option(s.options.options, "profile") == "profile2";
            append(tenBit ? "format=p010le" : "format=nv12");
            append("hwupload=extra_hw_frames=64");
        }
        else
        {
            append(std::string("format=pix_fmts=") + av_get_pix_fmt_name(format));
        }
        enc->color_range = dec->color_range;
        enc->color_primaries = dec->color_primaries;
        enc->color_trc = dec->color_trc;
        enc->colorspace = dec->colorspace;
        enc->chroma_sample_location = dec->chroma_sample_location;
    }
    else
    {
        if (dec->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        {
            const int channels = dec->ch_layout.nb_channels;
            av_channel_layout_uninit(&dec->ch_layout);
            av_channel_layout_default(&dec->ch_layout, channels);
        }
        args = "time_base=" + rational(s.input->time_base) +
               ":sample_rate=" + std::to_string(dec->sample_rate) +
               ":sample_fmt=" + av_get_sample_fmt_name(dec->sample_fmt) +
               ":channel_layout=" + layoutName(dec->ch_layout);
        const auto *formats = sampleFormats(codec);
        enc->sample_fmt = formats ? formats[0] : dec->sample_fmt;
        int rate = dec->sample_rate;
        // A user-selected resampler rate precedes aformat; keep it if supported.
        const std::string filter = s.options.filter;
        if (filter.compare(0, 10, "aresample=") == 0)
            rate = std::atoi(filter.c_str() + 10);
        const int *rates = sampleRates(codec);
        if (rates)
        {
            int best = rates[0];
            for (const int *r = rates; *r; ++r)
                if (std::abs(*r - rate) < std::abs(best - rate))
                    best = *r;
            rate = best;
        }
        if (s.options.channels > 0)
            av_channel_layout_default(&enc->ch_layout, s.options.channels);
        else if (s.options.codec == "opus" && dec->ch_layout.nb_channels > 2)
            av_channel_layout_default(&enc->ch_layout, 2);
        else
            check(av_channel_layout_copy(&enc->ch_layout, &dec->ch_layout), "Copy channel layout");
        append(std::string("aformat=sample_fmts=") + av_get_sample_fmt_name(enc->sample_fmt) +
               ":sample_rates=" + std::to_string(rate) +
               ":channel_layouts=" + layoutName(enc->ch_layout));
    }
    const auto configureGraph = [&]
    {
        s.graph = allocated(avfilter_graph_alloc());
        // Bound filter worker pools, especially when several audio tracks are open.
        s.graph->nb_threads = std::max(1, std::min(8, int(std::thread::hardware_concurrency())));
        check(
            avfilter_graph_create_filter(&s.source, avfilter_get_by_name(video ? "buffer" : "abuffer"),
                "input", args.c_str(), nullptr, s.graph),
            "Create filter source");
        check(avfilter_graph_create_filter(&s.sink,
                  avfilter_get_by_name(video ? "buffersink" : "abuffersink"), "output", nullptr,
                  nullptr, s.graph),
            "Create filter sink");
        AVFilterInOut *source = allocated(avfilter_inout_alloc());
        AVFilterInOut *sink = avfilter_inout_alloc();
        if (!sink)
        {
            avfilter_inout_free(&source);
            throw std::bad_alloc();
        }
        source->name = av_strdup("in");
        source->filter_ctx = s.source;
        source->pad_idx = 0;
        sink->name = av_strdup("out");
        sink->filter_ctx = s.sink;
        sink->pad_idx = 0;
        int result = avfilter_graph_parse_ptr(s.graph, description.c_str(), &sink, &source, nullptr);
        const bool unconnected = sink || source;
        avfilter_inout_free(&source);
        avfilter_inout_free(&sink);
        check(result, "Parse filter graph: " + description);
        if (unconnected)
            throw std::runtime_error("Unconnected filter graph");
        if (s.device)
        {
            for (unsigned i = 0; i < s.graph->nb_filters; ++i)
                s.graph->filters[i]->hw_device_ctx = allocated(av_buffer_ref(s.device));
        }
        check(avfilter_graph_config(s.graph, nullptr), "Configure filter graph: " + description);
    };
    configureGraph();
    const auto outputRate = [&]
    {
        const auto rate = av_buffersink_get_frame_rate(s.sink);
        return rate.num > 0 && rate.den > 0 ? rate
             : dec->framerate.num > 0 && dec->framerate.den > 0 ? dec->framerate : AVRational{25, 1};
    };
    if (video && codec->id == AV_CODEC_ID_MPEG2VIDEO)
    {
        const auto requested = outputRate();
        if (const auto *rates = frameRates(codec); rates && rates[0].num)
        {
            const auto supported = rates[av_find_nearest_q_idx(requested, rates)];
            if (av_cmp_q(requested, supported) != 0)
            {
                worker.log("MPEG-2 frame rate: converting " + rational(requested) + " fps to " +
                    rational(supported) + " fps.\n");
                append("fps=" + rational(supported));
                avfilter_graph_free(&s.graph);
                configureGraph();
            }
        }
    }
    for (unsigned i = 0; i < s.graph->nb_filters; ++i)
        logging.add(s.graph->filters[i]);
    enc->time_base = av_buffersink_get_time_base(s.sink);
    if (video)
    {
        enc->width = av_buffersink_get_w(s.sink);
        enc->height = av_buffersink_get_h(s.sink);
        enc->pix_fmt = static_cast<AVPixelFormat>(av_buffersink_get_format(s.sink));
        enc->sample_aspect_ratio = av_buffersink_get_sample_aspect_ratio(s.sink);
        enc->framerate = outputRate();
        // MPEG-2 cannot represent arbitrary container time bases.
        if (enc->codec_id == AV_CODEC_ID_MPEG2VIDEO)
            enc->time_base = av_inv_q(enc->framerate);
        AVBufferRef *frames = av_buffersink_get_hw_frames_ctx(s.sink);
        if (frames)
            enc->hw_frames_ctx = allocated(av_buffer_ref(frames));
        if (s.device)
            enc->hw_device_ctx = allocated(av_buffer_ref(s.device));
    }
    else
    {
        enc->sample_fmt = static_cast<AVSampleFormat>(av_buffersink_get_format(s.sink));
        enc->sample_rate = av_buffersink_get_sample_rate(s.sink);
        av_channel_layout_uninit(&enc->ch_layout);
        check(av_buffersink_get_ch_layout(s.sink, &enc->ch_layout), "Read filtered channel layout");
        enc->time_base = {1, enc->sample_rate};
    }
}

void Transcoder::openEncoder(Stream &s, const AVCodec *codec)
{
    Dictionary options;
    options.set(s.options.options);
    if (codec->type == AVMEDIA_TYPE_VIDEO)
    {
        setHdr(s.encoder, s.hdr);
        // Native x265 AVOptions also cover FFmpeg versions before decoded_side_data.
        // These are library parameters; no subprocess or command line is involved.
        if (s.options.codec == "libx265")
        {
            std::string params = option(s.options.options, "x265-params");
            auto append = [&](const char *key, const std::string &value)
            {
                if (value.empty())
                    return;
                if (!params.empty())
                    params += ':';
                params += std::string(key) + '=' + value;
            };
            append("master-display", s.hdr.x265Display());
            append("max-cll", s.hdr.x265Light());
            if (!params.empty())
                options.set("x265-params", params);
        }
    }
    // avcodec_open2 applies dictionary flags by assignment. Apply them before
    // adding container and pass flags so, e.g., XDCAM's ilme cannot erase them.
    if (s.options.options.count("flags"))
    {
        check(av_opt_set(s.encoder, "flags", option(s.options.options, "flags").c_str(), 0),
            "Set codec flags");
        av_dict_set(&options.ptr, "flags", nullptr, 0);
    }
    if (output.format->oformat->flags & AVFMT_GLOBALHEADER)
        s.encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (!s.options.codecTag.empty())
    {
        const std::string tag = s.options.codecTag;
        if (tag.size() != 4)
            throw std::runtime_error("A codec tag must have four characters");
        s.encoder->codec_tag = uint8_t(tag[0]) | (uint32_t(uint8_t(tag[1])) << 8) |
                               (uint32_t(uint8_t(tag[2])) << 16) |
                               (uint32_t(uint8_t(tag[3])) << 24);
    }
    if (s.options.fieldOrder != Job::FieldOrder::Source)
        s.encoder->field_order =
            s.options.fieldOrder == Job::FieldOrder::TopFirst ? AV_FIELD_TT : AV_FIELD_BB;
    const std::string statsPath =
        job.passLogPrefix + '-' + std::to_string(s.output->index) + ".log";
    const bool x264 = s.options.codec == "libx264";
    if (s.options.pass != Job::Pass::Single)
    {
        const bool first = s.options.pass == Job::Pass::First;
        if (s.options.codec == "libx265")
        {
            // x265 exposes pass selection and statistics through its AVOption.
            std::string escaped;
            for (char c : statsPath)
            {
                if (c == '\\' || c == ':' || c == '\'')
                    escaped += '\\';
                escaped += c;
            }
            const auto *existing = av_dict_get(options.ptr, "x265-params", nullptr, 0);
            std::string parameters = existing ? existing->value : "";
            if (!parameters.empty())
                parameters += ':';
            parameters += (std::string(first ? "pass=1:stats=" : "pass=2:stats=") + escaped);
            options.set("x265-params", parameters);
        }
        else
        {
            s.encoder->flags |= first ? AV_CODEC_FLAG_PASS1 : AV_CODEC_FLAG_PASS2;
            if (x264)
            {
                options.set("stats", statsPath);
            }
            else if (first)
            {
                s.statsOut.open(fs::u8path(statsPath), std::ios::binary | std::ios::trunc);
                if (!s.statsOut)
                    throw std::runtime_error("Cannot create pass statistics");
            }
            else
            {
                std::ifstream stats(fs::u8path(statsPath), std::ios::binary);
                if (!stats)
                    throw std::runtime_error("Cannot read first-pass statistics");
                s.statsIn.assign(
                    std::istreambuf_iterator<char>(stats), std::istreambuf_iterator<char>());
                if (s.statsIn.empty())
                    throw std::runtime_error("First-pass statistics are empty");
                s.encoder->stats_in = s.statsIn.data();
            }
        }
    }
    check(avcodec_open2(s.encoder, codec, &options.ptr), "Open encoder " + s.options.codec);
    options.verify("Encoder " + s.options.codec);
    if (s.sink && codec->type == AVMEDIA_TYPE_AUDIO && s.encoder->frame_size > 0)
        av_buffersink_set_frame_size(s.sink, s.encoder->frame_size);
    check(
        avcodec_parameters_from_context(s.output->codecpar, s.encoder), "Copy encoder parameters");
    if (codec->type == AVMEDIA_TYPE_VIDEO)
        setHdr(s.output, s.hdr);
    s.output->time_base = s.encoder->time_base;
    s.output->avg_frame_rate = s.encoder->framerate;
    s.output->sample_aspect_ratio = s.encoder->sample_aspect_ratio;
}

void Transcoder::openStreams()
{
    auto setMetadata = [](AVDictionary **target, const Job::Options &metadata)
    {
        for (auto i = metadata.cbegin(); i != metadata.cend(); ++i)
            check(av_dict_set(
                      target, i->first.c_str(), i->second.empty() ? nullptr : i->second.c_str(), 0),
                "Write metadata");
    };
    for (const auto &selection : job.streams)
    {
        AVMediaType type;
        const Job::StreamOptions *options;
        switch (selection.type)
        {
            case Job::MediaType::Video:
                type = AVMEDIA_TYPE_VIDEO;
                options = &job.video;
                break;
            case Job::MediaType::Audio:
                type = AVMEDIA_TYPE_AUDIO;
                options = &job.audio;
                break;
            case Job::MediaType::Subtitle:
                type = AVMEDIA_TYPE_SUBTITLE;
                options = &job.subtitle;
                break;
            default:
                throw std::runtime_error("Invalid media type");
        }
        int ordinal = 0;
        bool found = false;
        AVFormatContext *input = inputs[selection.input]->format;
        for (unsigned i = 0; i < input->nb_streams; ++i)
        {
            AVStream *stream = input->streams[i];
            if (stream->codecpar->codec_type != type)
                continue;
            if (selection.ordinal < 0 || ordinal == selection.ordinal)
            {
                addStream(selection.input, stream, *options);
                AVStream *out = streams.back()->output;
                setMetadata(&out->metadata, selection.metadata);
                if (selection.disposition >= 0)
                    out->disposition = selection.disposition;
                found = true;
            }
            ++ordinal;
        }
        if (!found && !selection.optional)
            throw std::runtime_error("Stream not found in input " +
                                     std::to_string(selection.input) + ", track " +
                                     std::to_string(selection.ordinal));
    }
    if (streams.empty())
        throw std::runtime_error("No streams selected for the output");
    if (job.copyMetadata)
        av_dict_copy(&output.format->metadata, inputs[0]->format->metadata, 0);
    setMetadata(&output.format->metadata, job.metadata);
    if (job.copyChapters)
    {
        AVFormatContext *input = inputs[0]->format;
        for (unsigned i = 0; i < input->nb_chapters; ++i)
        {
            const AVChapter *src = input->chapters[i];
            const int64_t offset = av_rescale_q(inputs[0]->origin, AV_TIME_BASE_Q, src->time_base);
            const int64_t start = std::max<int64_t>(0, src->start - offset);
            int64_t end = src->end - offset;
            if (duration > 0)
                end = std::min(end,
                    av_rescale_q(llround(duration * AV_TIME_BASE), AV_TIME_BASE_Q, src->time_base));
            if (end <= start)
                continue;
            auto **chapters = static_cast<AVChapter **>(av_realloc_array(
                output.format->chapters, output.format->nb_chapters + 1, sizeof(AVChapter *)));
            allocated(chapters);
            output.format->chapters = chapters;
            AVChapter *chapter = allocated(static_cast<AVChapter *>(av_mallocz(sizeof(AVChapter))));
            chapters[output.format->nb_chapters++] = chapter;
            chapter->id = src->id;
            chapter->time_base = src->time_base;
            chapter->start = start;
            chapter->end = end;
            av_dict_copy(&chapter->metadata, src->metadata, 0);
        }
    }
}

void Transcoder::report(double seconds)
{
    position = std::max(position, seconds);
    const auto milliseconds = elapsed();
    if (milliseconds - lastProgress < 200)
        return;
    lastProgress = milliseconds;
    const double fraction = duration > 0 ? std::min(1.0, position / duration) : 0;
    const float remaining = fraction > 0
                                ? float(std::min(86400.0 * 365, milliseconds / 1000.0 * (1 / fraction - 1)))
                                : 0;
    const double speed = milliseconds > 0 ? position * 1000 / milliseconds : 0;
    worker.progress(std::min(99, int(fraction * 100)), remaining, speed);
}

void Transcoder::writePacket(Stream &s, AVPacket *packet, AVRational timeBase)
{
    checkpoint();
    if (packet->pts != AV_NOPTS_VALUE)
        report(packet->pts * av_q2d(timeBase));
    av_packet_rescale_ts(packet, timeBase, s.output->time_base);
    packet->stream_index = s.output->index;
    packet->pos = -1;
    check(av_interleaved_write_frame(output.format, packet), "Write output packet");
}

void Transcoder::encode(Stream &s, AVFrame *frame)
{
    checkpoint();
    if (frame)
    {
        if (s.encoder->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            if (job.maxVideoFrames > 0 && s.frames >= job.maxVideoFrames)
            {
                s.done = true;
                return;
            }
            ++s.frames;
            frame->pict_type = AV_PICTURE_TYPE_NONE;
            frame->color_range = s.encoder->color_range;
            frame->color_primaries = s.encoder->color_primaries;
            frame->color_trc = s.encoder->color_trc;
            frame->colorspace = s.encoder->colorspace;
            setHdr(frame, s.hdr);
            if (s.options.fieldOrder != Job::FieldOrder::Source)
            {
#if LIBAVUTIL_VERSION_MAJOR >= 58
                frame->flags |= AV_FRAME_FLAG_INTERLACED;
                if (s.options.fieldOrder == Job::FieldOrder::TopFirst)
                    frame->flags |= AV_FRAME_FLAG_TOP_FIELD_FIRST;
                else
                    frame->flags &= ~AV_FRAME_FLAG_TOP_FIELD_FIRST;
#else
                frame->interlaced_frame = 1;
                frame->top_field_first = s.options.fieldOrder == Job::FieldOrder::TopFirst;
#endif
            }
        }
        frame->pts =
            av_rescale_q(frame->pts, av_buffersink_get_time_base(s.sink), s.encoder->time_base);
    }
    check(avcodec_send_frame(s.encoder, frame), "Send frame to " + s.options.codec);
    while (true)
    {
        int result = avcodec_receive_packet(s.encoder, s.encoded.ptr);
        // Some encoders clear stats_out on the next receive call. VP9 emits
        // its final statistics at EOF, even when no packet is returned.
        if ((result >= 0 || result == AVERROR_EOF) && s.statsOut.is_open() && s.encoder->stats_out)
        {
            const std::string stats(s.encoder->stats_out);
            if (!s.statsOut.write(stats.data(), stats.size()))
                throw std::runtime_error("Cannot write first-pass statistics");
        }
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        check(result, "Receive encoded packet");
        writePacket(s, s.encoded.ptr, s.encoder->time_base);
        av_packet_unref(s.encoded.ptr);
    }
}

void Transcoder::filter(Stream &s, AVFrame *frame)
{
    checkpoint();
    if (frame)
    {
        frame->pts = frame->best_effort_timestamp;
        if (frame->pts == AV_NOPTS_VALUE)
            frame->pts = s.nextPts;
        const int64_t step =
            s.decoder->codec_type == AVMEDIA_TYPE_AUDIO
                ? av_rescale_q(
                      frame->nb_samples, AVRational{1, frame->sample_rate}, s.input->time_base)
                : av_rescale_q(1, av_inv_q(s.encoder->framerate), s.input->time_base);
        s.nextPts = frame->pts + step;
        frame->pts -=
            av_rescale_q(inputs[s.inputIndex]->origin, AV_TIME_BASE_Q, s.input->time_base);
        if (duration > 0 && frame->pts * av_q2d(s.input->time_base) >= duration)
        {
            s.done = true;
            return;
        }
    }
    check(av_buffersrc_add_frame_flags(s.source, frame, AV_BUFFERSRC_FLAG_KEEP_REF),
        "Submit frame to filters");
    while (true)
    {
        const int result = av_buffersink_get_frame(s.sink, s.filtered.ptr);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        check(result, "Read filtered frame");
        encode(s, s.filtered.ptr);
        av_frame_unref(s.filtered.ptr);
    }
}

void Transcoder::decode(Stream &s, AVPacket *packet)
{
    check(avcodec_send_packet(s.decoder, packet), "Send packet to decoder");
    while (true)
    {
        checkpoint();
        const int result = avcodec_receive_frame(s.decoder, s.decoded.ptr);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        check(result, "Decode frame");
        if (!s.done)
            filter(s, s.decoded.ptr);
        av_frame_unref(s.decoded.ptr);
    }
}

void Transcoder::copy(Stream &s, AVPacket *packet)
{
    check(av_packet_ref(s.encoded.ptr, packet), "Reference packet");
    AVPacket *out = s.encoded.ptr;
    const int64_t offset =
        av_rescale_q(inputs[s.inputIndex]->origin, AV_TIME_BASE_Q, s.input->time_base);
    if (out->pts != AV_NOPTS_VALUE)
        out->pts -= offset;
    if (out->dts != AV_NOPTS_VALUE)
        out->dts -= offset;
    const int64_t timestamp = out->pts != AV_NOPTS_VALUE ? out->pts : out->dts;
    if ((duration > 0 && timestamp != AV_NOPTS_VALUE &&
            timestamp * av_q2d(s.input->time_base) >= duration) ||
        (s.input->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && job.maxVideoFrames > 0 &&
            s.frames >= job.maxVideoFrames))
    {
        s.done = true;
    }
    else
    {
        ++s.frames;
        writePacket(s, out, s.input->time_base);
    }
    av_packet_unref(out);
}

void Transcoder::subtitle(Stream &s, AVPacket *packet)
{
    AVSubtitle sub{};
    int got = 0;
    const int decoded = avcodec_decode_subtitle2(s.decoder, &sub, &got, packet);
    if (decoded < 0)
    {
        avsubtitle_free(&sub);
        check(decoded, "Decode subtitle");
    }
    if (!got)
    {
        avsubtitle_free(&sub);
        return;
    }
    try
    {
        int64_t pts = sub.pts;
        if (pts == AV_NOPTS_VALUE && packet->pts != AV_NOPTS_VALUE)
            pts = av_rescale_q(packet->pts, s.input->time_base, AV_TIME_BASE_Q);
        if (pts == AV_NOPTS_VALUE)
            pts = inputs[s.inputIndex]->origin;
        pts -= inputs[s.inputIndex]->origin;
        int64_t start = pts + int64_t(sub.start_display_time) * 1000;
        int64_t end = pts + int64_t(sub.end_display_time) * 1000;
        if (end <= start && packet->duration > 0)
            end = start + av_rescale_q(packet->duration, s.input->time_base, AV_TIME_BASE_Q);
        if (duration > 0)
            end = std::min(end, int64_t(llround(duration * AV_TIME_BASE)));
        start = std::max<int64_t>(0, start);
        if (end > start)
        {
            sub.pts = start;
            sub.start_display_time = 0;
            sub.end_display_time = (end - start) / 1000;
            check(av_new_packet(s.encoded.ptr, 1024 * 1024), "Allocate subtitle packet");
            const int size =
                avcodec_encode_subtitle(s.encoder, s.encoded.ptr->data, s.encoded.ptr->size, &sub);
            check(size, "Encode subtitle " + s.options.codec);
            av_shrink_packet(s.encoded.ptr, size);
            s.encoded.ptr->pts = s.encoded.ptr->dts =
                av_rescale_q(start, AV_TIME_BASE_Q, s.encoder->time_base);
            s.encoded.ptr->duration =
                av_rescale_q(end - start, AV_TIME_BASE_Q, s.encoder->time_base);
            s.encoded.ptr->flags |= AV_PKT_FLAG_KEY;
            if (size)
                writePacket(s, s.encoded.ptr, s.encoder->time_base);
            av_packet_unref(s.encoded.ptr);
        }
    }
    catch (...)
    {
        avsubtitle_free(&sub);
        throw;
    }
    avsubtitle_free(&sub);
}

void Transcoder::run()
{
    job.validate();
    worker.log(job.description());
    timer = std::chrono::steady_clock::now();
    openInputs();
    const std::string format = job.format;
    check(avformat_alloc_output_context2(&output.format, nullptr,
              format.empty() ? nullptr : format.c_str(), job.output.c_str()),
        "Create output container");
    allocated(output.format);
    logging.add(output.format);
    output.format->interrupt_callback = {interrupted, &worker};
    output.format->flags |= AVFMT_FLAG_AUTO_BSF;
    openStreams();
    Dictionary options;
    // MOV options in presets are irrelevant to intermediate Matroska files.
    for (auto i = job.muxOptions.cbegin(); i != job.muxOptions.cend(); ++i)
    {
        if (i->first == "movflags" &&
            std::string(output.format->oformat->name).find("mp4") == std::string::npos &&
            std::string(output.format->oformat->name).find("mov") == std::string::npos)
            continue;
        options.set(i->first, i->second);
    }
    checkpoint();
    if (!(output.format->oformat->flags & AVFMT_NOFILE))
        check(avio_open2(&output.format->pb, job.output.c_str(), AVIO_FLAG_WRITE,
                  &output.format->interrupt_callback, nullptr),
            "Open output " + job.output);
    check(avformat_write_header(output.format, &options.ptr), "Write container header");
    options.verify("Container");
    worker.log("libavformat / libavcodec: " + std::to_string(streams.size()) + " stream(s) → " +
               job.output + "\n");
    while (true)
    {
        checkpoint();
        int selected = -1;
        int64_t earliest = INT64_MAX;
        for (int i = 0; i < int(inputs.size()); ++i)
        {
            Input &input = *inputs[i];
            bool active = false;
            for (const auto &s : streams)
                active |= s->inputIndex == i && !s->done;
            if (!active)
            {
                input.eof = true;
                continue;
            }
            while (!input.pending && !input.eof)
            {
                checkpoint();
                int result = av_read_frame(input.format, input.packet.ptr);
                if (result == AVERROR_EOF)
                {
                    input.eof = true;
                    break;
                }
                check(result, "Read input packet");
                for (const auto &s : streams)
                    input.pending |= s->inputIndex == i &&
                                     s->input->index == input.packet.ptr->stream_index && !s->done;
                if (!input.pending)
                    av_packet_unref(input.packet.ptr);
            }
            if (!input.pending || input.eof)
                continue;
            const AVPacket *packet = input.packet.ptr;
            int64_t stamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
            stamp =
                stamp == AV_NOPTS_VALUE
                    ? 0
                    : av_rescale_q(stamp, input.format->streams[packet->stream_index]->time_base,
                          AV_TIME_BASE_Q) -
                          input.origin;
            if (selected < 0 || stamp < earliest)
            {
                selected = i;
                earliest = stamp;
            }
        }
        if (selected < 0)
            break;
        Input &input = *inputs[selected];
        for (const auto &s : streams)
        {
            if (s->inputIndex != selected || s->input->index != input.packet.ptr->stream_index ||
                s->done)
                continue;
            if (!s->decoder)
                copy(*s, input.packet.ptr);
            else if (s->decoder->codec_type == AVMEDIA_TYPE_SUBTITLE)
                subtitle(*s, input.packet.ptr);
            else
                decode(*s, input.packet.ptr);
        }
        av_packet_unref(input.packet.ptr);
        input.pending = false;
    }
    for (const auto &s : streams)
    {
        if (!s->graph)
            continue;
        decode(*s, nullptr);
        filter(*s, nullptr);
        encode(*s, nullptr);
    }
    checkpoint();
    check(av_write_trailer(output.format), "Finalize output container");
    if (output.format->pb)
    {
        avio_flush(output.format->pb);
        check(output.format->pb->error, "Flush output");
        check(avio_closep(&output.format->pb), "Close output");
    }
    worker.progress(100, 0);
}
} // namespace

Worker::~Worker()
{
    cancel();
    wait();
}

void Worker::startJob(const Job &job, bool paused)
{
    if (isRunning())
        throw std::runtime_error("An encoding job is already running");
    wait();
    m_encodingSpeed = 0;
    m_cancelled = false;
    m_paused = paused;
    m_error.clear();
    m_result = Success;
    m_running = true;
    try
    {
        m_thread = std::thread(
            [this, job]
            {
                try
                {
                    Transcoder(job, *this).run();
                    m_result = isCancelled() ? Cancelled : Success;
                }
                catch (const std::exception &error)
                {
                    m_error = error.what();
                    m_result = isCancelled() ? Cancelled : Failed;
                    if (m_result == Failed)
                        log(m_error);
                }
                catch (...)
                {
                    m_error = "Unexpected encoding error";
                    m_result = Failed;
                    log(m_error);
                }
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_running = false;
                }
                m_finished.notify_all();
            });
    }
    catch (...)
    {
        m_running = false;
        throw;
    }
}

bool Worker::wait(unsigned long milliseconds)
{
    std::unique_lock<std::mutex> lock(m_mutex);
    if (milliseconds == std::numeric_limits<unsigned long>::max())
        m_finished.wait(lock,
            [this]
            {
                return !m_running.load();
            });
    else if (!m_finished.wait_for(lock, std::chrono::milliseconds(milliseconds),
                 [this]
                 {
                     return !m_running.load();
                 }))
        return false;
    lock.unlock();
    if (m_thread.joinable())
        m_thread.join();
    return true;
}

void Worker::pause()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_paused = true;
}

void Worker::resume()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_paused = false;
    }
    m_resume.notify_all();
}

void Worker::cancel()
{
    m_cancelled = true;
    resume();
}

bool Worker::checkpoint(std::chrono::steady_clock::time_point *activeStart)
{
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_paused)
    {
        const auto waitStart = std::chrono::steady_clock::now();
        m_resume.wait(lock,
            [this]
            {
                return !m_paused || m_cancelled.load();
            });
        // Time spent waiting for Resume is not encoding time.
        if (activeStart)
            *activeStart += std::chrono::steady_clock::now() - waitStart;
    }
    return !m_cancelled.load();
}

void Worker::progress(int percent, float remaining, double speed) noexcept
{
    m_encodingSpeed = speed;
    try
    {
        if (onProgress)
            onProgress(percent, remaining);
    }
    catch (...)
    {
    }
}

void Worker::log(const std::string &message) noexcept
{
    try
    {
        if (onLog)
            onLog(message);
    }
    catch (...)
    {
    }
}
} // namespace cine
