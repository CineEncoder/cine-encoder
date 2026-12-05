// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"
#include "../localization.h"
#include <gdk/gdkkeysyms.h>
#include "core/encoding_choices.h"
#include "timecode.h"
#include "../queue_feedback.h"
#include "../preset_browser.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <utility>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace cine::gtk
{
namespace fs = std::filesystem;

namespace
{
enum QueueColumn
{
    Id,
    File,
    Duration,
    State,
    Destination,
    Trim,
    FormatName,
    Progress,
    ProgressText,
    ProgressTip,
    Poster,
    ProgressTiming,
    ProgressVisible,
    QueueColumns
};

enum TrackColumn
{
    Enabled,
    Type,
    Source,
    Codec,
    Language,
    Title,
    Default,
    TrackIndex,
    TrackTooltip,
    IsExternal,
    TrackColumns
};

GtkWidget *box(GtkOrientation orientation, int spacing = 8)
{
    return gtk_box_new(orientation, spacing);
}

void pack(GtkWidget *parent, GtkWidget *child, bool expand = false)
{
    gtk_box_pack_start(GTK_BOX(parent), child, expand, expand, 0);
}

GtkWidget *label(const std::string &text)
{
    auto *widget = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    return widget;
}

GtkWidget *scroll(GtkWidget *child)
{
    auto *widget = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(widget), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(widget), child);
    return widget;
}

GtkWidget *button(const char *text, GCallback callback, gpointer self)
{
    auto *widget = gtk_button_new_with_label(text);
    g_signal_connect(widget, "clicked", callback, self);
    return widget;
}

std::string durationText(double seconds)
{
    return std::isfinite(seconds) && seconds > 0 ? timecode(seconds) : "—";
}

std::string getText(GtkWidget *widget)
{
    if (GTK_IS_COMBO_BOX(widget))
    {
        const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget));
        return id ? id : "";
    }
    if (GTK_IS_TEXT_VIEW(widget))
    {
        auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget));
        GtkTextIter begin, end;
        gtk_text_buffer_get_bounds(buffer, &begin, &end);
        gchar *text = gtk_text_buffer_get_text(buffer, &begin, &end, false);
        std::string result = text;
        g_free(text);
        return result;
    }
    return gtk_entry_get_text(GTK_ENTRY(widget));
}

void setText(GtkWidget *widget, const std::string &value)
{
    if (GTK_IS_COMBO_BOX(widget))
    {
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(widget), value.c_str()))
        {
            gtk_combo_box_set_active(GTK_COMBO_BOX(widget), 0);
        }
    }
    else if (GTK_IS_TEXT_VIEW(widget))
        gtk_text_buffer_set_text(
            gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget)), value.c_str(), -1);
    else
        gtk_entry_set_text(GTK_ENTRY(widget), value.c_str());
}

std::string basename(const std::string &path)
{
    return fs::u8path(path).filename().u8string();
}
} // namespace

Window::Window(GtkApplication *app)
{
    settings.load(settingsPath());
    try
    {
        settings.outputNaming.load((fs::u8path(settingsPath()).parent_path() / "output-naming.xml").u8string());
    }
    catch (const std::exception &e)
    {
        g_warning("%s", e.what());
    }
    workspace.load(settingsPath());
    // Match untouched settings to their default preset without relabeling custom settings.
    if (workspace.selectedPreset.empty() && settings.values() == Settings{}.values())
        workspace.selectedPreset = "system:" + codecs().at(settings.codec).name;
    window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "Cine Encoder");
    gtk_window_set_default_size(GTK_WINDOW(window), 1440, 900);
    build();
    writeSettings();
    if (const auto reason = codecUnavailableReason(settings.codec); !reason.empty())
        error(reason + ". Select a supported codec variant in Video settings.");
    restoreWindowGeometry();
    worker.onProgress = [this](int value, float seconds)
    {
        percent = value;
        remaining = seconds;
    };
    worker.onLog = [this](const std::string &text)
    {
        std::lock_guard<std::mutex> lock(eventsMutex);
        if (logs.size() < 512 * 1024)
        {
            logs += text;
            if (!text.empty() && text.back() != '\n')
                logs += '\n';
        }
    };
    inspector = std::thread(
        [this]
        {
            inspectLoop();
        });
    timer = g_timeout_add(
        100,
        +[](gpointer data) -> gboolean
        {
            return static_cast<Window *>(data)->poll();
        },
        this);
    playbackTimer = g_timeout_add(
        16,
        +[](gpointer data) -> gboolean
        {
            static_cast<Window *>(data)->pollPlayback();
            return G_SOURCE_CONTINUE;
        },
        this);
    g_signal_connect(window, "delete-event",
        G_CALLBACK(+[](GtkWidget *, GdkEvent *, gpointer data) -> gboolean
            {
                return static_cast<Window *>(data)->close();
            }),
        this);
    g_signal_connect(window, "destroy",
        G_CALLBACK(+[](GtkWidget *, gpointer data)
            {
                auto &self = *static_cast<Window *>(data);
                self.playback.clear();
                if (self.playbackTimer)
                {
                    g_source_remove(self.playbackTimer);
                    self.playbackTimer = 0;
                }
                if (self.geometryIdle)
                {
                    g_source_remove(self.geometryIdle);
                    self.geometryIdle = 0;
                }
                if (self.workspaceFitTick)
                {
                    gtk_widget_remove_tick_callback(self.workspaceScroll, self.workspaceFitTick);
                    self.workspaceFitTick = 0;
                }
                self.window = nullptr;
                if (self.timer)
                {
                    g_source_remove(self.timer);
                    self.timer = 0;
                }
            }),
        this);
    g_signal_connect(window, "configure-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventConfigure *, gpointer data) -> gboolean
            {
                auto &self = *static_cast<Window *>(data);
                // Let GTK apply state and decoration changes before reading normal bounds.
                if (!self.geometryIdle)
                    self.geometryIdle = g_idle_add(
                        +[](gpointer data) -> gboolean
                        {
                            auto &self = *static_cast<Window *>(data);
                            self.geometryIdle = 0;
                            self.rememberWindowGeometry();
                            return G_SOURCE_REMOVE;
                        },
                        data);
                return false;
            }),
        this);
    g_signal_connect(window, "window-state-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventWindowState *event, gpointer data) -> gboolean
            {
                auto &self = *static_cast<Window *>(data);
                if (!(event->new_window_state & GDK_WINDOW_STATE_ICONIFIED))
                    self.workspace.geometry.maximized =
                        event->new_window_state & GDK_WINDOW_STATE_MAXIMIZED;
                return false;
            }),
        this);
    const auto savedSection = workspace.exportSection;
    gtk_widget_show_all(window);
    auto *pages = GTK_NOTEBOOK(settingsBox);
    int startupSection = 0;
    for (int index = 0; index < gtk_notebook_get_n_pages(pages); ++index)
        if (savedSection == gtk_notebook_get_tab_label_text(pages, gtk_notebook_get_nth_page(pages, index)))
        {
            startupSection = index;
            break;
        }
    auto *categories = GTK_FLOW_BOX(settingsCategory);
    gtk_flow_box_select_child(categories, gtk_flow_box_get_child_at_index(categories, startupSection));
    workspace.exportSection = gtk_notebook_get_tab_label_text(pages, gtk_notebook_get_nth_page(pages, startupSection));
}

void Window::restoreWindowGeometry()
{
    if (!workspace.geometry.valid())
        return;
    auto &bounds = workspace.geometry;
    auto *display = gtk_widget_get_display(window);
    auto *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor && gdk_display_get_n_monitors(display) > 0)
        monitor = gdk_display_get_monitor(display, 0);
    if (monitor)
    {
        GdkRectangle area;
        gdk_monitor_get_workarea(monitor, &area);
        bounds.width = std::min(bounds.width, area.width);
        bounds.height = std::min(bounds.height, area.height);
    }
    gtk_window_set_default_size(GTK_WINDOW(window), bounds.width, bounds.height);
    if (bounds.maximized)
        gtk_window_maximize(GTK_WINDOW(window));
}

void Window::rememberWindowGeometry()
{
    if (!window || !gtk_widget_get_mapped(window))
        return;
    const auto state = gdk_window_get_state(gtk_widget_get_window(window));
    if (state & GDK_WINDOW_STATE_ICONIFIED)
        return;
    workspace.geometry.maximized = state & GDK_WINDOW_STATE_MAXIMIZED;
    if (state & (GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_FULLSCREEN))
        return;
    auto &bounds = workspace.geometry;
    gtk_window_get_size(GTK_WINDOW(window), &bounds.width, &bounds.height);
}

Window::~Window()
{
    shutdown = true;
    inspectCondition.notify_all();
    worker.cancel();
    worker.wait();
    if (inspector.joinable())
        inspector.join();
    if (timer)
    {
        g_source_remove(timer);
        timer = 0;
    }
    if (playbackTimer)
    {
        g_source_remove(playbackTimer);
        playbackTimer = 0;
    }
    playback.clear();
    if (current)
        cleanup(*current);
    for (auto &job : pending)
        cleanup(job);
    if (window)
        gtk_widget_destroy(window);
    g_object_unref(queueModel);
    g_object_unref(tracksModel);
    g_object_unref(presetModel);
    g_object_unref(browserModel);
}

