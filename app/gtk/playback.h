// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <gst/app/gstappsink.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <optional>
#include <string>

namespace cine::gtk
{
// All methods run on the UI thread. GStreamer owns decoding and audio threads;
// a bounded appsink queue transfers frames without touching GTK from those threads.
class Playback
{
public:
    explicit Playback(GstElement *audioOutput = nullptr);
    ~Playback();
    Playback(const Playback &) = delete;
    Playback &operator=(const Playback &) = delete;
    void open(const std::string &path, double duration, double position = 0);
    void clear();
    void play();
    void pause();
    void seek(double seconds);
    void mute(bool value);
    bool poll(); // true when the displayed frame changes

    bool playing() const
    {
        return running;
    }

    bool available() const
    {
        return pipeline && !failed && loaded;
    }

    bool muted() const
    {
        return silent;
    }

    bool busy() const
    {
        return !ready || seeking || pendingSeek.has_value();
    }

    double position() const
    {
        return cursor;
    }

    GdkPixbuf *frame() const
    {
        return pixels;
    }

    double aspectRatio() const
    {
        return aspect;
    }

    std::string takeError();

private:
    GstElement *pipeline = nullptr, *sink = nullptr;
    GstBus *bus = nullptr;
    GdkPixbuf *pixels = nullptr;
    bool loaded = false, ready = false, seeking = false, running = false, failed = false,
         silent = false, ended = false;
    double cursor = 0, length = 0, aspect = 1;
    std::optional<double> pendingSeek;
    std::string error;
    bool readFrame(GstSample *sample);
    void fail(const std::string &message);
};
} // namespace cine::gtk
