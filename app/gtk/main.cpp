// SPDX-License-Identifier: GPL-3.0-or-later
#include "application.h"
#include "../about.h"
#include <clocale>
#include <cstring>
#include <iostream>

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--version") == 0)
    {
        std::cout << "Cine Encoder " CINE_ENCODER_VERSION " (GTK3)\n";
        return 0;
    }
    std::setlocale(LC_ALL, "");
    cine::gtk::selectInterfaceLanguage();
    g_set_application_name("Cine Encoder");
    gtk_window_set_default_icon_name("cine-encoder");
    std::unique_ptr<cine::gtk::Window> window;
    auto *app = cine::gtk::createApplication(window);
    const int result = g_application_run(G_APPLICATION(app), argc, argv);
    window.reset();
    g_object_unref(app);
    return result;
}
