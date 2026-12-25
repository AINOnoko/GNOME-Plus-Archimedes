/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   built-in performance benchmark (--benchmark, Alt+B).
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
 * fr-benchmark.c — see fr-benchmark.h.
 *
 * Data set: 16 × 1.25 MiB of generated prose (20 MiB) + 6 × 2 MiB of
 * random bytes (12 MiB) = 32 MiB in 22 files, always identical. Big
 * enough to pass the worker-pool thresholds and to give xz two blocks
 * at the default preset, small enough to finish in well under a
 * minute on a laptop.
 *
 * Speeds are reported in MB/s (10^6 bytes per second) of *uncompressed*
 * data, as WinRAR does, except for the delete stage where the archive
 * itself is what gets copied. The score is the geometric mean of all
 * scored stages × 10, so one very fast stage cannot hide a slow one.
 */
#include "fr-config.h"
#include "fr-benchmark.h"
#include "fr-workload.h"
#include "fr-zip-edit.h"
#include "fr-xz-reader.h"

#include <archive.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>
#ifdef HAVE_LZMA_MT
#include <lzma.h>
#endif

#ifndef ARCHIMEDES_TARGET_ARCH
#define ARCHIMEDES_TARGET_ARCH "generic"
#endif

#define SEED            0xBE5Cu
#define N_TEXT          16
#define TEXT_SIZE       (1280u * 1024u)
#define N_BINARY        6
#define BINARY_SIZE     (2048u * 1024u)
#define EXTRA_SIZE      (4096u * 1024u)
#define DELETE_VICTIM   "bin/blob-00.bin"

/* ------------------------------------------------------------------ */
/* Stage table                                                        */

static const struct
{
  const gchar *id;
  const gchar *label;
  gboolean     scored;
} stages[FR_BENCH_N_STAGES] = {
  { "prepare",          N_("Preparing data set"),                 FALSE },
  { "zip.compress",     N_("ZIP (Deflate): compress"),            TRUE  },
  { "zip.extract-1t",   N_("ZIP: extract, 1 thread"),             TRUE  },
  { "zip.extract-mt",   N_("ZIP: extract, worker pool"),          TRUE  },
  { "zip.fast-add",     N_("ZIP fast path: add file"),            TRUE  },
  { "zip.fast-delete",  N_("ZIP fast path: delete entry"),        TRUE  },
  { "txz.compress",     N_("tar.xz (LZMA2): compress, all cores"), TRUE  },
  { "txz.extract-1t",   N_("tar.xz: extract, 1 thread"),          TRUE  },
  { "txz.extract-mt",   N_("tar.xz: extract, threaded decoder"),  TRUE  },
  { "tzst.compress",    N_("tar.zst (Zstandard): compress"),      TRUE  },
  { "tzst.extract",     N_("tar.zst: extract"),                   TRUE  },
};

const gchar *
fr_benchmark_stage_id (FrBenchmarkStage stage)
{
  g_return_val_if_fail (stage < FR_BENCH_N_STAGES, "");
  return stages[stage].id;
}

const gchar *
fr_benchmark_stage_label (FrBenchmarkStage stage)
{
  g_return_val_if_fail (stage < FR_BENCH_N_STAGES, "");
  return _(stages[stage].label);
}

gboolean
fr_benchmark_stage_scored (FrBenchmarkStage stage)
{
  g_return_val_if_fail (stage < FR_BENCH_N_STAGES, FALSE);
  return stages[stage].scored;
}

/* ------------------------------------------------------------------ */
/* System information                                                 */

static gchar *
read_cpu_model (void)
{
  gchar *contents = NULL;
  gchar *model = NULL;

  if (g_file_get_contents ("/proc/cpuinfo", &contents, NULL, NULL))
    {
      gchar **lines = g_strsplit (contents, "\n", -1);

      for (guint i = 0; lines[i] != NULL && model == NULL; i++)
        {
          /* x86: "model name", arm64: "CPU part"/"Hardware", e2k: "model name" too. */
          if (g_str_has_prefix (lines[i], "model name") ||
              g_str_has_prefix (lines[i], "Hardware") ||
              g_str_has_prefix (lines[i], "cpu model"))
            {
              const gchar *colon = strchr (lines[i], ':');

              if (colon != NULL)
                model = g_strstrip (g_strdup (colon + 1));
            }
        }
      g_strfreev (lines);
      g_free (contents);
    }
  return model != NULL ? model : g_strdup (_("Unknown CPU"));
}

