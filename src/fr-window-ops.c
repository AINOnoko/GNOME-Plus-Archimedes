/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-window.c, src/dlg-add.c,
 *     src/dlg-extract.c and src/dlg-update.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2003, 2004, 2005, 2007, 2008 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   add / extract / delete / rename / test / save-as / drag-and-drop
 *   operations rewritten on top of the asynchronous libarchive backend
 *   (GTask) with overwrite policies, undo of deletions and toasts.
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
#include "fr-window-private.h"

#include <string.h>

/**
 * SECTION: fr-window-ops
 * @short_description: File operations of the main window
 *
 * Long-running work always follows the same pattern:
 *   1. collect the entries and bake every decision (destination,
 *      overwrite conflicts, password) into plain data first — on
 *      the main thread, where dialogs are allowed;
 *   2. run the libarchive operation in a #GTask worker thread with
 *      a #GCancellable owned by the window;
 *   3. marshal progress back with g_main_context_invoke() and
 *      reload the archive contents when it changes.
 *
 * Overwrite conflicts are resolved *before* extraction starts
 * (the "ask" chain walks all conflicts up front). That keeps the
 * worker thread free of UI calls entirely — a deliberate break
 * from the GTK 3 code, which used a modal progress GtkDialog with
 * nested event loops.
 */

/* ------------------------------------------------------------------ */
/* Helpers                                                            */

static gchar *
archive_basename (FrWindow *self)
{
  GFile *file = fr_archive_get_file (self->archive);

  return file != NULL ? g_file_get_basename (file) : g_strdup (_("archive"));
}

static const gchar *
error_message (GError *error)
{
  return error != NULL ? error->message : "";
}

static gboolean
archive_needs_password (FrWindow *self)
{
  const gchar *password = fr_archive_get_password (self->archive);

  return fr_archive_get_encrypted (self->archive) &&
         (password == NULL || password[0] == '\0');
}

static GPtrArray *
selected_files_array (FrWindow *self)
{
  GPtrArray *array = g_ptr_array_new_with_free_func (g_object_unref);

  fr_window_get_selected_files (self, array);
  return array;
}

static GPtrArray *
all_files_array (FrWindow *self)
{
  GPtrArray *array = g_ptr_array_new_with_free_func (g_object_unref);
  GListStore *store = fr_archive_get_files (self->archive);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (store));

  for (guint i = 0; i < n; i++)
    g_ptr_array_add (array, g_list_model_get_item (G_LIST_MODEL (store), i));
  return array;
}

/* Path on disk for a top-level entry, or NULL if the entry name
 * cannot be placed safely below the destination (the backend
 * re-checks this, the UI merely skips such entries up front). */
static gchar *
target_root_for_file (FrWindow      *self,
                      FrArchiveFile *file,
                      const gchar   *dest_abs_path,
                      gboolean       keep_structure)
{
  const gchar *full_path = fr_archive_file_get_full_path (file);
  const gchar *relative = full_path;
  gchar *safe, *result;

  if (keep_structure && self->current_path != NULL &&
      self->current_path[0] != '\0')
    {
      gsize prefix_len = strlen (self->current_path);

      if (g_str_has_prefix (full_path, self->current_path) &&
          full_path[prefix_len] == '/')
        relative = full_path + prefix_len + 1;
    }

  if (!keep_structure)
    relative = fr_archive_file_get_name (file);

  safe = fr_archive_file_sanitize_path (relative);
  if (safe == NULL)
    return NULL;
  result = g_build_filename (dest_abs_path, safe, NULL);
  g_free (safe);
  return result;
}

GPtrArray *
fr_window_build_extract_items (FrWindow    *self,
                               GPtrArray   *top_level_files,
                               const gchar *dest_abs_path,
                               gboolean     keep_structure)
{
  /* Only the on-disk root of each selected entry depends on window
   * state (current folder, flatten flag); expanding directories into
   * their descendants is done by the backend in one linear pass. */
  GPtrArray *roots = g_ptr_array_new_full (top_level_files->len, g_free);
  GPtrArray *items;

  for (guint i = 0; i < top_level_files->len; i++)
    g_ptr_array_add (roots,
                     target_root_for_file (self,
                                           g_ptr_array_index (top_level_files, i),
                                           dest_abs_path, keep_structure));

  items = fr_archive_collect_extract_items (self->archive, top_level_files,
                                            roots);
  g_ptr_array_unref (roots);
  return items;
}

static gchar *
unique_path_for_target (const gchar *target_path)
{
  gchar *dir, *base, *result = NULL;
  const gchar *dot;

  if (!g_file_test (target_path, G_FILE_TEST_EXISTS))
    return g_strdup (target_path);

  dir = g_path_get_dirname (target_path);
  base = g_path_get_basename (target_path);
  dot = strrchr (base, '.');

  for (int i = 2; i < 10000 && result == NULL; i++)
    {
      gchar *candidate;

      if (dot != NULL && dot != base)
        {
          gchar *stem = g_strndup (base, dot - base);
          candidate = g_strdup_printf ("%s (%d)%s", stem, i, dot);
          g_free (stem);
        }
      else
        candidate = g_strdup_printf ("%s (%d)", base, i);

      gchar *full = g_build_path ("/", dir, candidate, NULL);
      g_free (candidate);
      if (!g_file_test (full, G_FILE_TEST_EXISTS))
        result = full;
      else
        g_free (full);
    }

  g_free (dir);
  g_free (base);
  return result != NULL ? result : g_strdup (target_path);
}

/* File chooser filters ---------------------------------------------- */

static GtkFileFilter *
make_writable_filter (void)
{
  static const gchar *patterns[] = {
    "*.zip", "*.7z", "*.tar", "*.tar.gz", "*.tar.xz", "*.tar.bz2",
    "*.tar.zst", "*.tar.lz4", "*.tgz", "*.txz", "*.tbz2", NULL,
  };
  GtkFileFilter *filter = gtk_file_filter_new ();

  gtk_file_filter_set_name (filter, _("Archive formats"));
  for (guint i = 0; patterns[i] != NULL; i++)
    gtk_file_filter_add_pattern (filter, patterns[i]);
  return filter;
}

static GtkFileFilter *
make_archive_filter (void)
{
  static const gchar *patterns[] = {
    "*.zip", "*.7z", "*.tar", "*.tar.gz", "*.tgz", "*.tar.xz", "*.txz",
    "*.tar.bz2", "*.tbz2", "*.tbz", "*.tar.zst", "*.tzst", "*.tar.lz4",
    "*.rar", "*.iso", "*.cab", "*.deb", "*.rpm", "*.arj", "*.ace", NULL,
  };
  static const gchar *mimes[] = {
    "application/zip", "application/x-tar", "application/x-compressed-tar",
    "application/x-gzip", "application/x-bzip2", "application/x-xz",
    "application/x-7z-compressed", "application/x-rar",
    "application/x-rar-compressed", "application/x-zstd",
    "application/x-lz4", "application/x-iso9660-bootable", NULL,
  };
  GtkFileFilter *filter = gtk_file_filter_new ();

  gtk_file_filter_set_name (filter, _("Archives"));
  for (guint i = 0; patterns[i] != NULL; i++)
    gtk_file_filter_add_pattern (filter, patterns[i]);
  for (guint i = 0; mimes[i] != NULL; i++)
    gtk_file_filter_add_mime_type (filter, mimes[i]);
  return filter;
}

static GtkFileFilter *
make_all_files_filter (void)
{
  GtkFileFilter *filter = gtk_file_filter_new ();

  gtk_file_filter_set_name (filter, _("All Files"));
  gtk_file_filter_add_pattern (filter, "*");
  return filter;
}

static void
set_file_dialog_filters (GtkFileDialog *dialog, GtkFileFilter *primary)
{
  GListStore *filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  GtkFileFilter *all = make_all_files_filter ();

  g_list_store_append (filters, primary);
  g_list_store_append (filters, all);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, primary);

  g_object_unref (all);
  g_object_unref (filters);
}

/* Adjust a destination file name to the chosen format's extension. */
static GFile *
adjust_filename_extension (GFile *destination, const FrFormatInfo *info)
{
  gchar *basename, *stem;
  GFile *parent, *result;
  const FrFormatInfo *guessed;
  gsize stem_len;
  gchar *new_name;

  if (info == NULL)
    return g_object_ref (destination);

  basename = g_file_get_basename (destination);
  guessed = fr_archive_format_info_by_filename (basename);
  if (guessed != NULL && g_strcmp0 (guessed->id, info->id) == 0)
    {
      g_free (basename);
      return g_object_ref (destination);
    }

  stem_len = strlen (basename);
  if (guessed != NULL)
    stem_len -= strlen (guessed->extension);

  stem = g_strndup (basename, stem_len);
  new_name = g_strconcat (stem, info->extension, NULL);
  g_free (stem);
  g_free (basename);

  parent = g_file_get_parent (destination);
  if (parent == NULL)
    {
      g_free (new_name);
      return g_object_ref (destination);
    }
  result = g_file_get_child (parent, new_name);
  g_object_unref (parent);
  g_free (new_name);
  return result;
}

