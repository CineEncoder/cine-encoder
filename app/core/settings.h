// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "job.h"
#include "files.h"

namespace cine
{
struct CodecPreset
{
    std::string name;
    Job::StreamOptions video;
    Job::Options muxOptions, metadata;
    std::string audioContainer, audioEncoder;
    std::string videoContainer = "mkv";
    const char *defaultVideoAudio() const;
};

const std::vector<CodecPreset> &codecs();
bool isVideoCodecPreset(int index);
using SavedPresets = std::map<std::string, Job::Options>;
SavedPresets loadPresets(const std::string &path);
void savePresets(const std::string &path, const SavedPresets &presets);

struct EncodingSettings
{
    OutputNaming outputNaming;
    int codec = 3;
    std::string container = "mkv", audio = "copy", subtitle = "copy";
    std::string rateMode = "crf", speed = "", videoOptions, videoFilter, audioFilter;
    std::string outputDirectory, title, colorPrimaries, colorTransfer, colorSpace;
    std::string masteringDisplay, maxCll, masteringPreset;
    double minLuminance = 0.005, maxLuminance = 1000;
    int maxContentLight = 0, maxFrameLight = 0;
    std::string frameRateMode = "simple", level, profile, pixelFormat, colorRange;
    std::string author, performer, year, description;
    double quality = 23, bitrate = 8, start = 0, duration = 0, fps = 0;
    double minRate = 0, maxRate = 0, bufferSize = 0;
    int width = 0, height = 0, audioBitrate = 192, sampleRate = 0, channels = 0;
    int cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
    bool twoPass = false, copyMetadata = true, copyChapters = true;
    bool squarePixels = false, convertPrimaries = false, convertTransfer = false,
         convertSpace = false;
    bool nvencMultipass = false, cutToShortest = false;
    bool audioOnly() const
    {
        return container == "wav" || container == "flac" || container == "mp3" || container == "m4a";
    }
    bool singleAudioTrackOnly() const
    {
        return audioOnly() && container != "m4a";
    }
    bool includesTrack(Job::MediaType type) const
    {
        if (audioOnly() && type != Job::MediaType::Audio)
            return false;
        return (type != Job::MediaType::Audio || audio != "none") &&
               (type != Job::MediaType::Subtitle || subtitle != "none");
    }
    bool usesAudioBitrate() const
    {
        return audio != "none" && audio != "copy" && audio != "flac" && audio.rfind("pcm_", 0) != 0;
    }
    bool audioCopyConflictsWithProcessing() const
    {
        return audio == "copy" && (channels || sampleRate || !audioFilter.empty());
    }
    bool hasCrop() const
    {
        return cropLeft || cropRight || cropTop || cropBottom;
    }
    bool cropRemovesFrame(int frameWidth, int frameHeight) const;
    void selectSystemPreset(int index);
    void apply(Job &job) const;
    Job::Options values() const;
    void assign(const Job::Options &values);
    void load(const std::string &path);
    void save(const std::string &path) const;
};
} // namespace cine
