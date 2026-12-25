/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-file-data.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2001, 2002, 2003, 2004, 2005, 2006 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   FileData reimplemented as a GObject (FrArchiveFile) usable from a
 *   GListModel; path normalisation and sort helpers rewritten.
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

#include "fr-archive-file.h"

#include <gio/gio.h>
#include <string.h>

/**
 * SECTION: fr-archive-file
 * @short_description: One entry of an archive
 *
 * Immutable value object (apart from construction). The parent
 * folder and the display name are derived from the full path, so
 * the window can navigate archives that do not contain explicit
 * directory entries.
 */

struct _FrArchiveFile
{
  GObject parent_instance;

  gchar   *full_path;       /* normalized, no trailing "/"            */
  gchar   *name;            /* basename of full_path                  */
  gchar   *parent_path;     /* "" for root entries                    */
  guint64  size;
  guint64  compressed_size;
  gint64   modified;        /* seconds since the epoch, 0 = unknown   */
  gboolean is_directory;
  gboolean is_link;
  gchar   *link_target;
  guint    mode;
  gchar   *owner;
  gchar   *group;
  gchar   *mime_type;

  /* Lazily computed, main-thread-only caches used by the sorter.
   * Computing them inside the compare function allocated twice per
   * comparison (and hit the shared-mime database for "type"). */
  gchar   *collate_key;
  gchar   *description;
};

enum
{
  PROP_0,
  PROP_FULL_PATH,
  PROP_NAME,
  PROP_SIZE,
  PROP_COMPRESSED_SIZE,
  PROP_MODIFIED,
  PROP_IS_DIRECTORY,
  PROP_IS_LINK,
  PROP_LINK_TARGET,
  PROP_MODE,
  PROP_OWNER,
  PROP_GROUP,
  PROP_MIME_TYPE,
  N_PROPS
};

static GParamSpec *properties[N_PROPS];

G_DEFINE_TYPE (FrArchiveFile, fr_archive_file, G_TYPE_OBJECT)

static void
fr_archive_file_get_property (GObject    *object,
                              guint       prop_id,
                              GValue     *value,
                              GParamSpec *pspec)
{
  FrArchiveFile *self = FR_ARCHIVE_FILE (object);

  switch (prop_id)
    {
    case PROP_FULL_PATH:
      g_value_set_string (value, self->full_path);
      break;
    case PROP_NAME:
      g_value_set_string (value, self->name);
      break;
    case PROP_SIZE:
      g_value_set_uint64 (value, self->size);
      break;
    case PROP_COMPRESSED_SIZE:
      g_value_set_uint64 (value, self->compressed_size);
      break;
    case PROP_MODIFIED:
      g_value_set_int64 (value, self->modified);
      break;
    case PROP_IS_DIRECTORY:
      g_value_set_boolean (value, self->is_directory);
      break;
    case PROP_IS_LINK:
      g_value_set_boolean (value, self->is_link);
      break;
    case PROP_LINK_TARGET:
      g_value_set_string (value, self->link_target);
      break;
    case PROP_MODE:
      g_value_set_uint (value, self->mode);
      break;
    case PROP_OWNER:
      g_value_set_string (value, self->owner);
      break;
    case PROP_GROUP:
      g_value_set_string (value, self->group);
      break;
    case PROP_MIME_TYPE:
      g_value_set_string (value, self->mime_type);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
fr_archive_file_finalize (GObject *object)
{
  FrArchiveFile *self = FR_ARCHIVE_FILE (object);

  g_free (self->full_path);
  g_free (self->name);
  g_free (self->parent_path);
  g_free (self->link_target);
  g_free (self->owner);
  g_free (self->group);
  g_free (self->mime_type);
  g_free (self->collate_key);
  g_free (self->description);

  G_OBJECT_CLASS (fr_archive_file_parent_class)->finalize (object);
}

static void
fr_archive_file_class_init (FrArchiveFileClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = fr_archive_file_get_property;
  object_class->finalize = fr_archive_file_finalize;

  properties[PROP_FULL_PATH] =
    g_param_spec_string ("full-path", "Full path",
                         "Path of the entry inside the archive",
                         NULL,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_NAME] =
    g_param_spec_string ("name", "Name",
                         "Base name of the entry",
                         NULL,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_SIZE] =
    g_param_spec_uint64 ("size", "Size",
                         "Uncompressed size in bytes",
                         0, G_MAXUINT64, 0,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_COMPRESSED_SIZE] =
    g_param_spec_uint64 ("compressed-size", "Compressed size",
                         "Compressed size in bytes, 0 if unknown",
                         0, G_MAXUINT64, 0,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_MODIFIED] =
    g_param_spec_int64 ("modified", "Modified",
                        "Modification time as seconds since the epoch",
                        G_MININT64, G_MAXINT64, 0,
                        G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_IS_DIRECTORY] =
    g_param_spec_boolean ("is-directory", "Is directory",
                          "Whether the entry is a folder",
                          FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_IS_LINK] =
    g_param_spec_boolean ("is-link", "Is link",
                          "Whether the entry is a symbolic link",
                          FALSE,
                          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_LINK_TARGET] =
    g_param_spec_string ("link-target", "Link target",
                         "Target of a symbolic link",
                         NULL,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_MODE] =
    g_param_spec_uint ("mode", "Mode",
                       "Unix permission bits and type",
                       0, G_MAXUINT, 0,
                       G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_OWNER] =
    g_param_spec_string ("owner", "Owner", "User name",
                         NULL, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_GROUP] =
    g_param_spec_string ("group", "Group", "Group name",
                         NULL, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_MIME_TYPE] =
    g_param_spec_string ("mime-type", "MIME type",
                         "Content type guessed from the name",
                         NULL, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);
}

static void
fr_archive_file_init (FrArchiveFile *self)
{
  (void) self;
}

FrArchiveFile *
fr_archive_file_new (const gchar *full_path,
                     guint64      size,
                     guint64      compressed_size,
                     gint64       modified,
                     gboolean     is_directory,
                     gboolean     is_link,
                     const gchar *link_target,
                     guint        mode,
                     const gchar *owner,
                     const gchar *group)
{
  FrArchiveFile *self;
  gsize len;
  const gchar *slash;

  g_return_val_if_fail (full_path != NULL, NULL);

  self = g_object_new (FR_TYPE_ARCHIVE_FILE, NULL);

  /* Normalize: strip leading "./" and trailing "/". */
  while (g_str_has_prefix (full_path, "./"))
    full_path += 2;
  len = strlen (full_path);
  while (len > 1 && full_path[len - 1] == '/')
    len--;

  self->full_path = g_strndup (full_path, len);
  self->size = size;
  self->compressed_size = compressed_size;
  self->modified = modified;
  self->is_directory = is_directory;
  self->is_link = is_link;
  self->link_target = g_strdup (link_target);
  self->mode = mode;
  self->owner = g_strdup (owner);
  self->group = g_strdup (group);

  slash = strrchr (self->full_path, '/');
  if (slash != NULL)
    {
      self->name = g_strdup (slash + 1);
      self->parent_path = g_strndup (self->full_path,
                                     slash - self->full_path);
    }
  else
    {
      self->name = g_strdup (self->full_path);
      self->parent_path = g_strdup ("");
    }

  if (is_directory)
    self->mime_type = g_strdup ("inode/directory");
  else if (is_link)
    self->mime_type = g_strdup ("inode/symlink");
  else
    {
      gchar *mime = g_content_type_guess (self->name, NULL, 0, NULL);
      self->mime_type = mime != NULL ? g_content_type_get_mime_type (mime) : NULL;
      g_free (mime);
      if (self->mime_type == NULL)
        self->mime_type = g_strdup ("application/octet-stream");
    }

  return self;
}

const gchar *
fr_archive_file_get_full_path (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->full_path;
}

const gchar *
fr_archive_file_get_name (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->name;
}

guint64
fr_archive_file_get_size (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), 0);
  return self->size;
}