static void
clear_pending_drop_files (FrWindow *self)
{
  g_list_free_full (self->pending_drop_files, g_object_unref);
  self->pending_drop_files = NULL;
}

/* ------------------------------------------------------------------ */
/* Open archive                                                       */

typedef struct
{
  FrWindow *window;
  guint     password_attempts;
} OpenArchiveCtx;

static void
open_archive_ctx_free (OpenArchiveCtx *ctx)
{
  g_object_unref (ctx->window);
  g_free (ctx);
}

static void
open_load_done (GObject      *source,
                GAsyncResult *result,
                gpointer      user_data);

static void
open_password_done (const gchar *password, gpointer user_data)
{
  OpenArchiveCtx *ctx = user_data;
  FrWindow *self = ctx->window;

  if (password == NULL || password[0] == '\0')
    {
      fr_archive_set_file (self->archive, NULL);
      fr_window_update_visible_state (self);
      fr_window_refresh_title (self);
      fr_window_refresh_pathbar (self);
      fr_window_refresh_actions (self);
      open_archive_ctx_free (ctx);
      return;
    }

  fr_archive_set_password (self->archive, password);
  fr_window_begin_operation (self, _("Loading…"));
  fr_archive_load_async (self->archive, NULL, self->cancellable,
                         open_load_done, ctx);
}

static void
open_load_done (GObject      *source,
                GAsyncResult *result,
                gpointer      user_data)
{
  OpenArchiveCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (fr_archive_load_finish (self->archive, result, &error))
    {
      fr_window_after_load_success (self);
      open_archive_ctx_free (ctx);
      return;
    }

  if (error != NULL && error->domain == FR_ARCHIVE_ERROR &&
      error->code == FR_ARCHIVE_ERROR_PASSWORD_NEEDED &&
      ctx->password_attempts < 3)
    {
      gchar *name = archive_basename (self);
      ctx->password_attempts++;
      g_clear_error (&error);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               open_password_done, ctx);
      g_free (name);
      return;
    }

  fr_archive_set_file (self->archive, NULL);
  fr_window_update_visible_state (self);
  fr_window_refresh_title (self);
  fr_window_refresh_pathbar (self);
  fr_window_refresh_actions (self);
  fr_window_show_error (self, _("Could not open the archive"),
                        error_message (error));
  g_clear_error (&error);
  open_archive_ctx_free (ctx);
}

void
fr_window_open_file (FrWindow *self, GFile *file)
{
  OpenArchiveCtx *ctx;

  g_return_if_fail (FR_IS_WINDOW (self));
  g_return_if_fail (G_IS_FILE (file));

  if (self->busy)
    return;

  ctx = g_new0 (OpenArchiveCtx, 1);
  ctx->window = g_object_ref (self);

  if (fr_archive_get_file (self->archive) == NULL ||
      !g_file_equal (file, fr_archive_get_file (self->archive)))
    fr_window_clear_undo (self);
  fr_archive_set_file (self->archive, file);
  fr_archive_set_password (self->archive, NULL);
  fr_window_reset_navigation (self);

  gtk_stack_set_visible_child_name (self->main_stack, "loading");
  fr_window_begin_operation (self, _("Loading…"));
  fr_archive_load_async (self->archive, NULL, self->cancellable,
                         open_load_done, ctx);
}

static void
open_dialog_done (GObject      *source,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
  GError *error = NULL;
  GFile *file;

  file = gtk_file_dialog_open_finish (dialog, result, &error);
  g_clear_error (&error);
  if (file == NULL)
    return;

  fr_window_open_file (self, file);
  g_object_unref (file);
}

void
fr_window_act_open (GSimpleAction *action,
                    GVariant      *parameter,
                    gpointer       user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog;
  GtkFileFilter *filter;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;

  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("Open Archive"));
  gtk_file_dialog_set_accept_label (dialog, _("_Open"));
  filter = make_archive_filter ();
  set_file_dialog_filters (dialog, filter);
  g_object_unref (filter);

  gtk_file_dialog_open (dialog, GTK_WINDOW (self), NULL,
                        open_dialog_done, self);
  g_object_unref (dialog);
}

/* ------------------------------------------------------------------ */
/* New archive                                                        */

typedef struct
{
  FrWindow *window;
  GFile    *destination;
} NewArchiveCtx;

static void
new_archive_ctx_free (NewArchiveCtx *ctx)
{
  g_object_unref (ctx->window);
  g_clear_object (&ctx->destination);
  g_free (ctx);
}

static void
start_add_files (FrWindow    *self,
                 GList       *files,
                 const gchar *dest_path);

static void
new_archive_create_done (GObject      *source,
                         GAsyncResult *result,
                         gpointer      user_data)
{
  NewArchiveCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (!fr_archive_create_finish (self->archive, result, &error))
    {
      fr_window_show_error (self, _("Could not create the archive"),
                            error_message (error));
      g_clear_error (&error);
      clear_pending_drop_files (self);
      new_archive_ctx_free (ctx);
      return;
    }

  fr_window_after_load_success (self);
  fr_window_show_toast (self, _("New archive created"), NULL, NULL, NULL);

  if (self->pending_drop_files != NULL)
    {
      GList *files = self->pending_drop_files;
      self->pending_drop_files = NULL;
      start_add_files (self, files, "");
    }

  new_archive_ctx_free (ctx);
}

static void
new_archive_options_done (FrArchiveOptions *options, gpointer user_data)
{
  NewArchiveCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  const FrFormatInfo *info;
  GFile *adjusted;

  if (options == NULL)
    {
      clear_pending_drop_files (self);
      new_archive_ctx_free (ctx);
      return;
    }

  info = fr_archive_format_info_by_id (options->format_id);
  adjusted = adjust_filename_extension (ctx->destination, info);
  g_clear_object (&ctx->destination);
  ctx->destination = adjusted;

  fr_window_begin_operation (self, _("Creating…"));
  fr_archive_create_async (self->archive, ctx->destination, options,
                           self->cancellable, new_archive_create_done, ctx);
  fr_archive_options_free (options);
}

static void
new_archive_save_done (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
  GError *error = NULL;
  GFile *destination;
  gchar *suggested;
  NewArchiveCtx *ctx;

  destination = gtk_file_dialog_save_finish (dialog, result, &error);
  if (destination == NULL)
    {
      g_clear_error (&error);
      clear_pending_drop_files (self);
      return;
    }

  ctx = g_new0 (NewArchiveCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->destination = destination;

  suggested = g_file_get_basename (destination);
  fr_compress_dialog_show (GTK_WINDOW (self), suggested, _("_Create"),
                           new_archive_options_done, ctx);
  g_free (suggested);
}

void
fr_window_act_new (GSimpleAction *action,
                   GVariant      *parameter,
                   gpointer       user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog;
  GtkFileFilter *filter;
  gchar *default_format, *initial_name;
  const FrFormatInfo *info;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;

  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("New Archive"));
  gtk_file_dialog_set_accept_label (dialog, _("_Create"));

  default_format = g_settings_get_string (self->settings, "default-format");
  info = fr_archive_format_info_by_id (default_format);
  initial_name = g_strdup_printf ("Archive%s",
                                  info != NULL ? info->extension : ".zip");
  gtk_file_dialog_set_initial_name (dialog, initial_name);
  g_free (initial_name);
  g_free (default_format);

  filter = make_writable_filter ();
  set_file_dialog_filters (dialog, filter);
  g_object_unref (filter);

  gtk_file_dialog_save (dialog, GTK_WINDOW (self), NULL,
                        new_archive_save_done, self);
  g_object_unref (dialog);
}

/* ------------------------------------------------------------------ */
/* Save archive as (format conversion via a temporary extraction)     */

typedef struct
{
  FrWindow         *window;
  GFile            *destination;
  FrArchiveOptions *options;
  gchar            *temp_dir;
  FrArchive        *new_archive;
} SaveAsCtx;

static void
save_as_ctx_free (SaveAsCtx *ctx)
{
  g_object_unref (ctx->window);
  g_clear_object (&ctx->destination);
  fr_archive_options_free (ctx->options);
  g_free (ctx->temp_dir);
  g_clear_object (&ctx->new_archive);
  g_free (ctx);
}

static void
save_as_cleanup_temp (SaveAsCtx *ctx)
{
  if (ctx->temp_dir != NULL)
    fr_window_delete_recursively (ctx->temp_dir);
}

