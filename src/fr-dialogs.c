/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/dlg-add.c, src/dlg-extract.c,
 *     src/dlg-password.c, src/dlg-ask-password.c and src/dlg-prop.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2003, 2004, 2005 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   dialogs rebuilt with AdwDialog, AdwAlertDialog, AdwPreferencesDialog
 *   and GtkFileDialog (GTK 4 / libadwaita).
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
#include "fr-dialogs.h"

#include <math.h>
#include <string.h>

#include <glib/gi18n.h>

/**
 * SECTION: fr-dialogs
 * @short_description: Secondary dialogs, libadwaita style
 *
 * GTK 3 → GTK 4 mapping applied here:
 *  - GtkDialog + GtkBox content   → AdwDialog with an AdwToolbarView
 *  - GtkFileChooserDialog         → GtkFileDialog (async)
 *  - GtkMessageDialog             → AdwAlertDialog
 *  - GtkPreferencesWindow (custom rows glued together with
 *    GtkSizeGroups and alignment hacks) → AdwPreferencesDialog
 *    with AdwSwitchRow / AdwComboRow / AdwSpinRow
 *  - GtkShortcutsWindow (deprecated in GTK 4) → a plain AdwDialog
 *    with a boxed-list of GtkShortcutLabels
 */

/* ------------------------------------------------------------------ */
/* Helpers                                                            */

static AdwDialog *
make_dialog (const gchar  *title,
             gint          content_width,
             GtkBox      **out_box)
{
  AdwDialog *dialog = ADW_DIALOG (adw_dialog_new ());
  AdwToolbarView *toolbar;
  AdwHeaderBar *header;
  AdwWindowTitle *title_widget;
  GtkBox *box;

  adw_dialog_set_title (dialog, title);
  adw_dialog_set_content_width (dialog, content_width);

  toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());

  header = ADW_HEADER_BAR (adw_header_bar_new ());
  title_widget = ADW_WINDOW_TITLE (adw_window_title_new (title, NULL));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (title_widget));
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 18));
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

static GtkButton *
add_cancel_apply_buttons (GtkBox      *box,
                          const gchar *cancel_label,
                          const gchar *apply_label)
{
  GtkBox *buttons;
  GtkButton *cancel_button, *apply_button;

  buttons = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_set_halign (GTK_WIDGET (buttons), GTK_ALIGN_END);

  cancel_button = GTK_BUTTON (gtk_button_new_with_label (cancel_label));
  gtk_box_append (buttons, GTK_WIDGET (cancel_button));

  apply_button = GTK_BUTTON (gtk_button_new_with_label (apply_label));
  gtk_widget_add_css_class (GTK_WIDGET (apply_button), "suggested-action");
  gtk_box_append (buttons, GTK_WIDGET (apply_button));

  gtk_box_append (box, GTK_WIDGET (buttons));
  return apply_button;
}

/* ------------------------------------------------------------------ */
/* Extract dialog                                                     */

void
fr_extract_dialog_result_free (FrExtractDialogResult *result)
{
  if (result == NULL)
    return;
  g_clear_object (&result->destination);
  g_free (result->overwrite_policy);
  g_free (result->password);
  g_free (result);
}

typedef struct
{
  GtkWindow              *parent;
  FrExtractDialogCallback callback;
  gpointer                user_data;
  gboolean                done;

  AdwDialog              *dialog;
  GFile                  *destination;
  AdwActionRow           *destination_row;
  GtkCheckButton         *all_button;
  GtkCheckButton         *selected_button;
  AdwSwitchRow           *keep_row;
  AdwComboRow            *overwrite_row;
  AdwEntryRow            *password_row;   /* NULL if not encrypted  */
  FrExtractDialogResult  *result;
} ExtractDialogData;

static void
extract_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  ExtractDialogData *data = user_data;

  (void) dialog;
  if (!data->done)
    {
      data->done = TRUE;
      data->callback (data->result, data->user_data);
    }
  g_clear_object (&data->destination);
  g_free (data);
  g_object_unref (dialog);
}

static void
extract_select_folder_done (GObject      *source,
                            GAsyncResult *result,
                            gpointer      user_data)
{
  ExtractDialogData *data = user_data;
  GtkFileDialog *dialog = GTK_FILE_DIALOG (source);
  GError *error = NULL;
  GFile *folder;

  folder = gtk_file_dialog_select_folder_finish (dialog, result, &error);
  if (folder == NULL)
    {
      g_clear_error (&error);
      return;
    }

  g_clear_object (&data->destination);
  data->destination = folder;

  gchar *path = g_file_get_path (folder);
  adw_action_row_set_subtitle (data->destination_row,
                               path != NULL ? path : "(remote folder)");
  g_free (path);
}

static void
extract_select_folder_clicked (GtkButton *button, gpointer user_data)
{
  ExtractDialogData *data = user_data;
  GtkFileDialog *dialog;

  (void) button;
  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("Select Destination Folder"));
  gtk_file_dialog_set_accept_label (dialog, _("_Select"));
  gtk_file_dialog_select_folder (dialog, data->parent, NULL,
                                 extract_select_folder_done, data);
  g_object_unref (dialog);
}

