// SPDX-License-Identifier: GPL-3.0-or-later
#include "window.h"
#include "../about.h"
#include "../localization.h"
#include "license_text.h"
#include "../media_browser.h"
#include "../preset_browser.h"
#include <gdk/gdkkeysyms.h>
#include "core/encoding_choices.h"
#include "../queue_feedback.h"
#include <algorithm>
#include <filesystem>
#include <iterator>
#include <stdexcept>

namespace cine::gtk
{
namespace fs = std::filesystem;

namespace
{
GtkWidget *box(GtkOrientation orientation, int spacing = 4)
{
    return gtk_box_new(orientation, spacing);
}

void pack(GtkWidget *parent, GtkWidget *child, bool expand = false)
{
    gtk_box_pack_start(GTK_BOX(parent), child, expand, expand, 0);
}

GtkWidget *label(const char *text)
{
    auto *item = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(item), 0);
    return item;
}

GtkWidget *scroll(GtkWidget *child)
{
    auto *item = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(item), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(item), child);
    return item;
}

GtkWidget *action(const char *title, GCallback callback, gpointer self)
{
    auto *item = gtk_button_new_with_label(title);
    g_signal_connect(item, "clicked", callback, self);
    return item;
}

GtkWidget *header(const char *title)
{
    auto *item = label(title);
    gtk_widget_set_name(item, "panel-title");
    gtk_widget_set_size_request(item, -1, 34);
    return item;
}

bool matches(const std::string &name, const std::vector<std::string> &terms)
{
    if (terms.empty())
        return true;
    gchar *text = g_utf8_casefold(name.c_str(), -1);
    const std::string folded(text);
    g_free(text);
    return std::all_of(terms.begin(), terms.end(), [&](const auto &term)
    {
        gchar *query = g_utf8_casefold(term.c_str(), -1);
        const bool found = folded.find(query) != std::string::npos;
        g_free(query);
        return found;
    });
}
} // namespace

void Window::styleWorkspace()
{
    gtk_widget_set_name(window, "cine-workspace");
    auto *css = gtk_css_provider_new();
    // GTK re-resolves theme colors when the desktop changes its theme. Keep
    // workspace geometry here without imposing a light/dark preference.
    gtk_css_provider_load_from_data(css, R"CSS(
        #cine-workspace
        {
            background: @theme_bg_color;
            color: @theme_fg_color;
            border-radius: 0 0 8px 8px;
        }

        #cine-workspace *
        {
            font-size: 12px;
        }

        #cine-workspace decoration
        {
            border-radius: 8px;
        }

        #cine-workspace #window-titlebar
        {
            background: @theme_bg_color;
            background-image: none;
            color: @theme_fg_color;
            border: 0;
            border-bottom: 1px solid alpha(@theme_fg_color, 0.2);
            border-radius: 8px 8px 0 0;
            box-shadow: none;
            min-height: 32px;
        }

        #cine-workspace #window-titlebar:backdrop
        {
            color: alpha(@theme_fg_color, 0.65);
        }

        #cine-workspace box.workspace-panel
        {
            background: @theme_base_color;
            border: 1px solid alpha(@theme_fg_color, 0.2);
        }

        #cine-workspace #panel-title,
        #cine-workspace #export-settings-heading,
        #cine-workspace #preset-browser-heading,
        #cine-workspace #media-browser-heading
        {
            background: @theme_bg_color;
            border-bottom: 1px solid alpha(@theme_fg_color, 0.2);
            padding: 0 12px;
            font-weight: 600;
        }

        #cine-workspace #media-browser-heading,
        #cine-workspace #preset-browser-heading
        {
            padding: 0 7px 0 0;
        }

        #cine-workspace #media-browser-heading > #panel-title,
        #cine-workspace #preset-browser-heading > #panel-title,
        #cine-workspace #export-settings-heading > #panel-title
        {
            background: transparent;
            border: 0;
        }

        #cine-workspace #export-settings-heading > #panel-title
        {
            padding: 0;
        }

        #cine-workspace #export-settings-state
        {
            font-weight: normal;
        }

        #cine-workspace #queue-log,
        #cine-workspace #queue-log text
        {
            background: @theme_bg_color;
        }

        #cine-workspace .panel-header-action
        {
            min-width: 26px;
            min-height: 26px;
            padding: 0;
        }

        #cine-workspace #output-directory.error
        {
            border-color: @error_color;
        }

        #cine-workspace #media-browser-status.error
        {
            color: @error_color;
            font-weight: 600;
        }

        #cine-workspace #applied-preset-caption
        {
            border-top: 1px solid alpha(@theme_fg_color, 0.2);
            padding: 4px 8px;
            font-weight: 600;
        }

        #cine-workspace #settings-category flowboxchild
        {
            min-height: 28px;
            padding: 3px 8px;
            border: 1px solid alpha(@theme_fg_color, 0.18);
            border-radius: 4px;
        }

        #cine-workspace #settings-category flowboxchild:hover
        {
            background-color: alpha(@theme_fg_color, 0.10);
        }

        #cine-workspace #settings-category flowboxchild:selected
        {
            background-color: @theme_selected_bg_color;
            color: @theme_selected_fg_color;
        }

        #cine-workspace #settings-category flowboxchild:focus
        {
            border-color: @theme_fg_color;
        }

        #cine-workspace #settings-category flowboxchild:selected:focus
        {
            border-color: @theme_selected_fg_color;
        }

        #cine-workspace #window-titlebar menubar
        {
            background: transparent;
            background-image: none;
            border: 0;
            box-shadow: none;
            padding: 0;
        }

        #cine-workspace #window-titlebar menubar > menuitem
        {
            min-height: 32px;
            padding: 0 8px;
        }

        #cine-workspace .timecode-input entry,
        #cine-workspace #preview-timecode { font-family: monospace; }
        #cine-workspace entry,
        #cine-workspace spinbutton,
        #cine-workspace combobox button:not(.titlebutton)
        {
            min-height: 24px;
            border-radius: 2px;
            box-shadow: none;
        }

        #cine-workspace button:not(.titlebutton)
        {
            border-radius: 2px;
            min-height: 22px;
            padding: 3px 8px;
            box-shadow: none;
        }

        #cine-workspace treeview
        {
            background: @theme_base_color;
        }

        #cine-workspace treeview:selected
        {
            background: @theme_selected_bg_color;
            color: @theme_selected_fg_color;
        }

        #cine-workspace treeview header button:not(.titlebutton)
        {
            background: @theme_bg_color;
            border: 0;
            border-bottom: 1px solid alpha(@theme_fg_color, 0.2);
            border-radius: 0;
            color: @theme_fg_color;
            font-weight: normal;
            padding: 5px 10px;
        }

        #cine-workspace #media-queue
        {
            -GtkTreeView-vertical-separator: 8;
            -GtkTreeView-horizontal-separator: 12;
        }

        #cine-workspace notebook,
        #cine-workspace notebook > stack
        {
            background: @theme_base_color;
        }

        #cine-workspace #main-tabs > header
        {
            background: @theme_bg_color;
            border: 0;
            border-bottom: 1px solid alpha(@theme_fg_color, 0.2);
            box-shadow: none;
            padding-bottom: 2px;
        }

        #cine-workspace #main-tabs > header tab
        {
            background: @theme_bg_color;
            border: 0;
            box-shadow: none;
            color: alpha(@theme_fg_color, 0.7);
            margin-bottom: 0;
            padding: 7px 12px;
            min-height: 20px;
        }

        #cine-workspace #main-tabs > header tab:checked
        {
            color: @theme_fg_color;
            background: @theme_base_color;
            box-shadow: inset 0 -2px @theme_selected_bg_color;
        }

        #cine-workspace textview,
        #cine-workspace textview text
        {
            background: @theme_base_color;
            color: @theme_text_color;
        }

        #cine-workspace paned > separator
        {
            background: @theme_bg_color;
            min-width: 5px;
            min-height: 5px;
        }

        #cine-workspace paned > separator:hover
        {
            background: @theme_selected_bg_color;
        }

        #cine-workspace progressbar trough
        {
            min-height: 4px;
            background: alpha(@theme_fg_color, 0.15);
            border: 0;
            border-radius: 0;
        }

        #cine-workspace progressbar progress
        {
            min-height: 4px;
            background: @theme_selected_bg_color;
            border: 0;
            border-radius: 0;
        }

        #cine-workspace #media-queue.trough
        {
            background: alpha(@theme_fg_color, 0.10);
            border: 1px solid alpha(@theme_fg_color, 0.25);
            border-radius: 3px;
        }

        #cine-workspace #media-queue.progressbar
        {
            background: @theme_selected_bg_color;
            color: @theme_selected_fg_color;
            border: 0;
            border-radius: 3px;
        }

        #cine-workspace checkbutton check
        {
            min-width: 14px;
            min-height: 14px;
            padding: 0;
        }

        #cine-workspace button.link
        {
            background: transparent;
            border: 0;
        }

        #cine-workspace #media-browser-add
        {
            padding-left: 8px;
            padding-right: 8px;
        }

        #cine-workspace .muted
        {
            color: alpha(@theme_fg_color, 0.65);
        }

        #cine-workspace .statusbar
        {
            background: @theme_bg_color;
            border-top: 1px solid alpha(@theme_fg_color, 0.2);
            border-radius: 0 0 8px 8px;
            padding: 4px 12px;
        }

        #cine-workspace.maximized,
        #cine-workspace.fullscreen,
        #cine-workspace.tiled,
        #cine-workspace.solid-csd,
        #cine-workspace.maximized decoration,
        #cine-workspace.fullscreen decoration,
        #cine-workspace.tiled decoration,
        #cine-workspace.solid-csd decoration,
        #cine-workspace.maximized #window-titlebar,
        #cine-workspace.fullscreen #window-titlebar,
        #cine-workspace.tiled #window-titlebar,
        #cine-workspace.solid-csd #window-titlebar,
        #cine-workspace.maximized .statusbar,
        #cine-workspace.fullscreen .statusbar,
        #cine-workspace.tiled .statusbar,
        #cine-workspace.solid-csd .statusbar
        {
            border-radius: 0;
        }
    )CSS",
        -1, nullptr);
    gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(window),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

GtkWidget *Window::buildTitlebar()
{
    // GTK's client-side titlebar retains window-manager move/resize gestures,
    // the window menu and state-aware caption buttons on both X11 and Wayland.
    auto *bar = gtk_header_bar_new();
    gtk_widget_set_name(bar, "window-titlebar");
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "default-decoration");
    gtk_header_bar_set_has_subtitle(GTK_HEADER_BAR(bar), false);
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(bar), gtk_label_new(""));
    // Leave the layout unset so GtkSettings follows the desktop's preferences.
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), true);
    auto *theme = gtk_icon_theme_get_for_screen(gtk_widget_get_screen(window));
    if (auto *executable = g_file_read_link("/proc/self/exe", nullptr))
    {
        auto *directory = g_path_get_dirname(executable);
        gtk_icon_theme_append_search_path(theme, directory);
        g_free(directory);
        g_free(executable);
    }
    auto *menu = buildMenu();
    gtk_widget_set_valign(menu, GTK_ALIGN_CENTER);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), menu);
    return bar;
}

