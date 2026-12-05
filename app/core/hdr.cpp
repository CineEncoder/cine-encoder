// SPDX-License-Identifier: GPL-3.0-or-later
#include "hdr.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <regex>
#include <stdexcept>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mastering_display_metadata.h>
}

namespace cine
{
namespace
{
template <class T> T *allocated(T *value)
{
    if (!value)
        throw std::bad_alloc();
    return value;
}

struct Frame
{
    AVFrame *ptr = allocated(av_frame_alloc());

    ~Frame()
    {
        av_frame_free(&ptr);
    }
};

HdrMetadata unpack(const AVMasteringDisplayMetadata *display, const AVContentLightMetadata *light)
{
    HdrMetadata result;
    if (display)
    {
        if (display->has_primaries)
        {
            std::array<double, 8> coords;
            for (int i = 0; i < 6; ++i)
                coords[i] = av_q2d(display->display_primaries[i / 2][i % 2]);
            for (int i = 0; i < 2; ++i)
                coords[6 + i] = av_q2d(display->white_point[i]);
            result.chromaticity = coords;
        }
        if (display->has_luminance)
        {
            result.minLuminance = av_q2d(display->min_luminance);
            result.maxLuminance = av_q2d(display->max_luminance);
        }
    }
    if (light)
    {
        result.maxCll = light->MaxCLL;
        result.maxFall = light->MaxFALL;
    }
    return result;
}

const uint8_t *streamData(const AVStream *stream, AVPacketSideDataType type, size_t &size)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 30, 100)
    const auto *par = stream->codecpar;
    if (const auto *sd =
            av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, type))
    {
        size = sd->size;
        return sd->data;
    }
#endif
#if LIBAVFORMAT_VERSION_MAJOR < 61
    return av_stream_get_side_data(stream, type, &size);
#else
    size = 0;
    return nullptr;
#endif
}

void makeFrame(AVFrame *frame, const HdrMetadata &metadata)
{
    metadata.validate();
    if (metadata.chromaticity || metadata.minLuminance || metadata.maxLuminance)
    {
        auto *display = allocated(av_mastering_display_metadata_create_side_data(frame));
        if (metadata.chromaticity)
        {
            const auto &coords = *metadata.chromaticity;
            for (int i = 0; i < 6; ++i)
                display->display_primaries[i / 2][i % 2] = av_d2q(coords[i], 1000000);
            for (int i = 0; i < 2; ++i)
                display->white_point[i] = av_d2q(coords[6 + i], 1000000);
            display->has_primaries = 1;
        }
        if (metadata.minLuminance || metadata.maxLuminance)
        {
            if (!metadata.minLuminance || !metadata.maxLuminance)
                throw std::runtime_error(
                    "Both minimum and maximum HDR mastering luminance are required");
            display->min_luminance = av_d2q(*metadata.minLuminance, 1000000);
            display->max_luminance = av_d2q(*metadata.maxLuminance, 1000000);
            display->has_luminance = 1;
        }
    }
    if (metadata.maxCll || metadata.maxFall)
    {
        auto *light = allocated(av_content_light_metadata_create_side_data(frame));
        light->MaxCLL = metadata.maxCll.value_or(0);
        light->MaxFALL = metadata.maxFall.value_or(0);
    }
}
} // namespace

bool HdrMetadata::empty() const
{
    return !chromaticity && !minLuminance && !maxLuminance && !maxCll && !maxFall;
}

void HdrMetadata::validate() const
{
    if (chromaticity)
        for (double coordinate : *chromaticity)
            if (!std::isfinite(coordinate) || coordinate < 0 || coordinate > 1)
                throw std::runtime_error("HDR chromaticity coordinates must be between 0 and 1");
    for (const auto value : {minLuminance, maxLuminance})
        if (value && (!std::isfinite(*value) || *value < 0 || *value > 429496.7295))
            throw std::runtime_error("Invalid HDR mastering luminance");
    if (minLuminance && maxLuminance && *minLuminance > *maxLuminance)
        throw std::runtime_error("Minimum HDR luminance exceeds maximum luminance");
    for (const auto value : {maxCll, maxFall})
        if (value && *value > 65535)
            throw std::runtime_error("HDR light levels must be between 0 and 65535 cd/m²");
}

void HdrMetadata::overlay(const HdrMetadata &overrides)
{
    if (overrides.chromaticity)
        chromaticity = overrides.chromaticity;
    if (overrides.minLuminance)
        minLuminance = overrides.minLuminance;
    if (overrides.maxLuminance)
        maxLuminance = overrides.maxLuminance;
    if (overrides.maxCll)
        maxCll = overrides.maxCll;
    if (overrides.maxFall)
        maxFall = overrides.maxFall;
}

