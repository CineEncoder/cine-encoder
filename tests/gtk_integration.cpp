// SPDX-License-Identifier: GPL-3.0-or-later
#include "gtk/window.h"
#include "gtk/application.h"
#include "gtk/timecode.h"
#include "core/encoding_choices.h"
#include "localization.h"
#include <gdk/gdkkeysyms.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>
namespace fs = std::filesystem;

void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

GtkWidget *named(GtkWidget *parent, const char *name)
{
    if (std::string(gtk_widget_get_name(parent)) == name)
        return parent;
    if (GTK_IS_MENU_ITEM(parent))
        if (auto *submenu = gtk_menu_item_get_submenu(GTK_MENU_ITEM(parent)))
            if (auto *result = named(submenu, name))
                return result;
    if (!GTK_IS_CONTAINER(parent))
        return nullptr;
    GList *children = gtk_container_get_children(GTK_CONTAINER(parent));
    GtkWidget *result = nullptr;
    for (auto *p = children; p && !result; p = p->next)
        result = named(GTK_WIDGET(p->data), name);
    g_list_free(children);
    return result;
}

GtkWidget *captionButton(GtkWidget *parent, const char *action)
{
    if (GTK_IS_BUTTON(parent) &&
        gtk_style_context_has_class(gtk_widget_get_style_context(parent), action))
        return parent;
    if (!GTK_IS_CONTAINER(parent))
        return nullptr;

    struct Search
    {
        const char *action;
        GtkWidget *result = nullptr;
    } search{action};

    gtk_container_forall(
        GTK_CONTAINER(parent),
        +[](GtkWidget *child, gpointer data)
        {
            auto &search = *static_cast<Search *>(data);
            if (!search.result)
                search.result = captionButton(child, search.action);
        },
        &search);
    return search.result;
}

void waitFor(int line, const std::function<bool()> &predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    do
    {
        while (g_main_context_iteration(nullptr, false))
        {
        }
        if (predicate())
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("GTK operation timed out at test line " + std::to_string(line));
}

#define until(...) waitFor(__LINE__, __VA_ARGS__)

void fixture(const fs::path &path)
{
    std::ofstream video(path, std::ios::binary);
    video << "YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n";
    for (int n = 0; n < 100; ++n)
        video << "FRAME\n"
              << std::string(160 * 90, char(32 + n % 60 * 3))
              << std::string(160 * 90 / 2, char(128));
}

void saveWindowImage(GtkWidget *widget, const std::string &path)
{
    const auto painted = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    until(
        [&]
        {
            return std::chrono::steady_clock::now() >= painted;
        });
    auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
    auto *context = cairo_create(surface);
    gtk_widget_draw(widget, context);
    cairo_surface_write_to_png(surface, path.c_str());
    cairo_destroy(context);
    cairo_surface_destroy(surface);
}

std::string presetId(GtkTreeModel *model, GtkTreeIter *iter)
{
    gchar *path = nullptr;
    gint codec = -1;
    gtk_tree_model_get(model, iter, 1, &path, 2, &codec, -1);
    const std::string id = codec >= 0 ? "system:" + cine::codecs().at(codec).name
                           : *path    ? "user:" + std::string(path)
                                      : "";
    g_free(path);
    return id;
}

std::string selectedPreset(GtkWidget *view)
{
    GtkTreeModel *model = nullptr;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(view)), &model, &iter))
        return "";
    return presetId(model, &iter);
}

void selectPreset(GtkWidget *view, const std::string &id)
{
    struct Search
    {
        std::string id;
        GtkTreeIter iter{};
        bool found = false;
    } search{id};

    gtk_tree_model_foreach(
        gtk_tree_view_get_model(GTK_TREE_VIEW(view)),
        +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter, gpointer data) -> gboolean
        {
            auto &search = *static_cast<Search *>(data);
            if (presetId(model, iter) != search.id)
                return false;
            search.iter = *iter;
            search.found = true;
            return true;
        },
        &search);
    require(search.found, "Preset missing from browser");
    auto *path =
        gtk_tree_model_get_path(gtk_tree_view_get_model(GTK_TREE_VIEW(view)), &search.iter);
    gtk_tree_view_expand_to_path(GTK_TREE_VIEW(view), path);
    gtk_tree_path_free(path);
    gtk_tree_selection_select_iter(gtk_tree_view_get_selection(GTK_TREE_VIEW(view)), &search.iter);
    require(selectedPreset(view) == id, "Could not select preset");
}

void requirePresetGroupExpansion(GtkWidget *view)
{
    auto *tree = GTK_TREE_VIEW(view);
    auto *model = gtk_tree_view_get_model(tree);
    GtkTreeIter iter;
    GtkTreePath *selectedPath = nullptr;
    if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(tree), nullptr, &iter))
        selectedPath = gtk_tree_model_get_path(model, &iter);
    GtkTreeIter system, group;
    require(
        gtk_tree_model_iter_nth_child(model, &system, nullptr, 1), "System presets group missing");
    if (gtk_tree_model_iter_children(model, &group, &system))
        do
        {
            auto *path = gtk_tree_model_get_path(model, &group);
            const bool containsSelected =
                selectedPath && gtk_tree_path_is_ancestor(path, selectedPath);
            const bool expanded = gtk_tree_view_row_expanded(tree, path);
            gtk_tree_path_free(path);
            require(expanded == containsSelected,
                "Only the selected system preset group should be expanded");
        } while (gtk_tree_model_iter_next(model, &group));
    if (selectedPath)
        gtk_tree_path_free(selectedPath);
}

void initialPresetSelection(GtkApplication *app)
{
    const auto name = cine::codecs().at(cine::gtk::Settings{}.codec).name;
    // Check both a fresh installation and reopening its saved default selection.
    for (int launch = 0; launch < 2; ++launch)
    {
        cine::gtk::Window window(app);
        auto *view = named(window.widget(), "preset-browser");
        require(selectedPreset(view) == "system:" + name,
            "Default H.264 preset is not selected at startup");
        requirePresetGroupExpansion(view);
        gtk_window_close(GTK_WINDOW(window.widget()));
        until(
            [&]
            {
                return window.widget() == nullptr;
            });
    }
    // Existing custom settings with no selected preset must remain custom.
    cine::gtk::Settings custom;
    custom.quality = 18.5;
    custom.save(cine::gtk::settingsPath());
    cine::gtk::WorkspaceState{}.save(cine::gtk::settingsPath());
    {
        cine::gtk::Window window(app);
        auto *view = named(window.widget(), "preset-browser");
        require(selectedPreset(view).empty(), "Default preset replaced custom settings");
        requirePresetGroupExpansion(view);
        require(std::string(gtk_combo_box_get_active_id(GTK_COMBO_BOX(named(window.widget(), "quality")))) == "18.5",
            "Default preset overwrote saved custom quality");
        gtk_window_close(GTK_WINDOW(window.widget()));
        until(
            [&]
            {
                return window.widget() == nullptr;
            });
    }
}

void encodingChoices(GtkApplication *app)
{
    cine::gtk::Settings{}.save(cine::gtk::settingsPath());
    cine::gtk::Window window(app);
    auto control = [&](const char *key)
    {
        return named(window.widget(), key);
    };
    auto choose = [&](const char *key, const char *value)
    {
        require(gtk_combo_box_set_active_id(GTK_COMBO_BOX(control(key)), value),
            "Compatible encoding choice is missing");
    };
    auto selected = [&](const char *key)
    {
        const auto *value = gtk_combo_box_get_active_id(GTK_COMBO_BOX(control(key)));
        return std::string(value ? value : "");
    };
    auto hasChoice = [&](const char *key, const char *value)
    {
        auto *model = gtk_combo_box_get_model(GTK_COMBO_BOX(control(key)));
        GtkTreeIter iter;
        if (gtk_tree_model_get_iter_first(model, &iter))
            do
            {
                gchar *id = nullptr;
                gtk_tree_model_get(model, &iter, 1, &id, -1);
                const bool matches = id && std::string(id) == value;
                g_free(id);
                if (matches)
                    return true;
            } while (gtk_tree_model_iter_next(model, &iter));
        return false;
    };
    for (const auto *key : {"profile", "level", "pixelFormat", "speed", "rateMode",
             "quality", "bitrate", "minRate", "maxRate", "bufferSize"})
        require(GTK_IS_COMBO_BOX(control(key)) &&
                    !gtk_combo_box_get_has_entry(GTK_COMBO_BOX(control(key))),
            "Encoding choice allows arbitrary text");
    choose("profile", "high");
    choose("speed", "medium");
    auto *speedModel = gtk_combo_box_get_model(GTK_COMBO_BOX(control("speed")));
    auto *firstPath = gtk_tree_path_new_first();
    auto *firstSpeed = gtk_tree_row_reference_new(speedModel, firstPath);
    gtk_tree_path_free(firstPath);
    GdkEventFocus focus{};
    focus.type = GDK_FOCUS_CHANGE;
    focus.in = false;
    gboolean handled = false;
    g_signal_emit_by_name(control("speed"), "focus-out-event", &focus, &handled);
    const bool retained = gtk_tree_row_reference_valid(firstSpeed);
    gtk_tree_row_reference_free(firstSpeed);
    require(retained && selected("speed") == "medium",
        "Losing focus rebuilt an unchanged encoding list or lost its selected value");
    choose("level", "4.1");
    choose("quality", "23.5");
    choose("rateMode", "qp");
    require(selected("quality") == "24" && !hasChoice("quality", "23.5") &&
                !gtk_widget_get_sensitive(control("bitrate")) && !gtk_widget_get_sensitive(control("bufferSize")),
        "QP offers fractional quality or bitrate control");
    require(gtk_widget_get_visible(control("quality")) &&
                !gtk_widget_get_visible(control("bitrate")) && !gtk_widget_get_visible(control("bufferSize")),
        "QP shows rate controls that do not apply");
    choose("rateMode", "cbr");
    choose("bitrate", "20");
    choose("bufferSize", "40");
    require(!gtk_widget_get_sensitive(control("quality")) &&
                !gtk_widget_get_sensitive(control("minRate")) && !gtk_widget_get_sensitive(control("maxRate")) &&
                !gtk_widget_get_sensitive(control("twoPass")),
        "CBR offers independent bitrate limits or quality controls");
    choose("rateMode", "bitrate");
    require(gtk_widget_get_visible(control("bitrate")) && !gtk_widget_get_visible(control("quality")),
        "Average bitrate does not replace the quality control with bitrate");
    choose("resolution", "1920x1080");
    require(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(control("width"))) == 1920 &&
                gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(control("height"))) == 1080 &&
                selected("resolution").empty(),
        "The Full HD preset did not update both dimensions");
    choose("resolution", "0x0");
    require(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(control("width"))) == 0 &&
                gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(control("height"))) == 0,
        "Reset dimensions did not clear both overrides");
    require(!gtk_widget_get_sensitive(control("frameRateMode")),
        "Frame-rate conversion is available with source FPS");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("fps")), 30);
    g_signal_emit_by_name(control("fps"), "focus-out-event", &focus, &handled);
    require(gtk_widget_get_sensitive(control("frameRateMode")),
        "Frame-rate conversion remains disabled with explicit FPS");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(control("twoPass")), true);
    choose("codec", "16");
    require(selected("profile").empty() && selected("level").empty() && selected("speed").empty() &&
                !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(control("twoPass"))) &&
                !gtk_widget_get_sensitive(control("level")) && !hasChoice("rateMode", "crf"),
        "Changing to ProRes retained incompatible encoding choices");
    if (hasChoice("pixelFormat", "yuv444p10le"))
    {
        choose("pixelFormat", "yuv444p10le");
        require(selected("profile") == "4" && !hasChoice("profile", "0"),
            "ProRes chroma change retained a 4:2:2 profile");
    }
    choose("codec", "5");
    require(!hasChoice("rateMode", "qp") && !gtk_widget_get_sensitive(control("level")),
        "VP9 offers unsupported QP or level controls");
    choose("codec", "29");
    require(!gtk_widget_get_sensitive(control("width")) &&
                !gtk_widget_get_sensitive(control("profile")),
        "Stream copy offers video encoding controls");
    gtk_window_close(GTK_WINDOW(window.widget()));
    until(
        [&]
        {
            return window.widget() == nullptr;
        });
}