GtkWidget *Window::buildErrorBanner()
{
    errorBanner = gtk_info_bar_new();
    gtk_widget_set_name(errorBanner, "error-banner");
    gtk_info_bar_set_message_type(GTK_INFO_BAR(errorBanner), GTK_MESSAGE_ERROR);
    gtk_info_bar_set_show_close_button(GTK_INFO_BAR(errorBanner), true);
    auto *content = gtk_info_bar_get_content_area(GTK_INFO_BAR(errorBanner));
    auto *icon = gtk_image_new_from_icon_name("dialog-error-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_valign(icon, GTK_ALIGN_START);
    pack(content, icon);
    errorMessage = label("");
    gtk_widget_set_name(errorMessage, "error-message");
    gtk_label_set_selectable(GTK_LABEL(errorMessage), true);
    gtk_label_set_line_wrap(GTK_LABEL(errorMessage), true);
    gtk_label_set_line_wrap_mode(GTK_LABEL(errorMessage), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(errorMessage), 80);
    gtk_label_set_lines(GTK_LABEL(errorMessage), 3);
    gtk_label_set_ellipsize(GTK_LABEL(errorMessage), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(errorMessage, true);
    gtk_widget_set_valign(errorMessage, GTK_ALIGN_START);
    auto *messages = scroll(errorMessage);
    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(messages), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(messages), 96);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(messages), true);
    pack(content, messages, true);
    errorAction = gtk_info_bar_add_button(GTK_INFO_BAR(errorBanner), ui::tr("View log"), GTK_RESPONSE_APPLY);
    g_signal_connect(errorBanner, "response",
        G_CALLBACK(+[](GtkInfoBar *bar, gint response, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                gtk_widget_hide(GTK_WIDGET(bar));
                if (response == GTK_RESPONSE_APPLY)
                {
                    if (self.errorShowsBatchFailure &&
                        gtk_widget_get_sensitive(self.selectFailedMenuItem))
                    {
                        const auto failed = findFailedJob(self.entries);
                        gtk_menu_item_activate(GTK_MENU_ITEM(self.selectFailedMenuItem));
                        self.showLog(failed == self.entries.cend() ? "" : queueJobLogHeading(**failed));
                    }
                    else
                        self.showLog(self.errorLogMessage);
                }
            }),
        this);
    gtk_widget_show_all(errorBanner);
    gtk_widget_set_no_show_all(errorBanner, true);
    gtk_widget_hide(errorBanner);
    return errorBanner;
}

void Window::showAppSettings()
{
    if (current || closing)
        return;
    auto *dialog = gtk_dialog_new_with_buttons(ui::tr("Settings"), GTK_WINDOW(window),
        GTK_DIALOG_MODAL, ui::tr("Cancel"), GTK_RESPONSE_CANCEL, ui::tr("Save"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    auto *form = gtk_grid_new();
    gtk_container_set_border_width(GTK_CONTAINER(form), 12);
    gtk_grid_set_row_spacing(GTK_GRID(form), 8);
    gtk_grid_set_column_spacing(GTK_GRID(form), 12);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), form);
    const auto add = [&](int row, const char *caption, GtkWidget *control)
    {
        auto *label = gtk_label_new(ui::tr(caption));
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_label_set_mnemonic_widget(GTK_LABEL(label), control);
        gtk_widget_set_hexpand(control, true);
        gtk_grid_attach(GTK_GRID(form), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(form), control, 1, row, 1, 1);
    };
    auto naming = settings.outputNaming;
    const auto choice = [&](int row, const char *caption, const char *first, const char *second, bool selected)
    {
        auto *control = gtk_combo_box_text_new();
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(control), ui::tr(first));
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(control), ui::tr(second));
        gtk_combo_box_set_active(GTK_COMBO_BOX(control), selected ? 1 : 0);
        add(row, caption, control);
        return control;
    };
    auto *mode = choice(0, "Filename", "Current filename", "Custom filename", naming.useCustomName);
    gtk_widget_set_name(mode, "output-name-mode");
    auto *name = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(name), true);
    gtk_widget_set_name(name, "output-custom-name");
    gtk_entry_set_text(GTK_ENTRY(name), naming.customName.c_str());
    gtk_widget_set_sensitive(name, naming.useCustomName);
    add(1, "Custom filename", name);
    g_signal_connect(mode, "changed", G_CALLBACK(+[](GtkComboBox *widget, gpointer field)
    {
        gtk_widget_set_sensitive(GTK_WIDGET(field), gtk_combo_box_get_active(widget) == 1);
    }), name);
    auto *suffixMode = choice(2, "Suffix", "By name and index", "By time and date", naming.useTimestamp);
    gtk_widget_set_name(suffixMode, "output-suffix-mode");
    auto *suffix = gtk_entry_new();
    gtk_entry_set_activates_default(GTK_ENTRY(suffix), true);
    gtk_widget_set_name(suffix, "output-custom-suffix");
    gtk_entry_set_text(GTK_ENTRY(suffix), naming.suffix.c_str());
    auto *timestampFormat = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(timestampFormat), "_hhmmss_MMddyyyy");
    gtk_widget_set_sensitive(timestampFormat, false);
    auto *suffixFields = gtk_stack_new();
    gtk_widget_set_name(suffixFields, "output-suffix-fields");
    gtk_stack_add_named(GTK_STACK(suffixFields), suffix, "manual");
    gtk_stack_add_named(GTK_STACK(suffixFields), timestampFormat, "timestamp");
    add(3, "Custom suffix", suffixFields);
    auto *validation = gtk_label_new("");
    gtk_widget_set_name(validation, "output-naming-preview");
    gtk_label_set_line_wrap(GTK_LABEL(validation), true);
    gtk_widget_set_halign(validation, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(form), validation, 0, 4, 2, 1);
    struct Preview
    {
        GtkWidget *dialog, *mode, *name, *suffixMode, *suffix, *suffixFields, *label;
        OutputNaming &naming;
        const std::string &container;
    } preview{dialog, mode, name, suffixMode, suffix, suffixFields, validation, naming, settings.container};
    const auto updatePreview = +[](GtkWidget *, gpointer data)
    {
        auto &p = *static_cast<Preview *>(data);
        p.naming = {gtk_combo_box_get_active(GTK_COMBO_BOX(p.mode)) == 1,
            gtk_combo_box_get_active(GTK_COMBO_BOX(p.suffixMode)) == 1,
            gtk_entry_get_text(GTK_ENTRY(p.name)), gtk_entry_get_text(GTK_ENTRY(p.suffix))};
        gtk_stack_set_visible_child_name(GTK_STACK(p.suffixFields), p.naming.useTimestamp ? "timestamp" : "manual");
        const auto *issue = p.naming.validationError();
        gtk_dialog_set_response_sensitive(GTK_DIALOG(p.dialog), GTK_RESPONSE_ACCEPT, !issue);
        auto *style = gtk_widget_get_style_context(p.label);
        if (issue)
            gtk_style_context_add_class(style, GTK_STYLE_CLASS_ERROR);
        else
            gtk_style_context_remove_class(style, GTK_STYLE_CLASS_ERROR);
        const auto message = issue ? ui::tr(issue)
            : ui::formatText("Example: {}", {p.naming.stem(fs::path("video.mp4")) + "." + p.container});
        gtk_label_set_text(GTK_LABEL(p.label), message.c_str());
    };
    for (auto *control : {mode, name, suffixMode, suffix})
        g_signal_connect(control, "changed", G_CALLBACK(updatePreview), &preview);
    gtk_widget_show_all(dialog);
    gtk_widget_grab_focus(mode);
    updatePreview(nullptr, &preview);
    while (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        if (!naming.valid())
            continue;
        try
        {
            naming.save((fs::u8path(settingsPath()).parent_path() / "output-naming.xml").u8string());
        }
        catch (const std::exception &e)
        {
            gtk_style_context_add_class(gtk_widget_get_style_context(validation), GTK_STYLE_CLASS_ERROR);
            gtk_label_set_text(GTK_LABEL(validation), e.what());
            continue;
        }
        settings.outputNaming = std::move(naming);
        refreshQueue();
        break;
    }
    gtk_widget_destroy(dialog);
}

