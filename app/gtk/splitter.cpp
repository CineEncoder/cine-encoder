// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"
#include "../localization.h"
#include "timecode.h"
#include "queue_feedback.h"
#include <algorithm>
#include <cmath>

namespace cine::gtk
{
GtkWidget *Window::videoSurface(const char *name, int width, int height)
{
    auto *surface = gtk_drawing_area_new();
    gtk_widget_set_name(surface, name);
    gtk_widget_set_size_request(surface, width, height);
    g_signal_connect(surface, "draw",
        G_CALLBACK((+[](GtkWidget *widget, cairo_t *cr, gpointer data) -> gboolean
            {
                auto &self = *static_cast<Window *>(data);
                const double w = gtk_widget_get_allocated_width(widget),
                             h = gtk_widget_get_allocated_height(widget);
                cairo_set_source_rgb(cr, 0.035, 0.035, 0.035);
                cairo_paint(cr);
                if (auto *image = self.playback.frame())
                {
                    const double iw = gdk_pixbuf_get_width(image),
                                 ih = gdk_pixbuf_get_height(image);
                    const double dw = std::min(w, h * self.playback.aspectRatio()),
                                 dh = dw / self.playback.aspectRatio();
                    cairo_translate(cr, (w - dw) / 2, (h - dh) / 2);
                    cairo_scale(cr, dw / iw, dh / ih);
                    gdk_cairo_set_source_pixbuf(cr, image, 0, 0);
                    cairo_paint(cr);
                }
                else
                {
                    const auto *entry = self.selected();
                    const char *message = "Select a source to preview";
                    if (!self.previewError.empty())
                        message = "Preview unavailable";
                    else if (entry && entry->loading && !entry->ready)
                        message = "Inspecting source…";
                    else if (entry && !entry->ready)
                        message = "Source preview unavailable";
                    else if (entry)
                    {
                        const bool hasPicture = std::any_of(entry->info.tracks.begin(),
                            entry->info.tracks.end(),
                            [](const auto &track) { return track.type == Job::MediaType::Video; });
                        message = hasPicture ? "Opening preview…" : "No video to display";
                    }
                    auto *text = gtk_widget_create_pango_layout(widget, ui::tr(message));
                    pango_layout_set_width(text, std::max(1, int(w - 24)) * PANGO_SCALE);
                    pango_layout_set_wrap(text, PANGO_WRAP_WORD_CHAR);
                    pango_layout_set_alignment(text, PANGO_ALIGN_CENTER);
                    int tw, th;
                    pango_layout_get_pixel_size(text, &tw, &th);
                    cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
                    cairo_move_to(cr, 12, std::max(0.0, (h - th) / 2));
                    pango_cairo_show_layout(cr, text);
                    g_object_unref(text);
                }
                return TRUE;
            })),
        this);
    return surface;
}

GtkWidget *Window::playbackControls()
{
    auto *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto button = [&](const char *label, const char *name, GCallback callback)
    {
        auto *widget = label ? gtk_button_new_with_label(label) : gtk_button_new();
        gtk_widget_set_name(widget, name);
        gtk_box_pack_start(GTK_BOX(bar), widget, false, false, 0);
        g_signal_connect(widget, "clicked", callback, this);
        return widget;
    };
    auto setIcon = [](GtkWidget *widget, const char *icon, const char *label)
    {
        auto *image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 14);
        gtk_button_set_image(GTK_BUTTON(widget), image);
        gtk_button_set_always_show_image(GTK_BUTTON(widget), true);
        gtk_widget_set_tooltip_text(widget, ui::tr(label));
        atk_object_set_name(gtk_widget_get_accessible(widget), ui::tr(label));
    };
    sourcePlay = button(nullptr, "source-play",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.playback.playing())
                    self.playback.pause();
                else
                    self.playback.play();
                self.pollPlayback();
            }));
    setIcon(sourcePlay, "media-playback-start-symbolic", "Play");
    auto *stop = button(nullptr, "source-stop",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                self.playback.pause();
                self.seekPreview(0);
                self.pollPlayback();
            }));
    setIcon(stop, "media-playback-stop-symbolic", "Stop");
    auto *previous = button(nullptr, "source-previous",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->stepPreview(-1);
            }));
    auto *next = button(nullptr, "source-next",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->stepPreview(1);
            }));
    setIcon(previous, "media-skip-backward-symbolic", "Previous frame");
    setIcon(next, "media-skip-forward-symbolic", "Next frame");
    sourceMute = button(ui::tr("Mute"), "source-mute",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                self.playback.mute(!self.playback.muted());
                self.pollPlayback();
            }));
    return bar;
}