void workspacePersistence(GtkApplication *app, const fs::path &directory)
{
    const auto folder = directory / fs::u8path("Медиа папка");
    fs::create_directory(folder);
    fixture(folder / "source.y4m");
    const auto emptyFolder = directory / "empty-media";
    fs::create_directory(emptyFolder);
    cine::gtk::Settings settings;
    settings.save(cine::gtk::settingsPath());
    cine::gtk::WorkspaceState{}.save(cine::gtk::settingsPath());
    // Identical names must still identify different user and system presets.
    const auto name = cine::codecs().at(settings.codec).name;
    settings.quality = 17;
    settings.audio = "aac";
    settings.audioBitrate = 6144;
    settings.sampleRate = 384000;
    settings.channels = 32;
    settings.outputDirectory = (directory / "missing-preset-output").u8string();
    settings.save(cine::gtk::presetsPath(), name);
    auto close = [](cine::gtk::Window &window)
    {
        gtk_window_close(GTK_WINDOW(window.widget()));
        until(
            [&]
            {
                return window.widget() == nullptr;
            });
    };
    for (const auto &id : {"system:" + name, "user:" + name,
             std::string("system:NVENC H.265/HEVC 4:2:0 10 bit"), std::string("system:ProRes HQ")})
    {
        if (id == "system:NVENC H.265/HEVC 4:2:0 10 bit" && !cine::codecUnavailableReason(13).empty())
            continue;
        {
            cine::gtk::Window window(app);
            auto *path = named(window.widget(), "media-browser-path");
            auto *emptyHint = named(window.widget(), "media-browser-empty-hint");
            require(emptyHint != nullptr, "Media Browser empty-state hint is missing");
            gtk_entry_set_text(GTK_ENTRY(path), emptyFolder.u8string().c_str());
            g_signal_emit_by_name(path, "activate");
            require(gtk_widget_get_visible(emptyHint), "Opening an empty folder did not show its hint");
            gtk_entry_set_text(GTK_ENTRY(path), folder.u8string().c_str());
            g_signal_emit_by_name(path, "activate");
            require(!gtk_widget_get_visible(emptyHint), "Opening a nonempty folder did not hide the hint");
            auto *addToQueue = named(window.widget(), "media-browser-add");
            require(addToQueue != nullptr, "Media Browser Add to Queue button is missing");
            auto *style = gtk_widget_get_style_context(addToQueue);
            GtkBorder padding{};
            gtk_style_context_get_padding(style, gtk_style_context_get_state(style), &padding);
            require(padding.left == 8 && padding.right == 8,
                "Add to Queue did not retain its horizontal padding");
            auto *presets = named(window.widget(), "preset-browser");
            selectPreset(presets, id);
            require(selectedPreset(presets) == id, "Requested preset was not selected");
            auto *fileActions = named(window.widget(), "preset-file-actions");
            require(fileActions && GTK_IS_MENU_BUTTON(fileActions), "Preset file actions button is missing");
            auto *fileMenu = gtk_menu_button_get_popup(GTK_MENU_BUTTON(fileActions));
            require(fileMenu, "Preset file actions menu is missing");
            auto *commands = gtk_container_get_children(GTK_CONTAINER(fileMenu));
            auto *importCommand = GTK_WIDGET(g_list_nth_data(commands, 0));
            auto *exportCommand = GTK_WIDGET(g_list_nth_data(commands, 1));
            g_list_free(commands);
            require(importCommand && exportCommand && gtk_widget_get_sensitive(importCommand) &&
                    bool(gtk_widget_get_sensitive(exportCommand)) == (id.rfind("user:", 0) == 0),
                "Preset file actions did not reflect the selected preset");
            if (id.rfind("user:", 0) == 0)
            {
                require(std::string(gtk_entry_get_text(GTK_ENTRY(named(window.widget(), "output-directory")))) ==
                            settings.outputDirectory &&
                            gtk_widget_get_visible(named(window.widget(), "output-folder-hint")),
                    "Loading a user preset did not restore and validate its output folder");
                const auto checkAudioField = [&](const char *key, int expected)
                {
                    auto *control = named(window.widget(), key);
                    const auto message = std::string("Loading a user preset changed the audio field ") + key;
                    require(GTK_IS_SPIN_BUTTON(control) &&
                            gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(control)) == expected,
                        message.c_str());
                };
                checkAudioField("audioBitrate", settings.audioBitrate);
                checkAudioField("sampleRate", settings.sampleRate);
                checkAudioField("channels", settings.channels);
            }
            // A failed navigation must not replace the last valid directory.
            const auto invalid = (folder / "missing").u8string();
            gtk_entry_set_text(GTK_ENTRY(path), invalid.c_str());
            g_signal_emit_by_name(path, "activate");
            auto *status = named(window.widget(), "media-browser-status");
            require(status && std::string(gtk_entry_get_text(GTK_ENTRY(path))) == invalid &&
                        std::string(gtk_label_get_text(GTK_LABEL(status))) == "Could not open folder" &&
                        gtk_style_context_has_class(gtk_widget_get_style_context(status), GTK_STYLE_CLASS_ERROR),
                "An invalid media path did not remain available for correction");
            const auto *description = atk_object_get_description(gtk_widget_get_accessible(path));
            require(description && std::string(description).find("Could not open folder") == 0,
                "The media path field did not expose the folder error");
            GdkEventKey escape{};
            escape.type = GDK_KEY_PRESS;
            escape.keyval = GDK_KEY_Escape;
            gboolean handled = false;
            g_signal_emit_by_name(path, "key-press-event", &escape, &handled);
            require(handled && std::string(gtk_entry_get_text(GTK_ENTRY(path))) == folder.u8string() &&
                        !gtk_style_context_has_class(gtk_widget_get_style_context(status), GTK_STYLE_CLASS_ERROR),
                "Escape did not restore the last valid media folder and clear its error");
            gtk_entry_set_text(GTK_ENTRY(path), invalid.c_str());
            g_signal_emit_by_name(path, "activate");
            close(window);
        }
        // Restoring the selection must not reapply preset defaults over saved settings.
        cine::gtk::Settings saved;
        saved.load(cine::gtk::settingsPath());
        saved.quality = 21.5;
        saved.save(cine::gtk::settingsPath());
        {
            cine::gtk::Window window(app);
            require(std::string(gtk_entry_get_text(GTK_ENTRY(
                        named(window.widget(), "media-browser-path")))) == folder.u8string(),
                "Media browser directory did not survive reopening");
            require(gtk_tree_model_iter_n_children(gtk_tree_view_get_model(GTK_TREE_VIEW(
                                                       named(window.widget(), "media-browser"))),
                        nullptr) == 1,
                "Restored media browser did not load folder contents");
            auto *status = named(window.widget(), "media-browser-status");
            require(status && !gtk_style_context_has_class(gtk_widget_get_style_context(status), GTK_STYLE_CLASS_ERROR),
                "Opening a valid media folder did not show the normal status style");
            auto *view = named(window.widget(), "preset-browser");
            require(selectedPreset(view) == id, "Preset highlight did not survive reopening");
            if (id.rfind("system:", 0) == 0)
            {
                auto *output = named(window.widget(), "output-directory");
                const std::string previousOutput = gtk_entry_get_text(GTK_ENTRY(output));
                gtk_entry_set_text(GTK_ENTRY(output), folder.u8string().c_str());
                g_signal_emit_by_name(output, "activate");
                require(selectedPreset(view) == id, "Changing output cleared the system preset");
                gtk_entry_set_text(GTK_ENTRY(output), previousOutput.c_str());
                g_signal_emit_by_name(output, "activate");
            }
            requirePresetGroupExpansion(view);
            auto *search = named(window.widget(), "preset-search");
            auto *otherGroup = gtk_tree_path_new_from_indices(id.rfind("system:", 0) == 0 ? 0 : 1, -1);
            require(gtk_tree_view_collapse_row(GTK_TREE_VIEW(view), otherGroup),
                "Could not collapse the other preset group");
            gtk_entry_set_text(GTK_ENTRY(search), "  WEB X265  ");
            g_signal_emit_by_name(search, "search-changed");
            auto *filtered = gtk_tree_view_get_model(GTK_TREE_VIEW(view));
            GtkTreeIter system, encoderGroup;
            const auto encoderMatches = std::count_if(cine::codecs().begin(), cine::codecs().end(),
                [](const auto &preset) { return preset.video.codec == "libx265"; });
            require(encoderMatches > 0 &&
                        gtk_tree_model_iter_n_children(filtered, nullptr) == 1 &&
                        gtk_tree_model_get_iter_first(filtered, &system) &&
                        gtk_tree_model_iter_n_children(filtered, &system) == 1 &&
                        gtk_tree_model_iter_children(filtered, &encoderGroup, &system) &&
                        gtk_tree_model_iter_n_children(filtered, &encoderGroup) == encoderMatches,
                "Searching by category and encoder did not find the expected preset variants");
            const auto sendPresetKey = [](GtkWidget *widget, guint key)
            {
                auto *event = gdk_event_new(GDK_KEY_PRESS);
                event->key.keyval = key;
                gboolean handled = false;
                g_signal_emit_by_name(widget, "key-press-event", event, &handled);
                gdk_event_free(event);
                return handled;
            };
            auto *owner = GTK_WINDOW(window.widget());
            gtk_widget_grab_focus(search);
            require(sendPresetKey(search, GDK_KEY_Down) && gtk_window_get_focus(owner) == view,
                "Down did not move focus from the preset search to its results");
            require(sendPresetKey(view, GDK_KEY_Escape) && gtk_window_get_focus(owner) == search &&
                        gtk_entry_get_text_length(GTK_ENTRY(search)) == 0,
                "Escape did not clear the filter and restore search focus");
            until([&] { return selectedPreset(view) == id; });
            gtk_entry_set_text(GTK_ENTRY(search), "no matching preset");
            g_signal_emit_by_name(search, "search-changed");
            auto *clear = named(window.widget(), "clear-preset-search");
            require(clear && gtk_widget_get_mapped(clear), "An empty preset search did not offer a clear action");
            gtk_button_clicked(GTK_BUTTON(clear));
            require(gtk_entry_get_text_length(GTK_ENTRY(search)) == 0,
                "The clear search action did not clear the preset filter");
            g_signal_emit_by_name(search, "search-changed");
            gtk_entry_set_text(GTK_ENTRY(search), " - -- ");
            g_signal_emit_by_name(search, "search-changed");
            const bool stayedCollapsed = !gtk_tree_view_row_expanded(GTK_TREE_VIEW(view), otherGroup);
            gtk_entry_set_text(GTK_ENTRY(search), "");
            g_signal_emit_by_name(search, "search-changed");
            gtk_tree_path_free(otherGroup);
            require(stayedCollapsed, "Clearing search expanded a previously collapsed group");
            require(selectedPreset(view) == id, "Searching lost the active preset highlight");
            requirePresetGroupExpansion(view);
            require(std::string(gtk_combo_box_get_active_id(GTK_COMBO_BOX(named(window.widget(), "quality")))) == "21.5",
                "Restoring the highlight overwrote saved encoding settings");
            GtkTreeModel *model = nullptr;
            GtkTreeIter iter;
            gtk_tree_selection_get_selected(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(view)), &model, &iter);
            auto *path = gtk_tree_model_get_path(model, &iter);
            while (gtk_tree_path_up(path) && gtk_tree_path_get_depth(path) > 0)
                require(gtk_tree_view_row_expanded(GTK_TREE_VIEW(view), path),
                    "Restored preset is hidden in a collapsed group");
            gtk_tree_path_free(path);
            if (id == "user:" + name)
            {
                gtk_entry_set_text(GTK_ENTRY(search), "no matching preset before saving");
                g_signal_emit_by_name(search, "search-changed");
                auto *save = named(window.widget(), "save-preset");
                require(save, "Save preset button is missing");
                struct SaveDialogCheck
                {
                    GtkWindow *owner;
                    bool blankDisabled = false;
                    bool namedEnabled = false;
                } check{GTK_WINDOW(window.widget())};
                g_idle_add(
                    +[](gpointer data) -> gboolean
                    {
                        auto &check = *static_cast<SaveDialogCheck *>(data);
                        GList *windows = gtk_window_list_toplevels();
                        for (auto *item = windows; item; item = item->next)
                        {
                            if (!GTK_IS_DIALOG(item->data) ||
                                gtk_window_get_transient_for(GTK_WINDOW(item->data)) != check.owner)
                                continue;
                            auto *dialog = GTK_DIALOG(item->data);
                            auto *entry = named(GTK_WIDGET(dialog), "preset-name");
                            auto *confirm = gtk_dialog_get_widget_for_response(dialog, GTK_RESPONSE_ACCEPT);
                            if (entry && confirm)
                            {
                                check.blankDisabled = !gtk_widget_get_sensitive(confirm);
                                gtk_entry_set_text(GTK_ENTRY(entry), "Saved from filtered search");
                                check.namedEnabled = gtk_widget_get_sensitive(confirm);
                            }
                            gtk_dialog_response(dialog, check.namedEnabled ? GTK_RESPONSE_ACCEPT : GTK_RESPONSE_CANCEL);
                            break;
                        }
                        g_list_free(windows);
                        return G_SOURCE_REMOVE;
                    },
                    &check);
                gtk_button_clicked(GTK_BUTTON(save));
                const auto savedName = "Saved from filtered search";
                auto savedPresets = cine::loadPresets(cine::gtk::presetsPath());
                const bool persisted = savedPresets.erase(savedName) == 1;
                if (persisted)
                    cine::savePresets(cine::gtk::presetsPath(), savedPresets);
                require(check.blankDisabled && check.namedEnabled && persisted,
                    "The save dialog did not enable saving only after a name was entered");
                require(gtk_entry_get_text_length(GTK_ENTRY(search)) == 0 &&
                            selectedPreset(view) == std::string("user:") + savedName,
                    "Saving a preset did not clear an unrelated filter and reveal the saved row");
            }
            close(window);
        }
    }
    // Missing folders and deleted presets must leave a usable workspace.
    fs::remove_all(folder);
    auto presets = cine::loadPresets(cine::gtk::presetsPath());
    presets.erase(name);
    cine::savePresets(cine::gtk::presetsPath(), presets);
    cine::gtk::WorkspaceState state;
    state.load(cine::gtk::settingsPath());
    state.selectedPreset = "user:" + name;
    state.save(cine::gtk::settingsPath());
    {
        cine::gtk::Window window(app);
        const auto path =
            gtk_entry_get_text(GTK_ENTRY(named(window.widget(), "media-browser-path")));
        require(fs::is_directory(fs::u8path(path)), "Missing media folder has no fallback");
        require(selectedPreset(named(window.widget(), "preset-browser")).empty(),
            "Deleted preset selected an unrelated preset");
        requirePresetGroupExpansion(named(window.widget(), "preset-browser"));
        close(window);
    }
}

