#pragma once

#include <gtk/gtk.h>
#include <adwaita.h>
#include <gio/gio.h>

G_BEGIN_DECLS

#define FR_TYPE_WINDOW (fr_window_get_type ())

G_DECLARE_FINAL_TYPE (FrWindow, fr_window, FR, WINDOW, AdwApplicationWindow);

GtkWidget *fr_window_new        (GtkApplication *application);

/* Open an archive file in this window. */
void       fr_window_open_file  (FrWindow *self,
                                 GFile    *file);

G_END_DECLS
