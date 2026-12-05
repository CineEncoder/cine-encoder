// SPDX-License-Identifier: GPL-3.0-or-later
#include "playback.h"
#include <gst/video/video.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace cine::gtk
{
Playback::Playback(GstElement *audioOutput)
{
    GError *failure = nullptr;
    if (!gst_init_check(nullptr, nullptr, &failure))
    {
        error = failure ? failure->message : "Cannot initialize video playback";
        g_clear_error(&failure);
        return;
    }
    pipeline = gst_element_factory_make("playbin", nullptr);
    sink = gst_element_factory_make("appsink", nullptr);
    if (pipeline)
        gst_object_ref_sink(pipeline);
    if (sink)
        gst_object_ref_sink(sink);
    if (!pipeline || !sink)
    {
        error = "Video preview requires GStreamer base plugins (playbin and appsink).";
        return;
    }
    // RGB remains in memory. Respect source pixel aspect ratio when drawing.
    auto *caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "RGB", "width",
        GST_TYPE_INT_RANGE, 1, 1280, "height", GST_TYPE_INT_RANGE, 1, 720, nullptr);
    gst_app_sink_set_caps(GST_APP_SINK(sink), caps);
    gst_caps_unref(caps);
    // A bounded appsink queue only drops frames after decoding/conversion.
    // Send QoS upstream too, so expensive/late video cannot starve audio.
    g_object_set(sink, "max-buffers", 2u, "drop", TRUE, "sync", TRUE, "qos", TRUE, "max-lateness",
        gint64(40 * GST_MSECOND), "enable-last-sample", FALSE, "wait-on-eos", FALSE, nullptr);
    g_object_set(pipeline, "video-sink", sink, nullptr);
    if (audioOutput)
        g_object_set(pipeline, "audio-sink", audioOutput, nullptr);
    bus = gst_element_get_bus(pipeline);
}

Playback::~Playback()
{
    clear();
    if (bus)
        gst_object_unref(bus);
    if (pipeline)
        gst_object_unref(pipeline);
    if (sink)
        gst_object_unref(sink);
}

void Playback::clear()
{
    if (pipeline)
        gst_element_set_state(pipeline, GST_STATE_NULL);
    if (bus)
    {
        gst_bus_set_flushing(bus, TRUE);
        gst_bus_set_flushing(bus, FALSE);
    }
    g_clear_object(&pixels);
    loaded = ready = seeking = running = failed = ended = false;
    pendingSeek.reset();
    cursor = length = 0;
}

void Playback::open(const std::string &path, double duration, double position)
{
    clear();
    if (!pipeline || !sink || !bus)
        return;
    error.clear();
    length = std::max(0.0, duration);
    GError *failure = nullptr;
    gchar *uri = gst_filename_to_uri(path.c_str(), &failure);
    if (!uri)
    {
        fail(failure ? failure->message : "Invalid media path");
        g_clear_error(&failure);
        return;
    }
    g_object_set(pipeline, "uri", uri, "mute", silent, nullptr);
    g_free(uri);
    loaded = true;
    if (position > 0)
        seek(position);
    if (gst_element_set_state(pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE)
        fail("Cannot open video preview. Check the installed GStreamer decoder plugins.");
}

void Playback::play()
{
    if (!available())
        return;
    if (ended || (length > 0 && cursor >= length))
        seek(0);
    running = true;
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        fail("Cannot start video playback.");
}

void Playback::pause()
{
    running = false;
    if (available())
        gst_element_set_state(pipeline, GST_STATE_PAUSED);
}

void Playback::seek(double seconds)
{
    if (!available() || !std::isfinite(seconds))
        return;
    cursor = std::clamp(seconds, 0.0, length);
    pendingSeek = cursor;
    ended = false;
}

void Playback::mute(bool value)
{
    silent = value;
    if (pipeline)
        g_object_set(pipeline, "mute", silent, nullptr);
}

void Playback::fail(const std::string &message)
{
    error = message;
    failed = true;
    running = false;
    pendingSeek.reset();
    if (pipeline)
        gst_element_set_state(pipeline, GST_STATE_NULL);
    g_clear_object(&pixels);
}

std::string Playback::takeError()
{
    return std::exchange(error, {});
}

bool Playback::readFrame(GstSample *sample)
{
    GstVideoInfo info;
    gst_video_info_init(&info);
    GstVideoFrame frame;
    if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
        !gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ))
        return false;
    const int width = GST_VIDEO_INFO_WIDTH(&info), height = GST_VIDEO_INFO_HEIGHT(&info);
    auto *next = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, width, height);
    if (next)
    {
        const auto *data = static_cast<const guint8 *>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
        for (int y = 0; y < height; ++y)
            std::memcpy(gdk_pixbuf_get_pixels(next) + y * gdk_pixbuf_get_rowstride(next),
                data + y * GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0), width * 3);
        g_clear_object(&pixels);
        pixels = next;
        aspect = double(width) * GST_VIDEO_INFO_PAR_N(&info) /
                 (height * double(GST_VIDEO_INFO_PAR_D(&info)));
    }
    gst_video_frame_unmap(&frame);
    return next != nullptr;
}

