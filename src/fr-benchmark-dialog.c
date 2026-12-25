/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   GTK 4 / libadwaita front end of the benchmark.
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
 * fr-benchmark-dialog.c — see fr-benchmark-dialog.h.
 *
 * Layout (top to bottom, inside an AdwDialog with a header bar):
 *
 *   ┌ Configuration ───────────────────────────┐  AdwPreferencesGroup
 *   │ Target architecture          x86-64-v4   │  with one AdwActionRow
 *   │ Processor      Intel …, 8 threads        │  per fact
 *   │ zlib           1.3.1 (zlib-ng)           │
 *   │ liblzma threaded decoder     On          │
 *   │ ZIP fast path                On          │
 *   └──────────────────────────────────────────┘
 *   ┌──────────────────────────────────────────┐  score card
 *   │                 1312                     │
 *   │       geometric mean 131.2 MB/s          │
 *   └──────────────────────────────────────────┘
 *   ┌ Stages ──────────────────────────────────┐  one row per scored
 *   │ ZIP (Deflate): compress       21.0 MB/s  │  stage; the running
 *   │ ZIP: extract, 1 thread   ▓▓▓▓▓░░░ 45 %   │  one shows a
 *   │ …                                        │  GtkProgressBar
 *   └──────────────────────────────────────────┘
 *   [ Start ]                      [ Copy Report ]
 *
 * The benchmark runs in a GTask thread. Its progress callback is
 * marshalled to the main context (at most ~20 updates per second).
 * Stop and closing the dialog cancel the GCancellable; the dialog
 * waits for the thread to return before it actually closes so the
 * temporary directory is gone when the user is back in the window.
 */
#include "fr-config.h"
#include "fr-benchmark-dialog.h"
#include "fr-benchmark.h"

#include <adwaita.h>
#include <glib/gi18n.h>

typedef struct
{
  GtkWidget      *row;
  GtkLabel       *value;
  GtkProgressBar *bar;
  GtkImage       *check;
} StageRow;

typedef struct
{
  AdwDialog       *dialog;
  AdwToastOverlay *toasts;
  GtkButton       *start_button;
  GtkButton       *copy_button;
  GtkLabel        *status;
  GtkLabel        *score_value;
  GtkLabel        *score_caption;
  GtkWidget       *score_card;
  StageRow         rows[FR_BENCH_N_STAGES];

  GCancellable    *cancellable;
  gboolean         running;
  gboolean         close_when_done;
  gint64           last_update;      /* monotonic µs of last UI post */
  FrBenchmarkReport *report;         /* last complete run, or NULL   */
} BenchDialog;

typedef struct
{
  BenchDialog     *bd;
  FrBenchmarkStage stage;
  double           fraction;
  double           mbps;
} ProgressMsg;

/* ------------------------------------------------------------------ */
/* UI state                                                           */

static void
set_running_ui (BenchDialog *bd, gboolean running)
{
  bd->running = running;
  if (running)
    {
      gtk_button_set_label (bd->start_button, _("_Stop"));
      gtk_widget_remove_css_class (GTK_WIDGET (bd->start_button), "suggested-action");
      gtk_widget_add_css_class (GTK_WIDGET (bd->start_button), "destructive-action");
    }
  else
    {
      gtk_button_set_label (bd->start_button, bd->report != NULL ? _("Run _Again") : _("_Start"));
      gtk_widget_remove_css_class (GTK_WIDGET (bd->start_button), "destructive-action");
      gtk_widget_add_css_class (GTK_WIDGET (bd->start_button), "suggested-action");
    }
  gtk_widget_set_sensitive (GTK_WIDGET (bd->copy_button), !running && bd->report != NULL);
  adw_dialog_set_can_close (bd->dialog, !running);
}