void Window::build()
{
    styleWorkspace();
    gtk_window_set_titlebar(GTK_WINDOW(window), buildTitlebar());
    auto *root = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window), root);
    workspaceNavigation = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_container_set_border_width(GTK_CONTAINER(workspaceNavigation), 5);
    gtk_widget_set_no_show_all(workspaceNavigation, true);
    pack(root, workspaceNavigation);
    workspaceScroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(workspaceScroll),
        GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(workspaceScroll), 440);
    workspacePages = gtk_stack_new();
    gtk_stack_set_homogeneous(GTK_STACK(workspacePages), FALSE);
    gtk_widget_set_margin_start(workspacePages, 5);
    gtk_widget_set_margin_end(workspacePages, 5);
    gtk_widget_set_margin_top(workspacePages, 5);
    gtk_widget_set_margin_bottom(workspacePages, 5);
    gtk_container_add(GTK_CONTAINER(workspaceScroll), workspacePages);
    gtk_container_set_focus_vadjustment(GTK_CONTAINER(workspacePages),
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(workspaceScroll)));
    pack(root, workspaceScroll, true);
    workspaceSplit = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_stack_add_named(GTK_STACK(workspacePages), workspaceSplit, "queue");
    leftSplit = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_size_request(leftSplit, 250, -1);
    gtk_paned_pack1(GTK_PANED(leftSplit), buildMediaBrowser(), true, false);
    gtk_paned_pack2(GTK_PANED(leftSplit), buildPresetBrowser(), true, false);
    gtk_paned_set_position(GTK_PANED(leftSplit), 360);
    gtk_paned_pack1(GTK_PANED(workspaceSplit), leftSplit, false, false);
    settingsSplit = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_name(settingsSplit, "settings-split");
    gtk_paned_pack2(GTK_PANED(workspaceSplit), settingsSplit, true, false);
    rightSplit = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_size_request(rightSplit, 440, -1);
    gtk_paned_pack1(GTK_PANED(settingsSplit), rightSplit, true, false);
    g_signal_connect_after(settingsSplit, "size-allocate",
        G_CALLBACK(+[](GtkWidget *widget, GtkAllocation *allocation, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (!self.settingsPanePositioned && allocation->width > 1)
                {
                    self.settingsPanePositioned = true;
                    gtk_paned_set_position(GTK_PANED(widget), allocation->width - self.exportPaneWidth);
                }
            }),
        this);
    gtk_paned_set_position(GTK_PANED(workspaceSplit), 326);
    gtk_paned_set_position(GTK_PANED(rightSplit), 410);
    auto *queuePanel = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(queuePanel), "workspace-panel");
    gtk_paned_pack1(GTK_PANED(rightSplit), queuePanel, true, false);
    queueHeading = label(ui::tr("Queue"));
    gtk_widget_set_name(queueHeading, "panel-title");
    gtk_label_set_ellipsize(GTK_LABEL(queueHeading), PANGO_ELLIPSIZE_END);
    gtk_widget_set_size_request(queueHeading, -1, 34);
    pack(queuePanel, queueHeading);
    queueToolbar = box(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(queueToolbar, "queue-toolbar");
    gtk_container_set_border_width(GTK_CONTAINER(queueToolbar), 5);
    fileButtons = box(GTK_ORIENTATION_HORIZONTAL, 3);
    auto tool = [&](const char *icon, const char *tip, GCallback callback)
    {
        auto *action = iconButton(icon, tip, callback);
        pack(fileButtons, action);
        gtk_widget_set_sensitive(action, false);
        return action;
    };
    addFilesButton = button(ui::tr("Add files…"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->chooseFiles();
            }),
        this);
    gtk_widget_set_tooltip_text(addFilesButton, ui::tr("Add files (Ctrl+O)"));
    gtk_widget_set_name(addFilesButton, "queue-add-files");
    pack(fileButtons, addFilesButton);
    removeButton = tool("list-remove-symbolic", "Remove selected source",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->removeSelected();
            }));
    moveUpButton = tool("go-up-symbolic", "Move up",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->moveSelected(-1);
            }));
    gtk_widget_set_name(moveUpButton, "queue-move-up");
    moveDownButton = tool("go-down-symbolic", "Move down",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->moveSelected(1);
            }));
    gtk_widget_set_name(moveDownButton, "queue-move-down");
    gtk_widget_set_halign(fileButtons, GTK_ALIGN_START);
    pack(queueToolbar, fileButtons);
    pack(queuePanel, queueToolbar);
    queueModel = gtk_list_store_new(QueueColumns, G_TYPE_UINT, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_BOOLEAN);
    queueView = gtk_tree_view_new_with_model(GTK_TREE_MODEL(queueModel));
    gtk_widget_set_name(queueView, "media-queue");
    auto *sourceRenderer = gtk_cell_renderer_text_new();
    g_object_set(sourceRenderer, "ellipsize", PANGO_ELLIPSIZE_END, "ypad", 6, nullptr);
    auto *sourceColumn = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(sourceColumn, ui::tr("Source"));
    gtk_tree_view_column_set_expand(sourceColumn, true);
    gtk_tree_view_column_set_resizable(sourceColumn, true);
    auto *sourceIcon = gtk_cell_renderer_pixbuf_new();
    g_object_set(sourceIcon, "xpad", 6, nullptr);
    gtk_tree_view_column_pack_start(sourceColumn, sourceIcon, false);
    gtk_tree_view_column_set_cell_data_func(sourceColumn, sourceIcon,
        +[](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *model, GtkTreeIter *iter,
             gpointer)
        {
            GdkPixbuf *poster = nullptr;
            gtk_tree_model_get(model, iter, Poster, &poster, -1);
            if (poster)
            {
                g_object_set(cell, "pixbuf", poster, nullptr);
                g_object_unref(poster);
            }
            else
                g_object_set(cell, "icon-name", "video-x-generic-symbolic", nullptr);
        },
        nullptr, nullptr);
    gtk_tree_view_column_pack_start(sourceColumn, sourceRenderer, true);
    gtk_tree_view_column_set_cell_data_func(sourceColumn, sourceRenderer,
        +[](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *model, GtkTreeIter *iter,
             gpointer)
        {
            gchar *name = nullptr, *duration = nullptr, *range = nullptr, *format = nullptr, *output = nullptr;
            gtk_tree_model_get(model, iter, File, &name, Duration, &duration, Trim, &range,
                FormatName, &format, Destination, &output, -1);
            std::string metadata = range && *range ? range : "";
            for (const auto *part : {format, duration})
                if (part && *part)
                    metadata += (metadata.empty() ? "" : " · ") + std::string(part);
            auto *headline = g_markup_printf_escaped("<b>%s</b>", name ? name : "");
            auto *details = g_markup_printf_escaped("<small>%s</small>", metadata.c_str());
            auto *destination = g_markup_printf_escaped("<small>%s%s</small>",
                output && *output ? "→  " : "", output ? output : "");
            const auto markup = std::string(headline) +
                (metadata.empty() ? "" : std::string("\n") + details) +
                (output && *output ? std::string("\n") + destination : "");
            g_object_set(cell, "markup", markup.c_str(), nullptr);
            for (auto *value : {headline, details, destination, name, duration, range, format, output})
                g_free(value);
        },
        nullptr, nullptr);
    gtk_tree_view_append_column(GTK_TREE_VIEW(queueView), sourceColumn);
    auto *statusArea = gtk_cell_area_box_new();
    gtk_orientable_set_orientation(GTK_ORIENTABLE(statusArea), GTK_ORIENTATION_VERTICAL);
    gtk_cell_area_box_set_spacing(GTK_CELL_AREA_BOX(statusArea), 3);
    auto *progressColumn = gtk_tree_view_column_new_with_area(statusArea);
    gtk_tree_view_column_set_title(progressColumn, ui::tr("Status"));
    auto *state = gtk_cell_renderer_text_new();
    g_object_set(state, "xpad", 6, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
    gtk_tree_view_column_pack_start(progressColumn, state, false);
    gtk_tree_view_column_add_attribute(progressColumn, state, "text", ProgressText);
    auto *progress = gtk_cell_renderer_progress_new();
    gtk_cell_renderer_set_fixed_size(progress, -1, 5);
    g_object_set(progress, "text", "", "xpad", 6, "ypad", 0, nullptr);
    gtk_tree_view_column_pack_start(progressColumn, progress, false);
    gtk_tree_view_column_add_attribute(progressColumn, progress, "value", Progress);
    gtk_tree_view_column_add_attribute(progressColumn, progress, "visible", ProgressVisible);
    auto *timing = gtk_cell_renderer_text_new();
    g_object_set(timing, "xpad", 6, "scale", 0.9, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
    gtk_tree_view_column_pack_start(progressColumn, timing, false);
    gtk_tree_view_column_set_cell_data_func(progressColumn, timing,
        +[](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *model, GtkTreeIter *row, gpointer)
        {
            gchar *text = nullptr;
            gboolean showProgress = FALSE;
            gtk_tree_model_get(model, row, ProgressVisible, &showProgress, ProgressTiming, &text, -1);
            // Keep the timing cell below the bar to absorb spare row height.
            // GTK can give that space to the bar if it becomes the last visible cell.
            g_object_set(cell, "text", text && *text ? text : " ", "visible", showProgress, nullptr);
            g_free(text);
        }, nullptr, nullptr);
    gtk_tree_view_column_set_min_width(progressColumn, 130);
    gtk_tree_view_column_set_resizable(progressColumn, true);
    gtk_tree_view_append_column(GTK_TREE_VIEW(queueView), progressColumn);
    gtk_widget_set_has_tooltip(queueView, true);
    g_signal_connect(queueView, "query-tooltip",
        G_CALLBACK(+[](GtkWidget *widget, gint x, gint y, gboolean keyboard,
                       GtkTooltip *tooltip, gpointer) -> gboolean
            {
                auto *view = GTK_TREE_VIEW(widget);
                GtkTreeModel *model = nullptr;
                GtkTreePath *path = nullptr;
                GtkTreeIter row;
                if (!gtk_tree_view_get_tooltip_context(view, &x, &y, keyboard, &model, &path, &row))
                    return false;

                gchar *markup = nullptr;
                gtk_tree_model_get(model, &row, ProgressTip, &markup, -1);
                const bool hasText = markup && *markup;
                if (hasText)
                {
                    auto *caption = GTK_LABEL(gtk_label_new(nullptr));
                    gtk_label_set_markup(caption, markup);
                    gtk_label_set_xalign(caption, 0);
                    gtk_label_set_line_wrap(caption, true);
                    gtk_label_set_line_wrap_mode(caption, PANGO_WRAP_WORD_CHAR);
                    gtk_label_set_max_width_chars(caption, 56);
                    gtk_widget_show(GTK_WIDGET(caption));
                    gtk_tooltip_set_custom(tooltip, GTK_WIDGET(caption));
                    gtk_tree_view_set_tooltip_row(view, tooltip, path);
                }
                g_free(markup);
                gtk_tree_path_free(path);
                return hasText;
            }), nullptr);
    g_signal_connect(queueView, "row-activated",
        G_CALLBACK(+[](GtkTreeView *, GtkTreePath *, GtkTreeViewColumn *, gpointer p)
            {
                static_cast<Window *>(p)->focusExportSettings();
            }),
        this);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(queueView)), "changed",
        G_CALLBACK(+[](GtkTreeSelection *, gpointer p)
            {
                static_cast<Window *>(p)->selectionChanged();
            }),
        this);
    g_signal_connect(queueView, "key-press-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventKey *event, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || !self.selected())
                    return FALSE;
                const auto modifiers = event->state & gtk_accelerator_get_default_mod_mask();
                if (modifiers == GDK_CONTROL_MASK &&
                    (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_Down))
                {
                    self.moveSelected(event->keyval == GDK_KEY_Up ? -1 : 1);
                    return TRUE;
                }
                if (modifiers || event->keyval != GDK_KEY_Delete)
                    return FALSE;
                self.removeSelected();
                return TRUE;
            }),
        this);
    buildQueueMenu();
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(queueView), FALSE);
    auto *queueScroll = scroll(queueView);
    gtk_widget_set_size_request(queueScroll, -1, 140);
    auto *queueOverlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(queueOverlay), queueScroll);
    queueEmpty = box(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_halign(queueEmpty, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(queueEmpty, GTK_ALIGN_CENTER);
    auto *emptyTitle = gtk_label_new(nullptr);
    auto *emptyTitleMarkup = g_markup_printf_escaped("<b>%s</b>", ui::tr("Queue is empty"));
    gtk_label_set_markup(GTK_LABEL(emptyTitle), emptyTitleMarkup);
    g_free(emptyTitleMarkup);
    pack(queueEmpty, emptyTitle);
    auto *emptyHint = gtk_label_new(ui::tr("Drop files from the Media Browser or your file manager."));
    gtk_label_set_line_wrap(GTK_LABEL(emptyHint), true);
    gtk_label_set_max_width_chars(GTK_LABEL(emptyHint), 42);
    gtk_label_set_justify(GTK_LABEL(emptyHint), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_start(emptyHint, 12);
    gtk_widget_set_margin_end(emptyHint, 12);
    pack(queueEmpty, emptyHint);
    auto *emptyAdd = button(ui::tr("Add files…"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                self.chooseFiles();
                if (!self.entries.empty())
                    gtk_widget_grab_focus(self.queueView);
            }),
        this);
    gtk_widget_set_halign(emptyAdd, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(emptyAdd, ui::tr("Add files (Ctrl+O)"));
    pack(queueEmpty, emptyAdd);
    gtk_overlay_add_overlay(GTK_OVERLAY(queueOverlay), queueEmpty);
    auto *queueHintRow = box(GTK_ORIENTATION_HORIZONTAL);
    queueHint = label("");
    gtk_widget_set_name(queueHint, "queue-start-hint");
    gtk_label_set_ellipsize(GTK_LABEL(queueHint), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(queueHint), "muted");
    pack(queueHintRow, queueHint, true);
    queueStartTrackAction = button(ui::tr("Edit tracks"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || !self.queueStartTarget.id)
                    return;
                if (self.queueStartTarget.editor == QueueStartEditor::Unreadable)
                {
                    gtk_menu_item_activate(GTK_MENU_ITEM(self.selectUnreadableMenuItem));
                    return;
                }
                const bool editCrop = self.queueStartTarget.editor == QueueStartEditor::Crop;
                const bool editRate = self.queueStartTarget.editor == QueueStartEditor::RateControl;
                if (editCrop || editRate)
                {
                    self.showWorkspaceSection(self.exportPanel);
                    auto *pages = GTK_NOTEBOOK(self.settingsBox);
                    for (int page = 0; page < gtk_notebook_get_n_pages(pages); ++page)
                        if (g_strcmp0(gtk_notebook_get_tab_label_text(pages, gtk_notebook_get_nth_page(pages, page)),
                                editCrop ? "Crop & trim" : "Rate control") == 0)
                        {
                            auto *categories = GTK_FLOW_BOX(self.settingsCategory);
                            gtk_flow_box_select_child(categories, gtk_flow_box_get_child_at_index(categories, page));
                            gtk_widget_grab_focus(self.controls.at(editCrop ? "cropLeft" : "twoPass"));
                            break;
                        }
                    return;
                }
                const auto entry = std::find_if(self.entries.begin(), self.entries.end(),
                    [&](const auto &item) { return item->id == self.queueStartTarget.id; });
                if (entry == self.entries.end())
                    return;
                const bool editRange = self.queueStartTarget.editor == QueueStartEditor::Range;
                auto *path = gtk_tree_path_new_from_indices(int(std::distance(self.entries.begin(), entry)), -1);
                gtk_tree_view_set_cursor(GTK_TREE_VIEW(self.queueView), path, nullptr, false);
                gtk_tree_path_free(path);
                if (self.queueStartTarget.editor == QueueStartEditor::Audio ||
                    self.queueStartTarget.editor == QueueStartEditor::Subtitle)
                {
                    gtk_menu_item_activate(GTK_MENU_ITEM(self.audioSubtitleSettingsMenuItem));
                    return;
                }
                gtk_menu_item_activate(GTK_MENU_ITEM(editRange ? self.sourceRangeMenuItem : self.sourceTracksMenuItem));
                if (editRange)
                {
                    gtk_widget_grab_focus(self.splitEnd);
                    gtk_editable_select_region(GTK_EDITABLE(self.splitEnd), 0, -1);
                }
            }),
        this);
    gtk_widget_set_name(queueStartTrackAction, "queue-edit-tracks");
    gtk_style_context_add_class(gtk_widget_get_style_context(queueStartTrackAction), "link");
    pack(queueHintRow, queueStartTrackAction);
    gtk_widget_show(queueHint);
    gtk_widget_set_no_show_all(queueStartTrackAction, true);
    gtk_widget_set_no_show_all(queueHintRow, true);
    pack(queuePanel, queueHintRow);
    pack(queuePanel, queueOverlay, true);
    GtkTargetEntry targets[] = {{const_cast<char *>("text/uri-list"), 0, 0}};
    const auto dragMotion =
        +[](GtkWidget *, GdkDragContext *context, gint, gint, guint time, gpointer p) -> gboolean
        {
            const auto &self = *static_cast<Window *>(p);
            if (!self.current && !self.closing)
                return FALSE;
            gdk_drag_status(context, static_cast<GdkDragAction>(0), time);
            return TRUE;
        };
    const auto dropFiles =
        +[](GtkWidget *, GdkDragContext *context, gint, gint, GtkSelectionData *data,
                    guint, guint time, gpointer p)
        {
            auto &self = *static_cast<Window *>(p);
            const bool fromBrowser = gtk_drag_get_source_widget(context) == self.mediaBrowser;
            gchar **uris = gtk_selection_data_get_uris(data);
            const auto count = uris ? g_strv_length(uris) : 0;
            std::vector<std::string> paths;
            if (uris)
                for (int i = 0; uris[i]; ++i)
                {
                    gchar *path = g_filename_from_uri(uris[i], nullptr, nullptr);
                    if (path && (fromBrowser || g_file_test(path, G_FILE_TEST_IS_REGULAR)))
                        paths.emplace_back(path);
                    g_free(path);
                }
            g_strfreev(uris);
            const bool accepting = !self.current && !self.closing;
            if (accepting)
            {
                if (!paths.empty())
                {
                    const bool wasEmpty = self.entries.empty();
                    self.addFiles(paths, count - paths.size());
                    if (wasEmpty && !self.entries.empty())
                        gtk_widget_grab_focus(self.queueView);
                }
                else
                    self.error(ui::tr(queueDropHint));
            }
            gtk_drag_finish(context, accepting && !paths.empty(), false, time);
        };
    for (auto *target : {queueView, queueOverlay})
    {
        gtk_drag_dest_set(target, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
        g_signal_connect(target, "drag-motion", G_CALLBACK(dragMotion), this);
        g_signal_connect(target, "drag-data-received", G_CALLBACK(dropFiles), this);
    }
    notebook = gtk_notebook_new();
    gtk_widget_set_name(notebook, "main-tabs");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook), true);
    auto *previewPanel = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(previewPanel, "preview-panel");
    gtk_paned_pack2(GTK_PANED(rightSplit), previewPanel, true, false);
    pack(previewPanel, notebook, true);
    pack(previewPanel, buildErrorBanner());
    auto *media = box(GTK_ORIENTATION_VERTICAL);
    gtk_container_set_border_width(GTK_CONTAINER(media), 12);
    buildSourcePreview(media);
    auto *trackPage = box(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(trackPage), 12);
    trackSourceName = label("");
    gtk_widget_set_name(trackSourceName, "track-source-name");
    gtk_label_set_ellipsize(GTK_LABEL(trackSourceName), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_no_show_all(trackSourceName, true);
    pack(trackPage, trackSourceName);
    trackButtons = box(GTK_ORIENTATION_HORIZONTAL);
    addTracksButton = button(ui::tr("Add External Tracks…"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->chooseFiles(true);
            }),
        this);
    openSourceButton = button(ui::tr("Open Source Folder"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (const auto *entry = self.selected())
                    self.openLocalPath(fs::u8path(entry->path).parent_path().u8string());
            }),
        this);
    gtk_widget_set_sensitive(addTracksButton, false);
    gtk_widget_set_sensitive(openSourceButton, false);
    copySourcePathButton = gtk_button_new_from_icon_name("edit-copy-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_name(copySourcePathButton, "copy-source-path");
    gtk_widget_set_tooltip_text(copySourcePathButton, ui::tr("Copy source path"));
    atk_object_set_name(gtk_widget_get_accessible(copySourcePathButton), ui::tr("Copy source path"));
    gtk_widget_set_sensitive(copySourcePathButton, false);
    g_signal_connect(copySourcePathButton, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p)
        {
            static_cast<Window *>(p)->copySourcePath();
        }), this);
    pack(trackButtons, addTracksButton);
    pack(trackButtons, openSourceButton);
    pack(trackButtons, copySourcePathButton);
    pack(trackPage, trackButtons);
    tracksModel = gtk_list_store_new(TrackColumns, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_UINT, G_TYPE_STRING, G_TYPE_BOOLEAN);
    tracksView = gtk_tree_view_new_with_model(GTK_TREE_MODEL(tracksModel));
    gtk_widget_set_name(tracksView, "source-tracks");
    gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(tracksView), TrackTooltip);
    GtkTreeViewColumn *defaultColumn = nullptr;
    for (int col : {Enabled, Default})
    {
        auto *renderer = gtk_cell_renderer_toggle_new();
        g_object_set(renderer, "indicator-size", 16, nullptr);
        g_object_set_data(G_OBJECT(renderer), "column", GINT_TO_POINTER(col));
        g_signal_connect(renderer, "toggled",
            G_CALLBACK(+[](GtkCellRendererToggle *renderer, gchar *path, gpointer p)
                {
                    auto &self = *static_cast<Window *>(p);
                    auto *entry = self.selected();
                    if (!entry || self.current)
                        return;
                    GtkTreeIter iter;
                    if (!gtk_tree_model_get_iter_from_string(
                            GTK_TREE_MODEL(self.tracksModel), &iter, path))
                        return;
                    guint index;
                    gtk_tree_model_get(
                        GTK_TREE_MODEL(self.tracksModel), &iter, TrackIndex, &index, -1);
                    if (index >= entry->tracks.size())
                        return;
                    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(renderer), "column")) == Enabled)
                        entry->tracks[index].enabled = !entry->tracks[index].enabled;
                    else
                        entry->tracks[index].track.disposition ^= 1;
                    self.refreshQueue();
                }),
            this);
        auto *column = gtk_tree_view_column_new_with_attributes(
            ui::tr(col == Enabled ? "Use" : "Default"), renderer, "active", col, nullptr);
        if (col == Enabled)
            gtk_tree_view_append_column(GTK_TREE_VIEW(tracksView), column);
        else
            defaultColumn = column;
    }
    auto *trackRenderer = gtk_cell_renderer_text_new();
    g_object_set(trackRenderer, "ellipsize", PANGO_ELLIPSIZE_END, "ypad", 4, nullptr);
    auto *trackColumn = gtk_tree_view_column_new_with_attributes(ui::tr("Track"), trackRenderer, nullptr);
    gtk_tree_view_column_set_expand(trackColumn, true);
    gtk_tree_view_column_set_resizable(trackColumn, true);
    gtk_tree_view_column_set_cell_data_func(trackColumn, trackRenderer,
        +[](GtkTreeViewColumn *, GtkCellRenderer *cell, GtkTreeModel *model, GtkTreeIter *row, gpointer)
        {
            gchar *type = nullptr, *format = nullptr, *source = nullptr;
            gboolean external = FALSE;
            gtk_tree_model_get(model, row, Type, &type, Codec, &format, Source, &source, IsExternal, &external, -1);
            const auto description = std::string(type ? type : "") +
                (format && *format ? " · " + std::string(format) : "");
            auto *markup = source && external
                ? g_markup_printf_escaped("%s\n<small>%s</small>", description.c_str(), source)
                : g_markup_escape_text(description.c_str(), -1);
            g_object_set(cell, "markup", markup, nullptr);
            for (auto *value : {markup, type, format, source})
                g_free(value);
        }, nullptr, nullptr);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tracksView), trackColumn);
    for (int col : {Language, Title})
    {
        auto *renderer = gtk_cell_renderer_text_new();
        g_object_set(renderer, "editable", true, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
        g_object_set_data(G_OBJECT(renderer), "column", GINT_TO_POINTER(col));
        g_signal_connect(renderer, "edited",
            G_CALLBACK(+[](GtkCellRendererText *renderer, gchar *path, gchar *text, gpointer p)
                {
                    auto &self = *static_cast<Window *>(p);
                    auto *entry = self.selected();
                    if (!entry || self.current)
                        return;
                    GtkTreeIter iter;
                    if (!gtk_tree_model_get_iter_from_string(
                            GTK_TREE_MODEL(self.tracksModel), &iter, path))
                        return;
                    guint index;
                    gtk_tree_model_get(
                        GTK_TREE_MODEL(self.tracksModel), &iter, TrackIndex, &index, -1);
                    if (index >= entry->tracks.size())
                        return;
                    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(renderer), "column")) ==
                        Language)
                        entry->tracks[index].track.language = text;
                    else
                        entry->tracks[index].track.title = text;
                    self.refreshTracks();
                }),
            this);
        auto *column = gtk_tree_view_column_new_with_attributes(
            ui::tr(col == Language ? "Language" : "Track title"), renderer, "text", col, nullptr);
        gtk_tree_view_column_set_resizable(column, true);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tracksView), column);
    }
    gtk_tree_view_append_column(GTK_TREE_VIEW(tracksView), defaultColumn);
    tracksEmptyHint = label(sourceTracksHint(false, false));
    gtk_widget_set_name(tracksEmptyHint, "source-tracks-summary");
    gtk_label_set_line_wrap(GTK_LABEL(tracksEmptyHint), true);
    gtk_widget_set_no_show_all(tracksEmptyHint, true);
    pack(trackPage, tracksEmptyHint);
    trackExportSettingsButton = button(ui::tr("Audio & subtitles settings"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (!self.current)
                    gtk_menu_item_activate(GTK_MENU_ITEM(self.audioSubtitleSettingsMenuItem));
            }),
        this);
    gtk_widget_set_no_show_all(trackExportSettingsButton, true);
    gtk_widget_set_halign(trackExportSettingsButton, GTK_ALIGN_START);
    pack(trackPage, trackExportSettingsButton);
    pack(trackPage, scroll(tracksView), true);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), media, label(ui::tr("Preview")));
    settingsBox = gtk_notebook_new();
    buildSettings(settingsBox);
    gtk_widget_set_name(settingsBox, "export-settings");
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(settingsBox), false);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(settingsBox), false);
    auto *settingsPanel = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(settingsPanel, "export-settings-panel");
    gtk_style_context_add_class(gtk_widget_get_style_context(settingsPanel), "workspace-panel");
    gtk_widget_set_size_request(settingsPanel, 280, -1);
    auto *settingsTitle = label(ui::tr("Export Settings"));
    gtk_widget_set_name(settingsTitle, "panel-title");
    auto *settingsHeader = box(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_name(settingsHeader, "export-settings-heading");
    gtk_widget_set_size_request(settingsHeader, -1, 34);
    gtk_label_set_ellipsize(GTK_LABEL(settingsTitle), PANGO_ELLIPSIZE_END);
    gtk_label_set_single_line_mode(GTK_LABEL(settingsTitle), true);
    pack(settingsHeader, settingsTitle, true);
    exportSettingsState = label(ui::tr("Queue defaults"));
    gtk_widget_set_name(exportSettingsState, "export-settings-state");
    gtk_label_set_xalign(GTK_LABEL(exportSettingsState), 1);
    gtk_label_set_justify(GTK_LABEL(exportSettingsState), GTK_JUSTIFY_RIGHT);
    gtk_label_set_single_line_mode(GTK_LABEL(exportSettingsState), true);
    gtk_style_context_add_class(gtk_widget_get_style_context(exportSettingsState), "muted");
    pack(settingsHeader, exportSettingsState);
    pack(settingsPanel, settingsHeader);
    activePresetLabel = label("");
    gtk_widget_set_name(activePresetLabel, "active-preset-summary");
    gtk_label_set_ellipsize(GTK_LABEL(activePresetLabel), PANGO_ELLIPSIZE_END);
    exportContainerLabel = label("");
    gtk_label_set_ellipsize(GTK_LABEL(exportContainerLabel), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(exportContainerLabel), 16);
    auto *exportSummary = box(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(exportSummary, 12);
    gtk_widget_set_margin_end(exportSummary, 12);
    gtk_widget_set_margin_top(exportSummary, 6);
    for (auto *item : {activePresetLabel, exportContainerLabel})
        gtk_style_context_add_class(gtk_widget_get_style_context(item), "muted");
    pack(exportSummary, activePresetLabel, true);
    pack(exportSummary, exportContainerLabel);
    pack(settingsPanel, exportSummary);
    settingsCategory = gtk_flow_box_new();
    gtk_widget_set_name(settingsCategory, "settings-category");
    atk_object_set_name(gtk_widget_get_accessible(settingsCategory), ui::tr("Export settings sections"));
    atk_object_set_role(gtk_widget_get_accessible(settingsCategory), ATK_ROLE_PAGE_TAB_LIST);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(settingsCategory), GTK_SELECTION_BROWSE);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(settingsCategory), 4);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(settingsCategory), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(settingsCategory), true);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(settingsCategory), 3);
    gtk_widget_set_margin_start(settingsCategory, 12);
    gtk_widget_set_margin_end(settingsCategory, 12);
    gtk_widget_set_margin_top(settingsCategory, 12);
    for (int page = 0; page < gtk_notebook_get_n_pages(GTK_NOTEBOOK(settingsBox)); ++page)
    {
        const auto *title = ui::tr(gtk_notebook_get_tab_label_text(GTK_NOTEBOOK(settingsBox),
            gtk_notebook_get_nth_page(GTK_NOTEBOOK(settingsBox), page)));
        auto *tab = gtk_flow_box_child_new();
        auto *caption = GTK_LABEL(gtk_label_new(title));
        gtk_label_set_line_wrap(caption, true);
        gtk_label_set_max_width_chars(caption, 16);
        gtk_label_set_justify(caption, GTK_JUSTIFY_CENTER);
        gtk_widget_set_valign(GTK_WIDGET(caption), GTK_ALIGN_CENTER);
        gtk_container_add(GTK_CONTAINER(tab), GTK_WIDGET(caption));
        gtk_widget_set_tooltip_text(tab, title);
        atk_object_set_name(gtk_widget_get_accessible(tab), title);
        atk_object_set_role(gtk_widget_get_accessible(tab), ATK_ROLE_PAGE_TAB);
        gtk_flow_box_insert(GTK_FLOW_BOX(settingsCategory), tab, -1);
    }
    gtk_flow_box_select_child(GTK_FLOW_BOX(settingsCategory),
        gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(settingsCategory), 0));
    g_signal_connect(settingsCategory, "selected-children-changed",
        G_CALLBACK(+[](GtkFlowBox *widget, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                auto *pages = GTK_NOTEBOOK(self.settingsBox);
                auto *selected = gtk_flow_box_get_selected_children(widget);
                if (selected)
                {
                    const auto index = gtk_flow_box_child_get_index(GTK_FLOW_BOX_CHILD(selected->data));
                    gtk_notebook_set_current_page(pages, index);
                    self.workspace.exportSection = gtk_notebook_get_tab_label_text(
                        pages, gtk_notebook_get_nth_page(pages, index));
                }
                else
                    gtk_flow_box_select_child(widget, gtk_flow_box_get_child_at_index(
                        widget, gtk_notebook_get_current_page(pages)));
                g_list_free(selected);
            }),
        this);
    pack(settingsPanel, settingsCategory);
    videoCopyHint = label(ui::tr("Video stream copy preserves source quality and bitrate. Choose a video encoder to adjust these or resize."));
    gtk_label_set_line_wrap(GTK_LABEL(videoCopyHint), true);
    gtk_label_set_max_width_chars(GTK_LABEL(videoCopyHint), 34);
    gtk_widget_set_margin_start(videoCopyHint, 12);
    gtk_widget_set_margin_end(videoCopyHint, 12);
    gtk_widget_set_margin_top(videoCopyHint, 6);
    gtk_widget_set_no_show_all(videoCopyHint, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(videoCopyHint), "muted");
    pack(settingsPanel, videoCopyHint);
    pack(settingsPanel, settingsBox, true);
    gtk_paned_pack2(GTK_PANED(settingsSplit), settingsPanel, false, false);
    exportPanel = settingsPanel;
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), trackPage, label(ui::tr("Source")));
    buildSplitter();
    logView = gtk_text_view_new();
    gtk_widget_set_name(logView, "queue-log");
    atk_object_set_name(gtk_widget_get_accessible(logView), "Queue log");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(logView), false);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(logView), false);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(logView), true);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(logView), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(logView), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(logView), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(logView), 6);
    logBuffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(logView));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(logBuffer, &end);
    logEnd = gtk_text_buffer_create_mark(logBuffer, nullptr, &end, false);
    auto *logPage = box(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(logPage), 8);
    copyLogButton = button(ui::tr("Copy log"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                GtkTextIter start;
                GtkTextIter end;
                gtk_text_buffer_get_bounds(self.logBuffer, &start, &end);
                auto *content = gtk_text_buffer_get_text(self.logBuffer, &start, &end, false);
                auto *clipboard = gtk_widget_get_clipboard(self.window, GDK_SELECTION_CLIPBOARD);
                gtk_clipboard_set_text(clipboard, content, -1);
                g_free(content);
                gtk_label_set_text(GTK_LABEL(self.logCopyStatus), ui::tr("Copied to clipboard"));
            }),
        this);
    gtk_widget_set_halign(copyLogButton, GTK_ALIGN_START);
    gtk_widget_set_sensitive(copyLogButton, false);
    latestLogButton = button(ui::tr("Latest"),
        G_CALLBACK(+[](GtkButton *, gpointer p) { static_cast<Window *>(p)->showLog(); }), this);
    gtk_widget_set_sensitive(latestLogButton, false);
    atk_object_set_name(gtk_widget_get_accessible(latestLogButton), ui::tr("Jump to latest log entry"));
    auto *logActions = box(GTK_ORIENTATION_HORIZONTAL, 8);
    logCopyStatus = label("");
    gtk_style_context_add_class(gtk_widget_get_style_context(logCopyStatus), "muted");
    pack(logActions, copyLogButton);
    pack(logActions, latestLogButton);
    pack(logActions, logCopyStatus);
    pack(logPage, logActions);
    auto *logOverlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(logOverlay), scroll(logView));
    logEmpty = label(ui::tr("No messages yet."));
    gtk_widget_set_halign(logEmpty, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(logEmpty, GTK_ALIGN_CENTER);
    gtk_overlay_add_overlay(GTK_OVERLAY(logOverlay), logEmpty);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(logOverlay), logEmpty, true);
    pack(logPage, logOverlay, true);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), logPage, label(ui::tr("Log")));
    auto *output = box(GTK_ORIENTATION_HORIZONTAL);
    pack(output, label(ui::tr("Output folder")));
    controls["outputDirectory"] = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(controls["outputDirectory"]), ui::tr("Same folder as source"));
    gtk_widget_set_name(controls["outputDirectory"], "output-directory");
    atk_object_set_name(gtk_widget_get_accessible(controls["outputDirectory"]), ui::tr("Output folder"));
    gtk_widget_set_tooltip_text(controls["outputDirectory"], ui::tr("Same folder as source"));
    resetOutputFolderButton = gtk_button_new_from_icon_name("edit-clear-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_name(resetOutputFolderButton, "reset-output-folder");
    gtk_widget_set_tooltip_text(resetOutputFolderButton, ui::tr("Use source folders"));
    atk_object_set_name(gtk_widget_get_accessible(resetOutputFolderButton), ui::tr("Use source folders"));
    gtk_widget_set_sensitive(resetOutputFolderButton, false);
    g_signal_connect(controls["outputDirectory"], "changed",
        G_CALLBACK(+[](GtkEntry *entry, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *path = gtk_entry_get_text(entry);
                gtk_widget_set_tooltip_text(GTK_WIDGET(entry), *path ? path : ui::tr("Same folder as source"));
                gtk_widget_set_sensitive(self.resetOutputFolderButton, *path && !self.current && !self.closing);
            }),
        this);
    g_signal_connect(resetOutputFolderButton, "clicked",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.closing)
                    return;
                gtk_widget_grab_focus(self.controls.at("outputDirectory"));
                gtk_menu_item_activate(GTK_MENU_ITEM(self.useSourceFoldersMenuItem));
            }),
        this);
    g_signal_connect(controls["outputDirectory"], "activate",
        G_CALLBACK(+[](GtkEntry *, gpointer p)
            {
                static_cast<Window *>(p)->commitSettingsEdits(true);
            }),
        this);
    g_signal_connect(controls["outputDirectory"], "key-press-event",
        G_CALLBACK(+[](GtkWidget *widget, GdkEventKey *event, gpointer p) -> gboolean
            {
                if (event->keyval != GDK_KEY_Escape ||
                    (event->state & gtk_accelerator_get_default_mod_mask()))
                    return FALSE;
                const auto &committed = static_cast<Window *>(p)->settings.outputDirectory;
                const auto entry = GTK_ENTRY(widget);
                if (committed == gtk_entry_get_text(entry))
                    return FALSE;
                gtk_entry_set_text(entry, committed.c_str());
                gtk_editable_set_position(GTK_EDITABLE(entry), -1);
                return TRUE;
            }), this);
    pack(output, controls["outputDirectory"], true);
    pack(output, resetOutputFolderButton);
    controls["browse"] = button(ui::tr("Browse…"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->chooseOutput();
            }),
        this);
    gtk_widget_set_name(controls["browse"], "browse-output-folder");
    gtk_widget_set_tooltip_text(controls["browse"], ui::tr("Choose output folder (Ctrl+L)"));
    atk_object_set_name(gtk_widget_get_accessible(controls["browse"]), ui::tr("Browse for output folder"));
    pack(output, controls["browse"]);
    gtk_container_set_border_width(GTK_CONTAINER(output), 6);
    pack(queuePanel, output);
    outputFolderHint = label("");
    gtk_label_set_line_wrap(GTK_LABEL(outputFolderHint), true);
    gtk_widget_set_name(outputFolderHint, "output-folder-hint");
    gtk_widget_set_no_show_all(outputFolderHint, true);
    gtk_widget_set_margin_start(outputFolderHint, 6);
    gtk_widget_set_margin_end(outputFolderHint, 6);
    gtk_widget_set_margin_bottom(outputFolderHint, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(outputFolderHint), "error");
    pack(queuePanel, outputFolderHint);
    auto *bottom = box(GTK_ORIENTATION_HORIZONTAL);
    status = label(ui::tr("Ready"));
    gtk_widget_set_name(status, "queue-status");
    atk_object_set_role(gtk_widget_get_accessible(status), ATK_ROLE_STATUSBAR);
    gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_has_tooltip(status, true);
    g_signal_connect(status, "query-tooltip",
        G_CALLBACK(+[](GtkWidget *widget, gint, gint, gboolean, GtkTooltip *tooltip, gpointer) -> gboolean
            {
                auto *label = GTK_LABEL(widget);
                if (!pango_layout_is_ellipsized(gtk_label_get_layout(label)))
                    return false;
                gtk_tooltip_set_text(tooltip, gtk_label_get_text(label));
                return true;
            }), nullptr);
    g_object_bind_property(status, "label", status, "tooltip-text", G_BINDING_SYNC_CREATE);
    pack(bottom, status, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(bottom), "statusbar");
    pack(root, bottom);
    startButton = button(ui::tr("Start queue"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->start();
            }),
        this);
    gtk_widget_set_tooltip_text(startButton, ui::tr("Start queue"));
    gtk_widget_set_name(startButton, "start-queue");
    gtk_widget_set_tooltip_text(startButton, ui::tr("Start queue (Ctrl+Enter)"));
    gtk_style_context_add_class(gtk_widget_get_style_context(startButton), "suggested-action");
    pauseButton = button(ui::tr("Pause"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->togglePause();
            }),
        this);
    gtk_widget_set_name(pauseButton, "pause-queue");
    stopButton = button(ui::tr("Stop"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->stop();
            }),
        this);
    gtk_widget_set_name(stopButton, "stop-queue");
    runButtons = box(GTK_ORIENTATION_HORIZONTAL, 3);
    pack(runButtons, stopButton);
    pack(runButtons, pauseButton);
    pack(runButtons, startButton);
    gtk_widget_set_halign(runButtons, GTK_ALIGN_END);
    queueRunSlot = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_halign(queueRunSlot, GTK_ALIGN_END);
    pack(queueRunSlot, runButtons);
    gtk_box_pack_end(GTK_BOX(queueToolbar), queueRunSlot, FALSE, FALSE, 0);
    for (const auto &[key, widget] : controls)
    {
        g_signal_connect(widget, "focus-out-event",
            G_CALLBACK(+[](GtkWidget *widget, GdkEventFocus *, gpointer p) -> gboolean
                {
                    auto &self = *static_cast<Window *>(p);
                    self.commitSettingsEdits(widget == self.controls.at("outputDirectory"));
                    return FALSE;
                }),
            this);
    }
    auto *sections = box(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(sections), "linked");
    gtk_widget_show(sections);
    pack(workspaceNavigation, sections);
    auto addSection = [&](int index, const char *name, const char *caption, GCallback callback)
    {
        auto *item = gtk_radio_button_new_with_label_from_widget(
            index == 0 ? nullptr : GTK_RADIO_BUTTON(compactButtons[0]), ui::tr(caption));
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(item), FALSE);
        compactButtons[index] = item;
        gtk_widget_set_name(item, name);
        g_signal_connect(item, "toggled", callback, this);
        pack(sections, item);
        gtk_widget_show(item);
    };
    addSection(0, "compact-browsers", "Media and presets", G_CALLBACK(+[](GtkToggleButton *item, gpointer data)
        {
            auto &self = *static_cast<Window *>(data);
            if (self.syncingCompactButtons || !gtk_toggle_button_get_active(item))
                return;
            self.showWorkspaceSection(self.leftSplit);
            gtk_widget_grab_focus(self.browserPath);
        }));
    addSection(1, "compact-queue", "Queue", G_CALLBACK(+[](GtkToggleButton *item, gpointer data)
        {
            auto &self = *static_cast<Window *>(data);
            if (self.syncingCompactButtons || !gtk_toggle_button_get_active(item))
                return;
            self.showWorkspaceSection(self.workspaceSplit);
            gtk_widget_grab_focus(self.entries.empty() ? self.addFilesButton : self.queueView);
        }));
    addSection(2, "compact-export", "Export settings", G_CALLBACK(+[](GtkToggleButton *item, gpointer data)
        {
            auto &self = *static_cast<Window *>(data);
            if (self.syncingCompactButtons || !gtk_toggle_button_get_active(item))
                return;
            self.focusExportSettings();
        }));
    for (auto *widget : {workspaceScroll, queueToolbar, runButtons})
        g_signal_connect_after(widget, "size-allocate",
            G_CALLBACK(+[](GtkWidget *, GtkAllocation *, gpointer data)
                {
                    static_cast<Window *>(data)->scheduleWorkspaceFit();
                }), this);
    setBusy(false);
}

