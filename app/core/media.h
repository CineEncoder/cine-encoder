// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "job.h"
#include <atomic>

namespace cine
{
struct Track
{
    Job::MediaType type;
    int ordinal = 0;
    int index = 0;
    std::string codec, title, language, pixelFormat;
    int width = 0, height = 0, channels = 0, sampleRate = 0;
    double fps = 0;
    int disposition = 0;
};

struct MediaInfo
{
    double duration = 0;
    std::string format;
    std::string sourceVideoFormat = "—";
    Job::Options metadata;
    std::vector<Track> tracks;
};

struct Image
{
    int width = 0, height = 0;
    std::vector<uint8_t> pixels; // RGB24, tightly packed rows.
};

MediaInfo probe(const std::string &path, const std::atomic<bool> *cancelled = nullptr);
std::string sourceVideoFormat(const MediaInfo &info);
const Track *primaryVideoTrack(const MediaInfo &info);
std::string videoCodecName(const std::string &codec);
void validateExternalTracks(const MediaInfo &info);
Image thumbnail(const std::string &path, double seconds, int width, bool keyframesOnly = false,
    const std::atomic<bool> *cancelled = nullptr);
Image queueThumbnail(const std::string &path, const MediaInfo &info,
    const std::atomic<bool> *cancelled);
void savePng(const Image &image, const std::string &path);
bool encoderAvailable(const std::string &name);
// Includes hardware surfaces. An empty list means FFmpeg did not report a restriction.
std::vector<std::string> encoderPixelFormats(const std::string &name);
std::string videoEncoderUnavailableReason(const Job::StreamOptions &video);
} // namespace cine
