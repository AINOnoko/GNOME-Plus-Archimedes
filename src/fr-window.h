/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-window.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2007 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   public window API reduced to the GTK 4 implementation.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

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