GtkWidget *Window::buildMenu()
{
    auto *bar = gtk_menu_bar_new();
    gtk_widget_set_name(bar, "main-menu");
    auto menu = [&](const char *title)
    {
        auto *item = gtk_menu_item_new_with_label(ui::tr(title));
        auto *menu = gtk_menu_new();
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), menu);
        gtk_menu_shell_append(GTK_MENU_SHELL(bar), item);
        return menu;
    };
    auto *accelerators = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(window), accelerators);
    auto command = [&](GtkWidget *menu, const char *title, GCallback callback, guint key = 0)
    {
        auto *item = gtk_menu_item_new_with_label(ui::tr(title));
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
        g_signal_connect(item, "activate", callback, this);
        if (key)
            gtk_widget_add_accelerator(
                item, "activate", accelerators, key, GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE);
        return item;
    };
    auto *file = menu("File");
    addFilesMenuItem = command(file, "Add Files…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->chooseFiles();
            }),
        GDK_KEY_o);
    outputPickerMenuItem = command(file, "Output Folder…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->chooseOutput();
            }),
        GDK_KEY_l);
    useSourceFoldersMenuItem = command(file, "Use Source Folders",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.closing)
                    return;
                gtk_entry_set_text(GTK_ENTRY(self.controls.at("outputDirectory")), "");
                self.readSettings();
                self.refreshQueue();
            }));
    gtk_menu_shell_append(GTK_MENU_SHELL(file), gtk_separator_menu_item_new());
    appSettingsMenuItem = command(file, "Settings…", G_CALLBACK(+[](GtkMenuItem *, gpointer p)
        { static_cast<Window *>(p)->showAppSettings(); }), GDK_KEY_comma);
    gtk_widget_set_name(appSettingsMenuItem, "app-settings");
    command(file, "Exit",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                gtk_window_close(GTK_WINDOW(static_cast<Window *>(p)->window));
            }));
    auto *edit = menu("Edit");
    removeSourceMenuItem = command(edit, "Remove Source",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->removeSelected();
            }));
    removeCompletedMenuItem = command(edit, "Remove Completed Jobs",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.closing)
                    return;
                auto &jobs = self.entries;
                jobs.erase(std::remove_if(jobs.begin(), jobs.end(),
                    [](const auto &entry) { return entry->done; }), jobs.end());
                self.refreshQueue();
                if (jobs.empty())
                    gtk_widget_grab_focus(self.addFilesButton);
            }));
    gtk_widget_set_tooltip_text(removeCompletedMenuItem,
        ui::tr("Remove completed jobs from the list and keep their exported files."));
    clearQueueMenuItem = command(edit, "Clear Queue…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->clearQueue();
            }));
    const auto selectQueueJob = +[](GtkMenuItem *item, gpointer p)
    {
        auto &self = *static_cast<Window *>(p);
        const bool unreadable = GTK_WIDGET(item) == self.selectUnreadableMenuItem;
        const bool active = GTK_WIDGET(item) == self.focusActiveJobMenuItem;
        if (bool(self.current) != active)
            return;
        const auto found = active ? std::find_if(self.entries.cbegin(), self.entries.cend(),
            [&](const auto &entry) { return entry->id == self.current->id; })
            : unreadable ? findUnreadableSource(self.entries) : findFailedJob(self.entries);
        if (found == self.entries.cend())
            return;
        const auto index = int(std::distance(self.entries.cbegin(), found));
        auto *path = gtk_tree_path_new_from_indices(index, -1);
        auto *view = GTK_TREE_VIEW(self.queueView);
        gtk_tree_view_set_cursor(view, path, nullptr, false);
        gtk_tree_view_scroll_to_cell(view, path, nullptr, false, 0, 0);
        if (unreadable)
            gtk_notebook_set_current_page(GTK_NOTEBOOK(self.notebook), 1);
        self.showWorkspaceSection(self.workspaceSplit);
        gtk_widget_grab_focus(self.queueView);
        gtk_tree_path_free(path);
    };
    selectUnreadableMenuItem = command(edit, "Select Unreadable Source", G_CALLBACK(selectQueueJob));
    selectFailedMenuItem = command(edit, "Select Failed Job", G_CALLBACK(selectQueueJob));
    gtk_widget_set_name(selectUnreadableMenuItem, "select-unreadable-source");
    gtk_widget_set_name(removeSourceMenuItem, "remove-source");
    moveUpMenuItem = command(edit, "Move Up",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->moveSelected(-1);
            }));
    moveDownMenuItem = command(edit, "Move Down",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->moveSelected(1);
            }));
    auto *preset = menu("Preset");
    auto *focusPresetSearch = command(preset, "Search Presets",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(self.showBrowsersMenu), true);
                gtk_widget_grab_focus(self.presetSearch);
                gtk_editable_select_region(GTK_EDITABLE(self.presetSearch), 0, -1);
            }));
    gtk_widget_add_accelerator(focusPresetSearch, "activate", accelerators, GDK_KEY_p,
        GdkModifierType(GDK_CONTROL_MASK | GDK_SHIFT_MASK), GTK_ACCEL_VISIBLE);
    showAppliedPresetMenuItem = command(preset, "Show Applied Preset",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.workspace.selectedPreset.empty())
                    return;
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(self.showBrowsersMenu), true);
                gtk_entry_set_text(GTK_ENTRY(self.presetSearch), "");
                self.refreshPresetBrowser(true);
                gtk_widget_grab_focus(self.presetView);
            }));
    gtk_widget_add_accelerator(showAppliedPresetMenuItem, "activate", accelerators, GDK_KEY_a,
        GdkModifierType(GDK_CONTROL_MASK | GDK_SHIFT_MASK), GTK_ACCEL_VISIBLE);
    applyPresetMenuItem = command(preset, "Apply Selected Preset",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->applyBrowserPreset();
            }));
    savePresetMenuItem = command(preset, "Save Encoding Preset…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->savePreset();
            }),
        GDK_KEY_s);
    importPresetMenuItem = command(preset, "Import Preset…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p) { static_cast<Window *>(p)->transferPreset(true); }));
    exportPresetMenuItem = command(preset, "Export Selected Preset…",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p) { static_cast<Window *>(p)->transferPreset(false); }));
    auto *queue = menu("Queue");
    focusActiveJobMenuItem = command(queue, "Go to Active Job", G_CALLBACK(selectQueueJob));
    startMenuItem = command(queue, "Start Queue",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->start();
            }),
        GDK_KEY_Return);
    pauseMenuItem = command(queue, "Pause Queue",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->togglePause();
            }));
    stopMenuItem = command(queue, "Stop Queue",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->stop();
            }));
    auto *view = menu("Window");
    command(view, "Encoding Queue",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                self.showWorkspaceSection(self.workspaceSplit);
                gtk_widget_grab_focus(self.entries.empty() ? self.addFilesButton : self.queueView);
            }),
        GDK_KEY_1);
    command(view, "Export Settings",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->focusExportSettings();
            }),
        GDK_KEY_e);
    for (const auto &item : {std::pair<const char *, int>{"Preview", 0}, {"Source Tracks", 1},
             {"Source Range", 2}})
    {
        auto *entry = gtk_menu_item_new_with_label(ui::tr(item.first));
        g_object_set_data(G_OBJECT(entry), "page", GINT_TO_POINTER(item.second));
        gtk_menu_shell_append(GTK_MENU_SHELL(view), entry);
        g_signal_connect(entry, "activate",
            G_CALLBACK(+[](GtkMenuItem *item, gpointer p)
                {
                    auto &self = *static_cast<Window *>(p);
                    self.showWorkspaceSection(self.workspaceSplit);
                    const int page = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "page"));
                    gtk_notebook_set_current_page(GTK_NOTEBOOK(self.notebook), page);
                }),
            this);
    }
    command(view, "Log",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p) { static_cast<Window *>(p)->showLog(); }),
        GDK_KEY_j);
    auto *focusMediaPath = command(view, "Media Browser Address",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(self.showBrowsersMenu), true);
                gtk_widget_grab_focus(self.browserPath);
                gtk_editable_select_region(GTK_EDITABLE(self.browserPath), 0, -1);
            }));
    gtk_widget_add_accelerator(focusMediaPath, "activate", accelerators, GDK_KEY_l,
        GdkModifierType(GDK_CONTROL_MASK | GDK_SHIFT_MASK), GTK_ACCEL_VISIBLE);
    showBrowsersMenu = gtk_check_menu_item_new_with_label(ui::tr("Show Media and Preset Browsers"));
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(showBrowsersMenu), true);
    gtk_menu_shell_append(GTK_MENU_SHELL(view), showBrowsersMenu);
    gtk_widget_add_accelerator(showBrowsersMenu, "activate", accelerators, GDK_KEY_b,
        GDK_CONTROL_MASK, GTK_ACCEL_VISIBLE);
    g_object_unref(accelerators);
    g_signal_connect(showBrowsersMenu, "toggled",
        G_CALLBACK(+[](GtkCheckMenuItem *item, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.syncingBrowsersMenu)
                    return;
                const bool visible = gtk_check_menu_item_get_active(item);
                if (self.compactWorkspace)
                {
                    self.showWorkspaceSection(visible ? self.leftSplit : self.workspaceSplit);
                    gtk_widget_grab_focus(visible ? self.browserPath :
                        self.entries.empty() ? self.addFilesButton : self.queueView);
                    return;
                }
                self.wideBrowsersVisible = visible;
                gtk_widget_set_no_show_all(self.leftSplit, !visible);
                gtk_widget_set_visible(self.leftSplit, visible);
                if (!visible)
                    gtk_widget_grab_focus(self.queueView);
            }),
        this);
    command(view, "Reset Workspace",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(self.showBrowsersMenu), true);
                self.wideBrowsersVisible = true;
                self.browserPaneWidth = 326;
                self.exportPaneWidth = 365;
                self.showWorkspaceSection(self.workspaceSplit);
                gtk_paned_set_position(GTK_PANED(self.workspaceSplit), 326);
                gtk_paned_set_position(GTK_PANED(self.leftSplit), 360);
                gtk_paned_set_position(GTK_PANED(self.rightSplit), 410);
                self.settingsPanePositioned = false;
                gtk_widget_queue_resize(self.settingsSplit);
                gtk_notebook_set_current_page(GTK_NOTEBOOK(self.notebook), 0);
            }));
    command(menu("Help"), "About Cine Encoder",
        G_CALLBACK((+[](GtkMenuItem *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                auto *dialog = GTK_ABOUT_DIALOG(gtk_about_dialog_new());
                gtk_about_dialog_set_program_name(dialog, "Cine Encoder");
                gtk_about_dialog_set_version(dialog, CINE_ENCODER_VERSION);
                gtk_window_set_title(GTK_WINDOW(dialog), ui::tr("About Cine Encoder"));
                gtk_about_dialog_set_comments(dialog, ui::tr(CINE_ENCODER_DESCRIPTION));
                gtk_about_dialog_set_copyright(dialog, CINE_ENCODER_COPYRIGHT);
                gtk_about_dialog_set_website(dialog, "https://github.com/CineEncoder/cine-encoder");
                gtk_about_dialog_set_website_label(dialog, "GitHub");
                gtk_about_dialog_set_logo_icon_name(dialog, "cine-encoder");
                gtk_about_dialog_set_authors(dialog, nullptr);
                gtk_about_dialog_set_artists(dialog, nullptr);
                gtk_about_dialog_set_documenters(dialog, nullptr);
                gtk_about_dialog_set_translator_credits(dialog, nullptr);
                gtk_about_dialog_set_license_type(dialog, GTK_LICENSE_GPL_3_0);
                gtk_about_dialog_set_license(dialog, CINE_ENCODER_LICENSE_TEXT);
                gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(self.window));

                // Keep the donation action visible even when a GTK theme omits
                // the standard AboutDialog website row.
                auto *donate = gtk_link_button_new_with_label(
                    CINE_ENCODER_DONATE_URL, ui::tr("Support development"));
                gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
                    donate, FALSE, FALSE, 8);
                if (g_getenv("APPIMAGE") || g_getenv("CINE_ENCODER_APPIMAGE"))
                {
                    const auto openHostLink = +[](GtkWidget *, const gchar *uri, gpointer data) -> gboolean
                    {
                        auto &owner = *static_cast<Window *>(data);
                        if (!uri || !g_str_has_prefix(uri, "https://"))
                            return FALSE;
                        auto **environment = g_get_environ();
                        for (const auto *key : {"LD_LIBRARY_PATH", "LD_PRELOAD", "GTK_EXE_PREFIX",
                                 "GTK_DATA_PREFIX", "GSETTINGS_SCHEMA_DIR", "GST_PLUGIN_SYSTEM_PATH_1_0",
                                 "GST_PLUGIN_SCANNER_1_0"})
                            environment = g_environ_unsetenv(environment, key);
                        if (const auto *hostDataDirs = g_getenv("CINE_ENCODER_HOST_DATA_DIRS"))
                        {
                            environment = *hostDataDirs
                                ? g_environ_setenv(environment, "XDG_DATA_DIRS", hostDataDirs, TRUE)
                                : g_environ_unsetenv(environment, "XDG_DATA_DIRS");
                        }
                        gchar *argv[] = {const_cast<gchar *>("xdg-open"), const_cast<gchar *>(uri), nullptr};
                        GError *failure = nullptr;
                        const auto started = g_spawn_async(nullptr, argv, environment, G_SPAWN_SEARCH_PATH,
                            nullptr, nullptr, nullptr, &failure);
                        g_strfreev(environment);
                        if (!started)
                        {
                            owner.error(ui::formatText("Could not open {}.", {uri}) + "\n" + failure->message);
                            g_error_free(failure);
                        }
                        return TRUE;
                    };
                    g_signal_connect(dialog, "activate-link", G_CALLBACK(openHostLink), &self);
                    g_signal_connect(donate, "activate-link",
                        G_CALLBACK(+[](GtkLinkButton *button, gpointer) -> gboolean
                        {
                            auto *about = GTK_ABOUT_DIALOG(gtk_widget_get_toplevel(GTK_WIDGET(button)));
                            gboolean handled = FALSE;
                            g_signal_emit_by_name(about, "activate-link", gtk_link_button_get_uri(button), &handled);
                            return handled;
                        }), nullptr);
                }
                g_signal_connect(dialog, "response",
                    G_CALLBACK(+[](GtkDialog *about, gint, gpointer)
                    {
                        gtk_widget_destroy(GTK_WIDGET(about));
                    }), nullptr);
                gtk_widget_show_all(GTK_WIDGET(dialog));
                gtk_window_present(GTK_WINDOW(dialog));
            })));
    return bar;
}