static guint64
read_ram_bytes (void)
{
#if defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
  long pages = sysconf (_SC_PHYS_PAGES);
  long page = sysconf (_SC_PAGESIZE);

  if (pages > 0 && page > 0)
    return (guint64) pages * (guint64) page;
#endif
  return 0;
}

static gchar *
read_os_name (void)
{
  gchar *name = g_get_os_info (G_OS_INFO_KEY_PRETTY_NAME);

  return name != NULL ? name : g_strdup ("Linux");
}

FrBenchmarkReport *
fr_benchmark_report_new_system (void)
{
  FrBenchmarkReport *r = g_new0 (FrBenchmarkReport, 1);
  const gchar *zv = zlibVersion ();

  r->app_version = g_strdup (VERSION);
  r->target_arch = g_strdup (ARCHIMEDES_TARGET_ARCH);
  r->n_cpus = g_get_num_processors ();
  r->cpu_model = read_cpu_model ();
  r->ram_bytes = read_ram_bytes ();
  r->libarchive_version = g_strdup (archive_version_string ());
  r->zlib_ver = g_strdup (zv != NULL ? zv : "?");
  /* zlib-ng in compat mode reports e.g. "1.3.1.zlib-ng". When it is
   * interposed ahead of the system zlib this is what both libarchive
   * and the ZIP editor end up calling. */
  r->zlib_ng = zv != NULL && strstr (zv, "zlib-ng") != NULL;
#ifdef HAVE_LZMA_MT
  r->lzma_version = g_strdup (lzma_version_string ());
#else
  r->lzma_version = NULL;
#endif
  r->lzma_mt = fr_xz_mt_available ();
  r->zip_fastpath = fr_zip_edit_enabled ();
  r->os_name = read_os_name ();
  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    r->results[i].stage = (FrBenchmarkStage) i;
  r->when = g_date_time_new_now_local ();
  return r;
}

void
fr_benchmark_report_free (FrBenchmarkReport *r)
{
  if (r == NULL)
    return;
  g_free (r->app_version);
  g_free (r->target_arch);
  g_free (r->cpu_model);
  g_free (r->libarchive_version);
  g_free (r->zlib_ver);
  g_free (r->lzma_version);
  g_free (r->os_name);
  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    g_free (r->results[i].note);
  g_clear_pointer (&r->when, g_date_time_unref);
  g_free (r);
}

/* ------------------------------------------------------------------ */
/* Running                                                            */

typedef struct
{
  FrBenchmarkReport       *report;
  GCancellable            *cancellable;
  FrBenchmarkProgressFunc  progress;
  gpointer                 user_data;
  gchar                   *root;
  FrWorkload              *workload;

  /* Current stage */
  FrBenchmarkStage         stage;
  guint64                  stage_bytes;
  gint64                   stage_start;
} Run;

static void
notify (Run *run, double fraction, double mbps)
{
  if (run->progress != NULL)
    run->progress (run->stage, fraction, mbps, run->user_data);
}

/* FrProgressCallback from the backend's worker thread. */
static void
on_backend_progress (double fraction, const gchar *file, gpointer user_data)
{
  Run *run = user_data;
  double elapsed = (g_get_monotonic_time () - run->stage_start) / 1e6;
  double mbps = elapsed > 0.05 ? fraction * run->stage_bytes / elapsed / 1e6 : 0.0;

  (void) file;
  /* Only stage_end() reports 1.0, so a listener can treat that as
   * "final number for this stage". */
  notify (run, MIN (fraction, 0.999), mbps);
}

static void
stage_begin (Run *run, FrBenchmarkStage stage, guint64 bytes)
{
  run->stage = stage;
  run->stage_bytes = bytes;
  run->stage_start = g_get_monotonic_time ();
  notify (run, 0.0, 0.0);
}

static void
stage_end (Run *run, guint64 output_bytes, gchar *note /* transfer */)
{
  FrBenchmarkResult *res = &run->report->results[run->stage];
  double seconds = (g_get_monotonic_time () - run->stage_start) / 1e6;

  res->bytes = run->stage_bytes;
  res->output_bytes = output_bytes;
  res->seconds = seconds;
  res->mbps = seconds > 0 ? run->stage_bytes / seconds / 1e6 : 0.0;
  res->done = TRUE;
  res->skipped = FALSE;
  g_free (res->note);
  res->note = note;
  run->report->total_seconds += seconds;
  notify (run, 1.0, res->mbps);
}

