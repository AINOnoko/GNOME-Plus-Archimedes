/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   deterministic data sets and synchronous helpers for the self-test and benchmark.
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
 * fr-workload.c — see fr-workload.h.
 */
#include "fr-config.h"
#include "fr-workload.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Deterministic generators                                           */

/* xorshift64*: fast, decent, and the same on every platform. */
static inline guint64
rng_next (guint64 *state)
{
  guint64 x = *state;

  x ^= x >> 12;
  x ^= x << 25;
  x ^= x >> 27;
  *state = x;
  return x * 0x2545F4914F6CDD1DULL;
}

static const gchar *const words[] = {
  "archive", "entry", "stream", "block", "buffer", "header", "offset",
  "central", "directory", "deflate", "inflate", "dictionary", "window",
  "thread", "worker", "queue", "signal", "handle", "record", "length",
  "checksum", "payload", "segment", "table", "index", "symbol", "code",
  "literal", "match", "distance", "frequency", "huffman", "tree", "leaf",
  "node", "parent", "child", "branch", "root", "path", "name", "size",
  "time", "date", "mode", "owner", "group", "link", "target", "source",
  "destination", "folder", "document", "picture", "music", "video",
  "project", "report", "summary", "result", "measure", "speed", "ratio",
  "the", "a", "an", "of", "to", "in", "for", "with", "and", "or", "but",
  "is", "was", "were", "will", "can", "must", "should", "into", "from",
  "over", "under", "between", "while", "after", "before", "because",
  "Archimedes", "GNOME", "Linux", "kernel", "library", "format", "version",
  "release", "stable", "fast", "slow", "small", "large", "empty", "full",
  "first", "second", "third", "last", "next", "previous", "random", "fixed",
};

/* English-looking prose: sentences of 6–16 words, paragraphs of 3–7
 * sentences, occasional numbers. Compresses roughly 3:1 with deflate
 * and 4:1 with LZMA — a realistic "documents" mix, not a trivial
 * repetition that would make every codec look infinitely fast. */
static gsize
fill_text (guint8 *buf, gsize len, guint64 *rng, guint *sentence_left,
           guint *paragraph_left, gboolean *capitalize)
{
  gsize pos = 0;

  while (pos < len)
    {
      const gchar *w;
      gsize wl;
      guint64 r = rng_next (rng);

      if (*sentence_left == 0)
        {
          *sentence_left = 6 + (guint) (r % 11);
          *capitalize = TRUE;
          if (*paragraph_left == 0)
            {
              *paragraph_left = 3 + (guint) ((r >> 8) % 5);
              if (pos + 2 <= len)
                {
                  buf[pos++] = '\n';
                  buf[pos++] = '\n';
                  continue;
                }
            }
          (*paragraph_left)--;
        }

      if ((r >> 16) % 23 == 0)
        {
          gchar num[24];
          gint n = g_snprintf (num, sizeof num, "%u", (guint) ((r >> 24) % 100000));

          w = num;
          wl = (gsize) n;
          if (pos + wl + 1 > len)
            {
              memset (buf + pos, ' ', len - pos);
              return len;
            }
          memcpy (buf + pos, w, wl);
        }
      else
        {
          w = words[(r >> 20) % G_N_ELEMENTS (words)];
          wl = strlen (w);
          if (pos + wl + 1 > len)
            {
              memset (buf + pos, ' ', len - pos);
              return len;
            }
          memcpy (buf + pos, w, wl);
          if (*capitalize)
            buf[pos] = (guint8) g_ascii_toupper ((gchar) buf[pos]);
        }
      *capitalize = FALSE;
      pos += wl;
      (*sentence_left)--;
      if (*sentence_left == 0)
        {
          buf[pos++] = ((r >> 40) % 9 == 0) ? '?' : '.';
          if (pos < len)
            buf[pos++] = ((r >> 44) % 5 == 0) ? '\n' : ' ';
        }
      else
        buf[pos++] = ((r >> 48) % 17 == 0) ? ',' : ' ';
    }
  return pos;
}

static void
fill_binary (guint8 *buf, gsize len, guint64 *rng)
{
  gsize i = 0;

  for (; i + 8 <= len; i += 8)
    {
      guint64 v = rng_next (rng);
      memcpy (buf + i, &v, 8);
    }
  if (i < len)
    {
      guint64 v = rng_next (rng);
      memcpy (buf + i, &v, len - i);
    }
}

