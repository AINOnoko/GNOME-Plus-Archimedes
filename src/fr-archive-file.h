/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-file-data.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   FileData reimplemented as a GObject (FrArchiveFile).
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

#include <glib-object.h>

G_BEGIN_DECLS

#define FR_TYPE_ARCHIVE_FILE (fr_archive_file_get_type())

G_DECLARE_FINAL_TYPE (FrArchiveFile, fr_archive_file, FR, ARCHIVE_FILE, GObject)

/**
 * FrArchiveFile:
 *
 * One entry of an archive (a file, a folder or a link).
 *
 * This is the GTK 4 replacement for the old `FrFileData` struct:
 * instead of a plain C struct manipulated through the GtkTreeView
 * model, every entry is a proper #GObject that can live in a
 * #GListStore and be consumed by a #GtkListView factory.
 */
FrArchiveFile *fr_archive_file_new          (const gchar *full_path,
                                             guint64      size,
                                             guint64      compressed_size,
                                             gint64       modified,
                                             gboolean     is_directory,
                                             gboolean     is_link,
                                             const gchar *link_target,
                                             guint        mode,
                                             const gchar *owner,
                                             const gchar *group);

const gchar *fr_archive_file_get_full_path        (FrArchiveFile *self);
const gchar *fr_archive_file_get_name             (FrArchiveFile *self);
guint64      fr_archive_file_get_size             (FrArchiveFile *self);
guint64      fr_archive_file_get_compressed_size  (FrArchiveFile *self);
gint64       fr_archive_file_get_modified         (FrArchiveFile *self);
gboolean     fr_archive_file_get_is_directory     (FrArchiveFile *self);
gboolean     fr_archive_file_get_is_link          (FrArchiveFile *self);
const gchar *fr_archive_file_get_link_target      (FrArchiveFile *self);
guint        fr_archive_file_get_mode             (FrArchiveFile *self);
const gchar *fr_archive_file_get_owner            (FrArchiveFile *self);
const gchar *fr_archive_file_get_group            (FrArchiveFile *self);
const gchar *fr_archive_file_get_mime_type        (FrArchiveFile *self);

/* Parent folder inside the archive, "" for the root. */
gchar       *fr_archive_file_get_parent_path      (FrArchiveFile *self);
/* Same, without a copy (valid as long as the object lives). */
const gchar *fr_archive_file_peek_parent_path     (FrArchiveFile *self);

/* Cached helpers for the list view. Natural-order collation key of
 * the display name (g_utf8_collate_key_for_filename, so "file2"
 * sorts before "file10") and the human readable description shown
 * in the Type column. Both are computed on first use and must only
 * be called from the main thread. */
const gchar *fr_archive_file_get_collate_key      (FrArchiveFile *self);
const gchar *fr_archive_file_get_description      (FrArchiveFile *self);

/* Normalize a raw entry path coming from an archive into a path that
 * is safe to join below a destination directory: leading "/" and
 * "./" are dropped, empty and "." components are collapsed. Returns
 * %NULL when the path cannot be made safe (it contains a ".."
 * component, or it is empty after normalization). All lookups in the
 * backend key entries by this normalized form. */
gchar       *fr_archive_file_sanitize_path        (const gchar *path);

G_END_DECLS