static void
extract_dialog_apply (GtkButton *button, gpointer user_data)
{
  ExtractDialogData *data = user_data;
  static const gchar *policies[] = { "ask", "overwrite", "rename", "skip" };
  guint index;

  (void) button;

  if (data->destination == NULL)
    {
      adw_action_row_set_subtitle (data->destination_row,
                                   _("Choose a destination folder"));
      return;
    }

  data->result = g_new0 (FrExtractDialogResult, 1);
  data->result->destination = g_object_ref (data->destination);
  data->result->all_files =
    gtk_check_button_get_active (data->all_button);
  data->result->keep_structure =
    adw_switch_row_get_active (data->keep_row);

  index = adw_combo_row_get_selected (data->overwrite_row);
  if (index >= G_N_ELEMENTS (policies))
    index = 0;
  data->result->overwrite_policy = g_strdup (policies[index]);

  if (data->password_row != NULL)
    {
      const gchar *text = gtk_editable_get_text (GTK_EDITABLE (data->password_row));
      if (text != NULL && text[0] != '\0')
        data->result->password = g_strdup (text);
    }

  adw_dialog_close (data->dialog);
}

static void
extract_dialog_cancel (GtkButton *button, gpointer user_data)
{
  ExtractDialogData *data = user_data;

  (void) button;
  adw_dialog_close (data->dialog);
}

void
fr_extract_dialog_show (GtkWindow              *parent,
                        gboolean                has_selection,
                        gboolean                encrypted,
                        GFile                  *current_destination,
                        gboolean                keep_structure_default,
                        const gchar            *overwrite_default,
                        FrExtractDialogCallback callback,
                        gpointer                user_data)
{
  ExtractDialogData *data;
  GtkBox *box;
  AdwPreferencesGroup *group;
  GtkButton *apply_button;
  GtkStringList *overwrite_model;
  const gchar *overwrite_labels[] = {
    _("Ask for each file"), _("Overwrite"), _("Rename"), _("Skip"), NULL,
  };
  static const gchar *overwrite_ids[] = {
    "ask", "overwrite", "rename", "skip",
  };
  guint selected = 0;

  data = g_new0 (ExtractDialogData, 1);
  data->parent = parent;
  data->callback = callback;
  data->user_data = user_data;
  data->destination = current_destination != NULL
                        ? g_object_ref (current_destination)
                        : NULL;

  data->dialog = make_dialog (_("Extract Archive"), 480, &box);

  /* Destination -------------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Destination Folder"));
  gtk_box_append (box, GTK_WIDGET (group));

  data->destination_row = ADW_ACTION_ROW (adw_action_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->destination_row), _("Extract to"));
  {
    gchar *path = data->destination != NULL
                    ? g_file_get_path (data->destination)
                    : NULL;
    adw_action_row_set_subtitle (data->destination_row,
                                 path != NULL ? path
                                              : _("Choose a destination folder"));
    g_free (path);
  }
  GtkButton *select_button =
    GTK_BUTTON (gtk_button_new_with_label (_("_Select…")));
  g_signal_connect (select_button, "clicked",
                    G_CALLBACK (extract_select_folder_clicked), data);
  adw_action_row_add_suffix (data->destination_row, GTK_WIDGET (select_button));
  adw_preferences_group_add (group, GTK_WIDGET (data->destination_row));

  /* Files to extract --------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Files"));
  gtk_box_append (box, GTK_WIDGET (group));

  {
    GtkBox *radio_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
    gtk_widget_set_margin_start (GTK_WIDGET (radio_box), 12);
    gtk_widget_set_margin_end (GTK_WIDGET (radio_box), 12);
    gtk_widget_set_margin_top (GTK_WIDGET (radio_box), 12);
    gtk_widget_set_margin_bottom (GTK_WIDGET (radio_box), 12);

    data->all_button =
      GTK_CHECK_BUTTON (gtk_check_button_new_with_label (_("All Files")));
    data->selected_button =
      GTK_CHECK_BUTTON (gtk_check_button_new_with_label (_("Selected Files Only")));
    gtk_check_button_set_group (data->selected_button, data->all_button);
    gtk_check_button_set_active (data->all_button, !has_selection);
    gtk_check_button_set_active (data->selected_button, has_selection);
    gtk_widget_set_sensitive (GTK_WIDGET (data->selected_button),
                              has_selection);

    gtk_box_append (radio_box, GTK_WIDGET (data->all_button));
    gtk_box_append (radio_box, GTK_WIDGET (data->selected_button));
    adw_preferences_group_add (group, GTK_WIDGET (radio_box));
  }

  /* Options ------------------------------------------------------ */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Options"));
  gtk_box_append (box, GTK_WIDGET (group));

  data->keep_row = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->keep_row),
                                 _("Keep Folder Structure"));
  adw_switch_row_set_active (data->keep_row, keep_structure_default);
  adw_preferences_group_add (group, GTK_WIDGET (data->keep_row));

  overwrite_model = gtk_string_list_new (overwrite_labels);
  if (overwrite_default != NULL)
    {
      for (guint i = 0; i < G_N_ELEMENTS (overwrite_ids); i++)
        if (g_strcmp0 (overwrite_ids[i], overwrite_default) == 0)
          selected = i;
    }
  data->overwrite_row = ADW_COMBO_ROW (adw_combo_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->overwrite_row),
                                 _("When a File Already Exists"));
  adw_combo_row_set_model (data->overwrite_row, G_LIST_MODEL (overwrite_model));
  adw_combo_row_set_selected (data->overwrite_row, selected);
  adw_preferences_group_add (group, GTK_WIDGET (data->overwrite_row));
  g_object_unref (overwrite_model);

  if (encrypted)
    {
      AdwPreferencesGroup *password_group =
        ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
      adw_preferences_group_set_title (password_group, _("Encryption"));
      gtk_box_append (box, GTK_WIDGET (password_group));

      data->password_row = ADW_ENTRY_ROW (adw_password_entry_row_new ());
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->password_row),
                                     _("Password"));
      adw_preferences_group_add (password_group,
                                 GTK_WIDGET (data->password_row));
    }

  /* Buttons ------------------------------------------------------ */
  apply_button = add_cancel_apply_buttons (box, _("_Cancel"), _("_Extract"));
  g_signal_connect (apply_button, "clicked",
                    G_CALLBACK (extract_dialog_apply), data);
  /* Cancel is the first button of the row just appended: find it
   * through the box's last child. */
  GtkWidget *buttons_row = gtk_widget_get_last_child (GTK_WIDGET (box));
  GtkWidget *cancel_widget = gtk_widget_get_first_child (buttons_row);
  g_signal_connect (cancel_widget, "clicked",
                    G_CALLBACK (extract_dialog_cancel), data);

  g_object_ref (data->dialog);
  g_signal_connect (data->dialog, "closed",
                    G_CALLBACK (extract_dialog_closed), data);
  adw_dialog_present (data->dialog, GTK_WIDGET (parent));
}