static void
reset_rows (BenchDialog *bd)
{
  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      StageRow *r = &bd->rows[i];

      if (r->row == NULL)
        continue;
      gtk_label_set_text (r->value, "");
      gtk_widget_set_visible (GTK_WIDGET (r->bar), FALSE);
      gtk_progress_bar_set_fraction (r->bar, 0.0);
      gtk_widget_set_visible (GTK_WIDGET (r->check), FALSE);
      gtk_widget_remove_css_class (r->row, "dim-label");
    }
  gtk_label_set_text (bd->score_value, "—");
  gtk_label_set_text (bd->score_caption, _("Run the benchmark to get a score"));
}

static void
show_report (BenchDialog *bd, const FrBenchmarkReport *report)
{
  gchar *score = g_strdup_printf ("%u", report->score);
  gchar *caption = g_strdup_printf (_("Geometric mean %.1f MB/s · %.1f s total"),
                                    report->geomean_mbps, report->total_seconds);

  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      StageRow *r = &bd->rows[i];
      const FrBenchmarkResult *res = &report->results[i];

      if (r->row == NULL || !res->done)
        continue;
      gtk_widget_set_visible (GTK_WIDGET (r->bar), FALSE);
      if (res->skipped)
        {
          gtk_label_set_text (r->value, _("skipped"));
          gtk_widget_add_css_class (r->row, "dim-label");
        }
      else
        {
          gchar *v = g_strdup_printf (_("%.1f MB/s"), res->mbps);

          gtk_label_set_text (r->value, v);
          g_free (v);
          gtk_widget_set_visible (GTK_WIDGET (r->check), TRUE);
        }
      if (res->note != NULL)
        gtk_widget_set_tooltip_text (r->row, res->note);
    }
  gtk_label_set_text (bd->score_value, score);
  gtk_label_set_text (bd->score_caption, caption);
  g_free (score);
  g_free (caption);
}

/* ------------------------------------------------------------------ */
/* Worker → main thread                                               */

static void
progress_msg_free (gpointer data)
{
  ProgressMsg *msg = data;

  g_object_unref (msg->bd->dialog);
  g_free (msg);
}

static gboolean
apply_progress (gpointer data)
{
  ProgressMsg *msg = data;
  BenchDialog *bd = msg->bd;
  StageRow *r = &bd->rows[msg->stage];
  gchar *text;

  if (!bd->running)
    return G_SOURCE_REMOVE;        /* stale message after cancel    */

  text = g_strdup_printf (_("Running: %s"), fr_benchmark_stage_label (msg->stage));
  gtk_label_set_text (bd->status, text);
  g_free (text);

  if (r->row != NULL)
    {
      if (msg->fraction >= 1.0)
        {
          gtk_widget_set_visible (GTK_WIDGET (r->bar), FALSE);
          if (msg->mbps > 0)
            {
              text = g_strdup_printf (_("%.1f MB/s"), msg->mbps);
              gtk_label_set_text (r->value, text);
              g_free (text);
              gtk_widget_set_visible (GTK_WIDGET (r->check), TRUE);
            }
          else
            gtk_label_set_text (r->value, _("skipped"));
        }
      else
        {
          gtk_widget_set_visible (GTK_WIDGET (r->bar), TRUE);
          gtk_progress_bar_set_fraction (r->bar, msg->fraction);
          if (msg->mbps > 0)
            {
              text = g_strdup_printf (_("%.1f MB/s"), msg->mbps);
              gtk_label_set_text (r->value, text);
              g_free (text);
            }
          else
            gtk_label_set_text (r->value, "…");
        }
    }
  return G_SOURCE_REMOVE;
}

static void
on_progress (FrBenchmarkStage stage,
             double           fraction,
             double           mbps,
             gpointer         user_data)
{
  BenchDialog *bd = user_data;
  gint64 now = g_get_monotonic_time ();
  ProgressMsg *msg;

  /* Throttle intermediate updates; stage boundaries always go through. */
  if (fraction > 0.0 && fraction < 1.0 && now - bd->last_update < 50000)
    return;
  bd->last_update = now;

  msg = g_new0 (ProgressMsg, 1);
  msg->bd = bd;
  msg->stage = stage;
  msg->fraction = fraction;
  msg->mbps = mbps;
  /* `bd` is owned by the dialog object; keep it alive until the
   * message was handled (the dialog may be force-closed meanwhile). */
  g_object_ref (bd->dialog);
  g_main_context_invoke_full (NULL, G_PRIORITY_DEFAULT, apply_progress, msg, progress_msg_free);
}