void Window::buildSourcePreview(GtkWidget *media)
{
    preview = videoSurface("source-preview", 320, 180);
    gtk_box_pack_start(GTK_BOX(media), preview, true, true, 0);
    previewRetryButton = gtk_button_new_with_label(ui::tr("Retry preview"));
    gtk_widget_set_name(previewRetryButton, "retry-preview");
    gtk_widget_set_no_show_all(previewRetryButton, true);
    gtk_widget_set_halign(previewRetryButton, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(media), previewRetryButton, false, false, 0);
    g_signal_connect(previewRetryButton, "clicked",
        G_CALLBACK(+[](GtkButton *button, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *entry = self.selected();
                if (self.current || self.closing || self.previewError.empty() ||
                    !entry || !entry->ready || entry->info.duration <= 0)
                    return;
                if (gtk_window_get_focus(GTK_WINDOW(self.window)) == GTK_WIDGET(button))
                    gtk_widget_grab_focus(self.queueView);
                self.playback.clear();
                self.previewError.clear();
                self.refreshSplitter();
            }),
        this);
    sourcePlayback = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_pack_start(GTK_BOX(media), sourcePlayback, false, false, 0);
    sourceTimeline = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.04);
    gtk_widget_set_name(sourceTimeline, "source-timeline");
    atk_object_set_name(gtk_widget_get_accessible(sourceTimeline), ui::tr("Preview timeline"));
    gtk_scale_set_draw_value(GTK_SCALE(sourceTimeline), false);
    gtk_box_pack_start(GTK_BOX(sourcePlayback), sourceTimeline, false, false, 0);
    auto *bar = playbackControls();
    gtk_box_pack_start(GTK_BOX(sourcePlayback), bar, false, false, 0);
    sourcePosition = gtk_label_new("00:00:00.000 / 00:00:00.000");
    gtk_widget_set_name(sourcePosition, "preview-timecode");
    gtk_label_set_ellipsize(GTK_LABEL(sourcePosition), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(sourcePosition), 1);
    gtk_widget_set_margin_start(sourcePosition, 8);
    gtk_widget_set_has_tooltip(sourcePosition, true);
    g_signal_connect(sourcePosition, "query-tooltip",
        G_CALLBACK(+[](GtkWidget *widget, gint, gint, gboolean, GtkTooltip *tooltip, gpointer) -> gboolean
            {
                auto *label = GTK_LABEL(widget);
                if (!pango_layout_is_ellipsized(gtk_label_get_layout(label)))
                    return false;
                gtk_tooltip_set_text(tooltip, gtk_label_get_text(label));
                return true;
            }), nullptr);
    gtk_box_pack_end(GTK_BOX(bar), sourcePosition, true, true, 0);
    g_signal_connect(sourceTimeline, "value-changed",
        G_CALLBACK(+[](GtkRange *widget, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (!self.updatingSplit)
                    self.seekPreview(gtk_range_get_value(widget));
            }),
        this);
    gtk_widget_set_sensitive(sourcePlayback, false);
}

void Window::updatePosition()
{
    const auto *entry = selected();
    const double cursor = entry ? entry->cursor : 0;
    updatingSplit = true;
    gtk_range_set_value(GTK_RANGE(sourceTimeline), cursor);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(splitPosition), cursor);
    const auto time = timecode(cursor) + " / " + timecode(entry ? entry->info.duration : 0);
    gtk_label_set_text(GTK_LABEL(sourcePosition), time.c_str());
    updatingSplit = false;
}