guint64
fr_archive_file_get_compressed_size (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), 0);
  return self->compressed_size;
}

gint64
fr_archive_file_get_modified (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), 0);
  return self->modified;
}

gboolean
fr_archive_file_get_is_directory (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), FALSE);
  return self->is_directory;
}

gboolean
fr_archive_file_get_is_link (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), FALSE);
  return self->is_link;
}

const gchar *
fr_archive_file_get_link_target (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->link_target;
}

guint
fr_archive_file_get_mode (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), 0);
  return self->mode;
}

const gchar *
fr_archive_file_get_owner (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->owner;
}

const gchar *
fr_archive_file_get_group (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->group;
}

const gchar *
fr_archive_file_get_mime_type (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), NULL);
  return self->mime_type;
}

gchar *
fr_archive_file_get_parent_path (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), g_strdup (""));
  return g_strdup (self->parent_path);
}

const gchar *
fr_archive_file_peek_parent_path (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), "");
  return self->parent_path;
}

const gchar *
fr_archive_file_get_collate_key (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), "");
  if (self->collate_key == NULL)
    self->collate_key = g_utf8_collate_key_for_filename (self->name, -1);
  return self->collate_key;
}

const gchar *
fr_archive_file_get_description (FrArchiveFile *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (self), "");
  if (self->description == NULL)
    {
      if (self->is_link && self->link_target != NULL)
        self->description = g_strdup_printf ("→ %s", self->link_target);
      else if (self->owner != NULL && self->group != NULL)
        self->description = g_strdup_printf ("%s · %s",
                                             self->owner, self->group);
      else
        self->description =
          g_content_type_get_description (self->mime_type);
      if (self->description == NULL)
        self->description = g_strdup ("");
    }
  return self->description;
}

gchar *
fr_archive_file_sanitize_path (const gchar *path)
{
  gchar **parts;
  GString *out;
  gboolean safe = TRUE;

  if (path == NULL)
    return NULL;

  parts = g_strsplit (path, "/", -1);
  out = g_string_new (NULL);

  for (guint i = 0; parts[i] != NULL; i++)
    {
      const gchar *part = parts[i];

      /* Empty components ("//", leading "/") and "." are dropped;
       * ".." would escape the destination folder and is rejected
       * outright instead of being resolved lexically. */
      if (part[0] == '\0' || g_strcmp0 (part, ".") == 0)
        continue;
      if (g_strcmp0 (part, "..") == 0)
        {
          safe = FALSE;
          break;
        }
      if (out->len > 0)
        g_string_append_c (out, '/');
      g_string_append (out, part);
    }
  g_strfreev (parts);

  if (!safe || out->len == 0)
    {
      g_string_free (out, TRUE);
      return NULL;
    }
  return g_string_free (out, FALSE);
}