int Window::wideToolbarOverhead() const
{
    const int toolbarWidth = gtk_widget_get_allocated_width(queueToolbar);
    if (compactWorkspace || toolbarWidth <= 1)
        return savedWideToolbarOverhead;
    // The workspace can be wider than its viewport when the panes have
    // reached their minimum sizes. Measure everything outside the toolbar.
    return gtk_widget_get_allocated_width(workspaceSplit) - toolbarWidth +
        gtk_widget_get_margin_start(workspacePages) + gtk_widget_get_margin_end(workspacePages);
}

bool Window::needsCompactWorkspace(int width) const
{
    int files = 0, run = 0;
    gtk_widget_get_preferred_width(fileButtons, &files, nullptr);
    gtk_widget_get_preferred_width(runButtons, &run, nullptr);
    const int toolbarWidth = files + run + gtk_box_get_spacing(GTK_BOX(queueToolbar)) +
        2 * gtk_container_get_border_width(GTK_CONTAINER(queueToolbar));
    return width < std::max(1100, toolbarWidth + wideToolbarOverhead());
}

void Window::scheduleWorkspaceFit()
{
    const int width = gtk_widget_get_allocated_width(workspaceScroll);
    if (width <= 1 || workspaceFitTick || compactWorkspace == needsCompactWorkspace(width))
        return;
    // Reparenting during size allocation can leave the old layout in place.
    workspaceFitTick = gtk_widget_add_tick_callback(workspaceScroll,
        +[](GtkWidget *scroll, GdkFrameClock *, gpointer data) -> gboolean
        {
            auto &self = *static_cast<Window *>(data);
            self.workspaceFitTick = 0;
            self.fitWorkspace(gtk_widget_get_allocated_width(scroll));
            return G_SOURCE_REMOVE;
        }, this, nullptr);
}

void Window::fitWorkspace(int width)
{
    const bool compact = needsCompactWorkspace(width);
    if (width <= 1 || compactWorkspace == compact)
        return;
    if (compact)
        savedWideToolbarOverhead = wideToolbarOverhead();
    compactWorkspace = compact;
    auto *focused = gtk_window_get_focus(GTK_WINDOW(window));
    if (focused)
        g_object_ref(focused);
    // Reuse the actual panels so selection, search text and settings survive a resize.
    g_object_ref(leftSplit);
    g_object_ref(exportPanel);
    g_object_ref(runButtons);
    gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(runButtons)), runButtons);
    if (compact)
    {
        if (gtk_widget_get_visible(leftSplit))
            browserPaneWidth = gtk_paned_get_position(GTK_PANED(workspaceSplit));
        // Store the distance to the divider, including the handle, so repeated
        // compact/wide transitions don't shave its width off the export pane.
        exportPaneWidth = std::max(280, gtk_widget_get_allocated_width(settingsSplit) -
            gtk_paned_get_position(GTK_PANED(settingsSplit)));
        gtk_container_remove(GTK_CONTAINER(workspaceSplit), leftSplit);
        gtk_container_remove(GTK_CONTAINER(settingsSplit), exportPanel);
        gtk_widget_set_no_show_all(leftSplit, FALSE);
        gtk_widget_show(leftSplit);
        gtk_stack_add_named(GTK_STACK(workspacePages), leftSplit, "browsers");
        gtk_stack_add_named(GTK_STACK(workspacePages), exportPanel, "export");
        gtk_widget_hide(queueRunSlot);
        gtk_box_pack_end(GTK_BOX(workspaceNavigation), runButtons, FALSE, FALSE, 0);
        gtk_widget_show(workspaceNavigation);
        auto *section = compactPage ? compactPage : workspaceSplit;
        if (focused)
        {
            if ((focused == workspaceSplit && wideBrowsersVisible) ||
                gtk_widget_is_ancestor(focused, leftSplit))
                section = leftSplit;
            else if (focused == settingsSplit || gtk_widget_is_ancestor(focused, exportPanel))
                section = exportPanel;
            else if (gtk_widget_is_ancestor(focused, workspaceSplit))
                section = workspaceSplit;
        }
        showWorkspaceSection(section);
    }
    else
    {
        pack(queueRunSlot, runButtons);
        gtk_widget_show(queueRunSlot);
        gtk_stack_set_visible_child(GTK_STACK(workspacePages), workspaceSplit);
        gtk_container_remove(GTK_CONTAINER(workspacePages), leftSplit);
        gtk_container_remove(GTK_CONTAINER(workspacePages), exportPanel);
        gtk_widget_set_no_show_all(leftSplit, !wideBrowsersVisible);
        gtk_widget_set_visible(leftSplit, wideBrowsersVisible);
        syncingBrowsersMenu = true;
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(showBrowsersMenu), wideBrowsersVisible);
        syncingBrowsersMenu = false;
        gtk_paned_pack1(GTK_PANED(workspaceSplit), leftSplit, false, false);
        gtk_paned_pack2(GTK_PANED(settingsSplit), exportPanel, false, false);
        gtk_paned_set_position(GTK_PANED(workspaceSplit), browserPaneWidth);
        settingsPanePositioned = false;
        gtk_widget_hide(workspaceNavigation);
    }
    g_object_unref(leftSplit);
    g_object_unref(exportPanel);
    g_object_unref(runButtons);
    if (focused)
    {
        if (gtk_widget_get_mapped(focused))
            gtk_widget_grab_focus(focused);
        else if (!compact && compactPage == exportPanel)
            focusExportSettings();
        else if (!compact && compactPage == leftSplit && wideBrowsersVisible)
            gtk_widget_grab_focus(browserPath);
        else
            gtk_widget_grab_focus(entries.empty() ? addFilesButton : queueView);
        g_object_unref(focused);
    }
}