static void
run_in_thread (GTask        *task,
               gpointer      source_object,
               gpointer      task_data,
               GCancellable *cancellable)
{
  BenchDialog *bd = task_data;
  GError *error = NULL;
  FrBenchmarkReport *report;

  (void) source_object;
  report = fr_benchmark_run (cancellable, on_progress, bd, &error);
  if (report != NULL)
    g_task_return_pointer (task, report, (GDestroyNotify) fr_benchmark_report_free);
  else
    g_task_return_error (task, error);
}

static void
run_finished (GObject *source, GAsyncResult *result, gpointer user_data)
{
  BenchDialog *bd = user_data;
  GError *error = NULL;
  FrBenchmarkReport *report;

  (void) source;
  report = g_task_propagate_pointer (G_TASK (result), &error);
  /* Stale progress messages are dropped by apply_progress() once
   * running is FALSE; any still queued hold only `bd`, which lives as
   * long as the dialog. */
  g_clear_object (&bd->cancellable);
  set_running_ui (bd, FALSE);

  if (bd->close_when_done)
    {
      g_clear_pointer (&report, fr_benchmark_report_free);
      g_clear_error (&error);
      adw_dialog_force_close (bd->dialog);
      return;
    }
  if (report != NULL)
    {
      g_clear_pointer (&bd->report, fr_benchmark_report_free);
      bd->report = report;
      show_report (bd, report);
      gtk_label_set_text (bd->status, _("Done"));
      set_running_ui (bd, FALSE);      /* refresh labels with report */
    }
  else if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      reset_rows (bd);
      gtk_label_set_text (bd->status, _("Stopped"));
    }
  else
    {
      gchar *text = g_strdup_printf (_("Benchmark failed: %s"), error != NULL ? error->message : "?");

      reset_rows (bd);
      gtk_label_set_text (bd->status, text);
      g_free (text);
    }
  g_clear_error (&error);
}

static void
start (BenchDialog *bd)
{
  GTask *task;

  g_clear_pointer (&bd->report, fr_benchmark_report_free);
  reset_rows (bd);
  gtk_label_set_text (bd->status, _("Starting…"));
  bd->cancellable = g_cancellable_new ();
  bd->last_update = 0;
  set_running_ui (bd, TRUE);

  task = g_task_new (NULL, bd->cancellable, run_finished, bd);
  g_task_set_task_data (task, bd, NULL);
  /* The task must report back even when cancelled: run_finished()
   * owns the state transition. */
  g_task_set_check_cancellable (task, FALSE);
  g_task_set_return_on_cancel (task, FALSE);
  g_task_run_in_thread (task, run_in_thread);
  g_object_unref (task);
}

/* ------------------------------------------------------------------ */
/* Signals                                                            */

static void
on_start_clicked (GtkButton *button, gpointer user_data)
{
  BenchDialog *bd = user_data;

  (void) button;
  if (bd->running)
    {
      g_cancellable_cancel (bd->cancellable);
      gtk_label_set_text (bd->status, _("Stopping…"));
      gtk_widget_set_sensitive (GTK_WIDGET (bd->start_button), FALSE);
    }
  else
    {
      gtk_widget_set_sensitive (GTK_WIDGET (bd->start_button), TRUE);
      start (bd);
    }
}

static void
on_copy_clicked (GtkButton *button, gpointer user_data)
{
  BenchDialog *bd = user_data;
  gchar *markdown;

  if (bd->report == NULL)
    return;
  markdown = fr_benchmark_report_to_markdown (bd->report);
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (button)), markdown);
  g_free (markdown);
  adw_toast_overlay_add_toast (bd->toasts, adw_toast_new (_("Report copied to clipboard")));
}

