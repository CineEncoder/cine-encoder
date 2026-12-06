// SPDX-License-Identifier: GPL-3.0-or-later
#include "application.h"
#include "../localization.h"

void cine::gtk::selectInterfaceLanguage()
{
    ui::language = ui::Language::Source;
    for (auto tag = g_get_language_names(); *tag; ++tag)
    {
        const auto language = ui::matchLanguage(*tag);
        if (language != ui::Language::Source)
        {
            ui::language = language;
            break;
        }
    }
}

GtkApplication *cine::gtk::createApplication(std::unique_ptr<Window> &window)
{
    GtkApplication *app =
        gtk_application_new("io.github.CineEncoder.cine-encoder", G_APPLICATION_HANDLES_OPEN);
    g_signal_connect(app, "activate",
        G_CALLBACK(+[](GtkApplication *app, gpointer data)
            {
                auto &window = *static_cast<std::unique_ptr<cine::gtk::Window> *>(data);
                if (!window || !window->widget())
                    window.reset(new cine::gtk::Window(app));
                auto *mainWindow = GTK_WINDOW(window->widget());
                if (auto *surface = gtk_widget_get_window(window->widget()); surface &&
                    (gdk_window_get_state(surface) & GDK_WINDOW_STATE_ICONIFIED))
                    gtk_window_deiconify(mainWindow);
                gtk_window_present(mainWindow);
            }),
        &window);
    g_signal_connect(app, "open",
        G_CALLBACK(+[](GApplication *app, GFile **files, gint count, const gchar *, gpointer data)
            {
                g_application_activate(app);
                auto &window = *static_cast<std::unique_ptr<cine::gtk::Window> *>(data);
                std::vector<std::string> paths;
                for (int i = 0; i < count; ++i)
                {
                    gchar *path = g_file_get_path(files[i]);
                    if (path)
                        paths.emplace_back(path);
                    g_free(path);
                }
                window->openFiles(std::move(paths));
            }),
        &window);
    return app;
}
