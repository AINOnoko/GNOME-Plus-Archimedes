/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/dlg-add.h, src/dlg-extract.h,
 *     src/dlg-password.h and src/dlg-prop.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2003, 2004, 2005 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   callback-based dialog API for the GTK 4 rewrite.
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

#include <gtk/gtk.h>
#include <adwaita.h>

#include "fr-archive.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/* Extract dialog                                                     */

typedef struct _FrExtractDialogResult FrExtractDialogResult;

struct _FrExtractDialogResult
{
  GFile   *destination;       /* folder to extract to                 */
  gboolean all_files;         /* TRUE: whole archive, FALSE: selection */
  gboolean keep_structure;
  gchar   *overwrite_policy;  /* "ask" | "overwrite" | "rename" | "skip" */
  gchar   *password;          /* may be NULL                           */
};

void fr_extract_dialog_result_free (FrExtractDialogResult *result);

typedef void (*FrExtractDialogCallback) (FrExtractDialogResult *result,
                                         gpointer               user_data);

void fr_extract_dialog_show (GtkWindow                *parent,
                             gboolean                  has_selection,
                             gboolean                  encrypted,
                             GFile                    *current_destination,
                             gboolean                  keep_structure_default,
                             const gchar              *overwrite_default,
                             FrExtractDialogCallback   callback,
                             gpointer                  user_data);

/* ------------------------------------------------------------------ */
/* Archive options (format / level / password) dialog                 */

typedef void (*FrCompressDialogCallback) (FrArchiveOptions *options,
                                          gpointer          user_data);

/* Shown after the destination was picked with GtkFileDialog.
 * `suggested_name` is used to guess the format from its extension. */
void fr_compress_dialog_show (GtkWindow               *parent,
                              const gchar             *suggested_name,
                              const gchar             *action_label,
                              FrCompressDialogCallback callback,
                              gpointer                 user_data);

/* ------------------------------------------------------------------ */
/* Password dialog                                                    */

typedef void (*FrPasswordDialogCallback) (const gchar *password,
                                          gpointer     user_data);

void fr_password_dialog_show (GtkWindow                  *parent,
                              const gchar                *archive_name,
                              FrPasswordDialogCallback    callback,
                              gpointer                    user_data);

/* ------------------------------------------------------------------ */
/* Overwrite confirmation (AdwAlertDialog)                            */

typedef enum
{
  FR_OVERWRITE_SKIP,
  FR_OVERWRITE_SKIP_ALL,
  FR_OVERWRITE_RENAME,
  FR_OVERWRITE_RENAME_ALL,
  FR_OVERWRITE_OVERWRITE,
  FR_OVERWRITE_OVERWRITE_ALL,
} FrOverwriteDecision;

typedef void (*FrOverwriteDialogCallback) (FrOverwriteDecision decision,
                                           gpointer             user_data);

void fr_overwrite_dialog_show (GtkWindow                  *parent,
                               const gchar                *filename,
                               FrOverwriteDialogCallback   callback,
                               gpointer                    user_data);

/* ------------------------------------------------------------------ */
/* Misc dialogs                                                       */

void fr_show_error_dialog        (GtkWindow   *parent,
                                  const gchar *heading,
                                  const gchar *message);

void fr_show_info_dialog         (GtkWindow   *parent,
                                  const gchar *heading,
                                  const gchar *message);

void fr_properties_dialog_show   (GtkWindow   *parent,
                                  FrArchive   *archive);

void fr_preferences_dialog_show  (GtkWindow   *parent,
                                  GSettings   *settings);

void fr_shortcuts_dialog_show    (GtkWindow   *parent);

G_END_DECLS
