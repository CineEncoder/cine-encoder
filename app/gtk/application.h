// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "window.h"

namespace cine::gtk
{
void selectInterfaceLanguage();
// The window owner must outlive the application signal handlers.
GtkApplication *createApplication(std::unique_ptr<Window> &window);
}