static void
stage_skip (Run *run, FrBenchmarkStage stage, gchar *note /* transfer */)
{
  FrBenchmarkResult *res = &run->report->results[stage];

  run->stage = stage;
  res->done = TRUE;
  res->skipped = TRUE;
  g_free (res->note);
  res->note = note;
  notify (run, 1.0, 0.0);
}

static guint64
file_size (const gchar *path)
{
  GStatBuf st;

  return g_stat (path, &st) == 0 ? (guint64) st.st_size : 0;
}

static gchar *
ratio_note (guint64 in, guint64 out)
{
  /* Translators: archive size after compression and the ratio */
  return g_strdup_printf (_("→ %.1f MiB (%.0f %%)"), out / 1048576.0,
                          in > 0 ? 100.0 * out / in : 0.0);
}

/* Creates `archive` from the data set and records the stage. */
static gboolean
run_compress (Run *run, FrBenchmarkStage stage, const gchar *archive,
              const gchar *format_id, gint level, GError **error)
{
  stage_begin (run, stage, run->workload->total_bytes);
  if (!fr_sync_pack_directory (archive, format_id, level, run->workload->root,
                               run->cancellable, on_backend_progress, run, error))
    return FALSE;
  stage_end (run, file_size (archive), ratio_note (run->workload->total_bytes, file_size (archive)));
  return TRUE;
}

/* Extracts `archive` into a scratch folder, verifies nothing (the
 * self-test does that), records the stage, removes the output. The
 * load happens before the clock starts. */
static gboolean
run_extract (Run *run, FrBenchmarkStage stage, const gchar *archive,
             gchar *note /* transfer, may be NULL */, GError **error)
{
  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (archive);
  gchar *out = g_build_filename (run->root, "out", NULL);
  gboolean ok;

  fr_archive_set_file (ar, f);
  g_object_unref (f);
  ok = fr_sync_load (ar, NULL, run->cancellable, error);
  if (ok)
    {
      g_mkdir_with_parents (out, 0755);
      stage_begin (run, stage, fr_archive_get_total_size (ar));
      ok = fr_sync_extract_all (ar, out, run->cancellable, on_backend_progress, run, error);
      if (ok)
        stage_end (run, 0, note);
    }
  if (!ok)
    g_free (note);
  fr_workload_delete_tree (out);
  g_free (out);
  g_object_unref (ar);
  return ok;
}

static gboolean
run_zip_fast_path (Run *run, const gchar *zip, GError **error)
{
  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (zip);
  gchar *extra = g_build_filename (run->root, "benchmark-extra.txt", NULL);
  GList *files;
  FrArchiveFile *victim;
  GPtrArray *del;
  guint64 archive_bytes;
  gboolean ok = FALSE, extra_skip = FALSE;

  fr_archive_set_file (ar, f);
  g_object_unref (f);
  if (fr_zip_edit_enabled ())
    {
      /* Probe only; the real work goes through FrArchive like the
       * application does. */
      FrZipEditor *probe = fr_zip_editor_open (zip);

      if (probe != NULL)
        fr_zip_editor_free (probe);
      else
        ok = FALSE, extra_skip = TRUE;
    }
  else
    extra_skip = TRUE;
  if (extra_skip)
    {
      stage_skip (run, FR_BENCH_ZIP_FAST_ADD, g_strdup (_("fast path unavailable")));
      stage_skip (run, FR_BENCH_ZIP_FAST_DELETE, g_strdup (_("fast path unavailable")));
      ok = TRUE;
      goto out;
    }
  if (!fr_workload_write_file (extra, SEED, EXTRA_SIZE, TRUE, error))
    goto out;
  if (!fr_sync_load (ar, NULL, run->cancellable, error))
    goto out;

  /* Add: speed in bytes of the new file. */
  files = g_list_append (NULL, g_file_new_for_path (extra));
  stage_begin (run, FR_BENCH_ZIP_FAST_ADD, EXTRA_SIZE);
  ok = fr_sync_add (ar, files, "", run->cancellable, on_backend_progress, run, error);
  g_list_free_full (files, g_object_unref);
  if (!ok)
    goto out;
  stage_end (run, file_size (zip), NULL);
  {
    FrBenchmarkResult *res = &run->report->results[FR_BENCH_ZIP_FAST_ADD];

    res->note = g_strdup_printf (_("%.0f ms, in place"), res->seconds * 1000.0);
  }

  /* Delete: the archive is copied minus one entry — speed in bytes
   * of archive rewritten. */
  ok = fr_sync_load (ar, NULL, run->cancellable, error);
  if (!ok)
    goto out;
  victim = fr_archive_find_entry (ar, DELETE_VICTIM);
  if (victim == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s not in the archive", DELETE_VICTIM);
      ok = FALSE;
      goto out;
    }
  archive_bytes = file_size (zip);
  del = g_ptr_array_new_with_free_func (g_object_unref);
  g_ptr_array_add (del, victim);
  stage_begin (run, FR_BENCH_ZIP_FAST_DELETE, archive_bytes);
  ok = fr_sync_delete (ar, del, run->cancellable, on_backend_progress, run, error);
  g_ptr_array_unref (del);
  if (!ok)
    goto out;
  stage_end (run, file_size (zip), NULL);
  {
    FrBenchmarkResult *res = &run->report->results[FR_BENCH_ZIP_FAST_DELETE];

    res->note = g_strdup_printf (_("%.0f ms, %.1f MiB archive copied"),
                                 res->seconds * 1000.0, archive_bytes / 1048576.0);
  }

out:
  g_unlink (extra);
  g_free (extra);
  g_object_unref (ar);
  return ok;
}