/* ------------------------------------------------------------------ */
/* Compress (archive options) dialog                                  */

typedef struct
{
  GtkWindow               *parent;
  FrCompressDialogCallback callback;
  gpointer                 user_data;
  gboolean                 done;

  AdwDialog               *dialog;
  GtkStringList           *format_model;
  const gchar            **format_ids;    /* borrowed static ids     */
  guint                    n_formats;
  AdwComboRow             *format_row;
  AdwSpinRow              *level_row;
  AdwSwitchRow            *password_switch;
  AdwPreferencesGroup     *password_group;
  AdwEntryRow             *password_row;
  AdwEntryRow             *password_confirm_row;
  GtkLabel                *error_label;
  FrArchiveOptions        *result;
} CompressDialogData;

static void
compress_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  CompressDialogData *data = user_data;

  (void) dialog;
  if (!data->done)
    {
      data->done = TRUE;
      data->callback (data->result, data->user_data);
    }
  g_free (data);
  g_object_unref (dialog);
}

static void
compress_format_changed (AdwComboRow *row,
                         GParamSpec  *pspec,
                         gpointer     user_data)
{
  CompressDialogData *data = user_data;
  guint index = adw_combo_row_get_selected (row);
  const FrFormatInfo *info;

  (void) pspec;
  if (index >= data->n_formats)
    return;
  info = fr_archive_format_info_by_id (data->format_ids[index]);
  gboolean can_encrypt = info != NULL && info->can_encrypt;

  gtk_widget_set_sensitive (GTK_WIDGET (data->password_group), can_encrypt);
  /* 7z and tar: libarchive cannot encrypt them, say so instead of
   * leaving a greyed-out switch unexplained. */
  adw_preferences_group_set_description (data->password_group,
                                         can_encrypt ? NULL
                                         : _("Not available for this format"));
  if (!can_encrypt &&
      adw_switch_row_get_active (data->password_switch))
    adw_switch_row_set_active (data->password_switch, FALSE);
}

static void
compress_dialog_apply (GtkButton *button, gpointer user_data)
{
  CompressDialogData *data = user_data;
  guint index;
  const gchar *password = NULL;
  gchar *password_copy = NULL;
  gint level;

  (void) button;
  gtk_label_set_text (data->error_label, "");

  if (adw_switch_row_get_active (data->password_switch))
    {
      const gchar *pw1 = gtk_editable_get_text (GTK_EDITABLE (data->password_row));
      const gchar *pw2 = gtk_editable_get_text (GTK_EDITABLE (data->password_confirm_row));

      if (pw1 == NULL || pw1[0] == '\0')
        {
          gtk_label_set_text (data->error_label,
                              _("Please enter a password"));
          return;
        }
      if (g_strcmp0 (pw1, pw2) != 0)
        {
          gtk_label_set_text (data->error_label,
                              _("The passwords do not match"));
          return;
        }
      password = pw1;
      password_copy = g_strdup (password);
    }

  index = adw_combo_row_get_selected (data->format_row);
  if (index >= data->n_formats)
    index = 0;
  level = (gint) lround (adw_spin_row_get_value (data->level_row));

  data->result = fr_archive_options_new (data->format_ids[index],
                                         level, password_copy);
  g_free (password_copy);
  adw_dialog_close (data->dialog);
}

