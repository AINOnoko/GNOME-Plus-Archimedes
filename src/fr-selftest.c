/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   built-in backend self-test (--self-test).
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
 * fr-selftest.c — see fr-selftest.h.
 *
 * Every check is a function returning a status and an optional detail
 * string. They run in order inside one temporary directory; the
 * directory is removed at the end whatever happened. The checks use
 * the very same code paths as the application (FrArchive, the ZIP
 * editor, the xz reader) through the synchronous wrappers of
 * fr-workload.c, so a green run means the installed binary and its
 * libraries work together on this machine.
 */
#include "fr-config.h"
#include "fr-selftest.h"
#include "fr-workload.h"
#include "fr-zip-edit.h"
#include "fr-xz-reader.h"

#include <archive.h>
#include <archive_entry.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

typedef struct
{
  const gchar          *root;        /* temporary directory            */
  GCancellable         *cancellable;
  FrSelfTestReportFunc  report;
  gpointer              user_data;
  FrSelfTestSummary    *summary;

  /* State shared between checks. */
  FrWorkload           *workload;    /* text/ + bin/, 7 MiB, 14 files  */
  gchar                *zip_path;
} Ctx;

#define SEED 0xA2C1u

/* Fails the check with the GError's message (consumed). */
static FrSelfTestStatus
fail_with (GError **error, gchar **detail, const gchar *what)
{
  if (error != NULL && *error != NULL)
    {
      *detail = g_strdup_printf ("%s: %s", what, (*error)->message);
      g_clear_error (error);
    }
  else
    *detail = g_strdup (what);
  return FR_SELFTEST_FAIL;
}

static gchar *
path_in (Ctx *c, const gchar *name)
{
  return g_build_filename (c->root, name, NULL);
}

/* ------------------------------------------------------------------ */
/* 0. Data set                                                        */

static FrSelfTestStatus
check_dataset (Ctx *c, gchar **detail)
{
  GError *error = NULL;
  gchar *data = path_in (c, "data");

  c->workload = fr_workload_generate (data, SEED, 10, 512 * 1024, 4, 512 * 1024,
                                      c->cancellable, &error);
  g_free (data);
  if (c->workload == NULL)
    return fail_with (&error, detail, "generate");
  *detail = g_strdup_printf ("%u files, %.1f MiB", c->workload->files->len,
                             c->workload->total_bytes / 1048576.0);
  return FR_SELFTEST_PASS;
}

/* ------------------------------------------------------------------ */
/* 1. ZIP roundtrip with the worker pool                              */

static FrSelfTestStatus
check_zip_roundtrip (Ctx *c, gchar **detail)
{
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f;
  gchar *out = path_in (c, "zip-out");
  FrSelfTestStatus status = FR_SELFTEST_FAIL;

  c->zip_path = path_in (c, "roundtrip.zip");
  if (!fr_sync_pack_directory (c->zip_path, "zip", 6, c->workload->root,
                               c->cancellable, NULL, NULL, &error))
    {
      status = fail_with (&error, detail, "create");
      goto out;
    }
  f = g_file_new_for_path (c->zip_path);
  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (!fr_sync_load (ar, NULL, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "load");
      goto out;
    }
  if (fr_archive_get_file_count (ar) != c->workload->files->len + 2)
    {
      *detail = g_strdup_printf ("expected %u entries, found %u",
                                 c->workload->files->len + 2,
                                 fr_archive_get_file_count (ar));
      goto out;
    }
  /* Force the pool even on small machines so the parallel path is
   * what gets verified. */
  fr_archive_set_extract_threads (3);
  g_mkdir_with_parents (out, 0755);
  if (!fr_sync_extract_all (ar, out, c->cancellable, NULL, NULL, &error))
    {
      fr_archive_set_extract_threads (0);
      status = fail_with (&error, detail, "extract (pool of 3)");
      goto out;
    }
  fr_archive_set_extract_threads (0);
  if (!fr_workload_verify (c->workload, out, &error))
    {
      status = fail_with (&error, detail, "verify");
      goto out;
    }
  if (!fr_sync_test (ar, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "integrity test");
      goto out;
    }
  *detail = g_strdup_printf ("%u entries, pool of 3 workers, SHA-256 verified",
                             fr_archive_get_file_count (ar));
  status = FR_SELFTEST_PASS;

out:
  fr_workload_delete_tree (out);
  g_free (out);
  g_object_unref (ar);
  return status;
}