static void
save_as_add_done (GObject      *source,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  SaveAsCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;
  GFile *destination_uri_file;
  gchar *uri;

  (void) source;
  fr_window_end_operation (self);
  save_as_cleanup_temp (ctx);

  if (!fr_archive_add_finish (ctx->new_archive, result, &error))
    {
      fr_window_show_error (self, _("Could not save the archive"),
                            error_message (error));
      g_clear_error (&error);
      save_as_ctx_free (ctx);
      return;
    }

  /* Swap in the new archive. The list models were built around the
   * old archive's store, so they have to be re-pointed as well or
   * the window would keep showing (and operating on) stale rows. */
  fr_window_clear_undo (self);
  g_clear_object (&self->archive);
  self->archive = ctx->new_archive;
  ctx->new_archive = NULL;
  gtk_filter_list_model_set_model (
    self->filter_model, G_LIST_MODEL (fr_archive_get_files (self->archive)));

  fr_window_after_load_success (self);

  destination_uri_file = g_file_get_parent (ctx->destination);
  uri = destination_uri_file != NULL ? g_file_get_uri (destination_uri_file)
                                     : g_strdup ("");
  fr_window_show_toast (self, _("Archive saved"), _("Show in Files"),
                        "win.open-folder", g_variant_new_string (uri));
  g_clear_object (&destination_uri_file);
  g_free (uri);

  save_as_ctx_free (ctx);
}

static void
save_as_create_done (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  SaveAsCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;
  GFile *temp_file;
  GFileEnumerator *enumerator;
  GFileInfo *info;
  GList *files = NULL;

  (void) source;
  if (!fr_archive_create_finish (ctx->new_archive, result, &error))
    {
      fr_window_end_operation (self);
      save_as_cleanup_temp (ctx);
      fr_window_show_error (self, _("Could not save the archive"),
                            error_message (error));
      g_clear_error (&error);
      save_as_ctx_free (ctx);
      return;
    }

  temp_file = g_file_new_for_path (ctx->temp_dir);
  enumerator = g_file_enumerate_children (
    temp_file, G_FILE_ATTRIBUTE_STANDARD_NAME,
    G_FILE_QUERY_INFO_NONE, NULL, &error);
  if (enumerator == NULL)
    {
      fr_window_end_operation (self);
      save_as_cleanup_temp (ctx);
      g_object_unref (temp_file);
      fr_window_show_error (self, _("Could not save the archive"),
                            error_message (error));
      g_clear_error (&error);
      save_as_ctx_free (ctx);
      return;
    }

  while ((info = g_file_enumerator_next_file (enumerator, NULL, NULL)) != NULL)
    {
      files = g_list_append (files,
                             g_file_get_child (temp_file,
                                               g_file_info_get_name (info)));
      g_object_unref (info);
    }
  g_object_unref (enumerator);
  g_object_unref (temp_file);

  /* The operation is still the "Saving…" one begun earlier. */
  fr_archive_add_async (ctx->new_archive, files, "", self->cancellable,
                        fr_window_progress_callback, self,
                        save_as_add_done, ctx);
  fr_archive_options_free (ctx->options);
  ctx->options = NULL;
  g_list_free_full (files, g_object_unref);
}

static void
save_as_extract_done (GObject      *source,
                      GAsyncResult *result,
                      gpointer      user_data)
{
  SaveAsCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  if (!fr_archive_extract_finish (self->archive, result, &error))
    {
      fr_window_end_operation (self);
      save_as_cleanup_temp (ctx);
      fr_window_show_error (self, _("Could not save the archive"),
                            error_message (error));
      g_clear_error (&error);
      save_as_ctx_free (ctx);
      return;
    }

  ctx->new_archive = fr_archive_new ();
  fr_archive_create_async (ctx->new_archive, ctx->destination, ctx->options,
                           self->cancellable, save_as_create_done, ctx);
}

static void
save_as_start (SaveAsCtx *ctx)
{
  FrWindow *self = ctx->window;
  GError *error = NULL;
  GPtrArray *items;
  GListStore *store;
  guint n;

  ctx->temp_dir = g_dir_make_tmp ("archimedes-save-XXXXXX", &error);
  if (ctx->temp_dir == NULL)
    {
      fr_window_show_error (self, _("Could not save the archive"),
                            error_message (error));
      g_clear_error (&error);
      save_as_ctx_free (ctx);
      return;
    }

  items = g_ptr_array_new_with_free_func (fr_extract_item_free);
  store = fr_archive_get_files (self->archive);
  n = g_list_model_get_n_items (G_LIST_MODEL (store));
  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *file = FR_ARCHIVE_FILE (
        g_list_model_get_item (G_LIST_MODEL (store), i));
      gchar *target = g_build_filename (ctx->temp_dir,
                                        fr_archive_file_get_full_path (file),
                                        NULL);
      g_ptr_array_add (items, fr_extract_item_new (file, target));
      g_free (target);
      g_object_unref (file);
    }

  fr_window_begin_operation (self, _("Saving archive…"));
  fr_archive_extract_async (self->archive, ctx->temp_dir, items,
                            self->cancellable,
                            fr_window_progress_callback, self,
                            save_as_extract_done, ctx);
  g_ptr_array_free (items, TRUE);
}

static void
save_as_password_done (const gchar *password, gpointer user_data)
{
  SaveAsCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      save_as_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  save_as_start (ctx);
}

static void
save_as_options_done (FrArchiveOptions *options, gpointer user_data)
{
  SaveAsCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  const FrFormatInfo *info;
  GFile *adjusted;

  if (options == NULL)
    {
      save_as_ctx_free (ctx);
      return;
    }

  info = fr_archive_format_info_by_id (options->format_id);
  adjusted = adjust_filename_extension (ctx->destination, info);
  g_clear_object (&ctx->destination);
  ctx->destination = adjusted;
  ctx->options = options;

  /* Writing the new archive over the one being read would destroy
   * the source halfway through the conversion. */
  if (fr_archive_get_file (self->archive) != NULL &&
      g_file_equal (ctx->destination, fr_archive_get_file (self->archive)))
    {
      fr_window_show_error (self, _("Could not save the archive"),
                            _("Choose a different name: the archive "
                              "cannot be saved over itself"));
      save_as_ctx_free (ctx);
      return;
    }

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               save_as_password_done, ctx);
      g_free (name);
      return;
    }
  save_as_start (ctx);
}

static void
save_as_dialog_done (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
  GError *error = NULL;
  GFile *destination;
  gchar *suggested;
  SaveAsCtx *ctx;

  destination = gtk_file_dialog_save_finish (dialog, result, &error);
  g_clear_error (&error);
  if (destination == NULL)
    return;

  ctx = g_new0 (SaveAsCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->destination = destination;

  suggested = g_file_get_basename (destination);
  fr_compress_dialog_show (GTK_WINDOW (self), suggested, _("_Save"),
                           save_as_options_done, ctx);
  g_free (suggested);
}

void
fr_window_act_save_as (GSimpleAction *action,
                       GVariant      *parameter,
                       gpointer       user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog;
  GtkFileFilter *filter;
  gchar *initial_name;

  (void) action;
  (void) parameter;
  if (self->busy || fr_archive_get_file (self->archive) == NULL)
    return;

  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("Save Archive As"));
  gtk_file_dialog_set_accept_label (dialog, _("_Save"));

  initial_name = archive_basename (self);
  gtk_file_dialog_set_initial_name (dialog, initial_name);
  g_free (initial_name);

  filter = make_writable_filter ();
  set_file_dialog_filters (dialog, filter);
  g_object_unref (filter);

  gtk_file_dialog_save (dialog, GTK_WINDOW (self), NULL,
                        save_as_dialog_done, self);
  g_object_unref (dialog);
}

/* ------------------------------------------------------------------ */
/* Extract                                                            */

typedef struct
{
  FrWindow               *window;
  FrExtractDialogResult  *result;
  GPtrArray              *top_files;    /* FrArchiveFile refs          */
  GPtrArray              *items;        /* FrExtractItem               */
  gchar                  *policy;       /* current overwrite policy    */
  guint                   ask_position; /* resume point for "ask"      */
  gboolean                password_retry;
} ExtractCtx;

static void
extract_ctx_free (ExtractCtx *ctx)
{
  g_object_unref (ctx->window);
  fr_extract_dialog_result_free (ctx->result);
  if (ctx->top_files != NULL)
    g_ptr_array_free (ctx->top_files, TRUE);
  if (ctx->items != NULL)
    g_ptr_array_free (ctx->items, TRUE);
  g_free (ctx->policy);
  g_free (ctx);
}

static void
extract_start (ExtractCtx *ctx);

static void
extract_overwrite_done (FrOverwriteDecision decision, gpointer user_data);

static void
extract_password_done (const gchar *password, gpointer user_data);

