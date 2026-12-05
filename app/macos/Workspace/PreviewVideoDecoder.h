// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cine::macos
{
bool previewIsAttachedPicture(int disposition);

struct PreviewFrameSize
{
    int width = 1280;
    int height = 720;
};

struct PreviewVideoFrame
{
    int width = 0;
    int height = 0;
    double seconds = 0;
    std::vector<std::uint8_t> bgra;
};

// Use from a single decoding worker. Cancellation flags are the only shared
// state. After a superseded read, seek again before continuing that stream.
class PreviewVideoDecoder
{
public:
    PreviewVideoDecoder(const std::string &path, std::shared_ptr<std::atomic_bool> cancelled);
    ~PreviewVideoDecoder();
    void seek(double seconds);
    bool read(PreviewVideoFrame &output, const std::atomic_bool *superseded = nullptr,
        PreviewFrameSize bounds = {}, double playbackPosition = 0);

private:
    struct State;
    std::unique_ptr<State> state_;
};

struct PreviewAudioBlock
{
    int sampleRate = 0;
    double seconds = 0;
    std::vector<std::int16_t> stereo;
};

// A separate reader lets audio and video be buffered independently.
// It follows the same cancellation and seek contract as the video reader.
class PreviewAudioDecoder
{
public:
    PreviewAudioDecoder(const std::string &path, std::shared_ptr<std::atomic_bool> cancelled);
    ~PreviewAudioDecoder();
    bool available() const;
    void seek(double seconds);
    bool read(PreviewAudioBlock &output, const std::atomic_bool *superseded = nullptr);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