static void
compress_dialog_cancel (GtkButton *button, gpointer user_data)
{
  CompressDialogData *data = user_data;

  (void) button;
  adw_dialog_close (data->dialog);
}

void
fr_compress_dialog_show (GtkWindow               *parent,
                         const gchar             *suggested_name,
                         const gchar             *action_label,
                         FrCompressDialogCallback callback,
                         gpointer                 user_data)
{
  CompressDialogData *data;
  GtkBox *box;
  AdwPreferencesGroup *group;
  GtkButton *apply_button;
  guint selected = 0;
  const FrFormatInfo *guess = NULL;
  static const gchar *format_ids[] = {
    "zip", "7zip", "tar", "tar.gz", "tar.xz", "tar.bz2", "tar.zst", "tar.lz4",
  };

  data = g_new0 (CompressDialogData, 1);
  data->parent = parent;
  data->callback = callback;
  data->user_data = user_data;
  data->format_ids = format_ids;
  data->n_formats = G_N_ELEMENTS (format_ids);

  data->dialog = make_dialog (_("Archive Options"), 480, &box);

  /* Format & level ------------------------------------------------ */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Archive"));
  gtk_box_append (box, GTK_WIDGET (group));

  {
    const gchar *labels[9];
    guint n = 0;

    for (guint i = 0; i < data->n_formats; i++)
      {
        const FrFormatInfo *info =
          fr_archive_format_info_by_id (format_ids[i]);

        if (info != NULL && info->writable)
          labels[n++] = info->label;
      }
    labels[n] = NULL;
    data->format_model = gtk_string_list_new (labels);
  }

  if (suggested_name != NULL)
    guess = fr_archive_format_info_by_filename (suggested_name);
  if (guess != NULL)
    {
      for (guint i = 0; i < data->n_formats; i++)
        if (g_strcmp0 (format_ids[i], guess->id) == 0)
          selected = i;
    }

  data->format_row = ADW_COMBO_ROW (adw_combo_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->format_row),
                                 _("Format"));
  adw_combo_row_set_model (data->format_row,
                           G_LIST_MODEL (data->format_model));
  adw_combo_row_set_selected (data->format_row, selected);
  adw_preferences_group_add (group, GTK_WIDGET (data->format_row));

  data->level_row = ADW_SPIN_ROW (adw_spin_row_new_with_range (-1, 9, 1));
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->level_row),
                                 _("Compression Level"));
  adw_spin_row_set_digits (data->level_row, 0);
  adw_spin_row_set_value (data->level_row, -1);
  adw_preferences_group_add (group, GTK_WIDGET (data->level_row));

  /* Encryption ---------------------------------------------------- */
  data->password_group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (data->password_group, _("Encryption"));
  gtk_box_append (box, GTK_WIDGET (data->password_group));

  data->password_switch = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->password_switch),
                                 _("Password Protect"));
  adw_preferences_group_add (data->password_group,
                             GTK_WIDGET (data->password_switch));

  data->password_row = ADW_ENTRY_ROW (adw_password_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->password_row),
                                 _("Password"));
  adw_preferences_group_add (data->password_group,
                             GTK_WIDGET (data->password_row));

  data->password_confirm_row =
    ADW_ENTRY_ROW (adw_password_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->password_confirm_row),
                                 _("Confirm Password"));
  adw_preferences_group_add (data->password_group,
                             GTK_WIDGET (data->password_confirm_row));

  g_signal_connect (data->format_row, "notify::selected",
                    G_CALLBACK (compress_format_changed), data);
  compress_format_changed (data->format_row, NULL, data);

  /* Inline validation error -------------------------------------- */
  data->error_label = GTK_LABEL (gtk_label_new (""));
  gtk_widget_add_css_class (GTK_WIDGET (data->error_label), "error");
  gtk_label_set_xalign (data->error_label, 0.0);
  gtk_box_append (box, GTK_WIDGET (data->error_label));

  /* Buttons ------------------------------------------------------- */
  apply_button = add_cancel_apply_buttons (box, _("_Cancel"),
                                           action_label != NULL ? action_label
                                                                : _("_Create"));
  GtkWidget *buttons_row = gtk_widget_get_last_child (GTK_WIDGET (box));
  g_signal_connect (gtk_widget_get_first_child (buttons_row), "clicked",
                    G_CALLBACK (compress_dialog_cancel), data);
  g_signal_connect (apply_button, "clicked",
                    G_CALLBACK (compress_dialog_apply), data);

  g_object_ref (data->dialog);
  g_signal_connect (data->dialog, "closed",
                    G_CALLBACK (compress_dialog_closed), data);
  adw_dialog_present (data->dialog, GTK_WIDGET (parent));
}

/* ------------------------------------------------------------------ */
/* Password dialog                                                    */

typedef struct
{
  FrPasswordDialogCallback callback;
  gpointer                  user_data;
  gboolean                  done;
  AdwDialog                *dialog;
  AdwEntryRow              *password_row;
  gchar                    *result;
} PasswordDialogData;

