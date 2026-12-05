// SPDX-License-Identifier: GPL-3.0-or-later
#include "gtk/playback.h"
#include "core/media.h"
#include "core/worker.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <thread>
namespace fs = std::filesystem;

void require(bool ok, const std::string &message)
{
    if (!ok)
        throw std::runtime_error(message);
}

int main()
{
    gst_init(nullptr, nullptr);
    gchar *temp = g_dir_make_tmp("cine-playback-XXXXXX", nullptr);
    if (!temp)
        return 1;
    const fs::path directory(temp);
    g_free(temp);
    int result = 0;
    auto *audioSink = gst_element_factory_make("fakesink", nullptr);
    if (!audioSink)
        return 1;
    gst_object_ref_sink(audioSink);
    g_object_set(audioSink, "sync", TRUE, "signal-handoffs", TRUE, nullptr);
    std::atomic<int> audioBuffers{0};
    g_signal_connect(audioSink, "handoff",
        G_CALLBACK(+[](GstElement *, GstBuffer *, GstPad *, gpointer p)
            {
                ++*static_cast<std::atomic<int> *>(p);
            }),
        &audioBuffers);
    try
    {
        const auto source = (directory / "source.y4m").u8string(),
                   audio = (directory / "audio.wav").u8string();
        const auto movie = (directory / fs::u8path("видео 'preview'.mkv")).u8string();
        auto fixture = [&](int seconds, bool gradual = false)
        {
            std::ofstream video(source, std::ios::binary);
            video << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
            for (int n = 0; n < seconds * 25; ++n)
                video << "FRAME\n"
                      << std::string(160 * 90, char(32 + (gradual ? n / 2 : n * 2)))
                      << std::string(160 * 90 / 2, char(128));
            std::ofstream wav(audio, std::ios::binary);
            auto little = [&](uint32_t value, int bytes)
            {
                for (int i = 0; i < bytes; ++i)
                    wav.put(char(value >> (8 * i)));
            };
            wav << "RIFF";
            little(36 + 48000 * seconds * 2, 4);
            wav << "WAVEfmt ";
            little(16, 4);
            little(1, 2);
            little(1, 2);
            little(48000, 4);
            little(96000, 4);
            little(2, 2);
            little(16, 2);
            wav << "data";
            little(48000 * seconds * 2, 4);
            for (int n = 0; n < 48000 * seconds; ++n)
                little(uint16_t(int16_t(2000 * std::sin(n * 440.0 * 6.283185307 / 48000))), 2);
        };
        fixture(3);
        cine::Job job;
        job.inputs.emplace_back(source);
        job.inputs.emplace_back(audio);
        job.streams = {{0, cine::Job::MediaType::Video, 0}, {1, cine::Job::MediaType::Audio, 0}};
        job.video = cine::Job::StreamOptions(
            "libx264", "yuv420p", {{"preset", "fast"}, {"threads", "1"}, {"bf", "2"}});
        job.audio = cine::Job::StreamOptions("pcm_s16le");
        job.output = movie;
        cine::Worker worker;
        worker.startJob(job);
        worker.wait();
        require(worker.result() == cine::Worker::Success, worker.errorString());
        cine::gtk::Playback player(audioSink);
        auto until = [&](const std::function<bool()> &done)
        {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            do
            {
                player.poll();
                const auto error = player.takeError();
                require(error.empty(), error);
                if (done())
                    return;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            } while (std::chrono::steady_clock::now() < end);
            throw std::runtime_error("Playback timed out");
        };
        auto settle = [&](int ms)
        {
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
            until(
                [&]
                {
                    return std::chrono::steady_clock::now() >= end;
                });
        };
        player.open(movie, 3);
        until(
            [&]
            {
                return player.frame() && !player.busy();
            });
        require(!player.playing() && audioBuffers == 0, "Opening a preview started playback");
        const int first = gdk_pixbuf_get_pixels(player.frame())[0];
        player.play();
        until(
            [&]
            {
                return player.position() > 0.35 && audioBuffers > 2;
            });
        require(gdk_pixbuf_get_pixels(player.frame())[0] > first + 8,
            "Video did not advance with audio");
        player.pause();
        const double paused = player.position();
        settle(180);
        require(std::abs(player.position() - paused) < 0.03, "Paused position advanced");
        player.seek(2.8);
        player.poll();
        player.seek(0.12);
        player.seek(1.0);
        const auto expected = cine::thumbnail(movie, 1.0, 160);
        until(
            [&]
            {
                return !player.busy() && player.frame() &&
                       std::abs(int(gdk_pixbuf_get_pixels(player.frame())[0]) -
                                int(expected.pixels[0])) < 4;
            });
        require(
            player.position() == 1.0 && !player.playing(), "Seek did not preserve pause/position");
        player.seek(3.0);
        const auto lastFrame = cine::thumbnail(movie, 2.96, 160);
        until(
            [&]
            {
                return !player.busy() && player.frame() &&
                       std::abs(int(gdk_pixbuf_get_pixels(player.frame())[0]) -
                                int(lastFrame.pixels[0])) < 4;
            });
        require(player.position() == 3.0, "End boundary was changed by preview seeking");
        player.mute(true);
        require(player.muted(), "Mute failed");
        player.seek(2.8);
        player.play();
        until(
            [&]
            {
                return !player.playing() && player.position() >= 2.99;
            });
        player.play();
        until(
            [&]
            {
                return player.position() > 0.1 && player.position() < 1;
            });
        player.open(movie, 3, 1.5);
        until(
            [&]
            {
                return !player.busy() && player.frame();
            });
        require(!player.playing() && player.position() == 1.5,
            "Source change failed to pause and restore position");
        player.open(audio, 3);
        until(
            [&]
            {
                return !player.busy();
            });
        require(!player.frame(), "Audio-only file retained the previous video frame");
        const int previousAudio = audioBuffers;
        player.play();
        until(
            [&]
            {
                return player.position() > 0.1 && audioBuffers > previousAudio;
            });
        player.open((directory / "missing.mkv").u8string(), 3);
        for (int n = 0; n < 100 && player.available(); ++n)
        {
            player.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        require(!player.available() && !player.takeError().empty(),
            "Unreadable source did not report an error");
        player.open(movie, 3);
        until(
            [&]
            {
                return player.frame() && !player.busy();
            });
        // Slow video conversion must not accumulate seconds of A/V drift.
        // The pixel ramp identifies the presented frame, independently of the
        // position query (which can keep advancing while video falls behind).
        player.clear();
        fixture(12, true);
        job.output = (directory / "slow-video.mkv").u8string();
        worker.startJob(job);
        worker.wait();
        require(worker.result() == cine::Worker::Success, worker.errorString());
        player.open(job.output, 12);
        until(
            [&]
            {
                return player.frame() && !player.busy();
            });
        using Object = std::unique_ptr<GstObject, decltype(&gst_object_unref)>;
        Object root(gst_object_get_parent(GST_OBJECT(audioSink)), gst_object_unref);
        require(bool(root), "Audio output was not attached to the pipeline");
        while (auto *parent = gst_object_get_parent(root.get()))
            root.reset(parent);
        GstElement *video = nullptr;
        g_object_get(root.get(), "video-sink", &video, nullptr);
        Object videoOwner(GST_OBJECT(video), gst_object_unref);
        Object pad(GST_OBJECT(gst_element_get_static_pad(video, "sink")), gst_object_unref);
        const auto delay = gst_pad_add_probe(
            GST_PAD(pad.get()), GST_PAD_PROBE_TYPE_BUFFER,
            +[](GstPad *, GstPadProbeInfo *, gpointer)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                return GST_PAD_PROBE_OK;
            },
            nullptr, nullptr);
        const int audioBefore = audioBuffers;
        player.play();
        settle(6000);
        const auto recent = cine::thumbnail(job.output, player.position() - 0.6, 160);
        require(audioBuffers > audioBefore + 55, "Slow video interrupted sustained audio playback");
        require(int(gdk_pixbuf_get_pixels(player.frame())[0]) >= int(recent.pixels[0]) - 3,
            "Late video frames accumulated instead of catching up with audio");
        gst_pad_remove_probe(GST_PAD(pad.get()), delay);

        // Emulate an audio-device clock that stops, then announces that the
        // pipeline must select a replacement. Audio must resume, not stay stuck.
        Object clock(
            GST_OBJECT(g_object_new(GST_TYPE_SYSTEM_CLOCK, "name", "stalled-audio-clock", nullptr)),
            gst_object_unref);
        Object original(
            GST_OBJECT(gst_element_get_clock(GST_ELEMENT(root.get()))), gst_object_unref);
        gst_clock_set_calibration(GST_CLOCK(clock.get()),
            gst_clock_get_internal_time(GST_CLOCK(clock.get())),
            gst_clock_get_time(GST_CLOCK(original.get())), 1, 1000000);
        require(gst_element_set_clock(GST_ELEMENT(root.get()), GST_CLOCK(clock.get())),
            "Could not simulate lost audio clock");
        settle(150);
        const int stalled = audioBuffers;
        gst_pipeline_auto_clock(GST_PIPELINE(root.get()));
        gst_element_post_message(GST_ELEMENT(root.get()),
            gst_message_new_clock_lost(GST_OBJECT(audioSink), GST_CLOCK(clock.get())));
        until(
            [&]
            {
                return audioBuffers > stalled + 3;
            });
        player.pause();
        settle(100);
        const int pausedAudio = audioBuffers;
        gst_element_post_message(GST_ELEMENT(root.get()),
            gst_message_new_clock_lost(GST_OBJECT(audioSink), GST_CLOCK(original.get())));
        settle(150);
        require(!player.playing() && audioBuffers == pausedAudio,
            "Clock recovery resumed a paused preview");
        player.play();
        player.clear();
        require(!player.available() && !player.frame() && !player.playing(),
            "Clear retained playback resources");
        for (const auto &entry : fs::directory_iterator(directory))
            require(entry.path().extension() != ".png", "Playback wrote PNG files");
        std::cout << "PASS: audio/video playback, pause, accurate latest seek, EOS/replay, "
                     "Unicode, source switching, audio-only, slow-video A/V synchronization, clock "
                     "recovery, error recovery and cleanup\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    gst_object_unref(audioSink);
    fs::remove_all(directory);
    return result;
}