static gboolean
cancelled (Run *run, GError **error)
{
  return g_cancellable_set_error_if_cancelled (run->cancellable, error);
}

static void
finish_score (FrBenchmarkReport *r)
{
  double log_sum = 0.0;
  guint n = 0;

  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      const FrBenchmarkResult *res = &r->results[i];

      if (!stages[i].scored || !res->done || res->skipped || res->mbps <= 0)
        continue;
      log_sum += log (res->mbps);
      n++;
    }
  r->geomean_mbps = n > 0 ? exp (log_sum / n) : 0.0;
  r->score = (guint) floor (r->geomean_mbps * 10.0 + 0.5);
}

FrBenchmarkReport *
fr_benchmark_run (GCancellable            *cancellable,
                  FrBenchmarkProgressFunc  progress,
                  gpointer                 user_data,
                  GError                 **error)
{
  Run run = { 0 };
  FrBenchmarkReport *report = fr_benchmark_report_new_system ();
  gchar *zip = NULL, *txz = NULL, *tzst = NULL, *data = NULL;
  gboolean ok = FALSE;

  run.report = report;
  run.cancellable = cancellable;
  run.progress = progress;
  run.user_data = user_data;

  if (cancelled (&run, error))
    goto out;
  run.root = g_dir_make_tmp ("archimedes-benchmark-XXXXXX", error);
  if (run.root == NULL)
    goto out;
  data = g_build_filename (run.root, "data", NULL);
  zip = g_build_filename (run.root, "bench.zip", NULL);
  txz = g_build_filename (run.root, "bench.tar.xz", NULL);
  tzst = g_build_filename (run.root, "bench.tar.zst", NULL);

  /* Every override starts neutral and is restored at the end. */
  fr_archive_set_extract_threads (0);
  fr_xz_set_threads (0);

  /* 0. Data set */
  stage_begin (&run, FR_BENCH_PREPARE, (guint64) N_TEXT * TEXT_SIZE + (guint64) N_BINARY * BINARY_SIZE);
  run.workload = fr_workload_generate (data, SEED, N_TEXT, TEXT_SIZE, N_BINARY, BINARY_SIZE,
                                       cancellable, error);
  if (run.workload == NULL)
    goto out;
  report->dataset_bytes = run.workload->total_bytes;
  report->dataset_files = run.workload->files->len;
  report->dataset_text_bytes = (guint64) N_TEXT * TEXT_SIZE;
  report->dataset_binary_bytes = (guint64) N_BINARY * BINARY_SIZE;
  stage_end (&run, 0, NULL);
  report->results[FR_BENCH_PREPARE].done = TRUE;

  /* 1. ZIP */
  if (!run_compress (&run, FR_BENCH_ZIP_COMPRESS, zip, "zip", 6, error))
    goto out;
  fr_archive_set_extract_threads (1);
  if (!run_extract (&run, FR_BENCH_ZIP_EXTRACT_1T, zip, NULL, error))
    goto out;
  if (report->n_cpus >= 2)
    {
      fr_archive_set_extract_threads ((gint) report->n_cpus);
      if (!run_extract (&run, FR_BENCH_ZIP_EXTRACT_MT, zip,
                        g_strdup_printf (_("%u workers"), report->n_cpus), error))
        goto out;
    }
  else
    stage_skip (&run, FR_BENCH_ZIP_EXTRACT_MT, g_strdup (_("single CPU")));
  fr_archive_set_extract_threads (0);

  /* 2. ZIP fast path */
  if (!run_zip_fast_path (&run, zip, error))
    goto out;

  /* 3. tar.xz: libarchive's threaded encoder (threads=0) writes one
   *    block per 3 × dictionary; the decoder side is compared with
   *    one thread and with the threaded decoder. */
  if (!run_compress (&run, FR_BENCH_TXZ_COMPRESS, txz, "tar.xz", -1, error))
    goto out;
  fr_xz_set_threads (1);
  if (!run_extract (&run, FR_BENCH_TXZ_EXTRACT_1T, txz, NULL, error))
    goto out;
  fr_xz_set_threads (0);
  if (!fr_xz_mt_available ())
    stage_skip (&run, FR_BENCH_TXZ_EXTRACT_MT, g_strdup (_("threaded decoder not available")));
  else
    {
      guint64 blocks = fr_xz_file_block_count (txz);

      if (blocks < 2)
        stage_skip (&run, FR_BENCH_TXZ_EXTRACT_MT, g_strdup (_("single-block stream")));
      else if (!run_extract (&run, FR_BENCH_TXZ_EXTRACT_MT, txz,
                             g_strdup_printf (_("%u blocks, %u threads"),
                                              (guint) blocks, MIN (fr_xz_mt_threads (), (guint) blocks)),
                             error))
        goto out;
    }

  /* 4. tar.zst */
  if (!run_compress (&run, FR_BENCH_TZST_COMPRESS, tzst, "tar.zst", -1, error))
    goto out;
  if (!run_extract (&run, FR_BENCH_TZST_EXTRACT, tzst, NULL, error))
    goto out;

  finish_score (report);
  report->complete = TRUE;
  ok = TRUE;

out:
  fr_archive_set_extract_threads (0);
  fr_xz_set_threads (0);
  fr_workload_free (run.workload);
  if (run.root != NULL)
    fr_workload_delete_tree (run.root);
  g_free (run.root);
  g_free (data); g_free (zip); g_free (txz); g_free (tzst);
  if (!ok)
    {
      fr_benchmark_report_free (report);
      return NULL;
    }
  return report;
}

