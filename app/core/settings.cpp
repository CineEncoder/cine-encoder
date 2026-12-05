// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include "media.h"
#include "files.h"
#include "third_party/tinyxml2/tinyxml2.h"
#include <fstream>
#include <limits>
#include <type_traits>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>
extern "C"
{
#include <libavutil/avutil.h>
}

namespace cine
{
namespace
{
Job::StreamOptions xdcamSettings()
{
    Job::StreamOptions video(
        "mpeg2video", "yuv422p", {{"profile", "0"}, {"flags", "ilme"}, {"b", "50M"}});
    video.fieldOrder = Job::FieldOrder::TopFirst;
    return video;
}

std::string number(double value)
{
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::setprecision(12) << value;
    return text.str();
}

double decimal(const std::string &value)
{
    std::istringstream text(value);
    text.imbue(std::locale::classic());
    double result;
    if (!(text >> result) || !std::isfinite(result) || !(text >> std::ws).eof())
        throw std::runtime_error("Invalid number: " + value);
    return result;
}
} // namespace

const std::vector<CodecPreset> &codecs()
{
    static const std::vector<CodecPreset> values = {
        {"H.265/HEVC 4:2:0 12 bit",
            Job::StreamOptions("libx265", "yuv420p12le", {{"profile", "main12"}}), {}, {}, {}, {}, "mp4"},
        {"H.265/HEVC 4:2:0 10 bit",
            Job::StreamOptions("libx265", "yuv420p10le", {{"profile", "main10"}}), {}, {}, {}, {}, "mp4"},
        {"H.265/HEVC 4:2:0 8 bit", Job::StreamOptions("libx265", "yuv420p", {{"profile", "main"}}), {}, {}, {}, {}, "mp4"},
        {"H.264/AVC 4:2:0 8 bit", Job::StreamOptions("libx264", "yuv420p", {{"profile", "high"}}), {}, {}, {}, {}, "mp4"},
        {"VP9 4:2:0 10 bit",
            Job::StreamOptions("libvpx-vp9", "yuv420p10le", {{"speed", "4"}, {"profile", "2"}}), {}, {}, {}, {}, "webm"},
        {"VP9 4:2:0 8 bit", Job::StreamOptions("libvpx-vp9", "yuv420p", {{"speed", "4"}}), {}, {}, {}, {}, "webm"},
        {"Intel QSV H.265/HEVC 4:2:0 10 bit",
            Job::StreamOptions("hevc_qsv", "", {{"profile", "main10"}}), {}, {}, {}, {}, "mp4"},
        {"Intel QSV H.265/HEVC 4:2:0 8 bit",
            Job::StreamOptions("hevc_qsv", "", {{"profile", "main"}}), {}, {}, {}, {}, "mp4"},
        {"Intel QSV H.264/AVC 4:2:0 8 bit",
            Job::StreamOptions("h264_qsv", "", {{"profile", "high"}}), {}, {}, {}, {}, "mp4"},
        {"Intel QSV VP9 4:2:0 10 bit", Job::StreamOptions("vp9_qsv", "", {{"profile", "2"}}), {}, {}, {}, {}, "webm"},
        {"Intel QSV VP9 4:2:0 8 bit", Job::StreamOptions("vp9_qsv", "", {}), {}, {}, {}, {}, "webm"},
        {"Intel QSV MPEG-2 4:2:0 8 bit",
            Job::StreamOptions("mpeg2_qsv", "", {{"profile", "high"}}), {}, {}, {}, {}, "ts"},
        {"Intel VAAPI H.264/AVC 4:2:0 8 bit",
            Job::StreamOptions("h264_vaapi", "", {{"profile", "high"}}), {}, {}, {}, {}, "mp4"},
        {"NVENC H.265/HEVC 4:2:0 10 bit",
            Job::StreamOptions("hevc_nvenc", "p010le", {{"profile", "main10"}}), {}, {}, {}, {}, "mp4"},
        {"NVENC H.265/HEVC 4:2:0 8 bit",
            Job::StreamOptions("hevc_nvenc", "yuv420p", {{"profile", "main"}}), {}, {}, {}, {}, "mp4"},
        {"NVENC H.264/AVC 4:2:0 8 bit",
            Job::StreamOptions("h264_nvenc", "yuv420p", {{"profile", "high"}}), {}, {}, {}, {}, "mp4"},
        {"ProRes Proxy", Job::StreamOptions("prores_ks", "yuv422p10le", {{"profile", "0"}}), {}, {}, {}, {}, "mov"},
        {"ProRes LT", Job::StreamOptions("prores_ks", "yuv422p10le", {{"profile", "1"}}), {}, {}, {}, {}, "mov"},
        {"ProRes Standard", Job::StreamOptions("prores_ks", "yuv422p10le", {{"profile", "2"}}), {}, {}, {}, {}, "mov"},
        {"ProRes HQ", Job::StreamOptions("prores_ks", "yuv422p10le", {{"profile", "3"}}), {}, {}, {}, {}, "mov"},
        {"ProRes 4444", Job::StreamOptions("prores_ks", "yuv444p10le", {{"profile", "4"}}), {}, {}, {}, {}, "mov"},
        {"ProRes 4444XQ", Job::StreamOptions("prores_ks", "yuv444p10le", {{"profile", "5"}}), {}, {}, {}, {}, "mov"},
        {"DNxHR LB", Job::StreamOptions("dnxhd", "yuv422p", {{"profile", "dnxhr_lb"}}), {}, {}, {}, {}, "mov"},
        {"DNxHR SQ", Job::StreamOptions("dnxhd", "yuv422p", {{"profile", "dnxhr_sq"}}), {}, {}, {}, {}, "mov"},
        {"DNxHR HQ", Job::StreamOptions("dnxhd", "yuv422p", {{"profile", "dnxhr_hq"}}), {}, {}, {}, {}, "mov"},
        {"DNxHR HQX", Job::StreamOptions("dnxhd", "yuv422p10le", {{"profile", "dnxhr_hqx"}}), {}, {}, {}, {}, "mov"},
        {"DNxHR 444", Job::StreamOptions("dnxhd", "yuv444p10le", {{"profile", "dnxhr_444"}}), {}, {}, {}, {}, "mov"},
        {"XDCAM HD422", xdcamSettings(), {}, {{"timecode", "01:00:00:00"}}, {}, {}, "mxf"},
        {"XAVC 4:2:2",
            Job::StreamOptions("libx264", "yuv422p",
                {{"me_method", "tesa"}, {"subq", "9"}, {"partitions", "all"},
                    {"direct-pred", "auto"}, {"psy", "0"}, {"g", "0"}, {"keyint_min", "0"},
                    {"x264opts", "filler:force-cfr"}, {"tune", "fastdecode"}}), {}, {}, {}, {}, "mov"},
        {"Source", Job::StreamOptions(), {{"movflags", "+write_colr"}}},
        {"SVT-AV1 4:2:0 10 bit", Job::StreamOptions("libsvtav1", "yuv420p10le"), {}, {}, {}, {}, "webm"},
        {"WAV PCM 16-bit", {}, {}, {}, "wav", "pcm_s16le"},
        {"FLAC Lossless", {}, {}, {}, "flac", "flac"},
        {"AAC 192 kbps", {}, {}, {}, "m4a", "aac"},
        {"FFV1 v3 + FLAC", Job::StreamOptions("ffv1", "", {{"level", "3"}, {"slicecrc", "1"}})},
        {"NVENC AV1 4:2:0 10 bit",
            Job::StreamOptions("av1_nvenc", "p010le"), {}, {}, {}, {}, "webm"}};
    return values;
}

const char *CodecPreset::defaultVideoAudio() const
{
    if (videoContainer == "mp4")
        return "aac";
    if (videoContainer == "webm")
        return "libopus";
    if (videoContainer == "mov" || videoContainer == "mxf")
        return "pcm_s24le";
    return video.codec == "ffv1" ? "flac" : "copy";
}

void EncodingSettings::selectSystemPreset(int index)
{
    const auto &preset = codecs().at(index);
    const auto directory = outputDirectory;
    const auto naming = outputNaming;
    *this = EncodingSettings{};
    outputDirectory = directory;
    outputNaming = naming;
    if (preset.audioContainer.empty())
    {
        codec = index;
        container = preset.videoContainer;
        audio = preset.defaultVideoAudio();
        if (preset.video.codec == "ffv1")
            rateMode = "auto";
        if (container == "mov" || container == "mxf")
            sampleRate = 48000;
        if (container == "mxf")
            subtitle = "none";
        return;
    }
    const auto source = std::find_if(codecs().begin(), codecs().end(), [](const auto &item)
    {
        return item.audioContainer.empty() && item.video.mode == Job::StreamMode::Copy;
    });
    codec = int(source - codecs().begin());
    container = preset.audioContainer;
    audio = preset.audioEncoder;
    subtitle = "none";
}

bool isVideoCodecPreset(int index)
{
    return index >= 0 && size_t(index) < codecs().size() && codecs()[index].audioContainer.empty();
}

bool EncodingSettings::cropRemovesFrame(int frameWidth, int frameHeight) const
{
    return (frameWidth > 0 && int64_t(cropLeft) + cropRight >= frameWidth) ||
           (frameHeight > 0 && int64_t(cropTop) + cropBottom >= frameHeight);
}

void EncodingSettings::apply(Job &job) const
{
    if (!isVideoCodecPreset(codec))
        throw std::runtime_error("Invalid codec preset");
    const auto &preset = codecs()[codec];
    job.video = preset.video;
    job.muxOptions = preset.muxOptions;
    job.metadata = preset.metadata;
    job.copyMetadata = copyMetadata;
    job.copyChapters = copyChapters;
    job.duration = duration;
    for (auto &input : job.inputs)
        input.start = start;
    if (!title.empty())
        job.metadata["title"] = title;
    if (!author.empty())
        job.metadata["artist"] = author;
    if (!performer.empty())
        job.metadata["performer"] = performer;
    if (!year.empty())
        job.metadata["date"] = year;
    if (!description.empty())
        job.metadata["description"] = description;
    std::string display = masteringDisplay, light = maxCll;
    if (!masteringPreset.empty())
    {
        if (minLuminance > maxLuminance)
            throw std::runtime_error("Minimum mastering luminance exceeds maximum luminance");
        if (masteringPreset == "display-p3")
            display = "G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)";
        else if (masteringPreset == "dci-p3")
            display = "G(13250,34500)B(7500,3000)R(34000,16000)WP(15700,17550)";
        else if (masteringPreset == "bt2020")
            display = "G(8500,39850)B(6550,2300)R(35400,14600)WP(15635,16450)";
        else if (masteringPreset == "bt709")
            display = "G(15000,30000)B(7500,3000)R(32000,16500)WP(15635,16450)";
        else
            throw std::runtime_error("Unknown mastering display preset");
        display += "L(" + std::to_string(std::llround(maxLuminance * 10000)) + "," +
                   std::to_string(std::llround(minLuminance * 10000)) + ")";
    }
    if (maxContentLight || maxFrameLight)
        light = std::to_string(maxContentLight) + "," + std::to_string(maxFrameLight);
    job.video.hdr = HdrMetadata::fromX265(display, light);
    const bool hasVideo = std::any_of(job.streams.begin(), job.streams.end(),
        [](const auto &stream)
        {
            return stream.type == Job::MediaType::Video;
        });
    const bool hasAudio = std::any_of(job.streams.begin(), job.streams.end(),
        [](const auto &stream)
        {
            return stream.type == Job::MediaType::Audio;
        });
    if (audioOnly() && !hasAudio)
        throw std::runtime_error("Select an audio track for audio-only export");
    if (singleAudioTrackOnly() &&
        std::count_if(job.streams.begin(), job.streams.end(),
            [](const auto &stream) { return stream.type == Job::MediaType::Audio; }) > 1)
        throw std::runtime_error("Select one audio track for ." + container + " export");
    if (hasVideo && job.video.mode == Job::StreamMode::Encode)
    {
        auto &options = job.video.options;
        const auto &encoder = job.video.codec;
        const bool software = encoder == "libx264" || encoder == "libx265" ||
                              encoder == "libvpx-vp9" || encoder == "libsvtav1";
        const bool nvenc = encoder.find("_nvenc") != std::string::npos;
        const bool qsv = encoder.find("_qsv") != std::string::npos;
        const bool vaapi = encoder.find("_vaapi") != std::string::npos;
        const bool useBitrate = rateMode == "bitrate" || rateMode == "cbr" || rateMode == "vbr";
        if (useBitrate && bitrate <= 0)
            throw std::runtime_error("Video bitrate must be greater than zero");
        if (minRate > 0 && maxRate > 0 && minRate > maxRate)
            throw std::runtime_error("Minimum bitrate exceeds maximum bitrate");
        if (useBitrate)
        {
            options["b"] = number(bitrate * 1000000);
            if (nvenc)
                options["rc"] = rateMode == "cbr" ? "cbr" : "vbr";
            if (rateMode == "cbr")
            {
                options["minrate"] = options["maxrate"] = options["b"];
                options["bufsize"] = number((bufferSize > 0 ? bufferSize : bitrate * 2) * 1000000);
            }
        }
        else if (rateMode == "crf" && software)
        {
            options["crf"] = number(quality);
            if (encoder == "libvpx-vp9")
                options["b"] = "0";
        }
        else if (rateMode == "crf" && nvenc)
        {
            options["rc"] = "vbr";
            options["cq"] = number(quality);
            options["b"] = "0";
        }
        else if (rateMode == "crf" && qsv)
        {
            options["global_quality"] = number(quality);
        }
        else if (rateMode == "qp" || (rateMode == "crf" && vaapi))
        {
            if (encoder == "libx264" || encoder == "libx265" || nvenc || vaapi)
                options["qp"] = number(quality);
            else if (qsv)
            {
                options["flags"] = "+qscale";
                options["global_quality"] = number(quality * FF_QP2LAMBDA);
                if (encoder == "h264_qsv" || encoder == "hevc_qsv")
                    options["look_ahead"] = "0";
            }
            else
                throw std::runtime_error(
                    "Constant QP is supported by H.264/H.265, NVENC, QSV and VAAPI encoders");
            if (nvenc)
                options["rc"] = "constqp";
            if (vaapi)
                options["rc_mode"] = "CQP";
        }
        if (rateMode != "cbr")
        {
            if (minRate > 0)
                options["minrate"] = number(minRate * 1000000);
            if (maxRate > 0)
                options["maxrate"] = number(maxRate * 1000000);
        }
        if (bufferSize > 0)
            options["bufsize"] = number(bufferSize * 1000000);
        if (twoPass && (rateMode != "bitrate" || !software || encoder == "libsvtav1"))
            throw std::runtime_error(
                "Two passes require average bitrate and H.264, H.265 or VP9 software encoding");
        if (!speed.empty())
            options[encoder == "libvpx-vp9" ? "cpu-used" : "preset"] = speed;
        if (!profile.empty())
            options["profile"] = profile;
        if (encoder == "vp9_qsv")
        {
            // QSV's numeric profile IDs are offset from the VP9 profile numbers
            // stored by presets and displayed in the settings controls.
            const auto found = options.find("profile");
            if (found != options.end() && (found->second == "0" || found->second == "2"))
                found->second = "profile" + found->second;
        }
        if (!level.empty())
        {
            if (encoder == "libx265")
                options["x265-params"] = "level-idc=" + level;
            else if (qsv || vaapi || encoder == "libsvtav1")
                options["level"] = number(decimal(level) * 10);
            else
                options["level"] = level;
        }
        if (!pixelFormat.empty())
            job.video.pixelFormat = pixelFormat;
        if (nvencMultipass)
        {
            if (!nvenc)
                throw std::runtime_error("NVENC multipass requires an NVENC encoder");
            if (rateMode == "qp")
                throw std::runtime_error("NVENC multipass is not available in constant-QP mode");
            options["multipass"] = "fullres";
        }
        std::string filter;
        auto append = [&](const std::string &part)
        {
            if (!filter.empty())
                filter += ',';
            filter += part;
        };
        if (hasCrop())
            append("crop=iw-" + std::to_string(int64_t(cropLeft) + cropRight) + ":ih-" +
                   std::to_string(int64_t(cropTop) + cropBottom) + ":" + std::to_string(cropLeft) +
                   ":" + std::to_string(cropTop));
        if (width || height)
            append("scale=" + std::to_string(width ? width : -2) + ":" +
                   std::to_string(height ? height : -2));
        if (squarePixels)
            append("setsar=1");
        if (fps > 0)
        {
            if (frameRateMode == "interpolate")
                append("framerate=fps=" + number(fps));
            else if (frameRateMode == "mci")
                append("minterpolate=fps=" + number(fps) +
                       ":mi_mode=mci:mc_mode=aobmc:me_mode=bidir:vsbmc=1");
            else if (frameRateMode == "blend")
                append("minterpolate=fps=" + number(fps) + ":mi_mode=blend");
            else
                append("fps=" + number(fps));
        }
        std::string colorFilter;
        auto color = [&](bool convert, const std::string &value, const char *name)
        {
            if (!convert)
                return;
            if (value.empty())
                throw std::runtime_error(
                    "Select a target color property for each enabled conversion");
            if (!colorFilter.empty())
                colorFilter += ':';
            colorFilter += std::string(name) + '=' + value;
        };
        color(convertPrimaries, colorPrimaries, "p");
        color(convertTransfer, colorTransfer, "t");
        color(convertSpace, colorSpace, "m");
        if (!colorFilter.empty())
            append("zscale=" + colorFilter);
        if (!videoFilter.empty())
            append(videoFilter);
        job.video.filter = filter;
        if (!colorPrimaries.empty())
            options["color_primaries"] = colorPrimaries;
        if (!colorTransfer.empty())
            options["color_trc"] = colorTransfer;
        if (!colorSpace.empty())
            options["colorspace"] = colorSpace;
        if (!colorRange.empty())
            options["color_range"] = colorRange;
        // Advanced settings are one AVOption per line; values may contain '='.
        std::istringstream lines(videoOptions);
        std::string line;
        while (std::getline(lines, line))
        {
            if (line.empty())
                continue;
            const auto separator = line.find('=');
            if (separator == std::string::npos || separator == 0)
                throw std::runtime_error("Use name=value for each advanced encoder option");
            const auto name = line.substr(0, separator), value = line.substr(separator + 1);
            if (name == "x265-params" && !options[name].empty())
                options[name] += ':' + value;
            else
                options[name] = value;
        }
    }
    else if (hasVideo &&
             (twoPass || width || height || fps || !videoFilter.empty() || cropLeft || cropRight ||
                 cropTop || cropBottom || squarePixels || convertPrimaries || convertTransfer ||
                 convertSpace || !colorPrimaries.empty() || !colorTransfer.empty() ||
                 !colorSpace.empty() || !colorRange.empty() || !pixelFormat.empty() ||
                 !profile.empty() || !level.empty() || nvencMultipass || !videoOptions.empty()))
    {
        throw std::runtime_error(
            "Video filters, color tags and encoder overrides require video encoding");
    }
    if (hasAudio && audioCopyConflictsWithProcessing())
        throw std::runtime_error(
            "Audio filters, resampling and channel changes require an audio encoder");
    if (audio != "copy" && audio != "none")
    {
        const bool nativeOpus = audio == "libopus" && !encoderAvailable("libopus");
        job.audio = Job::StreamOptions(nativeOpus ? "opus" : audio);
        if (nativeOpus)
            job.audio.options["strict"] = "experimental";
        if (audio == "dca")
            job.audio.options["strict"] = "experimental";
        if (usesAudioBitrate())
            job.audio.options["b"] = std::to_string(int64_t(audioBitrate) * 1000);
        job.audio.channels = channels;
        if (sampleRate)
            job.audio.filter = "aresample=" + std::to_string(sampleRate);
        if (!audioFilter.empty())
        {
            if (!job.audio.filter.empty())
                job.audio.filter += ',';
            job.audio.filter += audioFilter;
        }
    }
    if (subtitle != "copy" && subtitle != "none")
        job.subtitle = Job::StreamOptions(subtitle);
    if (container == "mp4" || container == "mov")
        job.muxOptions["movflags"] = "+faststart+write_colr";
}

Job::Options EncodingSettings::values() const
{
    Job::Options result;
#define CINE_STRING(key) result[#key] = key;
#define CINE_NUMBER(key) result[#key] = number(key);
#define CINE_BOOL(key) result[#key] = key ? "1" : "0";
#include "settings_fields.inc"
#undef CINE_STRING
#undef CINE_NUMBER
#undef CINE_BOOL
    return result;
}

void EncodingSettings::assign(const Job::Options &values)
{
    auto next = *this;
    auto numeric = [&](const std::string &key, auto &target)
    {
        const auto it = values.find(key);
        if (it == values.end())
            return;
        const double value = decimal(it->second);
        using T = std::decay_t<decltype(target)>;
        if (value < 0 || value > double(std::numeric_limits<T>::max()) ||
            (std::is_integral_v<T> && std::floor(value) != value))
            throw std::runtime_error("Invalid setting: " + key);
        target = T(value);
    };
#define CINE_STRING(key)                                                                           \
    if (auto it = values.find(#key); it != values.end())                                           \
        next.key = it->second;
#define CINE_NUMBER(key) numeric(#key, next.key);
#define CINE_BOOL(key)                                                                             \
    if (auto it = values.find(#key); it != values.end())                                           \
    {                                                                                              \
        if (it->second != "0" && it->second != "1")                                                \
            throw std::runtime_error("Invalid flag: " #key);                                       \
        next.key = it->second == "1";                                                              \
    }
#include "settings_fields.inc"
#undef CINE_STRING
#undef CINE_NUMBER
#undef CINE_BOOL
    if (!isVideoCodecPreset(next.codec))
        throw std::runtime_error("Invalid codec preset");
    if (next.container.empty() || next.container.find_first_not_of(
                                      "abcdefghijklmnopqrstuvwxyz0123456789") != std::string::npos)
        throw std::runtime_error("Invalid output container");
    *this = std::move(next);
}

SavedPresets loadPresets(const std::string &path)
{
    const auto file = std::filesystem::u8path(path);
    if (!std::filesystem::exists(file))
        return {};
    if (std::filesystem::file_size(file) > 1024 * 1024)
        throw std::runtime_error("Preset file is too large");
    std::ifstream input(file, std::ios::binary);
    input.imbue(std::locale::classic());
    if (!input)
        throw std::runtime_error("Cannot read preset file");
    const std::string text{std::istreambuf_iterator<char>(input), {}};
    if (input.bad())
        throw std::runtime_error("Cannot read preset file");
    tinyxml2::XMLDocument document(true, tinyxml2::PEDANTIC_WHITESPACE);
    if (text.find('\0') != std::string::npos ||
        document.Parse(text.data(), text.size()) != tinyxml2::XML_SUCCESS)
        throw std::runtime_error("Damaged XML preset file");
    const auto *root = document.RootElement();
    if (!root || std::string(root->Name()) != "cine-encoder-presets" ||
        !root->Attribute("version", "1") || root->NextSiblingElement())
        throw std::runtime_error("Unrecognized XML preset format");
    SavedPresets presets;
    for (const auto *preset = root->FirstChildElement(); preset;
        preset = preset->NextSiblingElement())
    {
        const auto *name = preset->Attribute("name");
        if (std::string(preset->Name()) != "preset" || !name || !*name || presets.count(name))
            throw std::runtime_error("Invalid or duplicate XML preset name");
        Job::Options values;
        for (const auto *setting = preset->FirstChildElement(); setting;
            setting = setting->NextSiblingElement())
        {
            const auto *key = setting->Attribute("name");
            if (std::string(setting->Name()) != "setting" || !key || !*key || values.count(key) ||
                setting->FirstChildElement())
                throw std::runtime_error("Invalid or duplicate XML preset setting");
            std::string value;
            for (const auto *node = setting->FirstChild(); node; node = node->NextSibling())
                if (const auto *part = node->ToText())
                    value += part->Value();
            values.emplace(key, std::move(value));
        }
        presets.emplace(name, std::move(values));
    }
    return presets;
}

void savePresets(const std::string &path, const SavedPresets &presets)
{
    tinyxml2::XMLDocument document;
    document.InsertEndChild(document.NewDeclaration("xml version=\"1.0\" encoding=\"UTF-8\""));
    auto *root = document.NewElement("cine-encoder-presets");
    root->SetAttribute("version", "1");
    document.InsertEndChild(root);
    auto checkText = [](const std::string &text)
    {
        for (unsigned char c : text)
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
                throw std::runtime_error("Invalid control character in preset");
    };
    for (const auto &[name, values] : presets)
    {
        if (name.empty())
            throw std::runtime_error("Empty preset name");
        checkText(name);
        auto *preset = document.NewElement("preset");
        preset->SetAttribute("name", name.c_str());
        root->InsertEndChild(preset);
        for (const auto &[key, value] : values)
        {
            if (key.empty())
                throw std::runtime_error("Empty preset setting name");
            checkText(key);
            checkText(value);
            auto *setting = document.NewElement("setting");
            setting->SetAttribute("name", key.c_str());
            setting->SetText(value.c_str());
            preset->InsertEndChild(setting);
        }
    }
    tinyxml2::XMLPrinter printer;
    document.Print(&printer);
    // XML normalizes literal CR characters on input; use references to retain CRLF values.
    std::string xml;
    for (const char *c = printer.CStr(); *c; ++c)
    {
        if (*c == '\r')
            xml += "&#13;";
        else
            xml += *c;
    }
    if (xml.size() > 1024 * 1024)
        throw std::runtime_error("Preset file is too large");
    const auto file = std::filesystem::absolute(std::filesystem::u8path(path));
    std::filesystem::create_directories(file.parent_path());
    const auto directory = temporaryDirectory(file.parent_path());
    try
    {
        const auto temp = directory / "settings";
        std::ofstream output(temp, std::ios::binary);
        output.imbue(std::locale::classic());
        output << xml;
        output.close();
        if (!output)
            throw std::runtime_error("Cannot save settings");
        publishFile(temp, file, true);
    }
    catch (...)
    {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
        throw;
    }
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}

void EncodingSettings::load(const std::string &path)
{
    const auto presets = loadPresets(path);
    if (presets.empty())
        return;
    const auto found = presets.find("Settings");
    if (found == presets.end())
        throw std::runtime_error("Settings preset is missing");
    assign(found->second);
}

void EncodingSettings::save(const std::string &path) const
{
    savePresets(path, {{"Settings", values()}});
}

void OutputNaming::load(const std::string &path)
{
    const auto presets = loadPresets(path);
    const auto found = presets.find("Output naming");
    if (found == presets.end())
        return;
    const auto &values = found->second;
    OutputNaming next;
    if (const auto it = values.find("nameMode"); it != values.end())
        next.useCustomName = it->second == "custom";
    if (const auto it = values.find("suffixMode"); it != values.end())
        next.useTimestamp = it->second == "timestamp";
    if (const auto it = values.find("customName"); it != values.end() && !it->second.empty())
        next.customName = it->second;
    if (const auto it = values.find("suffix"); it != values.end())
        next.suffix = it->second;
    if (next.valid())
        *this = std::move(next);
}

void OutputNaming::save(const std::string &path) const
{
    savePresets(path, {{"Output naming", {{"nameMode", useCustomName ? "custom" : "source"},
        {"suffixMode", useTimestamp ? "timestamp" : "index"}, {"customName", customName}, {"suffix", suffix}}}});
}
} // namespace cine
