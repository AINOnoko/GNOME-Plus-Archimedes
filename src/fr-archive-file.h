#pragma once

#include <glib-object.h>

G_BEGIN_DECLS

#define FR_TYPE_ARCHIVE_FILE (fr_archive_file_get_type())

G_DECLARE_FINAL_TYPE (FrArchiveFile, fr_archive_file, FR, ARCHIVE_FILE, GObject)

/**
 * FrArchiveFile:
 *
 * One entry of an archive (a file, a folder or a link).
 *
 * This is the GTK 4 replacement for the old `FrFileData` struct:
 * instead of a plain C struct manipulated through the GtkTreeView
 * model, every entry is a proper #GObject that can live in a
 * #GListStore and be consumed by a #GtkListView factory.
 */
FrArchiveFile *fr_archive_file_new          (const gchar *full_path,
                                             guint64      size,
                                             guint64      compressed_size,
                                             gint64       modified,
                                             gboolean     is_directory,
                                             gboolean     is_link,
                                             const gchar *link_target,
                                             guint        mode,
                                             const gchar *owner,
                                             const gchar *group);

const gchar *fr_archive_file_get_full_path        (FrArchiveFile *self);
const gchar *fr_archive_file_get_name             (FrArchiveFile *self);
guint64      fr_archive_file_get_size             (FrArchiveFile *self);
guint64      fr_archive_file_get_compressed_size  (FrArchiveFile *self);
gint64       fr_archive_file_get_modified         (FrArchiveFile *self);
gboolean     fr_archive_file_get_is_directory     (FrArchiveFile *self);
gboolean     fr_archive_file_get_is_link          (FrArchiveFile *self);
const gchar *fr_archive_file_get_link_target      (FrArchiveFile *self);
guint        fr_archive_file_get_mode             (FrArchiveFile *self);
const gchar *fr_archive_file_get_owner            (FrArchiveFile *self);
const gchar *fr_archive_file_get_group            (FrArchiveFile *self);
const gchar *fr_archive_file_get_mime_type        (FrArchiveFile *self);

/* Parent folder inside the archive, "" for the root. */
gchar       *fr_archive_file_get_parent_path      (FrArchiveFile *self);

G_END_DECLS
