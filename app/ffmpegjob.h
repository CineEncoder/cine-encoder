// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FFMPEGJOB_H
#define FFMPEGJOB_H

#include <QMap>
#include <QString>
#include <QVector>

// A value-owned media job. Text values are native AVOptions, codec/format
// names or libavfilter expressions, never command-line arguments.
struct FFmpegJob
{
    using Options = QMap<QString, QString>;
    enum class MediaType { Video, Audio, Subtitle };
    enum class StreamMode { Copy, Encode };
    enum class Pass { Single, First, Second };
    enum class FieldOrder { Source, TopFirst, BottomFirst };

    struct Input {
        explicit Input(const QString &path = {}, double start = 0, const Options &options = {})
            : path(path), start(start), options(options) {}
        QString path;
        double start;
        Options options;
    };
    struct StreamOptions {
        StreamOptions() = default;
        explicit StreamOptions(const QString &codec, const QString &pixelFormat = {}, const Options &options = {})
            : mode(StreamMode::Encode), codec(codec), pixelFormat(pixelFormat), options(options) {}
        StreamMode mode = StreamMode::Copy;
        QString codec;
        QString filter;
        QString pixelFormat;
        QString codecTag;
        Options options;
        int channels = 0;
        Pass pass = Pass::Single;
        FieldOrder fieldOrder = FieldOrder::Source;
    };
    struct StreamMapping {
        // Qt 5.9's QVector requires default construction when reallocating.
        // Keep an unset mapping invalid until its input is explicitly selected.
        StreamMapping() : StreamMapping(-1, MediaType::Video) {}
        StreamMapping(int input, MediaType type, int ordinal = -1, bool optional = false)
            : input(input), type(type), ordinal(ordinal), optional(optional) {}
        int input;
        MediaType type;
        int ordinal; // Index within this media type; -1 selects all of that type.
        bool optional;
        Options metadata;
        int disposition = -1; // -1 preserves the source flags, 0 clears them.
    };

    QVector<Input> inputs;
    QVector<StreamMapping> streams; // Explicit selection, in output order.
    QString output;
    QString format;
    StreamOptions video, audio, subtitle;
    Options muxOptions;
    Options metadata;
    QString passLogPrefix;
    bool copyMetadata = true;
    bool copyChapters = true;
    qint64 maxVideoFrames = 0;
    double duration = 0;

    void validate() const;
    QString description() const;
};

#endif