static void
extract_ask_next (ExtractCtx *ctx, guint position)
{
  FrWindow *self = ctx->window;

  for (guint i = position; i < ctx->items->len; i++)
    {
      FrExtractItem *item = g_ptr_array_index (ctx->items, i);
      gchar *basename;

      if (item->target_path == NULL)
        continue;
      if (!g_file_test (item->target_path, G_FILE_TEST_EXISTS) ||
          g_file_test (item->target_path, G_FILE_TEST_IS_DIR))
        continue;

      basename = g_path_get_basename (item->target_path);
      fr_overwrite_dialog_show (GTK_WINDOW (self), basename,
                                extract_overwrite_done, ctx);
      g_free (basename);
      ctx->ask_position = i;
      return;
    }

  extract_start (ctx);
}

static void
item_set_target (FrExtractItem *item, gchar *new_target)
{
  g_free (item->target_path);
  item->target_path = new_target;
}

static void
extract_overwrite_done (FrOverwriteDecision decision, gpointer user_data)
{
  ExtractCtx *ctx = user_data;
  FrExtractItem *item;

  if (ctx->ask_position >= ctx->items->len)
    {
      extract_start (ctx);
      return;
    }
  item = g_ptr_array_index (ctx->items, ctx->ask_position);

  switch (decision)
    {
    case FR_OVERWRITE_SKIP:
      item_set_target (item, NULL);
      extract_ask_next (ctx, ctx->ask_position + 1);
      break;
    case FR_OVERWRITE_SKIP_ALL:
      g_free (ctx->policy);
      ctx->policy = g_strdup ("skip");
      item_set_target (item, NULL);
      extract_start (ctx);
      break;
    case FR_OVERWRITE_RENAME:
      item_set_target (item, unique_path_for_target (item->target_path));
      extract_ask_next (ctx, ctx->ask_position + 1);
      break;
    case FR_OVERWRITE_RENAME_ALL:
      g_free (ctx->policy);
      ctx->policy = g_strdup ("rename");
      item_set_target (item, unique_path_for_target (item->target_path));
      extract_start (ctx);
      break;
    case FR_OVERWRITE_OVERWRITE:
      extract_ask_next (ctx, ctx->ask_position + 1);
      break;
    case FR_OVERWRITE_OVERWRITE_ALL:
      g_free (ctx->policy);
      ctx->policy = g_strdup ("overwrite");
      extract_start (ctx);
      break;
    }
}

static void
extract_done (GObject      *source,
              GAsyncResult *result,
              gpointer      user_data)
{
  ExtractCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  if (fr_archive_extract_finish (self->archive, result, &error))
    {
      gchar *uri;

      fr_window_end_operation (self);
      g_clear_object (&self->extract_dir);
      self->extract_dir = g_object_ref (ctx->result->destination);

      uri = g_file_get_uri (ctx->result->destination);
      fr_window_show_toast (self, _("Files extracted"), _("Show in Files"),
                            "win.open-folder", g_variant_new_string (uri));
      g_free (uri);
      extract_ctx_free (ctx);
      return;
    }

  if (error != NULL && error->domain == FR_ARCHIVE_ERROR &&
      error->code == FR_ARCHIVE_ERROR_PASSWORD_NEEDED &&
      !ctx->password_retry)
    {
      gchar *name = archive_basename (self);

      ctx->password_retry = TRUE;
      fr_window_end_operation (self);
      g_clear_error (&error);
      /* The password dialog callback re-enters extract_start()
       * with the already-resolved item list. */
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               extract_password_done, ctx);
      g_free (name);
      return;
    }

  fr_window_end_operation (self);
  fr_window_show_error (self, _("Extraction failed"), error_message (error));
  g_clear_error (&error);
  extract_ctx_free (ctx);
}

static void
extract_password_done (const gchar *password, gpointer user_data)
{
  ExtractCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      extract_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  extract_start (ctx);
}

static void
extract_start (ExtractCtx *ctx)
{
  FrWindow *self = ctx->window;
  gchar *dest_path;

  /* Drop items the user chose to skip. Compact in place: removing
   * one index at a time shifts the tail every time, which is
   * quadratic for large selections. */
  {
    gboolean skip_existing = g_strcmp0 (ctx->policy, "skip") == 0;
    guint kept = 0;

    for (guint i = 0; i < ctx->items->len; i++)
      {
        FrExtractItem *item = g_ptr_array_index (ctx->items, i);
        gboolean drop;

        drop = item->target_path == NULL ||
               (skip_existing &&
                g_file_test (item->target_path, G_FILE_TEST_EXISTS) &&
                !g_file_test (item->target_path, G_FILE_TEST_IS_DIR));
        if (drop)
          fr_extract_item_free (item);
        else
          g_ptr_array_index (ctx->items, kept++) = item;
      }
    if (kept < ctx->items->len)
      {
        /* The surviving pointers were moved down; the stale tail
         * slots must not be freed a second time. */
        GDestroyNotify free_func = fr_extract_item_free;

        g_ptr_array_set_free_func (ctx->items, NULL);
        g_ptr_array_set_size (ctx->items, (gint) kept);
        g_ptr_array_set_free_func (ctx->items, free_func);
      }
  }

  if (g_strcmp0 (ctx->policy, "rename") == 0)
    {
      for (guint i = 0; i < ctx->items->len; i++)
        {
          FrExtractItem *item = g_ptr_array_index (ctx->items, i);

          if (g_file_test (item->target_path, G_FILE_TEST_EXISTS) &&
              !g_file_test (item->target_path, G_FILE_TEST_IS_DIR))
            item_set_target (item,
                             unique_path_for_target (item->target_path));
        }
    }

  if (ctx->items->len == 0)
    {
      fr_window_show_toast (self, _("No files were extracted"),
                            NULL, NULL, NULL);
      extract_ctx_free (ctx);
      return;
    }

  dest_path = g_file_get_path (ctx->result->destination);
  fr_window_begin_operation (self, _("Extracting…"));
  fr_archive_extract_async (self->archive, dest_path, ctx->items,
                            self->cancellable,
                            fr_window_progress_callback, self,
                            extract_done, ctx);
  g_free (dest_path);
}

static void
extract_dialog_done (FrExtractDialogResult *result, gpointer user_data)
{
  ExtractCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  gchar *dest_path;

  if (result == NULL)
    {
      extract_ctx_free (ctx);
      return;
    }

  ctx->result = result;
  ctx->policy = g_strdup (result->overwrite_policy);

  if (result->password != NULL)
    fr_archive_set_password (self->archive, result->password);

  dest_path = g_file_get_path (result->destination);
  if (dest_path == NULL)
    {
      fr_window_show_error (self, _("Extraction failed"),
                            _("Extracting to remote locations is not supported"));
      extract_ctx_free (ctx);
      return;
    }

  if (result->all_files)
    {
      g_ptr_array_free (ctx->top_files, TRUE);
      ctx->top_files = all_files_array (self);
    }

  ctx->items = fr_window_build_extract_items (self, ctx->top_files,
                                              dest_path,
                                              result->keep_structure);
  g_free (dest_path);

  if (g_strcmp0 (ctx->policy, "ask") == 0)
    extract_ask_next (ctx, 0);
  else
    extract_start (ctx);
}

void
fr_window_act_extract (GSimpleAction *action,
                       GVariant      *parameter,
                       gpointer       user_data)
{
  FrWindow *self = user_data;
  ExtractCtx *ctx;
  GFile *dest;
  gchar *overwrite;
  gboolean keep;

  (void) action;
  (void) parameter;
  if (self->busy || fr_archive_get_file (self->archive) == NULL)
    return;

  ctx = g_new0 (ExtractCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->top_files = selected_files_array (self);

  dest = fr_window_get_extract_default_dir (self);
  overwrite = g_settings_get_string (self->settings, "overwrite-policy");
  keep = g_settings_get_boolean (self->settings, "keep-folder-structure");

  fr_extract_dialog_show (GTK_WINDOW (self), ctx->top_files->len > 0,
                          fr_archive_get_encrypted (self->archive),
                          dest, keep, overwrite,
                          extract_dialog_done, ctx);
  g_object_unref (dest);
  g_free (overwrite);
}

/* ------------------------------------------------------------------ */
/* Add files                                                          */

typedef struct
{
  FrWindow *window;
  GList    *files;      /* GFile list, owned */
  gchar    *dest_path;
} AddCtx;

static void
add_ctx_free (AddCtx *ctx)
{
  g_object_unref (ctx->window);
  g_list_free_full (ctx->files, g_object_unref);
  g_free (ctx->dest_path);
  g_free (ctx);
}

static void
add_done (GObject      *source,
          GAsyncResult *result,
          gpointer      user_data)
{
  AddCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (fr_archive_add_finish (self->archive, result, &error))
    {
      fr_window_show_toast (self, _("Files added"), NULL, NULL, NULL);
      add_ctx_free (ctx);
      fr_window_reload_archive (self);
      return;
    }

  fr_window_show_error (self, _("Could not add files"),
                        error_message (error));
  g_clear_error (&error);
  add_ctx_free (ctx);
}

static void
add_start (AddCtx *ctx)
{
  FrWindow *self = ctx->window;

  fr_window_begin_operation (self, _("Adding files…"));
  fr_archive_add_async (self->archive, ctx->files, ctx->dest_path,
                        self->cancellable, fr_window_progress_callback,
                        self, add_done, ctx);
}

static void
add_password_done (const gchar *password, gpointer user_data)
{
  AddCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      add_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  add_start (ctx);
}

static void
start_add_files (FrWindow    *self,
                 GList       *files,
                 const gchar *dest_path)
{
  AddCtx *ctx = g_new0 (AddCtx, 1);

  ctx->window = g_object_ref (self);
  ctx->files = files;
  ctx->dest_path = g_strdup (dest_path != NULL ? dest_path : "");

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               add_password_done, ctx);
      g_free (name);
      return;
    }
  add_start (ctx);
}

