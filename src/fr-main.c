/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/main.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2003 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   rewritten as a thin GtkApplication launcher for GTK 4;
 *   headless --self-test / --benchmark / --benchmark-json modes added.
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

#include "fr-config.h"
#include "fr-application.h"
#include "fr-benchmark.h"
#include "fr-selftest.h"

#include <glib/gi18n.h>
#include <glib-unix.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Headless modes: --self-test, --benchmark, --benchmark-json          */
/*                                                                     */
/* Handled here, before GtkApplication exists, so they work over SSH  */
/* and in CI without a display. Ctrl+C turns into a GCancellable:     */
/* the running stage stops at its next checkpoint and the temporary   */
/* directory is removed like after a normal run.                       */

static GCancellable *cli_cancellable;

static void
on_sigint (int signum)
{
  (void) signum;
  if (cli_cancellable != NULL)
    g_cancellable_cancel (cli_cancellable);
}

static void
install_sigint (void)
{
  struct sigaction sa;

  memset (&sa, 0, sizeof sa);
  sa.sa_handler = on_sigint;
  sigemptyset (&sa.sa_mask);
  sa.sa_flags = 0;              /* no SA_RESTART: blocking reads wake up */
  sigaction (SIGINT, &sa, NULL);
  sigaction (SIGTERM, &sa, NULL);
}

static void
selftest_report (const gchar      *name,
                 FrSelfTestStatus  status,
                 const gchar      *detail,
                 gpointer          user_data)
{
  static const gchar *tags[] = { "[PASS]", "[FAIL]", "[SKIP]" };

  (void) user_data;
  if (detail != NULL && *detail != '\0')
    printf ("%s %s — %s\n", tags[status], name, detail);
  else
    printf ("%s %s\n", tags[status], name);
  fflush (stdout);
}

static int
run_self_test (void)
{
  FrSelfTestSummary summary = { 0 };
  gboolean ok;

  printf ("Archimedes %s self-test\n", VERSION);
  ok = fr_selftest_run (cli_cancellable, selftest_report, NULL, &summary);
  printf ("%u passed, %u failed, %u skipped\n", summary.passed, summary.failed, summary.skipped);
  if (g_cancellable_is_cancelled (cli_cancellable))
    printf ("Interrupted.\n");
  fflush (stdout);
  g_free (summary.temp_dir);
  return ok ? 0 : 1;
}

typedef struct
{
  FrBenchmarkStage last_stage;
  gboolean tty;
} BenchCli;

static void
benchmark_progress (FrBenchmarkStage stage,
                    double           fraction,
                    double           mbps,
                    gpointer         user_data)
{
  BenchCli *cli = user_data;

  if (stage != cli->last_stage)
    {
      if (cli->last_stage != FR_BENCH_N_STAGES)
        fputs ("\n", stderr);
      cli->last_stage = stage;
      fprintf (stderr, "  %-44s", fr_benchmark_stage_label (stage));
    }
  if (cli->tty)
    {
      if (fraction >= 1.0 && mbps > 0 && fr_benchmark_stage_scored (stage))
        fprintf (stderr, "\r  %-44s %7.1f MB/s   ", fr_benchmark_stage_label (stage), mbps);
      else if (fraction >= 1.0)
        fprintf (stderr, "\r  %-44s done         ", fr_benchmark_stage_label (stage));
      else if (mbps > 0)
        fprintf (stderr, "\r  %-44s %3.0f %%  %7.1f MB/s", fr_benchmark_stage_label (stage),
                 fraction * 100.0, mbps);
      fflush (stderr);
    }
  else if (fraction >= 1.0)
    {
      if (mbps > 0 && fr_benchmark_stage_scored (stage))
        fprintf (stderr, " %7.1f MB/s", mbps);
      else
        fputs (" done", stderr);
    }
}

static int
run_benchmark (gboolean json)
{
  BenchCli cli = { FR_BENCH_N_STAGES, isatty (fileno (stderr)) };
  GError *error = NULL;
  FrBenchmarkReport *report;
  gchar *text;

  if (!json)
    fprintf (stderr, "Archimedes %s benchmark — press Ctrl+C to stop\n", VERSION);
  report = fr_benchmark_run (cli_cancellable, json ? NULL : benchmark_progress, &cli, &error);
  if (!json)
    fputs ("\n\n", stderr);
  if (report == NULL)
    {
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        fprintf (stderr, "Benchmark interrupted.\n");
      else
        fprintf (stderr, "Benchmark failed: %s\n", error != NULL ? error->message : "?");
      g_clear_error (&error);
      return 1;
    }
  text = json ? fr_benchmark_report_to_json (report) : fr_benchmark_report_to_text (report);
  fputs (text, stdout);
  fflush (stdout);
  g_free (text);
  fr_benchmark_report_free (report);
  return 0;
}

/* Returns TRUE when a headless mode ran; `status` is its exit code. */
static gboolean
handle_headless_modes (int argc, char *argv[], int *status)
{
  enum { NONE, SELF_TEST, BENCH, BENCH_JSON } mode = NONE;

  for (int i = 1; i < argc; i++)
    {
      if (strcmp (argv[i], "--") == 0)
        break;
      if (strcmp (argv[i], "--self-test") == 0)
        mode = SELF_TEST;
      else if (strcmp (argv[i], "--benchmark") == 0)
        mode = BENCH;
      else if (strcmp (argv[i], "--benchmark-json") == 0)
        mode = BENCH_JSON;
    }
  if (mode == NONE)
    return FALSE;

  /* Stage names, notes and messages come out in the user's locale on
   * a terminal; machine output stays ASCII-only on the JSON side. */
  if (mode == BENCH_JSON)
    setlocale (LC_ALL, "C");
  setvbuf (stdout, NULL, _IOLBF, 0);
  cli_cancellable = g_cancellable_new ();
  install_sigint ();

  switch (mode)
    {
    case SELF_TEST:  *status = run_self_test (); break;
    case BENCH:      *status = run_benchmark (FALSE); break;
    case BENCH_JSON: *status = run_benchmark (TRUE); break;
    default: g_assert_not_reached ();
    }
  g_clear_object (&cli_cancellable);
  return TRUE;
}

int
main (int   argc,
      char *argv[])
{
  GtkApplication *application;
  int status;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);

  if (handle_headless_modes (argc, argv, &status))
    return status;

  application = fr_application_new ();
  status = g_application_run (G_APPLICATION (application), argc, argv);
  g_object_unref (application);

  return status;
}