/* ------------------------------------------------------------------ */
/* Rendering                                                          */

static gchar *
format_bytes (guint64 bytes)
{
  if (bytes >= (1u << 30))
    return g_strdup_printf ("%.1f GiB", bytes / 1073741824.0);
  return g_strdup_printf ("%.1f MiB", bytes / 1048576.0);
}

static void
append_system (GString *out, const FrBenchmarkReport *r, gboolean markdown)
{
  gchar *ram = format_bytes (r->ram_bytes);
  gchar *when = g_date_time_format (r->when, "%Y-%m-%d %H:%M");
  const gchar *b = markdown ? "**" : "";

  g_string_append_printf (out, markdown ? "%sArchimedes %s%s — %s  \n" : "Archimedes %s%s%s — %s\n",
                          b, r->app_version, b, when);
  g_string_append_printf (out, markdown ? "%sSystem:%s %s · %u logical CPUs · %s RAM · %s  \n"
                                        : "%sSystem:%s %s · %u logical CPUs · %s RAM · %s\n",
                          b, b, r->cpu_model, r->n_cpus, ram, r->os_name);
  g_string_append_printf (out, markdown ? "%sBuild:%s  %s · %s · zlib %s%s · %s · ZIP fast path: %s  \n"
                                        : "%sBuild:%s  %s · %s · zlib %s%s · %s · ZIP fast path: %s\n",
                          b, b, r->target_arch, r->libarchive_version, r->zlib_ver,
                          r->zlib_ng ? _(" (zlib-ng)") : "",
                          r->lzma_version != NULL
                            ? (r->lzma_mt ? _("liblzma threaded decoder: on") : _("liblzma threaded decoder: off"))
                            : _("threaded xz: not built"),
                          r->zip_fastpath ? _("on") : _("off"));
  if (r->dataset_bytes > 0)
    {
      gchar *total = format_bytes (r->dataset_bytes);
      gchar *text = format_bytes (r->dataset_text_bytes);
      gchar *bin = format_bytes (r->dataset_binary_bytes);

      g_string_append_printf (out, markdown ? "%sData set:%s %s in %u files (%s text, %s binary)  \n"
                                            : "%sData set:%s %s in %u files (%s text, %s binary)\n",
                              b, b, total, r->dataset_files, text, bin);
      g_free (total); g_free (text); g_free (bin);
    }
  g_free (ram);
  g_free (when);
}

