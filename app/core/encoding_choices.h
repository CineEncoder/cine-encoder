// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "settings.h"

namespace cine
{
using SettingChoices = std::vector<std::pair<std::string, std::string>>;

// Shared by the native frontends. Values are AVOptions, labels are for display.
struct EncodingChoices
{
    std::map<std::string, SettingChoices> options;
    bool encoding = false, quality = false, bitrate = false;
    bool minimumRate = false, maximumRate = false, buffer = false;
    bool twoPass = false, nvencMultipass = false;
    bool fractionalQuality = false;
    const char *qualityLabel = "Quality";
    const char *bitrateLabel = "Target video bitrate (Mbit/s)";
    double minimumQuality = 0, maximumQuality = 51;
};

EncodingChoices encodingChoices(const EncodingSettings &settings);
const SettingChoices &audioCodecChoices();
const SettingChoices &subtitleCodecChoices();
bool containerCodecUnsupported(const std::string &container, const std::string &codec, bool copy);
// Checks both registration and the preset's required pixel format/bit depth.
std::string codecUnavailableReason(int index);
// Remove stale overrides after changing a codec/pixel format or loading a preset.
// This is a UI operation; XML round trips and advanced AVOptions remain lossless.
void constrainEncodingSettings(EncodingSettings &settings);
} // namespace cine