void Window::pollPlayback()
{
    if (playback.poll())
        gtk_widget_queue_draw(preview);
    const auto failure = playback.takeError();
    if (!failure.empty())
    {
        previewError = failure;
        const auto *entry = selected();
        error(previewFailureHeading(entry ? entry->path : "") + "\n" + failure);
        gtk_widget_set_visible(previewRetryButton, entry && entry->ready && entry->info.duration > 0);
        gtk_widget_set_sensitive(previewRetryButton, !current);
        gtk_widget_queue_draw(preview);
    }
    if (auto *entry = selected(); entry && entry->ready && playback.available())
    {
        if (std::abs(entry->cursor - playback.position()) > 0.00001)
        {
            entry->cursor = playback.position();
            updatePosition();
        }
    }
    const bool playing = playback.playing();
    const char *playLabel = ui::tr(playing ? "Pause" : "Play");
    auto *accessible = gtk_widget_get_accessible(sourcePlay);
    if (g_strcmp0(atk_object_get_name(accessible), playLabel) != 0)
    {
        gtk_image_set_from_icon_name(GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(sourcePlay))),
            playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic",
            GTK_ICON_SIZE_BUTTON);
        gtk_widget_set_tooltip_text(sourcePlay, playLabel);
        atk_object_set_name(accessible, playLabel);
    }
    const char *muteLabel = ui::tr(playback.muted() ? "Unmute" : "Mute");
    if (std::string(gtk_button_get_label(GTK_BUTTON(sourceMute))) != muteLabel)
        gtk_button_set_label(GTK_BUTTON(sourceMute), muteLabel);
    gtk_widget_set_sensitive(sourcePlay, playback.available() && !current);
    gtk_widget_set_sensitive(sourceMute, playback.available() && !current);
}