static void
append_score (GString *out, const FrBenchmarkReport *r, gboolean markdown)
{
  if (!r->complete)
    return;
  if (markdown)
    g_string_append_printf (out, "\n**%s %u** — %s %.1f MB/s, %s %.1f s\n",
                            _("Score:"), r->score, _("geometric mean"), r->geomean_mbps,
                            _("total time"), r->total_seconds);
  else
    g_string_append_printf (out, "\n%s %u   (%s %.1f MB/s, %s %.1f s)\n",
                            _("Score:"), r->score, _("geometric mean"), r->geomean_mbps,
                            _("total time"), r->total_seconds);
}

gchar *
fr_benchmark_report_to_text (const FrBenchmarkReport *r)
{
  GString *out = g_string_new (NULL);

  append_system (out, r, FALSE);
  g_string_append_printf (out, "\n%-44s %10s %12s   %s\n", _("Stage"), _("Time"), _("Speed"), _("Note"));
  g_string_append_printf (out, "%-44s %10s %12s   %s\n", "--------------------------------------------",
                          "----------", "------------", "--------------------------");
  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      const FrBenchmarkResult *res = &r->results[i];

      if (!stages[i].scored || !res->done)
        continue;
      if (res->skipped)
        g_string_append_printf (out, "%-44s %10s %12s   %s\n", fr_benchmark_stage_label (i),
                                "—", _("skipped"), res->note != NULL ? res->note : "");
      else
        g_string_append_printf (out, "%-44s %8.3f s %7.1f MB/s   %s\n", fr_benchmark_stage_label (i),
                                res->seconds, res->mbps, res->note != NULL ? res->note : "");
    }
  append_score (out, r, FALSE);
  return g_string_free (out, FALSE);
}

gchar *
fr_benchmark_report_to_markdown (const FrBenchmarkReport *r)
{
  GString *out = g_string_new (NULL);

  g_string_append_printf (out, "## %s\n\n", _("Archimedes benchmark"));
  append_system (out, r, TRUE);
  g_string_append_printf (out, "\n| %s | %s | %s | %s |\n|---|---:|---:|---|\n",
                          _("Stage"), _("Time"), _("Speed"), _("Note"));
  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      const FrBenchmarkResult *res = &r->results[i];

      if (!stages[i].scored || !res->done)
        continue;
      if (res->skipped)
        g_string_append_printf (out, "| %s | — | %s | %s |\n", fr_benchmark_stage_label (i),
                                _("skipped"), res->note != NULL ? res->note : "");
      else
        g_string_append_printf (out, "| %s | %.3f s | **%.1f MB/s** | %s |\n", fr_benchmark_stage_label (i),
                                res->seconds, res->mbps, res->note != NULL ? res->note : "");
    }
  append_score (out, r, TRUE);
  return g_string_free (out, FALSE);
}

static void
json_string (GString *out, const gchar *s)
{
  g_string_append_c (out, '"');
  for (; s != NULL && *s != '\0'; s++)
    {
      switch (*s)
        {
        case '"':  g_string_append (out, "\\\""); break;
        case '\\': g_string_append (out, "\\\\"); break;
        case '\n': g_string_append (out, "\\n");  break;
        case '\r': g_string_append (out, "\\r");  break;
        case '\t': g_string_append (out, "\\t");  break;
        default:
          if ((guchar) *s < 0x20)
            g_string_append_printf (out, "\\u%04x", (guchar) *s);
          else
            g_string_append_c (out, *s);
        }
    }
  g_string_append_c (out, '"');
}

