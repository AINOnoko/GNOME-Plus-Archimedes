/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   in-place ZIP editing.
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
 * fr-zip-edit.h — in-place editing of ZIP archives without repacking.
 *
 * Adding, deleting and renaming entries of a ZIP archive does not
 * require decompressing anything: every entry is an independent
 * compressed stream located through the central directory. This
 * module rewrites only what changes:
 *
 *   - append: new entries are written where the old central directory
 *     was, followed by the (verbatim) old directory records, the new
 *     records and a fresh end-of-central-directory; O(new data);
 *   - raw copy: for deletions, renames and replacements the surviving
 *     entries' local headers and compressed payloads are copied as-is
 *     (copy_file_range when the kernel allows) into a temporary file
 *     in the same folder, which replaces the archive with rename(2).
 *
 * Both paths keep the original untouched on error or cancellation:
 * the temporary file is unlinked; an interrupted append restores the
 * saved directory bytes and truncates the file back to its length.
 *
 * The parser is strict and the caller falls back to the libarchive
 * rewrite when fr_zip_editor_open() declines: multi-disk archives,
 * encrypted entries (traditional or AES), strong-encryption and
 * patched-data flags, prepended data (self-extractors), inconsistent
 * offsets or anything else that looks unusual. Zip64 archives and
 * entries are read and written.
 */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct _FrZipEditor FrZipEditor;

/* Decides what happens to the existing entries. `key` is the
 * sanitized entry path (no trailing slash for folders); entries with
 * no sanitizable path are always copied verbatim. */
typedef struct
{
  gboolean  (*is_excluded) (const gchar *key, gpointer user_data);
  gchar    *(*renamed)     (const gchar *key, gpointer user_data); /* new path or NULL */
  gpointer    user_data;
} FrZipEditRules;

/* Byte-level progress while entries are copied or compressed. */
typedef void (*FrZipProgressFunc) (guint64      bytes_delta,
                                   const gchar *entry,
                                   gpointer     user_data);

/* TRUE unless ARCHIMEDES_ZIP_FASTPATH is "0". */
gboolean      fr_zip_edit_enabled      (void);

/* Parses the archive. NULL (no error set) when the fast path cannot
 * handle this file; the reason goes to g_debug(). */
FrZipEditor  *fr_zip_editor_open       (const gchar *path);

/* Starts the edit. Entries dropped or renamed by `rules` force the
 * copying path; otherwise new entries are appended in place.
 * `compression_level` is 0..9, or -1 for zlib's default. */
gboolean      fr_zip_editor_begin      (FrZipEditor          *editor,
                                        const FrZipEditRules *rules,
                                        gint                  compression_level,
                                        GCancellable         *cancellable,
                                        FrZipProgressFunc     progress,
                                        gpointer              progress_data,
                                        GError              **error);

/* New entries. Regular files are written as begin_file / write... /
 * end_file; the data is deflated unless the name's extension marks an
 * already compressed format or compression is 0, and stored anyway
 * when deflate does not shrink it. `source` may be NULL; when given,
 * it is re-read to store the file after a failed deflate attempt. */
gboolean      fr_zip_editor_add_dir    (FrZipEditor  *editor,
                                        const gchar  *archive_path,
                                        guint32       mode,
                                        gint64        mtime,
                                        GError      **error);
gboolean      fr_zip_editor_add_symlink(FrZipEditor  *editor,
                                        const gchar  *archive_path,
                                        const gchar  *target,
                                        gint64        mtime,
                                        GError      **error);
gboolean      fr_zip_editor_begin_file (FrZipEditor  *editor,
                                        const gchar  *archive_path,
                                        GFile        *source,
                                        guint64       expected_size,
                                        guint32       mode,
                                        gint64        mtime,
                                        GError      **error);
gboolean      fr_zip_editor_write      (FrZipEditor  *editor,
                                        const void   *data,
                                        gsize         len,
                                        GError      **error);
gboolean      fr_zip_editor_end_file   (FrZipEditor  *editor,
                                        GError      **error);

/* Replaces the archive comment written by commit (the original one is
 * kept otherwise). `comment` is UTF-8/CP437 text up to 65535 bytes. */
gboolean      fr_zip_editor_set_comment(FrZipEditor  *editor,
                                        const gchar  *comment,
                                        GError      **error);

/* Convenience: sets the comment of an existing archive in place
 * (central directory and end record are rewritten, nothing else). */
gboolean      fr_zip_set_comment       (const gchar  *path,
                                        const gchar  *comment,
                                        GError      **error);

/* Writes the central directory and the end records, fsyncs and makes
 * the result the archive (rename, or in place). On failure the
 * original archive is intact. */
gboolean      fr_zip_editor_commit     (FrZipEditor  *editor,
                                        GError      **error);

/* Undoes whatever was started (temporary file, overwritten tail). Safe
 * to call at any time, also after commit (no-op then). */
void          fr_zip_editor_abort      (FrZipEditor  *editor);

void          fr_zip_editor_free       (FrZipEditor  *editor);

/* Statistics for logs/benchmarks. */
guint         fr_zip_editor_get_entry_count (FrZipEditor *editor);
gboolean      fr_zip_editor_is_in_place     (FrZipEditor *editor);

G_END_DECLS
