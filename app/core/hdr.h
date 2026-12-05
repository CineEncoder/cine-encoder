// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <optional>
#include <string>

struct AVStream;
struct AVCodecContext;
struct AVFrame;

namespace cine
{
// Missing fields preserve the source value. Coordinates are R, G, B, white xy;
// luminance and light levels are in cd/m², not encoder-specific integer units.
struct HdrMetadata
{
    std::optional<std::array<double, 8>> chromaticity;
    std::optional<double> minLuminance, maxLuminance;
    std::optional<unsigned> maxCll, maxFall;
    bool empty() const;
    void validate() const;
    void overlay(const HdrMetadata &overrides);
    static HdrMetadata fromX265(const std::string &display, const std::string &light);
    std::string x265Display() const;
    std::string x265Light() const;
};

HdrMetadata readHdr(const AVStream *stream);
HdrMetadata readHdr(const AVFrame *frame);
void setHdr(AVStream *stream, const HdrMetadata &metadata);
void setHdr(AVCodecContext *encoder, const HdrMetadata &metadata);
void setHdr(AVFrame *frame, const HdrMetadata &metadata);
} // namespace cine