GtkWidget *Window::iconButton(const char *icon, const char *caption, GCallback callback)
{
    auto *widget = gtk_button_new();
    auto *image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_image_set_pixel_size(GTK_IMAGE(image), 14);
    gtk_button_set_image(GTK_BUTTON(widget), image);
    gtk_button_set_always_show_image(GTK_BUTTON(widget), true);
    gtk_widget_set_tooltip_text(widget, caption);
    atk_object_set_name(gtk_widget_get_accessible(widget), caption);
    g_signal_connect(widget, "clicked", callback, this);
    return widget;
}

GtkWidget *Window::buildMediaBrowser()
{
    auto *panel = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(panel), "workspace-panel");
    auto *heading = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_name(heading, "media-browser-heading");
    auto *title = GTK_LABEL(header(ui::tr("Media Browser")));
    gtk_label_set_line_wrap(title, true);
    gtk_label_set_line_wrap_mode(title, PANGO_WRAP_WORD_CHAR);
    gtk_label_set_lines(title, 2);
    gtk_label_set_ellipsize(title, PANGO_ELLIPSIZE_END);
    pack(heading, GTK_WIDGET(title), true);
    browserOpenFolderButton = iconButton("folder-open-symbolic", ui::tr("Open current folder in file manager"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (!self.workspace.mediaDirectory.empty())
                    self.openLocalPath(self.workspace.mediaDirectory);
            }));
    gtk_widget_set_name(browserOpenFolderButton, "media-open-current-folder");
    auto *openIcon = g_themed_icon_new("folder-open-symbolic");
    g_themed_icon_append_name(G_THEMED_ICON(openIcon), "go-next-symbolic");
    auto *openImage = GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(browserOpenFolderButton)));
    gtk_image_set_from_gicon(openImage, openIcon, GTK_ICON_SIZE_BUTTON);
    g_object_unref(openIcon);
    gtk_widget_set_sensitive(browserOpenFolderButton, false);
    gtk_widget_set_valign(browserOpenFolderButton, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(browserOpenFolderButton), "panel-header-action");
    pack(heading, browserOpenFolderButton);
    auto *refresh = iconButton("view-refresh-symbolic", ui::tr("Refresh folder (F5)"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->reloadMediaBrowser();
            }));
    gtk_widget_set_valign(refresh, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(refresh), "panel-header-action");
    pack(heading, refresh);
    pack(panel, heading);
    auto *toolbar = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 7);
    browserUpButton = iconButton("go-up-symbolic", ui::tr("Parent folder (Alt+Up)"),
                      G_CALLBACK(+[](GtkButton *, gpointer p)
                          {
                              auto &self = *static_cast<Window *>(p);
                              const auto previous = self.workspace.mediaDirectory;
                              const auto parent = fs::u8path(previous).parent_path().u8string();
                              if (parent.empty() || parent == previous)
                                  return;
                              self.refreshMediaBrowser(parent, false, fs::u8path(previous));
                              if (self.workspace.mediaDirectory != parent)
                                  return;
                              auto *model = GTK_TREE_MODEL(self.browserModel);
                              auto *view = GTK_TREE_VIEW(self.mediaBrowser);
                              GtkTreeIter row;
                              if (gtk_tree_model_get_iter_first(model, &row))
                                  do
                                  {
                                      gchar *path = nullptr;
                                      gtk_tree_model_get(model, &row, 2, &path, -1);
                                      const bool match = previous == path;
                                      g_free(path);
                                      if (match)
                                      {
                                          auto *position = gtk_tree_model_get_path(model, &row);
                                          gtk_tree_view_set_cursor(view, position, nullptr, false);
                                          gtk_tree_view_scroll_to_cell(view, position, nullptr, false, 0, 0);
                                          gtk_tree_path_free(position);
                                          return;
                                      }
                                  } while (gtk_tree_model_iter_next(model, &row));
                              if (gtk_tree_model_get_iter_first(model, &row))
                              {
                                  auto *first = gtk_tree_model_get_path(model, &row);
                                  gtk_tree_view_set_cursor(view, first, nullptr, false);
                                  gtk_tree_path_free(first);
                              }
                          }));
    gtk_widget_set_sensitive(browserUpButton, false);
    pack(toolbar, browserUpButton);
    browserPath = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(browserPath), 12);
    gtk_widget_set_name(browserPath, "media-browser-path");
    gtk_entry_set_placeholder_text(GTK_ENTRY(browserPath), ui::tr("Folder path"));
    gtk_widget_set_has_tooltip(browserPath, true);
    g_signal_connect(browserPath, "query-tooltip",
        G_CALLBACK(+[](GtkWidget *entry, gint, gint, gboolean, GtkTooltip *tooltip, gpointer) -> gboolean
            {
                std::string help = gtk_entry_get_text(GTK_ENTRY(entry));
                if (!help.empty())
                    help += '\n';
                help += ui::tr("Enter opens the folder. Esc restores the current path. Alt+Up goes to the parent folder. F5 refreshes.");
                gtk_tooltip_set_text(tooltip, help.c_str());
                return true;
            }), nullptr);
    pack(toolbar, browserPath, true);
    g_signal_connect(browserPath, "activate",
        G_CALLBACK(+[](GtkEntry *entry, gpointer p)
            {
                static_cast<Window *>(p)->refreshMediaBrowser(gtk_entry_get_text(entry), true);
            }),
        this);
    g_signal_connect(browserPath, "key-press-event",
        G_CALLBACK(+[](GtkWidget *widget, GdkEventKey *event, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                const auto entry = GTK_ENTRY(widget);
                const auto modifiers = event->state & gtk_accelerator_get_default_mod_mask();
                if ((event->keyval == GDK_KEY_F5 && !modifiers) ||
                    (event->keyval == GDK_KEY_Up && modifiers == GDK_MOD1_MASK))
                {
                    if (event->keyval == GDK_KEY_F5)
                        self.reloadMediaBrowser();
                    else if (gtk_widget_is_sensitive(self.browserUpButton))
                        gtk_button_clicked(GTK_BUTTON(self.browserUpButton));
                    gtk_editable_set_position(GTK_EDITABLE(entry), -1);
                    return TRUE;
                }
                if (event->keyval != GDK_KEY_Escape)
                    return FALSE;
                const auto &current = self.workspace.mediaDirectory;
                if (current == gtk_entry_get_text(entry))
                    return FALSE;
                if (!current.empty() && gtk_style_context_has_class(
                        gtk_widget_get_style_context(self.browserCount), GTK_STYLE_CLASS_ERROR))
                    self.reloadMediaBrowser();
                else
                    gtk_entry_set_text(entry, current.c_str());
                gtk_editable_set_position(GTK_EDITABLE(entry), -1);
                return TRUE;
            }),
        this);
    auto *browseFolder = iconButton("folder-symbolic", ui::tr("Browse folder"),
                      G_CALLBACK(+[](GtkButton *, gpointer p)
                          {
                              static_cast<Window *>(p)->chooseMediaFolder();
                          }));
    gtk_widget_set_name(browseFolder, "media-browse-folder");
    pack(toolbar, browseFolder);
    browserAllFilesButton = gtk_button_new_with_label(ui::tr("All files…"));
    gtk_widget_set_tooltip_text(browserAllFilesButton, ui::tr("Choose from all files in this folder"));
    g_signal_connect(browserAllFilesButton, "clicked",
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->chooseFiles(false, true);
            }),
        this);
    gtk_widget_set_no_show_all(browserAllFilesButton, true);
    pack(panel, toolbar);
    gtk_widget_set_halign(browserAllFilesButton, GTK_ALIGN_END);
    gtk_widget_set_margin_end(browserAllFilesButton, 7);
    pack(panel, browserAllFilesButton);
    browserModel = gtk_list_store_new(5, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
    mediaBrowser = gtk_tree_view_new_with_model(GTK_TREE_MODEL(browserModel));
    g_signal_connect(mediaBrowser, "key-press-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventKey *event, gpointer p) -> gboolean
            {
                if (event->state & gtk_accelerator_get_default_mod_mask())
                    return FALSE;
                auto &self = *static_cast<Window *>(p);
                if (event->keyval == GDK_KEY_F5)
                {
                    self.reloadMediaBrowser();
                    return TRUE;
                }
                if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter)
                {
                    auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(self.mediaBrowser));
                    if (gtk_tree_selection_count_selected_rows(selection) > 1 &&
                        gtk_widget_is_sensitive(self.browserAddButton))
                    {
                        self.addBrowserSelection();
                        return TRUE;
                    }
                }
                return FALSE;
            }),
        this);
    g_signal_connect(mediaBrowser, "key-press-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventKey *event, gpointer p) -> gboolean
            {
                const auto modifiers = event->state & gtk_accelerator_get_default_mod_mask();
                if (event->keyval != GDK_KEY_Up || modifiers != GDK_MOD1_MASK)
                    return FALSE;
                auto &self = *static_cast<Window *>(p);
                if (!gtk_widget_is_sensitive(self.browserUpButton))
                    return TRUE;
                const auto previousFolder = self.workspace.mediaDirectory;
                gtk_button_clicked(GTK_BUTTON(self.browserUpButton));
                if (self.workspace.mediaDirectory == previousFolder)
                    return TRUE;
                auto *view = GTK_TREE_VIEW(self.mediaBrowser);
                if (gtk_tree_selection_count_selected_rows(gtk_tree_view_get_selection(view)) == 0)
                    gtk_widget_grab_focus(self.browserPath);
                return TRUE;
            }),
        this);
    gtk_widget_set_name(mediaBrowser, "media-browser");
    auto *accessibleBrowser = gtk_widget_get_accessible(mediaBrowser);
    atk_object_set_name(accessibleBrowser, ui::tr("Media files and folders"));
    atk_object_set_description(accessibleBrowser,
        ui::tr("Enter opens the selected folder or adds selected files to the queue. F5 refreshes. Alt+Up opens the parent folder."));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(mediaBrowser), false);
    gtk_drag_source_set(mediaBrowser, GDK_BUTTON1_MASK, nullptr, 0, GDK_ACTION_COPY);
    gtk_drag_source_add_uri_targets(mediaBrowser);
    g_signal_connect(mediaBrowser, "drag-begin",
        G_CALLBACK(+[](GtkWidget *, GdkDragContext *context, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.selectedBrowserFiles().empty())
                    gtk_drag_cancel(context);
            }), this);
    g_signal_connect(mediaBrowser, "drag-data-get",
        G_CALLBACK(+[](GtkWidget *, GdkDragContext *, GtkSelectionData *data, guint, guint, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current)
                    return;
                std::vector<gchar *> uris;
                for (const auto &path : self.selectedBrowserFiles())
                    if (auto *uri = g_filename_to_uri(path.c_str(), nullptr, nullptr))
                        uris.push_back(uri);
                uris.push_back(nullptr);
                gtk_selection_data_set_uris(data, uris.data());
                for (auto *uri : uris)
                    g_free(uri);
            }), this);
    gtk_tree_selection_set_mode(
        gtk_tree_view_get_selection(GTK_TREE_VIEW(mediaBrowser)), GTK_SELECTION_MULTIPLE);
    auto *column = gtk_tree_view_column_new();
    auto *icon = gtk_cell_renderer_pixbuf_new();
    gtk_tree_view_column_pack_start(column, icon, false);
    gtk_tree_view_column_add_attribute(column, icon, "icon-name", 0);
    auto *text = gtk_cell_renderer_text_new();
    g_object_set(text, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, nullptr);
    gtk_tree_view_column_pack_start(column, text, true);
    gtk_tree_view_column_add_attribute(column, text, "text", 1);
    gtk_tree_view_append_column(GTK_TREE_VIEW(mediaBrowser), column);
    gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(mediaBrowser), 3);
    auto *overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(overlay), scroll(mediaBrowser));
    browserEmptyHint = label(ui::tr("No visible items. Go up or choose another folder."));
    gtk_widget_set_name(browserEmptyHint, "media-browser-empty-hint");
    gtk_label_set_line_wrap(GTK_LABEL(browserEmptyHint), true);
    gtk_label_set_justify(GTK_LABEL(browserEmptyHint), GTK_JUSTIFY_CENTER);
    gtk_label_set_xalign(GTK_LABEL(browserEmptyHint), 0.5);
    gtk_widget_set_halign(browserEmptyHint, GTK_ALIGN_FILL);
    gtk_widget_set_valign(browserEmptyHint, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(browserEmptyHint, 12);
    gtk_widget_set_margin_end(browserEmptyHint, 12);
    gtk_widget_set_no_show_all(browserEmptyHint, true);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), browserEmptyHint);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), browserEmptyHint, true);
    pack(panel, overlay, true);
    g_signal_connect(mediaBrowser, "row-activated",
        G_CALLBACK(+[](GtkTreeView *, GtkTreePath *path, GtkTreeViewColumn *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                GtkTreeIter iter;
                if (!gtk_tree_model_get_iter(GTK_TREE_MODEL(self.browserModel), &iter, path))
                    return;
                gchar *value = nullptr;
                gboolean directory = FALSE;
                gtk_tree_model_get(GTK_TREE_MODEL(self.browserModel), &iter, 2, &value, 4, &directory, -1);
                const std::string selected(value);
                g_free(value);
                if (directory)
                {
                    self.refreshMediaBrowser(selected);
                    if (self.workspace.mediaDirectory != selected)
                        return;
                    if (auto *model = GTK_TREE_MODEL(self.browserModel); gtk_tree_model_get_iter_first(model, &iter))
                    {
                        auto *first = gtk_tree_model_get_path(model, &iter);
                        gtk_tree_view_set_cursor(GTK_TREE_VIEW(self.mediaBrowser), first, nullptr, false);
                        gtk_tree_path_free(first);
                    }
                    else
                        gtk_widget_grab_focus(self.browserPath);
                }
                else
                    self.addBrowserSelection();
            }),
        this);
    auto *footer = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_container_set_border_width(GTK_CONTAINER(footer), 5);
    browserCount = label(ui::tr("Choose a folder"));
    gtk_widget_set_name(browserCount, "media-browser-status");
    gtk_label_set_ellipsize(GTK_LABEL(browserCount), PANGO_ELLIPSIZE_END);
    pack(footer, browserCount, true);
    browserAddButton = action(ui::tr("Add to Queue"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->addBrowserSelection();
            }),
        this);
    gtk_widget_set_name(browserAddButton, "media-browser-add");
    gtk_style_context_add_class(gtk_widget_get_style_context(browserAddButton), "link");
    gtk_widget_set_state_flags(browserAddButton, GTK_STATE_FLAG_LINK, false);
    gtk_widget_set_sensitive(browserAddButton, false);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(mediaBrowser)), "changed",
        G_CALLBACK(+[](GtkTreeSelection *, gpointer p)
            {
                static_cast<Window *>(p)->updateBrowserAddAvailability();
            }),
        this);
    auto *menu = gtk_menu_new();
    gtk_menu_attach_to_widget(GTK_MENU(menu), mediaBrowser, nullptr);
    auto *addCommand = gtk_menu_item_new_with_label(ui::tr("Add to Queue"));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), addCommand);
    g_signal_connect(addCommand, "activate",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p)
            {
                static_cast<Window *>(p)->addBrowserSelection();
            }), this);
    gtk_widget_show(addCommand);
    g_object_set_data(G_OBJECT(mediaBrowser), "media-menu", menu);
    g_object_set_data(G_OBJECT(mediaBrowser), "media-add-command", addCommand);
    g_signal_connect(mediaBrowser, "button-press-event",
        G_CALLBACK(+[](GtkWidget *widget, GdkEventButton *event, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                auto *view = GTK_TREE_VIEW(widget);
                auto *click = reinterpret_cast<GdkEvent *>(event);
                GtkTreePath *path = nullptr;
                if (self.current || event->window != gtk_tree_view_get_bin_window(view) ||
                    !gdk_event_triggers_context_menu(click) ||
                    !gtk_tree_view_get_path_at_pos(view, int(event->x), int(event->y),
                        &path, nullptr, nullptr, nullptr))
                    return FALSE;
                auto *selection = gtk_tree_view_get_selection(view);
                if (!gtk_tree_selection_path_is_selected(selection, path))
                    gtk_tree_view_set_cursor(view, path, nullptr, false);
                gtk_tree_path_free(path);
                if (!gtk_widget_is_sensitive(self.browserAddButton))
                    return TRUE;
                auto *menu = g_object_get_data(G_OBJECT(widget), "media-menu");
                gtk_menu_popup_at_pointer(GTK_MENU(menu), click);
                return TRUE;
            }), this);
    g_signal_connect(mediaBrowser, "popup-menu",
        G_CALLBACK(+[](GtkWidget *widget, gpointer p) -> gboolean
            {
                auto &self = *static_cast<Window *>(p);
                if (!gtk_widget_is_sensitive(self.browserAddButton))
                    return FALSE;
                auto *menu = g_object_get_data(G_OBJECT(widget), "media-menu");
                gtk_menu_popup_at_widget(GTK_MENU(menu), widget, GDK_GRAVITY_NORTH_WEST,
                    GDK_GRAVITY_NORTH_WEST, nullptr);
                return TRUE;
            }), this);
    pack(footer, browserAddButton);
    pack(panel, footer);
    std::error_code ignored;
    const auto *videos = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS);
    const std::string fallback =
        videos && fs::is_directory(fs::u8path(videos), ignored) ? videos : g_get_home_dir();
    const bool restore = !workspace.mediaDirectory.empty() &&
                         fs::is_directory(fs::u8path(workspace.mediaDirectory), ignored);
    refreshMediaBrowser(restore ? workspace.mediaDirectory : fallback);
    return panel;
}