void sourceFormatInQueue(GtkApplication *app, const fs::path &directory)
{
    const auto raw = directory / "format-source.y4m";
    const auto encoded = directory / "format-source-10bit.mkv";
    const bool hevc = cine::encoderAvailable("libx265");
    const std::string expected = hevc ? "H.265/HEVC 4:2:0 10 bit" : "FFV1 4:2:2 10 bit";
    fixture(raw);
    cine::Job job;
    job.inputs.emplace_back(raw.u8string());
    job.streams = {{0, cine::Job::MediaType::Video, 0}};
    job.video = cine::Job::StreamOptions(
        hevc ? "libx265" : "ffv1", hevc ? "yuv420p10le" : "yuv422p10le", {{"threads", "1"}});
    if (hevc)
    {
        job.video.options["preset"] = "ultrafast";
        job.video.options["x265-params"] = "pools=1:frame-threads=1";
    }
    job.duration = 0.2;
    job.output = encoded.u8string();
    cine::Worker worker;
    worker.startJob(job);
    require(worker.wait(30000) && worker.result() == cine::Worker::Success,
        "Could not create a 10-bit source fixture");
    cine::gtk::Window window(app);
    window.addFiles({encoded.u8string()});
    auto *view = named(window.widget(), "media-queue");
    auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(view));
    auto format = [&]
    {
        GtkTreeIter row;
        if (!gtk_tree_model_get_iter_first(model, &row))
            return std::string();
        gchar *value = nullptr;
        gtk_tree_model_get(model, &row, 6, &value, -1);
        const std::string text = value ? value : "";
        g_free(value);
        return text;
    };
    until(
        [&]
        {
            return format() == expected;
        });
    for (const auto *preset : {"system:H.264/AVC 4:2:0 8 bit", "system:ProRes HQ"})
    {
        selectPreset(named(window.widget(), "preset-browser"), preset);
        require(
            format() == expected, "Output preset changed the source video format shown in Queue");
        if (const auto *capture = g_getenv("CINE_GTK_SCREENSHOT");
            capture && std::string(preset) == "system:H.264/AVC 4:2:0 8 bit")
            saveWindowImage(window.widget(), std::string(capture) + ".source-vs-output.png");
    }
    gtk_menu_item_activate(GTK_MENU_ITEM(named(window.widget(), "remove-source")));
    require(gtk_tree_model_iter_n_children(model, nullptr) == 0 &&
                gtk_window_get_focus(GTK_WINDOW(window.widget())) ==
                    named(window.widget(), "queue-add-files"),
        "Removing the last source did not focus Add files");
    gtk_window_close(GTK_WINDOW(window.widget()));
    until(
        [&]
        {
            return window.widget() == nullptr;
        });
}

void windowGeometryPersistence(GtkApplication *app)
{
    auto settle = []
    {
        const auto ready = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        until(
            [&]
            {
                return std::chrono::steady_clock::now() >= ready;
            });
    };
    auto close = [](cine::gtk::Window &window)
    {
        gtk_window_close(GTK_WINDOW(window.widget()));
        until(
            [&]
            {
                return window.widget() == nullptr;
            });
    };
    auto geometry = [](cine::gtk::Window &window)
    {
        cine::WindowGeometry bounds;
        gtk_window_get_size(GTK_WINDOW(window.widget()), &bounds.width, &bounds.height);
        return bounds;
    };
    cine::WindowGeometry normal;
    {
        cine::gtk::Window window(app);
        settle();
        until(
            [&]
            {
                return gtk_widget_get_mapped(window.widget());
            });
        const auto initial = geometry(window);
        gtk_window_resize(GTK_WINDOW(window.widget()), 960, 700);
        settle();
        const auto minimum = geometry(window);
        if (minimum.width != 1024 || minimum.height != 768)
            throw std::runtime_error("Unexpected minimum window size: " +
                                     std::to_string(minimum.width) + " × " +
                                     std::to_string(minimum.height));
        auto *monitor = gdk_display_get_monitor_at_window(
            gtk_widget_get_display(window.widget()), gtk_widget_get_window(window.widget()));
        GdkRectangle area;
        gdk_monitor_get_workarea(monitor, &area);
        const int width = std::min(area.width - 80, initial.width + 80);
        const int height = std::min(area.height - 80, initial.height + 40);
        gtk_window_resize(GTK_WINDOW(window.widget()), width, height);
        settle();
        until(
            [&]
            {
                return geometry(window).width == width && geometry(window).height == height;
            });
        normal = geometry(window);
        close(window);
    }
    {
        cine::gtk::Window window(app);
        settle();
        try
        {
            until(
                [&]
                {
                    return geometry(window).values() == normal.values();
                });
        }
        catch (...)
        {
            for (const auto &[key, value] : normal.values())
                std::cerr << key << ": expected " << value << ", restored "
                          << geometry(window).values().at(key) << '\n';
            throw;
        }
        gtk_window_maximize(GTK_WINDOW(window.widget()));
        settle();
        until(
            [&]
            {
                return gtk_window_is_maximized(GTK_WINDOW(window.widget()));
            });
        close(window);
    }
    cine::gtk::WorkspaceState saved;
    saved.load(cine::gtk::settingsPath());
    auto expected = normal;
    expected.maximized = true;
    if (saved.geometry.values() != expected.values())
        for (const auto &[key, value] : expected.values())
            std::cerr << key << ": expected " << value << ", saved "
                      << saved.geometry.values().at(key) << '\n';
    require(saved.geometry.values() == expected.values(),
        "Maximizing overwrote the normal window bounds");
    {
        cine::gtk::Window window(app);
        settle();
        until(
            [&]
            {
                return gtk_window_is_maximized(GTK_WINDOW(window.widget()));
            });
        gtk_window_unmaximize(GTK_WINDOW(window.widget()));
        settle();
        until(
            [&]
            {
                return !gtk_window_is_maximized(GTK_WINDOW(window.widget())) &&
                       geometry(window).values() == normal.values();
            });
        close(window);
    }
    saved.load(cine::gtk::settingsPath());
    saved.geometry.width = 32768;
    saved.geometry.height = 32768;
    saved.save(cine::gtk::settingsPath());
    {
        cine::gtk::Window window(app);
        settle();
        until(
            [&]
            {
                const auto bounds = geometry(window);
                auto *monitor =
                    gdk_display_get_monitor_at_window(gtk_widget_get_display(window.widget()),
                        gtk_widget_get_window(window.widget()));
                GdkRectangle area;
                gdk_monitor_get_workarea(monitor, &area);
                return bounds.width <= area.width && bounds.height <= area.height;
            });
        close(window);
    }
}

void singleInstance(const fs::path &directory, const std::string &executable)
{
    std::unique_ptr<cine::gtk::Window> window;
    const auto unref = [](auto *object) { g_object_unref(object); };
    std::unique_ptr<GtkApplication, decltype(unref)> app(cine::gtk::createApplication(window), unref);
    require(g_application_register(G_APPLICATION(app.get()), nullptr, nullptr) &&
        !g_application_get_is_remote(G_APPLICATION(app.get())), "Could not register the primary GTK instance");
    g_application_activate(G_APPLICATION(app.get()));
    require(window && window->widget(), "The primary GTK window did not open");
    auto *primary = window->widget();
    auto *view = named(primary, "media-queue");
    require(view, "The primary GTK queue did not open");
    auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(view));
    require(gtk_tree_model_iter_n_children(model, nullptr) == 0, "The primary GTK queue was not empty");

    const auto source = fs::u8path("тест input.y4m");
    fixture(directory / source);
    std::unique_ptr<GSubprocessLauncher, decltype(unref)> launcher(
        g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE), unref);
    g_subprocess_launcher_set_cwd(launcher.get(), directory.c_str());
    const auto launch = [&](const char *argument)
    {
        const char *arguments[] = {executable.c_str(), argument, nullptr};
        std::unique_ptr<GSubprocess, decltype(unref)> process(
            g_subprocess_launcher_spawnv(launcher.get(), arguments, nullptr), unref);
        require(bool(process), "Could not start another Cine Encoder process");
        int exitStatus = -1;
        // The callback runs on this test's main context.
        g_subprocess_wait_check_async(process.get(), nullptr,
            +[](GObject *child, GAsyncResult *result, gpointer status)
            {
                *static_cast<int *>(status) = g_subprocess_wait_check_finish(G_SUBPROCESS(child), result, nullptr);
            },
            &exitStatus);
        try
        {
            until([&] { return exitStatus != -1; });
        }
        catch (...)
        {
            g_subprocess_force_exit(process.get());
            while (exitStatus == -1)
                g_main_context_iteration(nullptr, true);
            throw;
        }
        require(exitStatus == 1, "The secondary GTK process failed");
        require(window->widget() == primary && g_list_length(gtk_application_get_windows(app.get())) == 1,
            "A second launch did not reuse the primary GTK window");
    };
    launch(nullptr);
    require(gtk_tree_model_iter_n_children(model, nullptr) == 0, "An empty launch changed the GTK queue");
    launch(source.c_str());
    require(gtk_tree_model_iter_n_children(model, nullptr) == 1, "The secondary launch did not add a file");
    gtk_window_close(GTK_WINDOW(primary));
    until([&] { return !window->widget(); });
}

void localizedWorkspace(std::string_view locale)
{
    struct Expectation
    {
        std::string_view locale;
        const char *search, *rateControl, *rateMode, *matrixChoice;
    };
    static constexpr Expectation expectations[] = {
        {"de_DE", "Voreinstellungen suchen", "Bitratensteuerung", "Modus der Bitratensteuerung",
            "BT.2020 (nicht konstante Luminanz)"},
        {"nl", "Voorinstellingen zoeken", "Bitratebeheer", "Modus voor bitratebeheer",
            "BT.2020 (niet-constante luminantie)"},
        {"ru_RU", "Поиск пресетов", "Управление битрейтом", "Режим управления битрейтом",
            "BT.2020 (непостоянная яркость)"},
        {"zh_CN", "搜索预设", "码率控制", "码率控制模式", "BT.2020（非恒定亮度）"},
        {"zh_TW", "Search presets", "Rate control", "Rate control mode", "BT.2020 non-constant"},
        {"zh_TW:ru_RU", "Поиск пресетов", "Управление битрейтом", "Режим управления битрейтом",
            "BT.2020 (непостоянная яркость)"},
        {"fr_FR", "Search presets", "Rate control", "Rate control mode", "BT.2020 non-constant"},
    };
    const auto expected = std::find_if(std::begin(expectations), std::end(expectations),
        [&](const auto &item) { return item.locale == locale; });
    require(expected != std::end(expectations), "Unexpected GTK test locale");
    cine::gtk::selectInterfaceLanguage();
    const auto unref = [](GtkApplication *app) { g_object_unref(app); };
    std::unique_ptr<GtkApplication, decltype(unref)> app(
        gtk_application_new("org.cineencoder.LocaleTest", G_APPLICATION_NON_UNIQUE), unref);
    require(g_application_register(G_APPLICATION(app.get()), nullptr, nullptr), "Could not register the GTK locale test");
    cine::gtk::Window window(app.get());
    auto *search = named(window.widget(), "preset-search");
    auto *sections = named(window.widget(), "settings-category");
    auto *rateMode = named(window.widget(), "rateMode");
    auto *toolbar = named(window.widget(), "queue-toolbar");
    require(search && sections && rateMode && toolbar, "Missing controls in the GTK locale test");
    auto *browseOutput = named(window.widget(), "browse-output-folder");
    require(browseOutput, "The output folder browse button is missing");
    require(g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(browseOutput)),
                cine::ui::tr("Browse for output folder")) == 0,
        "The output folder browse button did not apply the GTK locale");
    auto *browseTooltip = gtk_widget_get_tooltip_text(browseOutput);
    const bool localizedBrowseTooltip =
        g_strcmp0(browseTooltip, cine::ui::tr("Choose output folder (Ctrl+L)")) == 0;
    g_free(browseTooltip);
    require(localizedBrowseTooltip, "The output folder browse tooltip did not apply the GTK locale");
    require(g_strcmp0(gtk_entry_get_placeholder_text(GTK_ENTRY(search)), expected->search) == 0,
        "The preset search did not apply the GTK locale");
    auto *rateTab = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(sections), 1);
    require(rateTab && g_strcmp0(atk_object_get_name(gtk_widget_get_accessible(GTK_WIDGET(rateTab))),
                expected->rateControl) == 0, "The rate-control section did not apply the GTK locale");
    gtk_flow_box_select_child(GTK_FLOW_BOX(sections), rateTab);
    until([&] { return gtk_widget_get_mapped(rateMode); });
    auto *browserAdd = named(window.widget(), "media-browser-add");
    require(browserAdd && GTK_IS_BUTTON(browserAdd), "The Media Browser add button is missing");
    auto *addCaption = gtk_bin_get_child(GTK_BIN(browserAdd));
    auto *addStyle = gtk_widget_get_style_context(browserAdd);
    GtkBorder addPadding{};
    gtk_style_context_get_padding(addStyle, gtk_style_context_get_state(addStyle), &addPadding);
    require(GTK_IS_LABEL(addCaption) &&
            g_strcmp0(gtk_label_get_text(GTK_LABEL(addCaption)), cine::ui::tr("Add to Queue")) == 0 &&
            addPadding.left == 8 && addPadding.right == 8,
        "The localized Media Browser add button lost its caption or horizontal padding");
    auto *caption = g_object_get_data(G_OBJECT(rateMode), "field-caption");
    require(caption && g_strcmp0(gtk_label_get_text(GTK_LABEL(caption)), expected->rateMode) == 0,
        "The rate-control field did not apply the GTK locale");
    auto *matrix = named(window.widget(), "colorSpace");
    require(matrix && GTK_IS_COMBO_BOX_TEXT(matrix), "The color matrix selector is missing");
    auto *choices = GTK_COMBO_BOX(matrix);
    const int originalMatrix = gtk_combo_box_get_active(choices);
    require(gtk_combo_box_set_active_id(choices, "bt2020nc"), "The BT.2020 matrix identifier is missing");
    auto *matrixText = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(matrix));
    const bool matrixMatches = g_strcmp0(matrixText, expected->matrixChoice) == 0 &&
        g_strcmp0(gtk_combo_box_get_active_id(choices), "bt2020nc") == 0;
    g_free(matrixText);
    gtk_combo_box_set_active(choices, originalMatrix);
    require(matrixMatches, "The BT.2020 matrix lost its localized label or canonical setting value");
    auto *tracks = named(window.widget(), "source-tracks");
    require(tracks && GTK_IS_TREE_VIEW(tracks), "The source tracks table is missing");
    auto *trackView = GTK_TREE_VIEW(tracks);
    auto *trackModel = gtk_tree_view_get_model(trackView);
    auto *trackStore = GTK_LIST_STORE(trackModel);
    GtkTreeIter externalRow{};
    const auto externalSource = std::string(cine::ui::tr("External: ")) + "commentary.wav";
    gtk_list_store_insert_with_values(trackStore, &externalRow, -1,
        1, "Audio",          // Type
        2, externalSource.c_str(), // Source
        3, "PCM",            // Codec
        9, TRUE,             // IsExternal
        -1);
    auto *trackColumn = gtk_tree_view_get_column(trackView, 1);
    require(trackColumn, "The track description column is missing");
    gtk_tree_view_column_cell_set_cell_data(trackColumn, trackModel, &externalRow, FALSE, FALSE);
    GList *trackCells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(trackColumn));
    gchar *trackText = nullptr;
    if (trackCells)
        g_object_get(G_OBJECT(trackCells->data), "text", &trackText, nullptr);
    const bool externalSourceVisible = trackText && std::string_view(trackText).find(externalSource) != std::string_view::npos;
    g_free(trackText);
    g_list_free(trackCells);
    gtk_list_store_remove(trackStore, &externalRow);
    require(externalSourceVisible, "A localized external track lost its filename in the GTK row");
    int narrowWidth = 0, wideWidth = 0, narrowHeight = 0, wideHeight = 0;
    gtk_widget_get_preferred_width(toolbar, &narrowWidth, &wideWidth);
    gtk_widget_get_preferred_height_for_width(toolbar, narrowWidth, nullptr, &narrowHeight);
    gtk_widget_get_preferred_height_for_width(toolbar, wideWidth, nullptr, &wideHeight);
    require(narrowWidth < wideWidth && narrowHeight > wideHeight,
        "The localized GTK queue toolbar did not wrap its command groups at its minimum width");
    gtk_window_close(GTK_WINDOW(window.widget()));
    until([&] { return !window.widget(); });
}

