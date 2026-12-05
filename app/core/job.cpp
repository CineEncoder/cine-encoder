// SPDX-License-Identifier: GPL-3.0-or-later
#include "job.h"
#include "media.h"
#include <sstream>

#include <cmath>
#include <stdexcept>

namespace cine
{

void Job::validate() const
{
    if (inputs.empty() || (output.empty() && format != "null"))
        throw std::runtime_error("Input and output paths are required");
    if (!std::isfinite(duration) || duration < 0 || maxVideoFrames < 0)
        throw std::runtime_error("Invalid encoding duration or frame limit");
    for (const Input &input : inputs)
    {
        if (input.path.empty() || !std::isfinite(input.start) || input.start < 0)
            throw std::runtime_error("Invalid input path or seek position");
    }
    if (streams.empty())
        throw std::runtime_error("No streams selected for the output");
    video.hdr.validate();
    for (const StreamMapping &stream : streams)
    {
        if (stream.input < 0 || static_cast<size_t>(stream.input) >= inputs.size() ||
            stream.ordinal < -1)
            throw std::runtime_error("Invalid stream selection");
        const StreamOptions *settings = nullptr;
        switch (stream.type)
        {
            case MediaType::Video:
                settings = &video;
                break;
            case MediaType::Audio:
                settings = &audio;
                break;
            case MediaType::Subtitle:
                settings = &subtitle;
                break;
        }
        if (!settings)
            throw std::runtime_error("Invalid media type");
        if (settings->mode == StreamMode::Encode && settings->codec.empty())
            throw std::runtime_error("An encoder name is required");
        if (stream.type == MediaType::Video)
            if (const auto reason = videoEncoderUnavailableReason(*settings); !reason.empty())
                throw std::runtime_error(reason);
        if (settings->pass != Pass::Single &&
            (settings->mode != StreamMode::Encode || passLogPrefix.empty()))
            throw std::runtime_error("Two-pass encoding needs an encoder and a statistics path");
    }
}

std::string Job::description() const
{
    std::ostringstream text;
    for (const auto &input : inputs)
        text << "Input: " << input.path << " (start: " << input.start << " s)\n";
    text << "Output: " << (format == "null" ? "first-pass analysis" : output) << '\n';
    for (const auto &stream : streams)
    {
        const char *type = stream.type == MediaType::Video   ? "Video"
                           : stream.type == MediaType::Audio ? "Audio"
                                                             : "Subtitle";
        const auto &settings = stream.type == MediaType::Video   ? video
                               : stream.type == MediaType::Audio ? audio
                                                                 : subtitle;
        text << type << ", input " << stream.input << ", track " << stream.ordinal << ": "
             << (settings.mode == StreamMode::Copy ? "stream copy" : settings.codec) << '\n';
        if (!settings.filter.empty())
            text << "Filter: " << settings.filter << '\n';
        for (const auto &option : settings.options)
            text << "  " << option.first << " = " << option.second << '\n';
    }
    return text.str();
}
} // namespace cine
