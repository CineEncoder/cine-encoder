// SPDX-License-Identifier: GPL-3.0-or-later
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
#include <libavutil/imgutils.h>
}

#include <cstdio>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#ifdef __APPLE__
#include <filesystem>
#include <mach-o/dyld.h>
#endif

namespace
{
void check(int result, const char *what)
{
    if (result >= 0)
        return;
    char error[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(result, error, sizeof(error));
    std::fprintf(stderr, "%s: %s\n", what, error);
    throw std::runtime_error(what);
}

void encode(const AVCodec *codec, AVPixelFormat format)
{
    const auto freeCodec = [](AVCodecContext *p) { avcodec_free_context(&p); };
    const auto freeFrame = [](AVFrame *p) { av_frame_free(&p); };
    const auto freePacket = [](AVPacket *p) { av_packet_free(&p); };
    std::unique_ptr<AVCodecContext, decltype(freeCodec)> context(avcodec_alloc_context3(codec), freeCodec);
    std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(), freeFrame);
    std::unique_ptr<AVPacket, decltype(freePacket)> packet(av_packet_alloc(), freePacket);
    if (!context || !frame || !packet)
        throw std::bad_alloc();
    context->width = frame->width = 128;
    context->height = frame->height = 128;
    context->pix_fmt = format;
    context->time_base = {1, 25};
    frame->format = format;
    frame->pts = 0;
    AVDictionary *options = nullptr;
    av_dict_set(&options, "preset", "ultrafast", 0);
    av_dict_set(&options, "x265-params", "pools=none:frame-threads=1:log-level=error", 0);
    const int status = avcodec_open2(context.get(), codec, &options);
    av_dict_free(&options);
    check(status, "Open libx265");
    check(av_frame_get_buffer(frame.get(), 0), "Allocate sample frame");
    ptrdiff_t lines[4]{};
    for (int n = 0; n < 4; ++n)
        lines[n] = frame->linesize[n];
    check(av_image_fill_black(frame->data, lines, format, AVCOL_RANGE_MPEG, 128, 128), "Fill sample frame");
    check(avcodec_send_frame(context.get(), frame.get()), "Send test frame");
    int got = avcodec_receive_packet(context.get(), packet.get());
    if (got == AVERROR(EAGAIN))
    {
        check(avcodec_send_frame(context.get(), nullptr), "Flush test frame");
        got = avcodec_receive_packet(context.get(), packet.get());
    }
    check(got, "Read encoded packet");
    if (!packet->size)
        throw std::runtime_error("libx265 did not emit an encoded frame");
    std::printf("libx265 encoded %s\n", av_get_pix_fmt_name(format));
}
}

int main(int argc, char **argv)
{
    try
    {
        const auto *codec = avcodec_find_encoder_by_name("libx265");
        if (!codec)
            throw std::runtime_error("Missing libx265 encoder");
        for (auto format : {AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_YUV420P12LE})
            encode(codec, format);
#ifdef __APPLE__
        if (argc != 1)
            throw std::runtime_error("Unexpected arguments");
        // Reject runtime-loaded x265 variants from the host as well as
        // external libraries declared in Mach-O load commands.
        const auto frameworks = std::filesystem::canonical(argv[0]).parent_path().parent_path() / "Frameworks";
        for (uint32_t n = 0; n < _dyld_image_count(); ++n)
        {
            const char *name = _dyld_get_image_name(n);
            if (!name)
                continue;
            const std::filesystem::path path(name);
            if (path.filename().string().rfind("libx265", 0) == 0 &&
                std::filesystem::canonical(path).parent_path() != frameworks)
                throw std::runtime_error("Loaded external x265 library: " + path.string());
        }
#else
        (void)argc;
        (void)argv;
#endif
        return 0;
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
