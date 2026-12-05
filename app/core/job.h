// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CINE_CORE_JOB_H
#define CINE_CORE_JOB_H

#include <map>
#include <string>
#include <vector>
#include <cstdint>
#include "hdr.h"

namespace cine
{

// A value-owned media job. Text values are native AVOptions, codec/format
// names or libavfilter expressions, never command-line arguments.
struct Job
{
    using Options = std::map<std::string, std::string>;
    enum class MediaType
    {
        Video,
        Audio,
        Subtitle
    };
    enum class StreamMode
    {
        Copy,
        Encode
    };
    enum class Pass
    {
        Single,
        First,
        Second
    };
    enum class FieldOrder
    {
        Source,
        TopFirst,
        BottomFirst
    };

    struct Input
    {
        explicit Input(const std::string &path = {}, double start = 0, const Options &options = {})
            : path(path), start(start), options(options)
        {
        }

        std::string path;
        double start;
        Options options;
    };

    struct StreamOptions
    {
        StreamOptions() = default;

        explicit StreamOptions(const std::string &codec, const std::string &pixelFormat = {},
            const Options &options = {})
            : mode(StreamMode::Encode), codec(codec), pixelFormat(pixelFormat), options(options)
        {
        }

        StreamMode mode = StreamMode::Copy;
        std::string codec;
        std::string filter;
        std::string pixelFormat;
        std::string codecTag;
        Options options;
        int channels = 0;
        HdrMetadata hdr;
        Pass pass = Pass::Single;
        FieldOrder fieldOrder = FieldOrder::Source;
    };

    struct StreamMapping
    {
        StreamMapping() : StreamMapping(-1, MediaType::Video)
        {
        }

        StreamMapping(int input, MediaType type, int ordinal = -1, bool optional = false)
            : input(input), type(type), ordinal(ordinal), optional(optional)
        {
        }

        int input;
        MediaType type;
        int ordinal; // Index within this media type; -1 selects all of that type.
        bool optional;
        Options metadata;
        int disposition = -1; // -1 preserves the source flags, 0 clears them.
    };

    std::vector<Input> inputs;
    std::vector<StreamMapping> streams; // Explicit selection, in output order.
    std::string output;
    std::string format;
    StreamOptions video, audio, subtitle;
    Options muxOptions;
    Options metadata;
    std::string passLogPrefix;
    bool copyMetadata = true;
    bool copyChapters = true;
    int64_t maxVideoFrames = 0;
    double duration = 0;

    void validate() const;
    std::string description() const;
};

} // namespace cine

#endif