void Window::showWorkspaceSection(GtkWidget *section)
{
    if (!compactWorkspace)
        return;
    compactPage = section;
    gtk_stack_set_visible_child(GTK_STACK(workspacePages), section);
    auto *selected = section == leftSplit ? compactButtons[0] :
        section == exportPanel ? compactButtons[2] : compactButtons[1];
    syncingCompactButtons = true;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(selected), TRUE);
    syncingCompactButtons = false;
    for (auto *item : compactButtons)
    {
        auto *style = gtk_widget_get_style_context(item);
        if (item == selected)
            gtk_style_context_add_class(style, "suggested-action");
        else
            gtk_style_context_remove_class(style, "suggested-action");
    }
    syncingBrowsersMenu = true;
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(showBrowsersMenu), section == leftSplit);
    syncingBrowsersMenu = false;
}

void Window::commitSettingsEdits(bool recheckOutput)
{
    if (writingSettings || current || closing)
        return;
    const auto previous = settings.values();
    readSettings();
    if (recheckOutput && settings.outputDirectory == previous.at("outputDirectory"))
        updateOutputFolderHint();
    const auto updated = settings.values();
    if (previous == updated)
        return;
    if (presetSettingsChanged(previous, updated, workspace.selectedPreset))
    {
        workspace.selectedPreset.clear();
        gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)));
    }
    refreshQueue();
}

void Window::buildSettings(GtkWidget *tabs)
{
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(tabs), true);
    int row = 0;
    GtkWidget *grid = nullptr;
    auto page = [&](const char *title)
    {
        grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
        gtk_notebook_append_page(GTK_NOTEBOOK(tabs), scroll(grid), label(title));
        row = 0;
    };
    auto field = [&](const char *key, const char *title, GtkWidget *widget)
    {
        title = ui::tr(title);
        controls[key] = widget;
        gtk_widget_set_name(widget, key);
        gtk_widget_set_hexpand(widget, true);
        if (GTK_IS_CHECK_BUTTON(widget))
        {
            gtk_button_set_label(GTK_BUTTON(widget), title);
            auto *caption = gtk_bin_get_child(GTK_BIN(widget));
            gtk_widget_set_valign(caption, GTK_ALIGN_CENTER);
            gtk_label_set_line_wrap(GTK_LABEL(caption), true);
            gtk_label_set_max_width_chars(GTK_LABEL(caption), 28);
        }
        else
        {
            auto *caption = label(title);
            gtk_label_set_line_wrap(GTK_LABEL(caption), true);
            gtk_label_set_max_width_chars(GTK_LABEL(caption), 28);
            gtk_label_set_mnemonic_widget(GTK_LABEL(caption), widget);
            g_object_set_data(G_OBJECT(widget), "field-caption", caption);
            gtk_grid_attach(GTK_GRID(grid), caption, 0, row++, 1, 1);
        }
        if (GTK_IS_COMBO_BOX(widget))
        {
            GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(widget));
            for (auto *cell = cells; cell; cell = cell->next)
                if (GTK_IS_CELL_RENDERER_TEXT(cell->data))
                    g_object_set(cell->data, "ellipsize", PANGO_ELLIPSIZE_END, "max-width-chars",
                        28, nullptr);
            g_list_free(cells);
        }
        gtk_widget_set_margin_bottom(widget, 6);
        gtk_grid_attach(GTK_GRID(grid), widget, 0, row++, 1, 1);
        return widget;
    };
    auto combo = [&](const char *key, const char *title,
                     const SettingChoices &values)
    {
        auto *widget = gtk_combo_box_text_new();
        for (const auto &[value, label] : values)
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(widget), value.c_str(), ui::tr(label.c_str()));
        gtk_combo_box_set_active(GTK_COMBO_BOX(widget), 0);
        return field(key, title, widget);
    };
    auto spin = [&](const char *key, const char *title, double max, double step)
    {
        return field(key, title, gtk_spin_button_new_with_range(0, max, step));
    };
    auto entry = [&](const char *key, const char *title, const char *hint)
    {
        auto *widget = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(widget), hint ? ui::tr(hint) : nullptr);
        return field(key, title, widget);
    };
    auto check = [&](const char *key, const char *title)
    {
        return field(key, title, gtk_check_button_new());
    };
    page("Video");
    auto *codec = gtk_combo_box_text_new();
    for (size_t i = 0; i < codecs().size(); ++i)
    {
        const auto &preset = codecs()[i];
        if (!preset.audioContainer.empty())
            continue;
        std::string name = preset.name;
        if (!codecUnavailableReason(int(i)).empty())
            name += std::string(" (") + ui::tr("unavailable") + ")";
        gtk_combo_box_text_append(
            GTK_COMBO_BOX_TEXT(codec), std::to_string(i).c_str(), name.c_str());
    }
    field("codec", "Video codec", codec);
    GList *codecCells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(codec));
    for (auto *cell = codecCells; cell; cell = cell->next)
        gtk_cell_layout_set_cell_data_func(GTK_CELL_LAYOUT(codec), GTK_CELL_RENDERER(cell->data),
            +[](GtkCellLayout *, GtkCellRenderer *renderer, GtkTreeModel *model, GtkTreeIter *iter, gpointer)
            {
                gchar *id = nullptr;
                gtk_tree_model_get(model, iter, 1, &id, -1);
                const bool available = id && codecUnavailableReason(std::stoi(id)).empty();
                g_object_set(renderer, "sensitive", available, nullptr);
                g_free(id);
            }, nullptr, nullptr);
    g_list_free(codecCells);
    combo("container", "Container",
        {{"mkv", "Matroska (.mkv)"}, {"mp4", "MP4"}, {"mov", "QuickTime (.mov)"}, {"webm", "WebM"},
            {"mxf", "MXF"}, {"avi", "AVI"}, {"ts", "MPEG-TS"}, {"flac", "FLAC audio"},
            {"wav", "WAV audio"}, {"m4a", "M4A audio"}, {"srt", "SRT subtitles"},
            {"vtt", "WebVTT subtitles"}});
    combo("speed", "Encoder preset", {});
    combo("profile", "Profile", {});
    combo("level", "Level", {});
    combo("pixelFormat", "Pixel format", {});
    page("Rate control");
    combo("rateMode", "Rate control mode", {});
    check("twoPass", "Two passes (Average bitrate with software H.264, H.265 or VP9)");
    check("nvencMultipass", "NVENC full-resolution multipass");
    combo("quality", "Quality / quantizer", {});
    combo("bitrate", "Target video bitrate (Mbit/s)", {});
    combo("minRate", "Minimum bitrate (Mbit/s)", {});
    combo("maxRate", "Maximum bitrate (Mbit/s)", {});
    combo("bufferSize", "Rate-control buffer (Mbit)", {});
    page("Size & filters");
    auto *resolution = combo("resolution", "Apply resolution preset",
        {{"", "Choose dimensions…"}, {"3840x2160", "UHD 3840 × 2160"},
            {"2560x1440", "QHD 2560 × 1440"}, {"1920x1080", "Full HD 1920 × 1080"},
            {"1280x720", "HD 1280 × 720"}, {"720x576", "PAL 720 × 576"},
            {"720x480", "NTSC 720 × 480"}, {"1080x1920", "Portrait 1080 × 1920"},
            {"1080x1080", "Square 1080 × 1080"}, {"0x0", "Reset dimensions (Auto)"}});
    g_signal_connect(resolution, "changed",
        G_CALLBACK(+[](GtkComboBox *widget, gpointer p)
            {
                const auto value = getText(GTK_WIDGET(widget));
                const auto separator = value.find('x');
                if (separator == std::string::npos)
                    return;
                auto &self = *static_cast<Window *>(p);
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(self.controls.at("width")),
                    g_ascii_strtod(value.c_str(), nullptr));
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(self.controls.at("height")),
                    g_ascii_strtod(value.c_str() + separator + 1, nullptr));
                gtk_combo_box_set_active_id(widget, "");
                const auto previous = self.settings.values();
                self.readSettings();
                if (previous != self.settings.values())
                {
                    self.workspace.selectedPreset.clear();
                    gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(self.presetView)));
                    self.refreshQueue();
                }
            }),
        this);
    spin("width", "Width (px)", 16384, 2);
    spin("height", "Height (px)", 16384, 2);
    resizeHint = label("");
    gtk_widget_set_no_show_all(resizeHint, true);
    gtk_label_set_line_wrap(GTK_LABEL(resizeHint), true);
    gtk_label_set_max_width_chars(GTK_LABEL(resizeHint), 28);
    gtk_style_context_add_class(gtk_widget_get_style_context(resizeHint), "muted");
    gtk_grid_attach(GTK_GRID(grid), resizeHint, 0, row++, 1, 1);
    check("squarePixels", "Square pixels (SAR 1:1)");
    spin("fps", "Frame rate (0 = source)", 240, 0.001);
    combo("frameRateMode", "Frame-rate conversion (requires output FPS)",
        {{"simple", "Simple (drop / duplicate)"}, {"interpolate", "Interpolated"},
            {"mci", "Motion compensated (MCI)"}, {"blend", "Blend"}});
    entry("videoFilter", "Video filters", "e.g. yadif,eq=contrast=1.1");
    page("Crop & trim");
    spin("cropLeft", "Crop left (pixels)", 16384, 2);
    spin("cropRight", "Crop right (pixels)", 16384, 2);
    spin("cropTop", "Crop top (pixels)", 16384, 2);
    spin("cropBottom", "Crop bottom (pixels)", 16384, 2);
    cropErrorHint = label("");
    gtk_label_set_line_wrap(GTK_LABEL(cropErrorHint), true);
    gtk_label_set_max_width_chars(GTK_LABEL(cropErrorHint), 28);
    gtk_widget_set_no_show_all(cropErrorHint, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(cropErrorHint), "error");
    gtk_grid_attach(GTK_GRID(grid), cropErrorHint, 0, row++, 1, 1);
    resetCrop = button(ui::tr("Reset crop"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current)
                    return;
                for (const auto *key : {"cropLeft", "cropRight", "cropTop", "cropBottom"})
                    gtk_spin_button_set_value(GTK_SPIN_BUTTON(self.controls.at(key)), 0);
                gtk_widget_grab_focus(self.controls.at("cropLeft"));
                self.commitSettingsEdits(false);
            }), this);
    gtk_widget_set_halign(resetCrop, GTK_ALIGN_START);
    gtk_widget_set_no_show_all(resetCrop, true);
    gtk_grid_attach(GTK_GRID(grid), resetCrop, 0, row++, 1, 1);
    auto *cropHelp = label(ui::tr("Crop removes edges before resizing. All zeroes keep the full frame. "
                                 "Use Source Range to select a separate time range for each file."));
    gtk_label_set_line_wrap(GTK_LABEL(cropHelp), true);
    gtk_label_set_max_width_chars(GTK_LABEL(cropHelp), 28);
    gtk_grid_attach(GTK_GRID(grid), cropHelp, 0, row++, 1, 1);
    field("start", "Queue default start", timeSpin());
    field("duration", "Queue default duration (0 = to end)", timeSpin());
    check("cutToShortest", "Limit duration to the shortest selected audio/video source");
    page("Audio & subtitles");
    combo("audio", "Audio codec", audioCodecChoices());
    gtk_widget_set_tooltip_text(controls.at("audio"),
        ui::tr("No audio excludes audio from export and keeps your track selections."));
    audioCopyHint = label(ui::tr("Audio filters, resampling and channel changes require an audio encoder."));
    gtk_label_set_line_wrap(GTK_LABEL(audioCopyHint), true);
    gtk_label_set_max_width_chars(GTK_LABEL(audioCopyHint), 28);
    gtk_widget_set_no_show_all(audioCopyHint, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(audioCopyHint), "error");
    gtk_grid_attach(GTK_GRID(grid), audioCopyHint, 0, row++, 1, 1);
    audioExportHint = label("");
    gtk_label_set_line_wrap(GTK_LABEL(audioExportHint), true);
    gtk_label_set_line_wrap_mode(GTK_LABEL(audioExportHint), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(audioExportHint), 28);
    gtk_widget_set_no_show_all(audioExportHint, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(audioExportHint), "error");
    gtk_grid_attach(GTK_GRID(grid), audioExportHint, 0, row++, 1, 1);
    const auto containerLink = [&]
    {
        auto *link = button(ui::tr("Choose container"),
            G_CALLBACK(+[](GtkButton *, gpointer p)
                {
                    auto &self = *static_cast<Window *>(p);
                    if (self.current)
                        return;
                    auto *field = self.controls.at("container");
                    auto *page = gtk_widget_get_ancestor(field, GTK_TYPE_SCROLLED_WINDOW);
                    const int index = gtk_notebook_page_num(GTK_NOTEBOOK(self.settingsBox), page);
                    if (index < 0)
                        return;
                    auto *categories = GTK_FLOW_BOX(self.settingsCategory);
                    gtk_flow_box_select_child(categories, gtk_flow_box_get_child_at_index(categories, index));
                    gtk_widget_grab_focus(field);
                }), this);
        gtk_widget_set_halign(link, GTK_ALIGN_START);
        gtk_widget_set_no_show_all(link, true);
        gtk_grid_attach(GTK_GRID(grid), link, 0, row++, 1, 1);
        return link;
    };
    audioContainerLink = containerLink();
    resetAudioProcessing = button(ui::tr("Reset audio processing"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                setText(self.controls.at("audioFilter"), "");
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(self.controls.at("sampleRate")), 0);
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(self.controls.at("channels")), 0);
                gtk_widget_grab_focus(self.controls.at("audio"));
                self.readSettings();
                self.workspace.selectedPreset.clear();
                gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(self.presetView)));
                self.refreshQueue();
            }),
        this);
    gtk_widget_set_no_show_all(resetAudioProcessing, true);
    gtk_widget_set_halign(resetAudioProcessing, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), resetAudioProcessing, 0, row++, 1, 1);
    spin("audioBitrate", "Audio bitrate (kbit/s)", 6144, 1);
    spin("sampleRate", "Sample rate (Hz, 0: source)", 384000, 1000);
    gtk_widget_set_tooltip_text(controls.at("sampleRate"),
        ui::tr("Enter a sample rate supported by the selected audio encoder. Use 0 to keep the source rate."));
    g_signal_connect(controls.at("audio"), "changed",
        G_CALLBACK(+[](GtkComboBox *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                auto *bitrate = GTK_SPIN_BUTTON(self.controls.at("audioBitrate"));
                if (getText(self.controls.at("audio")) == "dca" &&
                    gtk_spin_button_get_value(bitrate) < 384)
                    gtk_spin_button_set_value(bitrate, 768);
            }),
        this);
    spin("channels", "Channels (0: source)", 32, 1);
    gtk_widget_set_tooltip_text(controls.at("channels"),
        ui::tr("Enter a channel count supported by the selected audio encoder. Use 0 to keep the source channel count."));
    entry("audioFilter", "Audio filters", "e.g. loudnorm");
    combo("subtitle", "Subtitles", subtitleCodecChoices());
    gtk_widget_set_tooltip_text(controls.at("subtitle"),
        ui::tr("No subtitles excludes subtitles from export and keeps your track selections."));
    subtitleExportHint = label("");
    gtk_label_set_line_wrap(GTK_LABEL(subtitleExportHint), true);
    gtk_label_set_line_wrap_mode(GTK_LABEL(subtitleExportHint), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(subtitleExportHint), 28);
    gtk_widget_set_no_show_all(subtitleExportHint, true);
    gtk_style_context_add_class(gtk_widget_get_style_context(subtitleExportHint), "error");
    gtk_grid_attach(GTK_GRID(grid), subtitleExportHint, 0, row++, 1, 1);
    subtitleContainerLink = containerLink();
    auto *tracksHelp =
        label(std::string(ui::tr("Select tracks and edit their language and title in Source.")) + " " +
            ui::tr("For audio or subtitle extraction, leave only the desired tracks selected."));
    gtk_label_set_line_wrap(GTK_LABEL(tracksHelp), true);
    gtk_label_set_max_width_chars(GTK_LABEL(tracksHelp), 28);
    gtk_grid_attach(GTK_GRID(grid), tracksHelp, 0, row++, 1, 1);
    page("Metadata");
    entry("title", "Output title", "Keep source title");
    check("copyMetadata", "Copy source metadata");
    check("copyChapters", "Copy chapters");
    entry("author", "Author / artist", "Keep source metadata");
    entry("performer", "Performer", "Keep source metadata");
    entry("year", "Year / date", "Keep source metadata");
    entry("description", "Description", "Keep source metadata");
    page("Color");
    combo("colorPrimaries", "Color primaries",
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020", "BT.2020"}, {"bt470m", "BT.470M"},
            {"bt470bg", "BT.470BG"}, {"smpte170m", "SMPTE 170M"}, {"smpte240m", "SMPTE 240M"},
            {"smpte428", "SMPTE 428"}, {"smpte431", "DCI-P3"}, {"smpte432", "Display P3"},
            {"film", "Film"}});
    check("convertPrimaries", "Convert primaries (otherwise only set tag)");
    combo("colorTransfer", "Transfer characteristic",
        {{"", "Source"}, {"bt709", "BT.709"}, {"smpte2084", "PQ / SMPTE 2084"},
            {"arib-std-b67", "HLG / ARIB STD-B67"}, {"bt2020-10", "BT.2020 10-bit"},
            {"bt2020-12", "BT.2020 12-bit"}, {"bt470m", "Gamma 2.2"}, {"bt470bg", "Gamma 2.8"},
            {"smpte170m", "SMPTE 170M"}, {"smpte240m", "SMPTE 240M"}, {"smpte428", "SMPTE 428"},
            {"linear", "Linear"}, {"iec61966-2-1", "sRGB"}, {"iec61966-2-4", "IEC 61966-2-4"},
            {"bt1361e", "BT.1361"}, {"log100", "Log 100"}, {"log316", "Log 316"}});
    check("convertTransfer", "Convert transfer (otherwise only set tag)");
    combo("colorSpace", "Color matrix",
        {{"", "Source"}, {"bt709", "BT.709"}, {"bt2020nc", "BT.2020 non-constant"},
            {"bt2020c", "BT.2020 constant"}, {"bt470bg", "BT.470BG"}, {"smpte170m", "SMPTE 170M"},
            {"smpte240m", "SMPTE 240M"}, {"smpte2085", "SMPTE 2085"},
            {"chroma-derived-nc", "Chroma-derived non-constant"},
            {"chroma-derived-c", "Chroma-derived constant"}, {"fcc", "FCC"}, {"gbr", "GBR"},
            {"ictcp", "ICtCp"}, {"ycgco", "YCgCo"}});
    check("convertSpace", "Convert matrix (otherwise only set tag)");
    combo("colorRange", "Color range tag", {{"", "Source"}, {"pc", "Full"}, {"tv", "Limited"}});
    page("HDR mastering");
    auto *hdrHelp =
        label(ui::tr("Mastering metadata is written to supported containers and encoders. "
                     "Leave display and light levels unset to preserve source metadata."));
    gtk_label_set_line_wrap(GTK_LABEL(hdrHelp), true);
    gtk_label_set_max_width_chars(GTK_LABEL(hdrHelp), 28);
    gtk_grid_attach(GTK_GRID(grid), hdrHelp, 0, row++, 1, 1);
    combo("masteringPreset", "Mastering display",
        {{"", "Source / custom coordinates below"}, {"display-p3", "Display P3 (D65)"},
            {"dci-p3", "DCI-P3"}, {"bt2020", "BT.2020"}, {"bt709", "BT.709"}});
    spin("minLuminance", "Minimum luminance (cd/m²)", 10000, 0.0001);
    spin("maxLuminance", "Maximum luminance (cd/m²)", 10000, 1);
    spin("maxContentLight", "MaxCLL (cd/m², 0 = source / custom)", 65535, 1);
    spin("maxFrameLight", "MaxFALL (cd/m², 0 = source / custom)", 65535, 1);
    entry("masteringDisplay", "Custom mastering coordinates",
        "G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50)");
    entry("maxCll", "Custom MaxCLL, MaxFALL", "1000,400");
    auto *advanced = box(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(advanced), 12);
    gtk_notebook_append_page(GTK_NOTEBOOK(tabs), advanced, label(ui::tr("Advanced")));
    auto *optionsHelp = label(ui::tr("Encoder options (one name=value per line)"));
    gtk_label_set_line_wrap(GTK_LABEL(optionsHelp), true);
    gtk_label_set_max_width_chars(GTK_LABEL(optionsHelp), 28);
    pack(advanced, optionsHelp);
    auto *options = gtk_text_view_new();
    gtk_widget_set_name(options, "videoOptions");
    atk_object_set_name(gtk_widget_get_accessible(options), ui::tr("Encoder options"));
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(options), true);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(options), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(options), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(options), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(options), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(options), 6);
    controls["videoOptions"] = options;
    auto *optionsScroll = scroll(options);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(optionsScroll), GTK_SHADOW_IN);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(optionsScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    pack(advanced, optionsScroll, true);
    for (const auto *key : {"codec", "pixelFormat", "profile", "rateMode", "speed", "level",
             "quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        g_signal_connect(controls.at(key), "changed",
            G_CALLBACK(+[](GtkComboBox *, gpointer p)
                {
                    auto &self = *static_cast<Window *>(p);
                    if (self.writingSettings || self.current)
                        return;
                    const auto previous = self.settings.values();
                    self.readSettings();
                    if (previous != self.settings.values())
                    {
                        self.workspace.selectedPreset.clear();
                        gtk_tree_selection_unselect_all(
                            gtk_tree_view_get_selection(GTK_TREE_VIEW(self.presetView)));
                        self.refreshQueue();
                    }
                }),
            this);
}

void Window::refreshEncodingChoices()
{
    const bool wasWriting = writingSettings;
    writingSettings = true;
    constrainEncodingSettings(settings);
    const auto choices = encodingChoices(settings);
    const auto values = settings.values();
    for (const auto &[key, options] : choices.options)
    {
        auto *widget = controls.at(key);
        auto *model = gtk_combo_box_get_model(GTK_COMBO_BOX(widget));
        SettingChoices existing;
        GtkTreeIter iter;
        if (gtk_tree_model_get_iter_first(model, &iter))
            do
            {
                gchar *title = nullptr, *value = nullptr;
                gtk_tree_model_get(model, &iter, 0, &title, 1, &value, -1);
                existing.emplace_back(value ? value : "", title ? title : "");
                g_free(title);
                g_free(value);
            } while (gtk_tree_model_iter_next(model, &iter));
        // Focus can leave the field while its popup is open. Keep the model
        // intact unless codec capabilities have actually changed.
        if (!std::equal(existing.begin(), existing.end(), options.begin(), options.end(),
                [](const auto &shown, const auto &option)
                {
                    return shown.first == option.first && shown.second == ui::tr(option.second.c_str());
                }))
        {
            gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(widget));
            for (const auto &[value, title] : options)
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(widget), value.c_str(), ui::tr(title.c_str()));
        }
        if (getText(widget) != values.at(key))
            setText(widget, values.at(key));
        gtk_widget_set_sensitive(widget, options.size() > 1);
    }
    for (const auto &[key, enabled] : std::vector<std::pair<std::string, bool>>{
             {"quality", choices.quality}, {"bitrate", choices.bitrate},
             {"minRate", choices.minimumRate}, {"maxRate", choices.maximumRate},
             {"bufferSize", choices.buffer}, {"twoPass", choices.twoPass},
             {"nvencMultipass", choices.nvencMultipass}})
        gtk_widget_set_sensitive(controls.at(key), enabled);
    for (const auto &[key, applicable] : std::vector<std::pair<const char *, bool>>{
             {"quality", choices.quality}, {"bitrate", choices.bitrate},
             {"minRate", choices.minimumRate}, {"maxRate", choices.maximumRate},
             {"bufferSize", choices.buffer}})
    {
        auto *widget = controls.at(key);
        auto *caption = GTK_WIDGET(g_object_get_data(G_OBJECT(widget), "field-caption"));
        for (auto *item : {widget, caption})
        {
            gtk_widget_set_no_show_all(item, !applicable);
            gtk_widget_set_visible(item, applicable);
        }
    }
    const bool audioIncluded = settings.audio != "none";
    for (const auto *key : {"codec", "profile", "level", "pixelFormat", "speed", "subtitle"})
    {
        auto *widget = controls.at(key);
        auto *caption = GTK_WIDGET(g_object_get_data(G_OBJECT(widget), "field-caption"));
        for (auto *item : {widget, caption})
        {
            gtk_widget_set_no_show_all(item, settings.audioOnly());
            gtk_widget_set_visible(item, !settings.audioOnly());
        }
    }
    for (const auto &[key, title] : std::array<std::pair<const char *, const char *>, 2>{{
             {"quality", choices.qualityLabel}, {"bitrate", choices.bitrateLabel}}})
    {
        auto *field = controls.at(key);
        auto *caption = GTK_LABEL(g_object_get_data(G_OBJECT(field), "field-caption"));
        gtk_label_set_text(caption, ui::tr(title));
        atk_object_set_name(gtk_widget_get_accessible(field), ui::tr(title));
    }
    gtk_widget_set_visible(audioCopyHint, settings.audioCopyConflictsWithProcessing());
    gtk_widget_set_visible(resetAudioProcessing, settings.audioCopyConflictsWithProcessing());
    for (const auto &[key, applicable] : std::array<std::pair<const char *, bool>, 4>{{
             {"audioBitrate", settings.usesAudioBitrate()}, {"sampleRate", audioIncluded},
             {"channels", audioIncluded}, {"audioFilter", audioIncluded}}})
    {
        auto *widget = controls.at(key);
        auto *caption = GTK_WIDGET(g_object_get_data(G_OBJECT(widget), "field-caption"));
        gtk_widget_set_sensitive(widget, applicable);
        for (auto *item : {widget, caption})
        {
            gtk_widget_set_no_show_all(item, !applicable);
            gtk_widget_set_visible(item, applicable);
        }
    }
    gtk_label_set_text(GTK_LABEL(resizeHint), resizeSettingsSummary(settings).c_str());
    gtk_widget_set_visible(resizeHint, choices.encoding);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(controls.at("twoPass")), settings.twoPass);
    gtk_toggle_button_set_active(
        GTK_TOGGLE_BUTTON(controls.at("nvencMultipass")), settings.nvencMultipass);
    for (const auto *key : {"width", "height", "fps", "frameRateMode", "squarePixels", "resolution",
             "cropLeft", "cropRight", "cropTop", "cropBottom", "videoFilter", "videoOptions",
             "colorPrimaries", "colorTransfer", "colorSpace", "colorRange",
             "convertPrimaries", "convertTransfer", "convertSpace"})
    {
        auto *widget = controls.at(key);
        const bool applicable = std::string_view(key) != "frameRateMode" || settings.fps > 0;
        gtk_widget_set_sensitive(widget, choices.encoding && applicable);
        if (!choices.encoding && values.count(key))
        {
            if (GTK_IS_SPIN_BUTTON(widget))
                gtk_spin_button_set_value(
                    GTK_SPIN_BUTTON(widget), g_ascii_strtod(values.at(key).c_str(), nullptr));
            else if (GTK_IS_TOGGLE_BUTTON(widget))
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), false);
            else
                setText(widget, values.at(key));
        }
    }
    writingSettings = wasWriting;
}

