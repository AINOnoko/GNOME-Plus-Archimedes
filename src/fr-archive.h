/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-archive.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2003, 2012 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   asynchronous libarchive-based API (see fr-archive.c).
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
#include <gio/gio.h>

#include "fr-archive-file.h"

G_BEGIN_DECLS

#define FR_TYPE_ARCHIVE (fr_archive_get_type ())

G_DECLARE_FINAL_TYPE (FrArchive, fr_archive, FR, ARCHIVE, GObject)

#define FR_ARCHIVE_ERROR (fr_archive_error_quark ())

typedef enum
{
  FR_ARCHIVE_ERROR_PASSWORD_NEEDED,
  FR_ARCHIVE_ERROR_UNSUPPORTED_FORMAT,
  FR_ARCHIVE_ERROR_READ_ONLY,
  FR_ARCHIVE_ERROR_CORRUPT,
} FrArchiveError;

GQuark fr_archive_error_quark (void);

/* ------------------------------------------------------------------ */
/* Archive formats                                                    */

typedef struct
{
  const gchar *id;              /* "zip", "tar.gz", …                 */
  const gchar *label;           /* translatable label                 */
  const gchar *extension;       /* ".zip", ".tar.gz", …               */
  const gchar *write_format;    /* libarchive write format name       */
  const gchar *write_filter;    /* libarchive write filter name/NULL  */
  gboolean     writable;
  gboolean     can_encrypt;
} FrFormatInfo;

/* Labels in this table are _() strings in fr-archive.c. */
guint                 fr_archive_get_n_formats   (void);
const FrFormatInfo   *fr_archive_get_format_info (guint i);
const FrFormatInfo   *fr_archive_format_info_by_id       (const gchar *id);
const FrFormatInfo   *fr_archive_format_info_by_filename (const gchar *filename);

/* ------------------------------------------------------------------ */
/* Options / extraction items                                         */

typedef struct _FrArchiveOptions FrArchiveOptions;

struct _FrArchiveOptions
{
  gchar *format_id;
  gint   compression_level;     /* -1 = library default, 0 = store    */
  gchar *password;              /* may be NULL                        */
};

FrArchiveOptions *fr_archive_options_new  (const gchar *format_id,
                                           gint         compression_level,
                                           const gchar *password);
FrArchiveOptions *fr_archive_options_copy (const FrArchiveOptions *options);
void              fr_archive_options_free (FrArchiveOptions *options);

typedef struct _FrExtractItem FrExtractItem;

struct _FrExtractItem
{
  FrArchiveFile *file;          /* borrowed reference (owned by store) */
  gchar         *target_path;   /* absolute path on disk to write to   */
};

FrExtractItem *fr_extract_item_new  (FrArchiveFile *file,
                                     const gchar   *target_path);
void           fr_extract_item_free (gpointer item);

/* Expand a selection into the complete list of items to extract:
 * every selected entry plus all descendants of selected directories.
 * `target_roots` is parallel to `top_level_files` and holds the
 * on-disk path for each top entry (a NULL entry skips that top).
 * Descendants are placed below their top's root with their relative
 * path sanitized. Runs in a single pass over the listing. */
GPtrArray     *fr_archive_collect_extract_items (FrArchive *self,
                                                 GPtrArray *top_level_files,
                                                 GPtrArray *target_roots);

/* Called from the worker thread during long operations. Callbacks
 * that touch the UI must marshal back to the main context. */
typedef void (*FrProgressCallback) (double       fraction,
                                    const gchar *current_file,
                                    gpointer     user_data);

/* ------------------------------------------------------------------ */
/* FrArchive                                                          */

FrArchive   *fr_archive_new              (void);
GFile       *fr_archive_get_file         (FrArchive *self);
void         fr_archive_set_file         (FrArchive *self,
                                          GFile     *file);
GListStore  *fr_archive_get_files        (FrArchive *self);
const gchar *fr_archive_get_format_name  (FrArchive *self);
gboolean     fr_archive_get_encrypted    (FrArchive *self);
gboolean     fr_archive_get_writable     (FrArchive *self);
guint        fr_archive_get_file_count   (FrArchive *self);
guint64      fr_archive_get_total_size   (FrArchive *self);
guint64      fr_archive_get_archive_size (FrArchive *self);
const gchar *fr_archive_get_password     (FrArchive *self);
const gchar *fr_archive_get_comment      (FrArchive *self);
void         fr_archive_set_password     (FrArchive *self,
                                          const gchar *password);