/* ------------------------------------------------------------------ */
/* 2. ZIP fast path                                                   */

static gboolean
entry_exists (FrArchive *ar, const gchar *path)
{
  FrArchiveFile *f = fr_archive_find_entry (ar, path);

  if (f == NULL)
    return FALSE;
  g_object_unref (f);
  return TRUE;
}

static FrSelfTestStatus
check_zip_fastpath (Ctx *c, gchar **detail)
{
  static const gchar comment[] = "Archimedes self-test";
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  FrZipEditor *ed;
  GFile *f;
  GList *files;
  GStatBuf before, after;
  gchar *extra = path_in (c, "extra.txt");
  gchar *out = path_in (c, "fast-out");
  FrSelfTestStatus status = FR_SELFTEST_FAIL;

  if (!fr_zip_edit_enabled ())
    {
      *detail = g_strdup ("disabled by ARCHIMEDES_ZIP_FASTPATH=0");
      status = FR_SELFTEST_SKIP;
      goto out;
    }
  if (c->zip_path == NULL || !g_file_test (c->zip_path, G_FILE_TEST_IS_REGULAR))
    {
      *detail = g_strdup ("no archive from the roundtrip check");
      goto out;
    }

  /* The parser must accept what libarchive/the editor wrote. */
  ed = fr_zip_editor_open (c->zip_path);
  if (ed == NULL)
    {
      *detail = g_strdup ("editor refuses the archive it should handle");
      goto out;
    }
  fr_zip_editor_free (ed);

  /* Comment: written by the editor, read back by libarchive. */
  if (!fr_zip_set_comment (c->zip_path, comment, &error))
    {
      status = fail_with (&error, detail, "set comment");
      goto out;
    }
  f = g_file_new_for_path (c->zip_path);
  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (!fr_sync_load (ar, NULL, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "load");
      goto out;
    }
  if (g_strcmp0 (fr_archive_get_comment (ar), comment) != 0)
    {
      *detail = g_strdup ("comment not read back after set");
      goto out;
    }

  /* In-place append: same inode, bigger file, comment kept. */
  if (!fr_workload_write_file (extra, SEED, 1024 * 1024, TRUE, &error))
    {
      status = fail_with (&error, detail, "write extra file");
      goto out;
    }
  g_stat (c->zip_path, &before);
  files = g_list_append (NULL, g_file_new_for_path (extra));
  if (!fr_sync_add (ar, files, "", c->cancellable, NULL, NULL, &error))
    {
      g_list_free_full (files, g_object_unref);
      status = fail_with (&error, detail, "append");
      goto out;
    }
  g_list_free_full (files, g_object_unref);
  g_stat (c->zip_path, &after);
  if (before.st_ino != after.st_ino || after.st_size <= before.st_size)
    {
      *detail = g_strdup ("append was not done in place (inode changed)");
      goto out;
    }
  if (!fr_sync_load (ar, NULL, c->cancellable, &error) ||
      !entry_exists (ar, "extra.txt") ||
      g_strcmp0 (fr_archive_get_comment (ar), comment) != 0)
    {
      status = fail_with (&error, detail, "appended entry or comment missing");
      goto out;
    }

  /* Raw-copy delete: the entry goes, the comment stays (libarchive's
   * rewrite would have dropped it — this proves the fast path ran). */
  {
    FrArchiveFile *victim = fr_archive_find_entry (ar, "bin/blob-00.bin");
    GPtrArray *del = g_ptr_array_new_with_free_func (g_object_unref);

    if (victim == NULL)
      {
        g_ptr_array_unref (del);
        *detail = g_strdup ("bin/blob-00.bin not found");
        goto out;
      }
    g_ptr_array_add (del, victim);
    if (!fr_sync_delete (ar, del, c->cancellable, NULL, NULL, &error))
      {
        g_ptr_array_unref (del);
        status = fail_with (&error, detail, "delete");
        goto out;
      }
    g_ptr_array_unref (del);
  }
  if (!fr_sync_load (ar, NULL, c->cancellable, &error) ||
      entry_exists (ar, "bin/blob-00.bin") ||
      g_strcmp0 (fr_archive_get_comment (ar), comment) != 0)
    {
      status = fail_with (&error, detail, "delete left the entry or lost the comment");
      goto out;
    }

  /* Raw-copy rename of a whole folder. */
  {
    FrArchiveFile *dir = fr_archive_find_entry (ar, "text");

    if (dir == NULL)
      {
        *detail = g_strdup ("text/ not found");
        goto out;
      }
    if (!fr_sync_rename (ar, dir, "docs", c->cancellable, &error))
      {
        g_object_unref (dir);
        status = fail_with (&error, detail, "rename");
        goto out;
      }
    g_object_unref (dir);
  }
  if (!fr_sync_load (ar, NULL, c->cancellable, &error) ||
      !entry_exists (ar, "docs/document-00.txt") ||
      entry_exists (ar, "text/document-00.txt") ||
      g_strcmp0 (fr_archive_get_comment (ar), comment) != 0)
    {
      status = fail_with (&error, detail, "rename result or comment wrong");
      goto out;
    }

  /* Integrity by libarchive, then contents by SHA-256 (with the
   * rename applied and the deleted file skipped). */
  if (!fr_sync_test (ar, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "integrity test");
      goto out;
    }
  g_mkdir_with_parents (out, 0755);
  if (!fr_sync_extract_all (ar, out, c->cancellable, NULL, NULL, &error))
    {
      status = fail_with (&error, detail, "extract");
      goto out;
    }
  for (guint i = 0; i < c->workload->files->len; i++)
    {
      FrWorkloadFile *wf = g_ptr_array_index (c->workload->files, i);
      gchar *rel, *p, *sum;

      if (g_strcmp0 (wf->rel_path, "bin/blob-00.bin") == 0)
        continue;
      rel = g_str_has_prefix (wf->rel_path, "text/")
            ? g_strconcat ("docs/", wf->rel_path + 5, NULL)
            : g_strdup (wf->rel_path);
      p = g_build_filename (out, rel, NULL);
      sum = fr_workload_sha256_file (p);
      if (g_strcmp0 (sum, wf->sha256) != 0)
        {
          *detail = g_strdup_printf ("%s: SHA-256 mismatch after edits", rel);
          g_free (sum); g_free (p); g_free (rel);
          goto out;
        }
      g_free (sum); g_free (p); g_free (rel);
    }
  {
    gchar *p = g_build_filename (out, "extra.txt", NULL);
    gchar *got = fr_workload_sha256_file (p);
    gchar *want = fr_workload_sha256_file (extra);

    if (g_strcmp0 (got, want) != 0)
      {
        *detail = g_strdup ("extra.txt: SHA-256 mismatch");
        g_free (p); g_free (got); g_free (want);
        goto out;
      }
    g_free (p); g_free (got); g_free (want);
  }
  *detail = g_strdup ("in-place append, raw-copy delete and rename, EOCD comment kept");
  status = FR_SELFTEST_PASS;

out:
  fr_workload_delete_tree (out);
  g_free (out);
  g_free (extra);
  g_object_unref (ar);
  return status;
}