static void
add_files_dialog_done (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
  GError *error = NULL;
  GListModel *model;
  GList *files = NULL;
  guint n;

  model = gtk_file_dialog_open_multiple_finish (dialog, result, &error);
  g_clear_error (&error);
  if (model == NULL)
    return;

  n = g_list_model_get_n_items (model);
  for (guint i = 0; i < n; i++)
    files = g_list_append (files, g_list_model_get_item (model, i));

  if (files != NULL)
    start_add_files (self, files, self->current_path);
}

void
fr_window_act_add_files (GSimpleAction *action,
                         GVariant      *parameter,
                         gpointer       user_data)
{
  FrWindow *self = user_data;
  GtkFileDialog *dialog;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;
  if (!fr_archive_get_writable (self->archive))
    {
      fr_window_show_error (self, _("Could not add files"),
                            _("This archive format can only be read"));
      return;
    }

  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("Add Files"));
  gtk_file_dialog_set_accept_label (dialog, _("_Add"));
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (self), NULL,
                                 add_files_dialog_done, self);
  g_object_unref (dialog);
}

/* ------------------------------------------------------------------ */
/* Delete (with undo backup)                                          */

typedef struct
{
  FrWindow  *window;
  GPtrArray *files;
  GFile     *backup;
} DeleteCtx;

static void
delete_ctx_free (DeleteCtx *ctx)
{
  g_object_unref (ctx->window);
  if (ctx->files != NULL)
    g_ptr_array_free (ctx->files, TRUE);
  if (ctx->backup != NULL)
    {
      /* Still owned by us: the deletion did not go through, so the
       * backup (and its private temporary folder) is not needed. */
      GFile *dir = g_file_get_parent (ctx->backup);
      gchar *dir_path = dir != NULL ? g_file_get_path (dir) : NULL;

      if (dir_path != NULL)
        fr_window_delete_recursively (dir_path);
      g_free (dir_path);
      g_clear_object (&dir);
      g_clear_object (&ctx->backup);
    }
  g_free (ctx);
}

static void
delete_done (GObject      *source,
             GAsyncResult *result,
             gpointer      user_data)
{
  DeleteCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (!fr_archive_delete_finish (self->archive, result, &error))
    {
      fr_window_show_error (self, _("Could not delete files"),
                            error_message (error));
      g_clear_error (&error);
      delete_ctx_free (ctx);
      return;
    }

  fr_window_clear_undo (self);
  self->undo_backup = ctx->backup;
  ctx->backup = NULL;
  self->undo_archive = g_object_ref (fr_archive_get_file (self->archive));

  fr_window_show_toast (self, _("Files deleted"), _("Undo"),
                        "win.undo-delete", NULL);
  delete_ctx_free (ctx);
  fr_window_reload_archive (self);
}

static void
backup_copy_done (GObject      *source,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  DeleteCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  if (!g_file_copy_finish (G_FILE (source), result, &error))
    {
      fr_window_end_operation (self);
      fr_window_show_error (self, _("Could not delete files"),
                            error_message (error));
      g_clear_error (&error);
      delete_ctx_free (ctx);
      return;
    }

  fr_archive_delete_async (self->archive, ctx->files, self->cancellable,
                           fr_window_progress_callback, self,
                           delete_done, ctx);
}

void
fr_window_start_delete (FrWindow *self, GPtrArray *files)
{
  DeleteCtx *ctx;
  gchar *temp_dir, *basename, *backup_path;
  GError *error = NULL;

  if (self->busy || files == NULL || files->len == 0)
    {
      if (files != NULL)
        g_ptr_array_free (files, TRUE);
      return;
    }

  if (archive_needs_password (self))
    {
      /* Deletion is preceded by a password prompt in act_delete;
       * this is only a safety net. */
      g_ptr_array_free (files, TRUE);
      return;
    }

  ctx = g_new0 (DeleteCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->files = files;

  temp_dir = g_dir_make_tmp ("archimedes-backup-XXXXXX", &error);
  if (temp_dir == NULL)
    {
      fr_window_show_error (self, _("Could not delete files"),
                            error_message (error));
      g_clear_error (&error);
      delete_ctx_free (ctx);
      return;
    }
  basename = archive_basename (self);
  backup_path = g_build_path ("/", temp_dir, basename, NULL);
  g_free (basename);
  g_free (temp_dir);
  ctx->backup = g_file_new_for_path (backup_path);
  g_free (backup_path);

  fr_window_begin_operation (self, _("Deleting…"));
  g_file_copy_async (fr_archive_get_file (self->archive), ctx->backup,
                     G_FILE_COPY_OVERWRITE, G_PRIORITY_DEFAULT,
                     self->cancellable, NULL, NULL,
                     backup_copy_done, ctx);
}

typedef struct
{
  FrWindow  *window;
  GPtrArray *files;
} DeleteConfirmCtx;

static void
delete_confirm_done (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
  DeleteConfirmCtx *ctx = user_data;
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (source);
  const gchar *response =
    adw_alert_dialog_choose_finish (dialog, result);

  if (response != NULL && g_strcmp0 (response, "delete") == 0)
    fr_window_start_delete (ctx->window, ctx->files);
  else
    g_ptr_array_free (ctx->files, TRUE);

  g_object_unref (ctx->window);
  g_free (ctx);
}

static void
delete_password_done (const gchar *password, gpointer user_data)
{
  DeleteConfirmCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      g_ptr_array_free (ctx->files, TRUE);
      g_object_unref (ctx->window);
      g_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  fr_window_start_delete (ctx->window, ctx->files);
  g_object_unref (ctx->window);
  g_free (ctx);
}

void
fr_window_act_delete (GSimpleAction *action,
                      GVariant      *parameter,
                      gpointer       user_data)
{
  FrWindow *self = user_data;
  GPtrArray *files;
  DeleteConfirmCtx *ctx;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;
  if (!fr_archive_get_writable (self->archive))
    {
      fr_window_show_error (self, _("Could not delete files"),
                            _("This archive format can only be read"));
      return;
    }

  files = selected_files_array (self);
  if (files->len == 0)
    {
      g_ptr_array_free (files, TRUE);
      return;
    }

  ctx = g_new0 (DeleteConfirmCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->files = files;

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               delete_password_done, ctx);
      g_free (name);
      return;
    }

  if (g_settings_get_boolean (self->settings, "confirm-delete"))
    {
      AdwAlertDialog *dialog;
      gchar *body = g_strdup_printf (
        ngettext ("Are you sure you want to delete %u file from the archive?",
                  "Are you sure you want to delete these %u files from the archive?",
                  (unsigned) files->len),
        (unsigned) files->len);

      dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (_("Delete Files?"), body));
      g_free (body);
      adw_alert_dialog_add_response (dialog, "cancel", _("_Cancel"));
      adw_alert_dialog_add_response (dialog, "delete", _("_Delete"));
      adw_alert_dialog_set_response_appearance (dialog, "delete",
                                                ADW_RESPONSE_DESTRUCTIVE);
      adw_alert_dialog_set_default_response (dialog, "cancel");
      adw_alert_dialog_set_close_response (dialog, "cancel");
      adw_alert_dialog_choose (dialog, GTK_WIDGET (self), NULL,
                               delete_confirm_done, ctx);
      return;
    }

  fr_window_start_delete (self, files);
  g_object_unref (ctx->window);
  g_free (ctx);
}

typedef struct
{
  FrWindow *window;
} UndoCtx;

static void
undo_copy_done (GObject      *source,
                GAsyncResult *result,
                gpointer      user_data)
{
  UndoCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  fr_window_end_operation (self);

  if (!g_file_copy_finish (G_FILE (source), result, &error))
    {
      fr_window_show_error (self, _("Could not restore the files"),
                            error_message (error));
      g_clear_error (&error);
      g_object_unref (ctx->window);
      g_free (ctx);
      return;
    }

  fr_window_clear_undo (self);
  fr_window_show_toast (self, _("Files restored"), NULL, NULL, NULL);
  g_object_unref (ctx->window);
  g_free (ctx);
  fr_window_reload_archive (self);
}

