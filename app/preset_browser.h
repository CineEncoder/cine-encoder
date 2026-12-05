// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "localization.h"

#include "core/encoding_choices.h"
#include <filesystem>
#include <string>
#include <vector>

namespace cine
{
inline void exportUserPresetFile(EncodingSettings preset, const std::string &path)
{
    const auto extension = std::filesystem::u8path(path).extension().u8string();
    if (extension != ".xml" && extension != ".XML")
        throw std::runtime_error("Use a file name ending in .xml for the exported preset.");
    preset.outputDirectory.clear();
    preset.save(path);
}

inline EncodingSettings readUserPresetFile(const std::string &path)
{
    const auto presets = loadPresets(path);
    const auto settings = presets.find("Settings");
    if (presets.size() != 1 || settings == presets.end())
        throw std::runtime_error("Choose an XML file containing a single Cine Encoder preset.");
    EncodingSettings preset;
    preset.assign(settings->second);
    return preset;
}

inline std::filesystem::path importUserPresetFile(const std::filesystem::path &source,
    const std::filesystem::path &folder)
{
    namespace fs = std::filesystem;
    readUserPresetFile(source.u8string());
    fs::create_directories(folder);
    const auto stem = source.stem().u8string();
    auto target = folder / fs::u8path(stem + ".xml");
    for (unsigned copy = 2; fs::exists(target); ++copy)
        target = folder / fs::u8path(stem + " (" + std::to_string(copy) + ").xml");
    fs::copy_file(source, target);
    return target;
}

inline bool presetSettingsChanged(const Job::Options &previous, Job::Options current,
    const std::string &selectedPreset)
{
    if (selectedPreset.rfind("system:", 0) == 0)
        current.at("outputDirectory") = previous.at("outputDirectory");
    return previous != current;
}

inline constexpr auto presetSearchSeparators = " \t\r\n-";

inline std::string trimPresetSearch(const std::string &search)
{
    const auto first = search.find_first_not_of(presetSearchSeparators);
    if (first == std::string::npos)
        return {};
    return search.substr(first, search.find_last_not_of(presetSearchSeparators) - first + 1);
}

inline std::vector<std::string> presetSearchTerms(const std::string &search)
{
    std::vector<std::string> terms;
    for (auto start = search.find_first_not_of(presetSearchSeparators); start != std::string::npos;)
    {
        const auto end = search.find_first_of(presetSearchSeparators, start);
        terms.push_back(search.substr(start, end == std::string::npos ? end : end - start));
        start = end == std::string::npos ? end : search.find_first_not_of(presetSearchSeparators, end);
    }
    return terms;
}

inline std::string presetSearchHelp(bool filtered, std::size_t count, const std::string &unavailableReason)
{
    if (!filtered)
        return ui::tr("Search by preset name, encoder, category or audio extension such as .wav. Esc clears the search.");
    if (count == 0)
        return ui::tr("No presets match. Esc clears the search.");
    if (count > 1)
        return ui::format("{} presets match. Press Down to move to results. Esc clears the search.", {count});
    if (!unavailableReason.empty())
        return ui::formatText("The only matching preset is unavailable. {}", {unavailableReason});
    return ui::tr("Press Enter to apply the matching preset. Esc clears the search.");
}

inline const char *presetGroup(const CodecPreset &preset)
{
    if (!preset.audioContainer.empty())
        return "Audio Only";
    if (preset.video.mode == Job::StreamMode::Copy)
        return "Stream Copy";
    if (preset.name == "XAVC 4:2:2")
        return "Broadcast & Production";
    const auto &encoder = preset.video.codec;
    if (encoder.find("nvenc") != std::string::npos || encoder.find("qsv") != std::string::npos ||
        encoder.find("vaapi") != std::string::npos)
        return "Hardware Encoding";
    if (encoder == "libx264" || encoder == "libx265" || encoder == "libvpx-vp9" ||
        encoder == "libsvtav1")
        return "Web Video";
    return "Broadcast & Production";
}

inline std::string presetEncoderDescription(const CodecPreset &preset)
{
    if (!preset.audioContainer.empty())
        return ui::formatText("Audio-only export to .{}. Encoder: {}", {preset.audioContainer, preset.audioEncoder});
    if (preset.video.mode == Job::StreamMode::Copy)
        return ui::tr("Copies the video stream without re-encoding.");
    return ui::formatText("Encoder: {}", {preset.video.codec}) + " · " +
           ui::formatText("Output: {}", {"." + preset.videoContainer});
}

inline std::string localizedCodecUnavailableReason(std::string_view reason)
{
    if (reason == "AV1 NVENC requires a compatible NVIDIA GPU and driver.")
        return ui::tr("AV1 NVENC requires a compatible NVIDIA GPU and driver.");
    constexpr std::string_view missingEncoder = "Encoder is not installed: ";
    constexpr std::string_view missingFormat = "Output format is not installed: .";
    constexpr std::string_view unsupported = " does not support ";
    constexpr std::string_view supportedFormats = " in this FFmpeg build. Supported pixel formats: ";
    if (reason.substr(0, missingEncoder.size()) == missingEncoder)
        return ui::formatText("Encoder is not installed: {}", {reason.substr(missingEncoder.size())});
    if (reason.substr(0, missingFormat.size()) == missingFormat)
        return ui::formatText("Output format is not installed: .{}", {reason.substr(missingFormat.size())});
    constexpr std::string_view containerPrefix = "The .";
    constexpr std::string_view containerSeparator = " container cannot store ";
    constexpr std::string_view audioSuffix = " audio.";
    const auto separator = reason.find(containerSeparator, containerPrefix.size());
    if (reason.substr(0, containerPrefix.size()) == containerPrefix &&
        separator != std::string_view::npos && reason.size() >= separator + containerSeparator.size() + audioSuffix.size() &&
        reason.substr(reason.size() - audioSuffix.size()) == audioSuffix)
    {
        const auto codecStart = separator + containerSeparator.size();
        return ui::formatText("The .{} container cannot store {} audio.",
            {reason.substr(containerPrefix.size(), separator - containerPrefix.size()),
                reason.substr(codecStart, reason.size() - codecStart - audioSuffix.size())});
    }
    const auto pixel = reason.find(unsupported);
    const auto formats = reason.find(supportedFormats);
    if (pixel != std::string_view::npos && formats != std::string_view::npos && formats > pixel + unsupported.size())
        return ui::formatText("{} does not support {} in this FFmpeg build. Supported pixel formats: {}",
            {reason.substr(0, pixel), reason.substr(pixel + unsupported.size(), formats - pixel - unsupported.size()),
                reason.substr(formats + supportedFormats.size())});
    return std::string(reason);
}

inline std::string presetUnavailableHelp(const CodecPreset &preset, std::string reason, bool prompt = false)
{
    if (reason.empty())
        return reason;
    reason = localizedCodecUnavailableReason(reason);
    const auto sentenceEnd = reason.back() == '.' ? " " : ". ";
    for (const std::string prefix : {"Intel QSV ", "Intel VAAPI ", "NVENC "})
    {
        if (preset.name.rfind(prefix, 0) != 0)
            continue;
        const auto name = preset.name.substr(prefix.size());
        const auto &presets = codecs();
        for (std::size_t index = 0; index < presets.size(); ++index)
            if (presets[index].name == name && codecUnavailableReason(int(index)).empty())
                return reason + sentenceEnd + ui::formatText("Try the software preset {}.", {name});
        break;
    }
    return prompt ? reason + sentenceEnd + ui::tr("Select a supported codec variant.") : reason;
}

inline std::string presetSearchText(const CodecPreset &preset, const std::string &group)
{
    auto text = preset.name + " " + preset.video.codec + " " + group + " System Presets";
    if (ui::language != ui::Language::Source)
        text += " " + std::string(ui::tr(group.c_str())) + " " + ui::tr("System Presets");
    if (!preset.audioEncoder.empty())
        text += " ." + preset.audioContainer + " " + preset.audioEncoder;
    else
    {
        text += " ." + preset.videoContainer;
        const std::string audio = preset.defaultVideoAudio();
        if (audio != "copy")
            text += " " + audio + (audio == "libopus" ? " opus" : audio == "pcm_s24le" ? " pcm 24-bit" : "");
        if (preset.video.mode == Job::StreamMode::Copy)
            text += " passthrough";
    }
    return text;
}
}