void Window::readSettings()
{
    const auto previousOutput = settings.outputDirectory;
#define STRING(key) settings.key = getText(controls.at(#key))
#define NUMBER(key) settings.key = gtk_spin_button_get_value(GTK_SPIN_BUTTON(controls.at(#key)))
#define BOOL(key) settings.key = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(controls.at(#key)))
    auto numericChoice = [&](const char *key)
    {
        return g_ascii_strtod(getText(controls.at(key)).c_str(), nullptr);
    };
    auto *codecCombo = GTK_COMBO_BOX(controls.at("codec"));
    // The model omits audio-only presets, so its row numbers are not codec IDs.
    const auto *codecId = gtk_combo_box_get_active_id(codecCombo);
    const int requestedCodec = codecId ? std::stoi(codecId) : settings.codec;
    if (requestedCodec != settings.codec)
        if (const auto reason = codecUnavailableReason(requestedCodec); !reason.empty())
        {
            writingSettings = true;
            gtk_combo_box_set_active_id(codecCombo, std::to_string(settings.codec).c_str());
            writingSettings = false;
            error(reason + ". Select a supported codec variant.");
            return;
        }
    settings.codec = requestedCodec;
    STRING(container);
    STRING(audio);
    STRING(subtitle);
    STRING(rateMode);
    STRING(speed);
    STRING(videoOptions);
    STRING(videoFilter);
    STRING(audioFilter);
    STRING(outputDirectory);
    STRING(title);
    STRING(colorPrimaries);
    STRING(colorTransfer);
    STRING(colorSpace);
    STRING(masteringDisplay);
    STRING(maxCll);
    settings.quality = numericChoice("quality");
    settings.bitrate = numericChoice("bitrate");
    NUMBER(start);
    NUMBER(duration);
    NUMBER(fps);
    NUMBER(width);
    NUMBER(height);
    NUMBER(audioBitrate);
    NUMBER(sampleRate);
    NUMBER(channels);
    BOOL(twoPass);
    BOOL(copyMetadata);
    BOOL(copyChapters);
    STRING(frameRateMode);
    STRING(level);
    STRING(profile);
    STRING(pixelFormat);
    STRING(colorRange);
    STRING(author);
    STRING(performer);
    STRING(year);
    STRING(description);
    settings.minRate = numericChoice("minRate");
    settings.maxRate = numericChoice("maxRate");
    settings.bufferSize = numericChoice("bufferSize");
    NUMBER(cropLeft);
    NUMBER(cropRight);
    NUMBER(cropTop);
    NUMBER(cropBottom);
    BOOL(squarePixels);
    BOOL(convertPrimaries);
    BOOL(convertTransfer);
    BOOL(convertSpace);
    BOOL(nvencMultipass);
    BOOL(cutToShortest);
    STRING(masteringPreset);
    NUMBER(minLuminance);
    NUMBER(maxLuminance);
    NUMBER(maxContentLight);
    NUMBER(maxFrameLight);
#undef STRING
#undef NUMBER
#undef BOOL
    if (settings.outputDirectory != previousOutput)
        updateOutputFolderHint();
    refreshEncodingChoices();
}

void Window::writeSettings()
{
    writingSettings = true;
    refreshEncodingChoices();
    const auto values = settings.values();
    auto numericChoice = [&](const char *key)
    {
        setText(controls.at(key), values.at(key));
    };
#define STRING(key) setText(controls.at(#key), settings.key)
#define NUMBER(key) gtk_spin_button_set_value(GTK_SPIN_BUTTON(controls.at(#key)), settings.key)
#define BOOL(key) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(controls.at(#key)), settings.key)
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(controls.at("codec")), std::to_string(settings.codec).c_str());
    STRING(container);
    STRING(audio);
    STRING(subtitle);
    STRING(rateMode);
    STRING(speed);
    STRING(videoOptions);
    STRING(videoFilter);
    STRING(audioFilter);
    STRING(outputDirectory);
    STRING(title);
    STRING(colorPrimaries);
    STRING(colorTransfer);
    STRING(colorSpace);
    STRING(masteringDisplay);
    STRING(maxCll);
    numericChoice("quality");
    numericChoice("bitrate");
    NUMBER(start);
    NUMBER(duration);
    NUMBER(fps);
    NUMBER(width);
    NUMBER(height);
    NUMBER(audioBitrate);
    NUMBER(sampleRate);
    NUMBER(channels);
    BOOL(twoPass);
    BOOL(copyMetadata);
    BOOL(copyChapters);
    STRING(frameRateMode);
    STRING(level);
    STRING(profile);
    STRING(pixelFormat);
    STRING(colorRange);
    STRING(author);
    STRING(performer);
    STRING(year);
    STRING(description);
    numericChoice("minRate");
    numericChoice("maxRate");
    numericChoice("bufferSize");
    NUMBER(cropLeft);
    NUMBER(cropRight);
    NUMBER(cropTop);
    NUMBER(cropBottom);
    BOOL(squarePixels);
    BOOL(convertPrimaries);
    BOOL(convertTransfer);
    BOOL(convertSpace);
    BOOL(nvencMultipass);
    BOOL(cutToShortest);
    STRING(masteringPreset);
    NUMBER(minLuminance);
    NUMBER(maxLuminance);
    NUMBER(maxContentLight);
    NUMBER(maxFrameLight);
#undef STRING
#undef NUMBER
#undef BOOL
    writingSettings = false;
    updateOutputFolderHint();
    updatePresetSummary();
}

void Window::savePreset()
{
    if (current)
        return;
    auto *dialog = gtk_dialog_new_with_buttons(ui::tr("Save preset"), GTK_WINDOW(window), GTK_DIALOG_MODAL,
        ui::tr("Cancel"), GTK_RESPONSE_CANCEL, ui::tr("Save"), GTK_RESPONSE_ACCEPT, nullptr);
    auto *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), ui::tr("Preset name"));
    atk_object_set_name(gtk_widget_get_accessible(entry), ui::tr("Preset name"));
    gtk_widget_set_name(entry, "preset-name");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), true);
    auto *saveDialog = GTK_DIALOG(dialog);
    gtk_dialog_set_default_response(saveDialog, GTK_RESPONSE_ACCEPT);
    gtk_dialog_set_response_sensitive(saveDialog, GTK_RESPONSE_ACCEPT, false);
    g_signal_connect(entry, "changed",
        G_CALLBACK(+[](GtkEditable *editable, gpointer p)
            {
                const std::string value = gtk_entry_get_text(GTK_ENTRY(editable));
                gtk_dialog_set_response_sensitive(GTK_DIALOG(p), GTK_RESPONSE_ACCEPT,
                    !trimPresetSearch(value).empty());
            }),
        dialog);
    gtk_container_set_border_width(
        GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), 12);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry);
    gtk_widget_show_all(dialog);
    const auto response = gtk_dialog_run(saveDialog);
    const std::string name = getText(entry);
    gtk_widget_destroy(dialog);
    if (response == GTK_RESPONSE_ACCEPT)
    {
        if (trimPresetSearch(name).empty() || name.find_first_of("\r\n") != std::string::npos)
            error("Enter a preset name without newlines.");
        else
            try
            {
                const auto names = savedPresets();
                if (std::find(names.begin(), names.end(), name) != names.end())
                {
                    auto *replace = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
                        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", ui::tr("Replace this preset?"));
                    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(replace), "%s", name.c_str());
                    gtk_dialog_add_buttons(GTK_DIALOG(replace), ui::tr("Cancel"), GTK_RESPONSE_CANCEL,
                        ui::tr("Replace"), GTK_RESPONSE_ACCEPT, nullptr);
                    gtk_dialog_set_default_response(GTK_DIALOG(replace), GTK_RESPONSE_CANCEL);
                    const auto replaceResponse = gtk_dialog_run(GTK_DIALOG(replace));
                    gtk_widget_destroy(replace);
                    if (replaceResponse != GTK_RESPONSE_ACCEPT)
                        return;
                }
                readSettings();
                settings.save(presetsPath(), name);
                workspace.selectedPreset = "user:" + name;
                presetExpansion["User Presets"] = true;
                gtk_entry_set_text(GTK_ENTRY(presetSearch), "");
                refreshPresetBrowser();
                refreshQueue();
            }
            catch (const std::exception &e)
            {
                error(e.what());
            }
    }
}

void Window::chooseFiles(bool external, bool fromBrowser)
{
    if (current || closing)
        return;
    auto *entry = selected();
    if (external && (!entry || !entry->ready || entry->loading))
        return;
    const unsigned target = entry ? entry->id : 0;
    auto *dialog = gtk_file_chooser_native_new(
        ui::tr(external ? "Add external audio or subtitles" : "Add media files"), GTK_WINDOW(window),
        GTK_FILE_CHOOSER_ACTION_OPEN, ui::tr("Add"), ui::tr("Cancel"));
    auto *chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_select_multiple(chooser, true);
    const auto folder = external ? fs::u8path(entry->path).parent_path().u8string()
                                 : workspace.mediaDirectory;
    if (!folder.empty())
        gtk_file_chooser_set_current_folder(chooser, folder.c_str());
    auto *media = gtk_file_filter_new();
    gtk_file_filter_set_name(media, ui::tr("Media and subtitle files"));
    gtk_file_filter_add_mime_type(media, "video/*");
    gtk_file_filter_add_mime_type(media, "audio/*");
    gtk_file_filter_add_mime_type(media, "application/x-subrip");
    for (const auto *pattern : {"*.srt", "*.vtt", "*.ass", "*.ssa", "*.SRT", "*.VTT", "*.ASS", "*.SSA"})
        gtk_file_filter_add_pattern(media, pattern);
    gtk_file_chooser_add_filter(chooser, media);
    auto *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, ui::tr("All files"));
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(chooser, all);
    if (fromBrowser)
        gtk_file_chooser_set_filter(chooser, all);
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        GSList *files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dialog));
        std::vector<std::string> paths;
        for (auto *file = files; file; file = file->next)
            paths.emplace_back(static_cast<char *>(file->data));
        g_slist_free_full(files, g_free);
        if (external)
        {
            if (auto *source = find(target))
            {
                source->loading += paths.size();
                for (const auto &path : paths)
                    enqueueInspection(target, path, true);
                refreshQueue();
            }
        }
        else
            addFiles(paths);
    }
    g_object_unref(dialog);
}

