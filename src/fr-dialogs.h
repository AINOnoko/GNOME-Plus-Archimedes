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