static void
on_close_attempt (AdwDialog *dialog, gpointer user_data)
{
  BenchDialog *bd = user_data;

  if (bd->running)
    {
      /* Cancel, then close from run_finished(). */
      bd->close_when_done = TRUE;
      g_cancellable_cancel (bd->cancellable);
      gtk_label_set_text (bd->status, _("Stopping…"));
      gtk_widget_set_sensitive (GTK_WIDGET (bd->start_button), FALSE);
    }
  else
    adw_dialog_force_close (dialog);
}

static void
bench_dialog_free (gpointer data)
{
  BenchDialog *bd = data;

  g_clear_pointer (&bd->report, fr_benchmark_report_free);
  g_clear_object (&bd->cancellable);
  g_free (bd);
}

/* ------------------------------------------------------------------ */
/* Construction                                                       */

/* HIG "property" row: title above, value as the subtitle. */
static void
add_fact (AdwPreferencesGroup *group, const gchar *title, const gchar *value, const gchar *badge)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  adw_action_row_set_subtitle (row, value);
  adw_action_row_set_subtitle_selectable (row, TRUE);
  gtk_widget_add_css_class (GTK_WIDGET (row), "property");
  if (badge != NULL)
    {
      GtkLabel *b = GTK_LABEL (gtk_label_new (badge));

      gtk_widget_add_css_class (GTK_WIDGET (b), "accent");
      gtk_widget_add_css_class (GTK_WIDGET (b), "caption-heading");
      gtk_widget_set_valign (GTK_WIDGET (b), GTK_ALIGN_CENTER);
      adw_action_row_add_suffix (row, GTK_WIDGET (b));
    }
  adw_preferences_group_add (group, GTK_WIDGET (row));
}

static gchar *
format_bytes (guint64 bytes)
{
  if (bytes >= (1u << 30))
    return g_strdup_printf (_("%.1f GiB"), bytes / 1073741824.0);
  return g_strdup_printf (_("%.1f MiB"), bytes / 1048576.0);
}

static GtkWidget *
build_configuration (void)
{
  AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  FrBenchmarkReport *info = fr_benchmark_report_new_system ();
  gchar *cpu, *ram, *zlib;

  adw_preferences_group_set_title (group, _("Configuration"));

  add_fact (group, _("Target Architecture"), info->target_arch, NULL);
  ram = format_bytes (info->ram_bytes);
  cpu = g_strdup_printf (ngettext ("%s · %u thread · %s RAM", "%s · %u threads · %s RAM", info->n_cpus),
                         info->cpu_model, info->n_cpus, ram);
  add_fact (group, _("Processor"), cpu, NULL);
  zlib = g_strdup_printf ("%s · zlib %s", info->libarchive_version, info->zlib_ver);
  add_fact (group, _("libarchive / Deflate"), zlib, info->zlib_ng ? _("zlib-ng") : NULL);
  add_fact (group, _("liblzma Threaded Decoder"),
            info->lzma_version == NULL ? _("Not built") : (info->lzma_mt ? _("On") : _("Off")),
            info->lzma_version);
  add_fact (group, _("ZIP Fast Path"), info->zip_fastpath ? _("On") : _("Off"), NULL);

  g_free (cpu); g_free (ram); g_free (zlib);
  fr_benchmark_report_free (info);
  return GTK_WIDGET (group);
}