static void
password_dialog_closed (AdwDialog *dialog, gpointer user_data)
{
  PasswordDialogData *data = user_data;

  (void) dialog;
  if (!data->done)
    {
      data->done = TRUE;
      data->callback (data->result, data->user_data);
    }
  g_free (data->result);
  g_free (data);
  g_object_unref (dialog);
}

static void
password_dialog_unlock (GtkButton *button, gpointer user_data)
{
  PasswordDialogData *data = user_data;

  (void) button;
  const gchar *text =
    gtk_editable_get_text (GTK_EDITABLE (data->password_row));
  data->result = g_strdup (text != NULL ? text : "");
  adw_dialog_close (data->dialog);
}

static void
password_dialog_cancel (GtkButton *button, gpointer user_data)
{
  PasswordDialogData *data = user_data;

  (void) button;
  adw_dialog_close (data->dialog);
}

void
fr_password_dialog_show (GtkWindow                *parent,
                         const gchar              *archive_name,
                         FrPasswordDialogCallback  callback,
                         gpointer                  user_data)
{
  PasswordDialogData *data;
  GtkBox *box;
  GtkLabel *label;
  AdwPreferencesGroup *group;
  GtkButton *apply_button;
  gchar *text;

  data = g_new0 (PasswordDialogData, 1);
  data->callback = callback;
  data->user_data = user_data;

  data->dialog = make_dialog (_("Password Required"), 420, &box);

  label = GTK_LABEL (gtk_label_new (NULL));
  if (archive_name != NULL)
    text = g_strdup_printf (_("Enter the password for the archive “%s”:"),
                            archive_name);
  else
    text = g_strdup (_("Enter the archive password:"));
  gtk_label_set_text (label, text);
  g_free (text);
  gtk_label_set_xalign (label, 0.0);
  gtk_label_set_wrap (label, TRUE);
  gtk_box_append (box, GTK_WIDGET (label));

  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  gtk_box_append (box, GTK_WIDGET (group));

  data->password_row = ADW_ENTRY_ROW (adw_password_entry_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (data->password_row),
                                 _("Password"));
  adw_preferences_group_add (group, GTK_WIDGET (data->password_row));

  apply_button = add_cancel_apply_buttons (box, _("_Cancel"), _("_Unlock"));
  GtkWidget *buttons_row = gtk_widget_get_last_child (GTK_WIDGET (box));
  g_signal_connect (gtk_widget_get_first_child (buttons_row), "clicked",
                    G_CALLBACK (password_dialog_cancel), data);
  g_signal_connect (apply_button, "clicked",
                    G_CALLBACK (password_dialog_unlock), data);

  g_object_ref (data->dialog);
  g_signal_connect (data->dialog, "closed",
                    G_CALLBACK (password_dialog_closed), data);
  adw_dialog_present (data->dialog, GTK_WIDGET (parent));
  gtk_widget_grab_focus (GTK_WIDGET (data->password_row));
}

/* ------------------------------------------------------------------ */
/* Overwrite / error / info alerts (AdwAlertDialog)                   */

typedef struct
{
  FrOverwriteDialogCallback callback;
  gpointer                   user_data;
} OverwriteContext;

static void
overwrite_dialog_done (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
  OverwriteContext *context = user_data;
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (source);
  const gchar *response;
  FrOverwriteDecision decision = FR_OVERWRITE_SKIP;

  response = adw_alert_dialog_choose_finish (dialog, result);

  if (response != NULL)
    {
      if (g_strcmp0 (response, "skip-all") == 0)
        decision = FR_OVERWRITE_SKIP_ALL;
      else if (g_strcmp0 (response, "rename") == 0)
        decision = FR_OVERWRITE_RENAME;
      else if (g_strcmp0 (response, "rename-all") == 0)
        decision = FR_OVERWRITE_RENAME_ALL;
      else if (g_strcmp0 (response, "overwrite") == 0)
        decision = FR_OVERWRITE_OVERWRITE;
      else if (g_strcmp0 (response, "overwrite-all") == 0)
        decision = FR_OVERWRITE_OVERWRITE_ALL;
    }

  context->callback (decision, context->user_data);
  g_free (context);
}