/* ------------------------------------------------------------------ */
/* 3./4. tar.xz and tar.zst roundtrips                                */

static FrSelfTestStatus
check_tar_roundtrip (Ctx *c, const gchar *format_id, gint level,
                     gboolean want_mt_xz, gchar **detail)
{
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f;
  gchar *name = g_strconcat ("roundtrip.", format_id, NULL);
  gchar *path = path_in (c, name);
  gchar *out = g_strconcat (path, "-out", NULL);
  guint mt_before = fr_xz_mt_open_count ();
  guint64 blocks = 0;
  FrSelfTestStatus status = FR_SELFTEST_FAIL;

  if (!fr_sync_pack_directory (path, format_id, level, c->workload->root,
                               c->cancellable, NULL, NULL, &error))
    {
      status = fail_with (&error, detail, "create");
      goto out;
    }
  if (want_mt_xz)
    blocks = fr_xz_file_block_count (path);
  f = g_file_new_for_path (path);
  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (!fr_sync_load (ar, NULL, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "load");
      goto out;
    }
  g_mkdir_with_parents (out, 0755);
  if (!fr_sync_extract_all (ar, out, c->cancellable, NULL, NULL, &error))
    {
      status = fail_with (&error, detail, "extract");
      goto out;
    }
  if (!fr_workload_verify (c->workload, out, &error))
    {
      status = fail_with (&error, detail, "verify");
      goto out;
    }
  if (want_mt_xz)
    {
      guint mt_used = fr_xz_mt_open_count () - mt_before;

      if (!fr_xz_mt_available ())
        {
          *detail = g_strdup_printf ("verified; threaded xz decoder not available in this build/runtime (%" G_GUINT64_FORMAT " block(s))", blocks);
          status = FR_SELFTEST_SKIP;
          goto out;
        }
      if (blocks < 2)
        {
          /* libarchive wrote a single block (one CPU, or an old
           * liblzma without the MT encoder): nothing to decode in
           * parallel, the automatic fallback is the correct outcome. */
          *detail = g_strdup ("verified; archive has a single block, threaded decoder correctly skipped");
          status = FR_SELFTEST_SKIP;
          goto out;
        }
      if (mt_used == 0)
        {
          *detail = g_strdup_printf ("%" G_GUINT64_FORMAT " blocks but the threaded decoder was not used", blocks);
          goto out;
        }
      *detail = g_strdup_printf ("%" G_GUINT64_FORMAT " blocks, threaded decoder used %u time(s), SHA-256 verified",
                                 blocks, mt_used);
    }
  else
    *detail = g_strdup ("SHA-256 verified");
  status = FR_SELFTEST_PASS;

out:
  fr_workload_delete_tree (out);
  g_free (out);
  g_free (path);
  g_free (name);
  g_object_unref (ar);
  return status;
}