static void compactWorkspace(GtkApplication *app)
{
    cine::gtk::Window window(app);
    auto *root = window.widget();
    auto *native = GTK_WINDOW(root);
    auto *exportButton = named(root, "compact-export");
    auto *browserButton = named(root, "compact-browsers");
    auto *queueButton = named(root, "compact-queue");
    auto *category = named(root, "settings-category");
    auto *path = named(root, "media-browser-path");
    auto *split = named(root, "settings-split");
    auto *start = named(root, "start-queue");
    require(exportButton && browserButton && queueButton && category && path && split && start,
        "Compact workspace navigation or panels are missing");
    auto *scroll = gtk_widget_get_ancestor(split, GTK_TYPE_SCROLLED_WINDOW);
    require(scroll, "The workspace has no scroll container");
    auto *exportPanel = gtk_paned_get_child2(GTK_PANED(split));
    const auto active = [](GtkWidget *button)
    {
        return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(button));
    };
    auto exportFocused = [&]
    {
        auto *focus = gtk_window_get_focus(native);
        return focus && gtk_widget_is_ancestor(focus, category);
    };
    gtk_widget_show_all(root);
    gtk_window_resize(native, 1300, 768);
    until([&]
        {
            int width, height;
            gtk_window_get_size(native, &width, &height);
            return width == 1300 && height == 768 && gtk_widget_get_mapped(category) &&
                   !gtk_widget_get_mapped(exportButton);
        });
    gtk_widget_grab_focus(GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(category), 0)));
    gtk_window_resize(native, 1099, 768);
    until([&]
        {
            return gtk_widget_get_mapped(exportButton) && active(exportButton) && exportFocused() &&
                   gtk_widget_get_parent(exportPanel) != split &&
                   gtk_widget_get_mapped(exportPanel) && gtk_widget_get_mapped(start) &&
                   !gtk_widget_get_mapped(path) &&
                   !gtk_widget_get_mapped(split);
        });
    gtk_window_resize(native, 1024, 768);
    until([&]
        {
            int width, height;
            gtk_window_get_size(native, &width, &height);
            return width == 1024 && height == 768;
        });
    gtk_button_clicked(GTK_BUTTON(browserButton));
    until([&] { return active(browserButton) && !active(exportButton) &&
                       gtk_window_get_focus(native) == path && gtk_widget_get_mapped(path) &&
                       !gtk_widget_get_mapped(exportPanel) && !gtk_widget_get_mapped(split); });
    gtk_button_clicked(GTK_BUTTON(exportButton));
    until([&] { return exportFocused() && gtk_widget_get_mapped(exportPanel) &&
                       !gtk_widget_get_mapped(path) && !gtk_widget_get_mapped(split); });
    gtk_button_clicked(GTK_BUTTON(queueButton));
    until([&] { return active(queueButton) && !active(browserButton) &&
                       gtk_widget_get_mapped(split) && !gtk_widget_get_mapped(path) &&
                       !gtk_widget_get_mapped(exportPanel) &&
                       gtk_window_get_focus(native) == named(root, "queue-add-files"); });
    gtk_button_clicked(GTK_BUTTON(exportButton));
    until([&] { return active(exportButton) && exportFocused(); });
    gtk_widget_grab_focus(exportButton);
    gtk_window_resize(native, 1300, 768);
    until([&] { return !gtk_widget_get_mapped(exportButton) && gtk_widget_get_parent(exportPanel) == split &&
                       gtk_widget_get_mapped(path) && gtk_widget_get_mapped(start) && exportFocused(); });
    gtk_widget_grab_focus(path);
    gtk_window_resize(native, 1024, 768);
    until([&] { return gtk_widget_get_mapped(browserButton) && active(browserButton) &&
                       gtk_window_get_focus(native) == path && !gtk_widget_get_mapped(exportPanel); });

    gtk_window_resize(native, 1300, 768);
    until([&] { return !gtk_widget_get_mapped(browserButton) && gtk_widget_get_mapped(start); });
    // Simulate a wider label or theme without relying on the host font metrics.
    gtk_widget_set_size_request(start, 550, -1);
    until([&] { return gtk_widget_get_mapped(browserButton) && gtk_widget_get_mapped(start); });
    gtk_widget_set_size_request(start, -1, -1);
    until([&] { return !gtk_widget_get_mapped(browserButton) && gtk_widget_get_mapped(start); });
}

void checkOutputNamingDialog(GtkApplication *app)
{
    enum class Action { Cancel, Save, Reopen, FailedSave };
    struct Check
    {
        GtkWindow *owner;
        Action action;
        bool passed = false;
        bool attempted = false;
    };
    const auto inspect = +[](gpointer data) -> gboolean
    {
        auto &check = *static_cast<Check *>(data);
        auto *windows = gtk_window_list_toplevels();
        for (auto *item = windows; item; item = item->next)
        {
            if (!GTK_IS_DIALOG(item->data) || gtk_window_get_transient_for(GTK_WINDOW(item->data)) != check.owner)
                continue;
            auto *dialog = GTK_WIDGET(item->data);
            auto *mode = named(dialog, "output-name-mode");
            auto *name = named(dialog, "output-custom-name");
            auto *suffixMode = named(dialog, "output-suffix-mode");
            auto *suffix = named(dialog, "output-custom-suffix");
            auto *fields = named(dialog, "output-suffix-fields");
            auto *preview = named(dialog, "output-naming-preview");
            auto *save = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
            if (check.action == Action::FailedSave && check.attempted)
            {
                check.passed = name && preview &&
                    g_strcmp0(gtk_entry_get_text(GTK_ENTRY(name)), "clip") == 0 &&
                    gtk_style_context_has_class(gtk_widget_get_style_context(preview), GTK_STYLE_CLASS_ERROR);
            }
            else if (check.action == Action::Reopen)
            {
                check.passed = mode && name && suffixMode && suffix &&
                    gtk_combo_box_get_active(GTK_COMBO_BOX(mode)) == 1 &&
                    gtk_combo_box_get_active(GTK_COMBO_BOX(suffixMode)) == 0 &&
                    g_strcmp0(gtk_entry_get_text(GTK_ENTRY(name)), "clip") == 0 &&
                    g_strcmp0(gtk_entry_get_text(GTK_ENTRY(suffix)), "_custom") == 0;
            }
            else if (mode && name && suffixMode && suffix && fields && save && preview)
            {
                gtk_combo_box_set_active(GTK_COMBO_BOX(mode), 1);
                auto *focus = gtk_window_get_focus(GTK_WINDOW(dialog));
                const bool focused = focus && (focus == mode || gtk_widget_is_ancestor(focus, mode));
                const bool defaultName = g_strcmp0(gtk_entry_get_text(GTK_ENTRY(name)), "output") == 0;
                gtk_entry_set_text(GTK_ENTRY(name), "../bad");
                const bool rejected = !gtk_widget_get_sensitive(save) &&
                    gtk_style_context_has_class(gtk_widget_get_style_context(preview), GTK_STYLE_CLASS_ERROR);
                gtk_entry_set_text(GTK_ENTRY(name), "clip");
                gtk_entry_set_text(GTK_ENTRY(suffix), "_custom");
                gtk_combo_box_set_active(GTK_COMBO_BOX(suffixMode), 1);
                auto *format = gtk_stack_get_visible_child(GTK_STACK(fields));
                const bool formatted = GTK_IS_ENTRY(format) && !gtk_widget_get_sensitive(format) &&
                    g_strcmp0(gtk_entry_get_text(GTK_ENTRY(format)), "_hhmmss_MMddyyyy") == 0;
                gtk_combo_box_set_active(GTK_COMBO_BOX(suffixMode), 0);
                check.passed = focused && defaultName && rejected && formatted &&
                    gtk_stack_get_visible_child(GTK_STACK(fields)) == suffix &&
                    g_strcmp0(gtk_entry_get_text(GTK_ENTRY(suffix)), "_custom") == 0 &&
                    gtk_widget_get_sensitive(save) &&
                    std::string_view(gtk_label_get_text(GTK_LABEL(preview))).find("clip_custom.") !=
                        std::string_view::npos;
            }
            if (check.action == Action::FailedSave && !check.attempted && check.passed)
            {
                check.attempted = true;
                check.passed = false;
                gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
                g_list_free(windows);
                return G_SOURCE_CONTINUE;
            }
            gtk_dialog_response(GTK_DIALOG(dialog),
                check.action == Action::Save && check.passed ? GTK_RESPONSE_ACCEPT : GTK_RESPONSE_CANCEL);
            break;
        }
        g_list_free(windows);
        return G_SOURCE_REMOVE;
    };
    const auto run = [&](cine::gtk::Window &window, Action action)
    {
        auto *menu = named(window.widget(), "app-settings");
        require(menu && GTK_IS_MENU_ITEM(menu), "Settings command is missing");
        auto *file = gtk_widget_get_parent(menu);
        require(GTK_IS_MENU(file), "Settings command is outside a menu");
        auto *fileHeading = gtk_menu_get_attach_widget(GTK_MENU(file));
        auto *items = gtk_container_get_children(GTK_CONTAINER(file));
        auto *position = g_list_find(items, menu);
        const bool placement = GTK_IS_MENU_ITEM(fileHeading) &&
            g_strcmp0(gtk_menu_item_get_label(GTK_MENU_ITEM(fileHeading)), cine::ui::tr("File")) == 0 &&
            position && position->prev && GTK_IS_SEPARATOR_MENU_ITEM(position->prev->data) &&
            position->next && GTK_IS_MENU_ITEM(position->next->data) &&
            g_strcmp0(gtk_menu_item_get_label(GTK_MENU_ITEM(position->next->data)), cine::ui::tr("Exit")) == 0;
        g_list_free(items);
        require(placement, "File > Settings should be between the separator and Exit");
        Check check{GTK_WINDOW(window.widget()), action};
        const auto idle = g_idle_add(inspect, &check);
        bool activated = true;
        if (action == Action::Cancel)
            activated = gtk_accel_groups_activate(G_OBJECT(window.widget()), GDK_KEY_comma, GDK_CONTROL_MASK);
        else
            gtk_menu_item_activate(GTK_MENU_ITEM(menu));
        if (g_main_context_find_source_by_id(nullptr, idle))
            g_source_remove(idle);
        require(activated, "Ctrl+, did not activate the Settings command");
        return check.passed;
    };
    const auto path = fs::u8path(cine::gtk::settingsPath()).parent_path() / "output-naming.xml";
    {
        cine::gtk::Window window(app);
        require(run(window, Action::Cancel), "Settings did not validate names or preserve the manual suffix");
        require(!fs::exists(path), "Cancel saved output naming settings");
        fs::create_directories(path);
        require(run(window, Action::FailedSave) && fs::is_directory(path),
            "A failed Settings save did not keep the draft and show the error");
        fs::remove(path);
        require(run(window, Action::Save) && fs::exists(path), "Save did not write output naming settings");
    }
    {
        cine::gtk::Window window(app);
        require(run(window, Action::Reopen), "Settings did not restore the saved name and suffix");
    }
    fs::remove(path);
}