void
fr_overwrite_dialog_show (GtkWindow                *parent,
                          const gchar              *filename,
                          FrOverwriteDialogCallback callback,
                          gpointer                  user_data)
{
  AdwAlertDialog *dialog;
  OverwriteContext *context;

  dialog = ADW_ALERT_DIALOG (adw_alert_dialog_new (
    _("A file with the same name already exists"), filename));

  adw_alert_dialog_add_response (dialog, "skip", _("_Skip"));
  adw_alert_dialog_add_response (dialog, "skip-all", _("Skip _All"));
  adw_alert_dialog_add_response (dialog, "rename", _("_Rename"));
  adw_alert_dialog_add_response (dialog, "rename-all", _("Rename _All"));
  adw_alert_dialog_add_response (dialog, "overwrite", _("_Overwrite"));
  adw_alert_dialog_add_response (dialog, "overwrite-all",
                                 _("Overwrite _All"));
  adw_alert_dialog_set_response_appearance (dialog, "overwrite",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance (dialog, "overwrite-all",
                                            ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response (dialog, "rename");
  adw_alert_dialog_set_close_response (dialog, "skip");

  context = g_new0 (OverwriteContext, 1);
  context->callback = callback;
  context->user_data = user_data;

  adw_alert_dialog_choose (dialog, GTK_WIDGET (parent), NULL,
                           overwrite_dialog_done, context);
}

static void
alert_dialog_done (GObject      *source,
                   GAsyncResult *result,
                   gpointer      user_data)
{
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG (source);

  (void) adw_alert_dialog_choose_finish (dialog, result);
  (void) user_data;
}

static void
show_alert (GtkWindow   *parent,
            const gchar *heading,
            const gchar *message)
{
  AdwAlertDialog *dialog =
    ADW_ALERT_DIALOG (adw_alert_dialog_new (heading, message));

  adw_alert_dialog_add_response (dialog, "close", _("_Close"));
  adw_alert_dialog_set_default_response (dialog, "close");
  adw_alert_dialog_set_close_response (dialog, "close");
  adw_alert_dialog_choose (dialog, GTK_WIDGET (parent), NULL,
                           alert_dialog_done, NULL);
}

void
fr_show_error_dialog (GtkWindow   *parent,
                      const gchar *heading,
                      const gchar *message)
{
  show_alert (parent, heading != NULL ? heading : _("Error"), message);
}

void
fr_show_info_dialog (GtkWindow   *parent,
                     const gchar *heading,
                     const gchar *message)
{
  show_alert (parent, heading != NULL ? heading : _("Information"), message);
}

/* ------------------------------------------------------------------ */
/* Properties dialog                                                  */

static void
add_property_row (AdwPreferencesGroup *group,
                  const gchar         *title,
                  const gchar         *value)
{
  AdwActionRow *row = ADW_ACTION_ROW (adw_action_row_new ());

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);
  if (value != NULL)
    {
      adw_action_row_set_subtitle (row, value);
      adw_action_row_set_subtitle_selectable (row, TRUE);
    }
  adw_preferences_group_add (group, GTK_WIDGET (row));
}

void
fr_properties_dialog_show (GtkWindow *parent, FrArchive *archive)
{
  AdwDialog *dialog;
  AdwToolbarView *toolbar;
  AdwHeaderBar *header;
  AdwWindowTitle *title_widget;
  AdwPreferencesPage *page;
  AdwPreferencesGroup *group;
  GFile *file;
  gchar *value;

  g_return_if_fail (FR_IS_ARCHIVE (archive));

  dialog = ADW_DIALOG (adw_dialog_new ());
  adw_dialog_set_content_width (dialog, 480);
  adw_dialog_set_content_height (dialog, 560);

  toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());
  header = ADW_HEADER_BAR (adw_header_bar_new ());
  title_widget = ADW_WINDOW_TITLE (adw_window_title_new (_("Properties"), NULL));
  adw_header_bar_set_title_widget (header, GTK_WIDGET (title_widget));
  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  page = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (page));
  adw_dialog_set_child (dialog, GTK_WIDGET (toolbar));
  adw_dialog_set_title (dialog, _("Properties"));

  file = fr_archive_get_file (archive);

  /* Archive group -------------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Archive"));
  adw_preferences_page_add (page, group);

  if (file != NULL)
    {
      gchar *name = g_file_get_basename (file);
      gchar *path = g_file_get_path (file);
      gchar *parent_path = path != NULL ? g_path_get_dirname (path) : NULL;

      add_property_row (group, _("Name"), name);
      add_property_row (group, _("Location"), parent_path);
      g_free (name);
      g_free (path);
      g_free (parent_path);
    }

  add_property_row (group, _("Format"),
                    fr_archive_get_format_name (archive));

  value = g_format_size (fr_archive_get_archive_size (archive));
  add_property_row (group, _("Size on Disk"), value);
  g_free (value);

  add_property_row (group, _("Encrypted"),
                    fr_archive_get_encrypted (archive) ? _("Yes") : _("No"));
  add_property_row (group, _("Writable"),
                    fr_archive_get_writable (archive) ? _("Yes") : _("No"));

  /* Contents group ------------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Contents"));
  adw_preferences_page_add (page, group);

  value = g_strdup_printf ("%u", fr_archive_get_file_count (archive));
  add_property_row (group, _("Files and Folders"), value);
  g_free (value);

  value = g_format_size (fr_archive_get_total_size (archive));
  add_property_row (group, _("Uncompressed Size"), value);
  g_free (value);

  if (fr_archive_get_total_size (archive) > 0)
    {
      double percent = 100.0 * (double) fr_archive_get_archive_size (archive) /
                       (double) fr_archive_get_total_size (archive);
      value = g_strdup_printf (_("%.0f%% of the original size"), percent);
    }
  else
    value = g_strdup (_("—"));
  add_property_row (group, _("Compressed Size"), value);
  g_free (value);

  adw_dialog_present (dialog, GTK_WIDGET (parent));
}

/* ------------------------------------------------------------------ */
/* Preferences dialog (AdwPreferencesDialog)                          */

