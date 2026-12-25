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
 * fr-benchmark.h — WinRAR-style performance benchmark of the archive
 * backend (`archimedes --benchmark`, Alt+B in the window). Generates a
 * deterministic data set, runs every stage through the same code the
 * application uses and reports MB/s per stage plus one overall score.
 * Synchronous; call it from a worker thread in a GUI. Part of
 * archimedes-core; no GTK.
 */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum
{
  FR_BENCH_PREPARE,            /* data set generation (not scored)   */
  FR_BENCH_ZIP_COMPRESS,
  FR_BENCH_ZIP_EXTRACT_1T,
  FR_BENCH_ZIP_EXTRACT_MT,
  FR_BENCH_ZIP_FAST_ADD,
  FR_BENCH_ZIP_FAST_DELETE,
  FR_BENCH_TXZ_COMPRESS,
  FR_BENCH_TXZ_EXTRACT_1T,
  FR_BENCH_TXZ_EXTRACT_MT,
  FR_BENCH_TZST_COMPRESS,
  FR_BENCH_TZST_EXTRACT,
  FR_BENCH_N_STAGES
} FrBenchmarkStage;

typedef struct
{
  FrBenchmarkStage stage;
  guint64  bytes;          /* bytes the speed refers to               */
  guint64  output_bytes;   /* archive size after a compression stage  */
  double   seconds;
  double   mbps;           /* bytes / seconds / 1e6                   */
  gboolean done;           /* measured                                */
  gboolean skipped;
  gchar   *note;           /* ratio, reason for skipping, …           */
} FrBenchmarkResult;

typedef struct
{
  /* System and build */
  gchar   *app_version;
  gchar   *target_arch;
  guint    n_cpus;
  gchar   *cpu_model;
  guint64  ram_bytes;
  gchar   *libarchive_version;
  gchar   *zlib_ver;
  gboolean zlib_ng;
  gchar   *lzma_version;
  gboolean lzma_mt;        /* threaded decoder compiled in and usable */
  gboolean zip_fastpath;
  gchar   *os_name;

  /* Data set */
  guint64  dataset_bytes;
  guint    dataset_files;
  guint64  dataset_text_bytes;
  guint64  dataset_binary_bytes;

  /* Results */
  FrBenchmarkResult results[FR_BENCH_N_STAGES];
  double   total_seconds;
  double   geomean_mbps;   /* over the measured, scored stages        */
  guint    score;          /* round (geomean_mbps * 10)               */
  GDateTime *when;
  gboolean complete;       /* FALSE after cancellation/error          */
} FrBenchmarkReport;

/* Live progress from the worker: `fraction` within the stage (0..1,
 * may stay 0 for stages without byte progress), `mbps` so far. */
typedef void (*FrBenchmarkProgressFunc) (FrBenchmarkStage stage,
                                         double           fraction,
                                         double           mbps,
                                         gpointer         user_data);

const gchar       *fr_benchmark_stage_id    (FrBenchmarkStage stage);
const gchar       *fr_benchmark_stage_label (FrBenchmarkStage stage);  /* translated */
gboolean           fr_benchmark_stage_scored(FrBenchmarkStage stage);

/* System/build information only (for the dialog before a run). */
FrBenchmarkReport *fr_benchmark_report_new_system (void);

/* Runs all stages. Returns NULL with G_IO_ERROR_CANCELLED or another
 * error; partial numbers are lost in that case. */
FrBenchmarkReport *fr_benchmark_run (GCancellable            *cancellable,
                                     FrBenchmarkProgressFunc  progress,
                                     gpointer                 user_data,
                                     GError                 **error);

gchar             *fr_benchmark_report_to_text     (const FrBenchmarkReport *report);
gchar             *fr_benchmark_report_to_markdown (const FrBenchmarkReport *report);
gchar             *fr_benchmark_report_to_json     (const FrBenchmarkReport *report);
void               fr_benchmark_report_free        (FrBenchmarkReport *report);

G_END_DECLS