static gboolean
write_generated (const gchar   *path,
                 guint64        seed,
                 guint64        size,
                 gboolean       compressible,
                 gchar        **out_sha256,
                 GCancellable  *cancellable,
                 GError       **error)
{
  GFile *file = g_file_new_for_path (path);
  GFileOutputStream *out;
  GChecksum *sum = g_checksum_new (G_CHECKSUM_SHA256);
  guint8 *buf;
  const gsize chunk = 256 * 1024;
  guint64 rng = seed | 1;
  guint64 left = size;
  guint sentence_left = 0, paragraph_left = 0;
  gboolean capitalize = TRUE;
  gboolean ok = TRUE;

  out = g_file_replace (file, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION,
                        cancellable, error);
  g_object_unref (file);
  if (out == NULL)
    {
      g_checksum_free (sum);
      return FALSE;
    }
  buf = g_malloc (chunk);
  while (left > 0 && ok)
    {
      gsize n = (gsize) MIN (left, (guint64) chunk);

      if (compressible)
        fill_text (buf, n, &rng, &sentence_left, &paragraph_left, &capitalize);
      else
        fill_binary (buf, n, &rng);
      g_checksum_update (sum, buf, n);
      ok = g_output_stream_write_all (G_OUTPUT_STREAM (out), buf, n, NULL,
                                      cancellable, error);
      left -= n;
    }
  if (ok)
    ok = g_output_stream_close (G_OUTPUT_STREAM (out), cancellable, error);
  g_free (buf);
  g_object_unref (out);
  if (ok && out_sha256 != NULL)
    *out_sha256 = g_strdup (g_checksum_get_string (sum));
  g_checksum_free (sum);
  return ok;
}

/* ------------------------------------------------------------------ */
/* Workload                                                           */

static void
workload_file_free (gpointer data)
{
  FrWorkloadFile *f = data;

  g_free (f->rel_path);
  g_free (f->sha256);
  g_free (f);
}

static gboolean
add_generated (FrWorkload    *w,
               const gchar   *subdir,
               const gchar   *name,
               guint64        seed,
               guint64        size,
               gboolean       compressible,
               GCancellable  *cancellable,
               GError       **error)
{
  FrWorkloadFile *f = g_new0 (FrWorkloadFile, 1);
  gchar *path;

  f->rel_path = g_build_filename (subdir, name, NULL);
  f->size = size;
  path = g_build_filename (w->root, f->rel_path, NULL);
  if (!write_generated (path, seed, size, compressible, &f->sha256,
                        cancellable, error))
    {
      g_free (path);
      workload_file_free (f);
      return FALSE;
    }
  g_free (path);
  g_ptr_array_add (w->files, f);
  w->total_bytes += size;
  return TRUE;
}

FrWorkload *
fr_workload_generate (const gchar   *root,
                      guint32        seed,
                      guint          n_text,
                      guint64        text_size,
                      guint          n_binary,
                      guint64        binary_size,
                      GCancellable  *cancellable,
                      GError       **error)
{
  FrWorkload *w = g_new0 (FrWorkload, 1);
  gchar *dir;

  w->root = g_strdup (root);
  w->files = g_ptr_array_new_with_free_func (workload_file_free);

  dir = g_build_filename (root, "text", NULL);
  if (g_mkdir_with_parents (dir, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not create the folder “%s”: %s"), dir, g_strerror (errno));
      g_free (dir);
      fr_workload_free (w);
      return NULL;
    }
  g_free (dir);
  dir = g_build_filename (root, "bin", NULL);
  if (g_mkdir_with_parents (dir, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not create the folder “%s”: %s"), dir, g_strerror (errno));
      g_free (dir);
      fr_workload_free (w);
      return NULL;
    }
  g_free (dir);

  for (guint i = 0; i < n_text; i++)
    {
      gchar name[32];

      g_snprintf (name, sizeof name, "document-%02u.txt", i);
      if (!add_generated (w, "text", name, ((guint64) seed << 20) + i,
                          text_size, TRUE, cancellable, error))
        {
          fr_workload_free (w);
          return NULL;
        }
    }
  for (guint i = 0; i < n_binary; i++)
    {
      gchar name[32];

      g_snprintf (name, sizeof name, "blob-%02u.bin", i);
      if (!add_generated (w, "bin", name, ((guint64) seed << 20) + 0x10000 + i,
                          binary_size, FALSE, cancellable, error))
        {
          fr_workload_free (w);
          return NULL;
        }
    }
  return w;
}

gboolean
fr_workload_write_file (const gchar   *path,
                        guint32        seed,
                        guint64        size,
                        gboolean       compressible,
                        GError       **error)
{
  return write_generated (path, ((guint64) seed << 20) + 0x20000, size,
                          compressible, NULL, NULL, error);
}

gchar *
fr_workload_sha256_file (const gchar *path)
{
  GChecksum *sum = g_checksum_new (G_CHECKSUM_SHA256);
  FILE *fp = g_fopen (path, "rb");
  guint8 buf[256 * 1024];
  gsize n;
  gchar *result;

  if (fp == NULL)
    {
      g_checksum_free (sum);
      return NULL;
    }
  while ((n = fread (buf, 1, sizeof buf, fp)) > 0)
    g_checksum_update (sum, buf, n);
  fclose (fp);
  result = g_strdup (g_checksum_get_string (sum));
  g_checksum_free (sum);
  return result;
}

gboolean
fr_workload_verify (FrWorkload   *w,
                    const gchar  *dir,
                    GError      **error)
{
  for (guint i = 0; i < w->files->len; i++)
    {
      FrWorkloadFile *f = g_ptr_array_index (w->files, i);
      gchar *path = g_build_filename (dir, f->rel_path, NULL);
      GStatBuf st;
      gchar *sum;

      if (g_lstat (path, &st) != 0 || !S_ISREG (st.st_mode))
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                       "%s: missing or not a regular file", f->rel_path);
          g_free (path);
          return FALSE;
        }
      if ((guint64) st.st_size != f->size)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       "%s: size %" G_GUINT64_FORMAT ", expected %" G_GUINT64_FORMAT,
                       f->rel_path, (guint64) st.st_size, f->size);
          g_free (path);
          return FALSE;
        }
      sum = fr_workload_sha256_file (path);
      if (g_strcmp0 (sum, f->sha256) != 0)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       "%s: SHA-256 mismatch", f->rel_path);
          g_free (sum);
          g_free (path);
          return FALSE;
        }
      g_free (sum);
      g_free (path);
    }
  return TRUE;
}