void Window::buildSplitter()
{
    splitBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(splitBox), 10);
    auto *page = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(page), splitBox);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), page, gtk_label_new(ui::tr("Source Range")));
    auto *controlHeights = gtk_size_group_new(GTK_SIZE_GROUP_VERTICAL);
    auto addButton = [&](GtkWidget *box, const char *text, const char *name, GCallback callback)
    {
        auto *widget = gtk_button_new_with_label(ui::tr(text));
        gtk_size_group_add_widget(controlHeights, widget);
        gtk_widget_set_name(widget, name);
        g_signal_connect(widget, "clicked", callback, this);
        gtk_box_pack_start(GTK_BOX(box), widget, false, false, 0);
        return widget;
    };
    auto *position = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(splitBox), position, false, false, 0);
    gtk_box_pack_start(GTK_BOX(position), gtk_label_new(ui::tr("Playhead")), false, false, 0);
    splitPosition = timeSpin();
    gtk_size_group_add_widget(controlHeights, splitPosition);
    gtk_widget_set_name(splitPosition, "split-position");
    atk_object_set_name(gtk_widget_get_accessible(splitPosition), ui::tr("Playhead position"));
    gtk_box_pack_start(GTK_BOX(position), splitPosition, false, false, 0);
    auto *rangeToggle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(splitBox), rangeToggle, false, false, 0);
    splitEnabled = gtk_check_button_new_with_label(ui::tr("Use range for this file"));
    gtk_widget_set_valign(splitEnabled, GTK_ALIGN_CENTER);
    gtk_widget_set_name(splitEnabled, "split-enabled");
    gtk_box_pack_start(GTK_BOX(rangeToggle), splitEnabled, false, false, 0);
    auto *range = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(range), 8);
    gtk_grid_set_row_spacing(GTK_GRID(range), 8);
    gtk_box_pack_start(GTK_BOX(splitBox), range, false, false, 0);
    splitStart = timeSpin();
    splitEnd = timeSpin();
    gtk_size_group_add_widget(controlHeights, splitStart);
    gtk_size_group_add_widget(controlHeights, splitEnd);
    gtk_widget_set_name(splitStart, "split-start");
    gtk_widget_set_name(splitEnd, "split-end");
    auto addBoundary = [&](int row, const char *caption, GtkWidget *time,
                           const char *text, const char *name, const char *tip, GCallback callback)
    {
        auto *label = gtk_label_new(ui::tr(caption));
        atk_object_set_name(gtk_widget_get_accessible(time), ui::tr(caption));
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_grid_attach(GTK_GRID(range), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(range), time, 1, row, 1, 1);
        auto *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_tooltip_text(addButton(actions, text, name, callback), ui::tr(tip));
        gtk_grid_attach(GTK_GRID(range), actions, 2, row, 1, 1);
    };
    addBoundary(0, "In", splitStart, "Set In Point", "split-mark-start",
        "Set the In point to the current playhead position",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->markTrim(false);
            }));
    addBoundary(1, "Out (exclusive)", splitEnd, "Set Out Point", "split-mark-end",
        "Set the exclusive Out point to the current playhead position",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->markTrim(true);
            }));
    auto *resetRange = addButton(rangeToggle, "Reset range", "split-reset",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                auto *entry = self.selected();
                if (!entry || self.current)
                    return;
                entry->trimEnabled = false;
                entry->trimStart = 0;
                entry->trimEnd = entry->info.duration;
                self.refreshQueue();
            }));
    gtk_widget_set_tooltip_text(resetRange, ui::tr("Restore the source boundaries and use queue defaults"));
    g_object_unref(controlHeights);
    splitRangeSummary = gtk_label_new("");
    gtk_widget_set_no_show_all(splitRangeSummary, true);
    gtk_label_set_xalign(GTK_LABEL(splitRangeSummary), 0);
    gtk_label_set_line_wrap(GTK_LABEL(splitRangeSummary), true);
    gtk_box_pack_start(GTK_BOX(splitBox), splitRangeSummary, false, false, 0);
    const auto hintText = std::string(ui::tr("The enabled range overrides the queue trim defaults for this file.")) +
        "\n" + ui::tr("Stream copy cuts at keyframes. Select a video encoder for precise cuts.");
    auto *hint = gtk_label_new(hintText.c_str());
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_label_set_line_wrap(GTK_LABEL(hint), true);
    gtk_box_pack_start(GTK_BOX(splitBox), hint, false, false, 0);
    g_signal_connect(splitPosition, "value-changed",
        G_CALLBACK(+[](GtkSpinButton *widget, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (!self.updatingSplit)
                    self.seekPreview(gtk_spin_button_get_value(widget));
            }),
        this);
    for (auto *widget : {splitStart, splitEnd})
        g_signal_connect(widget, "value-changed",
            G_CALLBACK(+[](GtkSpinButton *, gpointer p)
                {
                    static_cast<Window *>(p)->editTrim();
                }),
            this);
    g_signal_connect(splitEnabled, "toggled",
        G_CALLBACK(+[](GtkToggleButton *, gpointer p)
            {
                static_cast<Window *>(p)->editTrim();
            }),
        this);
}

