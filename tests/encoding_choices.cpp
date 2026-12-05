// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/encoding_choices.h"
#include "core/files.h"
#include "core/media.h"
#include "core/worker.h"
#include "core/queue.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <chrono>
#include <thread>
#include <tuple>

namespace fs = std::filesystem;

void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

bool has(const cine::EncodingSettings &settings, const char *key, const char *value)
{
    const auto choices = cine::encodingChoices(settings);
    const auto &options = choices.options.at(key);
    return std::any_of(options.begin(), options.end(),
        [&](const auto &option)
        {
            return option.first == value;
        });
}

int codec(const char *encoder)
{
    const auto &presets = cine::codecs();
    for (size_t index = 0; index < presets.size(); ++index)
        if (presets[index].video.codec == encoder &&
            cine::codecUnavailableReason(int(index)).empty())
            return int(index);
    return int(std::find_if(presets.begin(), presets.end(),
                   [&](const auto &preset)
                   {
                       return preset.video.codec == encoder;
                   }) -
               presets.begin());
}

void encode(const fs::path &directory, cine::EncodingSettings settings, const std::string &pixelFormat = {})
{
    cine::constrainEncodingSettings(settings);
    cine::Job job;
    job.inputs.emplace_back((directory / "input.y4m").u8string());
    job.streams.emplace_back(0, cine::Job::MediaType::Video);
    const auto &encoder = cine::codecs().at(settings.codec).video.codec;
    job.output = (directory / (encoder == "libvpx-vp9" || encoder == "libsvtav1" ? "output.mkv" : "output.mov")).u8string();
    settings.apply(job);
    job.video.options["threads"] = "1";
    cine::Worker worker;
    worker.startJob(job);
    worker.wait();
    if (worker.result() != cine::Worker::Success)
        throw std::runtime_error(
            cine::codecs().at(settings.codec).name + ": " + worker.errorString());
    const auto tracks = cine::probe(job.output).tracks;
    require(!tracks.empty(), "Choice produced no encoded video");
    require(pixelFormat.empty() || tracks.front().pixelFormat == pixelFormat,
        "Encoded file did not retain the requested pixel format");
    fs::remove(fs::u8path(job.output));
}