void Window::reloadMediaBrowser()
{
    const bool restoreFocus = gtk_widget_has_focus(mediaBrowser);
    auto *view = GTK_TREE_VIEW(mediaBrowser);
    auto *selection = gtk_tree_view_get_selection(view);
    auto *model = GTK_TREE_MODEL(browserModel);
    GtkTreePath *cursor = nullptr;
    GtkTreeIter row;
    gchar *focusedPath = nullptr;
    gtk_tree_view_get_cursor(view, &cursor, nullptr);
    if (cursor)
    {
        if (gtk_tree_model_get_iter(model, &row, cursor))
            gtk_tree_model_get(model, &row, 2, &focusedPath, -1);
        gtk_tree_path_free(cursor);
    }
    std::vector<std::string> paths;
    gtk_tree_selection_selected_foreach(selection,
        +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *row, gpointer data)
        {
            gchar *path = nullptr;
            gtk_tree_model_get(model, row, 2, &path, -1);
            static_cast<std::vector<std::string> *>(data)->emplace_back(path);
            g_free(path);
        },
        &paths);
    refreshMediaBrowser(workspace.mediaDirectory, false, focusedPath ? fs::u8path(focusedPath) : fs::path{});
    std::vector<GtkTreeIter> selectedRows;
    bool restoredCursor = false;
    for (auto valid = gtk_tree_model_get_iter_first(model, &row); valid;
         valid = gtk_tree_model_iter_next(model, &row))
    {
        gchar *path = nullptr;
        gtk_tree_model_get(model, &row, 2, &path, -1);
        if (focusedPath && g_strcmp0(focusedPath, path) == 0)
        {
            cursor = gtk_tree_model_get_path(model, &row);
            gtk_tree_view_set_cursor(view, cursor, nullptr, false);
            gtk_tree_view_scroll_to_cell(view, cursor, nullptr, false, 0, 0);
            gtk_tree_path_free(cursor);
            gtk_tree_selection_unselect_all(selection);
            restoredCursor = true;
        }
        if (std::find(paths.begin(), paths.end(), path) != paths.end())
            selectedRows.push_back(row);
        g_free(path);
    }
    if (restoreFocus && !restoredCursor)
    {
        if (!selectedRows.empty() || gtk_tree_model_get_iter_first(model, &row))
        {
            auto *fallback = gtk_tree_model_get_path(model, selectedRows.empty() ? &row : &selectedRows.front());
            gtk_tree_view_set_cursor(view, fallback, nullptr, false);
            gtk_tree_view_scroll_to_cell(view, fallback, nullptr, false, 0, 0);
            gtk_tree_path_free(fallback);
            gtk_tree_selection_unselect_all(selection);
        }
        else
            gtk_widget_grab_focus(browserPath);
    }
    for (auto &selected : selectedRows)
        gtk_tree_selection_select_iter(selection, &selected);
    g_free(focusedPath);
}