void Window::refreshSplitter()
{
    auto *entry = selected();
    const bool valid = entry && entry->ready && entry->info.duration > 0;
    gtk_widget_set_sensitive(splitBox, valid && !current);
    const bool changed = splitId != (entry ? entry->id : 0);
    splitId = entry ? entry->id : 0;
    if (changed || (valid && !playback.available() && previewError.empty()))
    {
        previewError.clear();
        if (valid)
            playback.open(entry->path, entry->info.duration, entry->cursor);
        else
            playback.clear();
    }
    gtk_widget_set_visible(previewRetryButton, valid && !previewError.empty());
    gtk_widget_queue_draw(preview);
    gtk_widget_set_sensitive(sourcePlayback, valid && !current && playback.available());
    updatingSplit = true;
    const double end = valid ? entry->info.duration : 0;
    for (auto *spin : {splitStart, splitEnd, splitPosition})
        gtk_spin_button_set_range(GTK_SPIN_BUTTON(spin), 0, end);
    gtk_range_set_range(GTK_RANGE(sourceTimeline), 0, std::max(0.001, end));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(splitEnabled), valid && entry->trimEnabled);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(splitStart), valid ? entry->trimStart : 0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(splitEnd), valid ? entry->trimEnd : 0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(splitPosition), valid ? entry->cursor : 0);
    updatingSplit = false;
    const bool invalid = valid && entry->trimEnabled && entry->trimEnd <= entry->trimStart;
    auto *summaryStyle = gtk_widget_get_style_context(splitRangeSummary);
    if (invalid)
        gtk_style_context_add_class(summaryStyle, "error");
    else
        gtk_style_context_remove_class(summaryStyle, "error");
    std::string rangeSummary = sourceRangeHint(entry != nullptr, entry && entry->loading, valid);
    if (valid && entry->trimEnabled)
        rangeSummary = invalid ? ui::tr("Out must be after In.")
                               : sourceSelectedRangeSummary(entry->trimStart, entry->trimEnd);
    else if (valid)
        rangeSummary = sourceDefaultRangeSummary(settings);
    gtk_label_set_text(GTK_LABEL(splitRangeSummary), rangeSummary.c_str());
    gtk_widget_set_visible(splitRangeSummary, !rangeSummary.empty());
    auto *outAccessible = gtk_widget_get_accessible(splitEnd);
    const auto *outIssue = invalid ? rangeSummary.c_str() : ui::tr("HH:MM:SS.mmm, MM:SS.mmm or seconds");
    if (g_strcmp0(atk_object_get_description(outAccessible), outIssue) != 0)
        atk_object_set_description(outAccessible, outIssue);
    updatePosition();
}

void Window::seekPreview(double seconds)
{
    auto *entry = selected();
    if (!entry || !entry->ready || current)
        return;
    entry->cursor = std::clamp(seconds, 0.0, entry->info.duration);
    playback.seek(entry->cursor);
    updatePosition();
}

void Window::stepPreview(int direction)
{
    playback.pause();
    auto *entry = selected();
    if (!entry)
        return;
    double step = 0.04;
    for (const auto &track : entry->info.tracks)
        if (track.type == Job::MediaType::Video && track.fps > 0)
        {
            step = 1 / track.fps;
            break;
        }
    seekPreview(entry->cursor + direction * step);
}

void Window::editTrim()
{
    auto *entry = selected();
    if (updatingSplit || !entry || current)
        return;
    entry->trimStart = gtk_spin_button_get_value(GTK_SPIN_BUTTON(splitStart));
    entry->trimEnd = gtk_spin_button_get_value(GTK_SPIN_BUTTON(splitEnd));
    entry->trimEnabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(splitEnabled));
    refreshSplitter();
    refreshQueue();
}

void Window::markTrim(bool end)
{
    auto *entry = selected();
    if (!entry || current)
        return;
    if (end)
        entry->trimEnd = entry->cursor;
    else
        entry->trimStart = entry->cursor;
    entry->trimEnabled = true;
    refreshSplitter();
    refreshQueue();
}

void Window::moveSelected(int direction)
{
    if (current)
        return;
    const auto *entry = selected();
    if (!entry)
        return;
    const auto it = std::find_if(entries.begin(), entries.end(),
        [&](const auto &item)
        {
            return item.get() == entry;
        });
    if (it == entries.end() || (direction < 0 && it == entries.begin()) ||
        (direction > 0 && it + 1 == entries.end()))
        return;
    auto *button = direction < 0 ? moveUpButton : moveDownButton;
    const bool hadFocus = gtk_window_get_focus(GTK_WINDOW(window)) == button;
    const auto index = int(std::distance(entries.begin(), it));
    auto *model = GTK_TREE_MODEL(queueModel);
    GtkTreeIter from, to;
    std::iter_swap(it, it + direction);
    if (gtk_tree_model_iter_nth_child(model, &from, nullptr, index) &&
        gtk_tree_model_iter_nth_child(model, &to, nullptr, index + direction))
    {
        refreshingQueue = true;
        gtk_list_store_swap(queueModel, &from, &to);
        refreshingQueue = false;
    }
    refreshQueue();
    if (hadFocus && !gtk_widget_get_sensitive(button))
        gtk_widget_grab_focus(queueView);
}
} // namespace cine::gtk