static void
combo_row_changed (GObject    *object,
                   GParamSpec *pspec,
                   gpointer    user_data)
{
  AdwComboRow *row = ADW_COMBO_ROW (object);
  GSettings *settings;
  const gchar *key;
  const gchar * const *values;
  guint index;

  (void) pspec;
  (void) user_data;
  settings = g_object_get_data (object, "settings");
  key = g_object_get_data (object, "key");
  values = g_object_get_data (object, "values");
  if (settings == NULL || key == NULL || values == NULL)
    return;

  index = adw_combo_row_get_selected (row);
  if (values[index] != NULL)
    g_settings_set_string (settings, key, values[index]);
}

static AdwComboRow *
make_combo_row (GSettings            *settings,
                const gchar          *key,
                const gchar          *title,
                const gchar * const  *labels,
                const gchar * const  *values,
                guint                 n_values)
{
  AdwComboRow *row = ADW_COMBO_ROW (adw_combo_row_new ());
  GtkStringList *model;
  gchar *current;
  guint selected = 0;

  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row), title);

  model = gtk_string_list_new (labels);
  adw_combo_row_set_model (row, G_LIST_MODEL (model));
  g_object_unref (model);

  current = g_settings_get_string (settings, key);
  for (guint i = 0; i < n_values; i++)
    if (values[i] != NULL && g_strcmp0 (values[i], current) == 0)
      selected = i;
  g_free (current);
  adw_combo_row_set_selected (row, selected);

  g_object_set_data (G_OBJECT (row), "settings", settings);
  g_object_set_data (G_OBJECT (row), "key", (gpointer) key);
  g_object_set_data (G_OBJECT (row), "values", (gpointer) values);
  g_signal_connect (row, "notify::selected",
                    G_CALLBACK (combo_row_changed), NULL);
  return row;
}

static void
spin_row_changed (AdwSpinRow *row, GParamSpec *pspec, gpointer user_data)
{
  GSettings *settings = user_data;

  (void) pspec;
  g_settings_set_int (settings, "compression-level",
                      (gint) lround (adw_spin_row_get_value (row)));
}

void
fr_preferences_dialog_show (GtkWindow *parent, GSettings *settings)
{
  AdwDialog *dialog;
  AdwPreferencesPage *page;
  AdwPreferencesGroup *group;
  AdwSwitchRow *switch_row;
  AdwSpinRow *spin_row;
  AdwComboRow *combo;

  const gchar *format_labels[] = {
    _("ZIP archive (.zip)"), _("7z archive (.7z)"),
    _("Tar archive (.tar)"), _("Tar with gzip (.tar.gz)"),
    _("Tar with xz (.tar.xz)"), _("Tar with bzip2 (.tar.bz2)"),
    _("Tar with zstd (.tar.zst)"), _("Tar with lz4 (.tar.lz4)"), NULL,
  };
  static const gchar *format_ids[] = {
    "zip", "7zip", "tar", "tar.gz", "tar.xz", "tar.bz2", "tar.zst",
    "tar.lz4", NULL,
  };
  const gchar *overwrite_labels[] = {
    _("Ask for each file"), _("Overwrite"), _("Rename"), _("Skip"), NULL,
  };
  static const gchar *overwrite_ids[] = {
    "ask", "overwrite", "rename", "skip", NULL,
  };
  const gchar *sort_column_labels[] = {
    _("Name"), _("Size"), _("Modified"), _("Path"), NULL,
  };
  static const gchar *sort_column_ids[] = {
    "name", "size", "modified", "path", NULL,
  };
  const gchar *sort_order_labels[] = {
    _("Ascending"), _("Descending"), NULL,
  };
  static const gchar *sort_order_ids[] = { "ascending", "descending", NULL };

  dialog = adw_preferences_dialog_new ();
  adw_dialog_set_title (dialog, _("Preferences"));

  page = ADW_PREFERENCES_PAGE (adw_preferences_page_new ());
  adw_preferences_page_set_title (page, _("Archive"));
  adw_preferences_page_set_icon_name (page, "folder-symbolic");
  adw_preferences_dialog_add (ADW_PREFERENCES_DIALOG (dialog), page);

  /* Creating archives -------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Creating Archives"));
  adw_preferences_page_add (page, group);

  combo = make_combo_row (settings, "default-format", _("Default Format"),
                          format_labels, format_ids, 8);
  adw_preferences_group_add (group, GTK_WIDGET (combo));

  spin_row = ADW_SPIN_ROW (adw_spin_row_new_with_range (-1, 9, 1));
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (spin_row),
                                 _("Compression Level"));
  adw_spin_row_set_digits (spin_row, 0);
  adw_spin_row_set_value (spin_row,
                          g_settings_get_int (settings, "compression-level"));
  g_signal_connect (spin_row, "notify::value",
                    G_CALLBACK (spin_row_changed), settings);
  adw_preferences_group_add (group, GTK_WIDGET (spin_row));

  /* Extracting archives ------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Extracting Archives"));
  adw_preferences_page_add (page, group);

  switch_row = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (switch_row),
                                 _("Keep Folder Structure"));
  g_settings_bind (settings, "keep-folder-structure", switch_row, "active",
                   G_SETTINGS_BIND_DEFAULT);
  adw_preferences_group_add (group, GTK_WIDGET (switch_row));

  combo = make_combo_row (settings, "overwrite-policy",
                          _("When a File Already Exists"),
                          overwrite_labels, overwrite_ids, 4);
  adw_preferences_group_add (group, GTK_WIDGET (combo));

  /* Viewing -------------------------------------------------------- */
  group = ADW_PREFERENCES_GROUP (adw_preferences_group_new ());
  adw_preferences_group_set_title (group, _("Viewing"));
  adw_preferences_page_add (page, group);

  combo = make_combo_row (settings, "sort-column", _("Sort By"),
                          sort_column_labels, sort_column_ids, 4);
  adw_preferences_group_add (group, GTK_WIDGET (combo));

  combo = make_combo_row (settings, "sort-order", _("Sort Order"),
                          sort_order_labels, sort_order_ids, 2);
  adw_preferences_group_add (group, GTK_WIDGET (combo));

  switch_row = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (switch_row),
                                 _("Add Opened Archives to Recent Files"));
  g_settings_bind (settings, "add-to-recents", switch_row, "active",
                   G_SETTINGS_BIND_DEFAULT);
  adw_preferences_group_add (group, GTK_WIDGET (switch_row));

  switch_row = ADW_SWITCH_ROW (adw_switch_row_new ());
  adw_preferences_row_set_title (ADW_PREFERENCES_ROW (switch_row),
                                 _("Ask Before Deleting Files"));
  g_settings_bind (settings, "confirm-delete", switch_row, "active",
                   G_SETTINGS_BIND_DEFAULT);
  adw_preferences_group_add (group, GTK_WIDGET (switch_row));

  adw_dialog_present (dialog, GTK_WIDGET (parent));
}