void
fr_window_act_undo_delete (GSimpleAction *action,
                           GVariant      *parameter,
                           gpointer       user_data)
{
  FrWindow *self = user_data;
  UndoCtx *ctx;

  (void) action;
  (void) parameter;
  if (self->busy || self->undo_backup == NULL)
    return;
  /* The backup belongs to one specific archive; never restore it
   * over whatever archive happens to be open now. */
  if (fr_archive_get_file (self->archive) == NULL ||
      self->undo_archive == NULL ||
      !g_file_equal (self->undo_archive, fr_archive_get_file (self->archive)))
    {
      fr_window_clear_undo (self);
      fr_window_refresh_actions (self);
      return;
    }

  ctx = g_new0 (UndoCtx, 1);
  ctx->window = g_object_ref (self);

  fr_window_begin_operation (self, _("Restoring…"));
  g_file_copy_async (self->undo_backup, fr_archive_get_file (self->archive),
                     G_FILE_COPY_OVERWRITE, G_PRIORITY_DEFAULT,
                     self->cancellable, NULL, NULL,
                     undo_copy_done, ctx);
}

/* ------------------------------------------------------------------ */
/* Rename                                                             */

typedef struct
{
  FrWindow *window;
  FrArchiveFile *file;
  gchar    *new_full_path;
} RenameOpCtx;

static void
rename_op_ctx_free (RenameOpCtx *ctx)
{
  g_object_unref (ctx->window);
  g_object_unref (ctx->file);
  g_free (ctx->new_full_path);
  g_free (ctx);
}

static void
rename_done (GObject      *source,
             GAsyncResult *result,
             gpointer      user_data)
{
  RenameOpCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (fr_archive_rename_finish (self->archive, result, &error))
    {
      fr_window_show_toast (self, _("Renamed"), NULL, NULL, NULL);
      rename_op_ctx_free (ctx);
      fr_window_reload_archive (self);
      return;
    }

  fr_window_show_error (self, _("Could not rename the file"),
                        error_message (error));
  g_clear_error (&error);
  rename_op_ctx_free (ctx);
}

static void
rename_start (RenameOpCtx *ctx)
{
  FrWindow *self = ctx->window;

  fr_window_begin_operation (self, _("Renaming…"));
  fr_archive_rename_async (self->archive, ctx->file, ctx->new_full_path,
                           self->cancellable, rename_done, ctx);
}

static void
rename_password_done (const gchar *password, gpointer user_data)
{
  RenameOpCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      rename_op_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  rename_start (ctx);
}

typedef struct
{
  FrWindow      *window;
  FrArchiveFile *file;
  AdwDialog     *dialog;
  AdwEntryRow   *entry_row;
  GtkLabel      *error_label;
  gboolean       done;
} RenameDialogCtx;

static void
rename_dialog_ctx_free (RenameDialogCtx *ctx)
{
  g_object_unref (ctx->window);
  g_object_unref (ctx->file);
  g_free (ctx);
}

static void
rename_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  RenameDialogCtx *ctx = user_data;

  (void) dialog;
  if (!ctx->done)
    {
      ctx->done = TRUE;
      rename_dialog_ctx_free (ctx);
    }
  g_object_unref (dialog);
}

static void
rename_dialog_apply (GtkButton *button, gpointer user_data)
{
  RenameDialogCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  const gchar *text =
    gtk_editable_get_text (GTK_EDITABLE (ctx->entry_row));
  gchar *new_name, *parent, *new_full_path;
  RenameOpCtx *op_ctx;

  (void) button;
  gtk_label_set_text (ctx->error_label, "");

  new_name = g_strdup (text != NULL ? text : "");
  g_strstrip (new_name);

  if (new_name[0] == '\0')
    {
      gtk_label_set_text (ctx->error_label, _("The name cannot be empty"));
      g_free (new_name);
      return;
    }
  if (strchr (new_name, '/') != NULL)
    {
      gtk_label_set_text (ctx->error_label,
                          _("The name cannot contain slashes"));
      g_free (new_name);
      return;
    }
  if (g_strcmp0 (new_name, ".") == 0 || g_strcmp0 (new_name, "..") == 0)
    {
      gtk_label_set_text (ctx->error_label, _("This name is not allowed"));
      g_free (new_name);
      return;
    }
  if (g_strcmp0 (new_name, fr_archive_file_get_name (ctx->file)) == 0)
    {
      g_free (new_name);
      adw_dialog_close (ctx->dialog);
      return;
    }

  parent = fr_archive_file_get_parent_path (ctx->file);

  /* Sibling with the same name? */
  {
    GListStore *store = fr_archive_get_files (self->archive);
    guint n = g_list_model_get_n_items (G_LIST_MODEL (store));

    for (guint i = 0; i < n; i++)
      {
        FrArchiveFile *entry = FR_ARCHIVE_FILE (
          g_list_model_get_item (G_LIST_MODEL (store), i));
        gboolean clash = entry != ctx->file &&
                         g_strcmp0 (fr_archive_file_peek_parent_path (entry),
                                    parent) == 0 &&
                         g_strcmp0 (fr_archive_file_get_name (entry),
                                    new_name) == 0;
        g_object_unref (entry);
        if (clash)
          {
            gtk_label_set_text (
              ctx->error_label,
              _("A file with that name already exists in this folder"));
            g_free (parent);
            g_free (new_name);
            return;
          }
      }
  }

  if (parent[0] != '\0')
    new_full_path = g_strconcat (parent, "/", new_name, NULL);
  else
    new_full_path = g_strdup (new_name);
  g_free (parent);
  g_free (new_name);

  op_ctx = g_new0 (RenameOpCtx, 1);
  op_ctx->window = g_object_ref (self);
  op_ctx->file = g_object_ref (ctx->file);
  op_ctx->new_full_path = new_full_path;

  /* Close first; the closed handler frees the dialog context,
   * while `op_ctx` carries everything the operation needs. */
  adw_dialog_close (ctx->dialog);

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               rename_password_done, op_ctx);
      g_free (name);
      return;
    }
  rename_start (op_ctx);
}

static void
rename_dialog_cancel (GtkButton *button, gpointer user_data)
{
  RenameDialogCtx *ctx = user_data;

  (void) button;
  adw_dialog_close (ctx->dialog);
}

static AdwDialog *
make_simple_dialog (const gchar *title, gint width, GtkBox **out_box)
{
  AdwDialog *dialog = ADW_DIALOG (adw_dialog_new ());
  AdwToolbarView *toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  AdwHeaderBar *header = ADW_HEADER_BAR (adw_header_bar_new ());
  AdwWindowTitle *title_widget =
    ADW_WINDOW_TITLE (adw_window_title_new (title, NULL));
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 18));

  adw_dialog_set_title (dialog, title);
  adw_dialog_set_content_width (dialog, width);
  adw_header_bar_set_title_widget (header, GTK_WIDGET (title_widget));
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  gtk_widget_set_margin_start (GTK_WIDGET (box), 18);
  gtk_widget_set_margin_end (GTK_WIDGET (box), 18);
  gtk_widget_set_margin_top (GTK_WIDGET (box), 18);
  gtk_widget_set_margin_bottom (GTK_WIDGET (box), 24);
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (box));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));

  if (out_box != NULL)
    *out_box = box;
  return dialog;
}

void
fr_window_act_rename (GSimpleAction *action,
                      GVariant      *parameter,
                      gpointer       user_data)
{
  FrWindow *self = user_data;
  GPtrArray *selected;
  RenameDialogCtx *ctx;
  GtkBox *box;
  AdwPreferencesGroup *group;
  GtkButton *apply_button, *cancel_button;
  GtkWidget *buttons_row;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;
  if (!fr_archive_get_writable (self->archive))
    {
      fr_window_show_error (self, _("Could not rename the file"),
                            _("This archive format can only be read"));
      return;
    }

  selected = selected_files_array (self);
  if (selected->len != 1 ||
      fr_archive_file_get_is_directory (g_ptr_array_index (selected, 0)))
    {
      g_ptr_array_free (selected, TRUE);
      return;
    }

  ctx = g_new0 (RenameDialogCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->file = g_object_ref (g_ptr_array_index (selected, 0));
  g_ptr_array_free (selected, TRUE);

  ctx->dialog = make_simple_dialog (_("Rename"), 420, &box);

  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  gtk_box_append (box, GTK_WIDGET (group));

  ctx->entry_row = ADW_ENTRY_ROW (adw_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (ctx->entry_row),
                                 _("New Name"));
  gtk_editable_set_text (GTK_EDITABLE (ctx->entry_row),
                         fr_archive_file_get_name (ctx->file));
  adw_preferences_group_add (group, GTK_WIDGET (ctx->entry_row));

  ctx->error_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (ctx->error_label), "error");
  gtk_label_set_xalign (ctx->error_label, 0.0);
  gtk_box_append (box, GTK_WIDGET (ctx->error_label));

  buttons_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_set_halign (buttons_row, GTK_ALIGN_END);

  cancel_button = GTK_BUTTON (gtk_button_new_with_label (_("_Cancel")));
  g_signal_connect (cancel_button, "clicked",
                    G_CALLBACK (rename_dialog_cancel), ctx);
  gtk_box_append (GTK_BOX (buttons_row), GTK_WIDGET (cancel_button));

  apply_button = GTK_BUTTON (gtk_button_new_with_label (_("_Rename")));
  gtk_widget_add_css_class (GTK_WIDGET (apply_button), "suggested-action");
  g_signal_connect (apply_button, "clicked",
                    G_CALLBACK (rename_dialog_apply), ctx);
  gtk_box_append (GTK_BOX (buttons_row), GTK_WIDGET (apply_button));
  gtk_box_append (box, buttons_row);

  g_object_ref (ctx->dialog);
  g_signal_connect (ctx->dialog, "closed",
                    G_CALLBACK (rename_dialog_closed), ctx);
  adw_dialog_present (ctx->dialog, GTK_WIDGET (self));
  gtk_widget_grab_focus (GTK_WIDGET (ctx->entry_row));
  gtk_editable_select_region (GTK_EDITABLE (ctx->entry_row), 0, -1);
}

