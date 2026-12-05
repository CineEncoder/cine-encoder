// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpegjob.h"
#include <QStringList>
#include <cmath>
#include <stdexcept>

void FFmpegJob::validate() const
{
    if (inputs.isEmpty() || (output.isEmpty() && format != "null"))
        throw std::runtime_error("Input and output paths are required");
    if (!std::isfinite(duration) || duration < 0 || maxVideoFrames < 0)
        throw std::runtime_error("Invalid encoding duration or frame limit");
    for (const Input &input : inputs) {
        if (input.path.isEmpty() || !std::isfinite(input.start) || input.start < 0)
            throw std::runtime_error("Invalid input path or seek position");
    }
    if (streams.isEmpty()) throw std::runtime_error("No streams selected for the output");
    for (const StreamMapping &stream : streams) {
        if (stream.input < 0 || stream.input >= inputs.size() || stream.ordinal < -1)
            throw std::runtime_error("Invalid stream selection");
        const StreamOptions *settings = nullptr;
        switch (stream.type) {
        case MediaType::Video: settings = &video; break;
        case MediaType::Audio: settings = &audio; break;
        case MediaType::Subtitle: settings = &subtitle; break;
        }
        if (!settings) throw std::runtime_error("Invalid media type");
        if (settings->mode == StreamMode::Encode && settings->codec.isEmpty())
            throw std::runtime_error("An encoder name is required");
        if (settings->pass != Pass::Single &&
            (settings->mode != StreamMode::Encode || passLogPrefix.isEmpty()))
            throw std::runtime_error("Two-pass encoding needs an encoder and a statistics path");
    }
}

QString FFmpegJob::description() const
{
    QStringList lines;
    for (const Input &input : inputs)
        lines << QString("Input: %1 (start: %2 s)").arg(input.path).arg(input.start);
    lines << QString("Output: %1").arg(format == "null" ? "first-pass analysis" : output);
    for (const StreamMapping &stream : streams) {
        const char *type = stream.type == MediaType::Video ? "Video" : stream.type == MediaType::Audio ? "Audio" : "Subtitle";
        const StreamOptions &settings = stream.type == MediaType::Video ? video : stream.type == MediaType::Audio ? audio : subtitle;
        lines << QString("%1, input %2, track %3: %4").arg(type).arg(stream.input)
            .arg(stream.ordinal < 0 ? "all" : QString::number(stream.ordinal))
            .arg(settings.mode == StreamMode::Copy ? "stream copy" : settings.codec);
        if (!settings.filter.isEmpty()) lines << "Filter: " + settings.filter;
        for (auto i = settings.options.cbegin(); i != settings.options.cend(); ++i)
            lines << QString("  %1 = %2").arg(i.key(), i.value());
    }
    return lines.join('\n');
}
