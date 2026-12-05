// SPDX-License-Identifier: GPL-3.0-or-later
#include "../Workspace/PreviewVideoDecoder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace
{
void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}
}

int main(int argc, char **argv)
{
    try
    {
        require(argc >= 2 && argc <= 7, "Expected preview fixture paths");
        auto cancel = std::make_shared<std::atomic_bool>(false);
        cine::macos::PreviewVideoDecoder decoder(argv[1], cancel);
        cine::macos::PreviewVideoFrame frame;
        require(decoder.read(frame) && std::abs(frame.seconds) < 0.001 &&
                frame.width == 128 && frame.height == 64 && frame.bgra.size() == 128 * 64 * 4,
            "Missing BGRA frame or incorrect anamorphic display geometry");
        const auto firstPixels = frame.bgra;
        if (argc >= 3 && std::filesystem::exists(argv[2]))
        {
            cine::macos::PreviewVideoDecoder rotatedDecoder(argv[2], cancel);
            cine::macos::PreviewVideoFrame rotated;
            require(rotatedDecoder.read(rotated) && rotated.width == frame.height &&
                    rotated.height == frame.width, "Rotated preview has incorrect dimensions");
            const auto offset = (rotated.height - 1) * rotated.width * 4;
            require(std::equal(frame.bgra.begin(), frame.bgra.begin() + 4, rotated.bgra.begin() + offset),
                "Preview applied the wrong rotation direction");
            require(rotatedDecoder.read(rotated, nullptr, {80, 40}) && rotated.width == 20 && rotated.height == 40,
                "Rotated frame exceeded the display bounds");
        }
        decoder.seek(1.0);
        require(decoder.read(frame) && frame.seconds >= 0.999 && frame.seconds <= 1.101,
            "Seek did not return a frame at the requested timestamp");
        double last = frame.seconds;
        while (decoder.read(frame))
        {
            require(frame.seconds > last && frame.seconds < 2.001, "Invalid frame order after seek");
            last = frame.seconds;
        }
        require(last >= 1.899, "Decoder did not drain the final frames");
        decoder.seek(1.999);
        require(decoder.read(frame) && std::abs(frame.seconds - last) < 0.001 && !decoder.read(frame),
            "Seeking after the last timestamp did not return the last frame exactly once");
        decoder.seek(0);
        require(decoder.read(frame) && std::abs(frame.seconds) < 0.001 && frame.bgra == firstPixels,
            "Rewind after EOF did not reproduce the first frame");
        require(decoder.read(frame, nullptr, {80, 45}, 0.85) && std::abs(frame.seconds - 0.8) < 0.001 &&
            frame.width == 80 && frame.height == 40, "Late playback did not catch up at the requested size");
        require(decoder.read(frame) && std::abs(frame.seconds - 0.9) < 0.001,
            "Catching up discarded the next frame before it was due");
        require(decoder.read(frame, nullptr, {}, 2.0) && std::abs(frame.seconds - last) < 0.001 &&
            !decoder.read(frame), "Catching up at EOF lost the last frame");
        cine::macos::PreviewAudioDecoder audio(argv[1], cancel);
        cine::macos::PreviewAudioBlock block;
        require(audio.available() && audio.read(block) && block.sampleRate == 48000 &&
                block.stereo.size() % 2 == 0 &&
                std::any_of(block.stereo.begin(), block.stereo.end(), [](auto value) { return value != 0; }),
            "Preview did not decode the mono tone to stereo PCM");
        double nextAudioBlock = block.seconds + block.stereo.size() / (2.0 * block.sampleRate);
        for (int index = 0; index < 50; ++index)
        {
            require(audio.read(block) && std::abs(block.seconds - nextAudioBlock) < 1e-7,
                "Rounded Matroska timestamps left a gap or overlap between adjacent PCM blocks");
            nextAudioBlock = block.seconds + block.stereo.size() / (2.0 * block.sampleRate);
        }
        audio.seek(1.005);
        require(audio.read(block) && block.seconds >= 1.00499 && block.seconds < 1.027,
            "Preview audio seek did not trim samples before the target");
        std::atomic_bool superseded{true};
        require(!decoder.read(frame, &superseded) && !audio.read(block, &superseded) && !cancel->load(),
            "Superseded reads were not cancelled independently of the source");
        decoder.seek(0.8);
        audio.seek(0.8);
        require(decoder.read(frame) && std::abs(frame.seconds - 0.8) < 0.001 &&
            audio.read(block) && block.seconds >= 0.79999,
            "A new seek did not recover both streams after a superseded read");
        if (argc >= 4)
        {
            cine::macos::PreviewAudioDecoder audioOnly(argv[3], cancel);
            require(audioOnly.available() && audioOnly.read(block) && block.sampleRate == 48000,
                "Preview could not open the audio-only source");
            int discontinuities = 0;
            double end = block.seconds + block.stereo.size() / (2.0 * block.sampleRate);
            while (audioOnly.read(block))
            {
                const double gap = block.seconds - end;
                if (std::abs(gap) > 1e-7)
                {
                    require(gap > 0.098 && gap < 0.102,
                        "Preview introduced an unexpected audio discontinuity");
                    ++discontinuities;
                }
                end = block.seconds + block.stereo.size() / (2.0 * block.sampleRate);
            }
            require(discontinuities == 1, "Preview erased the real 100 ms gap in the audio timeline");
            bool rejectedAsVideo = false;
            try
            {
                cine::macos::PreviewVideoDecoder noVideo(argv[3], cancel);
            }
            catch (const std::runtime_error &)
            {
                rejectedAsVideo = true;
            }
            require(rejectedAsVideo, "The audio-only fixture unexpectedly has video");
        }
        if (argc >= 5)
        {
            cine::macos::PreviewVideoDecoder tagged(argv[4], cancel);
            require(tagged.read(frame) && frame.bgra.size() >= 4,
                "Could not decode the tagged-color preview frame");
            // BT.709 full-range Y=64, Cb=128, Cr=160 gives RGB ≈ (114,49,64).
            if (std::abs(int(frame.bgra[2]) - 114) > 2 ||
                std::abs(int(frame.bgra[1]) - 49) > 2 ||
                std::abs(int(frame.bgra[0]) - 64) > 2)
            {
                std::fprintf(stderr, "Unexpected BT.709 RGB preview pixel: %u %u %u\n",
                    unsigned(frame.bgra[2]), unsigned(frame.bgra[1]), unsigned(frame.bgra[0]));
                return 1;
            }
        }
        if (argc >= 6)
        {
            cine::macos::PreviewAudioDecoder covered(argv[5], cancel);
            require(covered.available() && covered.read(block), "Could not play audio with cover art");
            bool rejectedCover = false;
            try
            {
                cine::macos::PreviewVideoDecoder noMotion(argv[5], cancel);
            }
            catch (const std::runtime_error &)
            {
                rejectedCover = true;
            }
            require(rejectedCover, "The video decoder should not present cover art as motion video");
        }
        if (argc >= 7)
        {
            cine::macos::PreviewVideoDecoder hd(argv[6], cancel);
            require(hd.read(frame) && frame.width == 1280 && frame.height == 720 &&
                    frame.bgra.size() == 1280 * 720 * 4,
                "Full HD preview did not use the GTK-sized 720p bound");
            hd.seek(0);
            require(hd.read(frame, nullptr, {1920, 1080}) && frame.width == 1920 && frame.height == 1080,
                "Full HD preview lost detail on a high-density surface");
        }
        *cancel = true;
        require(!audio.read(block), "Cancelled audio decoder returned another block");
        require(!decoder.read(frame), "Cancelled decoder returned another frame");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
