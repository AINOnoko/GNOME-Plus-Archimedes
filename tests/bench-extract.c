/*
 * bench-extract.c — timing harness for the extraction backend.
 *
 *   bench-extract ARCHIVE DEST [REPEAT]
 *
 * Extracts every entry of ARCHIVE into DEST (which is wiped between
 * runs), REPEAT times (default 3), and prints the best wall-clock time
 * and throughput. Thread count and thresholds are controlled by the
 * same environment variables the backend honours:
 *
 *   ARCHIMEDES_EXTRACT_THREADS=1     force the sequential path
 *   ARCHIMEDES_EXTRACT_THREADS=8     force a pool of 8 workers
 *   BENCH_KEEP=1                     leave the last extraction in DEST
 *
 * Not a test; built next to test-archive for the numbers in the
 * optimisation reports.
 */
#include "../src/fr-archive.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
wipe (const gchar *dir)
{
  gchar *argv[] = { "rm", "-rf", "--", (gchar *) dir, NULL };

  g_spawn_sync (NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                NULL, NULL, NULL, NULL);
}

static GPtrArray *
all_items (FrArchive *ar, const gchar *dest)
{
  GListModel *model = G_LIST_MODEL (fr_archive_get_files (ar));
  guint n = g_list_model_get_n_items (model);
  GPtrArray *items = g_ptr_array_new_with_free_func (fr_extract_item_free);

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *f = g_list_model_get_item (model, i);
      gchar *target = g_build_filename (dest, fr_archive_file_get_full_path (f), NULL);

      g_ptr_array_add (items, fr_extract_item_new (f, target));
      g_free (target);
      g_object_unref (f);
    }
  return items;
}

typedef struct { GMainLoop *loop; GAsyncResult *result; } Wait;

static void
done_cb (GObject *o, GAsyncResult *r, gpointer u)
{
  Wait *w = u;

  (void) o;
  w->result = g_object_ref (r);
  g_main_loop_quit (w->loop);
}

int
main (int argc, char **argv)
{
  const gchar *archive_path, *dest;
  int repeat = 3;
  GError *error = NULL;
  FrArchive *ar;
  GFile *file;
  Wait w = { NULL, NULL };
  GPtrArray *items;
  guint64 total;
  double best = 0;

  if (argc < 3)
    {
      fprintf (stderr, "usage: %s ARCHIVE DEST [REPEAT]\n", argv[0]);
      return 2;
    }
  archive_path = argv[1];
  dest = argv[2];
  if (argc > 3)
    repeat = MAX (1, atoi (argv[3]));

  w.loop = g_main_loop_new (NULL, FALSE);
  ar = fr_archive_new ();
  file = g_file_new_for_path (archive_path);
  fr_archive_set_file (ar, file);
  fr_archive_load_async (ar, NULL, NULL, done_cb, &w);
  g_main_loop_run (w.loop);
  if (!fr_archive_load_finish (ar, w.result, &error))
    {
      fprintf (stderr, "load failed: %s\n", error->message);
      g_error_free (error);
      g_clear_object (&w.result);
      g_object_unref (file);
      g_object_unref (ar);
      g_main_loop_unref (w.loop);
      return 1;
    }
  g_clear_object (&w.result);
  total = fr_archive_get_total_size (ar);

  printf ("%s: %u entries, %.1f MiB uncompressed, format %s, threads=%s\n",
          archive_path, fr_archive_get_file_count (ar),
          total / 1048576.0, fr_archive_get_format_name (ar),
          g_getenv ("ARCHIMEDES_EXTRACT_THREADS") ?: "auto");

  for (int i = 0; i < repeat; i++)
    {
      gint64 t0, t1;
      double secs;

      wipe (dest);
      g_mkdir_with_parents (dest, 0755);
      items = all_items (ar, dest);

      t0 = g_get_monotonic_time ();
      fr_archive_extract_async (ar, dest, items, NULL, NULL, NULL, done_cb, &w);
      g_main_loop_run (w.loop);
      t1 = g_get_monotonic_time ();
      if (!fr_archive_extract_finish (ar, w.result, &error))
        {
          fprintf (stderr, "extract failed: %s\n", error->message);
          return 1;
        }
      g_clear_object (&w.result);
      g_ptr_array_free (items, TRUE);

      secs = (t1 - t0) / 1e6;
      printf ("  run %d: %.3f s  (%.0f MiB/s)\n", i + 1, secs,
              total / 1048576.0 / MAX (secs, 1e-9));
      if (best == 0 || secs < best)
        best = secs;
    }
  printf ("best: %.3f s  (%.0f MiB/s)\n", best, total / 1048576.0 / MAX (best, 1e-9));

  if (g_getenv ("BENCH_KEEP") == NULL)
    wipe (dest);
  g_object_unref (file);
  g_object_unref (ar);
  g_main_loop_unref (w.loop);
  return 0;
}