static GtkWidget *
build_score_card (BenchDialog *bd)
{
  GtkBox *card = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
  GtkLabel *title = GTK_LABEL (gtk_label_new (_("Score")));
  PangoAttrList *attrs = pango_attr_list_new ();

  gtk_widget_add_css_class (GTK_WIDGET (card), "card");
  gtk_widget_set_margin_top (GTK_WIDGET (card), 18);
  gtk_widget_set_margin_bottom (GTK_WIDGET (card), 18);
  gtk_widget_add_css_class (GTK_WIDGET (title), "caption-heading");
  gtk_widget_add_css_class (GTK_WIDGET (title), "dim-label");
  gtk_widget_set_margin_top (GTK_WIDGET (title), 18);
  gtk_box_append (card, GTK_WIDGET (title));

  bd->score_value = GTK_LABEL (gtk_label_new ("—"));
  pango_attr_list_insert (attrs, pango_attr_scale_new (3.6));
  pango_attr_list_insert (attrs, pango_attr_weight_new (PANGO_WEIGHT_BOLD));
  pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum=1"));
  gtk_label_set_attributes (bd->score_value, attrs);
  pango_attr_list_unref (attrs);
  gtk_widget_add_css_class (GTK_WIDGET (bd->score_value), "accent");
  gtk_box_append (card, GTK_WIDGET (bd->score_value));

  bd->score_caption = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (bd->score_caption), "dim-label");
  gtk_label_set_wrap (bd->score_caption, TRUE);
  gtk_label_set_justify (bd->score_caption, GTK_JUSTIFY_CENTER);
  gtk_widget_set_margin_bottom (GTK_WIDGET (bd->score_caption), 18);
  gtk_widget_set_margin_start (GTK_WIDGET (bd->score_caption), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (bd->score_caption), 12);
  gtk_box_append (card, GTK_WIDGET (bd->score_caption));

  bd->score_card = GTK_WIDGET (card);
  return GTK_WIDGET (card);
}