void Window::chooseOutput()
{
    if (current || closing)
        return;
    auto *dialog = gtk_file_chooser_native_new(ui::tr("Output folder"), GTK_WINDOW(window),
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, ui::tr("Use this folder"), ui::tr("Cancel"));
    const auto *source = selected();
    const auto folder = outputPickerFolder(getText(controls.at("outputDirectory")), source ? source->path : "");
    if (!folder.empty())
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), folder.c_str());
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path)
        {
            setText(controls.at("outputDirectory"), path);
            readSettings();
            refreshQueue();
        }
        g_free(path);
    }
    g_object_unref(dialog);
}

Window::Entry *Window::find(unsigned id)
{
    for (auto &entry : entries)
        if (entry->id == id)
            return entry.get();
    return nullptr;
}

Window::Entry *Window::selected()
{
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(queueView)), nullptr, &iter))
        return nullptr;
    guint id;
    gtk_tree_model_get(GTK_TREE_MODEL(queueModel), &iter, Id, &id, -1);
    return find(id);
}

void Window::openFiles(std::vector<std::string> paths)
{
    if (paths.empty())
        return;
    if (!current)
    {
        addFiles(paths);
        return;
    }
    filesOpenedDuringBatch.insert(filesOpenedDuringBatch.end(),
        std::make_move_iterator(paths.begin()), std::make_move_iterator(paths.end()));
    updateQueueProgress();
}

void Window::addFiles(const std::vector<std::string> &paths, std::size_t skipped)
{
    if (current || closing)
        return;
    const auto previousCount = entries.size();
    std::size_t duplicates = 0;
    for (const auto &path : paths)
    {
        std::error_code ec;
        if (!fs::is_regular_file(fs::u8path(path), ec))
        {
            appendLog("Not a readable local file: " + path);
            continue;
        }
        const std::string absolute = fs::absolute(fs::u8path(path)).lexically_normal().u8string();
        if (std::any_of(entries.begin(), entries.end(),
                [&](const auto &e)
                {
                    return e->path == absolute;
                }))
        {
            ++duplicates;
            continue;
        }
        auto entry = std::make_unique<Entry>();
        entry->id = nextId++;
        entry->path = absolute;
        entry->loading = true;
        enqueueInspection(entry->id, absolute, false);
        entries.push_back(std::move(entry));
    }
    refreshQueue();
    if (!selected() && !entries.empty())
    {
        GtkTreeIter iter;
        gtk_tree_model_get_iter_first(GTK_TREE_MODEL(queueModel), &iter);
        gtk_tree_selection_select_iter(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(queueView)), &iter);
    }
    const auto added = entries.size() - previousCount;
    if (const auto summary = sourceAddSummary(added, duplicates, paths.size() - added - duplicates, skipped); !summary.empty())
        gtk_label_set_text(GTK_LABEL(status), summary.c_str());
}

void Window::enqueueInspection(unsigned id, const std::string &path, bool external)
{
    {
        std::lock_guard<std::mutex> lock(inspectMutex);
        inspections.push_back({id, path, external});
    }
    inspectCondition.notify_one();
}

void Window::inspectLoop()
{
    while (true)
    {
        Inspection request;
        {
            std::unique_lock<std::mutex> lock(inspectMutex);
            inspectCondition.wait(lock,
                [this]
                {
                    return shutdown.load() || !inspections.empty();
                });
            if (shutdown)
                return;
            request = inspections.front();
            inspections.pop_front();
        }
        Inspected event;
        event.request = request;
        try
        {
            event.info = probe(request.path, &shutdown);
            if (request.external)
                validateExternalTracks(event.info);
            else
                event.poster = queueThumbnail(request.path, event.info, &shutdown);
        }
        catch (const std::exception &e)
        {
            event.error = e.what();
        }
        {
            std::lock_guard<std::mutex> lock(eventsMutex);
            inspected.push_back(std::move(event));
        }
    }
}

void Window::refreshQueue(int fallbackRow)
{
    const auto *selection = selected();
    const unsigned selectedId = selection ? selection->id : 0;
    refreshingQueue = true;
    auto *model = GTK_TREE_MODEL(queueModel);
    int reusableRows = gtk_tree_model_iter_n_children(model, nullptr);
    bool preserveRows = std::size_t(reusableRows) <= entries.size();
    GtkTreeIter iter;
    if (preserveRows && reusableRows)
    {
        gtk_tree_model_get_iter_first(model, &iter);
        for (int row = 0; row < reusableRows; ++row)
        {
            guint id = 0;
            gtk_tree_model_get(model, &iter, Id, &id, -1);
            if (id != entries[row]->id)
            {
                preserveRows = false;
                break;
            }
            gtk_tree_model_iter_next(model, &iter);
        }
    }
    if (preserveRows)
        gtk_tree_model_get_iter_first(model, &iter);
    else
    {
        gtk_list_store_clear(queueModel);
        reusableRows = 0;
    }
    int row = 0;
    const auto sourceFolders = queueSourceFolders(entries);
    const auto destinations = queueDestinations(entries, settings, current != nullptr,
        [](const auto &entry) { return entry.done; });
    for (const auto &entry : entries)
    {
        const auto &destination = destinations.at(entry->id);
        auto format = queueSourceFormat(entry->info);
        if (const auto folder = sourceFolders.find(entry->id); folder != sourceFolders.end())
            format = folder->second + (format.empty() ? "" : " · " + format);
        const auto outputName = entry->ready || hasOutputFile(*entry, entry->done)
            ? (hasRetainedOutput(*entry) ? "Kept: " : "") + destination.filename().u8string() : "";
        GdkPixbuf *poster = nullptr;
        if (!entry->poster.pixels.empty())
        {
            const auto &image = entry->poster;
            auto *bytes = g_bytes_new(image.pixels.data(), image.pixels.size());
            auto *frame = gdk_pixbuf_new_from_bytes(bytes, GDK_COLORSPACE_RGB, false, 8,
                image.width, image.height, image.width * 3);
            g_bytes_unref(bytes);
            const double scale = std::min(64.0 / image.width, 36.0 / image.height);
            poster = gdk_pixbuf_scale_simple(frame, std::max(1, int(image.width * scale)),
                std::max(1, int(image.height * scale)), GDK_INTERP_BILINEAR);
            g_object_unref(frame);
        }
        if (row >= reusableRows)
            gtk_list_store_append(queueModel, &iter);
        gtk_list_store_set(queueModel, &iter, Id, entry->id, File, basename(entry->path).c_str(),
            Duration, durationText(entry->info.duration).c_str(), State, entry->state.c_str(),
            Destination, outputName.c_str(),
            FormatName, format.c_str(), Trim,
            (entry->trimEnabled ? queueRangeSummary(entry->trimStart, entry->trimEnd) : "")
                .c_str(),
            Progress, int(queueDisplayProgress(entry->state, entry->progress) * 100),
            ProgressText, ((entry->done ? "✓  " : "") + queueProgressText(*entry)).c_str(),
            ProgressTip, queueProgressText(*entry, true, &destination).c_str(), Poster, poster,
            ProgressTiming, queueProgressTiming(*entry).c_str(),
            ProgressVisible, gboolean((current && current->id == entry->id) ||
                queueDisplayProgress(entry->state, entry->progress) > 0), -1);
        if (poster)
            g_object_unref(poster);
        if (!preserveRows && (row == fallbackRow || selectedId == entry->id))
        {
            auto *path = gtk_tree_model_get_path(GTK_TREE_MODEL(queueModel), &iter);
            gtk_tree_view_set_cursor(GTK_TREE_VIEW(queueView), path, nullptr, false);
            gtk_tree_path_free(path);
        }
        if (row + 1 < reusableRows)
            gtk_tree_model_iter_next(model, &iter);
        ++row;
    }
    refreshingQueue = false;
    gtk_widget_set_no_show_all(queueEmpty, !entries.empty());
    gtk_widget_set_visible(queueEmpty, entries.empty());
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(queueView), !entries.empty());
    const auto heading = queueHeadingText(entries, [](const auto &entry) { return entry.done; });
    gtk_label_set_text(GTK_LABEL(queueHeading), heading.c_str());
    gtk_widget_set_tooltip_text(queueHeading, heading.c_str());
    updateStartAvailability();
    updatePresetSummary();
    selectionChanged();
}

std::string Window::queueProgressTiming(const Entry &entry) const
{
    if (!current || current->id != entry.id || paused || stopping)
        return {};
    return queueTimingText(entry.remaining, current->twoPass, worker.encodingSpeed());
}

std::string Window::queueProgressText(const Entry &entry, bool tooltip,
    const fs::path *destination) const
{
    const bool active = current && current->id == entry.id;
    const bool invalidRange = !current && !entry.done && entry.ready && entry.trimEnabled &&
                              entry.trimEnd <= entry.trimStart;
    const bool noOutput = !current && !entry.done && entry.ready && !entry.loading &&
                          !hasEnabledOutputTrack(entry, settings);
    const bool needsVideo = !current && !entry.done && entry.ready && !entry.loading &&
                            needsVideoForTwoPass(entry, settings);
    const bool canEnableVideo = needsVideo && canEnableVideoForTwoPass(entry, settings);
    const bool validateTracks = !current && !entry.done && entry.ready && !entry.loading;
    const bool invalidCrop = validateTracks && hasInvalidCrop(entry, settings);
    const auto audioIssue = validateTracks ? audioContainerHint(entry, settings) : std::string{};
    const auto subtitleIssue = validateTracks ? subtitleContainerHint(entry, settings) : std::string{};
    std::string text = active && stopping ? "Stopping…"
                       : active && paused ? "Paused"
                       : invalidRange    ? "Invalid range"
                       : invalidCrop     ? "Invalid crop"
                       : noOutput        ? "No output tracks"
                       : needsVideo      ? (canEnableVideo ? "Video track needed" : "Check two-pass")
                       : !audioIssue.empty() ? "Check audio"
                       : !subtitleIssue.empty() ? "Check subtitles"
                                         : entry.state;
    text = ui::tr(text.c_str());
    const auto progress = queueDisplayProgress(entry.state, entry.progress);
    if (active || progress > 0)
        text += " · " + std::to_string(int(progress * 100)) + "%";
    if (tooltip)
    {
        text = entry.path + "\n" + queueSourceFormat(entry.info) + "\n" + text;
        if (entry.trimEnabled)
            text += "\n" + queueRangeDetails(entry.trimStart, entry.trimEnd);
        if (const auto timing = queueProgressTiming(entry); !timing.empty())
            text += "\n" + timing;
        if (noOutput)
            text += std::string("\n") + noOutputTracksHint(entry, settings);
        else if (needsVideo)
            text += std::string("\n") + ui::tr(canEnableVideo ? twoPassVideoHint : twoPassRateControlHint);
        if (invalidCrop)
            text += std::string("\n") + ui::tr(invalidCropHint);
        if (!audioIssue.empty())
            text += "\n" + audioIssue;
        if (!subtitleIssue.empty())
            text += "\n" + subtitleIssue;
        if (entry.ready || hasOutputFile(entry, entry.done))
        {
            text += std::string("\n") + queueOutputPathLabel(entry, entry.done);
            text += destination ? destination->u8string()
                                : queueDestination(entry, settings, entry.done, current != nullptr).u8string();
        }
        if (!entry.inspectionError.empty())
            text += "\n" + entry.inspectionError;
        auto *validText = g_utf8_make_valid(text.c_str(), text.size());
        auto *markup = g_markup_escape_text(validText, -1);
        g_free(validText);
        text = markup;
        g_free(markup);
    }
    return text;
}

void Window::updateQueueProgress()
{
    if (!current)
        return;
    auto *entry = find(current->id);
    double value = percent.load() / 100.0;
    if (current->twoPass)
        value = (value + (secondPass ? 1 : 0)) / 2;
    entry->progress = std::clamp(value, 0.0, 1.0);
    entry->remaining = remaining.load();
    const auto timing = queueProgressTiming(*entry);
    auto message = queueJobPosition(batchSize, pending.size()) + "  ·  " + queueProgressText(*entry);
    if (!timing.empty())
        message += "  ·  " + timing;
    if (!filesOpenedDuringBatch.empty())
        message += "  ·  " + deferredSourceSummary(filesOpenedDuringBatch.size());
    message += "  ·  " + basename(entry->path);
    gtk_label_set_text(GTK_LABEL(status), message.c_str());
    GtkTreeIter iter;
    if (gtk_tree_model_get_iter_first(GTK_TREE_MODEL(queueModel), &iter))
        do
        {
            guint id = 0;
            gtk_tree_model_get(GTK_TREE_MODEL(queueModel), &iter, Id, &id, -1);
            if (id != entry->id)
                continue;
            gtk_list_store_set(queueModel, &iter, Progress, int(entry->progress * 100),
                ProgressText, queueProgressText(*entry).c_str(), ProgressTip,
                queueProgressText(*entry, true).c_str(), ProgressTiming, timing.c_str(),
                ProgressVisible, TRUE, -1);
            break;
        } while (gtk_tree_model_iter_next(GTK_TREE_MODEL(queueModel), &iter));
}

void Window::selectionChanged()
{
    if (refreshingQueue)
        return;
    refreshSplitter();
    refreshTracks();
    updateQueueEditActions(current != nullptr);
    const auto *entry = selected();
    const bool outputAvailable = entry && hasOutputFile(*entry, entry->done);
    const bool retained = entry && hasRetainedOutput(*entry);
    gtk_widget_set_sensitive(outputFolderMenuItem, outputAvailable);
    gtk_widget_set_sensitive(outputFileMenuItem, outputAvailable);
    gtk_menu_item_set_label(GTK_MENU_ITEM(outputFileMenuItem),
        ui::tr(retained ? "Open recovered file" : "Open output file"));
    gtk_menu_item_set_label(GTK_MENU_ITEM(outputFolderMenuItem),
        ui::tr(retained ? "Open recovered file folder" : "Open output folder"));
    gtk_widget_set_sensitive(copyOutputPathMenuItem, entry && (outputAvailable || (!current && entry->ready)));
    gtk_menu_item_set_label(GTK_MENU_ITEM(copyOutputPathMenuItem),
        entry ? queueCopyOutputLabel(*entry, entry->done) : ui::tr("Copy planned output path"));
    gtk_widget_set_sensitive(sourceTracksMenuItem, entry && entry->ready);
    gtk_widget_set_sensitive(sourceRangeMenuItem, entry && entry->ready && entry->info.duration > 0);
    gtk_widget_set_sensitive(queueLogMenuItem, entry && queueEntryHasError(entry->state));
}

void Window::updateQueueEditActions(bool busy)
{
    const auto *entry = selected();
    const auto row = std::find_if(entries.begin(), entries.end(),
        [entry](const auto &candidate) { return candidate.get() == entry; });
    const bool canRemove = !busy && row != entries.end();
    const bool canMoveUp = canRemove && row != entries.begin();
    const bool canMoveDown = canRemove && std::next(row) != entries.end();
    gtk_widget_set_sensitive(addFilesMenuItem, !busy);
    gtk_widget_set_sensitive(removeButton, canRemove);
    gtk_widget_set_sensitive(removeSourceMenuItem, canRemove);
    gtk_widget_set_sensitive(moveUpButton, canMoveUp);
    gtk_widget_set_sensitive(moveUpMenuItem, canMoveUp);
    gtk_widget_set_sensitive(moveDownButton, canMoveDown);
    gtk_widget_set_sensitive(moveDownMenuItem, canMoveDown);
}

void Window::refreshTracks()
{
    const auto *entry = selected();
    const auto sourceId = entry ? entry->id : 0;
    auto *model = GTK_TREE_MODEL(tracksModel);
    const auto rowCount = std::size_t(gtk_tree_model_iter_n_children(model, nullptr));
    const auto trackCount = entry ? entry->tracks.size() : 0;
    const bool keepRows = sourceId == tracksSourceId && rowCount == trackCount;
    tracksSourceId = sourceId;
    GtkTreeIter iter;
    if (keepRows)
        gtk_tree_model_get_iter_first(model, &iter);
    else
        gtk_list_store_clear(tracksModel);
    const bool empty = !entry || entry->tracks.empty();
    gtk_widget_set_visible(trackSourceName, entry != nullptr);
    if (entry)
    {
        auto *name = g_filename_display_basename(entry->path.c_str());
        auto *path = g_filename_display_name(entry->path.c_str());
        const auto details = entry->ready ? sourceFileDetails(entry->info) : entry->state;
        gtk_label_set_text(GTK_LABEL(trackSourceName), (std::string(name) + "\n" + details).c_str());
        gtk_widget_set_tooltip_text(trackSourceName, (std::string(path) + "\n" + details).c_str());
        g_free(path);
        g_free(name);
    }
    auto *hintStyle = gtk_widget_get_style_context(tracksEmptyHint);
    const bool inspectionFailed = entry && !entry->inspectionError.empty();
    gtk_label_set_selectable(GTK_LABEL(tracksEmptyHint), inspectionFailed);
    const auto audioWarning = empty ? std::string{} : audioContainerHint(*entry, settings);
    const auto subtitleWarning = empty ? std::string{} : subtitleContainerHint(*entry, settings);
    const auto warningForSource = [&](const std::string &warning)
    {
        return warning.empty() ? std::string{} : "For " + basename(entry->path) + "\n" + warning;
    };
    gtk_label_set_text(GTK_LABEL(audioExportHint), warningForSource(audioWarning).c_str());
    gtk_widget_set_visible(audioExportHint, !audioWarning.empty());
    gtk_label_set_text(GTK_LABEL(subtitleExportHint), warningForSource(subtitleWarning).c_str());
    gtk_widget_set_visible(subtitleExportHint, !subtitleWarning.empty());
    gtk_widget_set_visible(audioContainerLink, !audioWarning.empty());
    gtk_widget_set_visible(subtitleContainerLink, !subtitleWarning.empty());
    if (inspectionFailed || !audioWarning.empty() || !subtitleWarning.empty() ||
        (!empty && !hasEnabledOutputTrack(*entry, settings)))
        gtk_style_context_add_class(hintStyle, "error");
    else
        gtk_style_context_remove_class(hintStyle, "error");
    if (empty)
    {
        const auto *hint = inspectionFailed ? entry->inspectionError.c_str()
            : sourceTracksHint(entry != nullptr, entry && entry->loading);
        auto *validHint = g_utf8_make_valid(hint, -1);
        gtk_label_set_text(GTK_LABEL(tracksEmptyHint), validHint);
        g_free(validHint);
    }
    else
        gtk_label_set_text(GTK_LABEL(tracksEmptyHint), sourceTrackExportSummary(*entry, settings).c_str());
    gtk_widget_show(tracksEmptyHint);
    gtk_widget_set_visible(trackExportSettingsButton, entry && trackExportSettingsTarget(*entry, settings));
    gtk_widget_set_sensitive(addTracksButton, entry && entry->ready && !entry->loading);
    gtk_widget_set_sensitive(openSourceButton, entry != nullptr);
    gtk_widget_set_sensitive(copySourcePathButton, entry != nullptr);
    if (!entry)
        return;
    for (size_t i = 0; i < entry->tracks.size(); ++i)
    {
        const auto &selection = entry->tracks[i];
        const auto &track = selection.track;
        std::string type = ui::tr(track.type == Job::MediaType::Video ? "Video"
                                 : track.type == Job::MediaType::Audio ? "Audio" : "Subtitle");
        type += " " + std::to_string(track.ordinal + 1);
        const bool excluded = !settings.includesTrack(track.type);
        const auto &sourcePath = entry->inputs.at(selection.input);
        const auto sourceName = (selection.input ? ui::tr("External: ") : "") + basename(sourcePath);
        const auto format = sourceTrackFormat(track);
        auto details = type + " · " + format + "\n" + sourcePath;
        if (excluded)
        {
            type += std::string(" · ") + ui::tr("Off in export");
            details += std::string("\n") + ui::tr("Off in export");
        }
        if (!track.language.empty())
            details += "\n" + ui::formatText("Language: {}", {track.language});
        if (!track.title.empty())
            details += "\n" + ui::formatText("Title: {}", {track.title});
        auto *sourceTooltip = g_markup_escape_text(details.c_str(), -1);
        if (!keepRows)
            gtk_list_store_append(tracksModel, &iter);
        gtk_list_store_set(tracksModel, &iter, Enabled, selection.enabled, Type, type.c_str(),
            Source, sourceName.c_str(), Codec, format.c_str(),
            Language, track.language.c_str(), Title, track.title.c_str(), Default,
            bool(track.disposition & 1), TrackIndex, guint(i), TrackTooltip, sourceTooltip,
            IsExternal, selection.input != 0, -1);
        g_free(sourceTooltip);
        if (keepRows && i + 1 < trackCount)
            gtk_tree_model_iter_next(model, &iter);
    }
}