void
fr_workload_free (FrWorkload *w)
{
  if (w == NULL)
    return;
  g_ptr_array_unref (w->files);
  g_free (w->root);
  g_free (w);
}

void
fr_workload_delete_tree (const gchar *path)
{
  GFile *file = g_file_new_for_path (path);
  GFileInfo *info;

  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                            G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
  if (info == NULL)
    {
      g_object_unref (file);
      return;
    }
  if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY &&
      !g_file_info_get_is_symlink (info))
    {
      GFileEnumerator *en = g_file_enumerate_children (
        file, G_FILE_ATTRIBUTE_STANDARD_NAME,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);

      if (en != NULL)
        {
          GFileInfo *child;

          while ((child = g_file_enumerator_next_file (en, NULL, NULL)) != NULL)
            {
              gchar *child_path = g_build_filename (path, g_file_info_get_name (child), NULL);

              fr_workload_delete_tree (child_path);
              g_free (child_path);
              g_object_unref (child);
            }
          g_object_unref (en);
        }
    }
  g_object_unref (info);
  g_file_delete (file, NULL, NULL);
  g_object_unref (file);
}

/* ------------------------------------------------------------------ */
/* Synchronous wrappers                                               */

typedef struct
{
  GMainContext *context;
  GMainLoop    *loop;
  GAsyncResult *result;
} SyncCall;

static void
sync_call_init (SyncCall *call)
{
  call->context = g_main_context_new ();
  g_main_context_push_thread_default (call->context);
  call->loop = g_main_loop_new (call->context, FALSE);
  call->result = NULL;
}

static void
sync_call_ready (GObject *source, GAsyncResult *result, gpointer user_data)
{
  SyncCall *call = user_data;

  (void) source;
  call->result = g_object_ref (result);
  g_main_loop_quit (call->loop);
}

static GAsyncResult *
sync_call_wait (SyncCall *call)
{
  g_main_loop_run (call->loop);
  return call->result;
}

static void
sync_call_clear (SyncCall *call)
{
  /* Let the GTask's own completion sources drain before the context
   * goes away (keeps LeakSanitizer quiet about pending sources). */
  while (g_main_context_iteration (call->context, FALSE))
    ;
  g_clear_object (&call->result);
  g_main_loop_unref (call->loop);
  g_main_context_pop_thread_default (call->context);
  g_main_context_unref (call->context);
}