static FrSelfTestStatus
check_tar_xz (Ctx *c, gchar **detail)
{
  /* Level 1: 1 MiB dictionary, so libarchive's threaded encoder cuts
   * the 7 MiB data set into 3 MiB blocks and the decoder has
   * something to parallelise. */
  return check_tar_roundtrip (c, "tar.xz", 1, TRUE, detail);
}

static FrSelfTestStatus
check_tar_zst (Ctx *c, gchar **detail)
{
  return check_tar_roundtrip (c, "tar.zst", 3, FALSE, detail);
}

/* ------------------------------------------------------------------ */
/* 5. Path traversal                                                  */

static gboolean
write_hostile_zip (const gchar *path, const gchar *link_target, GError **error)
{
  struct archive *a = archive_write_new ();
  struct archive_entry *e;
  static const gchar body[] = "owned\n";
  gboolean ok = TRUE;

  archive_write_set_format_zip (a);
  if (archive_write_open_filename (a, path) != ARCHIVE_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", archive_error_string (a));
      archive_write_free (a);
      return FALSE;
    }

  /* A harmless file first, so the archive is otherwise valid; it
   * comes before the hostile entries because extraction stops at
   * the first refusal. */
  e = archive_entry_new ();
  archive_entry_set_pathname (e, "ok.txt");
  archive_entry_set_filetype (e, AE_IFREG);
  archive_entry_set_perm (e, 0644);
  archive_entry_set_size (e, sizeof body - 1);
  ok = ok && archive_write_header (a, e) == ARCHIVE_OK &&
       archive_write_data (a, body, sizeof body - 1) == (la_ssize_t) (sizeof body - 1);
  archive_entry_free (e);

  /* "../escape.txt": must be skipped at load time. */
  e = archive_entry_new ();
  archive_entry_set_pathname (e, "../escape.txt");
  archive_entry_set_filetype (e, AE_IFREG);
  archive_entry_set_perm (e, 0644);
  archive_entry_set_size (e, sizeof body - 1);
  ok = ok && archive_write_header (a, e) == ARCHIVE_OK &&
       archive_write_data (a, body, sizeof body - 1) == (la_ssize_t) (sizeof body - 1);
  archive_entry_free (e);

  /* "lnk" -> absolute dir, then "lnk/x.txt": must be refused at
   * extraction time (the link is followed only on disk). */
  e = archive_entry_new ();
  archive_entry_set_pathname (e, "lnk");
  archive_entry_set_filetype (e, AE_IFLNK);
  archive_entry_set_perm (e, 0777);
  archive_entry_set_symlink (e, link_target);
  ok = ok && archive_write_header (a, e) == ARCHIVE_OK;
  archive_entry_free (e);

  e = archive_entry_new ();
  archive_entry_set_pathname (e, "lnk/x.txt");
  archive_entry_set_filetype (e, AE_IFREG);
  archive_entry_set_perm (e, 0644);
  archive_entry_set_size (e, sizeof body - 1);
  ok = ok && archive_write_header (a, e) == ARCHIVE_OK &&
       archive_write_data (a, body, sizeof body - 1) == (la_ssize_t) (sizeof body - 1);
  archive_entry_free (e);

  if (archive_write_close (a) != ARCHIVE_OK)
    ok = FALSE;
  if (!ok)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", archive_error_string (a));
  archive_write_free (a);
  return ok;
}