void Window::buildQueueMenu()
{
    auto *menu = gtk_menu_new();
    gtk_menu_attach_to_widget(GTK_MENU(menu), queueView, nullptr);
    const auto command = [&](const char *text, GCallback activate)
    {
        auto *item = gtk_menu_item_new_with_label(ui::tr(text));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
        g_signal_connect(item, "activate", activate, this);
        return item;
    };
    command("Open source folder",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (const auto *entry = self.selected())
                    self.openLocalPath(fs::u8path(entry->path).parent_path().u8string());
            }));
    command("Copy source path",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->copySourcePath();
            }));
    outputFileMenuItem = command("Open output file",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (const auto *entry = self.selected(); entry && hasOutputFile(*entry, entry->done))
                    self.openLocalPath(entry->output);
            }));
    gtk_widget_set_sensitive(outputFileMenuItem, false);
    outputFolderMenuItem = command("Open output folder",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *entry = self.selected();
                if (entry && hasOutputFile(*entry, entry->done))
                    self.openLocalPath(fs::u8path(entry->output).parent_path().u8string());
            }));
    gtk_widget_set_sensitive(outputFolderMenuItem, false);
    copyOutputPathMenuItem = command("Copy output path",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (const auto *entry = self.selected();
                    entry && (hasOutputFile(*entry, entry->done) || (!self.current && entry->ready)))
                {
                    const auto paths = queueDestinations(self.entries, self.settings, self.current != nullptr,
                        [](const auto &job) { return job.done; });
                    const auto path = paths.at(entry->id).u8string();
                    auto *clipboard = gtk_widget_get_clipboard(self.window, GDK_SELECTION_CLIPBOARD);
                    gtk_clipboard_set_text(clipboard, path.c_str(), -1);
                    if (!self.current)
                        gtk_label_set_text(GTK_LABEL(self.status), queueCopiedOutputStatus(*entry, entry->done));
                }
            }));
    gtk_widget_set_sensitive(copyOutputPathMenuItem, false);
    queueLogMenuItem = command("View queue log",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *job = self.selected();
                self.showLog(job ? queueJobLogHeading(*job) : "");
            }));
    gtk_widget_set_sensitive(queueLogMenuItem, false);
    sourceTracksMenuItem = command("Edit source tracks",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *entry = self.selected();
                if (!self.current && entry && entry->ready)
                {
                    self.showWorkspaceSection(self.workspaceSplit);
                    gtk_notebook_set_current_page(GTK_NOTEBOOK(self.notebook), 1);
                    if (!entry->loading && self.settings.audioOnly() &&
                        self.settings.includesTrack(Job::MediaType::Audio))
                    {
                        const auto track = std::find_if(entry->tracks.begin(), entry->tracks.end(),
                            [](const auto &item) { return item.track.type == Job::MediaType::Audio; });
                        GtkTreeIter row;
                        auto *model = GTK_TREE_MODEL(self.tracksModel);
                        if (track != entry->tracks.end() &&
                            gtk_tree_model_iter_nth_child(model, &row, nullptr, int(track - entry->tracks.begin())))
                        {
                            auto *view = GTK_TREE_VIEW(self.tracksView);
                            auto *path = gtk_tree_model_get_path(model, &row);
                            gtk_widget_grab_focus(self.tracksView);
                            gtk_tree_view_set_cursor(view, path, gtk_tree_view_get_column(view, 0), false);
                            gtk_tree_path_free(path);
                            return;
                        }
                    }
                    gtk_widget_grab_focus(entry->loading ? self.openSourceButton : self.addTracksButton);
                }
            }));
    gtk_widget_set_sensitive(sourceTracksMenuItem, false);
    sourceRangeMenuItem = command("Edit source range",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                const auto *entry = self.selected();
                if (!self.current && entry && entry->ready && entry->info.duration > 0)
                {
                    self.showWorkspaceSection(self.workspaceSplit);
                    gtk_notebook_set_current_page(GTK_NOTEBOOK(self.notebook), 2);
                    gtk_widget_grab_focus(self.splitEnabled);
                }
            }));
    gtk_widget_set_sensitive(sourceRangeMenuItem, false);
    command("Export settings",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->focusExportSettings();
            }));
    for (const auto *title : {"Rate control", "Size & filters", "Audio & subtitles"})
    {
        auto *item = command((std::string(title) + " settings").c_str(),
            G_CALLBACK(+[](GtkMenuItem *item, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current)
                    return;
                self.showWorkspaceSection(self.exportPanel);
                const auto *section = static_cast<const char *>(g_object_get_data(G_OBJECT(item), "settings-section"));
                auto *pages = GTK_NOTEBOOK(self.settingsBox);
                auto *categories = GTK_FLOW_BOX(self.settingsCategory);
                for (int page = 0; page < gtk_notebook_get_n_pages(pages); ++page)
                {
                    const auto *title = gtk_notebook_get_tab_label_text(pages, gtk_notebook_get_nth_page(pages, page));
                    if (g_strcmp0(title, section) != 0)
                        continue;
                    auto *tab = gtk_flow_box_get_child_at_index(categories, page);
                    gtk_flow_box_select_child(categories, tab);
                    if (const auto *entry = self.selected(); entry && g_strcmp0(section, "Audio & subtitles") == 0)
                        if (const auto *field = trackExportSettingsTarget(*entry, self.settings))
                        {
                            gtk_widget_grab_focus(self.controls.at(field));
                            return;
                        }
                    gtk_widget_grab_focus(GTK_WIDGET(tab));
                    break;
                }
            }));
        g_object_set_data_full(G_OBJECT(item), "settings-section", g_strdup(title), g_free);
        if (g_strcmp0(title, "Audio & subtitles") == 0)
            audioSubtitleSettingsMenuItem = item;
    }
    command("Remove source (Delete)",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->removeSelected();
            }));
    gtk_widget_show_all(menu);
    g_object_set_data(G_OBJECT(queueView), "queue-menu", menu);
    g_signal_connect(queueView, "button-press-event",
        G_CALLBACK(+[](GtkWidget *view, GdkEventButton *event, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                GtkTreePath *path = nullptr;
                auto *click = reinterpret_cast<GdkEvent *>(event);
                if (self.current || event->window != gtk_tree_view_get_bin_window(GTK_TREE_VIEW(view)) ||
                    !gdk_event_triggers_context_menu(click) ||
                    !gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(view), int(event->x), int(event->y),
                        &path, nullptr, nullptr, nullptr))
                    return FALSE;
                gtk_tree_view_set_cursor(GTK_TREE_VIEW(view), path, nullptr, false);
                gtk_tree_path_free(path);
                auto *menu = g_object_get_data(G_OBJECT(view), "queue-menu");
                gtk_menu_popup_at_pointer(GTK_MENU(menu), click);
                return TRUE;
            }),
        this);
    g_signal_connect(queueView, "popup-menu",
        G_CALLBACK(+[](GtkWidget *view, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || !self.selected())
                    return FALSE;
                auto *menu = g_object_get_data(G_OBJECT(view), "queue-menu");
                gtk_menu_popup_at_widget(GTK_MENU(menu), view, GDK_GRAVITY_NORTH_WEST,
                    GDK_GRAVITY_NORTH_WEST, nullptr);
                return TRUE;
            }),
        this);
}

void Window::copySourcePath()
{
    if (const auto *entry = selected())
    {
        auto *clipboard = gtk_widget_get_clipboard(window, GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_text(clipboard, entry->path.c_str(), -1);
        if (!current)
            gtk_label_set_text(GTK_LABEL(status), ui::tr("Source path copied"));
    }
}

void Window::openLocalPath(const std::string &path)
{
    GError *failure = nullptr;
    auto *uri = g_filename_to_uri(path.c_str(), nullptr, &failure);
    if (uri)
    {
        gtk_show_uri_on_window(GTK_WINDOW(window), uri, GDK_CURRENT_TIME, &failure);
        g_free(uri);
    }
    if (failure)
    {
        error(ui::formatText("Could not open {}.", {path}) + "\n" + failure->message);
        g_error_free(failure);
    }
}

void Window::removeSelected()
{
    if (current)
        return;
    const auto *entry = selected();
    if (!entry)
        return;
    const auto removed = std::find_if(entries.begin(), entries.end(),
        [entry](const auto &candidate)
        {
            return candidate.get() == entry;
        });
    if (removed == entries.end())
        return;
    const int index = int(std::distance(entries.begin(), removed));
    entries.erase(removed);
    const int next = std::min(index, int(entries.size()) - 1);
    auto *model = GTK_TREE_MODEL(queueModel);
    GtkTreeIter row;
    if (gtk_tree_model_iter_nth_child(model, &row, nullptr, index))
    {
        refreshingQueue = true;
        gtk_list_store_remove(queueModel, &row);
        if (next >= 0)
        {
            auto *path = gtk_tree_path_new_from_indices(next, -1);
            gtk_tree_view_set_cursor(GTK_TREE_VIEW(queueView), path, nullptr, false);
            gtk_tree_path_free(path);
        }
        refreshingQueue = false;
    }
    refreshQueue(next);
    if (entries.empty())
        gtk_widget_grab_focus(addFilesButton);
}

void Window::clearQueue()
{
    if (current || closing || entries.empty())
        return;
    auto *dialog = gtk_message_dialog_new(GTK_WINDOW(window),
        GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", ui::tr("Clear all queued jobs?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
        ui::tr("This removes the jobs and their per-file settings from the queue."));
    gtk_dialog_add_button(GTK_DIALOG(dialog), ui::tr("Cancel"), GTK_RESPONSE_CANCEL);
    auto *clear = gtk_dialog_add_button(GTK_DIALOG(dialog), ui::tr("Clear queue"), GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(clear), "destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    const auto response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response == GTK_RESPONSE_ACCEPT && !current && !closing)
    {
        entries.clear();
        refreshQueue();
        gtk_widget_grab_focus(addFilesButton);
    }
}

void Window::start()
{
    if (current || entries.empty())
        return;
    try
    {
        auto *columns = gtk_tree_view_get_columns(GTK_TREE_VIEW(tracksView));
        for (auto *column = columns; column; column = column->next)
        {
            auto *area = gtk_cell_layout_get_area(GTK_CELL_LAYOUT(column->data));
            if (gtk_cell_area_get_edit_widget(area))
            {
                gtk_cell_area_stop_editing(area, false);
                break;
            }
        }
        g_list_free(columns);
        auto *focused = gtk_window_get_focus(GTK_WINDOW(window));
        if (focused == splitStart || focused == splitEnd)
        {
            double seconds;
            const auto *entry = selected();
            if (entry && (!parseTimecode(gtk_entry_get_text(GTK_ENTRY(focused)), seconds) ||
                             seconds > entry->info.duration))
            {
                error(timecodeInputHint(focused == splitStart ? "In" : "Out", entry->info.duration));
                return;
            }
            gtk_spin_button_update(GTK_SPIN_BUTTON(focused));
        }
        readSettings();
        if (updateOutputFolderHint())
        {
            auto *folder = controls.at("outputDirectory");
            gtk_widget_grab_focus(folder);
            gtk_editable_select_region(GTK_EDITABLE(folder), 0, -1);
            return;
        }
        std::set<std::string> reserved;
        for (const auto &entry : entries)
            for (const auto &path : entry->inputs)
                reserved.insert(path);
        std::deque<Pending> jobs;
        for (const auto &entry : entries)
        {
            if (entry->done)
                continue;
            if (entry->loading)
                throw std::runtime_error("Wait for media inspection to finish.");
            if (!entry->ready)
                throw std::runtime_error("Remove unreadable files from the queue before starting.");
            Job job;
            for (const auto &path : entry->inputs)
                job.inputs.emplace_back(path);
            for (const auto &selection : entry->tracks)
            {
                const auto &track = selection.track;
                if (!selection.enabled || !settings.includesTrack(track.type))
                    continue;
                if (track.type == Job::MediaType::Video && settings.cropRemovesFrame(track.width, track.height))
                    throw std::runtime_error(
                        "Crop removes the entire frame: " + basename(entry->path));
                Job::StreamMapping mapping(selection.input, track.type, track.ordinal);
                mapping.metadata = {{"language", track.language}, {"title", track.title}};
                mapping.disposition = track.disposition;
                job.streams.push_back(mapping);
            }
            settings.apply(job);
            if (entry->trimEnabled)
            {
                if (entry->trimEnd <= entry->trimStart)
                    throw std::runtime_error(
                        ui::formatText("Fix the source range for {}.", {basename(entry->path)}) +
                        "\n" + ui::tr("Out must be after In."));
                for (auto &input : job.inputs)
                    input.start = entry->trimStart;
                job.duration = entry->trimEnd - entry->trimStart;
            }
            if (settings.cutToShortest)
            {
                double shortest = 0;
                for (const auto &stream : job.streams)
                {
                    if (stream.type == Job::MediaType::Subtitle)
                        continue;
                    const double sourceDuration = entry->inputDurations.at(stream.input);
                    if (sourceDuration <= 0)
                        continue;
                    const double available = sourceDuration - job.inputs.at(stream.input).start;
                    if (available <= 0)
                        throw std::runtime_error(
                            "A selected track ends before the chosen start time: " +
                            basename(entry->path));
                    shortest = shortest > 0 ? std::min(shortest, available) : available;
                }
                if (shortest > 0)
                    job.duration = job.duration > 0 ? std::min(job.duration, shortest) : shortest;
            }
            for (const auto &stream : job.streams)
            {
                const auto &options = stream.type == Job::MediaType::Video   ? job.video
                                      : stream.type == Job::MediaType::Audio ? job.audio
                                                                             : job.subtitle;
                if (options.mode == Job::StreamMode::Encode && !encoderAvailable(options.codec))
                    throw std::runtime_error(ui::formatText("Encoder is not installed: {}", {options.codec}));
            }
            if (entry->info.duration > 0 && job.inputs.front().start >= entry->info.duration)
                throw std::runtime_error(ui::formatText("Start time is past the end of {}.", {basename(entry->path)}));
            const fs::path folder = settings.outputDirectory.empty()
                                        ? fs::u8path(entry->path).parent_path()
                                        : fs::absolute(fs::u8path(settings.outputDirectory));
            if (!fs::is_directory(folder))
                throw std::runtime_error(
                    std::string(ui::tr("Output folder does not exist. Choose another folder or use source folders.")) +
                    "\n" + folder.u8string());
            const auto output = reserveOutputPath(folder, fs::u8path(entry->path), settings.container, reserved, nullptr, settings.outputNaming);
            job.output = output;
            job.validate();
            if (settings.twoPass && std::none_of(job.streams.begin(), job.streams.end(),
                                        [](const auto &stream)
                                        {
                                            return stream.type == Job::MediaType::Video;
                                        }))
                throw std::runtime_error(ui::tr("Two-pass encoding needs a selected video track."));
            jobs.push_back({entry->id, job, output, {}, settings.twoPass});
        }
        if (jobs.empty())
        {
            gtk_label_set_text(GTK_LABEL(status),
                ui::tr("All queued files are complete. Add files to start another job."));
            return;
        }
        completedBeforeBatch = std::count_if(entries.begin(), entries.end(),
            [](const auto &entry) { return entry->done; });
        batchSize = jobs.size();
        pending = std::move(jobs);
        for (const auto &job : pending)
        {
            auto *entry = find(job.id);
            entry->state = "Queued";
            entry->progress = 0;
            entry->remaining = 0;
            entry->output = job.output;
        }
        try
        {
            rememberWindowGeometry();
            settings.save(settingsPath());
            workspace.save(settingsPath());
        }
        catch (const std::exception &e)
        {
            appendLog(e.what());
        }
        paused = stopping = false;
        const bool startFocused = gtk_window_get_focus(GTK_WINDOW(window)) == startButton;
        setBusy(true);
        next();
        if (startFocused && current && !closing)
            gtk_widget_grab_focus(pauseButton);
    }
    catch (const std::exception &e)
    {
        error(e.what());
    }
}

void Window::next()
{
    if (pending.empty() || stopping)
    {
        for (auto &entry : entries)
            if (entry->state == "Queued")
                entry->state = "Ready";
        pending.clear();
        current.reset();
        setBusy(false);
        refreshQueue();
        const auto summary = queueBatchSummary(stopping, entries,
            completedBeforeBatch, [](const auto &entry) { return entry.done; });
        if (!closing && findFailedJob(entries) != entries.end())
            error(summary, true);
        gtk_label_set_text(GTK_LABEL(status), summary.c_str());
        if (closing && window)
            gtk_widget_destroy(window);
        else if (!filesOpenedDuringBatch.empty())
            addFiles(std::exchange(filesOpenedDuringBatch, {}));
        return;
    }
    current = std::make_unique<Pending>(std::move(pending.front()));
    pending.pop_front();
    percent = 0;
    remaining = 0;
    secondPass = false;
    auto *entry = find(current->id);
    try
    {
        std::string pattern =
            (fs::u8path(current->output).parent_path() / ".cine-encoder-XXXXXX").u8string();
        std::vector<char> writable(pattern.begin(), pattern.end());
        writable.push_back('\0');
        char *folder = g_mkdtemp(writable.data());
        if (!folder)
            throw std::runtime_error("Cannot create a temporary file in the output folder");
        current->directory = folder;
        current->job.output =
            (fs::u8path(folder) /
                fs::u8path("encoded" + fs::u8path(current->output).extension().u8string()))
                .u8string();
        current->job.passLogPrefix = (fs::u8path(folder) / "pass").u8string();
        Job job = current->job;
        if (current->twoPass)
        {
            job.format = "null";
            job.output.clear();
            job.video.pass = Job::Pass::First;
            job.streams.erase(std::remove_if(job.streams.begin(), job.streams.end(),
                                  [](const auto &s)
                                  {
                                      return s.type != Job::MediaType::Video;
                                  }),
                job.streams.end());
        }
        entry->state = current->twoPass ? "Pass 1/2" : "Encoding";
        gtk_label_set_text(
            GTK_LABEL(status), (std::string(ui::tr(entry->state.c_str())) + " · " + basename(entry->path)).c_str());
        worker.startJob(job, paused);
    }
    catch (const std::exception &e)
    {
        entry->state = "Failed";
        error("Encoding failed for " + entry->path + "\nCould not start encoding: " + e.what());
        cleanup(*current);
        current.reset();
        stopping = true;
        next();
        return;
    }
    refreshQueue();
}

void Window::cleanup(Pending &job)
{
    if (!job.directory.empty())
    {
        std::error_code ignored;
        fs::remove_all(fs::u8path(job.directory), ignored);
        job.directory.clear();
    }
}

void Window::finish()
{
    worker.wait();
    auto *entry = find(current->id);
    if (worker.result() == Worker::Success && current->twoPass && !secondPass && !stopping)
    {
        secondPass = true;
        percent = 0;
        current->job.video.pass = Job::Pass::Second;
        entry->state = "Pass 2/2";
        entry->progress = 0.5;
        entry->remaining = 0;
        gtk_label_set_text(
            GTK_LABEL(status), (std::string(ui::tr(entry->state.c_str())) + " · " + basename(entry->path)).c_str());
        refreshQueue();
        try
        {
            worker.startJob(current->job, paused);
            return;
        }
        catch (const std::exception &e)
        {
            error("Encoding failed for " + entry->path + "\nCould not start the second pass: " + e.what());
            entry->state = "Failed";
            stopping = true;
        }
    }
    else if (worker.result() == Worker::Success && !stopping)
    {
        entry->progress = 1;
        auto *from = g_file_new_for_path(current->job.output.c_str());
        auto *to = g_file_new_for_path(current->output.c_str());
        GError *failure = nullptr;
        if (g_file_move(from, to, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &failure))
        {
            entry->done = true;
            entry->state = "Completed";
        }
        else
        {
            entry->state = "Save failed";
            error("Could not save the export for " + entry->path + "\n" + failure->message +
                  "\nEncoded file kept at: " + current->job.output);
            entry->output = current->job.output;
            current->directory.clear(); // Preserve the completed output for recovery.
            g_error_free(failure);
        }
        g_object_unref(from);
        g_object_unref(to);
    }
    else
    {
        entry->state = stopping || worker.result() == Worker::Cancelled ? "Cancelled" : "Failed";
        if (worker.result() == Worker::Failed)
            error("Encoding failed for " + entry->path + "\n" + worker.errorString());
    }
    entry->remaining = 0;
    cleanup(*current);
    current.reset();
    next();
}

void Window::stop()
{
    if (!current)
        return;
    const auto *focused = gtk_window_get_focus(GTK_WINDOW(window));
    stopping = true;
    worker.cancel();
    updateQueueProgress();
    if (!closing && (focused == stopButton || focused == pauseButton))
        gtk_widget_grab_focus(queueView);
    updateQueueRunActions(true);
}

void Window::togglePause()
{
    if (!current || stopping)
        return;
    paused = !paused;
    if (paused)
        worker.pause();
    else
        worker.resume();
    updateQueueRunActions(true);
    updateQueueProgress();
}

void Window::updateQueueRunActions(bool busy)
{
    const bool canControl = busy && !stopping;
    const bool resume = busy && paused;
    for (auto *widget : {pauseButton, stopButton, pauseMenuItem, stopMenuItem})
        gtk_widget_set_sensitive(widget, canControl);
    const auto *pauseAction = ui::tr(resume ? "Resume Queue" : "Pause Queue");
    gtk_button_set_label(GTK_BUTTON(pauseButton), ui::tr(resume ? "Resume" : "Pause"));
    gtk_menu_item_set_label(GTK_MENU_ITEM(pauseMenuItem), pauseAction);
    const auto *stoppingHint = busy && stopping ? ui::tr("The queue is stopping.") : nullptr;
    const auto *pauseHint = stoppingHint ? stoppingHint : pauseAction;
    const auto *stopHint = stoppingHint ? stoppingHint : ui::tr("Stop queue");
    gtk_widget_set_tooltip_text(pauseButton, pauseHint);
    gtk_widget_set_tooltip_text(stopButton, stopHint);
    atk_object_set_description(gtk_widget_get_accessible(pauseButton), pauseHint);
    atk_object_set_description(gtk_widget_get_accessible(stopButton), stopHint);
}

void Window::setBusy(bool busy)
{
    const auto *focused = gtk_window_get_focus(GTK_WINDOW(window));
    const bool restoreRunFocus = !busy && !closing && (focused == stopButton || focused == pauseButton);
    if (busy)
        playback.pause();
    gtk_widget_set_sensitive(sourcePlayback, !busy && playback.available());
    gtk_widget_set_sensitive(previewRetryButton, !busy);
    auto *pages = GTK_NOTEBOOK(settingsBox);
    for (int index = 0; index < gtk_notebook_get_n_pages(pages); ++index)
    {
        auto *page = gtk_notebook_get_nth_page(pages, index);
        // Keep scrolled pages navigable; standalone pages such as Advanced
        // have no GtkBin child and must be locked as a whole.
        auto *editor = GTK_IS_SCROLLED_WINDOW(page) ? gtk_bin_get_child(GTK_BIN(page)) : page;
        if (editor)
            gtk_widget_set_sensitive(editor, !busy);
    }
    atk_object_set_description(gtk_widget_get_accessible(settingsCategory),
        busy ? ui::tr("You can browse sections. Editing is locked while the queue is running.") : "");
    const auto *settingsState = ui::tr(busy ? "Locked while encoding" : "Queue defaults");
    gtk_label_set_text(GTK_LABEL(exportSettingsState), settingsState);
    gtk_widget_set_tooltip_text(exportSettingsState, settingsState);
    for (auto *widget : {fileButtons, trackButtons, tracksView,
             trackExportSettingsButton,
             presetView, presetSearch, mediaBrowser, controls.at("outputDirectory"),
             controls.at("browse"), outputPickerMenuItem, useSourceFoldersMenuItem, appSettingsMenuItem})
        gtk_widget_set_sensitive(widget, !busy);
    gtk_widget_set_sensitive(resetOutputFolderButton,
        !busy && gtk_entry_get_text_length(GTK_ENTRY(controls.at("outputDirectory"))) != 0);
    updateBrowserAddAvailability();
    updatePresetActions(busy);
    updateQueueRunActions(busy);
    gtk_widget_set_sensitive(
        splitBox, !busy && selected() && selected()->ready && selected()->info.duration > 0);
    updateQueueEditActions(busy);
    updateStartAvailability();
    if (restoreRunFocus)
        gtk_widget_grab_focus(gtk_widget_get_sensitive(startButton) ? startButton : queueView);
}

void Window::updateStartAvailability()
{
    const auto completed = [](const auto &entry) { return entry.done; };
    const auto cropHint = current ? std::string{} : queuedCropHint(entries, settings, completed);
    gtk_label_set_text(GTK_LABEL(cropErrorHint), cropHint.c_str());
    gtk_widget_set_visible(cropErrorHint, !cropHint.empty());
    gtk_widget_set_visible(resetCrop, settings.hasCrop());
    const auto hint = queueStartHint(entries, settings, completed, &queueStartTarget);
    const bool canStart = !current && hint.empty();
    gtk_widget_set_sensitive(startButton, canStart);
    const auto *reason = current ? ui::tr("The queue is already running.") : hint.c_str();
    atk_object_set_description(gtk_widget_get_accessible(startButton), reason);
    gtk_widget_set_tooltip_text(startButton, canStart ? ui::tr("Start queue (Ctrl+Enter)") : reason);
    gtk_widget_set_sensitive(startMenuItem, canStart);
    gtk_widget_set_sensitive(clearQueueMenuItem, !current && !entries.empty());
    gtk_widget_set_sensitive(removeCompletedMenuItem, !current && std::any_of(entries.begin(), entries.end(),
        [](const auto &entry) { return entry->done; }));
    gtk_widget_set_sensitive(selectUnreadableMenuItem, !current && findUnreadableSource(entries) != entries.end());
    gtk_widget_set_sensitive(selectFailedMenuItem, !current && findFailedJob(entries) != entries.end());
    gtk_widget_set_sensitive(focusActiveJobMenuItem, bool(current));
    const bool showHint = !current && !hint.empty() && !entries.empty();
    gtk_label_set_text(GTK_LABEL(queueHint), showHint ? hint.c_str() : "");
    gtk_widget_set_tooltip_text(queueHint, showHint ? hint.c_str() : nullptr);
    gtk_widget_set_visible(gtk_widget_get_parent(queueHint), showHint);
    const bool editRange = queueStartTarget.editor == QueueStartEditor::Range;
    const bool editCrop = queueStartTarget.editor == QueueStartEditor::Crop;
    const bool editAudio = queueStartTarget.editor == QueueStartEditor::Audio;
    const bool editSubtitle = queueStartTarget.editor == QueueStartEditor::Subtitle;
    const bool editRate = queueStartTarget.editor == QueueStartEditor::RateControl;
    const bool reviewSource = queueStartTarget.editor == QueueStartEditor::Unreadable;
    const auto *actionLabel = ui::tr(reviewSource ? "Review source" : editCrop ? "Edit crop" :
        editAudio ? "Edit audio" : editSubtitle ? "Edit subtitles" : editRate ? "Edit rate control"
        : editRange ? "Edit range" : "Edit tracks");
    if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(queueStartTrackAction)), actionLabel) != 0)
        gtk_button_set_label(GTK_BUTTON(queueStartTrackAction), actionLabel);
    auto *actionAccessible = gtk_widget_get_accessible(queueStartTrackAction);
    const auto *actionDescription = showHint ? hint.c_str() : "";
    if (g_strcmp0(atk_object_get_description(actionAccessible), actionDescription) != 0)
        atk_object_set_description(actionAccessible, actionDescription);
    gtk_widget_set_visible(queueStartTrackAction, showHint && queueStartTarget.id != 0);
}

