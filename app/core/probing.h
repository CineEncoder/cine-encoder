// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
extern "C"
{
#include <libavformat/avformat.h>
}

namespace cine
{
inline void configureInputProbing(AVFormatContext *input)
{
    // High-bitrate TS video can exhaust FFmpeg's default 5 MB probe before
    // the first audio packet. Bound both byte and timestamp coverage instead.
    input->probesize = 32LL * 1024 * 1024;
    input->max_analyze_duration = 30LL * AV_TIME_BASE;
}
} // namespace cine
