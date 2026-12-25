/*
 * bench-zip-edit.c — timing harness / driver for archive edits.
 *
 *   bench-zip-edit add    ARCHIVE DEST_DIR FILE...   add local files below DEST_DIR ("" = root)
 *   bench-zip-edit delete ARCHIVE ENTRY...           delete entries
 *   bench-zip-edit rename ARCHIVE ENTRY NEW_PATH     rename one entry
 *
 * Works on a copy when BENCH_COPY=path is set (the copy is remade
 * before the edit, so the same operation can be timed repeatedly on
 * an identical input). Prints the wall-clock time of the edit alone
 * (the reload that follows every edit is reported separately).
 *
 *   ARCHIMEDES_ZIP_FASTPATH=0   force the libarchive rewrite for ZIP
 *
 * Not a test; built next to test-archive for the numbers in the
 * optimisation reports.
 */
#include "../src/fr-archive.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GMainLoop *loop;

typedef struct { GAsyncResult *result; } Wait;

static void
wait_cb (GObject *o, GAsyncResult *r, gpointer u)
{
  (void) o;
  ((Wait *) u)->result = g_object_ref (r);
  g_main_loop_quit (loop);
}

static gboolean
load_sync (FrArchive *ar, GError **error)
{
  Wait w = { NULL };
  gboolean ok;

  fr_archive_load_async (ar, NULL, NULL, wait_cb, &w);
  g_main_loop_run (loop);
  ok = fr_archive_load_finish (ar, w.result, error);
  g_clear_object (&w.result);
  return ok;
}

static FrArchiveFile *
find_entry (FrArchive *ar, const gchar *path)
{
  GListModel *model = G_LIST_MODEL (fr_archive_get_files (ar));
  guint n = g_list_model_get_n_items (model);

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *f = g_list_model_get_item (model, i);

      if (g_strcmp0 (fr_archive_file_get_full_path (f), path) == 0)
        return f;
      g_object_unref (f);
    }
  return NULL;
}

static gboolean
copy_file (const gchar *from, const gchar *to, GError **error)
{
  GFile *a = g_file_new_for_path (from);
  GFile *b = g_file_new_for_path (to);
  gboolean ok = g_file_copy (a, b, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, error);

  g_object_unref (a);
  g_object_unref (b);
  return ok;
}

static void
usage (void)
{
  fprintf (stderr,
           "usage: bench-zip-edit add    ARCHIVE DEST_DIR FILE...\n"
           "       bench-zip-edit delete ARCHIVE ENTRY...\n"
           "       bench-zip-edit rename ARCHIVE ENTRY NEW_PATH\n");
  exit (2);
}

int
main (int argc, char **argv)
{
  const gchar *op, *path;
  const gchar *copy = g_getenv ("BENCH_COPY");
  FrArchive *ar;
  GFile *file;
  GError *error = NULL;
  Wait w = { NULL };
  gint64 t0, t1, t2;
  gboolean ok = FALSE;

  /* Unbuffered: LeakSanitizer ends the process without flushing stdio. */
  setvbuf (stdout, NULL, _IONBF, 0);
  if (argc < 3)
    usage ();
  op = argv[1];
  path = argv[2];

  if (copy != NULL)
    {
      if (!copy_file (path, copy, &error))
        {
          fprintf (stderr, "copy failed: %s\n", error->message);
          return 1;
        }
      path = copy;
    }

  loop = g_main_loop_new (NULL, FALSE);
  ar = fr_archive_new ();
  file = g_file_new_for_path (path);
  fr_archive_set_file (ar, file);
  if (!load_sync (ar, &error))
    {
      fprintf (stderr, "load failed: %s\n", error->message);
      return 1;
    }
  printf ("%s: %u entries, %" G_GUINT64_FORMAT " bytes\n", path,
          fr_archive_get_file_count (ar), fr_archive_get_archive_size (ar));

  t0 = g_get_monotonic_time ();
  if (strcmp (op, "add") == 0)
    {
      GList *files = NULL;

      if (argc < 5)
        usage ();
      for (int i = 4; i < argc; i++)
        files = g_list_append (files, g_file_new_for_path (argv[i]));
      fr_archive_add_async (ar, files, argv[3], NULL, NULL, NULL, wait_cb, &w);
      g_main_loop_run (loop);
      ok = fr_archive_add_finish (ar, w.result, &error);
      g_list_free_full (files, g_object_unref);
    }
  else if (strcmp (op, "delete") == 0)
    {
      GPtrArray *items = g_ptr_array_new_with_free_func (g_object_unref);

      if (argc < 4)
        usage ();
      for (int i = 3; i < argc; i++)
        {
          FrArchiveFile *f = find_entry (ar, argv[i]);

          if (f == NULL)
            {
              fprintf (stderr, "no such entry: %s\n", argv[i]);
              return 1;
            }
          g_ptr_array_add (items, f);
        }
      fr_archive_delete_async (ar, items, NULL, NULL, NULL, wait_cb, &w);
      g_main_loop_run (loop);
      ok = fr_archive_delete_finish (ar, w.result, &error);
      g_ptr_array_unref (items);
    }
  else if (strcmp (op, "rename") == 0)
    {
      FrArchiveFile *f;

      if (argc != 5)
        usage ();
      f = find_entry (ar, argv[3]);
      if (f == NULL)
        {
          fprintf (stderr, "no such entry: %s\n", argv[3]);
          return 1;
        }
      fr_archive_rename_async (ar, f, argv[4], NULL, wait_cb, &w);
      g_main_loop_run (loop);
      ok = fr_archive_rename_finish (ar, w.result, &error);
      g_object_unref (f);
    }
  else
    usage ();
  t1 = g_get_monotonic_time ();
  g_clear_object (&w.result);

  if (!ok)
    {
      fprintf (stderr, "%s failed: %s\n", op, error->message);
      g_clear_error (&error);
      return 1;
    }
  if (!load_sync (ar, &error))
    {
      fprintf (stderr, "reload failed: %s\n", error->message);
      return 1;
    }
  t2 = g_get_monotonic_time ();
  printf ("%s: %.3f s (reload %.3f s), now %u entries, %" G_GUINT64_FORMAT " bytes\n",
          op, (t1 - t0) / 1e6, (t2 - t1) / 1e6,
          fr_archive_get_file_count (ar), fr_archive_get_archive_size (ar));

  g_object_unref (file);
  g_object_unref (ar);
  g_main_loop_unref (loop);
  return 0;
}