static void
json_num (GString *out, double v)
{
  gchar buf[G_ASCII_DTOSTR_BUF_SIZE];

  g_string_append (out, g_ascii_formatd (buf, sizeof buf, "%.3f", v));
}

gchar *
fr_benchmark_report_to_json (const FrBenchmarkReport *r)
{
  GString *out = g_string_new ("{\n");
  gchar *when = g_date_time_format_iso8601 (r->when);

  g_string_append (out, "  \"app\": "); json_string (out, "archimedes"); g_string_append (out, ",\n");
  g_string_append (out, "  \"version\": "); json_string (out, r->app_version); g_string_append (out, ",\n");
  g_string_append (out, "  \"when\": "); json_string (out, when); g_string_append (out, ",\n");
  g_string_append (out, "  \"system\": {\n");
  g_string_append (out, "    \"cpu\": "); json_string (out, r->cpu_model); g_string_append (out, ",\n");
  g_string_append_printf (out, "    \"cpus\": %u,\n", r->n_cpus);
  g_string_append_printf (out, "    \"ram_bytes\": %" G_GUINT64_FORMAT ",\n", r->ram_bytes);
  g_string_append (out, "    \"os\": "); json_string (out, r->os_name); g_string_append (out, "\n  },\n");
  g_string_append (out, "  \"build\": {\n");
  g_string_append (out, "    \"target_arch\": "); json_string (out, r->target_arch); g_string_append (out, ",\n");
  g_string_append (out, "    \"libarchive\": "); json_string (out, r->libarchive_version); g_string_append (out, ",\n");
  g_string_append (out, "    \"zlib\": "); json_string (out, r->zlib_ver); g_string_append (out, ",\n");
  g_string_append_printf (out, "    \"zlib_ng\": %s,\n", r->zlib_ng ? "true" : "false");
  g_string_append (out, "    \"liblzma\": "); json_string (out, r->lzma_version != NULL ? r->lzma_version : "");
  g_string_append (out, ",\n");
  g_string_append_printf (out, "    \"lzma_mt\": %s,\n", r->lzma_mt ? "true" : "false");
  g_string_append_printf (out, "    \"zip_fastpath\": %s\n  },\n", r->zip_fastpath ? "true" : "false");
  g_string_append_printf (out, "  \"dataset\": { \"bytes\": %" G_GUINT64_FORMAT ", \"files\": %u, "
                          "\"text_bytes\": %" G_GUINT64_FORMAT ", \"binary_bytes\": %" G_GUINT64_FORMAT " },\n",
                          r->dataset_bytes, r->dataset_files, r->dataset_text_bytes, r->dataset_binary_bytes);
  g_string_append (out, "  \"stages\": [\n");
  {
    gboolean first = TRUE;

    for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
      {
        const FrBenchmarkResult *res = &r->results[i];

        if (!stages[i].scored || !res->done)
          continue;
        if (!first)
          g_string_append (out, ",\n");
        first = FALSE;
        g_string_append (out, "    { \"id\": "); json_string (out, stages[i].id);
        g_string_append (out, ", \"label\": "); json_string (out, fr_benchmark_stage_label (i));
        g_string_append_printf (out, ", \"skipped\": %s", res->skipped ? "true" : "false");
        if (!res->skipped)
          {
            g_string_append_printf (out, ", \"bytes\": %" G_GUINT64_FORMAT, res->bytes);
            if (res->output_bytes > 0)
              g_string_append_printf (out, ", \"output_bytes\": %" G_GUINT64_FORMAT, res->output_bytes);
            g_string_append (out, ", \"seconds\": "); json_num (out, res->seconds);
            g_string_append (out, ", \"mbps\": "); json_num (out, res->mbps);
          }
        if (res->note != NULL)
          {
            g_string_append (out, ", \"note\": "); json_string (out, res->note);
          }
        g_string_append (out, " }");
      }
  }
  g_string_append (out, "\n  ],\n");
  g_string_append (out, "  \"geomean_mbps\": "); json_num (out, r->geomean_mbps); g_string_append (out, ",\n");
  g_string_append_printf (out, "  \"score\": %u,\n", r->score);
  g_string_append (out, "  \"total_seconds\": "); json_num (out, r->total_seconds); g_string_append (out, ",\n");
  g_string_append_printf (out, "  \"complete\": %s\n}\n", r->complete ? "true" : "false");
  g_free (when);
  return g_string_free (out, FALSE);
}
