// SPDX-License-Identifier: GPL-3.0-or-later
#include "encoding_choices.h"
#include "media.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <iomanip>
#include <locale>
#include <limits>
#include <sstream>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

namespace cine
{
namespace
{
constexpr double maximumBuffer = double(std::numeric_limits<int>::max()) / 1000000;

const AVOutputFormat *outputFormat(const std::string &extension)
{
    const auto filename = "output." + extension;
    return av_guess_format(nullptr, filename.c_str(), nullptr);
}

bool contains(const SettingChoices &choices, const std::string &value)
{
    return std::any_of(choices.begin(), choices.end(),
        [&](const auto &choice)
        {
            return choice.first == value;
        });
}

SettingChoices values(std::initializer_list<const char *> names)
{
    SettingChoices result;
    for (const auto *name : names)
        result.emplace_back(name, name);
    return result;
}

std::string number(double value)
{
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::setprecision(12) << value;
    return text.str();
}

SettingChoices numericChoices(bool enabled, std::vector<double> values, double current,
    double minimum, double maximum, const char *unit = "", const char *zero = "Auto",
    const char *disabled = "Codec default")
{
    if (!enabled)
        return {{number(current), disabled}};
    if (std::isfinite(current) && current >= minimum && current <= maximum)
        values.push_back(current);
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    SettingChoices result;
    for (double value : values)
        if (value >= minimum && value <= maximum)
        {
            const auto text = number(value);
            result.emplace_back(text, value == 0 && *zero ? zero : text + unit);
        }
    return result;
}

std::string presetOption(const CodecPreset &preset, const char *name)
{
    const auto found = preset.video.options.find(name);
    return found == preset.video.options.end() ? "" : found->second;
}

// Inspect the installed FFmpeg without opening an encoder or requiring a GPU.
const AVOption *privateOption(const AVCodec *codec, const char *name)
{
    if (!codec || !codec->priv_class)
        return nullptr;
    const AVClass *optionClass = codec->priv_class;
    return av_opt_find(&optionClass, name, nullptr, 0, AV_OPT_SEARCH_FAKE_OBJ);
}

SettingChoices pixelFormats(const AVCodec *codec)
{
    SettingChoices result;
    if (!codec)
        return result;
    for (const auto &format : encoderPixelFormats(codec->name))
    {
        const auto *description = av_pix_fmt_desc_get(av_get_pix_fmt(format.c_str()));
        if (description && !(description->flags & AV_PIX_FMT_FLAG_HWACCEL))
            result.emplace_back(format, format);
    }
    return result;
}

SettingChoices profiles(const std::string &encoder, const std::string &format)
{
    const auto *description = av_pix_fmt_desc_get(av_get_pix_fmt(format.c_str()));
    if (!description)
        return {};
    const int depth = description->comp[0].depth;
    const bool yuv420 = description->log2_chroma_w == 1 && description->log2_chroma_h == 1;
    const bool yuv422 = description->log2_chroma_w == 1 && description->log2_chroma_h == 0;
    if (encoder == "libx264")
    {
        if (yuv420)
            return depth == 8 ? values({"baseline", "main", "high"}) : values({"high10"});
        return yuv422 ? values({"high422"}) : values({"high444"});
    }
    if (encoder == "libx265")
    {
        if (yuv420)
            return values({depth == 8 ? "main" : depth == 10 ? "main10" : "main12"});
        if (yuv422)
            return values({depth <= 10 ? "main422-10" : "main422-12"});
        return values({depth == 8 ? "main444-8" : depth == 10 ? "main444-10" : "main444-12"});
    }
    if (encoder == "libvpx-vp9" || encoder == "vp9_qsv")
        return values({yuv420 ? (depth == 8 ? "0" : "2") : (depth == 8 ? "1" : "3")});
    if (encoder == "libsvtav1")
        return {{"0", "Main"}};
    if (encoder == "prores_ks")
        return yuv422 ? SettingChoices{{"0", "Proxy"}, {"1", "LT"}, {"2", "Standard"}, {"3", "HQ"}}
                      : SettingChoices{{"4", "4444"}, {"5", "4444 XQ"}};
    if (encoder == "dnxhd")
    {
        if (!yuv422)
            return {{"dnxhr_444", "DNxHR 444"}};
        if (depth == 10)
            return {{"dnxhr_hqx", "DNxHR HQX"}};
        return {{"dnxhr_lb", "DNxHR LB"}, {"dnxhr_sq", "DNxHR SQ"}, {"dnxhr_hq", "DNxHR HQ"}};
    }
    if (encoder == "mpeg2video")
        return yuv422 ? SettingChoices{{"0", "4:2:2"}}
                      : SettingChoices{{"4", "Main"}, {"1", "High"}};
    if (encoder == "mpeg2_qsv")
        return values({"main", "high", "simple"});
    if (encoder == "h264_nvenc" || encoder == "h264_qsv" || encoder == "h264_vaapi")
        return yuv420 ? values({"baseline", "main", "high"}) : values({"high444p"});
    if (encoder == "hevc_nvenc" || encoder == "hevc_qsv")
        return yuv420 ? values({depth == 8 ? "main" : "main10"}) : values({"rext"});
    return {};
}
} // namespace

std::string codecUnavailableReason(int index)
{
    static const auto reasons = []
    {
        std::vector<std::string> result;
        for (const auto &preset : codecs())
        {
            if (preset.audioEncoder.empty())
                result.push_back(videoEncoderUnavailableReason(preset.video));
            else if (!outputFormat(preset.audioContainer))
                result.push_back("Output format is not installed: ." + preset.audioContainer);
            else if (!encoderAvailable(preset.audioEncoder))
                result.push_back("Encoder is not installed: " + preset.audioEncoder);
            else if (containerCodecUnsupported(preset.audioContainer, preset.audioEncoder, false))
                result.push_back("The ." + preset.audioContainer + " container cannot store " + preset.audioEncoder + " audio.");
            else
                result.emplace_back();
        }
        return result;
    }();
    return reasons.at(index);
}

bool containerCodecUnsupported(const std::string &container, const std::string &codec, bool copy)
{
    const auto *descriptor = copy ? avcodec_descriptor_get_by_name(codec.c_str()) : nullptr;
    const auto *encoder = copy ? nullptr : avcodec_find_encoder_by_name(codec.c_str());
    const auto codecId = descriptor ? descriptor->id : encoder ? encoder->id : AV_CODEC_ID_NONE;
    // The native FLAC muxer accepts FLAC audio. Some builds return an
    // indeterminate result for other codecs instead of rejecting the pair.
    if (container == "flac" && codecId != AV_CODEC_ID_NONE)
        return codecId != AV_CODEC_ID_FLAC;
    const auto *muxer = outputFormat(container);
    return codecId != AV_CODEC_ID_NONE && muxer &&
           avformat_query_codec(muxer, codecId, FF_COMPLIANCE_NORMAL) == 0;
}

const SettingChoices &audioCodecChoices()
{
    static const SettingChoices choices{
        {"copy", "Copy selected tracks"}, {"none", "No audio"}, {"aac", "AAC"}, {"libopus", "Opus"},
        {"libmp3lame", "MP3"}, {"ac3", "AC-3"}, {"eac3", "E-AC-3"}, {"dca", "DTS"},
        {"flac", "FLAC"}, {"libvorbis", "Vorbis"}, {"pcm_s16le", "PCM 16-bit"},
        {"pcm_s24le", "PCM 24-bit"}, {"pcm_s32le", "PCM 32-bit"}};
    return choices;
}

const SettingChoices &subtitleCodecChoices()
{
    static const SettingChoices choices{
        {"copy", "Copy selected tracks"}, {"none", "No subtitles"}, {"mov_text", "MP4 timed text"},
        {"srt", "SubRip (SRT)"}, {"ass", "ASS"}, {"webvtt", "WebVTT"}};
    return choices;
}

EncodingChoices encodingChoices(const EncodingSettings &settings)
{
    EncodingChoices result;
    for (const auto *key : {"profile", "level", "pixelFormat", "speed"})
        result.options[key] = {{"", "Codec default"}};
    auto &rates = result.options["rateMode"];
    rates = {{"auto", "Codec default"}};
    const auto current = settings.values();
    auto &containers = result.options["container"];
    const auto &video = codecs().at(settings.codec).video;
    const auto *videoEncoder = avcodec_find_encoder_by_name(video.codec.c_str());
    for (const auto &[extension, label] : SettingChoices{{"mkv", "Matroska (.mkv)"},
             {"mp4", "MP4"}, {"mov", "QuickTime (.mov)"}, {"webm", "WebM"},
             {"mxf", "MXF"}, {"avi", "AVI"}, {"ts", "MPEG-TS"}})
    {
        const auto *muxer = av_guess_format(extension == "ts" ? "mpegts" :
            extension == "mkv" ? "matroska" : extension.c_str(), nullptr, nullptr);
        if (muxer && (video.mode == Job::StreamMode::Copy ||
            (videoEncoder && avformat_query_codec(muxer, videoEncoder->id, FF_COMPLIANCE_NORMAL) > 0)))
            containers.emplace_back(extension, label);
    }
    for (const auto &[extension, label] : SettingChoices{{"wav", "WAV (audio)"},
             {"flac", "FLAC (audio)"}, {"mp3", "MP3 (audio)"}, {"m4a", "M4A (audio)"}})
    {
        if (outputFormat(extension))
            containers.emplace_back(extension, label);
    }
    if (containers.empty())
        containers.emplace_back(settings.container, "Unavailable in this FFmpeg build");
    for (const auto *key : {"quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        result.options[key] = {{current.at(key), "Codec default"}};
    if (!codecUnavailableReason(settings.codec).empty())
    {
        // Keep unavailable saved settings intact until the user selects another
        // variant; never silently turn a 10-bit request into an 8-bit encode.
        for (auto &[key, options] : result.options)
            options = {{current.at(key), "Unavailable in this FFmpeg build"}};
        return result;
    }
    const auto &preset = codecs().at(settings.codec);
    if (settings.audioOnly() || preset.video.mode != Job::StreamMode::Encode)
        return result;
    result.encoding = true;
    const auto &encoder = preset.video.codec;
    const auto *codec = avcodec_find_encoder_by_name(encoder.c_str());
    const bool qsv = encoder.find("_qsv") != std::string::npos;
    const bool vaapi = encoder.find("_vaapi") != std::string::npos;
    const bool nvenc = encoder.find("_nvenc") != std::string::npos;
    const bool avc = encoder.find("264") != std::string::npos;
    const bool hevc =
        encoder.find("265") != std::string::npos || encoder.find("hevc") != std::string::npos;
    const bool vp9 = encoder.find("vp9") != std::string::npos;
    const bool software = encoder == "libx264" || encoder == "libx265" || encoder == "libvpx-vp9";

    auto &pixels = result.options["pixelFormat"];
    // QSV/VAAPI upload surfaces are selected by the backend from the profile.
    if (!qsv && !vaapi)
    {
        auto supported = pixelFormats(codec);
        if (encoder == "h264_nvenc")
            supported.erase(std::remove_if(supported.begin(), supported.end(),
                                [](const auto &choice)
                                {
                                    const auto *description =
                                        av_pix_fmt_desc_get(av_get_pix_fmt(choice.first.c_str()));
                                    return !description || description->comp[0].depth != 8;
                                }),
                supported.end());
        pixels.insert(pixels.end(), supported.begin(), supported.end());
    }
    auto format = preset.video.pixelFormat;
    if (qsv || vaapi)
    {
        const auto profile = presetOption(preset, "profile");
        format = profile == "main10" || profile == "2" ? "p010le" : "nv12";
    }
    if (!settings.pixelFormat.empty() && contains(pixels, settings.pixelFormat))
        format = settings.pixelFormat;
    auto compatible = profiles(encoder, format);
    auto &profileChoices = result.options["profile"];
    const auto defaultProfile = presetOption(preset, "profile");
    // A changed pixel format can make the variant's inherited profile invalid.
    if (!defaultProfile.empty() && !contains(compatible, defaultProfile) && !compatible.empty())
        profileChoices.clear();
    profileChoices.insert(profileChoices.end(), compatible.begin(), compatible.end());

    auto &levels = result.options["level"];
    SettingChoices supportedLevels;
    if (avc)
        supportedLevels = values({"1", "1.1", "1.2", "1.3", "2", "2.1", "2.2", "3", "3.1", "3.2",
            "4", "4.1", "4.2", "5", "5.1", "5.2", "6", "6.1", "6.2"});
    else if (hevc)
        supportedLevels =
            values({"1", "2", "2.1", "3", "3.1", "4", "4.1", "5", "5.1", "5.2", "6", "6.1", "6.2"});
    else if (encoder == "libsvtav1")
        supportedLevels = values({"2", "2.1", "3", "3.1", "4", "4.1", "5", "5.1", "5.2", "5.3", "6",
            "6.1", "6.2", "6.3"});
    // libvpx has no level AVOption. Do not offer H.264 levels to other codecs.
    levels.insert(levels.end(), supportedLevels.begin(), supportedLevels.end());

    auto &speeds = result.options["speed"];
    if (encoder == "libx264" || encoder == "libx265")
    {
        auto names = values({"ultrafast", "superfast", "veryfast", "faster", "fast", "medium",
            "slow", "slower", "veryslow"});
        if (encoder == "libx264")
            names.emplace_back("placebo", "placebo");
        speeds.insert(speeds.end(), names.begin(), names.end());
    }
    else if (encoder == "libvpx-vp9" || encoder == "libsvtav1")
    {
        const auto *option = privateOption(codec, vp9 ? "cpu-used" : "preset");
        const int maximum = option ? int(option->max) : (vp9 ? 9 : 13);
        for (int i = 0; i <= maximum; ++i)
            speeds.emplace_back(std::to_string(i), std::to_string(i));
    }
    else if (qsv || nvenc)
    {
        // Constants reflect the installed FFmpeg/SDK, including older NVENC presets.
        const auto *option = privateOption(codec, "preset");
        if (option && option->unit)
        {
            const AVOption *item = nullptr;
            const AVClass *optionClass = codec->priv_class;
            while ((item = av_opt_next(&optionClass, item)))
                if (item->type == AV_OPT_TYPE_CONST && item->unit &&
                    std::strcmp(item->unit, option->unit) == 0)
                    speeds.emplace_back(item->name, item->name);
        }
    }
    if (software || encoder == "libsvtav1" || nvenc || (qsv && encoder != "mpeg2_qsv"))
        rates.emplace_back("crf", qsv ? "Constant quality (ICQ)" : "Constant quality (CRF / CQ)");
    if (software || encoder == "libsvtav1" || nvenc || qsv || vaapi || encoder == "mpeg2video")
    {
        rates.emplace_back("bitrate", "Average bitrate (ABR)");
        rates.emplace_back("cbr", "Constant bitrate (CBR)");
        rates.emplace_back("vbr", "Variable bitrate (VBR)");
    }
    if (encoder == "libx264" || encoder == "libx265" || nvenc || qsv || vaapi)
        rates.emplace_back("qp", "Constant QP");
    result.maximumQuality = vp9 || encoder == "libsvtav1" || encoder == "av1_nvenc" ? 63 : 51;
    const bool supportedMode = contains(rates, settings.rateMode);
    result.quality = supportedMode && (settings.rateMode == "crf" || settings.rateMode == "qp");
    result.bitrate = supportedMode && (settings.rateMode == "bitrate" ||
                                          settings.rateMode == "cbr" || settings.rateMode == "vbr");
    result.fractionalQuality =
        settings.rateMode == "crf" && (encoder == "libx264" || encoder == "libx265" || nvenc);
    if (result.quality)
        result.qualityLabel = settings.rateMode == "qp" ? "Quantizer (QP)"
                            : qsv ? "Quality (ICQ)"
                            : nvenc ? "Quality (CQ)" : "Quality (CRF)";
    if (result.bitrate)
        result.bitrateLabel = settings.rateMode == "cbr" ? "Constant video bitrate (Mbit/s)"
                            : settings.rateMode == "bitrate" ? "Average video bitrate (Mbit/s)"
                                                             : "Target video bitrate (Mbit/s)";
    if (qsv && settings.rateMode == "crf")
        result.minimumQuality = 1;
    if (encoder == "mpeg2_qsv")
        result.maximumQuality = 31;
    // Lossless x264 requires High 4:4:4 Predictive, even with 4:2:0 input.
    if (encoder == "libx264" && settings.profile != "high444")
        result.minimumQuality = 1;
    const bool cbr = settings.rateMode == "cbr";
    result.minimumRate =
        result.bitrate && !cbr && (encoder == "libvpx-vp9" || encoder == "mpeg2video");
    result.maximumRate =
        !cbr && (result.bitrate || (result.quality && settings.rateMode == "crf" &&
                                       (encoder == "libx264" || encoder == "libx265" || nvenc)));
    result.buffer = result.bitrate || (result.maximumRate && settings.maxRate > 0);
    result.twoPass = software && settings.rateMode == "bitrate";
    result.nvencMultipass = nvenc && settings.rateMode != "qp" && settings.rateMode != "auto";

    std::vector<double> qualities;
    const double step = result.fractionalQuality ? 0.5 : 1;
    for (double value = result.minimumQuality; value <= result.maximumQuality; value += step)
        qualities.push_back(value);
    // Integer quantizers must not retain fractional CRF values from another codec.
    const double quality = result.quality && !result.fractionalQuality
                               ? std::round(settings.quality)
                               : settings.quality;
    result.options["quality"] = numericChoices(
        result.quality, qualities, quality, result.minimumQuality, result.maximumQuality, "", "");
    const std::vector<double> bitrates{0, 0.1, 0.2, 0.25, 0.3, 0.5, 0.75, 1, 1.5, 2, 2.5, 3, 4, 5,
        6, 8, 10, 12, 15, 16, 18, 20, 24, 25, 30, 35, 40, 50, 60, 75, 80, 100, 120, 150, 200, 250,
        300, 400, 500, 600, 800, 1000};
    result.options["bitrate"] =
        numericChoices(result.bitrate, bitrates, settings.bitrate, 0.001, 1000, " Mbit/s");
    result.options["minRate"] = numericChoices(result.minimumRate, bitrates, settings.minRate, 0,
        settings.maxRate > 0 ? std::min(settings.maxRate, 1000.0) : 1000, " Mbit/s", "Auto",
        cbr ? "Matches target bitrate" : "Not used in this mode");
    auto maximumRates = bitrates;
    maximumRates.erase(std::remove_if(maximumRates.begin(), maximumRates.end(),
                           [&](double value)
                           {
                               return value != 0 && value < settings.minRate;
                           }),
        maximumRates.end());
    const double maximumRate =
        settings.maxRate > 0 && settings.maxRate < settings.minRate ? 0 : settings.maxRate;
    result.options["maxRate"] = numericChoices(result.maximumRate, maximumRates, maximumRate, 0,
        1000, " Mbit/s", "Auto", cbr ? "Matches target bitrate" : "Not used in this mode");
    result.options["bufferSize"] = numericChoices(result.buffer,
        {0, 0.1, 0.2, 0.25, 0.5, 0.6, 1, 2, 4, 8, 10, 16, 20, 32, 40, 50, 64, 100, 128, 200, 256,
            500, 1000, 2000},
        settings.bufferSize, 0, maximumBuffer, " Mbit", "Auto", "Not used in this mode");
    return result;
}

void constrainEncodingSettings(EncodingSettings &settings)
{
    if (!codecUnavailableReason(settings.codec).empty())
        return;
    const auto choices = encodingChoices(settings);
    auto select = [&](const char *key, std::string &value)
    {
        const auto &options = choices.options.at(key);
        if (!contains(options, value))
            value = options.front().first;
    };
    select("pixelFormat", settings.pixelFormat);
    select("container", settings.container);
    select("profile", settings.profile);
    select("level", settings.level);
    select("speed", settings.speed);
    select("rateMode", settings.rateMode);
    const auto effective = encodingChoices(settings);
    settings.twoPass = settings.twoPass && effective.twoPass;
    settings.nvencMultipass = settings.nvencMultipass && effective.nvencMultipass;
    if (effective.quality)
    {
        settings.quality =
            std::clamp(settings.quality, effective.minimumQuality, effective.maximumQuality);
        if (!effective.fractionalQuality)
            settings.quality = std::round(settings.quality);
    }
    settings.bitrate = std::clamp(settings.bitrate, 0.001, 1000.0);
    settings.minRate = effective.minimumRate ? std::clamp(settings.minRate, 0.0, 1000.0) : 0;
    settings.maxRate = effective.maximumRate ? std::clamp(settings.maxRate, 0.0, 1000.0) : 0;
    if (settings.maxRate > 0 && settings.minRate > settings.maxRate)
        settings.minRate = settings.maxRate;
    settings.bufferSize =
        encodingChoices(settings).buffer ? std::clamp(settings.bufferSize, 0.0, maximumBuffer) : 0;
    if (!effective.encoding)
    {
        settings.width = settings.height = 0;
        settings.cropLeft = settings.cropRight = settings.cropTop = settings.cropBottom = 0;
        settings.fps = 0;
        settings.squarePixels = settings.convertPrimaries = settings.convertTransfer =
            settings.convertSpace = false;
        settings.videoFilter.clear();
        settings.videoOptions.clear();
        settings.colorPrimaries.clear();
        settings.colorTransfer.clear();
        settings.colorSpace.clear();
        settings.colorRange.clear();
    }
}
} // namespace cine