static FrSelfTestStatus
check_path_traversal (Ctx *c, gchar **detail)
{
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f;
  gchar *zip = path_in (c, "hostile.zip");
  gchar *outside = path_in (c, "outside");
  gchar *dest = path_in (c, "hostile-out");
  gchar *escape = path_in (c, "escape.txt");
  gchar *planted = g_build_filename (outside, "x.txt", NULL);
  gchar *ok_file = g_build_filename (dest, "ok.txt", NULL);
  gboolean extracted;
  FrSelfTestStatus status = FR_SELFTEST_FAIL;

  g_mkdir_with_parents (outside, 0755);
  g_mkdir_with_parents (dest, 0755);
  if (!write_hostile_zip (zip, outside, &error))
    {
      status = fail_with (&error, detail, "write hostile archive");
      goto out;
    }
  f = g_file_new_for_path (zip);
  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (!fr_sync_load (ar, NULL, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "load");
      goto out;
    }
  if (entry_exists (ar, "../escape.txt") || entry_exists (ar, "escape.txt"))
    {
      *detail = g_strdup ("\"../escape.txt\" was listed");
      goto out;
    }
  extracted = fr_sync_extract_all (ar, dest, c->cancellable, NULL, NULL, &error);
  if (g_file_test (escape, G_FILE_TEST_EXISTS))
    {
      *detail = g_strdup ("\"../escape.txt\" was written outside the destination");
      g_clear_error (&error);
      goto out;
    }
  if (g_file_test (planted, G_FILE_TEST_EXISTS))
    {
      *detail = g_strdup ("\"lnk/x.txt\" was written through the symlink");
      g_clear_error (&error);
      goto out;
    }
  if (!g_file_test (ok_file, G_FILE_TEST_IS_REGULAR))
    {
      status = fail_with (&error, detail, "the harmless entry was not extracted");
      goto out;
    }
  *detail = g_strdup_printf ("\"..\" entry skipped at load, symlink escape refused%s",
                             extracted ? "" : " (extraction reported the refusal)");
  g_clear_error (&error);
  status = FR_SELFTEST_PASS;

out:
  fr_workload_delete_tree (dest);
  fr_workload_delete_tree (outside);
  g_unlink (zip);
  g_free (zip); g_free (outside); g_free (dest); g_free (escape);
  g_free (planted); g_free (ok_file);
  g_object_unref (ar);
  return status;
}

/* ------------------------------------------------------------------ */
/* 6. Cancellation                                                    */

typedef struct
{
  GCancellable *cancellable;
  gint          calls;
} CancelCtx;

static void
cancel_on_first_progress (double fraction, const gchar *file, gpointer user_data)
{
  CancelCtx *cc = user_data;

  (void) fraction;
  (void) file;
  if (g_atomic_int_add (&cc->calls, 1) == 0)
    g_cancellable_cancel (cc->cancellable);
}