gboolean
fr_sync_load (FrArchive *archive, const gchar *password,
              GCancellable *cancellable, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_load_async (archive, password, cancellable, sync_call_ready, &call);
  ok = fr_archive_load_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

gboolean
fr_sync_create (FrArchive *archive, GFile *destination, FrArchiveOptions *options,
                GCancellable *cancellable, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_create_async (archive, destination, options, cancellable,
                           sync_call_ready, &call);
  ok = fr_archive_create_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

gboolean
fr_sync_add (FrArchive *archive, GList *files, const gchar *dest_path,
             GCancellable *cancellable, FrProgressCallback progress,
             gpointer progress_data, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_add_async (archive, files, dest_path, cancellable, progress,
                        progress_data, sync_call_ready, &call);
  ok = fr_archive_add_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

gboolean
fr_sync_delete (FrArchive *archive, GPtrArray *files, GCancellable *cancellable,
                FrProgressCallback progress, gpointer progress_data, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_delete_async (archive, files, cancellable, progress, progress_data,
                           sync_call_ready, &call);
  ok = fr_archive_delete_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

gboolean
fr_sync_rename (FrArchive *archive, FrArchiveFile *file, const gchar *new_full_path,
                GCancellable *cancellable, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_rename_async (archive, file, new_full_path, cancellable,
                           sync_call_ready, &call);
  ok = fr_archive_rename_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

gboolean
fr_sync_extract_all (FrArchive *archive, const gchar *destination_dir,
                     GCancellable *cancellable, FrProgressCallback progress,
                     gpointer progress_data, GError **error)
{
  GListModel *model = G_LIST_MODEL (fr_archive_get_files (archive));
  guint n = g_list_model_get_n_items (model);
  GPtrArray *items = g_ptr_array_new_with_free_func (fr_extract_item_free);
  SyncCall call;
  gboolean ok;

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *f = g_list_model_get_item (model, i);
      gchar *target = g_build_filename (destination_dir,
                                        fr_archive_file_get_full_path (f), NULL);

      g_ptr_array_add (items, fr_extract_item_new (f, target));
      g_free (target);
      g_object_unref (f);
    }
  sync_call_init (&call);
  fr_archive_extract_async (archive, destination_dir, items, cancellable,
                            progress, progress_data, sync_call_ready, &call);
  ok = fr_archive_extract_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  g_ptr_array_unref (items);
  return ok;
}

gboolean
fr_sync_test (FrArchive *archive, GCancellable *cancellable, GError **error)
{
  SyncCall call;
  gboolean ok;

  sync_call_init (&call);
  fr_archive_test_async (archive, cancellable, NULL, NULL, sync_call_ready, &call);
  ok = fr_archive_test_finish (archive, sync_call_wait (&call), error);
  sync_call_clear (&call);
  return ok;
}

FrArchiveFile *
fr_archive_find_entry (FrArchive *archive, const gchar *full_path)
{
  GListModel *model = G_LIST_MODEL (fr_archive_get_files (archive));
  guint n = g_list_model_get_n_items (model);

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *f = g_list_model_get_item (model, i);

      if (g_strcmp0 (fr_archive_file_get_full_path (f), full_path) == 0)
        return f;
      g_object_unref (f);
    }
  return NULL;
}

gboolean
fr_sync_pack_directory (const gchar *archive_path, const gchar *format_id,
                        gint compression_level, const gchar *source_dir,
                        GCancellable *cancellable, FrProgressCallback progress,
                        gpointer progress_data, GError **error)
{
  FrArchive *archive = fr_archive_new ();
  GFile *dest = g_file_new_for_path (archive_path);
  FrArchiveOptions *options = fr_archive_options_new (format_id, compression_level, NULL);
  GList *files = NULL;
  GDir *dir;
  const gchar *name;
  gboolean ok;

  dir = g_dir_open (source_dir, 0, error);
  if (dir == NULL)
    {
      fr_archive_options_free (options);
      g_object_unref (dest);
      g_object_unref (archive);
      return FALSE;
    }
  {
    GPtrArray *names = g_ptr_array_new_with_free_func (g_free);

    while ((name = g_dir_read_name (dir)) != NULL)
      g_ptr_array_add (names, g_strdup (name));
    g_dir_close (dir);
    g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);  /* deterministic order */
    for (guint i = 0; i < names->len; i++)
      {
        gchar *child = g_build_filename (source_dir, g_ptr_array_index (names, i), NULL);

        files = g_list_append (files, g_file_new_for_path (child));
        g_free (child);
      }
    g_ptr_array_unref (names);
  }

  ok = fr_sync_create (archive, dest, options, cancellable, error) &&
       fr_sync_add (archive, files, "", cancellable, progress, progress_data, error);

  g_list_free_full (files, g_object_unref);
  fr_archive_options_free (options);
  g_object_unref (dest);
  g_object_unref (archive);
  return ok;
}