void Window::refreshMediaBrowser(const std::string &path, bool keepPathOnError, const fs::path &previousFolder)
{
    try
    {
        if (path.empty())
            throw std::runtime_error("Choose an existing media folder");
        const auto directory = mediaFolderPath(fs::absolute(fs::u8path(path)));
        if (!fs::is_directory(directory))
            throw std::runtime_error("Choose an existing media folder");
        const auto [files, total] = listMediaFolder(directory,
            [](const fs::path &path)
            {
                return path.filename().native().front() != '.';
            }, previousFolder);
        const bool truncated = total > files.size();
        gtk_entry_set_text(GTK_ENTRY(browserPath), directory.u8string().c_str());
        gtk_list_store_clear(browserModel);
        for (const auto &[filePath, isDirectory] : files)
        {
            GtkTreeIter iter;
            gtk_list_store_append(browserModel, &iter);
            const auto path = filePath.u8string();
            const auto name = filePath.filename().u8string();
            const char *icon = isDirectory ? "folder-symbolic" : "text-x-generic-symbolic";
            if (!isDirectory)
            {
                auto *type = g_content_type_guess(name.c_str(), nullptr, 0, nullptr);
                const auto extension = filePath.extension().u8string();
                const bool transportStream = g_ascii_strcasecmp(extension.c_str(), ".ts") == 0 ||
                    g_ascii_strcasecmp(extension.c_str(), ".m2ts") == 0 ||
                    g_ascii_strcasecmp(extension.c_str(), ".mts") == 0;
                if (transportStream || g_str_has_prefix(type, "video/"))
                    icon = "video-x-generic-symbolic";
                else if (g_str_has_prefix(type, "audio/"))
                    icon = "audio-x-generic-symbolic";
                g_free(type);
            }
            auto *tooltip = g_markup_escape_text(path.c_str(), -1);
            gtk_list_store_set(browserModel, &iter, 0, icon, 1, name.c_str(), 2, path.c_str(),
                3, tooltip, 4, gboolean(isDirectory), -1);
            g_free(tooltip);
        }
        const auto count = mediaFolderSummary(files, total);
        gtk_widget_set_visible(browserEmptyHint, files.empty());
        gtk_label_set_text(GTK_LABEL(browserCount), count.c_str());
        gtk_style_context_remove_class(gtk_widget_get_style_context(browserCount), GTK_STYLE_CLASS_ERROR);
        atk_object_set_description(gtk_widget_get_accessible(browserPath), "");
        gtk_widget_set_visible(browserAllFilesButton, truncated);
        const auto countHelp = mediaFolderSummaryHelp(count, files.empty(), truncated);
        gtk_widget_set_tooltip_text(browserCount, countHelp.c_str());
        const bool hasParent = directory != directory.root_path();
        gtk_widget_set_sensitive(browserUpButton, hasParent);
        gtk_label_set_text(GTK_LABEL(browserEmptyHint),
            ui::tr(hasParent ? "No visible items. Go up or choose another folder."
                             : "No visible items. Choose another folder."));
        workspace.mediaDirectory = directory.u8string();
        gtk_widget_set_sensitive(browserOpenFolderButton, true);
    }
    catch (const std::exception &e)
    {
        if (!keepPathOnError)
            gtk_entry_set_text(GTK_ENTRY(browserPath), workspace.mediaDirectory.c_str());
        gtk_widget_hide(browserEmptyHint);
        gtk_label_set_text(GTK_LABEL(browserCount), ui::tr("Could not open folder"));
        gtk_style_context_add_class(gtk_widget_get_style_context(browserCount), GTK_STYLE_CLASS_ERROR);
        gchar *detail = g_utf8_make_valid(ui::tr(e.what()), -1);
        std::string help(detail);
        if (keepPathOnError && !workspace.mediaDirectory.empty())
            help += ui::tr(" Correct the path or press Esc to return to the current folder.");
        gtk_widget_set_tooltip_text(browserCount, help.c_str());
        const auto description = std::string(ui::tr("Could not open folder")) + ". " + help;
        atk_object_set_description(gtk_widget_get_accessible(browserPath), description.c_str());
        if (logBuffer)
            appendLog(ui::formatText("Media browser: {}", {detail}));
        g_free(detail);
    }
}

std::vector<std::string> Window::selectedBrowserFiles()
{
    auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(mediaBrowser));
    GList *rows = gtk_tree_selection_get_selected_rows(selection, nullptr);
    std::vector<std::string> paths;
    for (auto *row = rows; row; row = row->next)
    {
        GtkTreeIter iter;
        if (!gtk_tree_model_get_iter(
                GTK_TREE_MODEL(browserModel), &iter, static_cast<GtkTreePath *>(row->data)))
            continue;
        gchar *path = nullptr;
        gboolean directory = false;
        gtk_tree_model_get(GTK_TREE_MODEL(browserModel), &iter, 2, &path, 4, &directory, -1);
        if (path && !directory)
            paths.emplace_back(path);
        g_free(path);
    }
    g_list_free_full(rows, reinterpret_cast<GDestroyNotify>(gtk_tree_path_free));
    return paths;
}

void Window::updateBrowserAddAvailability()
{
    const auto count = selectedBrowserFiles().size();
    const auto label = browserAddLabel(count);
    if (auto *command = g_object_get_data(G_OBJECT(mediaBrowser), "media-add-command"))
        gtk_menu_item_set_label(GTK_MENU_ITEM(command), label.c_str());
    gtk_widget_set_sensitive(browserAddButton, !current && count != 0);
    gtk_button_set_label(GTK_BUTTON(browserAddButton), label.c_str());
    const auto accessibleLabel = count < 2 ? label : browserDropCaption(count);
    auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(mediaBrowser));
    const auto help = browserAddHelp(count, gtk_tree_selection_count_selected_rows(selection), current != nullptr);
    auto *accessible = gtk_widget_get_accessible(browserAddButton);
    atk_object_set_name(accessible, accessibleLabel.c_str());
    atk_object_set_description(accessible, help);
    gtk_widget_set_tooltip_text(browserAddButton, help);
    gtk_widget_set_sensitive(browserAllFilesButton, !current);
}

void Window::addBrowserSelection()
{
    if (!current)
        if (const auto paths = selectedBrowserFiles(); !paths.empty())
        {
            const bool wasEmpty = entries.empty();
            addFiles(paths);
            if (wasEmpty && !entries.empty())
            {
                showWorkspaceSection(workspaceSplit);
                gtk_widget_grab_focus(queueView);
            }
        }
}

void Window::chooseMediaFolder()
{
    if (current)
        return;
    auto *dialog = gtk_file_chooser_native_new(ui::tr("Media Browser Folder"), GTK_WINDOW(window),
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, ui::tr("Open"), ui::tr("Cancel"));
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), workspace.mediaDirectory.c_str());
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path)
            refreshMediaBrowser(path);
        g_free(path);
    }
    g_object_unref(dialog);
}