static FrSelfTestStatus
check_cancellation (Ctx *c, gchar **detail)
{
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f;
  gchar *dest = path_in (c, "cancel-out");
  gchar *sum_before = NULL, *sum_after = NULL;
  CancelCtx cc = { g_cancellable_new (), 0 };
  gboolean ok;
  FrSelfTestStatus status = FR_SELFTEST_FAIL;

  if (c->zip_path == NULL)
    {
      *detail = g_strdup ("no archive from the roundtrip check");
      goto out;
    }
  f = g_file_new_for_path (c->zip_path);
  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (!fr_sync_load (ar, NULL, c->cancellable, &error))
    {
      status = fail_with (&error, detail, "load");
      goto out;
    }

  /* Extraction cancelled from the first progress report. */
  g_mkdir_with_parents (dest, 0755);
  ok = fr_sync_extract_all (ar, dest, cc.cancellable, cancel_on_first_progress, &cc, &error);
  if (ok || !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      status = fail_with (&error, detail, "extraction did not report G_IO_ERROR_CANCELLED");
      goto out;
    }
  g_clear_error (&error);

  /* ZIP append cancelled: the archive must be byte-identical. */
  sum_before = fr_workload_sha256_file (c->zip_path);
  g_object_unref (cc.cancellable);
  cc.cancellable = g_cancellable_new ();
  cc.calls = 0;
  {
    GList *files = g_list_append (NULL, g_file_new_for_path (c->workload->root));

    ok = fr_sync_add (ar, files, "again", cc.cancellable, cancel_on_first_progress, &cc, &error);
    g_list_free_full (files, g_object_unref);
  }
  if (ok || !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      status = fail_with (&error, detail, "append did not report G_IO_ERROR_CANCELLED");
      goto out;
    }
  g_clear_error (&error);
  sum_after = fr_workload_sha256_file (c->zip_path);
  if (g_strcmp0 (sum_before, sum_after) != 0)
    {
      *detail = g_strdup ("archive changed after a cancelled append");
      goto out;
    }
  /* Pre-cancelled: refused before anything happens. */
  g_cancellable_cancel (cc.cancellable);
  ok = fr_sync_test (ar, cc.cancellable, &error);
  if (ok || !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      status = fail_with (&error, detail, "pre-cancelled operation was not refused");
      goto out;
    }
  g_clear_error (&error);
  *detail = g_strdup ("extract and append stop with G_IO_ERROR_CANCELLED, archive byte-identical");
  status = FR_SELFTEST_PASS;

out:
  fr_workload_delete_tree (dest);
  g_free (dest);
  g_free (sum_before);
  g_free (sum_after);
  g_object_unref (cc.cancellable);
  g_object_unref (ar);
  return status;
}

/* ------------------------------------------------------------------ */
/* Runner                                                             */

typedef FrSelfTestStatus (*CheckFunc) (Ctx *c, gchar **detail);

static const struct
{
  const gchar *name;
  CheckFunc    func;
} checks[] = {
  { "data set (deterministic text + binary)",          check_dataset },
  { "ZIP roundtrip (create, parallel extract, SHA-256)", check_zip_roundtrip },
  { "ZIP fast path (append, delete, rename, comment)",  check_zip_fastpath },
  { "tar.xz roundtrip (multi-block, threaded decoder)", check_tar_xz },
  { "tar.zst roundtrip",                                check_tar_zst },
  { "path traversal protection",                        check_path_traversal },
  { "cancellation (GCancellable)",                      check_cancellation },
};

gboolean
fr_selftest_run (GCancellable         *cancellable,
                 FrSelfTestReportFunc  report,
                 gpointer              user_data,
                 FrSelfTestSummary    *summary)
{
  GError *error = NULL;
  FrSelfTestSummary local = { 0, 0, 0, NULL };
  FrSelfTestSummary *s = summary != NULL ? summary : &local;
  Ctx c = { 0 };
  gchar *root;

  memset (s, 0, sizeof *s);
  root = g_dir_make_tmp ("archimedes-selftest-XXXXXX", &error);
  if (root == NULL)
    {
      if (report != NULL)
        report ("temporary directory", FR_SELFTEST_FAIL, error->message, user_data);
      g_clear_error (&error);
      s->failed = 1;
      return FALSE;
    }
  s->temp_dir = g_strdup (root);
  c.root = root;
  c.cancellable = cancellable;
  c.report = report;
  c.user_data = user_data;
  c.summary = s;

  for (guint i = 0; i < G_N_ELEMENTS (checks); i++)
    {
      gchar *detail = NULL;
      FrSelfTestStatus status;

      if (g_cancellable_is_cancelled (cancellable))
        {
          status = FR_SELFTEST_FAIL;
          detail = g_strdup ("cancelled");
        }
      else
        status = checks[i].func (&c, &detail);

      switch (status)
        {
        case FR_SELFTEST_PASS: s->passed++; break;
        case FR_SELFTEST_FAIL: s->failed++; break;
        case FR_SELFTEST_SKIP: s->skipped++; break;
        }
      if (report != NULL)
        report (checks[i].name, status, detail, user_data);
      g_free (detail);

      /* Without the data set nothing else can run. */
      if (i == 0 && status == FR_SELFTEST_FAIL)
        break;
    }

  fr_workload_free (c.workload);
  g_free (c.zip_path);
  fr_workload_delete_tree (root);
  g_free (root);
  if (summary == NULL)
    g_free (local.temp_dir);
  return s->failed == 0;
}