/* ------------------------------------------------------------------ */
/* Copy / Cut to clipboard                                            */


static GdkContentProvider *
make_file_list_provider (GFile **files, guint count)
{
  GdkFileList *list = gdk_file_list_new_from_array (files, count);
  GdkContentProvider *provider =
    gdk_content_provider_new_typed (GDK_TYPE_FILE_LIST, list);

  g_boxed_free (GDK_TYPE_FILE_LIST, list);
  return provider;
}

typedef struct
{
  FrWindow  *window;
  GPtrArray *files;       /* top-level selection                      */
  GList     *top_targets; /* GFiles extracted to the temporary folder */
  gboolean   cut;
  gboolean   password_retry;
} CopyCtx;

static void
copy_ctx_free (CopyCtx *ctx)
{
  g_object_unref (ctx->window);
  if (ctx->files != NULL)
    g_ptr_array_free (ctx->files, TRUE);
  g_list_free_full (ctx->top_targets, g_object_unref);
  g_free (ctx);
}

static void
copy_password_done (const gchar *password, gpointer user_data);

static void
copy_extract_done (GObject      *source,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  CopyCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  if (!fr_archive_extract_finish (self->archive, result, &error))
    {
      if (error != NULL && error->domain == FR_ARCHIVE_ERROR &&
          error->code == FR_ARCHIVE_ERROR_PASSWORD_NEEDED &&
          !ctx->password_retry)
        {
          /* Retry is handled by re-running copy_start() from the
           * password callback below; see copy_password_done. */
          ctx->password_retry = TRUE;
          fr_window_end_operation (self);
          g_clear_error (&error);
          {
            gchar *name = archive_basename (self);
            fr_password_dialog_show (GTK_WINDOW (self), name,
                                     copy_password_done, ctx);
            g_free (name);
          }
          return;
        }
      fr_window_end_operation (self);
      fr_window_show_error (self, _("Could not copy files"),
                            error_message (error));
      g_clear_error (&error);
      copy_ctx_free (ctx);
      return;
    }

  /* Put the extracted temporary files on the clipboard. The
   * temporary folder is deliberately left behind: the receiving
   * application may still need the files. */
  {
    GdkClipboard *clipboard = gtk_widget_get_clipboard (GTK_WIDGET (self));
    GFile **files_array;
    GdkContentProvider *provider;
    guint count = 0;

    for (GList *l = ctx->top_targets; l != NULL; l = l->next)
      count++;
    files_array = g_new0 (GFile *, count + 1);
    guint i = 0;
    for (GList *l = ctx->top_targets; l != NULL; l = l->next)
      files_array[i++] = l->data;

    provider = make_file_list_provider (files_array, count);
    gdk_clipboard_set_content (clipboard, provider);
    g_object_unref (provider);
    g_free (files_array);
  }

  fr_window_end_operation (self);
  fr_window_show_toast (self, _("Files copied"), NULL, NULL, NULL);

  if (ctx->cut)
    {
      GPtrArray *files = ctx->files;
      ctx->files = NULL;
      copy_ctx_free (ctx);
      fr_window_start_delete (self, files);
      return;
    }
  copy_ctx_free (ctx);
}

static void
copy_start (CopyCtx *ctx);

static void
copy_password_done (const gchar *password, gpointer user_data)
{
  CopyCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      copy_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  copy_start (ctx);
}

static void
copy_start (CopyCtx *ctx)
{
  FrWindow *self = ctx->window;
  GError *error = NULL;
  gchar *temp_dir;
  GPtrArray *items;

  temp_dir = g_dir_make_tmp ("archimedes-copy-XXXXXX", &error);
  if (temp_dir == NULL)
    {
      fr_window_show_error (self, _("Could not copy files"),
                            error_message (error));
      g_clear_error (&error);
      copy_ctx_free (ctx);
      return;
    }

  g_list_free_full (ctx->top_targets, g_object_unref);
  ctx->top_targets = NULL;
  for (guint i = 0; i < ctx->files->len; i++)
    {
      FrArchiveFile *file = g_ptr_array_index (ctx->files, i);
      gchar *target = target_root_for_file (self, file, temp_dir, TRUE);

      if (target == NULL)
        continue;
      ctx->top_targets = g_list_append (ctx->top_targets,
                                        g_file_new_for_path (target));
      g_free (target);
    }

  items = fr_window_build_extract_items (self, ctx->files, temp_dir, TRUE);

  fr_window_begin_operation (self, _("Copying…"));
  fr_archive_extract_async (self->archive, temp_dir, items,
                            self->cancellable,
                            fr_window_progress_callback, self,
                            copy_extract_done, ctx);
  g_free (temp_dir);
  g_ptr_array_free (items, TRUE);
}

static void
copy_common (FrWindow *self, gboolean cut)
{
  CopyCtx *ctx;

  if (self->busy)
    return;

  ctx = g_new0 (CopyCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->files = selected_files_array (self);
  ctx->cut = cut;

  if (ctx->files->len == 0)
    {
      copy_ctx_free (ctx);
      return;
    }

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               copy_password_done, ctx);
      g_free (name);
      return;
    }
  copy_start (ctx);
}

void
fr_window_act_copy (GSimpleAction *action,
                    GVariant      *parameter,
                    gpointer       user_data)
{
  (void) action;
  (void) parameter;
  copy_common (FR_WINDOW (user_data), FALSE);
}

void
fr_window_act_cut (GSimpleAction *action,
                   GVariant      *parameter,
                   gpointer       user_data)
{
  FrWindow *self = user_data;

  (void) action;
  (void) parameter;
  if (!fr_archive_get_writable (self->archive))
    {
      fr_window_show_error (self, _("Could not cut files"),
                            _("This archive format can only be read"));
      return;
    }
  copy_common (self, TRUE);
}

/* ------------------------------------------------------------------ */
/* Open selected entry with the default application                   */

typedef struct
{
  FrWindow      *window;
  FrArchiveFile *file;
  gboolean       password_retry;
} OpenSelectedCtx;

static void
open_selected_ctx_free (OpenSelectedCtx *ctx)
{
  g_object_unref (ctx->window);
  g_object_unref (ctx->file);
  g_free (ctx);
}

static void
file_launcher_done (GObject      *source,
                    GAsyncResult *result,
                    gpointer      user_data)
{
  GtkFileLauncher *launcher = GTK_FILE_LAUNCHER (source);
  GError *error = NULL;

  if (!gtk_file_launcher_launch_finish (launcher, result, &error))
    {
      OpenSelectedCtx *ctx = user_data;

      if (ctx != NULL)
        fr_window_show_error (ctx->window, _("Could not open the file"),
                              error_message (error));
    }
  g_clear_error (&error);
  g_object_unref (launcher);
  if (user_data != NULL)
    open_selected_ctx_free (user_data);
}

static void
open_selected_start (OpenSelectedCtx *ctx);

static void
open_selected_password_done (const gchar *password, gpointer user_data)
{
  OpenSelectedCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      open_selected_ctx_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  ctx->password_retry = TRUE;
  open_selected_start (ctx);
}