GtkWidget *Window::buildPresetBrowser()
{
    auto *panel = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(panel), "workspace-panel");
    auto *heading = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_name(heading, "preset-browser-heading");
    pack(heading, header(ui::tr("Preset Browser")), true);
    presetTransferButton = gtk_menu_button_new();
    gtk_widget_set_name(presetTransferButton, "preset-file-actions");
    gtk_widget_set_valign(presetTransferButton, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(presetTransferButton), "panel-header-action");
    gtk_button_set_label(GTK_BUTTON(presetTransferButton), "…");
    gtk_widget_set_tooltip_text(presetTransferButton, ui::tr("Import or export a user preset"));
    atk_object_set_name(gtk_widget_get_accessible(presetTransferButton), ui::tr("Preset file actions"));
    auto *transferMenu = gtk_menu_new();
    auto *importItem = gtk_menu_item_new_with_label(ui::tr("Import Preset…"));
    exportPresetPanelItem = gtk_menu_item_new_with_label(ui::tr("Export Selected Preset…"));
    gtk_menu_shell_append(GTK_MENU_SHELL(transferMenu), importItem);
    gtk_menu_shell_append(GTK_MENU_SHELL(transferMenu), exportPresetPanelItem);
    g_signal_connect(importItem, "activate",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p) { static_cast<Window *>(p)->transferPreset(true); }), this);
    g_signal_connect(exportPresetPanelItem, "activate",
        G_CALLBACK(+[](GtkMenuItem *, gpointer p) { static_cast<Window *>(p)->transferPreset(false); }), this);
    gtk_widget_show_all(transferMenu);
    gtk_menu_button_set_popup(GTK_MENU_BUTTON(presetTransferButton), transferMenu);
    pack(heading, presetTransferButton);
    pack(panel, heading);
    auto *toolbar = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 8);
    savePresetButton = action(ui::tr("Save"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->savePreset();
            }),
        this);
    gtk_widget_set_name(savePresetButton, "save-preset");
    gtk_widget_set_tooltip_text(savePresetButton, ui::tr("Save encoding preset (Ctrl+S)"));
    deletePresetButton = action(ui::tr("Delete"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                static_cast<Window *>(p)->deletePreset();
            }),
        this);
    gtk_widget_set_tooltip_text(deletePresetButton, ui::tr("Delete the selected user preset"));
    presetSearch = gtk_search_entry_new();
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(presetSearch), GTK_ENTRY_ICON_PRIMARY, "edit-find-symbolic");
    gtk_entry_set_icon_activatable(GTK_ENTRY(presetSearch), GTK_ENTRY_ICON_PRIMARY, false);
    gtk_entry_set_width_chars(GTK_ENTRY(presetSearch), 8);
    gtk_entry_set_placeholder_text(GTK_ENTRY(presetSearch), ui::tr("Search presets"));
    gtk_widget_set_tooltip_text(presetSearch, presetSearchHelp(false, 0, {}).c_str());
    gtk_widget_set_name(presetSearch, "preset-search");
    pack(toolbar, presetSearch, true);
    pack(toolbar, savePresetButton);
    pack(toolbar, deletePresetButton);
    pack(panel, toolbar);
    presetModel = gtk_tree_store_new(6, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_BOOLEAN,
        G_TYPE_STRING, G_TYPE_STRING);
    presetView = gtk_tree_view_new_with_model(GTK_TREE_MODEL(presetModel));
    gtk_widget_set_name(presetView, "preset-browser");
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(presetView), false);
    gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(presetView), 4);
    auto *text = gtk_cell_renderer_text_new();
    g_object_set(text, "ellipsize", PANGO_ELLIPSIZE_END, nullptr);
    gtk_tree_view_append_column(GTK_TREE_VIEW(presetView),
        gtk_tree_view_column_new_with_attributes("Preset", text, "text", 0, "sensitive", 3, nullptr));
    gtk_tree_selection_set_select_function(gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)),
        +[](GtkTreeSelection *, GtkTreeModel *model, GtkTreePath *path, gboolean selected,
            gpointer) -> gboolean
        {
            GtkTreeIter iter;
            gboolean available = false;
            if (gtk_tree_model_get_iter(model, &iter, path))
                gtk_tree_model_get(model, &iter, 3, &available, -1);
            return selected || available;
        }, nullptr, nullptr);
    auto *results = gtk_overlay_new();
    presetScroll = scroll(presetView);
    gtk_container_add(GTK_CONTAINER(results), presetScroll);
    presetEmpty = box(GTK_ORIENTATION_VERTICAL);
    auto *emptyMessage = gtk_label_new(ui::tr("No presets match your search."));
    gtk_label_set_line_wrap(GTK_LABEL(emptyMessage), true);
    gtk_label_set_justify(GTK_LABEL(emptyMessage), GTK_JUSTIFY_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(emptyMessage), "muted");
    pack(presetEmpty, emptyMessage);
    auto *clearSearch = action(ui::tr("Clear search"),
        G_CALLBACK(+[](GtkButton *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                gtk_widget_grab_focus(self.presetSearch);
                gtk_entry_set_text(GTK_ENTRY(self.presetSearch), "");
            }),
        this);
    gtk_widget_set_name(clearSearch, "clear-preset-search");
    gtk_widget_set_halign(clearSearch, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(clearSearch), "link");
    pack(presetEmpty, clearSearch);
    gtk_widget_set_halign(presetEmpty, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(presetEmpty, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(presetEmpty, 12);
    gtk_widget_set_margin_end(presetEmpty, 12);
    gtk_widget_show_all(presetEmpty);
    gtk_widget_set_no_show_all(presetEmpty, true);
    gtk_widget_hide(presetEmpty);
    gtk_overlay_add_overlay(GTK_OVERLAY(results), presetEmpty);
    pack(panel, results, true);
    appliedPresetCaption = label("");
    gtk_widget_set_name(appliedPresetCaption, "applied-preset-caption");
    gtk_label_set_ellipsize(GTK_LABEL(appliedPresetCaption), PANGO_ELLIPSIZE_END);
    gtk_widget_set_no_show_all(appliedPresetCaption, true);
    pack(panel, appliedPresetCaption);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)), "changed",
        G_CALLBACK(+[](GtkTreeSelection *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                self.updatePresetActions(self.current != nullptr);
                self.applyBrowserPreset();
            }),
        this);
    g_signal_connect(presetSearch, "search-changed",
        G_CALLBACK(+[](GtkSearchEntry *, gpointer p)
            {
                static_cast<Window *>(p)->refreshPresetBrowser();
            }),
        this);
    const auto presetSearchKey = +[](GtkWidget *widget, GdkEventKey *event, gpointer p) -> gboolean
    {
        auto &self = *static_cast<Window *>(p);
        auto *entry = GTK_ENTRY(self.presetSearch);
        if (widget == self.presetSearch && event->keyval == GDK_KEY_Down &&
            !(event->state & gtk_accelerator_get_default_mod_mask()) &&
            !trimPresetSearch(gtk_entry_get_text(entry)).empty())
        {
            self.refreshPresetBrowser();
            if (gtk_widget_get_visible(self.presetScroll))
            {
                gtk_widget_grab_focus(self.presetView);
                return TRUE;
            }
        }
        if (event->keyval != GDK_KEY_Escape || !gtk_entry_get_text_length(entry))
            return FALSE;
        gtk_widget_grab_focus(self.presetSearch);
        gtk_entry_set_text(entry, "");
        return TRUE;
    };
    g_signal_connect(presetSearch, "key-press-event", G_CALLBACK(presetSearchKey), this);
    g_signal_connect(presetView, "key-press-event", G_CALLBACK(presetSearchKey), this);
    g_signal_connect(presetSearch, "activate",
        G_CALLBACK(+[](GtkEntry *entry, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || trimPresetSearch(gtk_entry_get_text(entry)).empty())
                    return;
                // The search-changed signal can still be pending when Enter is pressed.
                self.refreshPresetBrowser();
                struct Match
                {
                    GtkTreeIter row{};
                    unsigned count = 0;
                    gint codec = -1;
                } match;
                gtk_tree_model_foreach(GTK_TREE_MODEL(self.presetModel),
                    +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *row, gpointer data) -> gboolean
                    {
                        gint codec = -1;
                        gchar *name = nullptr;
                        gtk_tree_model_get(model, row, 1, &name, 2, &codec, -1);
                        const bool leaf = codec >= 0 || (name && *name);
                        g_free(name);
                        auto &match = *static_cast<Match *>(data);
                        if (!leaf)
                            return FALSE;
                        match.row = *row;
                        match.codec = codec;
                        return ++match.count > 1;
                    },
                    &match);
                if (match.count != 1)
                    return;
                if (match.codec >= 0)
                    if (const auto reason = codecUnavailableReason(match.codec); !reason.empty())
                    {
                        self.error(presetUnavailableHelp(codecs().at(match.codec), reason, true));
                        return;
                    }
                auto *selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(self.presetView));
                if (gtk_tree_selection_iter_is_selected(selection, &match.row))
                    self.applyBrowserPreset();
                else
                    gtk_tree_selection_select_iter(selection, &match.row);
            }),
        this);
    const auto rememberExpansion = +[](GtkTreeView *view, GtkTreeIter *row, GtkTreePath *path,
                                      gpointer p)
    {
        auto &self = *static_cast<Window *>(p);
        if (self.refreshingPresets ||
            !trimPresetSearch(gtk_entry_get_text(GTK_ENTRY(self.presetSearch))).empty())
            return;
        auto *model = gtk_tree_view_get_model(view);
        gchar *name = nullptr;
        gtk_tree_model_get(model, row, 5, &name, -1);
        const bool expanded = gtk_tree_view_row_expanded(view, path);
        self.presetExpansion[name] = expanded;
        const bool restoreChildren = expanded && std::string(name) == "System Presets";
        g_free(name);
        GtkTreeIter child;
        if (restoreChildren && gtk_tree_model_iter_children(model, &child, row))
            do
            {
                gchar *group = nullptr;
                gtk_tree_model_get(model, &child, 5, &group, -1);
                const auto previous = self.presetExpansion.find(group);
                g_free(group);
                if (previous != self.presetExpansion.end() && previous->second)
                {
                    auto *childPath = gtk_tree_model_get_path(model, &child);
                    gtk_tree_view_expand_row(view, childPath, false);
                    gtk_tree_path_free(childPath);
                }
            } while (gtk_tree_model_iter_next(model, &child));
    };
    g_signal_connect(presetView, "row-expanded", G_CALLBACK(rememberExpansion), this);
    g_signal_connect(presetView, "row-collapsed", G_CALLBACK(rememberExpansion), this);
    g_signal_connect(presetView, "row-activated",
        G_CALLBACK(+[](GtkTreeView *view, GtkTreePath *path, GtkTreeViewColumn *, gpointer p)
            {
                auto &self = *static_cast<Window *>(p);
                if (self.current || self.refreshingPresets)
                    return;
                auto *model = gtk_tree_view_get_model(view);
                GtkTreeIter row;
                if (!gtk_tree_model_get_iter(model, &row, path))
                    return;
                gint codec = -1;
                gtk_tree_model_get(model, &row, 2, &codec, -1);
                if (codec >= 0)
                    if (const auto reason = codecUnavailableReason(codec); !reason.empty())
                    {
                        self.error(presetUnavailableHelp(codecs().at(codec), reason, true));
                        return;
                    }
                if (gtk_tree_selection_path_is_selected(gtk_tree_view_get_selection(view), path))
                    self.applyBrowserPreset();
            }),
        this);
    refreshPresetBrowser();
    return panel;
}