static GtkWidget *
build_stages (BenchDialog *bd)
{
  AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  GtkListBox *list = GTK_LIST_BOX (gtk_list_box_new ());

  adw_preferences_group_set_title (group, _("Stages"));
  adw_preferences_group_set_description (group, _("Speeds refer to uncompressed data, in MB/s."));
  gtk_list_box_set_selection_mode (list, GTK_SELECTION_NONE);
  gtk_widget_add_css_class (GTK_WIDGET (list), "boxed-list");

  for (guint i = 0; i < FR_BENCH_N_STAGES; i++)
    {
      StageRow *r = &bd->rows[i];
      GtkListBoxRow *row;
      GtkBox *vbox, *hbox;
      GtkLabel *name;

      if (!fr_benchmark_stage_scored (i))
        continue;

      row = GTK_LIST_BOX_ROW (gtk_list_box_row_new ());
      gtk_list_box_row_set_activatable (row, FALSE);
      gtk_list_box_row_set_selectable (row, FALSE);

      vbox = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
      gtk_widget_set_margin_top (GTK_WIDGET (vbox), 10);
      gtk_widget_set_margin_bottom (GTK_WIDGET (vbox), 10);
      gtk_widget_set_margin_start (GTK_WIDGET (vbox), 12);
      gtk_widget_set_margin_end (GTK_WIDGET (vbox), 12);

      hbox = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
      name = GTK_LABEL (gtk_label_new (fr_benchmark_stage_label (i)));
      gtk_label_set_xalign (name, 0.0);
      gtk_label_set_ellipsize (name, PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (GTK_WIDGET (name), TRUE);
      gtk_box_append (hbox, GTK_WIDGET (name));

      r->value = GTK_LABEL (gtk_label_new (""));
      gtk_widget_add_css_class (GTK_WIDGET (r->value), "numeric");
      gtk_widget_add_css_class (GTK_WIDGET (r->value), "dim-label");
      gtk_label_set_xalign (r->value, 1.0);
      gtk_label_set_width_chars (r->value, 11);
      gtk_box_append (hbox, GTK_WIDGET (r->value));

      r->check = GTK_IMAGE (gtk_image_new_from_icon_name ("object-select-symbolic"));
      gtk_widget_add_css_class (GTK_WIDGET (r->check), "success");
      gtk_widget_set_visible (GTK_WIDGET (r->check), FALSE);
      gtk_box_append (hbox, GTK_WIDGET (r->check));
      gtk_box_append (vbox, GTK_WIDGET (hbox));

      r->bar = GTK_PROGRESS_BAR (gtk_progress_bar_new ());
      gtk_widget_set_visible (GTK_WIDGET (r->bar), FALSE);
      gtk_box_append (vbox, GTK_WIDGET (r->bar));

      gtk_list_box_row_set_child (row, GTK_WIDGET (vbox));
      gtk_list_box_append (list, GTK_WIDGET (row));
      r->row = GTK_WIDGET (row);
    }
  adw_preferences_group_add (group, GTK_WIDGET (list));
  return GTK_WIDGET (group);
}

void
fr_benchmark_dialog_show (GtkWindow *parent)
{
  BenchDialog *bd = g_new0 (BenchDialog, 1);
  AdwDialog *dialog = ADW_DIALOG (adw_dialog_new ());
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *header = ADW_HEADER_BAR (adw_header_bar_new ());
  GtkScrolledWindow *scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  AdwClamp *clamp = ADW_CLAMP (adw_clamp_new ());
  GtkBox *content = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  GtkBox *actions = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));

  bd->dialog = dialog;
  adw_dialog_set_title (dialog, _("Benchmark"));
  adw_dialog_set_content_width (dialog, 600);
  adw_dialog_set_content_height (dialog, 760);

  adw_header_bar_set_title_widget (header, adw_window_title_new (_("Benchmark"), NULL));
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  gtk_widget_set_margin_start (GTK_WIDGET (content), 18);
  gtk_widget_set_margin_end (GTK_WIDGET (content), 18);
  gtk_widget_set_margin_top (GTK_WIDGET (content), 12);
  gtk_widget_set_margin_bottom (GTK_WIDGET (content), 18);
  gtk_box_append (content, build_configuration ());
  gtk_box_append (content, build_score_card (bd));
  gtk_box_append (content, build_stages (bd));

  adw_clamp_set_maximum_size (clamp, 640);
  adw_clamp_set_child (clamp, GTK_WIDGET (content));
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (clamp));
  gtk_scrolled_window_set_policy (scroller, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_vexpand (GTK_WIDGET (scroller), TRUE);

  bd->toasts = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  adw_toast_overlay_set_child (bd->toasts, GTK_WIDGET (scroller));
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (bd->toasts));

  /* Bottom bar: Start/Stop, status, Copy Report. */
  gtk_widget_set_margin_start (GTK_WIDGET (actions), 18);
  gtk_widget_set_margin_end (GTK_WIDGET (actions), 18);
  gtk_widget_set_margin_top (GTK_WIDGET (actions), 12);
  gtk_widget_set_margin_bottom (GTK_WIDGET (actions), 12);

  bd->start_button = GTK_BUTTON (gtk_button_new_with_mnemonic (_("_Start")));
  gtk_widget_add_css_class (GTK_WIDGET (bd->start_button), "pill");
  gtk_widget_set_size_request (GTK_WIDGET (bd->start_button), 120, -1);
  g_signal_connect (bd->start_button, "clicked", G_CALLBACK (on_start_clicked), bd);
  gtk_box_append (actions, GTK_WIDGET (bd->start_button));

  bd->status = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (bd->status), "dim-label");
  gtk_label_set_xalign (bd->status, 0.0);
  gtk_label_set_ellipsize (bd->status, PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (GTK_WIDGET (bd->status), TRUE);
  gtk_box_append (actions, GTK_WIDGET (bd->status));

  bd->copy_button = GTK_BUTTON (gtk_button_new_with_mnemonic (_("_Copy Report")));
  gtk_widget_add_css_class (GTK_WIDGET (bd->copy_button), "pill");
  gtk_widget_set_tooltip_text (GTK_WIDGET (bd->copy_button), _("Copy the results as a Markdown table"));
  g_signal_connect (bd->copy_button, "clicked", G_CALLBACK (on_copy_clicked), bd);
  gtk_box_append (actions, GTK_WIDGET (bd->copy_button));

  adw_toolbar_view_add_bottom_bar (toolbar, GTK_WIDGET (actions));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
  adw_dialog_set_default_widget (dialog, GTK_WIDGET (bd->start_button));

  g_signal_connect (dialog, "close-attempt", G_CALLBACK (on_close_attempt), bd);
  g_object_set_data_full (G_OBJECT (dialog), "fr-benchmark-dialog", bd, bench_dialog_free);

  reset_rows (bd);
  set_running_ui (bd, FALSE);
  adw_dialog_present (dialog, GTK_WIDGET (parent));
}