int main()
{
    const auto directory = cine::temporaryDirectory(fs::temp_directory_path());
    int result = 0;
    try
    {
        cine::EncodingSettings settings;
        require(has(settings, "container", "mp4") && !has(settings, "container", "webm"),
            "H.264 offers an incompatible WebM container");
        if (cine::codecUnavailableReason(5).empty())
        {
            settings.codec = 5;
            require(has(settings, "container", "webm") && has(settings, "container", "mkv") &&
                        !has(settings, "container", "mxf"), "VP9 container compatibility is wrong");
            settings.container = "mxf";
            cine::constrainEncodingSettings(settings);
            require(settings.container == "mkv", "Incompatible container survived codec normalization");
            settings = cine::EncodingSettings{};
        }
        require(std::string_view(cine::encodingChoices(settings).qualityLabel) == "Quality (CRF)" &&
                    has(settings, "quality", "23.5") && !has(settings, "quality", "52"),
            "H.264 CRF choices have the wrong range or precision");
        settings.quality = 23.5;
        settings.rateMode = "qp";
        cine::constrainEncodingSettings(settings);
        require(settings.quality == 24 && !has(settings, "quality", "23.5") &&
                    !cine::encodingChoices(settings).bitrate &&
                    !cine::encodingChoices(settings).buffer &&
                    std::string_view(cine::encodingChoices(settings).qualityLabel) == "Quantizer (QP)",
            "Constant QP retained fractional quality or bitrate controls");
        settings.rateMode = "cbr";
        settings.minRate = 2;
        settings.maxRate = 10;
        settings.bufferSize = 16;
        cine::constrainEncodingSettings(settings);
        auto rateChoices = cine::encodingChoices(settings);
        require(!rateChoices.minimumRate && !rateChoices.maximumRate && rateChoices.buffer &&
                    settings.minRate == 0 && settings.maxRate == 0 && !rateChoices.twoPass &&
                    std::string_view(rateChoices.bitrateLabel) == "Constant video bitrate (Mbit/s)",
            "CBR offers independent minimum/maximum rates or software two-pass");
        settings.rateMode = "vbr";
        settings.bitrate = 7.35;
        require(has(settings, "bitrate", "7.35"), "Compatible saved custom bitrate was discarded");
        settings.codec = codec("libvpx-vp9");
        settings.rateMode = "crf";
        settings.quality = 23.5;
        cine::constrainEncodingSettings(settings);
        require(settings.quality == 24 && has(settings, "quality", "63") &&
                    !has(settings, "quality", "64"),
            "VP9 quantizers are fractional or outside the supported range");
        settings.rateMode = "vbr";
        settings.minRate = 10;
        settings.maxRate = 20;
        require(!has(settings, "minRate", "25") && !has(settings, "maxRate", "8"),
            "Rate choices allow minimum bitrate above maximum bitrate");
        settings.codec = codec("prores_ks");
        settings.quality = 21.5;
        cine::constrainEncodingSettings(settings);
        rateChoices = cine::encodingChoices(settings);
        require(!rateChoices.quality && !rateChoices.bitrate && !rateChoices.buffer &&
                    rateChoices.options.at("quality").front().first == "21.5",
            "Codec-default rate control exposes editable numeric fields or loses saved quality");
        settings = cine::EncodingSettings{};
        require(has(settings, "profile", "high") && !has(settings, "profile", "main10"),
            "H.264 offers an HEVC profile");
        require(has(settings, "speed", "medium") && !has(settings, "speed", "p4"),
            "Software H.264 offers NVENC presets");
        settings.rateMode = "bitrate";
        settings.twoPass = true;
        settings.nvencMultipass = true;
        cine::constrainEncodingSettings(settings);
        require(
            settings.twoPass && !settings.nvencMultipass, "Software pass availability is wrong");
        settings.codec = codec("prores_ks");
        settings.profile = "high";
        settings.speed = "slow";
        settings.level = "4.1";
        settings.pixelFormat = "yuv420p";
        cine::constrainEncodingSettings(settings);
        require(settings.profile.empty() && settings.speed.empty() && settings.level.empty() &&
                    settings.pixelFormat.empty() && settings.rateMode == "auto" &&
                    !settings.twoPass,
            "Switching to ProRes retained incompatible overrides");
        require(!has(settings, "rateMode", "crf") && !has(settings, "level", "4.1"),
            "ProRes offers H.264 rate controls or levels");
        settings.codec = codec("libvpx-vp9");
        require(!has(settings, "rateMode", "qp") && has(settings, "rateMode", "crf") &&
                    !has(settings, "level", "4.1"),
            "VP9 choices are wrong");
        settings.codec = codec("libx265");
        require(!has(settings, "level", "1.1") && has(settings, "level", "5.1"),
            "HEVC offers H.264-only levels");
        settings.codec = codec("hevc_nvenc");
        settings.rateMode = "qp";
        settings.nvencMultipass = true;
        cine::constrainEncodingSettings(settings);
        if (cine::codecUnavailableReason(settings.codec).empty())
            require(!settings.nvencMultipass, "NVENC constant QP retained multipass");
        settings = cine::EncodingSettings{};
        settings.codec = codec("vp9_qsv");
        settings.profile = "2";
        settings.rateMode = "qp";
        cine::Job hardware;
        hardware.streams.emplace_back(0, cine::Job::MediaType::Video);
        settings.apply(hardware);
        require(hardware.video.options.at("profile") == "profile2" &&
                    hardware.video.options.count("look_ahead") == 0,
            "QSV VP9 choices produce incompatible encoder options");

        // Old/custom presets cannot append unknown options to the UI. Normalization
        // must be stable for every codec, including unavailable hardware encoders.
        for (size_t index = 0; index < cine::codecs().size(); ++index)
        {
            settings = cine::EncodingSettings{};
            settings.codec = int(index);
            settings.profile = settings.level = settings.speed = settings.pixelFormat = "invalid";
            settings.rateMode = "invalid";
            cine::constrainEncodingSettings(settings);
            const auto before = settings.values();
            cine::constrainEncodingSettings(settings);
            require(settings.values() == before, "Choice normalization is not stable");
            for (const auto *key : {"profile", "level", "speed", "pixelFormat", "rateMode"})
                require(has(settings, key, before.at(key).c_str()),
                    "Selected value is absent from choices");
        }

        // Changing bit depth/chroma must also replace an inherited incompatible
        // profile. Verify the resulting choices by encoding real small fixtures.
        std::ofstream input(directory / "input.y4m", std::ios::binary);
        input << "YUV4MPEG2 W256 H128 F25:1 Ip A1:1 C420jpeg\nFRAME\n"
              << std::string(256 * 128, char(64)) << std::string(256 * 128 / 2, char(128));
        input.close();
        const auto requireSvt = std::getenv("CINE_TEST_SVT_AV1");
        const bool mustSupportSvt = requireSvt && std::string_view(requireSvt) == "1";
        const auto svt = codec("libsvtav1");
        if (svt < int(cine::codecs().size()) && cine::codecUnavailableReason(svt).empty())
        {
            cine::EncodingSettings av1;
            av1.selectSystemPreset(svt);
            av1.speed = "12";
            encode(directory, av1, "yuv420p10le");
        }
        else
            require(!mustSupportSvt, "The build is missing 10-bit SVT-AV1 encoding");
        const auto *requireNvenc = std::getenv("CINE_TEST_NVENC_ENCODERS");
        const auto *runNvenc = std::getenv("CINE_TEST_NVENC");
        const bool testNvencHardware = runNvenc && std::string_view(runNvenc) == "1";
        if (testNvencHardware || (requireNvenc && std::string_view(requireNvenc) == "1"))
        {
            const auto &presets = cine::codecs();
            for (const auto &[encoder, inputFormat, outputFormat] : {
                     std::tuple{"h264_nvenc", "yuv420p", "yuv420p"},
                     std::tuple{"hevc_nvenc", "yuv420p", "yuv420p"},
                     std::tuple{"hevc_nvenc", "p010le", "yuv420p10le"}})
            {
                const auto preset = std::find_if(presets.begin(), presets.end(), [&](const auto &item)
                {
                    return item.video.codec == encoder && item.video.pixelFormat == inputFormat;
                });
                require(preset != presets.end(), "Missing NVENC system preset");
                cine::EncodingSettings hardware;
                hardware.selectSystemPreset(static_cast<int>(preset - presets.begin()));
                const auto reason = cine::codecUnavailableReason(hardware.codec);
                if (!reason.empty())
                    throw std::runtime_error(reason);
                if (testNvencHardware)
                    encode(directory, hardware, outputFormat);
            }
        }
        const auto vaapi = codec("h264_vaapi");
        if (const auto *requireVaapi = std::getenv("CINE_TEST_VAAPI");
            requireVaapi && std::string_view(requireVaapi) == "1")
        {
            require(vaapi < int(cine::codecs().size()), "The H.264 VAAPI preset is missing");
            const auto reason = cine::codecUnavailableReason(vaapi);
            if (!reason.empty())
                throw std::runtime_error(reason);
            cine::EncodingSettings hardware;
            hardware.selectSystemPreset(vaapi);
            encode(directory, hardware, "yuv420p");
        }
#ifdef __linux__
        if (vaapi < int(cine::codecs().size()) && cine::codecUnavailableReason(vaapi).empty())
        {
            cine::EncodingSettings hardware;
            hardware.selectSystemPreset(vaapi);
            const auto missingDevice = (directory / "missing-vaapi-device").string();
            // This test process has already finished any real-device VAAPI checks.
            require(setenv("CINE_VAAPI_DEVICE", missingDevice.c_str(), 1) == 0,
                "Could not configure the missing VAAPI device");
            bool reportedDevice = false;
            try
            {
                encode(directory, hardware);
            }
            catch (const std::runtime_error &error)
            {
                if (std::string_view(error.what()).find("Open VAAPI device " + missingDevice) == std::string_view::npos)
                    throw;
                reportedDevice = true;
            }
            require(reportedDevice, "Encoding unexpectedly succeeded with a missing VAAPI device");
        }
#endif
        if (const auto *requireMultilib = std::getenv("CINE_TEST_X265_MULTILIB");
            requireMultilib && std::string_view(requireMultilib) == "1")
        {
            const auto &presets = cine::codecs();
            for (const auto *format : {"yuv420p", "yuv420p10le", "yuv420p12le"})
            {
                const auto preset = std::find_if(presets.begin(), presets.end(), [&](const auto &item)
                {
                    return item.video.codec == "libx265" && item.video.pixelFormat == format;
                });
                require(preset != presets.end(), "Missing x265 bit-depth preset");
                cine::EncodingSettings encodeSettings;
                encodeSettings.selectSystemPreset(static_cast<int>(preset - presets.begin()));
                const auto reason = cine::codecUnavailableReason(encodeSettings.codec);
                if (!reason.empty())
                    throw std::runtime_error(reason);
                encode(directory, encodeSettings, format);
            }
        }
        const auto requireVP9HighDepth = std::getenv("CINE_TEST_VP9_HIGHBITDEPTH");
        const bool mustSupportHighDepthVP9 = requireVP9HighDepth && std::string_view(requireVP9HighDepth) == "1";
        if (mustSupportHighDepthVP9)
            require(cine::encoderAvailable("libvpx-vp9"), "The build is missing the VP9 encoder");
        if (cine::encoderAvailable("libvpx-vp9"))
        {
            const auto formats = cine::encoderPixelFormats("libvpx-vp9");
            const bool tenBit =
                std::find(formats.begin(), formats.end(), "yuv420p10le") != formats.end();
            require(!mustSupportHighDepthVP9 || tenBit, "The build is missing 10-bit VP9 encoding");
            require(cine::codecUnavailableReason(4).empty() == tenBit &&
                        cine::codecUnavailableReason(5).empty(),
                "VP9 preset availability ignores installed pixel formats");
            cine::Queue queue;
            queue.addFiles({(directory / "input.y4m").u8string()});
            auto wait = [&](const auto &done)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                while (!done() && std::chrono::steady_clock::now() < deadline)
                {
                    queue.poll();
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                require(done(), "VP9 queue regression timed out");
            };
            wait(
                [&]
                {
                    return queue.entries().front()->ready;
                });
            settings = cine::EncodingSettings{};
            settings.codec = 4;
            if (!tenBit)
            {
                bool rejected = false;
                try
                {
                    queue.start(settings);
                }
                catch (const std::runtime_error &error)
                {
                    rejected = std::string(error.what()).find("yuv420p10le") != std::string::npos;
                }
                require(rejected && !queue.busy(), "8-bit-only libvpx accepted a 10-bit queue job");
                for (const auto &file : fs::directory_iterator(directory))
                    require(file.path().filename().u8string().find(".cine-encoder-") != 0,
                        "Unsupported pixel format allocated an output directory");
                const auto before = settings.values();
                cine::constrainEncodingSettings(settings);
                require(settings.values() == before,
                    "Unsupported 10-bit request was silently downgraded");
            }
            settings.codec = 5;
            queue.start(settings);
            wait(
                [&]
                {
                    return !queue.busy();
                });
            require(queue.entries().front()->complete, queue.takeLog().c_str());
            require(cine::probe(queue.entries().front()->output).tracks.front().pixelFormat ==
                        "yuv420p",
                "Supported VP9 preset produced the wrong bit depth");
            if (tenBit)
            {
                settings.codec = 4;
                encode(directory, settings, "yuv420p10le");
            }
        }
        if (cine::encoderAvailable("libx264"))
            for (const auto *mode : {"crf", "qp", "bitrate", "cbr", "vbr"})
            {
                settings = cine::EncodingSettings{};
                settings.rateMode = mode;
                settings.quality = 24;
                settings.bitrate = 0.2;
                settings.maxRate = 0.3;
                settings.bufferSize = 0.6;
                encode(directory, settings);
            }
        for (const auto *encoder : {"libx264", "prores_ks", "dnxhd"})
        {
            if (!cine::encoderAvailable(encoder))
                continue;
            settings = cine::EncodingSettings{};
            settings.codec = codec(encoder);
            for (const auto *format : {"yuv422p10le", "yuv444p10le"})
            {
                if (!has(settings, "pixelFormat", format))
                    continue;
                settings.pixelFormat = format;
                // DNxHR has a minimum picture size; keep the source fixture tiny.
                if (std::string(encoder) == "dnxhd")
                {
                    settings.width = 256;
                    settings.height = 128;
                }
                cine::constrainEncodingSettings(settings);
                require(format == cine::codecs().at(settings.codec).video.pixelFormat ||
                            !settings.profile.empty(),
                    "Changed chroma retained an incompatible default profile");
                const auto xml = directory / "preset.xml";
                settings.save(xml.u8string());
                cine::EncodingSettings restored;
                restored.load(xml.u8string());
                cine::constrainEncodingSettings(restored);
                require(restored.values() == settings.values(),
                    "Compatible preset choices changed on reload");
                encode(directory, restored);
            }
        }
        settings = cine::EncodingSettings{};
        settings.codec = codec("");
        settings.profile = "high";
        settings.width = 1920;
        settings.videoFilter = "fps=25";
        cine::constrainEncodingSettings(settings);
        require(!cine::encodingChoices(settings).encoding && settings.profile.empty() &&
                    settings.width == 0 && settings.videoFilter.empty(),
            "Stream copy retained encoding-only options");
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(directory);
    return result;
}