HdrMetadata HdrMetadata::fromX265(const std::string &display, const std::string &light)
{
    HdrMetadata result;
    std::smatch match;
    if (!display.empty())
    {
        const std::regex pattern(
            R"(G\((\d+),(\d+)\)B\((\d+),(\d+)\)R\((\d+),(\d+)\)WP\((\d+),(\d+)\)L\((\d+),(\d+)\))");
        if (!std::regex_match(display, match, pattern))
            throw std::runtime_error(
                "Invalid mastering display: use G(x,y)B(x,y)R(x,y)WP(x,y)L(max,min)");
        std::array<double, 8> coords;
        const int order[] = {5, 6, 1, 2, 3, 4, 7, 8};
        for (int i = 0; i < 8; ++i)
            coords[i] = std::stod(match[order[i]]) / 50000;
        result.chromaticity = coords;
        result.maxLuminance = std::stod(match[9]) / 10000;
        result.minLuminance = std::stod(match[10]) / 10000;
    }
    if (!light.empty())
    {
        if (!std::regex_match(light, match, std::regex(R"((\d+),(\d+))")))
            throw std::runtime_error("Invalid light levels: use MaxCLL,MaxFALL");
        const auto cll = std::stoull(match[1]), fall = std::stoull(match[2]);
        if (cll > 65535 || fall > 65535)
            throw std::runtime_error("HDR light levels must be between 0 and 65535 cd/m²");
        result.maxCll = unsigned(cll);
        result.maxFall = unsigned(fall);
    }
    result.validate();
    return result;
}

std::string HdrMetadata::x265Display() const
{
    if (!chromaticity || !minLuminance || !maxLuminance)
        return {};
    const auto &c = *chromaticity;
    auto xy = [&](int index)
    {
        return std::to_string(std::llround(c[index] * 50000)) + ',' +
               std::to_string(std::llround(c[index + 1] * 50000));
    };
    return "G(" + xy(2) + ")B(" + xy(4) + ")R(" + xy(0) + ")WP(" + xy(6) + ")L(" +
           std::to_string(std::llround(*maxLuminance * 10000)) + ',' +
           std::to_string(std::llround(*minLuminance * 10000)) + ')';
}

std::string HdrMetadata::x265Light() const
{
    return maxCll || maxFall
               ? std::to_string(maxCll.value_or(0)) + ',' + std::to_string(maxFall.value_or(0))
               : "";
}

HdrMetadata readHdr(const AVStream *stream)
{
    size_t size = 0;
    auto *display = streamData(stream, AV_PKT_DATA_MASTERING_DISPLAY_METADATA, size);
    if (size < sizeof(AVMasteringDisplayMetadata))
        display = nullptr;
    auto *light = streamData(stream, AV_PKT_DATA_CONTENT_LIGHT_LEVEL, size);
    if (size < sizeof(AVContentLightMetadata))
        light = nullptr;
    return unpack(reinterpret_cast<const AVMasteringDisplayMetadata *>(display),
        reinterpret_cast<const AVContentLightMetadata *>(light));
}

HdrMetadata readHdr(const AVFrame *frame)
{
    const auto *display = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    const auto *light = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    return unpack(display && display->size >= sizeof(AVMasteringDisplayMetadata)
                      ? reinterpret_cast<const AVMasteringDisplayMetadata *>(display->data)
                      : nullptr,
        light && light->size >= sizeof(AVContentLightMetadata)
            ? reinterpret_cast<const AVContentLightMetadata *>(light->data)
            : nullptr);
}

void setHdr(AVStream *stream, const HdrMetadata &metadata)
{
    if (metadata.empty())
        return;
    Frame frame;
    makeFrame(frame.ptr, metadata);
    for (int i = 0; i < frame.ptr->nb_side_data; ++i)
    {
        const auto *sd = frame.ptr->side_data[i];
        const auto type = sd->type == AV_FRAME_DATA_MASTERING_DISPLAY_METADATA
                              ? AV_PKT_DATA_MASTERING_DISPLAY_METADATA
                              : AV_PKT_DATA_CONTENT_LIGHT_LEVEL;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 30, 100)
        auto *par = stream->codecpar;
        auto *target = allocated(av_packet_side_data_new(
            &par->coded_side_data, &par->nb_coded_side_data, type, sd->size, 0));
        memcpy(target->data, sd->data, sd->size);
#endif
#if LIBAVFORMAT_VERSION_MAJOR < 61
        memcpy(allocated(av_stream_new_side_data(stream, type, sd->size)), sd->data, sd->size);
#endif
    }
}

void setHdr(AVCodecContext *encoder, const HdrMetadata &metadata)
{
    if (metadata.empty())
        return;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 2, 100)
    Frame frame;
    makeFrame(frame.ptr, metadata);
    for (int i = 0; i < frame.ptr->nb_side_data; ++i)
        if (av_frame_side_data_clone(&encoder->decoded_side_data, &encoder->nb_decoded_side_data,
                frame.ptr->side_data[i], AV_FRAME_SIDE_DATA_FLAG_UNIQUE) < 0)
            throw std::bad_alloc();
#endif
}

void setHdr(AVFrame *frame, const HdrMetadata &metadata)
{
    if (metadata.empty())
        return;
    HdrMetadata merged = readHdr(frame);
    merged.overlay(metadata);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    makeFrame(frame, merged);
}
} // namespace cine
