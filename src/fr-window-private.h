/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-window.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2007 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   private window state split out of fr-window.c for the GTK 4 rewrite.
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

/* Private definitions shared between fr-window.c (construction,
 * navigation, actions) and fr-window-ops.c (file operations).
 * Not installed. */

#include "fr-window.h"
#include "fr-archive.h"
#include "fr-dialogs.h"

#include "fr-config.h"  /* must precede gi18n.h so _() uses our textdomain */
#include <glib/gi18n.h>

struct _FrWindow
{
  AdwApplicationWindow parent_instance;

  FrArchive   *archive;
  GSettings   *settings;
  GCancellable *cancellable;
  gboolean     busy;

  /* Header bar */
  GtkButton        *back_button;
  GtkButton        *forward_button;
  GtkButton        *add_button;
  GtkToggleButton  *search_button;

  /* Search */
  GtkSearchBar    *search_bar;
  GtkSearchEntry  *search_entry;
  gchar           *search_query;      /* case-folded, NULL = no search */

  /* Location entry in the content header bar */
  GtkEntry        *location_entry;
  gchar           *current_path;      /* "" = archive root */

  /* Navigation history: queues of gchar* folder paths */
  GQueue           back_queue;
  GQueue           forward_queue;

  /* Archive comment (shown above the file list when present) */
  GtkWidget       *comment_section;
  GtkLabel        *comment_label;

  /* Main stack */
  GtkStack        *main_stack;
  AdwToastOverlay *toast_overlay;
  GtkColumnView   *list_view;
  GtkColumnViewColumn *name_column;
  GtkColumnViewColumn *size_column;
  GtkColumnViewColumn *type_column;
  GtkColumnViewColumn *modified_column;
  gboolean         applying_sort;
  GtkSpinner      *loading_spinner;
  GtkBox          *recent_section;
  GtkListBox      *recent_list;

  /* Models: GListStore -> Sort -> Filter -> SingleSelection */
  GtkSortListModel   *sort_model;
  GtkFlattenListModel *flatten_model;
  GtkFilterListModel *filter_model;
  GListStore         *parent_model;
  FrArchiveFile      *parent_file;
  GtkCustomFilter    *custom_filter;
  GtkSingleSelection *selection;
  gint                sort_column;    /* 0 name, 1 size, 2 modified, 3 path */
  gboolean            sort_descending;

  /* Bottom bar */
  GtkStack        *bottom_stack;
  GtkLabel        *selection_label;
  GtkProgressBar  *progress_bar;
  GtkLabel        *progress_label;

  /* Worker → main thread progress marshaling. The worker only
   * stores the newest values; one rate-limited main-loop source
   * pushes them into the widgets (see fr_window_progress_callback). */
  GMutex           progress_lock;
  double           progress_fraction;
  gchar           *progress_file;
  gboolean         progress_file_dirty;
  guint            progress_source;    /* pending source id, 0 = none */
  gint64           progress_shown_at;  /* monotonic µs of last UI push */

  /* State */
  GFile           *extract_dir;       /* last extraction folder, may be NULL */
  GFile           *undo_backup;       /* backup before last deletion        */
  GFile           *undo_archive;      /* archive the backup belongs to      */
  GList           *pending_drop_files;/* GFiles dropped on the welcome page */
};

/* --- shared helpers implemented in fr-window.c --- */

void        fr_window_begin_operation   (FrWindow    *self,
                                         const gchar *label);
void        fr_window_end_operation     (FrWindow    *self);
void        fr_window_progress_callback (double       fraction,
                                         const gchar *current_file,
                                         gpointer     user_data);
void        fr_window_show_toast        (FrWindow    *self,
                                         const gchar *title,
                                         const gchar *button_label,
                                         const gchar *action_name,
                                         GVariant    *action_target);
void        fr_window_show_error        (FrWindow    *self,
                                         const gchar *heading,
                                         const gchar *message);
void        fr_window_refresh_actions   (FrWindow    *self);
void        fr_window_refresh_title     (FrWindow    *self);
void        fr_window_refresh_pathbar   (FrWindow    *self);
void        fr_window_update_visible_state (FrWindow *self);
void        fr_window_filter_changed    (FrWindow    *self);
void        fr_window_navigate_to       (FrWindow    *self,
                                         const gchar *path);
void        fr_window_reset_navigation  (FrWindow    *self);
void        fr_window_after_load_success (FrWindow   *self);
void        fr_window_reload_archive    (FrWindow    *self);
void        fr_window_add_recent        (FrWindow    *self,
                                         GFile       *file);
void        fr_window_refresh_recents   (FrWindow    *self);
gboolean    fr_window_file_is_selected  (FrWindow    *self,
                                         FrArchiveFile *file);
guint       fr_window_get_selected_files (FrWindow   *self,
                                         GPtrArray  *out_array);
gboolean    fr_window_entry_matches     (FrWindow    *self,
                                         FrArchiveFile *file);
GFile      *fr_window_get_extract_default_dir (FrWindow *self);
gboolean    fr_window_delete_recursively (const gchar *path);
/* Forget the "undo delete" backup and remove its temporary folder. */
void        fr_window_clear_undo         (FrWindow    *self);
void        fr_window_sort_changed      (FrWindow    *self);

/* --- file operations implemented in fr-window-ops.c --- */

void        fr_window_act_new           (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_open          (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_save_as       (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_extract       (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_add_files     (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_open_selected (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_copy          (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_cut           (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_delete        (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_rename        (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_test          (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_undo_delete   (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);
void        fr_window_act_open_folder   (GSimpleAction *action,
                                         GVariant      *parameter,
                                         gpointer       user_data);

void        fr_window_start_delete      (FrWindow   *self,
                                         GPtrArray  *files);
GPtrArray  *fr_window_build_extract_items (FrWindow    *self,
                                           GPtrArray   *top_level_files,
                                           const gchar *dest_abs_path,
                                           gboolean     keep_structure);
GdkContentProvider *fr_window_prepare_drag (FrWindow  *self,
                                            GtkWidget *row);
void        fr_window_handle_dropped_files (FrWindow *self,
                                            GList    *files);