bool Window::updateOutputFolderHint()
{
    const auto *issue = outputFolderIssue(settings.outputDirectory);
    if (issue)
        gtk_label_set_text(GTK_LABEL(outputFolderHint), issue);
    const auto field = controls.at("outputDirectory");
    auto *style = gtk_widget_get_style_context(field);
    if (issue)
        gtk_style_context_add_class(style, GTK_STYLE_CLASS_ERROR);
    else
        gtk_style_context_remove_class(style, GTK_STYLE_CLASS_ERROR);
    atk_object_set_description(gtk_widget_get_accessible(field), issue ? issue :
        ui::tr("Enter applies this path. Esc discards edits. An empty field uses each source folder."));
    gtk_widget_set_visible(outputFolderHint, issue != nullptr);
    return issue != nullptr;
}

void Window::focusExportSettings()
{
    showWorkspaceSection(exportPanel);
    auto *selected = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(settingsCategory));
    gtk_widget_grab_focus(selected ? GTK_WIDGET(selected->data) : settingsCategory);
    g_list_free(selected);
}

void Window::updatePresetSummary()
{
    if (!activePresetLabel)
        return;
    const auto &preset = workspace.selectedPreset;
    const auto separator = preset.find(':');
    const std::string summary = separator == std::string::npos
                                   ? ui::tr("Custom settings")
                                   : ui::tr("Preset: ") + preset.substr(separator + 1);
    gtk_label_set_text(GTK_LABEL(activePresetLabel), summary.c_str());
    if (appliedPresetCaption)
    {
        const bool hasAppliedPreset = separator != std::string::npos;
        const auto caption = hasAppliedPreset ? ui::tr("Applied: ") + preset.substr(separator + 1) : "";
        gtk_label_set_text(GTK_LABEL(appliedPresetCaption), caption.c_str());
        gtk_widget_set_tooltip_text(appliedPresetCaption, hasAppliedPreset ? caption.c_str() : nullptr);
        gtk_widget_set_visible(appliedPresetCaption, hasAppliedPreset);
    }
    const auto container = exportContainerCaption(settings);
    gtk_label_set_text(GTK_LABEL(exportContainerLabel), container.c_str());
    const auto choiceLabel = [&](const char *key, const std::string &fallback)
    {
        auto *title = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(controls.at(key)));
        const std::string result = title ? title : fallback;
        g_free(title);
        return result;
    };
    const auto &video = codecs().at(settings.codec);
    const auto exportDetails = exportSettingsDetails(settings, video.name,
        choiceLabel("audio", settings.audio), choiceLabel("subtitle", settings.subtitle));
    gtk_widget_set_tooltip_text(exportContainerLabel, exportDetails.c_str());
    atk_object_set_description(gtk_widget_get_accessible(exportContainerLabel), exportDetails.c_str());
    const auto presetHelp = separator == std::string::npos
                                ? summary
                                : summary + "\n" + ui::tr("Show applied preset (Ctrl+Shift+A)");
    gtk_widget_set_tooltip_text(activePresetLabel, presetHelp.c_str());
    gtk_label_set_text(GTK_LABEL(videoCopyHint), ui::tr(settings.audioOnly() ? "This container exports audio only." :
        "Video stream copy preserves source quality and bitrate. Choose a video encoder to adjust these or resize."));
    gtk_widget_set_visible(videoCopyHint, settings.audioOnly() || video.video.mode == Job::StreamMode::Copy);
}

void Window::appendLog(const std::string &text)
{
    if (text.empty())
        return;
    auto *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(logView));
    const bool follow = gtk_widget_get_mapped(logView) &&
        !gtk_text_buffer_get_has_selection(logBuffer) &&
        gtk_adjustment_get_value(adjustment) >=
            gtk_adjustment_get_upper(adjustment) -
            gtk_adjustment_get_page_size(adjustment) - 1;
    gchar *valid = g_utf8_make_valid(text.c_str(), text.size());
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(logBuffer, &end);
    gtk_text_buffer_insert(logBuffer, &end, valid, -1);
    if (text.back() != '\n')
        gtk_text_buffer_insert(logBuffer, &end, "\n", 1);
    g_free(valid);
    const int lines = gtk_text_buffer_get_line_count(logBuffer);
    if (lines > 2500)
    {
        GtkTextIter start, cut;
        gtk_text_buffer_get_start_iter(logBuffer, &start);
        gtk_text_buffer_get_iter_at_line(logBuffer, &cut, lines - 2000);
        gtk_text_buffer_delete(logBuffer, &start, &cut);
    }
    if (follow)
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(logView), logEnd);
    gtk_widget_set_sensitive(copyLogButton, true);
    gtk_widget_set_no_show_all(logEmpty, true);
    gtk_widget_hide(logEmpty);
    gtk_widget_set_sensitive(latestLogButton, true);
    if (*gtk_label_get_text(GTK_LABEL(logCopyStatus)))
        gtk_label_set_text(GTK_LABEL(logCopyStatus), "");
}

void Window::showLog(const std::string &heading)
{
    showWorkspaceSection(workspaceSplit);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), -1);
    gtk_widget_grab_focus(logView);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(logBuffer, &end);
    if (!heading.empty())
    {
        GtkTextIter first, last;
        auto *valid = g_utf8_make_valid(heading.c_str(), heading.size());
        auto searchFrom = end;
        bool found = false;
        while (gtk_text_iter_backward_search(
            &searchFrom, valid, GTK_TEXT_SEARCH_TEXT_ONLY, &first, &last, nullptr))
        {
            if (gtk_text_iter_starts_line(&first) &&
                (heading.back() == '\n' || gtk_text_iter_ends_line(&last)))
            {
                found = true;
                break;
            }
            searchFrom = first;
        }
        g_free(valid);
        if (found)
        {
            gtk_text_buffer_select_range(logBuffer, &first, &last);
            gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(logView),
                gtk_text_buffer_get_insert(logBuffer), 0, true, 0, 0);
            return;
        }
    }
    gtk_text_buffer_place_cursor(logBuffer, &end);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(logView), logEnd);
}

void Window::error(const std::string &message, bool batchFailure)
{
    appendLog(message);
    errorLogMessage = message;
    gtk_button_set_label(GTK_BUTTON(errorAction), ui::tr(batchFailure ? "Review failures" : "View log"));
    errorShowsBatchFailure = batchFailure;
    const std::string display = queueStartErrorText(message.c_str());
    gchar *valid = g_utf8_make_valid(display.c_str(), display.size());
    gtk_label_set_text(GTK_LABEL(errorMessage), valid);
    gtk_widget_set_tooltip_text(errorMessage, valid);
    g_free(valid);
    gtk_widget_show(errorBanner);
}

bool Window::poll()
{
    std::deque<Inspected> events;
    std::string messages;
    {
        std::lock_guard<std::mutex> lock(eventsMutex);
        events.swap(inspected);
        messages.swap(logs);
    }
    appendLog(messages);
    bool mediaChanged = false;
    for (auto &event : events)
    {
        auto *entry = find(event.request.id);
        if (!entry)
            continue;
        mediaChanged = true;
        if (entry->loading)
            --entry->loading;
        if (!event.error.empty())
        {
            error(event.request.external ? externalTrackErrorMessage(event.request.path, event.error)
                                         : event.request.path + ": " + event.error);
            if (!event.request.external)
            {
                entry->state = "Unreadable";
                entry->inspectionError = event.error;
            }
            continue;
        }
        const int index = int(entry->inputs.size());
        entry->inputs.push_back(event.request.path);
        entry->inputDurations.push_back(event.info.duration);
        for (const auto &track : event.info.tracks)
        {
            if (event.request.external && track.type == Job::MediaType::Video)
                continue;
            entry->tracks.push_back(
                {track, index, track.type != Job::MediaType::Video || track.ordinal == 0});
        }
        if (!event.request.external)
        {
            entry->info = std::move(event.info);
            entry->poster = std::move(event.poster);
            entry->trimEnd = entry->info.duration;
            entry->ready = !entry->tracks.empty();
            entry->state = entry->ready ? "Ready" : "No media tracks";
        }
    }
    if (mediaChanged)
        refreshQueue();
    if (current)
    {
        updateQueueProgress();
        if (!worker.isRunning())
            finish();
    }
    return window != nullptr;
}

bool Window::close()
{
    try
    {
        readSettings();
        rememberWindowGeometry();
        settings.save(settingsPath());
        workspace.save(settingsPath());
    }
    catch (const std::exception &e)
    {
        appendLog(e.what());
    }
    if (!current)
        return false;
    if (closing)
        return true;
    auto *dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", ui::tr("Stop encoding and close?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
        ui::tr("The current unfinished output will be removed. Completed files will be kept."));
    gtk_dialog_add_button(GTK_DIALOG(dialog), ui::tr("Keep encoding"), GTK_RESPONSE_NO);
    auto *stopAndClose = gtk_dialog_add_button(GTK_DIALOG(dialog), ui::tr("Stop and close"), GTK_RESPONSE_YES);
    gtk_style_context_add_class(gtk_widget_get_style_context(stopAndClose), "destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_NO);
    const int result = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (result == GTK_RESPONSE_YES)
    {
        closing = true;
        // Encoding can finish while the confirmation runs its nested main loop.
        if (!current)
            return false;
        stop();
    }
    return true;
}
} // namespace cine::gtk