static void
open_selected_start (OpenSelectedCtx *ctx)
{
  FrWindow *self = ctx->window;
  gchar *path = NULL;
  GError *error = NULL;
  GFile *file;
  GtkFileLauncher *launcher;

  if (!fr_archive_extract_to_temp_sync (self->archive, ctx->file,
                                        &path, &error))
    {
      if (error != NULL && error->domain == FR_ARCHIVE_ERROR &&
          error->code == FR_ARCHIVE_ERROR_PASSWORD_NEEDED &&
          !ctx->password_retry)
        {
          gchar *name = archive_basename (self);
          g_clear_error (&error);
          fr_password_dialog_show (GTK_WINDOW (self), name,
                                   open_selected_password_done, ctx);
          g_free (name);
          return;
        }
      fr_window_show_error (self, _("Could not open the file"),
                            error_message (error));
      g_clear_error (&error);
      open_selected_ctx_free (ctx);
      return;
    }

  /* `path` is the extracted file inside a private temporary
   * folder. It is left there for the external application; the
   * operating system cleans it up eventually. */
  file = g_file_new_for_path (path);
  g_free (path);

  launcher = gtk_file_launcher_new (file);
  g_object_set_data_full (G_OBJECT (launcher), "file", file,
                          (GDestroyNotify) g_object_unref);
  gtk_file_launcher_launch (launcher, GTK_WINDOW (self), NULL,
                            file_launcher_done, ctx);
  /* launcher is unreffed in file_launcher_done() */
}

void
fr_window_act_open_selected (GSimpleAction *action,
                             GVariant      *parameter,
                             gpointer       user_data)
{
  FrWindow *self = user_data;
  GPtrArray *selected;
  OpenSelectedCtx *ctx;

  (void) action;
  (void) parameter;
  if (self->busy)
    return;

  selected = selected_files_array (self);
  if (selected->len != 1)
    {
      g_ptr_array_free (selected, TRUE);
      return;
    }

  if (fr_archive_file_get_is_directory (g_ptr_array_index (selected, 0)))
    {
      fr_window_navigate_to (self,
        fr_archive_file_get_full_path (g_ptr_array_index (selected, 0)));
      g_ptr_array_free (selected, TRUE);
      return;
    }

  ctx = g_new0 (OpenSelectedCtx, 1);
  ctx->window = g_object_ref (self);
  ctx->file = g_object_ref (g_ptr_array_index (selected, 0));
  g_ptr_array_free (selected, TRUE);

  open_selected_start (ctx);
}

/* ------------------------------------------------------------------ */
/* Test integrity                                                     */

typedef struct
{
  FrWindow *window;
} TestCtx;

static void
test_done (GObject      *source,
           GAsyncResult *result,
           gpointer      user_data)
{
  TestCtx *ctx = user_data;
  FrWindow *self = ctx->window;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (fr_archive_test_finish (self->archive, result, &error))
    fr_window_show_toast (self, _("The archive is intact"), NULL, NULL, NULL);
  else
    {
      fr_window_show_error (self, _("Archive test failed"),
                            error_message (error));
      g_clear_error (&error);
    }
  g_object_unref (ctx->window);
  g_free (ctx);
}

static void
test_start (TestCtx *ctx)
{
  FrWindow *self = ctx->window;

  fr_window_begin_operation (self, _("Testing archive…"));
  fr_archive_test_async (self->archive, self->cancellable,
                         fr_window_progress_callback, self,
                         test_done, ctx);
}

static void
test_password_done (const gchar *password, gpointer user_data)
{
  TestCtx *ctx = user_data;

  if (password == NULL || password[0] == '\0')
    {
      g_object_unref (ctx->window);
      g_free (ctx);
      return;
    }
  fr_archive_set_password (ctx->window->archive, password);
  test_start (ctx);
}

void
fr_window_act_test (GSimpleAction *action,
                    GVariant      *parameter,
                    gpointer       user_data)
{
  FrWindow *self = user_data;
  TestCtx *ctx;

  (void) action;
  (void) parameter;
  if (self->busy || fr_archive_get_file (self->archive) == NULL)
    return;

  ctx = g_new0 (TestCtx, 1);
  ctx->window = g_object_ref (self);

  if (archive_needs_password (self))
    {
      gchar *name = archive_basename (self);
      fr_password_dialog_show (GTK_WINDOW (self), name,
                               test_password_done, ctx);
      g_free (name);
      return;
    }
  test_start (ctx);
}

/* ------------------------------------------------------------------ */
/* Open folder (toast action)                                         */

static void
open_folder_done (GObject      *source,
                  GAsyncResult *result,
                  gpointer      user_data)
{
  GtkFileLauncher *launcher = GTK_FILE_LAUNCHER (source);
  GError *error = NULL;

  (void) user_data;
  (void) gtk_file_launcher_launch_finish (launcher, result, &error);
  g_clear_error (&error);
  g_object_unref (launcher);
}

void
fr_window_act_open_folder (GSimpleAction *action,
                           GVariant      *parameter,
                           gpointer       user_data)
{
  FrWindow *self = user_data;
  const gchar *uri;
  GFile *file;
  GtkFileLauncher *launcher;

  (void) action;
  uri = parameter != NULL ? g_variant_get_string (parameter, NULL) : NULL;
  if (uri == NULL || uri[0] == '\0')
    return;

  file = g_file_new_for_uri (uri);
  launcher = gtk_file_launcher_new (file);
  g_object_set_data_full (G_OBJECT (launcher), "file", file,
                          (GDestroyNotify) g_object_unref);
  gtk_file_launcher_launch (launcher, GTK_WINDOW (self), NULL,
                            open_folder_done, NULL);
}

/* ------------------------------------------------------------------ */
/* Drag source (extract on the fly) and drop target                   */

GdkContentProvider *
fr_window_prepare_drag (FrWindow *self, GtkWidget *row)
{
  FrArchiveFile *dragged;
  GPtrArray *top_files;
  gchar *temp_dir;
  GPtrArray *items;
  GError *error = NULL;
  gboolean ok;
  GFile **files_array;
  GdkContentProvider *provider;
  guint count;

  if (fr_archive_get_file (self->archive) == NULL)
    return NULL;

  dragged = g_object_get_data (G_OBJECT (row), "file");
  if (dragged == NULL)
    return NULL;

  if (archive_needs_password (self))
    {
      fr_window_show_toast (self, _("Password required"), NULL, NULL, NULL);
      return NULL;
    }

  top_files = selected_files_array (self);
  if (!fr_window_file_is_selected (self, dragged))
    {
      g_ptr_array_free (top_files, TRUE);
      top_files = g_ptr_array_new_with_free_func (g_object_unref);
      g_ptr_array_add (top_files, g_object_ref (dragged));
    }

  temp_dir = g_dir_make_tmp ("archimedes-drag-XXXXXX", &error);
  if (temp_dir == NULL)
    {
      g_clear_error (&error);
      g_ptr_array_free (top_files, TRUE);
      return NULL;
    }

  items = fr_window_build_extract_items (self, top_files, temp_dir, TRUE);
  ok = fr_archive_extract_items_sync (self->archive, temp_dir, items,
                                      NULL, &error);
  g_ptr_array_free (items, TRUE);

  if (!ok)
    {
      fr_window_show_toast (self, error_message (error), NULL, NULL, NULL);
      g_clear_error (&error);
      fr_window_delete_recursively (temp_dir);
      g_free (temp_dir);
      g_ptr_array_free (top_files, TRUE);
      return NULL;
    }

  files_array = g_new0 (GFile *, top_files->len + 1);
  count = 0;
  for (guint i = 0; i < top_files->len; i++)
    {
      FrArchiveFile *file = g_ptr_array_index (top_files, i);
      gchar *target = target_root_for_file (self, file, temp_dir, TRUE);

      if (target == NULL)
        continue;
      files_array[count++] = g_file_new_for_path (target);
      g_free (target);
    }

  if (count == 0)
    {
      g_free (files_array);
      fr_window_delete_recursively (temp_dir);
      g_free (temp_dir);
      g_ptr_array_free (top_files, TRUE);
      return NULL;
    }

  provider = make_file_list_provider (files_array, count);
  for (guint i = 0; i < count; i++)
    g_object_unref (files_array[i]);
  g_free (files_array);

  /* The temporary extraction stays alive for the receiver. */
  g_free (temp_dir);
  g_ptr_array_free (top_files, TRUE);
  return provider;
}

void
fr_window_handle_dropped_files (FrWindow *self, GList *files)
{
  if (self->busy)
    return;

  if (fr_archive_get_file (self->archive) != NULL)
    {
      GList *copy = NULL;

      for (GList *l = files; l != NULL; l = l->next)
        copy = g_list_append (copy, g_object_ref (l->data));
      start_add_files (self, copy, self->current_path);
      return;
    }

  /* No archive open: a single dropped archive is opened, anything
   * else becomes the content of a brand-new archive. */
  if (g_list_length (files) == 1)
    {
      gchar *basename = g_file_get_basename (files->data);

      if (fr_archive_format_info_by_filename (basename) != NULL)
        {
          g_free (basename);
          fr_window_open_file (self, files->data);
          return;
        }
      g_free (basename);
    }

  clear_pending_drop_files (self);
  for (GList *l = files; l != NULL; l = l->next)
    self->pending_drop_files = g_list_append (self->pending_drop_files,
                                              g_object_ref (l->data));
  gtk_widget_activate_action (GTK_WIDGET (self), "win.new", NULL);
}