int main(int argc, char **argv)
{
    const bool compactOnly = argc == 2 && std::string_view(argv[1]) == "--compact-workspace";
    const bool outputNamingOnly = argc == 2 && std::string_view(argv[1]) == "--output-naming";
    const std::string singleInstanceExecutable =
        argc == 3 && std::string_view(argv[1]) == "--single-instance" ? argv[2] : "";
    const std::string testLocale = argc == 3 && std::string_view(argv[1]) == "--locale" ? argv[2] : "";
    gchar *temp = g_dir_make_tmp("cine-gtk-test-XXXXXX", nullptr);
    if (!temp)
        return 1;
    const fs::path directory(temp);
    g_free(temp);
    // Isolate settings before GLib first caches the user config directory.
    g_setenv("XDG_CONFIG_HOME", directory.c_str(), true);
    if (!gtk_init_check(&argc, &argv))
    {
        fs::remove_all(directory);
        std::cout << "SKIP: no GTK display\n";
        return 77;
    }
    if (!singleInstanceExecutable.empty() || !testLocale.empty())
    {
        int result = 0;
        try
        {
            if (testLocale.empty())
                singleInstance(directory, singleInstanceExecutable);
            else
                localizedWorkspace(testLocale);
        }
        catch (const std::exception &error)
        {
            std::cerr << error.what() << '\n';
            result = 1;
        }
        fs::remove_all(directory);
        return result;
    }
    auto *app = gtk_application_new("org.cineencoder.FrontendTest", G_APPLICATION_NON_UNIQUE);
    g_application_register(G_APPLICATION(app), nullptr, nullptr);
    int result = 0;
    try
    {
        if (compactOnly || outputNamingOnly)
        {
            if (compactOnly)
                compactWorkspace(app);
            else
                checkOutputNamingDialog(app);
            g_object_unref(app);
            fs::remove_all(directory);
            return 0;
        }
        require(cine::encoderAvailable("libx264"), "GTK test needs libx264");
        initialPresetSelection(app);
        encodingChoices(app);
        cine::gtk::Settings settings;
        settings.rateMode = "bitrate";
        settings.bitrate = 0.2;
        settings.twoPass = true;
        settings.speed = "ultrafast";
        settings.videoOptions = "threads=1";
        settings.save(cine::gtk::settingsPath());
        settings.save(cine::gtk::presetsPath(), "Queue Test");
        const auto first = directory / fs::u8path("тест input.y4m"),
                   second = directory / "second.y4m";
        fixture(first);
        fixture(second);
        // A pre-existing destination must survive a complete queued encode.
        const auto existing = directory / fs::u8path("тест input_encoded.mkv");
        {
            std::ofstream file(existing);
            file << "must survive";
        }
        {
            // These settings are local to this process, independent of the
            // desktop's chosen button layout and the CI runner's defaults.
            auto *desktopSettings = gtk_settings_get_default();
            gchar *themeName = nullptr;
            gboolean originalDarkPreference = false;
            g_object_get(desktopSettings, "gtk-theme-name", &themeName,
                "gtk-application-prefer-dark-theme", &originalDarkPreference, nullptr);
            const std::string originalTheme = themeName ? themeName : "Adwaita";
            g_free(themeName);
            g_object_set(desktopSettings, "gtk-decoration-layout", "close:minimize,maximize",
                "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", FALSE, nullptr);
            cine::gtk::Window window(app);
            auto *titlebar = gtk_window_get_titlebar(GTK_WINDOW(window.widget()));
            require(titlebar && GTK_IS_HEADER_BAR(titlebar), "Client-side titlebar missing");
            auto *mainMenu = named(titlebar, "main-menu");
            require(mainMenu && GTK_IS_MENU_BAR(mainMenu), "The main menu is missing from the titlebar");
            const auto checkMenuBorder = [&]
            {
                GtkBorder titlebarBorder{}, menuBorder{};
                gtk_style_context_get_border(gtk_widget_get_style_context(titlebar),
                    GTK_STATE_FLAG_NORMAL, &titlebarBorder);
                gtk_style_context_get_border(gtk_widget_get_style_context(mainMenu),
                    GTK_STATE_FLAG_NORMAL, &menuBorder);
                require(titlebarBorder.bottom == 1 && menuBorder.bottom == 0,
                    "The window titlebar lost its separator or the main menu gained a bottom border");
            };
            until(
                [&]
                {
                    return captionButton(titlebar, "minimize") &&
                           captionButton(titlebar, "maximize") && captionButton(titlebar, "close");
                });
            auto captionX = [&](const char *action)
            {
                auto *button = captionButton(titlebar, action);
                if (!button)
                    return -1;
                gint x = -1, y = -1;
                gtk_widget_translate_coordinates(button, titlebar, 0, 0, &x, &y);
                return x;
            };
            until(
                [&]
                {
                    return captionX("close") >= 0 && captionX("close") < captionX("minimize") &&
                           captionX("minimize") < captionX("maximize");
                });
            g_object_set(
                desktopSettings, "gtk-decoration-layout", ":minimize,maximize,close", nullptr);
            until(
                [&]
                {
                    return captionX("minimize") >= 0 &&
                           captionX("minimize") < captionX("maximize") &&
                           captionX("maximize") < captionX("close");
                });
            auto themeMatches = [&](bool dark)
            {
                auto brightness = [](const GdkRGBA &color)
                {
                    return (color.red + color.green + color.blue) / 3;
                };
                for (auto *widget :
                    {window.widget(), titlebar, named(window.widget(), "media-queue")})
                {
                    GdkRGBA *background = nullptr;
                    gtk_style_context_get(gtk_widget_get_style_context(widget),
                        GTK_STATE_FLAG_NORMAL, "background-color", &background, nullptr);
                    require(background, "Missing workspace background");
                    const double value = brightness(*background);
                    gdk_rgba_free(background);
                    if (dark ? value > 0.3 : value < 0.7)
                        return false;
                }
                GdkRGBA text;
                gtk_style_context_get_color(
                    gtk_widget_get_style_context(named(window.widget(), "media-queue")),
                    GTK_STATE_FLAG_NORMAL, &text);
                return dark ? brightness(text) > 0.6 : brightness(text) < 0.4;
            };
            // A light desktop must stay light when the application starts.
            until(
                [&]
                {
                    return themeMatches(false);
                });
            // Exercise the workspace's real media and preset browsers.
            auto *browserPath = named(window.widget(), "media-browser-path");
            auto *browser = named(window.widget(), "media-browser");
            auto *presets = named(window.widget(), "preset-browser");
            auto *search = named(window.widget(), "preset-search");
            require(browserPath && browser && presets && search, "Workspace browsers missing");
            const auto checkPresetGroup = [&](const char *group, const char *id, const char *query)
            {
                gtk_entry_set_text(GTK_ENTRY(search), query);
                g_signal_emit_by_name(search, "search-changed");
                struct Match
                {
                    const char *group;
                    const char *id;
                    bool found = false;
                } match{group, id};
                gtk_tree_model_foreach(gtk_tree_view_get_model(GTK_TREE_VIEW(presets)),
                    +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *row, gpointer data) -> gboolean
                    {
                        auto &match = *static_cast<Match *>(data);
                        GtkTreeIter parent;
                        if (presetId(model, row) != match.id || !gtk_tree_model_iter_parent(model, &parent, row))
                            return false;
                        gchar *title = nullptr;
                        gtk_tree_model_get(model, &parent, 0, &title, -1);
                        match.found = g_strcmp0(title, match.group) == 0;
                        g_free(title);
                        return true;
                    }, &match);
                require(match.found, "Preset search did not find the preset in its expected group");
            };
            checkPresetGroup("Broadcast & Production", "system:XAVC 4:2:2", "Broadcast & Production");
            checkPresetGroup("Broadcast & Production", "system:XAVC 4:2:2", "  broadcast   XAVC ");
            checkPresetGroup("Stream Copy", "system:Source", "stream-copy");
            checkPresetGroup("Audio Only", "system:WAV PCM 16-bit", "audio-only .wav");
            checkPresetGroup("Audio Only", "system:FLAC Lossless", "audio only flac");
            checkPresetGroup("Audio Only", "system:AAC 192 kbps", "audio only .m4a");
            gtk_entry_set_text(GTK_ENTRY(search), "");
            g_signal_emit_by_name(search, "search-changed");
            const auto iconsFolder = directory / "media-icons";
            fs::create_directories(iconsFolder / "Clips");
            for (const auto *name : {"Interview.mp4", "Narration.wav", "Notes.txt"})
                std::ofstream{iconsFolder / name};
            gtk_entry_set_text(GTK_ENTRY(browserPath), iconsFolder.u8string().c_str());
            g_signal_emit_by_name(browserPath, "activate");
            auto *openFolder = named(window.widget(), "media-open-current-folder");
            auto *browseFolder = named(window.widget(), "media-browse-folder");
            require(openFolder && browseFolder && gtk_widget_is_sensitive(openFolder),
                "The Media Browser is missing one of its folder actions");
            GIcon *openIcon = nullptr;
            const gchar *browseIcon = nullptr;
            gtk_image_get_gicon(GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(openFolder))), &openIcon, nullptr);
            gtk_image_get_icon_name(GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(browseFolder))), &browseIcon, nullptr);
            const auto *openNames = G_IS_THEMED_ICON(openIcon) ? g_themed_icon_get_names(G_THEMED_ICON(openIcon)) : nullptr;
            require(openNames && openNames[0] && g_strcmp0(openNames[0], "folder-open-symbolic") == 0 &&
                    g_strv_contains(openNames, "go-next-symbolic") &&
                    g_strcmp0(browseIcon, "folder-symbolic") == 0,
                "The Media Browser folder actions lost their distinct icons");
            auto *iconsModel = gtk_tree_view_get_model(GTK_TREE_VIEW(browser));
            GtkTreeIter iconRow;
            std::vector<std::string> icons;
            if (gtk_tree_model_get_iter_first(iconsModel, &iconRow))
                do
                {
                    gchar *icon = nullptr;
                    gtk_tree_model_get(iconsModel, &iconRow, 0, &icon, -1);
                    icons.emplace_back(icon ? icon : "");
                    g_free(icon);
                } while (gtk_tree_model_iter_next(iconsModel, &iconRow));
            require(icons == std::vector<std::string>{"folder-symbolic", "video-x-generic-symbolic",
                                 "audio-x-generic-symbolic", "text-x-generic-symbolic"},
                "Media Browser did not distinguish folder, video, audio and document icons");
            gtk_entry_set_text(GTK_ENTRY(browserPath), directory.u8string().c_str());
            g_signal_emit_by_name(browserPath, "activate");
            auto *browserModel = gtk_tree_view_get_model(GTK_TREE_VIEW(browser));
            GtkTreeIter fileIter;
            bool foundSource = false;
            if (gtk_tree_model_get_iter_first(browserModel, &fileIter))
                do
                {
                    gchar *path = nullptr;
                    gtk_tree_model_get(browserModel, &fileIter, 2, &path, -1);
                    foundSource = path && std::string(path) == first.u8string();
                    g_free(path);
                    if (foundSource)
                    {
                        auto *row = gtk_tree_model_get_path(browserModel, &fileIter);
                        gtk_tree_selection_select_iter(
                            gtk_tree_view_get_selection(GTK_TREE_VIEW(browser)), &fileIter);
                        gtk_tree_view_row_activated(GTK_TREE_VIEW(browser), row,
                            gtk_tree_view_get_column(GTK_TREE_VIEW(browser), 0));
                        gtk_tree_path_free(row);
                        break;
                    }
                } while (gtk_tree_model_iter_next(browserModel, &fileIter));
            require(foundSource, "Media browser did not show the source folder");
            // A single selection must apply NVENC, rather than leave a software
            // codec active until an additional double-click or Apply action.
            gtk_entry_set_text(GTK_ENTRY(search), "NVENC H.265/HEVC 4:2:0 10 bit");
            g_signal_emit_by_name(search, "search-changed");
            auto *hardwareModel = gtk_tree_view_get_model(GTK_TREE_VIEW(presets));

            struct HardwarePreset
            {
                GtkTreeIter iter{};
                int codec = -1;
            } hardware;

            gtk_tree_model_foreach(
                hardwareModel,
                +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter,
                     gpointer data) -> gboolean
                {
                    gint codec = -1;
                    gtk_tree_model_get(model, iter, 2, &codec, -1);
                    if (codec < 0 || cine::codecs().at(codec).video.codec != "hevc_nvenc")
                        return false;
                    auto &found = *static_cast<HardwarePreset *>(data);
                    found.iter = *iter;
                    found.codec = codec;
                    return true;
                },
                &hardware);
            require(hardware.codec >= 0, "NVENC preset missing from browser");
            gtk_tree_selection_select_iter(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(presets)), &hardware.iter);
            require(gtk_combo_box_get_active(GTK_COMBO_BOX(named(window.widget(), "codec"))) ==
                        hardware.codec,
                "Selecting NVENC left a software encoder active");
            gtk_entry_set_text(GTK_ENTRY(search), "Queue Test");
            g_signal_emit_by_name(search, "search-changed");
            auto *presetModel = gtk_tree_view_get_model(GTK_TREE_VIEW(presets));
            GtkTreeIter userGroup, saved;
            require(gtk_tree_model_get_iter_first(presetModel, &userGroup) &&
                        gtk_tree_model_iter_children(presetModel, &saved, &userGroup),
                "Saved XML preset missing from browser");
            gtk_tree_selection_select_iter(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(presets)), &saved);
            auto *savedPath = gtk_tree_model_get_path(presetModel, &saved);
            gtk_tree_view_row_activated(GTK_TREE_VIEW(presets), savedPath,
                gtk_tree_view_get_column(GTK_TREE_VIEW(presets), 0));
            gtk_tree_path_free(savedPath);
            gtk_entry_set_text(GTK_ENTRY(search), "");
            g_signal_emit_by_name(search, "search-changed");
            const auto unreadable = directory / "unreadable.y4m";
            std::ofstream(unreadable) << "invalid media";
            window.addFiles({first.u8string(), second.u8string(), unreadable.u8string(),
                first.u8string()});
            auto *queue = named(window.widget(), "media-queue");
            require(queue, "Queue missing");
            auto *model = gtk_tree_view_get_model(GTK_TREE_VIEW(queue));
            auto *status = named(window.widget(), "queue-status");
            require(status && std::string(gtk_label_get_text(GTK_LABEL(status))) ==
                        "Skipped 1 file already in the queue" &&
                        gtk_tree_model_iter_n_children(model, nullptr) == 3,
                "Duplicate source did not produce the expected queue feedback");
            auto states = [&]
            {
                std::vector<std::string> values;
                GtkTreeIter iter;
                if (gtk_tree_model_get_iter_first(model, &iter))
                    do
                    {
                        gchar *text = nullptr;
                        gtk_tree_model_get(model, &iter, 3, &text, -1);
                        values.emplace_back(text);
                        g_free(text);
                    } while (gtk_tree_model_iter_next(model, &iter));
                return values;
            };
            auto progress = [&]
            {
                std::vector<int> values;
                GtkTreeIter iter;
                if (gtk_tree_model_get_iter_first(model, &iter))
                    do
                    {
                        gint value = 0;
                        gtk_tree_model_get(model, &iter, 7, &value, -1);
                        values.push_back(value);
                    } while (gtk_tree_model_iter_next(model, &iter));
                return values;
            };
            until(
                [&]
                {
                    return states() == std::vector<std::string>{"Ready", "Ready", "Unreadable"};
                });
            auto *start = named(window.widget(), "start-queue"),
                 *pause = named(window.widget(), "pause-queue");
            require(start && pause, "Queue controls missing");
            auto *findUnreadable = named(window.widget(), "select-unreadable-source");
            auto *removeSource = named(window.widget(), "remove-source");
            auto *tabs = named(window.widget(), "main-tabs");
            require(findUnreadable && removeSource && tabs, "Queue recovery controls missing");
            require(!gtk_widget_get_sensitive(start) && gtk_widget_get_sensitive(findUnreadable),
                "Unreadable source did not block Start or enable selection");
            auto *reviewSource = named(window.widget(), "queue-edit-tracks");
            require(reviewSource && gtk_widget_get_visible(reviewSource) &&
                        g_strcmp0(gtk_button_get_label(GTK_BUTTON(reviewSource)), "Review source") == 0,
                "The unreadable source did not offer an inline review action");
            gtk_button_clicked(GTK_BUTTON(reviewSource));
            GtkTreeIter unreadableRow;
            require(gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(queue)),
                        nullptr, &unreadableRow) &&
                        gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)) == 1,
                "Selecting the unreadable source did not open its Source tab");
            auto *unreadablePath = gtk_tree_model_get_path(model, &unreadableRow);
            const int unreadableIndex = gtk_tree_path_get_indices(unreadablePath)[0];
            gtk_tree_path_free(unreadablePath);
            require(unreadableIndex == 2 && gtk_widget_get_sensitive(removeSource),
                "The unreadable queue row was not selected for removal");
            auto *preservedPath = gtk_tree_path_new_first();
            auto *preservedRow = gtk_tree_row_reference_new(model, preservedPath);
            gtk_tree_path_free(preservedPath);
            gtk_menu_item_activate(GTK_MENU_ITEM(removeSource));
            const bool remainingRowPreserved = gtk_tree_row_reference_valid(preservedRow);
            gtk_tree_row_reference_free(preservedRow);
            require(remainingRowPreserved, "Deleting a source recreated the remaining queue rows");
            require(states() == std::vector<std::string>{"Ready", "Ready"} &&
                        !gtk_widget_get_sensitive(findUnreadable),
                "Removing the unreadable source did not preserve the ready jobs");
            auto *firstQueuePath = gtk_tree_path_new_from_indices(0, -1);
            gtk_tree_view_set_cursor(GTK_TREE_VIEW(queue), firstQueuePath, nullptr, false);
            auto *movingRow = gtk_tree_row_reference_new(model, firstQueuePath);
            gtk_tree_path_free(firstQueuePath);
            auto *moveDown = named(window.widget(), "queue-move-down");
            require(moveDown && gtk_widget_get_sensitive(moveDown),
                "Move down is unavailable for the first job");
            gtk_widget_grab_focus(moveDown);
            gtk_button_clicked(GTK_BUTTON(moveDown));
            auto *movedPath = gtk_tree_row_reference_get_path(movingRow);
            const bool movedInPlace = movedPath && gtk_tree_path_get_indices(movedPath)[0] == 1;
            if (movedPath)
                gtk_tree_path_free(movedPath);
            gtk_tree_row_reference_free(movingRow);
            require(movedInPlace, "Reordering recreated the queue row");
            require(!gtk_widget_get_sensitive(moveDown) &&
                        gtk_window_get_focus(GTK_WINDOW(window.widget())) == queue,
                "Moving to the end of the queue did not return focus to the list");
            auto *moveUp = named(window.widget(), "queue-move-up");
            require(moveUp && gtk_widget_get_sensitive(moveUp),
                "Move up is unavailable for the last job");
            gtk_button_clicked(GTK_BUTTON(moveUp));
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 0);
            require(g_strcmp0(gtk_button_get_label(GTK_BUTTON(start)), "Start queue") == 0 &&
                        gtk_widget_get_sensitive(start),
                "Ready sources did not enable Start queue");
            auto *outputDirectory = named(window.widget(), "output-directory");
            auto *outputHint = named(window.widget(), "output-folder-hint");
            auto *resetFolder = named(window.widget(), "reset-output-folder");
            require(outputDirectory && outputHint && resetFolder, "Output directory controls are missing");
            const std::string previousFolder = gtk_entry_get_text(GTK_ENTRY(outputDirectory));
            auto *anchorPath = gtk_tree_path_new_first();
            auto *anchor = gtk_tree_row_reference_new(model, anchorPath);
            gtk_tree_path_free(anchorPath);
            const auto invalidFolder = (directory / "missing-output-folder").u8string();
            gtk_entry_set_text(GTK_ENTRY(outputDirectory), invalidFolder.c_str());
            g_signal_emit_by_name(outputDirectory, "activate");
            require(gtk_widget_get_visible(outputHint) &&
                        std::string(gtk_label_get_text(GTK_LABEL(outputHint))).find("does not exist") !=
                            std::string::npos,
                "Enter did not explain why the output directory was missing");
            fs::create_directory(fs::u8path(invalidFolder));
            g_signal_emit_by_name(outputDirectory, "activate");
            require(!gtk_widget_get_visible(outputHint),
                "Enter did not recheck the same path after the folder was created");
            fs::remove(fs::u8path(invalidFolder));
            gtk_entry_set_text(GTK_ENTRY(outputDirectory), first.u8string().c_str());
            g_signal_emit_by_name(outputDirectory, "activate");
            require(gtk_widget_get_visible(outputHint) &&
                        std::string(gtk_label_get_text(GTK_LABEL(outputHint))).find("points to a file") !=
                            std::string::npos,
                "Enter did not explain that the output path was a file");
            gtk_button_clicked(GTK_BUTTON(start));
            gint pathSelectionStart = -1, pathSelectionEnd = -1;
            require(gtk_window_get_focus(GTK_WINDOW(window.widget())) == outputDirectory &&
                        gtk_editable_get_selection_bounds(GTK_EDITABLE(outputDirectory),
                            &pathSelectionStart, &pathSelectionEnd) &&
                        pathSelectionStart == 0 &&
                        pathSelectionEnd == gtk_entry_get_text_length(GTK_ENTRY(outputDirectory)) &&
                        states() == std::vector<std::string>{"Ready", "Ready"},
                "Starting with an invalid output folder did not select the path for replacement");
            require(gtk_widget_get_sensitive(resetFolder), "A custom output folder did not enable reset");
            gtk_button_clicked(GTK_BUTTON(resetFolder));
            require(gtk_entry_get_text_length(GTK_ENTRY(outputDirectory)) == 0 &&
                        !gtk_widget_get_sensitive(resetFolder) && !gtk_widget_get_visible(outputHint) &&
                        gtk_window_get_focus(GTK_WINDOW(window.widget())) == outputDirectory,
                "Reset did not restore source folders, clear the error and return focus");
            gtk_entry_set_text(GTK_ENTRY(outputDirectory), previousFolder.c_str());
            g_signal_emit_by_name(outputDirectory, "activate");
            require(!gtk_widget_get_visible(outputHint), "Enter did not apply the corrected output directory");
            const bool sameQueueRows = gtk_tree_row_reference_valid(anchor);
            gtk_tree_row_reference_free(anchor);
            require(sameQueueRows, "Changing the output folder rebuilt the queue rows");
            GtkTreeIter sourceRow;
            gtk_tree_model_get_iter_first(model, &sourceRow);
            gchar *format = nullptr;
            gtk_tree_model_get(model, &sourceRow, 6, &format, -1);
            const bool sourceFormat = std::string(format) == "Raw video 4:2:0 8 bit";
            g_free(format);
            require(sourceFormat, "Queue format shows output settings instead of source video");
            require(gtk_tree_view_get_n_columns(GTK_TREE_VIEW(queue)) == 2,
                "Queue source, metadata and destination should share one column");
            auto *statusColumn = gtk_tree_view_get_column(GTK_TREE_VIEW(queue), 1);
            GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(statusColumn));
            const bool hasProgress = g_list_length(cells) == 3 &&
                GTK_IS_CELL_RENDERER_TEXT(g_list_nth_data(cells, 0)) &&
                GTK_IS_CELL_RENDERER_PROGRESS(g_list_nth_data(cells, 1)) &&
                GTK_IS_CELL_RENDERER_TEXT(g_list_nth_data(cells, 2));
            auto *progressRenderer = hasProgress ? GTK_CELL_RENDERER(g_list_nth_data(cells, 1)) : nullptr;
            g_list_free(cells);
            gboolean readyBarVisible = TRUE;
            gtk_tree_model_get(model, &sourceRow, 12, &readyBarVisible, -1);
            require(hasProgress && !readyBarVisible && progress() == std::vector<int>{0, 0},
                "Queue status layout is incomplete or a ready row displays a progress bar");
            auto control = [&](const char *name)
            {
                auto *widget = named(window.widget(), name);
                require(widget, name);
                return widget;
            };
            auto *settingsTabs = GTK_FLOW_BOX(control("settings-category"));
            auto *sourceTracks = GTK_TREE_VIEW(control("source-tracks"));
            auto *sourceName = GTK_LABEL(control("track-source-name"));
            auto *copySource = control("copy-source-path");
            const auto sourceFile = first.filename().u8string();
            const auto sourcePath = first.u8string();
            require(std::string(gtk_label_get_text(sourceName)).rfind(sourceFile + "\n", 0) == 0 &&
                        gtk_widget_get_sensitive(copySource),
                "Source tab did not identify the selected file or enable copying its path");
            gtk_button_clicked(GTK_BUTTON(copySource));
            auto *clipboard = gtk_widget_get_clipboard(window.widget(), GDK_SELECTION_CLIPBOARD);
            auto *copied = gtk_clipboard_wait_for_text(clipboard);
            const bool copiedSourcePath = copied && sourcePath == copied;
            g_free(copied);
            require(copiedSourcePath && g_strcmp0(
                        gtk_label_get_text(GTK_LABEL(control("queue-status"))), "Source path copied") == 0,
                "Copy source path did not copy the full path and confirm the action");
            auto *trackPath = gtk_tree_path_new_first();
            auto *trackRow = gtk_tree_row_reference_new(gtk_tree_view_get_model(sourceTracks), trackPath);
            gtk_tree_path_free(trackPath);
            auto *useCells = gtk_cell_layout_get_cells(
                GTK_CELL_LAYOUT(gtk_tree_view_get_column(sourceTracks, 0)));
            auto *useToggle = GTK_CELL_RENDERER_TOGGLE(useCells->data);
            g_list_free(useCells);
            const std::string beforeToggle =
                gtk_label_get_text(GTK_LABEL(control("source-tracks-summary")));
            g_signal_emit_by_name(useToggle, "toggled", "0");
            const bool preservedTrackRow = gtk_tree_row_reference_valid(trackRow);
            gtk_tree_row_reference_free(trackRow);
            require(preservedTrackRow && beforeToggle !=
                        gtk_label_get_text(GTK_LABEL(control("source-tracks-summary"))),
                "Toggling a track recreated its row or left the export summary stale");
            auto *editBlockedTracks = control("queue-edit-tracks");
            require(gtk_widget_get_visible(editBlockedTracks) && !gtk_widget_get_sensitive(start),
                "The blocked queue did not offer to edit the disabled track");
            auto *otherJob = gtk_tree_path_new_from_indices(1, -1);
            gtk_tree_view_set_cursor(GTK_TREE_VIEW(queue), otherJob, nullptr, false);
            gtk_tree_path_free(otherJob);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 0);
            gtk_button_clicked(GTK_BUTTON(editBlockedTracks));
            require(gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)) == 1 &&
                        sourceFile == gtk_label_get_text(sourceName),
                "Edit tracks did not open the source that blocks the queue");
            g_signal_emit_by_name(useToggle, "toggled", "0");
            require(!gtk_widget_get_visible(editBlockedTracks) && gtk_widget_get_sensitive(start),
                "Restoring the track did not clear the recovery action");
            auto *settingsPages = GTK_NOTEBOOK(control("export-settings"));
            auto selectSettingsTab = [&](int page)
            {
                auto *tab = gtk_flow_box_get_child_at_index(settingsTabs, page);
                require(tab, "Missing export settings tab");
                g_signal_emit_by_name(tab, "activate");
                require(gtk_flow_box_child_is_selected(tab) &&
                            gtk_notebook_get_current_page(settingsPages) == page,
                    "Export settings tab did not display its page");
            };
            require(gtk_flow_box_child_is_selected(gtk_flow_box_get_child_at_index(settingsTabs, 0)),
                "Video settings tab was not initially selected");
            for (int page = 1; page < gtk_notebook_get_n_pages(settingsPages); ++page)
                selectSettingsTab(page);
            selectSettingsTab(0);
            GtkAllocation firstTab, lastTab;
            gtk_widget_get_allocation(
                GTK_WIDGET(gtk_flow_box_get_child_at_index(settingsTabs, 0)), &firstTab);
            gtk_widget_get_allocation(GTK_WIDGET(gtk_flow_box_get_child_at_index(
                                          settingsTabs, gtk_notebook_get_n_pages(settingsPages) - 1)),
                &lastTab);
            require(lastTab.y > firstTab.y, "Export settings tabs did not wrap");
            auto *errorBanner = control("error-banner"), *errorMessage = control("error-message");
            require(
                !gtk_widget_get_visible(errorBanner), "Error banner is visible before an error");
            auto selectRow = [&](int row)
            {
                auto *path = gtk_tree_path_new_from_indices(row, -1);
                gtk_tree_selection_select_path(
                    gtk_tree_view_get_selection(GTK_TREE_VIEW(queue)), path);
                gtk_tree_path_free(path);
            };
            auto position = [&](const char *text)
            {
                gtk_entry_set_text(GTK_ENTRY(control("split-position")), text);
                gtk_spin_button_update(GTK_SPIN_BUTTON(control("split-position")));
            };
            // A range is per file; editing another row must not reuse its boundaries.
            position("00:00:01.000");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-start")));
            position("00:00:02.600");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-end")));
            gtk_button_clicked(GTK_BUTTON(control("source-previous")));
            require(std::abs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(control("split-position"))) -
                             2.56) < 0.0001,
                "Frame step failed");
            selectRow(1);
            require(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(control("split-enabled"))),
                "Range leaked to another input");
            position("0.4");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-start")));
            position("1.2");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-end")));
            gtk_button_clicked(GTK_BUTTON(control("split-reset")));
            require(!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(control("split-enabled"))),
                "Reset did not clear range");
            require(std::abs(gtk_spin_button_get_value(GTK_SPIN_BUTTON(control("split-position"))) - 1.2) < 0.001,
                "Reset range moved the playhead");
            position("0.4");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-start")));
            position("1.2");
            gtk_button_clicked(GTK_BUTTON(control("split-mark-end")));
            selectRow(0);
            require(gtk_spin_button_get_value(GTK_SPIN_BUTTON(control("split-start"))) == 1 &&
                        gtk_spin_button_get_value(GTK_SPIN_BUTTON(control("split-end"))) == 2.6,
                "Range was not retained");
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("split-end")), 0.5);
            require(gtk_widget_get_visible(editBlockedTracks) &&
                        g_strcmp0(gtk_button_get_label(GTK_BUTTON(editBlockedTracks)), "Edit range") == 0 &&
                        !gtk_widget_get_sensitive(start),
                "An invalid range did not offer to open its editor");
            selectRow(1);
            gtk_button_clicked(GTK_BUTTON(editBlockedTracks));
            require(sourceFile == gtk_label_get_text(sourceName) &&
                        gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)) == 2 &&
                        gtk_window_get_focus(GTK_WINDOW(window.widget())) == control("split-end"),
                "Edit range did not focus Out for the source that blocks the queue");
            gint selectionStart = -1, selectionEnd = -1;
            auto *out = GTK_ENTRY(control("split-end"));
            require(gtk_editable_get_selection_bounds(GTK_EDITABLE(out), &selectionStart, &selectionEnd) &&
                        selectionStart == 0 && selectionEnd == gtk_entry_get_text_length(out),
                "Edit range did not select the value of Out");
            gtk_notebook_set_current_page(GTK_NOTEBOOK(control("main-tabs")), 1);
            until([&] { return gtk_widget_get_mapped(GTK_WIDGET(sourceTracks)); });
            auto *titleColumn = gtk_tree_view_get_column(sourceTracks, 3);
            auto *titlePath = gtk_tree_path_new_first();
            gtk_tree_view_set_cursor(sourceTracks, titlePath, titleColumn, true);
            gtk_tree_path_free(titlePath);
            auto *titleArea = gtk_cell_layout_get_area(GTK_CELL_LAYOUT(titleColumn));
            auto *titleEditor = gtk_cell_area_get_edit_widget(titleArea);
            require(titleEditor && GTK_IS_ENTRY(titleEditor), "Could not open the source track title editor");
            const std::string trackTitle = "Название видеодорожки";
            gtk_entry_set_text(GTK_ENTRY(titleEditor), trackTitle.c_str());
            gtk_button_clicked(GTK_BUTTON(start));
            require(!gtk_cell_area_get_edit_widget(titleArea),
                "Starting the queue did not finish the open track edit");
            require(gtk_widget_get_visible(errorBanner) &&
                        std::string(gtk_label_get_text(GTK_LABEL(errorMessage)))
                                .find("Out must be after In.") != std::string::npos,
                "Validation error missing from banner");
            require(
                states() == std::vector<std::string>{"Ready", "Ready"}, "Invalid range was queued");
            auto *editorTabs = control("main-tabs"), *previewPanel = control("preview-panel");
            int tabIndex = 0;
            for (const char *title : {"Preview", "Source", "Source Range", "Log"})
            {
                auto *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(editorTabs), tabIndex++);
                require(page && g_strcmp0(
                            gtk_notebook_get_tab_label_text(GTK_NOTEBOOK(editorTabs), page), title) ==
                            0,
                    "Unexpected editor tab order");
            }
            gtk_notebook_set_current_page(GTK_NOTEBOOK(editorTabs), 3);
            until(
                [&]
                {
                    gint bannerX, bannerY, tabsX, tabsY;
                    return gtk_widget_get_mapped(errorBanner) &&
                           gtk_widget_get_allocated_height(errorBanner) > 0 &&
                           gtk_widget_translate_coordinates(
                               errorBanner, previewPanel, 0, 0, &bannerX, &bannerY) &&
                           gtk_widget_translate_coordinates(
                               editorTabs, previewPanel, 0, 0, &tabsX, &tabsY) &&
                           bannerY >= tabsY + gtk_widget_get_allocated_height(editorTabs);
                });
            GList *windows = gtk_window_list_toplevels();
            bool errorDialog = false;
            for (auto *p = windows; p; p = p->next)
                errorDialog |= GTK_IS_MESSAGE_DIALOG(p->data);
            g_list_free(windows);
            require(!errorDialog, "Validation error opened a modal dialog");
            const std::string rangeDiagnostic = gtk_label_get_text(GTK_LABEL(errorMessage));
            require(rangeDiagnostic.find('\n') != std::string::npos,
                "The source-range diagnostic did not contain the file and explanation");
            auto *logView = GTK_TEXT_VIEW(control("queue-log"));
            auto *logBuffer = gtk_text_view_get_buffer(logView);
            GtkTextIter later;
            gtk_text_buffer_get_end_iter(logBuffer, &later);
            gtk_text_buffer_insert(logBuffer, &later, "A later diagnostic\n", -1);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(editorTabs), 0);
            gtk_info_bar_response(GTK_INFO_BAR(errorBanner), GTK_RESPONSE_APPLY);
            GtkTextIter selectionFirst, selectionLast;
            require(gtk_notebook_get_current_page(GTK_NOTEBOOK(editorTabs)) == 3 &&
                    !gtk_widget_get_visible(errorBanner) &&
                    gtk_text_buffer_get_selection_bounds(logBuffer, &selectionFirst, &selectionLast),
                "View log did not reveal and select the source-range diagnostic");
            auto *selectedDiagnostic = gtk_text_buffer_get_text(logBuffer, &selectionFirst, &selectionLast, FALSE);
            const bool correctDiagnostic = selectedDiagnostic && rangeDiagnostic == selectedDiagnostic;
            g_free(selectedDiagnostic);
            require(correctDiagnostic, "View log selected a different diagnostic");
            gtk_notebook_set_current_page(GTK_NOTEBOOK(editorTabs), 0);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("split-end")), 2.6);
            require(!gtk_widget_get_visible(editBlockedTracks) && gtk_widget_get_sensitive(start),
                "Correcting the range did not clear the recovery action");
            // Latest seek wins even if earlier frame requests are still decoding.
            position("0.08");
            position("3.96");
            position("1.00");
            const auto expected = cine::thumbnail(first.u8string(), 1, 480);
            // Read the displayed surface, including its real draw/scaling path.
            auto pixel = [&](const char *name)
            {
                auto *widget = control(name);
                const int w = gtk_widget_get_allocated_width(widget),
                          h = gtk_widget_get_allocated_height(widget);
                auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
                auto *context = cairo_create(surface);
                gboolean drawn = false;
                g_signal_emit_by_name(widget, "draw", context, &drawn);
                cairo_surface_flush(surface);
                const int value = cairo_image_surface_get_data(
                    surface)[h / 2 * cairo_image_surface_get_stride(surface) + w / 2 * 4];
                cairo_destroy(context);
                cairo_surface_destroy(surface);
                return value;
            };
            until(
                [&]
                {
                    return std::abs(pixel("source-preview") - int(expected.pixels[0])) <= 2;
                });
            auto cursor = [&]
            {
                return gtk_spin_button_get_value(GTK_SPIN_BUTTON(control("split-position")));
            };
            auto hasIcon = [&](const char *name, const char *expectedIcon)
            {
                auto *image = gtk_button_get_image(GTK_BUTTON(control(name)));
                if (!GTK_IS_IMAGE(image))
                    return false;
                const char *icon = nullptr;
                gtk_image_get_icon_name(GTK_IMAGE(image), &icon, nullptr);
                return g_strcmp0(icon, expectedIcon) == 0;
            };
            require(hasIcon("source-play", "media-playback-start-symbolic") &&
                        hasIcon("source-stop", "media-playback-stop-symbolic") &&
                        hasIcon("source-previous", "media-skip-backward-symbolic") &&
                        hasIcon("source-next", "media-skip-forward-symbolic"),
                "Preview buttons did not display playback and frame navigation icons");
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            until(
                [&]
                {
                    return cursor() > 1.25;
                });
            require(std::abs(pixel("source-preview") - int(expected.pixels[0])) > 5,
                "Video frames did not advance");
            require(hasIcon("source-play", "media-playback-pause-symbolic"),
                "Preview button did not display Pause");
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            const double pausedPosition = cursor();
            auto waitUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(180);
            until(
                [&]
                {
                    return std::chrono::steady_clock::now() >= waitUntil;
                });
            require(std::abs(cursor() - pausedPosition) < 0.05, "Preview did not pause");
            require(gtk_widget_get_allocated_width(control("source-preview")) ==
                        gtk_widget_get_allocated_width(control("source-timeline")),
                "Encoding preview and timeline do not span the same width");
            require(std::abs(gtk_range_get_value(GTK_RANGE(control("source-timeline"))) -
                             cursor()) < 0.001,
                "Encoding timeline and Source Range position diverged");
            auto *mute = GTK_BUTTON(control("source-mute"));
            gtk_button_clicked(mute);
            require(std::string(gtk_button_get_label(mute)) == "Unmute", "Preview did not mute");
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            until(
                [&]
                {
                    return cursor() > pausedPosition + 0.2;
                });
            selectRow(1);
            until(
                [&]
                {
                    return hasIcon("source-play", "media-playback-start-symbolic");
                });
            require(std::abs(cursor() - 1.2) < 0.001, "Switching files lost the saved cursor");
            selectRow(0);
            gtk_button_clicked(GTK_BUTTON(control("source-stop")));
            require(cursor() == 0, "Stop did not rewind");
            gtk_button_clicked(GTK_BUTTON(control("source-next")));
            require(std::abs(cursor() - 0.04) < 0.001, "Encoding tab did not step forward one frame");
            gtk_button_clicked(GTK_BUTTON(control("source-previous")));
            require(cursor() == 0, "Encoding tab did not step backward one frame");
            gtk_range_set_value(GTK_RANGE(control("source-timeline")), 3.8);
            require(std::abs(cursor() - 3.8) < 0.001, "Encoding timeline did not seek");
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            until(
                [&]
                {
                    return cursor() >= 3.99 &&
                           hasIcon("source-play", "media-playback-start-symbolic");
                });
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            until(
                [&]
                {
                    return cursor() > 0.1 && cursor() < 1;
                });
            gtk_button_clicked(GTK_BUTTON(control("source-play")));
            position("1.0");
            auto *cropLeft = GTK_SPIN_BUTTON(control("cropLeft"));
            gtk_spin_button_set_value(cropLeft, gtk_adjustment_get_upper(gtk_spin_button_get_adjustment(cropLeft)));
            require(!gtk_widget_get_sensitive(start) && gtk_widget_get_visible(editBlockedTracks) &&
                        g_strcmp0(gtk_button_get_label(GTK_BUTTON(editBlockedTracks)), "Edit crop") == 0,
                "An invalid crop did not offer to open Crop & trim");
            gtk_button_clicked(GTK_BUTTON(editBlockedTracks));
            const auto cropPage = gtk_notebook_get_current_page(settingsPages);
            require(g_strcmp0(gtk_notebook_get_tab_label_text(settingsPages,
                        gtk_notebook_get_nth_page(settingsPages, cropPage)), "Crop & trim") == 0,
                "Edit crop did not open Crop & trim");
            gtk_spin_button_set_value(cropLeft, 8);
            require(gtk_widget_get_sensitive(start) && !gtk_widget_get_visible(editBlockedTracks),
                "Correcting the crop did not clear the recovery action");
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("cropRight")), 8);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("cropTop")), 4);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("cropBottom")), 6);
            gtk_entry_set_text(GTK_ENTRY(control("author")), "Автор GTK");
            gtk_entry_set_text(GTK_ENTRY(control("description")), "Trim and crop");
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(control("maxRate")), "0.3");
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(control("bufferSize")), "0.6");
            const int advancedPage = gtk_notebook_get_n_pages(settingsPages) - 1;
            selectSettingsTab(advancedPage);
            auto *optionsEditor = control("videoOptions");
            until([&]
                {
                    return gtk_widget_get_mapped(optionsEditor) &&
                           gtk_widget_get_allocated_width(optionsEditor) > 200 &&
                           gtk_widget_get_allocated_height(optionsEditor) > 100;
                });
            require(gtk_widget_is_sensitive(optionsEditor) &&
                        gtk_text_view_get_editable(GTK_TEXT_VIEW(optionsEditor)),
                "Advanced encoder options cannot be edited");
            auto *encoderOptions = gtk_text_view_get_buffer(GTK_TEXT_VIEW(optionsEditor));
            gtk_text_buffer_set_text(encoderOptions, "cine_missing_option=1", -1);
            gtk_button_clicked(GTK_BUTTON(start));
            until(
                [&]
                {
                    return gtk_widget_get_sensitive(start) &&
                           states() == std::vector<std::string>{"Failed", "Failed"};
                });
            require(gtk_widget_get_visible(errorBanner) &&
                        std::string(gtk_label_get_text(GTK_LABEL(errorMessage)))
                                .find("cine_missing_option") != std::string::npos,
                "Encoder failure did not reopen the error banner");
            gtk_text_buffer_set_text(encoderOptions, "threads=1", -1);
            selectSettingsTab(0);
            // Switch themes in this same populated window, without restarting.
            auto captureWindow = [&](const std::string &path)
            {
                saveWindowImage(window.widget(), path);
            };
            const char *capture = g_getenv("CINE_GTK_SCREENSHOT");
            auto *gtkWindow = GTK_WINDOW(window.widget());
            int originalWidth, originalHeight;
            gtk_window_get_size(gtkWindow, &originalWidth, &originalHeight);
            const auto hasSize = [&](int width, int height)
            {
                int actualWidth, actualHeight;
                gtk_window_get_size(gtkWindow, &actualWidth, &actualHeight);
                return actualWidth == width && actualHeight == height;
            };
            auto *editor = GTK_NOTEBOOK(control("main-tabs"));
            gtk_notebook_set_current_page(editor, 2);
            gtk_window_resize(gtkWindow, 1024, 768);
            until([&] { return hasSize(1024, 768); });
            if (capture)
                captureWindow(std::string(capture) + ".compact.png");
            gtk_window_resize(gtkWindow, originalWidth, originalHeight);
            until([&] { return hasSize(originalWidth, originalHeight); });
            gtk_notebook_set_current_page(editor, 0);
            auto captureTheme = [&](const char *variant)
            {
                if (!capture)
                    return;
                captureWindow(std::string(capture) + ".error." + variant + ".png");
                gtk_widget_hide(errorBanner);
                captureWindow(std::string(capture) + "." + variant + ".png");
                selectSettingsTab(1);
                captureWindow(std::string(capture) + "." + variant + ".settings.png");
                selectSettingsTab(advancedPage);
                captureWindow(std::string(capture) + "." + variant + ".advanced.png");
                selectSettingsTab(0);
                gtk_widget_show(errorBanner);
            };
            g_object_set(desktopSettings, "gtk-theme-name", "Adwaita-dark", nullptr);
            until(
                [&]
                {
                    return themeMatches(true);
                });
            checkMenuBorder();
            captureTheme("dark");
            g_object_set(desktopSettings, "gtk-theme-name", "Adwaita", nullptr);
            until(
                [&]
                {
                    return themeMatches(false);
                });
            checkMenuBorder();
            captureTheme("light");
            g_object_set(desktopSettings, "gtk-application-prefer-dark-theme", TRUE, nullptr);
            until(
                [&]
                {
                    return themeMatches(true);
                });
            checkMenuBorder();
            g_object_set(desktopSettings, "gtk-theme-name", originalTheme.c_str(),
                "gtk-application-prefer-dark-theme", originalDarkPreference, nullptr);
            gtk_info_bar_response(GTK_INFO_BAR(errorBanner), GTK_RESPONSE_CLOSE);
            require(!gtk_widget_get_visible(errorBanner), "Encoder error could not be dismissed");
            // Capture the desktop's own theme and editing tabs as well.
            if (capture)
            {
                captureWindow(capture);
                auto *tabs = named(window.widget(), "main-tabs");
                captureWindow(std::string(capture) + ".settings.png");
                for (int page : {1, 3, 6, 7})
                {
                    selectSettingsTab(page);
                    captureWindow(
                        std::string(capture) + ".settings-" + std::to_string(page) + ".png");
                }
                selectSettingsTab(0);
                gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 2);
                captureWindow(std::string(capture) + ".split.png");
                gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), 0);
            }
            gtk_widget_grab_focus(start);
            gtk_button_clicked(GTK_BUTTON(start));
            require(gtk_window_get_focus(GTK_WINDOW(window.widget())) == pause,
                "Starting the batch did not move focus from Start to Pause");
            const auto previousPage = gtk_notebook_get_current_page(settingsPages);
            selectSettingsTab(gtk_notebook_get_n_pages(settingsPages) - 1);
            require(std::string(gtk_label_get_text(GTK_LABEL(control("export-settings-state")))) ==
                        "Locked while encoding" && !gtk_widget_is_sensitive(control("videoOptions")) &&
                        gtk_widget_is_sensitive(GTK_WIDGET(settingsTabs)),
                "The export tabs did not remain browsable with editing locked");
            selectSettingsTab(previousPage);
            GtkTreeIter activeRow;
            gtk_tree_model_get_iter_first(model, &activeRow);
            const auto statusHeight = [&]
            {
                gtk_tree_view_column_cell_set_cell_data(statusColumn, model, &activeRow, FALSE, FALSE);
                gint height = 0;
                gtk_tree_view_column_cell_get_size(statusColumn, nullptr, nullptr, nullptr, nullptr, &height);
                return height;
            };
            const auto runningStatusHeight = statusHeight();
            const auto progressHeight = [&]
            {
                gint height = 0;
                gtk_cell_renderer_get_preferred_height(progressRenderer, queue, &height, nullptr);
                return height;
            };
            const auto runningProgressHeight = progressHeight();
            gtk_widget_grab_focus(pause);
            gtk_button_clicked(GTK_BUTTON(pause));
            require(std::string(gtk_button_get_label(GTK_BUTTON(pause))) == "Resume" &&
                    g_strcmp0(atk_object_get_description(gtk_widget_get_accessible(pause)), "Resume Queue") == 0,
                "Pause control failed");
            gchar *progressLabel = nullptr;
            gchar *pausedTiming = nullptr;
            gboolean pausedBarVisible = FALSE;
            gtk_tree_model_get(model, &activeRow, 8, &progressLabel, 11, &pausedTiming, 12, &pausedBarVisible, -1);
            const bool pausedProgress = std::string(progressLabel).find("Paused") == 0 &&
                pausedBarVisible && pausedTiming && !*pausedTiming;
            g_free(progressLabel);
            g_free(pausedTiming);
            require(pausedProgress && progress().back() == 0,
                "Paused task progress or waiting task progress is incorrect");
            require(runningStatusHeight > 0 && statusHeight() == runningStatusHeight,
                "Pausing changed the height of the queue status");
            require(runningProgressHeight > 0 && progressHeight() == runningProgressHeight,
                "Pausing changed the height of the queue progress bar");
            require(!gtk_widget_get_sensitive(start), "Queue is editable during encoding");
            if (capture)
                captureWindow(std::string(capture) + ".queue-paused.png");
            bool closeCancelled = false;
            g_idle_add(
                +[](gpointer data) -> gboolean
                {
                    GList *windows = gtk_window_list_toplevels();
                    for (auto *p = windows; p; p = p->next)
                        if (GTK_IS_MESSAGE_DIALOG(p->data))
                        {
                            *static_cast<bool *>(data) = true;
                            gtk_dialog_response(GTK_DIALOG(p->data), GTK_RESPONSE_NO);
                        }
                    g_list_free(windows);
                    return G_SOURCE_REMOVE;
                },
                &closeCancelled);
            gtk_button_clicked(GTK_BUTTON(captionButton(titlebar, "close")));
            until(
                [&]
                {
                    return closeCancelled;
                });
            require(window.widget() && !gtk_widget_get_sensitive(start),
                "Titlebar close bypassed encoding confirmation");
            gtk_button_clicked(GTK_BUTTON(pause));
            until(
                [&]
                {
                    return states() == std::vector<std::string>{"Completed", "Completed"};
                });
            require(!gtk_widget_get_sensitive(start), "Completed entries enabled Start queue");
            require(std::string(gtk_label_get_text(GTK_LABEL(control("export-settings-state")))) ==
                        "Queue defaults" && gtk_widget_is_sensitive(control("videoOptions")),
                "Finishing the queue did not restore editable export settings");
            require(progress() == std::vector<int>{100, 100},
                "Completed GTK tasks did not retain 100% progress");
            if (capture)
                captureWindow(std::string(capture) + ".queue-completed.png");
            if (capture)
                captureWindow(std::string(capture) + ".completed.png");
            auto info =
                cine::probe((directory / fs::u8path("тест input_encoded_2.mkv")).u8string());
            require(info.tracks.size() == 1 && info.tracks[0].codec == "h264" &&
                        std::abs(info.duration - 1.6) < 0.06,
                "Wrong trimmed GTK output");
            require(info.tracks[0].width == 144 && info.tracks[0].height == 80,
                "Crop controls did not affect output");
            require(info.tracks[0].title == trackTitle, "The open track edit was not included in the export");
            bool authorFound = false;
            for (const auto &tag : info.metadata)
                if (g_ascii_strcasecmp(tag.first.c_str(), "artist") == 0 &&
                    tag.second == "Автор GTK")
                    authorFound = true;
            require(authorFound, "GTK metadata controls did not affect output");
            const auto secondInfo = cine::probe((directory / "second_encoded.mkv").u8string());
            require(
                std::abs(secondInfo.duration - 0.8) < 0.06, "Second input used the wrong range");
            const auto trimmedFrame = cine::thumbnail(
                (directory / fs::u8path("тест input_encoded_2.mkv")).u8string(), 0, 480);
            require(std::abs(int(trimmedFrame.pixels[0]) - int(expected.pixels[0])) < 8,
                "Trim used wrong source position");
            std::ifstream file(existing);
            std::string text;
            std::getline(file, text);
            require(text == "must survive", "Existing output was overwritten");
            const auto third = directory / "cancel.y4m";
            fixture(third);
            window.addFiles({third.u8string()});
            until(
                [&]
                {
                    auto state = states();
                    return state.size() == 3 && state.back() == "Ready";
                });
            gtk_button_clicked(GTK_BUTTON(start));
            gtk_button_clicked(GTK_BUTTON(pause));
            require(progress() == std::vector<int>{100, 100, 0},
                "Starting a new task changed the progress of completed tasks");
            auto *stop = named(window.widget(), "stop-queue");
            gtk_widget_grab_focus(stop);
            gtk_button_clicked(GTK_BUTTON(stop));
            require(gtk_window_get_focus(GTK_WINDOW(window.widget())) == queue,
                "Stopping the batch did not return focus to the queue");
            const auto actionDescription = [](GtkWidget *button)
            {
                return atk_object_get_description(gtk_widget_get_accessible(button));
            };
            const auto *stoppingHint = cine::ui::tr("The queue is stopping.");
            require(!gtk_widget_is_sensitive(pause) && !gtk_widget_is_sensitive(stop) &&
                    g_strcmp0(actionDescription(pause), stoppingHint) == 0 &&
                    g_strcmp0(actionDescription(stop), stoppingHint) == 0,
                "Stopping left a queue action enabled or missing its accessible explanation");
            until(
                [&]
                {
                    return gtk_widget_get_sensitive(start);
                });
            require(states().back() == "Cancelled", "GTK cancellation failed");
            require(!gtk_widget_is_sensitive(pause) && !gtk_widget_is_sensitive(stop) &&
                    g_strcmp0(actionDescription(pause), cine::ui::tr("Pause Queue")) == 0 &&
                    g_strcmp0(actionDescription(stop), cine::ui::tr("Stop queue")) == 0,
                "Cancellation did not restore normal queue action descriptions");
            require(progress()[0] == 100 && progress()[1] == 100 && progress()[2] < 100,
                "Cancelling a task corrupted per-task progress");
            require(
                !fs::exists(directory / "cancel_encoded.mkv"), "Cancelled output was published");
            for (const auto &entry : fs::directory_iterator(directory))
                require(entry.path().filename().string().find(".cine-encoder-") != 0,
                    "Temporary output leaked");
            // Let a job finish while the close-confirmation dialog is open.
            // Confirming afterwards must still close the window.
            gtk_button_clicked(GTK_BUTTON(start));
            const guint response = g_timeout_add(
                1000,
                +[](gpointer) -> gboolean
                {
                    GList *windows = gtk_window_list_toplevels();
                    for (auto *p = windows; p; p = p->next)
                        if (GTK_IS_MESSAGE_DIALOG(p->data))
                            gtk_dialog_response(GTK_DIALOG(p->data), GTK_RESPONSE_YES);
                    g_list_free(windows);
                    return G_SOURCE_REMOVE;
                },
                nullptr);
            gtk_button_clicked(GTK_BUTTON(captionButton(titlebar, "close")));
            until(
                [&]
                {
                    return window.widget() == nullptr;
                });
            if (g_main_context_find_source_by_id(nullptr, response))
                g_source_remove(response);
        }
        cine::gtk::Settings saved;
        saved.load(cine::gtk::settingsPath());
        require(saved.cropLeft == 8 && saved.cropBottom == 6 && saved.maxRate == 0.3 &&
                    saved.author == "Автор GTK",
            "GTK settings did not survive closing");
        workspacePersistence(app, directory);
        windowGeometryPersistence(app);
        sourceFormatInQueue(app, directory);
        std::cout << "PASS: GTK inspection, nonmodal error banners, live light/dark themes, "
                     "per-file trim, seeking, frame steps, crop, two-pass queue, pause/resume, "
                     "Unicode, collision protection, stop/cleanup, close, workspace persistence\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    g_object_unref(app);
    fs::remove_all(directory);
    return result;
}
