// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/timecode.h"
#include "localization.h"
#include <gtk/gtk.h>

namespace cine::gtk
{
using cine::parseTimecode;
using cine::timecode;

inline GtkWidget *timeSpin()
{
    auto *spin = gtk_spin_button_new_with_range(0, 864000, 0.04);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(spin), false);
    gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_IF_VALID);
    gtk_entry_set_width_chars(GTK_ENTRY(spin), 15);
    gtk_style_context_add_class(gtk_widget_get_style_context(spin), "timecode-input");
    const auto *format = ui::tr("HH:MM:SS.mmm, MM:SS.mmm or seconds");
    gtk_widget_set_tooltip_text(spin, format);
    atk_object_set_description(gtk_widget_get_accessible(spin), format);
    g_signal_connect(spin, "output",
        G_CALLBACK(+[](GtkSpinButton *widget, gpointer) -> gboolean
            {
                gtk_entry_set_text(
                    GTK_ENTRY(widget), timecode(gtk_spin_button_get_value(widget)).c_str());
                return true;
            }),
        nullptr);
    g_signal_connect(spin, "input",
        G_CALLBACK(+[](GtkSpinButton *widget, double *value, gpointer) -> gint
            {
                return parseTimecode(gtk_entry_get_text(GTK_ENTRY(widget)), *value)
                           ? TRUE
                           : GTK_INPUT_ERROR;
            }),
        nullptr);
    return spin;
}
} // namespace cine::gtk