/* ------------------------------------------------------------------ */
/* Keyboard shortcuts dialog                                          */

static void
add_shortcut_row (GtkListBox  *list,
                  const gchar *title,
                  const gchar *accelerator)
{
  GtkListBoxRow *row = GTK_LIST_BOX_ROW (gtk_list_box_row_new ());
  GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  GtkLabel *label;
  GtkShortcutLabel *shortcut;

  gtk_widget_set_margin_start (GTK_WIDGET (box), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (box), 12);
  gtk_widget_set_margin_top (GTK_WIDGET (box), 6);
  gtk_widget_set_margin_bottom (GTK_WIDGET (box), 6);

  label = GTK_LABEL (gtk_label_new (title));
  gtk_widget_set_hexpand (GTK_WIDGET (label), TRUE);
  gtk_label_set_xalign (label, 0.0);
  gtk_box_append (box, GTK_WIDGET (label));

  shortcut = GTK_SHORTCUT_LABEL (gtk_shortcut_label_new (accelerator));
  gtk_box_append (box, GTK_WIDGET (shortcut));

  gtk_list_box_row_set_child (row, GTK_WIDGET (box));
  gtk_list_box_row_set_activatable (row, FALSE);
  gtk_list_box_row_set_selectable (row, FALSE);
  gtk_list_box_append (list, GTK_WIDGET (row));
}

void
fr_shortcuts_dialog_show (GtkWindow *parent)
{
  AdwDialog *dialog;
  GtkBox *box;
  GtkListBox *list;
  GtkScrolledWindow *scroller;

  dialog = make_dialog (_("Keyboard Shortcuts"), 520, &box);
  adw_dialog_set_content_height (dialog, 560);

  list = GTK_LIST_BOX (gtk_list_box_new ());
  gtk_list_box_set_selection_mode (list, GTK_SELECTION_NONE);
  gtk_widget_add_css_class (GTK_WIDGET (list), "boxed-list");

  add_shortcut_row (list, _("New Archive"), "<Control>N");
  add_shortcut_row (list, _("Open Archive"), "<Control>O");
  add_shortcut_row (list, _("Save Archive As"), "<Control><Shift>S");
  add_shortcut_row (list, _("Close Archive"), "<Control>W");
  add_shortcut_row (list, _("Quit"), "<Control>Q");
  add_shortcut_row (list, _("Extract"), "<Control>E");
  add_shortcut_row (list, _("Add Files"), "<Control><Shift>A");
  add_shortcut_row (list, _("Select All"), "<Control>A");
  add_shortcut_row (list, _("Find"), "<Control>F");
  add_shortcut_row (list, _("Location"), "<Control>L");
  add_shortcut_row (list, _("Stop Operation"), "<Control>.");
  add_shortcut_row (list, _("Delete"), "Delete");
  add_shortcut_row (list, _("Properties"), "<Alt>Return");
  add_shortcut_row (list, _("Preferences"), "<Control>comma");
  add_shortcut_row (list, _("Benchmark"), "<Alt>B");
  add_shortcut_row (list, _("Keyboard Shortcuts"), "<Control>question");

  scroller = GTK_SCROLLED_WINDOW (gtk_scrolled_window_new ());
  gtk_scrolled_window_set_child (scroller, GTK_WIDGET (list));
  gtk_widget_set_vexpand (GTK_WIDGET (scroller), TRUE);
  gtk_box_append (box, GTK_WIDGET (scroller));

  adw_dialog_present (dialog, GTK_WIDGET (parent));
}