const FrFormatInfo *fr_archive_get_writable_format (FrArchive *self);

/* Load (or reload) the contents of the archive file set with
 * fr_archive_set_file(). `password` may be NULL to reuse the
 * password stored on the object. */
void         fr_archive_load_async       (FrArchive         *self,
                                          const gchar       *password,
                                          GCancellable      *cancellable,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_load_finish      (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

/* Create a new, empty archive at `destination`. */
void         fr_archive_create_async     (FrArchive            *self,
                                          GFile                *destination,
                                          FrArchiveOptions     *options,
                                          GCancellable         *cancellable,
                                          GAsyncReadyCallback   callback,
                                          gpointer              user_data);
gboolean     fr_archive_create_finish    (FrArchive            *self,
                                          GAsyncResult         *result,
                                          GError              **error);

/* Extract the given items. Overwrite decisions have already been
 * baked into the target paths by the caller. `items` is a
 * GPtrArray of FrExtractItem (freed by the caller afterwards;
 * the array and its items are deep-copied internally).
 *
 * `destination_dir` is the folder every target path must stay
 * inside of. The backend refuses to write anything that resolves
 * outside of it — lexically ("../") as well as physically (through
 * a symbolic link that a previous entry of the same archive
 * created), so a crafted archive cannot plant files elsewhere. */
void         fr_archive_extract_async    (FrArchive         *self,
                                          const gchar       *destination_dir,
                                          GPtrArray         *items,
                                          GCancellable      *cancellable,
                                          FrProgressCallback progress_callback,
                                          gpointer           progress_data,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_extract_finish   (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

/* Programmatic equivalent of ARCHIMEDES_EXTRACT_THREADS, taking
 * precedence over it: 0 = automatic, 1 = sequential, N = a pool of N
 * workers. Used by the built-in benchmark and self-test. */
void         fr_archive_set_extract_threads (gint threads);

/* Synchronous extraction of arbitrary items. Runs on the calling
 * thread; used for drag-and-drop out of the archive. Same
 * containment rules as fr_archive_extract_async(). */
gboolean     fr_archive_extract_items_sync  (FrArchive     *self,
                                           const gchar   *destination_dir,
                                           GPtrArray     *items,
                                           GCancellable  *cancellable,
                                           GError       **error);

/* Synchronous extraction of a single entry to a fresh temporary
 * folder. Used for "Open" on an entry. Runs on the calling thread.
 * On success `out_path` receives the absolute path of the extracted
 * file (inside the temporary folder); free with g_free(). */
gboolean     fr_archive_extract_to_temp_sync (FrArchive      *self,
                                              FrArchiveFile  *file,
                                              gchar         **out_path,
                                              GError        **error);

/* Add local files/folders to the archive, below `dest_path`
 * ("" for the root). Implemented by rewriting the archive to a
 * temporary file and atomically replacing the original. */
void         fr_archive_add_async        (FrArchive         *self,
                                          GList             *files,
                                          const gchar       *dest_path,
                                          GCancellable      *cancellable,
                                          FrProgressCallback progress_callback,
                                          gpointer           progress_data,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_add_finish       (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

/* Delete entries (rewrites the archive without them). */
void         fr_archive_delete_async     (FrArchive         *self,
                                          GPtrArray         *files,
                                          GCancellable      *cancellable,
                                          FrProgressCallback progress_callback,
                                          gpointer           progress_data,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_delete_finish    (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

/* Rename a single entry (rewrites the archive with the new path). */
void         fr_archive_rename_async     (FrArchive         *self,
                                          FrArchiveFile     *file,
                                          const gchar       *new_full_path,
                                          GCancellable      *cancellable,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_rename_finish    (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

/* Read the whole archive discarding the data; libarchive verifies
 * checksums (CRC32, SHA, …) while doing so. */
void         fr_archive_test_async       (FrArchive         *self,
                                          GCancellable      *cancellable,
                                          FrProgressCallback progress_callback,
                                          gpointer           progress_data,
                                          GAsyncReadyCallback callback,
                                          gpointer           user_data);
gboolean     fr_archive_test_finish      (FrArchive         *self,
                                          GAsyncResult      *result,
                                          GError           **error);

G_END_DECLS
