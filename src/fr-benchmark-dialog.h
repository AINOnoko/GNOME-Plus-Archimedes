/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   GTK 4 / libadwaita front end of the benchmark.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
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

/*
 * fr-benchmark-dialog.h — GTK front end of fr-benchmark (Alt+B).
 */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Presents the benchmark dialog on `parent`. The run itself happens
 * in a GTask thread; Stop or closing the dialog cancels it. */
void fr_benchmark_dialog_show (GtkWindow *parent);

G_END_DECLS