void Window::refreshPresetBrowser(bool revealApplied)
{
    // Restoring the highlight must keep the saved export settings intact.
    refreshingPresets = true;
    gtk_tree_store_clear(presetModel);
    GtkTreeIter selected{};
    bool found = false;
    const auto search = trimPresetSearch(gtk_entry_get_text(GTK_ENTRY(presetSearch)));
    const auto terms = presetSearchTerms(search);
    std::size_t resultCount = 0;
    std::string resultUnavailableReason;
    auto add = [&](GtkTreeIter *parent, const std::string &name, const std::string &path, int codec)
    {
        GtkTreeIter iter;
        gtk_tree_store_append(presetModel, &iter, parent);
        const auto reason = codec < 0 ? std::string{} : codecUnavailableReason(codec);
        const auto unavailableHelp = reason.empty() ? std::string{} : presetUnavailableHelp(codecs()[codec], reason);
        if (!search.empty() && (codec >= 0 || !path.empty()) && ++resultCount == 1)
            resultUnavailableReason = unavailableHelp;
        const bool available = reason.empty();
        const bool group = codec < 0 && path.empty();
        const std::string title = group ? ui::tr(name.c_str()) : name;
        const auto label = available ? title : title + " (" + ui::tr("unavailable") + ")";
        auto details = title;
        if (codec >= 0)
            details += "\n" + presetEncoderDescription(codecs()[codec]);
        if (!available)
            details += "\n" + unavailableHelp;
        auto *tooltip = g_markup_escape_text(details.c_str(), -1);
        gtk_tree_store_set(presetModel, &iter, 0, label.c_str(), 1, path.c_str(), 2, codec,
            3, int(available), 4, tooltip, 5, name.c_str(), -1);
        g_free(tooltip);
        const auto id = codec >= 0 ? "system:" + name : "user:" + path;
        if (available && (codec >= 0 || !path.empty()) && id == workspace.selectedPreset)
        {
            selected = iter;
            found = true;
        }
        return iter;
    };
    auto user = add(nullptr, "User Presets", "", -1);
    try
    {
        for (const auto &name : savedPresets())
            if (matches(name + " User Presets " + ui::tr("User Presets"), terms))
                add(&user, name, name, -1);
    }
    catch (const std::exception &e)
    {
        if (logBuffer)
            appendLog(e.what());
    }
    auto system = add(nullptr, "System Presets", "", -1);
    std::map<std::string, GtkTreeIter> groups;
    for (size_t index = 0; index < codecs().size(); ++index)
    {
        const auto &preset = codecs()[index];
        const std::string group = presetGroup(preset);
        if (!matches(presetSearchText(preset, group), terms))
            continue;
        if (!groups.count(group))
            groups.emplace(group, add(&system, group, "", -1));
        add(&groups.at(group), preset.name, "", int(index));
    }
    auto *model = GTK_TREE_MODEL(presetModel);
    const bool hasUserMatches = gtk_tree_model_iter_has_child(model, &user);
    const bool noMatches = !search.empty() && groups.empty() && !hasUserMatches;
    if (!search.empty())
    {
        if (!hasUserMatches)
            gtk_tree_store_remove(presetModel, &user);
        if (groups.empty())
            gtk_tree_store_remove(presetModel, &system);
    }
    gtk_widget_set_no_show_all(presetScroll, noMatches);
    gtk_widget_set_visible(presetScroll, !noMatches);
    gtk_widget_set_visible(presetEmpty, noMatches);
    const auto searchHelp = presetSearchHelp(!search.empty(), resultCount, resultUnavailableReason);
    gtk_widget_set_tooltip_text(presetSearch, searchHelp.c_str());
    atk_object_set_description(gtk_widget_get_accessible(presetSearch), searchHelp.c_str());
    auto *view = GTK_TREE_VIEW(presetView);
    const auto expand = [&](const std::string &name, GtkTreeIter &row, bool defaultExpanded)
    {
        if (revealApplied && found && gtk_tree_store_is_ancestor(presetModel, &row, &selected))
            presetExpansion[name] = true;
        const auto previous = presetExpansion.find(name);
        if (previous == presetExpansion.end() ? defaultExpanded : previous->second)
        {
            auto *path = gtk_tree_model_get_path(model, &row);
            gtk_tree_view_expand_row(view, path, false);
            gtk_tree_path_free(path);
        }
    };
    if (!search.empty())
        gtk_tree_view_expand_all(view);
    else
    {
        expand("User Presets", user, true);
        expand("System Presets", system, true);
        for (auto &[name, group] : groups)
            expand(name, group, found && gtk_tree_store_is_ancestor(presetModel, &group, &selected));
    }
    if (found)
    {
        auto *path = gtk_tree_model_get_path(model, &selected);
        auto *parent = gtk_tree_path_copy(path);
        bool visible = true;
        while (gtk_tree_path_up(parent) && gtk_tree_path_get_depth(parent) > 0)
            visible = visible && gtk_tree_view_row_expanded(view, parent);
        gtk_tree_path_free(parent);
        if (visible)
        {
            gtk_tree_selection_select_path(gtk_tree_view_get_selection(view), path);
            gtk_tree_view_scroll_to_cell(view, path, nullptr, true, 0.5, 0);
        }
        gtk_tree_path_free(path);
    }
    else if (search.empty())
        workspace.selectedPreset.clear();
    refreshingPresets = false;
    updatePresetActions(current != nullptr);
    updatePresetSummary();
}

std::string Window::selectedUserPreset()
{
    GtkTreeIter iter;
    gchar *name = nullptr;
    if (gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)), nullptr, &iter))
        gtk_tree_model_get(GTK_TREE_MODEL(presetModel), &iter, 1, &name, -1);
    const std::string preset = name ? name : "";
    g_free(name);
    return preset;
}

void Window::updatePresetActions(bool busy)
{
    GtkTreeIter iter;
    gint codec = -1;
    if (!busy && gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)), nullptr, &iter))
        gtk_tree_model_get(GTK_TREE_MODEL(presetModel), &iter, 2, &codec, -1);
    const bool userPreset = !busy && !selectedUserPreset().empty();
    gtk_widget_set_sensitive(applyPresetMenuItem, !busy && (codec >= 0 || userPreset));
    gtk_widget_set_sensitive(showAppliedPresetMenuItem, !busy && !workspace.selectedPreset.empty());
    gtk_widget_set_sensitive(savePresetMenuItem, !busy);
    gtk_widget_set_sensitive(importPresetMenuItem, !busy);
    gtk_widget_set_sensitive(exportPresetMenuItem, userPreset);
    gtk_widget_set_sensitive(presetTransferButton, !busy);
    gtk_widget_set_sensitive(exportPresetPanelItem, userPreset);
    gtk_widget_set_sensitive(savePresetButton, !busy);
    gtk_widget_set_sensitive(deletePresetButton, userPreset);
    constexpr auto locked = "Preset controls are unavailable while the queue is running.";
    atk_object_set_description(gtk_widget_get_accessible(savePresetButton),
        ui::tr(busy ? locked : "Save current export settings as a preset."));
    atk_object_set_description(gtk_widget_get_accessible(deletePresetButton),
        ui::tr(busy ? locked : userPreset ? "Delete the selected user preset" : "Select a user preset to delete"));
}

void Window::transferPreset(bool importing)
{
    if (current || closing)
        return;
    const auto selected = importing ? std::string{} : selectedUserPreset();
    if (!importing && selected.empty())
        return;
    auto *dialog = gtk_file_chooser_native_new(ui::tr(importing ? "Import Preset" : "Export Preset"), GTK_WINDOW(window),
        importing ? GTK_FILE_CHOOSER_ACTION_OPEN : GTK_FILE_CHOOSER_ACTION_SAVE,
        ui::tr(importing ? "Import" : "Export"), ui::tr("Cancel"));
    auto *chooser = GTK_FILE_CHOOSER(dialog);
    auto *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, ui::tr("Encoding presets (*.xml)"));
    gtk_file_filter_add_pattern(filter, "*.xml");
    gtk_file_filter_add_pattern(filter, "*.XML");
    gtk_file_chooser_add_filter(chooser, filter);
    if (!importing)
    {
        gtk_file_chooser_set_current_name(chooser, (selected + ".xml").c_str());
        gtk_file_chooser_set_do_overwrite_confirmation(chooser, true);
    }
    std::string filename;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        auto *path = gtk_file_chooser_get_filename(chooser);
        if (path)
            filename = path;
        g_free(path);
    }
    g_object_unref(dialog);
    if (filename.empty() || current || closing)
        return;
    try
    {
        if (importing)
        {
            const auto preset = readUserPresetFile(filename);
            auto presets = loadPresets(presetsPath());
            const auto stem = fs::u8path(filename).stem().u8string();
            auto name = stem;
            for (unsigned copy = 2; presets.count(name); ++copy)
                name = stem + " (" + std::to_string(copy) + ")";
            presets.emplace(name, preset.values());
            savePresets(presetsPath(), presets);
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(showBrowsersMenu), true);
            gtk_entry_set_text(GTK_ENTRY(presetSearch), "");
            presetExpansion["User Presets"] = true;
            refreshPresetBrowser();
            gtk_widget_grab_focus(presetSearch);
            gtk_label_set_text(GTK_LABEL(status), ui::formatText("Imported preset: {}", {name}).c_str());
        }
        else
        {
            std::error_code pathError;
            if (fs::equivalent(fs::u8path(presetsPath()), fs::u8path(filename), pathError))
                throw std::runtime_error(ui::tr("Choose a destination outside the Cine Encoder preset library."));
            Settings preset;
            preset.load(presetsPath(), selected);
            exportUserPresetFile(std::move(preset), filename);
            gtk_label_set_text(GTK_LABEL(status),
                ui::formatText("Exported preset: {}", {fs::u8path(filename).filename().u8string()}).c_str());
        }
    }
    catch (const std::exception &e)
    {
        error(e.what());
    }
}

void Window::deletePreset()
{
    if (current || refreshingPresets)
        return;
    const auto preset = selectedUserPreset();
    if (preset.empty())
    {
        error("Select a user preset to delete");
        return;
    }
    auto *dialog = gtk_message_dialog_new(GTK_WINDOW(window),
        GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", ui::tr("Delete this preset?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
        "%s\n%s", preset.c_str(), ui::tr("Current export settings will be kept."));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), ui::tr("Cancel"), GTK_RESPONSE_CANCEL,
        ui::tr("Delete"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    const auto response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response != GTK_RESPONSE_ACCEPT)
        return;
    try
    {
        auto presets = loadPresets(presetsPath());
        if (presets.erase(preset))
            savePresets(presetsPath(), presets);
        if (workspace.selectedPreset == "user:" + preset)
            workspace.selectedPreset.clear();
        refreshPresetBrowser();
        refreshQueue();
        gtk_widget_grab_focus(presetSearch);
    }
    catch (const std::exception &e)
    {
        error(e.what());
    }
}

void Window::applyBrowserPreset()
{
    if (current || refreshingPresets)
        return;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(presetView)), nullptr, &iter))
        return;
    gchar *path = nullptr, *name = nullptr;
    gint codec = -1;
    gtk_tree_model_get(GTK_TREE_MODEL(presetModel), &iter, 0, &name, 1, &path, 2, &codec, -1);
    const std::string presetName(name), presetPath(path);
    g_free(name);
    g_free(path);
    if (codec < 0 && presetPath.empty())
        return;
    try
    {
        readSettings();
        auto next = settings;
        if (codec >= 0)
        {
            next.selectSystemPreset(codec);
        }
        else
            next.load(presetsPath(), presetPath);
        if (const auto reason = codecUnavailableReason(next.codec); !reason.empty())
        {
            refreshPresetBrowser();
            throw std::runtime_error(presetUnavailableHelp(codecs().at(next.codec), reason, true));
        }
        settings = std::move(next);
        workspace.selectedPreset = codec >= 0 ? "system:" + presetName : "user:" + presetPath;
        if (!trimPresetSearch(gtk_entry_get_text(GTK_ENTRY(presetSearch))).empty())
        {
            presetExpansion[codec >= 0 ? "System Presets" : "User Presets"] = true;
            if (codec >= 0)
                presetExpansion[presetGroup(codecs().at(codec))] = true;
        }
        writeSettings();
        if (settings.audioOnly())
        {
            auto *pages = GTK_NOTEBOOK(settingsBox);
            auto *categories = GTK_FLOW_BOX(settingsCategory);
            for (int index = 0; index < gtk_notebook_get_n_pages(pages); ++index)
                if (g_strcmp0(gtk_notebook_get_tab_label_text(pages, gtk_notebook_get_nth_page(pages, index)),
                        "Audio & subtitles") == 0)
                {
                    gtk_flow_box_select_child(categories, gtk_flow_box_get_child_at_index(categories, index));
                    break;
                }
        }
        refreshQueue();
    }
    catch (const std::exception &e)
    {
        error(e.what());
    }
}

} // namespace cine::gtk