bool Playback::poll()
{
    if (!bus || !available())
        return false;
    bool changed = false;
    while (auto *message = gst_bus_pop(bus))
    {
        switch (GST_MESSAGE_TYPE(message))
        {
            case GST_MESSAGE_ERROR:
            {
                GError *failure = nullptr;
                gchar *debug = nullptr;
                gst_message_parse_error(message, &failure, &debug);
                fail(failure ? failure->message : "Video playback failed");
                g_clear_error(&failure);
                g_free(debug);
                changed = true;
                break;
            }
            case GST_MESSAGE_ASYNC_DONE:
                ready = true;
                seeking = false;
                break;
            case GST_MESSAGE_LATENCY:
                gst_bin_recalculate_latency(GST_BIN(pipeline));
                break;
            case GST_MESSAGE_CLOCK_LOST:
                // Audio devices can change their clock while a source is playing.
                // Re-select it without seeking or resuming a user-paused preview.
                if (running && available() &&
                    (gst_element_set_state(pipeline, GST_STATE_PAUSED) ==
                            GST_STATE_CHANGE_FAILURE ||
                        gst_element_set_state(pipeline, GST_STATE_PLAYING) ==
                            GST_STATE_CHANGE_FAILURE))
                {
                    fail("Cannot recover the audio playback clock.");
                    changed = true;
                }
                break;
            case GST_MESSAGE_EOS:
                // Ignore EOS from the previous segment when a new seek is queued.
                if (!pendingSeek && !seeking)
                {
                    pause();
                    ended = true;
                    if (length > 0)
                        cursor = length;
                }
                break;
            default:
                break;
        }
        gst_message_unref(message);
    }
    if (!available())
        return changed;
    if (ready && !seeking && pendingSeek)
    {
        // The trim end is exclusive. Keep that cursor value, but decode just
        // inside the source so dragging to its end still displays the last frame.
        const double target = std::min(*pendingSeek, std::max(0.0, length - 0.001));
        pendingSeek.reset();
        seeking = true;
        if (!gst_element_seek_simple(pipeline, GST_FORMAT_TIME,
                GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE),
                gint64(std::llround(target * GST_SECOND))))
        {
            seeking = false;
            error = "This source does not support seeking.";
        }
    }
    if (!busy())
    {
        GstSample *sample = gst_app_sink_try_pull_preroll(GST_APP_SINK(sink), 0);
        while (auto *next = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 0))
        {
            if (sample)
                gst_sample_unref(sample);
            sample = next;
        }
        if (sample)
        {
            changed = readFrame(sample) || changed;
            gst_sample_unref(sample);
        }
        gint64 position;
        if (running && gst_element_query_position(pipeline, GST_FORMAT_TIME, &position))
            cursor = std::max(0.0, double(position) / GST_SECOND);
    }
    return changed;
}
} // namespace cine::gtk
