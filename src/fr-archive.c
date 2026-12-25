/* fallocate(2), sync_file_range(2) and FALLOC_FL_KEEP_SIZE are Linux
 * extensions; the feature macro must precede every system header. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "fr-config.h"
#include "fr-archive.h"

#include <archive.h>
#include <archive_entry.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/falloc.h>
#endif

#include <glib/gi18n.h>
#include <glib/gstdio.h>

/**
 * SECTION: fr-archive
 * @short_description: An archive on disk, backed by libarchive
 *
 * The original File Roller spawned a different subprocess for every
 * format (tar, zip, 7z, rar, ace, arj, …). This port uses
 * libarchive for everything: reading is format-agnostic, writing
 * covers ZIP, 7z and every tar flavour. Formats libarchive can
 * only read (RAR, ISO, CAB, DEB, …) are opened read-only.
 *
 * All long-running operations are #GTask*s running on a worker
 * thread. The #GListStore of entries is only ever touched on the
 * main thread: workers hand back freshly built #FrArchiveFile
 * lists and the finish functions install them into the store.
 *
 * Adding, deleting and renaming entries cannot be done in place
 * with libarchive, so those operations rewrite the archive to a
 * temporary file in the same directory and atomically rename it
 * over the original.
 */

struct _FrArchive
{
  GObject parent_instance;

  GFile     *file;
  GListStore *files;
  gchar     *format_name;
  gchar     *format_id;          /* writable format id, if known      */
  gboolean   encrypted;
  gboolean   writable;
  guint      file_count;
  guint64    total_size;         /* sum of uncompressed sizes         */
  guint64    archive_size;       /* size of the archive file on disk  */
  gchar     *password;           /* NULL if never entered             */
  gchar     *comment;            /* ZIP archive comment, lazy-loaded  */
  gboolean   comment_loaded;
  gint       compression_level;
};

enum
{
  PROP_0,
  PROP_FILE,
  PROP_FILES,
  PROP_FORMAT_NAME,
  PROP_ENCRYPTED,
  PROP_WRITABLE,
  PROP_FILE_COUNT,
  PROP_TOTAL_SIZE,
  PROP_ARCHIVE_SIZE,
  N_PROPS
};

static GParamSpec *properties[N_PROPS];

G_DEFINE_TYPE (FrArchive, fr_archive, G_TYPE_OBJECT)

GQuark
fr_archive_error_quark (void)
{
  return g_quark_from_static_string ("fr-archive-error-quark");
}

/* ------------------------------------------------------------------ */
/* Format table                                                       */

static const FrFormatInfo *
get_formats (guint *len)
{
  static FrFormatInfo formats[] = {
    { "zip",     NULL, ".zip",     "zip",    NULL,    TRUE,  TRUE  },
    { "7zip",    NULL, ".7z",      "7zip",   NULL,    TRUE,  TRUE  },
    { "tar",     NULL, ".tar",     "gnutar", NULL,    TRUE,  FALSE },
    { "tar.gz",  NULL, ".tar.gz",  "gnutar", "gzip",  TRUE,  FALSE },
    { "tar.xz",  NULL, ".tar.xz",  "gnutar", "xz",    TRUE,  FALSE },
    { "tar.bz2", NULL, ".tar.bz2", "gnutar", "bzip2", TRUE,  FALSE },
    { "tar.zst", NULL, ".tar.zst", "gnutar", "zstd",  TRUE,  FALSE },
    { "tar.lz4", NULL, ".tar.lz4", "gnutar", "lz4",   TRUE,  FALSE },
  };
  static gboolean labels_translated = FALSE;

  if (!labels_translated)
    {
      formats[0].label = _("ZIP archive (.zip)");
      formats[1].label = _("7z archive (.7z)");
      formats[2].label = _("Tar archive (.tar)");
      formats[3].label = _("Tar with gzip (.tar.gz)");
      formats[4].label = _("Tar with xz (.tar.xz)");
      formats[5].label = _("Tar with bzip2 (.tar.bz2)");
      formats[6].label = _("Tar with zstd (.tar.zst)");
      formats[7].label = _("Tar with lz4 (.tar.lz4)");
      labels_translated = TRUE;
    }

  if (len != NULL)
    *len = G_N_ELEMENTS (formats);
  return formats;
}

guint
fr_archive_get_n_formats (void)
{
  guint n;
  get_formats (&n);
  return n;
}

const FrFormatInfo *
fr_archive_get_format_info (guint i)
{
  guint n;
  const FrFormatInfo *formats = get_formats (&n);

  if (i >= n)
    return NULL;
  return &formats[i];
}

const FrFormatInfo *
fr_archive_format_info_by_id (const gchar *id)
{
  guint n, i;
  const FrFormatInfo *formats;

  if (id == NULL)
    return NULL;
  formats = get_formats (&n);
  for (i = 0; i < n; i++)
    if (g_strcmp0 (formats[i].id, id) == 0)
      return &formats[i];
  return NULL;
}

const FrFormatInfo *
fr_archive_format_info_by_filename (const gchar *filename)
{
  guint n, i;
  const FrFormatInfo *formats;
  gchar *lower;

  if (filename == NULL)
    return NULL;
  lower = g_utf8_casefold (filename, -1);
  formats = get_formats (&n);

  /* Longest extension first (.tar.gz before .tar before .gz-less). */
  for (i = 0; i < n; i++)
    {
      gsize ext_len = strlen (formats[i].extension);
      gsize name_len = strlen (lower);

      if (name_len > ext_len &&
          g_strcmp0 (lower + name_len - ext_len, formats[i].extension) == 0)
        {
          g_free (lower);
          return &formats[i];
        }
    }
  /* .tgz/.tbz2/.txz aliases */
  if (g_str_has_suffix (lower, ".tgz"))
    { g_free (lower); return fr_archive_format_info_by_id ("tar.gz"); }
  if (g_str_has_suffix (lower, ".tbz2") || g_str_has_suffix (lower, ".tbz"))
    { g_free (lower); return fr_archive_format_info_by_id ("tar.bz2"); }
  if (g_str_has_suffix (lower, ".txz"))
    { g_free (lower); return fr_archive_format_info_by_id ("tar.xz"); }
  if (g_str_has_suffix (lower, ".tzst"))
    { g_free (lower); return fr_archive_format_info_by_id ("tar.zst"); }

  g_free (lower);
  return NULL;
}

/* ------------------------------------------------------------------ */
/* Options / extract items                                            */

FrArchiveOptions *
fr_archive_options_new (const gchar *format_id,
                        gint         compression_level,
                        const gchar *password)
{
  FrArchiveOptions *options = g_new0 (FrArchiveOptions, 1);

  options->format_id = g_strdup (format_id);
  options->compression_level = compression_level;
  options->password = g_strdup (password);
  return options;
}

FrArchiveOptions *
fr_archive_options_copy (const FrArchiveOptions *options)
{
  if (options == NULL)
    return fr_archive_options_new ("zip", -1, NULL);
  return fr_archive_options_new (options->format_id,
                                 options->compression_level,
                                 options->password);
}

void
fr_archive_options_free (FrArchiveOptions *options)
{
  if (options == NULL)
    return;
  g_free (options->format_id);
  g_free (options->password);
  g_free (options);
}

FrExtractItem *
fr_extract_item_new (FrArchiveFile *file, const gchar *target_path)
{
  FrExtractItem *item = g_new0 (FrExtractItem, 1);

  item->file = file;
  item->target_path = g_strdup (target_path);
  return item;
}

void
fr_extract_item_free (gpointer item_ptr)
{
  FrExtractItem *item = item_ptr;

  if (item == NULL)
    return;
  g_free (item->target_path);
  g_free (item);
}

/* Build the full list of entries to extract from a set of top-level
 * selections in a single pass over the archive listing.
 *
 * For every entry the ancestors "a", "a/b", "a/b/c", ... are looked
 * up in a hash of the selected directories, so the cost is
 * O(n * depth) instead of O(selected_dirs * n). When two selected
 * directories both contain an entry (e.g. "a" and "a/b" are both
 * selected) the one that comes first in `top_level_files` wins,
 * which keeps the behaviour of the previous nested-loop version. */
GPtrArray *
fr_archive_collect_extract_items (FrArchive *self,
                                  GPtrArray *top_level_files,
                                  GPtrArray *target_roots)
{
  GPtrArray *items;
  GHashTable *seen;
  GHashTable *dir_index;    /* top path -> index + 1 into tops  */
  GListModel *model;
  guint n;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  g_return_val_if_fail (top_level_files != NULL, NULL);
  g_return_val_if_fail (target_roots != NULL, NULL);
  g_return_val_if_fail (target_roots->len == top_level_files->len, NULL);

  items = g_ptr_array_new_with_free_func (fr_extract_item_free);
  seen = g_hash_table_new (g_str_hash, g_str_equal);
  dir_index = g_hash_table_new (g_str_hash, g_str_equal);
  model = G_LIST_MODEL (self->files);
  n = g_list_model_get_n_items (model);

  for (guint i = 0; i < top_level_files->len; i++)
    {
      FrArchiveFile *top = g_ptr_array_index (top_level_files, i);
      const gchar *top_path = fr_archive_file_get_full_path (top);
      const gchar *root = g_ptr_array_index (target_roots, i);

      if (root == NULL || top_path == NULL || top_path[0] == '\0')
        continue;

      if (g_hash_table_add (seen, (gpointer) top_path))
        g_ptr_array_add (items, fr_extract_item_new (top, root));

      if (fr_archive_file_get_is_directory (top) &&
          !g_hash_table_contains (dir_index, top_path))
        g_hash_table_insert (dir_index, (gpointer) top_path,
                             GUINT_TO_POINTER (i + 1));
    }

  if (g_hash_table_size (dir_index) == 0)
    goto out;

  for (guint j = 0; j < n; j++)
    {
      FrArchiveFile *entry = g_list_model_get_item (model, j);
      const gchar *entry_path = fr_archive_file_get_full_path (entry);
      guint best = 0;
      gsize best_len = 0;
      gchar *prefix;

      if (entry_path == NULL || g_hash_table_contains (seen, entry_path))
        {
          g_object_unref (entry);
          continue;
        }

      /* Try every ancestor; keep the one with the lowest index. */
      prefix = g_strdup (entry_path);
      for (gchar *slash = strchr (prefix, '/'); slash != NULL;
           slash = strchr (slash + 1, '/'))
        {
          gpointer value;

          *slash = '\0';
          value = g_hash_table_lookup (dir_index, prefix);
          *slash = '/';
          if (value != NULL &&
              (best == 0 || GPOINTER_TO_UINT (value) < best))
            {
              best = GPOINTER_TO_UINT (value);
              best_len = (gsize) (slash - prefix);
            }
        }
      g_free (prefix);

      if (best != 0)
        {
          const gchar *root = g_ptr_array_index (target_roots, best - 1);
          gchar *safe = fr_archive_file_sanitize_path (entry_path + best_len + 1);

          if (safe != NULL)
            {
              gchar *target = g_build_filename (root, safe, NULL);

              g_hash_table_add (seen, (gpointer) entry_path);
              g_ptr_array_add (items, fr_extract_item_new (entry, target));
              g_free (target);
              g_free (safe);
            }
        }
      /* Items keep only a borrowed pointer, like before: the store
       * owns the FrArchiveFile for the lifetime of the listing. */
      g_object_unref (entry);
    }

out:
  g_hash_table_destroy (dir_index);
  g_hash_table_destroy (seen);
  return items;
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */

static gboolean
looks_like_password_error (const gchar *message)
{
  gchar *lower;
  gboolean result;

  if (message == NULL)
    return FALSE;
  lower = g_utf8_casefold (message, -1);
  result = strstr (lower, "passphrase") != NULL ||
           strstr (lower, "password") != NULL ||
           strstr (lower, "encrypted") != NULL;
  g_free (lower);
  return result;
}

static void
set_libarchive_error (GError      **error,
                      struct archive *a,
                      const gchar  *fallback)
{
  const gchar *message = a != NULL ? archive_error_string (a) : NULL;

  if (message == NULL)
    message = fallback;
  if (looks_like_password_error (message))
    g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_PASSWORD_NEEDED,
                 "%s", message);
  else
    g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_CORRUPT,
                 "%s", message);
}

static gboolean
check_cancelled (GCancellable *cancellable, GError **error)
{
  if (cancellable != NULL && g_cancellable_is_cancelled (cancellable))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                   _("Operation cancelled"));
      return TRUE;
    }
  return FALSE;
}

/* Key used for every entry lookup (extract targets, excludes,
 * renames). NULL for entries whose path cannot be made safe. */
static gchar *
normalized_entry_path (const gchar *path)
{
  return fr_archive_file_sanitize_path (path);
}

/* Recursively delete a directory tree we created ourselves
 * (temporary extraction folders). Never follows symbolic links. */
static void
delete_tree (const gchar *path)
{
  GFile *file = g_file_new_for_path (path);
  GFileInfo *info;

  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                            G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                            NULL, NULL);
  if (info != NULL)
    {
      if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY &&
          !g_file_info_get_is_symlink (info))
        {
          GFileEnumerator *enumerator = g_file_enumerate_children (
            file, G_FILE_ATTRIBUTE_STANDARD_NAME,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);

          if (enumerator != NULL)
            {
              GFileInfo *child_info;

              while ((child_info = g_file_enumerator_next_file (enumerator,
                                                                NULL, NULL)) != NULL)
                {
                  gchar *child = g_build_filename (
                    path, g_file_info_get_name (child_info), NULL);
                  delete_tree (child);
                  g_free (child);
                  g_object_unref (child_info);
                }
              g_object_unref (enumerator);
            }
        }
      g_object_unref (info);
    }
  g_file_delete (file, NULL, NULL);
  g_object_unref (file);
}

/* TRUE when `path` equals `root` or lies below it. Both must be
 * absolute, normalized paths. */
static gboolean
path_is_inside (const gchar *path, const gchar *root)
{
  gsize len;

  if (path == NULL || root == NULL)
    return FALSE;
  if (g_strcmp0 (root, "/") == 0)
    return path[0] == '/';
  len = strlen (root);
  return strncmp (path, root, len) == 0 &&
         (path[len] == '\0' || path[len] == '/');
}

static gchar *
resolve_real_path (const gchar *path)
{
  gchar *resolved = realpath (path, NULL);
  gchar *copy = g_strdup (resolved);

  free (resolved);
  return copy;
}

static struct archive *
open_read_archive (const gchar  *path,
                   const gchar  *password,
                   GError      **error)
{
  struct archive *a = archive_read_new ();
  int r;

  archive_read_support_format_all (a);
  archive_read_support_filter_all (a);
  if (password != NULL && password[0] != '\0')
    archive_read_add_passphrase (a, password);

  /* 1 MiB read block instead of the customary 10 KiB: an order of
   * magnitude fewer read() calls on large archives, and the
   * decompressor sees long runs of input. */
  r = archive_read_open_filename (a, path, 1024 * 1024);
  if (r != ARCHIVE_OK)
    {
      set_libarchive_error (error, a, _("Could not open the archive"));
      archive_read_free (a);
      return NULL;
    }
  return a;
}

static void
setup_write_archive (struct archive       *a,
                     const FrFormatInfo   *format,
                     gint                  compression_level,
                     const gchar          *password)
{
  archive_write_set_format_by_name (a, format->write_format);
  if (format->write_filter != NULL)
    {
      archive_write_add_filter_by_name (a, format->write_filter);
      /* xz and zstd compress in parallel when asked to; "0" means
       * one worker per core. Other filters ignore the option (it
       * returns ARCHIVE_WARN, which is harmless here). Threaded xz
       * also writes multi-block streams, the only kind that
       * xz -T / liblzma can later decompress in parallel. */
      if (g_strcmp0 (format->write_filter, "xz") == 0 ||
          g_strcmp0 (format->write_filter, "zstd") == 0)
        archive_write_set_filter_option (a, format->write_filter,
                                         "threads", "0");
    }

  if (password != NULL && password[0] != '\0')
    {
      archive_write_set_passphrase (a, password);
      /* Best-effort encryption options; unsupported combinations
       * are simply ignored by libarchive. */
      archive_write_set_option (a, "zip", "encryption", "aes256");
      archive_write_set_option (a, "7zip", "encryption", "aes256");
    }

  if (compression_level >= 0)
    {
      gchar level[16];

      g_snprintf (level, sizeof (level), "%d", compression_level);
      archive_write_set_option (a, format->write_format,
                                "compression-level", level);
      if (format->write_filter != NULL)
        archive_write_set_option (a, format->write_filter,
                                  "compression-level", level);
    }
}

static guint64
query_file_size (GFile *file)
{
  GFileInfo *info;
  guint64 size = 0;

  info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NONE, NULL, NULL);
  if (info != NULL)
    {
      size = g_file_info_get_size (info);
      g_object_unref (info);
    }
  return size;
}

static void
report_progress (FrProgressCallback callback,
                 gpointer           user_data,
                 guint64            done,
                 guint64            total,
                 const gchar       *current_file)
{
  double fraction;

  if (callback == NULL)
    return;
  if (total > 0)
    fraction = CLAMP ((double) done / (double) total, 0.0, 1.0);
  else
    fraction = -1.0;    /* indeterminate: the UI pulses the bar */
  callback (fraction, current_file, user_data);
}

/* ------------------------------------------------------------------ */
/* GObject boilerplate                                                */

static void
fr_archive_get_property (GObject    *object,
                         guint       prop_id,
                         GValue     *value,
                         GParamSpec *pspec)
{
  FrArchive *self = FR_ARCHIVE (object);

  switch (prop_id)
    {
    case PROP_FILE:
      g_value_set_object (value, self->file);
      break;
    case PROP_FILES:
      g_value_set_object (value, self->files);
      break;
    case PROP_FORMAT_NAME:
      g_value_set_string (value, self->format_name);
      break;
    case PROP_ENCRYPTED:
      g_value_set_boolean (value, self->encrypted);
      break;
    case PROP_WRITABLE:
      g_value_set_boolean (value, self->writable);
      break;
    case PROP_FILE_COUNT:
      g_value_set_uint (value, self->file_count);
      break;
    case PROP_TOTAL_SIZE:
      g_value_set_uint64 (value, self->total_size);
      break;
    case PROP_ARCHIVE_SIZE:
      g_value_set_uint64 (value, self->archive_size);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
fr_archive_set_property (GObject      *object,
                         guint         prop_id,
                         const GValue *value,
                         GParamSpec   *pspec)
{
  FrArchive *self = FR_ARCHIVE (object);

  switch (prop_id)
    {
    case PROP_FILE:
      fr_archive_set_file (self, g_value_get_object (value));
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
fr_archive_finalize (GObject *object)
{
  FrArchive *self = FR_ARCHIVE (object);

  g_clear_object (&self->file);
  g_clear_object (&self->files);
  g_free (self->format_name);
  g_free (self->format_id);
  g_free (self->password);
  g_free (self->comment);

  G_OBJECT_CLASS (fr_archive_parent_class)->finalize (object);
}

static void
fr_archive_class_init (FrArchiveClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = fr_archive_get_property;
  object_class->set_property = fr_archive_set_property;
  object_class->finalize = fr_archive_finalize;

  properties[PROP_FILE] =
    g_param_spec_object ("file", "File", "The archive file",
                         G_TYPE_FILE,
                         G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
  properties[PROP_FILES] =
    g_param_spec_object ("files", "Files",
                         "Store of FrArchiveFile entries",
                         G_TYPE_LIST_STORE,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_FORMAT_NAME] =
    g_param_spec_string ("format-name", "Format name",
                         "Human readable archive format",
                         NULL, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_ENCRYPTED] =
    g_param_spec_boolean ("encrypted", "Encrypted",
                          "Whether the archive is encrypted",
                          FALSE, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_WRITABLE] =
    g_param_spec_boolean ("writable", "Writable",
                          "Whether the format can be written",
                          FALSE, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_FILE_COUNT] =
    g_param_spec_uint ("file-count", "File count",
                       "Number of entries",
                       0, G_MAXUINT, 0,
                       G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_TOTAL_SIZE] =
    g_param_spec_uint64 ("total-size", "Total size",
                         "Sum of uncompressed sizes",
                         0, G_MAXUINT64, 0,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  properties[PROP_ARCHIVE_SIZE] =
    g_param_spec_uint64 ("archive-size", "Archive size",
                         "Size of the archive file on disk",
                         0, G_MAXUINT64, 0,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

  g_object_class_install_properties (object_class, N_PROPS, properties);
}

static void
fr_archive_init (FrArchive *self)
{
  self->files = g_list_store_new (FR_TYPE_ARCHIVE_FILE);
  self->compression_level = -1;
}

FrArchive *
fr_archive_new (void)
{
  return g_object_new (FR_TYPE_ARCHIVE, NULL);
}

GFile *
fr_archive_get_file (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  return self->file;
}

void
fr_archive_set_file (FrArchive *self, GFile *file)
{
  g_return_if_fail (FR_IS_ARCHIVE (self));

  if (g_set_object (&self->file, file))
    {
      g_free (self->format_id);
      self->format_id = NULL;
      self->comment_loaded = FALSE;
      if (file != NULL)
        {
          gchar *name = g_file_get_basename (file);
          const FrFormatInfo *info =
            fr_archive_format_info_by_filename (name);

          if (info != NULL)
            self->format_id = g_strdup (info->id);
          g_free (name);
        }
      g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_FILE]);
    }
}

GListStore *
fr_archive_get_files (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  return self->files;
}

const gchar *
fr_archive_get_format_name (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  return self->format_name;
}

gboolean
fr_archive_get_encrypted (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  return self->encrypted;
}

gboolean
fr_archive_get_writable (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  return self->writable;
}

guint
fr_archive_get_file_count (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), 0);
  return self->file_count;
}

guint64
fr_archive_get_total_size (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), 0);
  return self->total_size;
}

guint64
fr_archive_get_archive_size (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), 0);
  return self->archive_size;
}

/* ------------------------------------------------------------------ */
/* Archive comment                                                    */
/*                                                                    */
/* libarchive has no public API for the ZIP archive comment, so it   */
/* is read directly from the end-of-central-directory record at the  */
/* end of the file. Other formats have no archive-level comment.     */

static gchar *
sanitize_comment (const gchar *raw)
{
  GString *out = g_string_new (NULL);
  const gchar *p = raw;

  while (*p != '\0')
    {
      glong c = g_utf8_get_char_validated (p, -1);
      if (c == -1)
        break;
      if (c == -2)
        {
          g_string_append_c (out, '?');
          p++;
          continue;
        }
      if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f)
        g_string_append_c (out, ' ');
      else
        g_string_append_unichar (out, (gunichar) c);
      p = g_utf8_find_next_char (p, NULL);
    }
  return g_string_free (out, FALSE);
}

static gchar *
read_zip_comment (GFile *file)
{
  GFileInputStream *stream;
  GFileInfo *info;
  goffset size;
  gsize tail_size;
  guint8 *buffer = NULL;
  gsize read = 0;
  gchar *comment = NULL;

  info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NONE, NULL, NULL);
  if (info == NULL)
    return NULL;
  size = (goffset) g_file_info_get_size (info);
  g_object_unref (info);
  if (size < 22)
    return NULL;

  tail_size = (gsize) MIN (size, 22 + 65535);
  buffer = g_new (guint8, tail_size);

  stream = g_file_read (file, NULL, NULL);
  if (stream == NULL)
    {
      g_free (buffer);
      return NULL;
    }
  if (!g_seekable_seek (G_SEEKABLE (stream), size - (goffset) tail_size,
                        G_SEEK_SET, NULL, NULL))
    {
      g_object_unref (stream);
      g_free (buffer);
      return NULL;
    }
  while (read < tail_size)
    {
      gssize n = g_input_stream_read (G_INPUT_STREAM (stream),
                                      buffer + read, tail_size - read,
                                      NULL, NULL);
      if (n <= 0)
        break;
      read += (gsize) n;
    }
  g_object_unref (stream);

  if (read >= 22)
    {
      gsize i;
      for (i = read - 22;; i--)
        {
          if (buffer[i] == 0x50 && buffer[i + 1] == 0x4b &&
              buffer[i + 2] == 0x05 && buffer[i + 3] == 0x06)
            {
              /* The two bytes are combined by hand in little-endian
               * order already; no GUINT16_FROM_LE() on top of that
               * (it would swap again on big-endian hosts). */
              guint16 clen = (guint16) (buffer[i + 20] |
                                        (buffer[i + 21] << 8));
              if (i + 22 + clen == read && clen > 0)
                {
                  gchar *raw = g_strndup ((const gchar *) buffer + i + 22,
                                          clen);
                  comment = sanitize_comment (raw);
                  g_free (raw);
                }
              break;
            }
          if (i == 0)
            break;
        }
    }
  g_free (buffer);
  return comment;
}

const gchar *
fr_archive_get_comment (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);

  if (!self->comment_loaded)
    {
      self->comment_loaded = TRUE;
      g_free (self->comment);
      self->comment = NULL;
      if (self->file != NULL)
        self->comment = read_zip_comment (self->file);
    }
  return self->comment;
}

const gchar *
fr_archive_get_password (FrArchive *self)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  return self->password;
}

void
fr_archive_set_password (FrArchive *self, const gchar *password)
{
  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_free (self->password);
  self->password = g_strdup (password);
}

const FrFormatInfo *
fr_archive_get_writable_format (FrArchive *self)
{
  const FrFormatInfo *info;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), NULL);
  info = fr_archive_format_info_by_id (self->format_id);
  if (info != NULL && info->writable)
    return info;
  return NULL;
}

static void
fr_archive_refresh_totals (FrArchive *self)
{
  guint i, n = g_list_model_get_n_items (G_LIST_MODEL (self->files));
  guint64 total = 0;

  for (i = 0; i < n; i++)
    {
      FrArchiveFile *file =
        FR_ARCHIVE_FILE (g_list_model_get_item (G_LIST_MODEL (self->files), i));

      if (!fr_archive_file_get_is_directory (file))
        total += fr_archive_file_get_size (file);
      g_object_unref (file);
    }

  self->file_count = n;
  self->total_size = total;
  self->archive_size = self->file != NULL ? query_file_size (self->file) : 0;

  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_FILES]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_FILE_COUNT]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_TOTAL_SIZE]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_ARCHIVE_SIZE]);
}

/* ------------------------------------------------------------------ */
/* Load                                                               */

typedef struct
{
  GList   *files;
  gchar   *format_name;
  gboolean encrypted;
} LoadResult;

static void
load_result_free (gpointer data)
{
  LoadResult *result = data;

  if (result == NULL)
    return;
  g_list_free_full (result->files, g_object_unref);
  g_free (result->format_name);
  g_free (result);
}

static GList *
load_archive_sync (const gchar  *path,
                   const gchar  *password,
                   GCancellable *cancellable,
                   gchar       **out_format_name,
                   gboolean     *out_encrypted,
                   GError      **error)
{
  struct archive *a;
  struct archive_entry *entry;
  GList *files = NULL;
  GHashTable *seen;
  GList *synthesized = NULL;
  gboolean encrypted = FALSE;
  guint skipped = 0;
  int r;

  a = open_read_archive (path, password, error);
  if (a == NULL)
    return NULL;

  seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const gchar *pathname = archive_entry_pathname_utf8 (entry);
      mode_t filetype;
      gboolean is_dir, is_link;
      FrArchiveFile *file;
      gchar *key;

      if (check_cancelled (cancellable, error))
        {
          g_list_free_full (files, g_object_unref);
          g_hash_table_destroy (seen);
          archive_read_free (a);
          return NULL;
        }
      if (pathname == NULL)
        pathname = archive_entry_pathname (entry);
      if (pathname == NULL || pathname[0] == '\0')
        continue;

      /* Per-entry flag: archive_read_has_encrypted_entries() only
       * knows the answer once headers have been read, so asking it
       * right after opening (as before) always said "no". */
      if (archive_entry_is_encrypted (entry))
        encrypted = TRUE;

      /* Entries that try to escape the extraction folder
       * ("../../etc/passwd") are not shown at all: they could
       * never be extracted safely. */
      key = normalized_entry_path (pathname);
      if (key == NULL)
        {
          skipped++;
          continue;
        }
      if (g_hash_table_contains (seen, key))
        {
          /* Duplicate paths (ZIP allows them): keep the first
           * occurrence, which is the one the extractor matches. */
          g_free (key);
          continue;
        }

      filetype = archive_entry_filetype (entry);
      is_dir = (filetype == AE_IFDIR);
      is_link = (filetype == AE_IFLNK);

      file = fr_archive_file_new (
        key,
        is_dir ? 0 : (guint64) archive_entry_size (entry),
        0,
        (gint64) archive_entry_mtime (entry),
        is_dir,
        is_link,
        is_link ? archive_entry_symlink_utf8 (entry) :
                 archive_entry_hardlink_utf8 (entry),
        (guint) archive_entry_mode (entry),
        archive_entry_uname_utf8 (entry),
        archive_entry_gname_utf8 (entry));
      files = g_list_prepend (files, file);
      g_hash_table_add (seen, key);
    }

  if (r != ARCHIVE_EOF)
    {
      set_libarchive_error (error, a, _("The archive is damaged"));
      g_list_free_full (files, g_object_unref);
      g_hash_table_destroy (seen);
      archive_read_free (a);
      return NULL;
    }

  if (skipped > 0)
    g_warning ("%s: skipped %u entries with unsafe paths", path, skipped);

  if (archive_read_has_encrypted_entries (a) == 1)
    encrypted = TRUE;
  if (out_encrypted != NULL)
    *out_encrypted = encrypted;

  if (out_format_name != NULL)
    {
      const gchar *name = archive_format_name (a);

      *out_format_name = g_strdup (name != NULL ? name : "");
    }

  archive_read_free (a);

  /* Synthesize directory entries for archives that do not contain
   * explicit ones (common for ZIP files created on Windows). */
  for (GList *l = files; l != NULL; l = l->next)
    {
      FrArchiveFile *file = l->data;
      gchar *dir_path = fr_archive_file_get_parent_path (file);

      while (dir_path != NULL && dir_path[0] != '\0')
        {
          if (g_hash_table_contains (seen, dir_path))
            break;
          synthesized = g_list_prepend (
            synthesized,
            fr_archive_file_new (dir_path, 0, 0,
                                 fr_archive_file_get_modified (file),
                                 TRUE, FALSE, NULL, 0040755, NULL, NULL));
          g_hash_table_add (seen, g_strdup (dir_path));

          gchar *parent = g_strrstr (dir_path, "/");
          if (parent == NULL)
            {
              g_free (dir_path);
              dir_path = NULL;
            }
          else
            {
              gchar *next = g_strndup (dir_path, parent - dir_path);
              g_free (dir_path);
              dir_path = next;
            }
        }
      g_free (dir_path);
    }

  files = g_list_concat (synthesized, files);
  g_hash_table_destroy (seen);

  return files;
}

typedef struct
{
  gchar        *path;
  gchar        *password;
  GCancellable *cancellable;
} LoadTaskData;

static void
load_task_data_free (gpointer data)
{
  LoadTaskData *task_data = data;

  g_free (task_data->path);
  g_free (task_data->password);
  g_clear_object (&task_data->cancellable);
  g_free (task_data);
}

static void
load_thread_func (GTask        *task,
                  gpointer      source_object,
                  gpointer      task_data,
                  GCancellable *cancellable)
{
  LoadTaskData *data = task_data;
  LoadResult *result = g_new0 (LoadResult, 1);
  GError *error = NULL;

  (void) source_object;

  result->files = load_archive_sync (data->path, data->password,
                                     cancellable,
                                     &result->format_name,
                                     &result->encrypted,
                                     &error);
  if (error != NULL)
    {
      load_result_free (result);
      g_task_return_error (task, error);
      return;
    }
  g_task_return_pointer (task, result, load_result_free);
}

void
fr_archive_load_async (FrArchive         *self,
                       const gchar       *password,
                       GCancellable      *cancellable,
                       GAsyncReadyCallback callback,
                       gpointer           user_data)
{
  LoadTaskData *data;
  GTask *task;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);

  if (password != NULL)
    fr_archive_set_password (self, password);

  data = g_new0 (LoadTaskData, 1);
  data->path = g_file_get_path (self->file);
  data->password = g_strdup (self->password);
  data->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, data, load_task_data_free);
  g_task_run_in_thread (task, load_thread_func);
  g_object_unref (task);
}

gboolean
fr_archive_load_finish (FrArchive    *self,
                        GAsyncResult *result,
                        GError      **error)
{
  LoadResult *load_result;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  load_result = g_task_propagate_pointer (G_TASK (result), error);
  if (load_result == NULL)
    return FALSE;

  /* Installing the entries must happen here, on the main thread,
   * never in the worker. */
  /* One splice instead of one append per entry: every append emits
   * items-changed, and each signal walks the filter → sort → flatten
   * → selection → column view chain, which makes loading large
   * archives quadratic in the number of entries. */
  {
    guint count = g_list_length (load_result->files);
    GPtrArray *batch = g_ptr_array_new_full (count, NULL);

    for (GList *l = load_result->files; l != NULL; l = l->next)
      g_ptr_array_add (batch, l->data);
    g_list_store_splice (self->files, 0,
                         g_list_model_get_n_items (G_LIST_MODEL (self->files)),
                         batch->pdata, batch->len);
    g_ptr_array_unref (batch);
  }

  g_free (self->format_name);
  self->format_name = g_strdup (load_result->format_name);
  if (self->format_name == NULL || self->format_name[0] == '\0')
    {
      g_free (self->format_name);
      self->format_name = self->file != NULL ? g_file_get_basename (self->file)
                                             : g_strdup ("");
    }
  self->encrypted = load_result->encrypted;
  self->writable = fr_archive_get_writable_format (self) != NULL;

  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_FORMAT_NAME]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_ENCRYPTED]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_WRITABLE]);

  fr_archive_refresh_totals (self);

  load_result->files = NULL;
  load_result_free (load_result);
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Create                                                             */

typedef struct
{
  GFile            *destination;
  FrArchiveOptions *options;
} CreateTaskData;

static void
create_task_data_free (gpointer data)
{
  CreateTaskData *task_data = data;

  g_clear_object (&task_data->destination);
  fr_archive_options_free (task_data->options);
  g_free (task_data);
}

static gboolean
create_archive_sync (const gchar          *path,
                     const FrArchiveOptions *options,
                     GError              **error)
{
  const FrFormatInfo *format =
    fr_archive_format_info_by_id (options->format_id);
  struct archive *a;
  int r;

  if (format == NULL || !format->writable)
    {
      g_set_error (error, FR_ARCHIVE_ERROR,
                   FR_ARCHIVE_ERROR_UNSUPPORTED_FORMAT,
                   _("This archive format can only be read"));
      return FALSE;
    }

  a = archive_write_new ();
  setup_write_archive (a, format, options->compression_level,
                       options->password);
  r = archive_write_open_filename (a, path);
  if (r != ARCHIVE_OK)
    {
      set_libarchive_error (error, a, _("Could not create the archive"));
      archive_write_free (a);
      return FALSE;
    }
  r = archive_write_close (a);
  if (r != ARCHIVE_OK)
    {
      set_libarchive_error (error, a, _("Could not create the archive"));
      archive_write_free (a);
      return FALSE;
    }
  archive_write_free (a);
  return TRUE;
}

static void
create_thread_func (GTask        *task,
                    gpointer      source_object,
                    gpointer      task_data,
                    GCancellable *cancellable)
{
  CreateTaskData *data = task_data;
  gchar *path = g_file_get_path (data->destination);
  GError *error = NULL;
  gboolean ok;

  (void) source_object;

  if (check_cancelled (cancellable, &error))
    {
      g_free (path);
      g_task_return_error (task, error);
      return;
    }

  ok = create_archive_sync (path, data->options, &error);
  g_free (path);
  if (!ok)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

void
fr_archive_create_async (FrArchive          *self,
                         GFile              *destination,
                         FrArchiveOptions   *options,
                         GCancellable       *cancellable,
                         GAsyncReadyCallback callback,
                         gpointer            user_data)
{
  CreateTaskData *data;
  GTask *task;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (G_IS_FILE (destination));
  g_return_if_fail (options != NULL);

  data = g_new0 (CreateTaskData, 1);
  data->destination = g_object_ref (destination);
  data->options = fr_archive_options_copy (options);

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, data, create_task_data_free);
  g_task_run_in_thread (task, create_thread_func);
  g_object_unref (task);
}

gboolean
fr_archive_create_finish (FrArchive    *self,
                          GAsyncResult *result,
                          GError      **error)
{
  CreateTaskData *data;
  const FrFormatInfo *format;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  if (!g_task_propagate_boolean (G_TASK (result), error))
    return FALSE;

  data = g_task_get_task_data (G_TASK (result));
  format = fr_archive_format_info_by_id (data->options->format_id);

  fr_archive_set_file (self, data->destination);
  fr_archive_set_password (self, data->options->password);
  /* The format was chosen explicitly; do not depend on the
   * extension guess made by fr_archive_set_file(). */
  g_free (self->format_id);
  self->format_id = g_strdup (format != NULL ? format->id : NULL);
  self->compression_level = data->options->compression_level;
  self->encrypted = data->options->password != NULL &&
                    data->options->password[0] != '\0';
  self->writable = format != NULL && format->writable;

  g_free (self->format_name);
  self->format_name = g_strdup (format != NULL ? format->label : "");

  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_FORMAT_NAME]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_ENCRYPTED]);
  g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_WRITABLE]);

  g_list_store_remove_all (self->files);
  fr_archive_refresh_totals (self);
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Extract                                                            */

typedef struct
{
  GPtrArray        *items;      /* owned copies of FrExtractItem     */
  gchar            *path;
  gchar            *password;
  gchar            *destination;
  GCancellable     *cancellable;
  FrProgressCallback progress_callback;
  gpointer          progress_data;
} ExtractTaskData;

static GPtrArray *
copy_extract_items (GPtrArray *items)
{
  GPtrArray *copy = g_ptr_array_new_with_free_func (fr_extract_item_free);

  for (guint i = 0; i < items->len; i++)
    {
      FrExtractItem *item = g_ptr_array_index (items, i);
      g_ptr_array_add (copy, fr_extract_item_new (item->file,
                                                  item->target_path));
    }
  return copy;
}

static void
extract_task_data_free (gpointer data)
{
  ExtractTaskData *task_data = data;

  if (task_data->items != NULL)
    g_ptr_array_free (task_data->items, TRUE);
  g_free (task_data->path);
  g_free (task_data->password);
  g_free (task_data->destination);
  g_clear_object (&task_data->cancellable);
  g_free (task_data);
}

/* Containment state shared by all entries of one extraction. */
typedef struct
{
  gchar *root_lexical;   /* g_canonicalize_filename() of the root   */
  gchar *root_real;      /* realpath() of the root                   */
} ExtractRoot;

static gboolean
extract_root_init (ExtractRoot  *root,
                   const gchar  *destination,
                   GError      **error)
{
  if (destination == NULL || destination[0] == '\0' ||
      !g_path_is_absolute (destination))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("The destination folder is not valid"));
      return FALSE;
    }
  if (g_mkdir_with_parents (destination, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not create the folder “%s”: %s"),
                   destination, g_strerror (errno));
      return FALSE;
    }
  root->root_lexical = g_canonicalize_filename (destination, NULL);
  root->root_real = resolve_real_path (destination);
  if (root->root_real == NULL)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not create the folder “%s”: %s"),
                   destination, g_strerror (errno));
      g_free (root->root_lexical);
      root->root_lexical = NULL;
      return FALSE;
    }
  return TRUE;
}

static void
extract_root_clear (ExtractRoot *root)
{
  g_free (root->root_lexical);
  g_free (root->root_real);
}

static void
set_escape_error (GError **error, const gchar *entry)
{
  g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_CORRUPT,
               _("Refusing to extract “%s”: it would be written outside "
                 "of the destination folder"), entry);
}

/* Validate one target path and create its parent folder.
 *
 * Two independent checks: the *lexical* one rejects targets that
 * do not start with the destination (e.g. "../" tricks that
 * slipped past the UI), the *physical* one resolves the parent
 * folder with realpath() and rejects it if it is not below the
 * real destination — that is what stops the classic attack where
 * the archive first ships a symlink "x -> /home/victim" and then
 * a file "x/.bashrc".
 *
 * Returns the canonical target (to be freed) or NULL. */
static gchar *
prepare_target (const ExtractRoot *root,
                const gchar       *target,
                const gchar       *entry,
                GError           **error)
{
  gchar *canonical, *parent, *real_parent;

  canonical = g_canonicalize_filename (target, root->root_lexical);
  if (!path_is_inside (canonical, root->root_lexical) ||
      g_strcmp0 (canonical, root->root_lexical) == 0)
    {
      set_escape_error (error, entry);
      g_free (canonical);
      return NULL;
    }

  parent = g_path_get_dirname (canonical);
  if (g_mkdir_with_parents (parent, 0755) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not create the folder “%s”: %s"),
                   parent, g_strerror (errno));
      g_free (parent);
      g_free (canonical);
      return NULL;
    }
  real_parent = resolve_real_path (parent);
  g_free (parent);
  if (real_parent == NULL || !path_is_inside (real_parent, root->root_real))
    {
      set_escape_error (error, entry);
      g_free (real_parent);
      g_free (canonical);
      return NULL;
    }
  g_free (real_parent);
  return canonical;
}

/* If something already sits at `target` and it is a symlink, remove
 * it: a regular file must never be written *through* a link. */
static gboolean
remove_existing_symlink (const gchar *target, GError **error)
{
  struct stat st;

  if (lstat (target, &st) != 0)
    return TRUE;            /* nothing there, fine */
  if (S_ISLNK (st.st_mode) && g_unlink (target) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not replace “%s”: %s"),
                   target, g_strerror (errno));
      return FALSE;
    }
  return TRUE;
}

static void
restore_mtime (const gchar *target, struct archive_entry *entry)
{
  struct timespec times[2];

  if (!archive_entry_mtime_is_set (entry) || archive_entry_mtime (entry) == 0)
    return;
  times[0].tv_sec = archive_entry_mtime (entry);
  times[0].tv_nsec = 0;
  times[1] = times[0];
  /* AT_SYMLINK_NOFOLLOW: the mtime of a link entry must be applied
   * to the link itself, never to whatever it points at. */
  utimensat (AT_FDCWD, target, times, AT_SYMLINK_NOFOLLOW);
}

/* --- Large-file write path ---------------------------------------
 *
 * Preallocation: files of PREALLOC_MIN_SIZE and more are reserved in
 * one go so the file system can hand out contiguous extents instead
 * of growing the file 64 KiB at a time (less fragmentation, fewer
 * metadata updates; ~10-20 % on ext4/xfs for multi-GiB entries).
 *
 * Trust: ZIP and 7z headers can claim any size, and reserving it
 * blindly would let a crafted archive eat the disk. So the declared
 * size is only used when it passes a sanity check against the size
 * of the archive itself (PREALLOC_MAX_RATIO; DEFLATE tops out at
 * ~1032:1, anything above that is either a zero-filled image, which
 * loses nothing by skipping the hint, or a lie). The reservation is
 * made with FALLOC_FL_KEEP_SIZE and trimmed back to the bytes really
 * written before close, so a short entry never leaves a bloated file,
 * and every failure of the hint (EOPNOTSUPP on FAT/overlayfs/older
 * tmpfs, ENOSPC, EINTR, ...) is ignored: it is an optimisation only.
 *
 * Page cache: extracting a multi-GiB archive would otherwise push
 * everything else out of memory. Files of DROP_CACHE_MIN_SIZE and
 * more are written in a drop-behind fashion: once a window of
 * DROP_CACHE_WINDOW bytes is complete its writeback is started
 * (sync_file_range, non-blocking) and the *previous* window, whose
 * writeback has had a whole window's worth of time to finish, is
 * released with POSIX_FADV_DONTNEED. Pages that are still dirty are
 * simply kept by the kernel, so this never blocks the extraction
 * and never loses data. */
#define PREALLOC_MIN_SIZE    (1ULL << 20)          /* 1 MiB  */
#define PREALLOC_MAX_RATIO   1024ULL
#define DROP_CACHE_MIN_SIZE  (16ULL << 20)         /* 16 MiB */
#define DROP_CACHE_WINDOW    (8ULL << 20)          /* 8 MiB  */

/* Upper bound for a trustworthy declared size, from the size of the
 * archive file. 0 disables preallocation (archive size unknown). */
static guint64
prealloc_limit_for_archive (const gchar *archive_path)
{
  struct stat st;

  if (archive_path == NULL || stat (archive_path, &st) != 0 ||
      !S_ISREG (st.st_mode) || st.st_size <= 0)
    return 0;
  if ((guint64) st.st_size > G_MAXUINT64 / PREALLOC_MAX_RATIO)
    return G_MAXUINT64;
  return (guint64) st.st_size * PREALLOC_MAX_RATIO;
}

/* Reserve `size` bytes for fd without changing its length.
 * Returns TRUE when a reservation was actually made. */
static gboolean
preallocate_file (int fd, guint64 size, guint64 limit)
{
  if (size < PREALLOC_MIN_SIZE || limit == 0 || size > limit)
    return FALSE;
  if (size > (guint64) G_MAXSSIZE)
    return FALSE;
#if defined(__linux__) && defined(FALLOC_FL_KEEP_SIZE)
  {
    int r;

    do
      r = fallocate (fd, FALLOC_FL_KEEP_SIZE, 0, (off_t) size);
    while (r != 0 && errno == EINTR);
    return r == 0;
  }
#elif defined(_POSIX_VERSION) && !defined(__APPLE__)
  /* posix_fallocate() changes the file length, which the trim after
   * the write loop undoes; on glibc/Linux it would also emulate the
   * call by writing zeros on file systems without support, which is
   * why the Linux branch above uses fallocate(2) directly. */
  return posix_fallocate (fd, 0, (off_t) size) == 0;
#else
  (void) fd;
  return FALSE;
#endif
}

/* Kick off writeback of [offset, offset+len) without waiting. */
static inline void
start_writeback (int fd, guint64 offset, guint64 len)
{
#if defined(__linux__) && defined(SYNC_FILE_RANGE_WRITE)
  sync_file_range (fd, (off64_t) offset, (off64_t) len, SYNC_FILE_RANGE_WRITE);
#else
  (void) fd; (void) offset; (void) len;
#endif
}

/* Let the kernel reclaim the (clean) pages of [offset, offset+len);
 * len == 0 means "to the end of the file". */
static inline void
drop_cache (int fd, guint64 offset, guint64 len)
{
#ifdef POSIX_FADV_DONTNEED
  posix_fadvise (fd, (off_t) offset, (off_t) len, POSIX_FADV_DONTNEED);
#else
  (void) fd; (void) offset; (void) len;
#endif
}

static gboolean
write_entry_data (struct archive     *a,
                  struct archive_entry *entry,
                  const gchar        *target,
                  const gchar        *key,
                  guint64             prealloc_limit,
                  GCancellable       *cancellable,
                  FrProgressCallback  progress_callback,
                  gpointer            progress_data,
                  guint64             done_before,
                  guint64             total,
                  guint64            *entry_done,
                  GError            **error)
{
  mode_t perm = archive_entry_perm (entry) & 0777;
  const void *block;
  size_t size;
  la_int64_t offset;
  la_int64_t position = 0;
  guint64 declared = 0;
  gboolean preallocated = FALSE;
  gboolean drop_behind = FALSE;
  guint64 window_start = 0;          /* first byte of the window being filled */
  guint64 prev_window_start = 0;     /* ... and of the one before it          */
  gboolean have_prev_window = FALSE;
  int fd, r;

  if (!remove_existing_symlink (target, error))
    return FALSE;

  /* O_NOFOLLOW: never follow a link planted at the final path. */
  fd = open (target, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC,
             0644);
  if (fd < 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not write “%s”: %s"), target, g_strerror (errno));
      return FALSE;
    }

  if (archive_entry_size_is_set (entry) && archive_entry_size (entry) > 0)
    {
      declared = (guint64) archive_entry_size (entry);
      /* Sparse entries are left to the hole-preserving path below:
       * reserving their full extent would allocate the holes. */
      if (archive_entry_sparse_count (entry) == 0)
        preallocated = preallocate_file (fd, declared, prealloc_limit);
      drop_behind = declared >= DROP_CACHE_MIN_SIZE;
    }

  /* archive_read_data_block() hands out libarchive's own buffer, so
   * the data is decompressed once and written straight from there;
   * archive_read_data() copied every block a second time. Blocks
   * come with an offset: gaps are holes of sparse entries. */
  while ((r = archive_read_data_block (a, &block, &size, &offset))
         == ARCHIVE_OK)
    {
      const char *p = block;

      if (check_cancelled (cancellable, error))
        {
          close (fd);
          return FALSE;
        }
      if (offset > position)
        {
          if (lseek (fd, (off_t) offset, SEEK_SET) < 0)
            {
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                           _("Could not write “%s”: %s"),
                           target, g_strerror (errno));
              close (fd);
              return FALSE;
            }
          position = offset;
        }
      while (size > 0)
        {
          ssize_t written = write (fd, p, size);

          if (written < 0)
            {
              if (errno == EINTR)
                continue;
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                           _("Could not write “%s”: %s"),
                           target, g_strerror (errno));
              close (fd);
              return FALSE;
            }
          p += written;
          size -= (size_t) written;
          position += written;
          *entry_done += (guint64) written;
        }
      report_progress (progress_callback, progress_data,
                       done_before + *entry_done, total, key);

      if (drop_behind &&
          (guint64) position - window_start >= DROP_CACHE_WINDOW)
        {
          /* Current window complete: start writing it back, free the
           * one before it (whose writeback was started a window ago). */
          start_writeback (fd, window_start, (guint64) position - window_start);
          if (have_prev_window)
            drop_cache (fd, prev_window_start, window_start - prev_window_start);
          prev_window_start = window_start;
          have_prev_window = TRUE;
          window_start = (guint64) position;
        }
    }

  if (r != ARCHIVE_EOF)
    {
      close (fd);
      set_libarchive_error (error, a, _("Error while extracting the archive"));
      return FALSE;
    }

  /* A sparse entry (GNU/pax tar) may end with a hole: extend the
   * file to its declared size so the tail reads back as zeros. Only
   * done for entries that actually carry a sparse map; for every
   * other format the file stays as long as the data delivered, so a
   * lying ZIP header cannot create a terabyte-sized sparse file. */
  if (archive_entry_sparse_count (entry) > 0 && declared > (guint64) position)
    {
      if (ftruncate (fd, (off_t) declared) != 0)
        {
          g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                       _("Could not write “%s”: %s"), target, g_strerror (errno));
          close (fd);
          return FALSE;
        }
    }
  else if (preallocated && declared != (guint64) position)
    {
      /* The entry was shorter (or longer) than announced: give the
       * unused reservation back. Best effort, the data is complete. */
      if (ftruncate (fd, (off_t) position) != 0)
        { /* nothing to do: the bytes on disk are already right */ }
    }

  if (drop_behind)
    {
      start_writeback (fd, window_start, (guint64) position - window_start);
      drop_cache (fd, 0, 0);
    }

  /* Permissions from the archive, minus set-id/sticky bits; an
   * entry with no permission bits at all still gets a usable file. */
  if (perm == 0)
    perm = 0644;
  fchmod (fd, perm);

  if (close (fd) != 0)
    {
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                   _("Could not write “%s”: %s"), target, g_strerror (errno));
      return FALSE;
    }
  return TRUE;
}

static gboolean
extract_items_sync (const gchar      *archive_path,
                    const gchar      *password,
                    const gchar      *destination,
                    GPtrArray        *items,
                    GCancellable     *cancellable,
                    FrProgressCallback progress_callback,
                    gpointer          progress_data,
                    GError          **error)
{
  struct archive *a = NULL;
  struct archive_entry *entry;
  GHashTable *targets;      /* key -> target path, consumed as we go */
  GHashTable *by_path;      /* key -> FrExtractItem, for hard links  */
  ExtractRoot root = { NULL, NULL };
  guint64 total = 0, done = 0;
  guint64 prealloc_limit;
  gchar *key = NULL, *target = NULL;
  gboolean ok = FALSE;
  int r;

  if (!extract_root_init (&root, destination, error))
    return FALSE;

  targets = g_hash_table_new (g_str_hash, g_str_equal);
  by_path = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0; i < items->len; i++)
    {
      FrExtractItem *item = g_ptr_array_index (items, i);

      if (item->target_path == NULL)
        continue;
      g_hash_table_insert (targets,
                           (gpointer) fr_archive_file_get_full_path (item->file),
                           item->target_path);
      g_hash_table_insert (by_path,
                           (gpointer) fr_archive_file_get_full_path (item->file),
                           item);
      if (!fr_archive_file_get_is_directory (item->file))
        total += fr_archive_file_get_size (item->file);
    }

  prealloc_limit = prealloc_limit_for_archive (archive_path);
  a = open_read_archive (archive_path, password, error);
  if (a == NULL)
    goto out;

  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      const gchar *pathname = archive_entry_pathname_utf8 (entry);
      const gchar *target_path;
      const gchar *hardlink;
      mode_t filetype;
      guint64 entry_done = 0;

      if (check_cancelled (cancellable, error))
        goto out;

      if (pathname == NULL)
        pathname = archive_entry_pathname (entry);
      key = normalized_entry_path (pathname);
      if (key == NULL)
        continue;
      target_path = g_hash_table_lookup (targets, key);
      if (target_path == NULL)
        {
          g_clear_pointer (&key, g_free);
          continue;
        }
      /* Each entry is extracted once even if the archive repeats
       * the path (duplicates are hidden by the loader). */
      g_hash_table_remove (targets, key);

      target = prepare_target (&root, target_path, key, error);
      if (target == NULL)
        goto out;

      filetype = archive_entry_filetype (entry);
      hardlink = archive_entry_hardlink_utf8 (entry);
      if (hardlink == NULL)
        hardlink = archive_entry_hardlink (entry);

      if (filetype == AE_IFDIR)
        {
          gchar *real;

          if (g_mkdir_with_parents (target, 0755) != 0)
            {
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                           _("Could not create the folder “%s”: %s"),
                           target, g_strerror (errno));
              goto out;
            }
          real = resolve_real_path (target);
          if (real == NULL || !path_is_inside (real, root.root_real))
            {
              g_free (real);
              set_escape_error (error, key);
              goto out;
            }
          g_free (real);
        }
      else if (filetype == AE_IFLNK)
        {
          const gchar *link_target = archive_entry_symlink_utf8 (entry);

          if (link_target == NULL)
            link_target = archive_entry_symlink (entry);
          if (link_target == NULL || link_target[0] == '\0')
            {
              g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_CORRUPT,
                           _("Could not create link “%s”"), key);
              goto out;
            }
          /* Replace whatever is there (a file or a stale link). */
          g_unlink (target);
          if (symlink (link_target, target) != 0)
            {
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                           _("Could not create link “%s”: %s"),
                           key, g_strerror (errno));
              goto out;
            }
        }
      else if (hardlink != NULL && archive_entry_size (entry) == 0)
        {
          /* tar hard links carry no data: link to the already
           * extracted original, which must be part of this run. */
          gchar *source_key = normalized_entry_path (hardlink);
          FrExtractItem *source_item = NULL;

          if (source_key != NULL)
            source_item = g_hash_table_lookup (by_path, source_key);
          g_free (source_key);

          if (source_item == NULL)
            {
              g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_CORRUPT,
                           _("“%s” is a hard link to “%s”, which is not "
                             "being extracted"), key, hardlink);
              goto out;
            }
          {
            /* The link source must live inside the destination too;
             * otherwise an archive could pull arbitrary files in. */
            gchar *source_canonical =
              g_canonicalize_filename (source_item->target_path,
                                       root.root_lexical);
            gboolean inside = path_is_inside (source_canonical,
                                              root.root_lexical);
            g_free (source_canonical);
            if (!inside)
              {
                set_escape_error (error, key);
                goto out;
              }
          }
          g_unlink (target);
          if (link (source_item->target_path, target) != 0)
            {
              g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno),
                           _("Could not create link “%s”: %s"),
                           key, g_strerror (errno));
              goto out;
            }
        }
      else if (filetype == AE_IFREG)
        {
          if (!write_entry_data (a, entry, target, key, prealloc_limit,
                                 cancellable, progress_callback, progress_data,
                                 done, total, &entry_done, error))
            goto out;
        }
      else
        {
          /* Devices, FIFOs, sockets: never materialize those from
           * untrusted input. */
          g_clear_pointer (&key, g_free);
          g_clear_pointer (&target, g_free);
          continue;
        }

      restore_mtime (target, entry);

      done += entry_done;
      report_progress (progress_callback, progress_data, done, total, key);
      g_clear_pointer (&key, g_free);
      g_clear_pointer (&target, g_free);
    }

  if (r != ARCHIVE_EOF)
    {
      set_libarchive_error (error, a, _("Error while extracting the archive"));
      goto out;
    }

  report_progress (progress_callback, progress_data, total, total, NULL);
  ok = TRUE;

out:
  g_free (key);
  g_free (target);
  if (a != NULL)
    archive_read_free (a);
  g_hash_table_destroy (targets);
  g_hash_table_destroy (by_path);
  extract_root_clear (&root);
  return ok;
}

static void
extract_thread_func (GTask        *task,
                     gpointer      source_object,
                     gpointer      task_data,
                     GCancellable *cancellable)
{
  ExtractTaskData *data = task_data;
  GError *error = NULL;
  gboolean ok;

  (void) source_object;
  ok = extract_items_sync (data->path, data->password, data->destination,
                           data->items, cancellable,
                           data->progress_callback, data->progress_data,
                           &error);
  if (!ok)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

void
fr_archive_extract_async (FrArchive         *self,
                          const gchar       *destination_dir,
                          GPtrArray         *items,
                          GCancellable      *cancellable,
                          FrProgressCallback progress_callback,
                          gpointer           progress_data,
                          GAsyncReadyCallback callback,
                          gpointer           user_data)
{
  ExtractTaskData *data;
  GTask *task;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);
  g_return_if_fail (destination_dir != NULL);
  g_return_if_fail (items != NULL);

  data = g_new0 (ExtractTaskData, 1);
  data->items = copy_extract_items (items);
  data->path = g_file_get_path (self->file);
  data->password = g_strdup (self->password);
  data->destination = g_strdup (destination_dir);
  data->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;
  data->progress_callback = progress_callback;
  data->progress_data = progress_data;

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, data, extract_task_data_free);
  g_task_run_in_thread (task, extract_thread_func);
  g_object_unref (task);
}

gboolean
fr_archive_extract_finish (FrArchive    *self,
                           GAsyncResult *result,
                           GError      **error)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}

gboolean
fr_archive_extract_items_sync (FrArchive    *self,
                               const gchar  *destination_dir,
                               GPtrArray    *items,
                               GCancellable *cancellable,
                               GError      **error)
{
  gchar *path;
  gboolean ok;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (self->file != NULL, FALSE);
  g_return_val_if_fail (destination_dir != NULL, FALSE);
  g_return_val_if_fail (items != NULL, FALSE);

  path = g_file_get_path (self->file);
  ok = extract_items_sync (path, self->password, destination_dir, items,
                           cancellable, NULL, NULL, error);
  g_free (path);
  return ok;
}

gboolean
fr_archive_extract_to_temp_sync (FrArchive      *self,
                                 FrArchiveFile  *file,
                                 gchar         **out_path,
                                 GError        **error)
{
  gchar *dir, *target;
  GPtrArray *items;
  gboolean ok;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (FR_IS_ARCHIVE_FILE (file), FALSE);

  dir = g_dir_make_tmp ("archimedes-XXXXXX", error);
  if (dir == NULL)
    return FALSE;

  target = g_build_filename (dir, fr_archive_file_get_name (file), NULL);
  items = g_ptr_array_new_with_free_func (fr_extract_item_free);
  g_ptr_array_add (items, fr_extract_item_new (file, target));

  ok = fr_archive_extract_items_sync (self, dir, items, NULL, error);
  g_ptr_array_free (items, TRUE);

  if (!ok)
    {
      delete_tree (dir);
      g_free (dir);
      g_free (target);
      return FALSE;
    }
  g_free (dir);

  /* The caller gets the extracted *file*, not its temporary folder
   * (handing the folder to GtkFileLauncher opened a file manager
   * instead of the document). */
  if (out_path != NULL)
    *out_path = target;
  else
    g_free (target);
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Rewrite (add / delete / rename)                                    */

typedef struct
{
  gchar            *archive_path;
  gchar            *tmp_path;     /* set while rewriting               */
  gchar            *password;
  const FrFormatInfo *format;
  gint              compression_level;
  GHashTable       *excludes;     /* full-path -> NULL                 */
  GPtrArray        *exclude_dirs; /* folders: everything below goes    */
  GHashTable       *renames;      /* old full-path -> new full-path    */
  GPtrArray        *rename_dirs;  /* folders among the renames         */
  GList            *add_files;    /* GFile list (refs owned)           */
  gchar            *add_dest;     /* folder inside archive, "" = root  */
  GCancellable     *cancellable;
  FrProgressCallback progress_callback;
  gpointer          progress_data;
  guint64           total_bytes;
} RewriteTaskData;

static void
rewrite_task_data_free (gpointer data)
{
  RewriteTaskData *task_data = data;

  if (task_data == NULL)
    return;
  g_free (task_data->archive_path);
  g_free (task_data->tmp_path);
  g_free (task_data->password);
  g_hash_table_destroy (task_data->excludes);
  g_ptr_array_free (task_data->exclude_dirs, TRUE);
  g_hash_table_destroy (task_data->renames);
  g_ptr_array_free (task_data->rename_dirs, TRUE);
  g_list_free_full (task_data->add_files, g_object_unref);
  g_free (task_data->add_dest);
  g_clear_object (&task_data->cancellable);
  g_free (task_data);
}

static gboolean
has_dir_prefix (const gchar *key, const gchar *dir)
{
  gsize len = strlen (dir);

  return strncmp (key, dir, len) == 0 && key[len] == '/';
}

static gboolean
entry_is_excluded (RewriteTaskData *data, const gchar *key)
{
  if (g_hash_table_contains (data->excludes, key))
    return TRUE;
  for (guint i = 0; i < data->exclude_dirs->len; i++)
    if (has_dir_prefix (key, g_ptr_array_index (data->exclude_dirs, i)))
      return TRUE;
  return FALSE;
}

/* New path for `key` under the pending renames, or NULL. Renaming a
 * folder moves everything below it as well. */
static gchar *
entry_renamed_path (RewriteTaskData *data, const gchar *key)
{
  const gchar *direct = g_hash_table_lookup (data->renames, key);

  if (direct != NULL)
    return g_strdup (direct);
  for (guint i = 0; i < data->rename_dirs->len; i++)
    {
      const gchar *old_dir = g_ptr_array_index (data->rename_dirs, i);

      if (has_dir_prefix (key, old_dir))
        {
          const gchar *new_dir = g_hash_table_lookup (data->renames, old_dir);

          if (new_dir != NULL)
            return g_strconcat (new_dir, key + strlen (old_dir), NULL);
        }
    }
  return NULL;
}

/* Path inside the archive for a local file being added. */
static gchar *
archive_path_for_added_file (RewriteTaskData *data, GFile *file)
{
  gchar *basename = g_file_get_basename (file);
  gchar *archive_path;

  if (data->add_dest != NULL && data->add_dest[0] != '\0')
    archive_path = g_build_path ("/", data->add_dest, basename, NULL);
  else
    archive_path = g_strdup (basename);
  g_free (basename);
  return archive_path;
}

static guint64
local_file_total_size (GFile *file)
{
  GFileInfo *info;
  guint64 size = 0;

  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_SIZE,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                            NULL, NULL);
  if (info == NULL)
    return 0;

  if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY)
    {
      GFileEnumerator *enumerator =
        g_file_enumerate_children (file, G_FILE_ATTRIBUTE_STANDARD_NAME,
                                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                   NULL, NULL);
      if (enumerator != NULL)
        {
          GFileInfo *child_info;
          while ((child_info = g_file_enumerator_next_file (enumerator, NULL, NULL)) != NULL)
            {
              GFile *child = g_file_get_child (file,
                                               g_file_info_get_name (child_info));
              size += local_file_total_size (child);
              g_object_unref (child);
              g_object_unref (child_info);
            }
          g_object_unref (enumerator);
        }
    }
  else if (g_file_info_get_file_type (info) == G_FILE_TYPE_REGULAR)
    {
      size = g_file_info_get_size (info);
    }

  g_object_unref (info);
  return size;
}

static gboolean
add_local_file_recursive (struct archive *wa,
                          GFile          *file,
                          const gchar    *archive_path,
                          RewriteTaskData *data,
                          guint64        *done_bytes,
                          GError        **error);

/* Local file names are UTF-8 on every sane system, in which case
 * the entry is flagged as such (ZIP: EFS bit) so other tools do
 * not mangle non-ASCII names. Raw bytes are passed through as-is. */
static void
set_entry_pathname (struct archive_entry *entry, const gchar *path)
{
  if (g_utf8_validate (path, -1, NULL))
    archive_entry_set_pathname_utf8 (entry, path);
  else
    archive_entry_set_pathname (entry, path);
}

static gboolean
write_local_regular_file (struct archive  *wa,
                          GFile           *file,
                          GFileInfo       *info,
                          const gchar     *archive_path,
                          RewriteTaskData *data,
                          guint64         *done_bytes,
                          GError          **error)
{
  struct archive_entry *entry = archive_entry_new ();
  GInputStream *input;
  char buffer[64 * 1024];
  int r;

  set_entry_pathname (entry, archive_path);
  archive_entry_set_size (entry, (la_int64_t) g_file_info_get_size (info));
  archive_entry_set_filetype (entry, AE_IFREG);
  archive_entry_set_perm (entry,
                          (mode_t) g_file_info_get_attribute_uint32 (info, G_FILE_ATTRIBUTE_UNIX_MODE) & 0777);
  archive_entry_set_mtime (entry,
                           (time_t) g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED),
                           0);

  r = archive_write_header (wa, entry);
  archive_entry_free (entry);
  if (r != ARCHIVE_OK)
    {
      set_libarchive_error (error, wa, _("Could not write the archive"));
      return FALSE;
    }

  input = G_INPUT_STREAM (g_file_read (file, NULL, error));
  if (input == NULL)
    return FALSE;

  while (TRUE)
    {
      gssize n = g_input_stream_read (input, buffer, sizeof (buffer),
                                      NULL, error);

      if (n < 0)
        {
          g_object_unref (input);
          return FALSE;
        }
      if (n == 0)
        break;
      if (archive_write_data (wa, buffer, (size_t) n) != n)
        {
          set_libarchive_error (error, wa, _("Could not write the archive"));
          g_object_unref (input);
          return FALSE;
        }
      *done_bytes += (guint64) n;
      report_progress (data->progress_callback, data->progress_data,
                       *done_bytes, data->total_bytes, archive_path);
      if (check_cancelled (data->cancellable, error))
        {
          g_object_unref (input);
          return FALSE;
        }
    }

  g_object_unref (input);
  return TRUE;
}

static gboolean
add_local_file_recursive (struct archive   *wa,
                          GFile            *file,
                          const gchar      *archive_path,
                          RewriteTaskData  *data,
                          guint64          *done_bytes,
                          GError          **error)
{
  GFileInfo *info;
  GFileType type;
  gboolean ok = TRUE;
  gchar *local_path;

  if (check_cancelled (data->cancellable, error))
    return FALSE;

  /* Never pack the archive into itself (or the temporary file it
   * is being rewritten to): the user can drop the folder that
   * contains the archive onto the window. */
  local_path = g_file_get_path (file);
  if (local_path != NULL &&
      (g_strcmp0 (local_path, data->archive_path) == 0 ||
       g_strcmp0 (local_path, data->tmp_path) == 0))
    {
      g_free (local_path);
      return TRUE;
    }
  g_free (local_path);

  info = g_file_query_info (file,
                            G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                            G_FILE_ATTRIBUTE_STANDARD_SIZE ","
                            G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ","
                            G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET ","
                            G_FILE_ATTRIBUTE_UNIX_MODE ","
                            G_FILE_ATTRIBUTE_TIME_MODIFIED,
                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                            NULL, error);
  if (info == NULL)
    return FALSE;

  type = g_file_info_get_file_type (info);

  if (g_file_info_get_is_symlink (info) ||
      type == G_FILE_TYPE_SYMBOLIC_LINK)
    {
      struct archive_entry *entry = archive_entry_new ();
      const gchar *target =
        g_file_info_get_symlink_target (info);

      set_entry_pathname (entry, archive_path);
      archive_entry_set_filetype (entry, AE_IFLNK);
      archive_entry_set_perm (entry, 0777);
      if (target != NULL)
        archive_entry_set_symlink (entry, target);

      if (archive_write_header (wa, entry) != ARCHIVE_OK)
        {
          set_libarchive_error (error, wa, _("Could not write the archive"));
          ok = FALSE;
        }
      archive_entry_free (entry);
    }
  else if (type == G_FILE_TYPE_DIRECTORY)
    {
      struct archive_entry *entry = archive_entry_new ();
      gchar *dir_path = g_strconcat (archive_path, "/", NULL);
      GFileEnumerator *enumerator;

      set_entry_pathname (entry, dir_path);
      archive_entry_set_filetype (entry, AE_IFDIR);
      archive_entry_set_perm (entry, 0755);
      archive_entry_set_mtime (entry,
                               (time_t) g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED),
                               0);
      if (archive_write_header (wa, entry) != ARCHIVE_OK)
        {
          set_libarchive_error (error, wa, _("Could not write the archive"));
          archive_entry_free (entry);
          g_free (dir_path);
          g_object_unref (info);
          return FALSE;
        }
      archive_entry_free (entry);

      enumerator = g_file_enumerate_children (
        file, G_FILE_ATTRIBUTE_STANDARD_NAME,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, error);
      if (enumerator == NULL)
        {
          g_free (dir_path);
          g_object_unref (info);
          return FALSE;
        }

      while (ok)
        {
          GFileInfo *child_info;
          GFile *child;
          gchar *name;
          gchar *child_path;

          child_info = g_file_enumerator_next_file (enumerator, NULL, error);
          if (child_info == NULL)
            {
              if (error != NULL && *error != NULL)
                ok = FALSE;
              break;
            }

          name = g_strdup (g_file_info_get_name (child_info));
          child = g_file_get_child (file, name);
          child_path = g_build_path ("/", archive_path, name, NULL);
          g_free (name);
          g_object_unref (child_info);

          ok = add_local_file_recursive (wa, child, child_path, data,
                                         done_bytes, error);
          g_free (child_path);
          g_object_unref (child);
        }
      g_object_unref (enumerator);
      g_free (dir_path);
    }
  else if (type == G_FILE_TYPE_REGULAR)
    {
      ok = write_local_regular_file (wa, file, info, archive_path, data,
                                     done_bytes, error);
    }
  else
    {
      /* FIFOs, sockets, devices: skip silently, like `tar` without
       * --special-files would. */
      ok = TRUE;
    }

  g_object_unref (info);
  return ok;
}

static gboolean
rewrite_archive_sync (RewriteTaskData *data, GError **error)
{
  struct archive *ra, *wa;
  struct archive_entry *entry;
  gchar *tmp_path;
  int tmp_fd, r;
  char buffer[64 * 1024];
  guint64 done = 0;
  struct stat original_st;

  if (data->format == NULL || !data->format->writable)
    {
      g_set_error (error, FR_ARCHIVE_ERROR, FR_ARCHIVE_ERROR_READ_ONLY,
                   _("This archive format cannot be modified"));
      return FALSE;
    }

  tmp_path = g_strconcat (data->archive_path, ".XXXXXX", NULL);
  tmp_fd = g_mkstemp (tmp_path);
  if (tmp_fd < 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("Could not create a temporary file: %s"),
                   g_strerror (errno));
      g_free (tmp_path);
      return FALSE;
    }
  close (tmp_fd);
  g_free (data->tmp_path);
  data->tmp_path = g_strdup (tmp_path);

  /* g_mkstemp() creates the file 0600; carry the permissions of the
   * original over so the rename below does not silently change them. */
  if (stat (data->archive_path, &original_st) == 0)
    (void) chmod (tmp_path, original_st.st_mode & 07777);

  ra = open_read_archive (data->archive_path, data->password, error);
  if (ra == NULL)
    {
      g_unlink (tmp_path);
      g_free (tmp_path);
      return FALSE;
    }

  wa = archive_write_new ();
  setup_write_archive (wa, data->format, data->compression_level,
                       data->password);
  r = archive_write_open_filename (wa, tmp_path);
  if (r != ARCHIVE_OK)
    {
      set_libarchive_error (error, wa, _("Could not write the archive"));
      archive_read_free (ra);
      archive_write_free (wa);
      g_unlink (tmp_path);
      g_free (tmp_path);
      return FALSE;
    }

  /* Copy the entries that survive, applying renames. */
  while ((r = archive_read_next_header (ra, &entry)) == ARCHIVE_OK)
    {
      const gchar *pathname = archive_entry_pathname_utf8 (entry);
      gchar *key;
      gchar *new_name;

      if (check_cancelled (data->cancellable, error))
        goto cleanup;

      if (pathname == NULL)
        pathname = archive_entry_pathname (entry);
      /* Unsafe paths get no key: they are neither matched by the
       * excludes/renames nor dropped — copied through verbatim. */
      key = normalized_entry_path (pathname);
      if (key == NULL)
        key = g_strdup ("");

      if (key[0] != '\0' && entry_is_excluded (data, key))
        {
          g_free (key);
          continue;
        }

      new_name = key[0] != '\0' ? entry_renamed_path (data, key) : NULL;
      if (new_name != NULL)
        {
          gboolean is_dir = archive_entry_filetype (entry) == AE_IFDIR;
          gchar *renamed = is_dir ? g_strconcat (new_name, "/", NULL)
                                  : g_strdup (new_name);
          set_entry_pathname (entry, renamed);
          g_free (renamed);
          g_free (new_name);
        }

      if (archive_write_header (wa, entry) != ARCHIVE_OK)
        {
          set_libarchive_error (error, wa, _("Could not write the archive"));
          g_free (key);
          goto cleanup;
        }

      while (TRUE)
        {
          la_ssize_t n = archive_read_data (ra, buffer, sizeof (buffer));

          if (n == 0)
            break;
          if (n < 0)
            {
              set_libarchive_error (error, ra,
                                    _("Error while reading the archive"));
              g_free (key);
              goto cleanup;
            }
          if (archive_write_data (wa, buffer, (size_t) n) != n)
            {
              set_libarchive_error (error, wa,
                                    _("Could not write the archive"));
              g_free (key);
              goto cleanup;
            }
          done += (guint64) n;
          report_progress (data->progress_callback, data->progress_data,
                           done, data->total_bytes, key);
          if (check_cancelled (data->cancellable, error))
            {
              g_free (key);
              goto cleanup;
            }
        }
      g_free (key);
    }

  if (r != ARCHIVE_EOF)
    {
      set_libarchive_error (error, ra, _("Error while reading the archive"));
      goto cleanup;
    }

  /* Append the new local files. */
  for (GList *l = data->add_files; l != NULL; l = l->next)
    {
      GFile *file = l->data;
      gchar *archive_path = archive_path_for_added_file (data, file);

      if (!add_local_file_recursive (wa, file, archive_path, data,
                                     &done, error))
        {
          g_free (archive_path);
          goto cleanup;
        }
      g_free (archive_path);
    }

  if (archive_write_close (wa) != ARCHIVE_OK)
    {
      set_libarchive_error (error, wa, _("Could not write the archive"));
      goto cleanup;
    }
  archive_write_free (wa);
  wa = NULL;
  archive_read_free (ra);
  ra = NULL;

  /* Atomically replace the original (same directory). */
  if (g_rename (tmp_path, data->archive_path) != 0)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("Could not replace the archive: %s"),
                   g_strerror (errno));
      g_unlink (tmp_path);
      g_free (tmp_path);
      return FALSE;
    }

  g_free (tmp_path);
  report_progress (data->progress_callback, data->progress_data,
                   data->total_bytes, data->total_bytes, NULL);
  return TRUE;

cleanup:
  if (wa != NULL)
    archive_write_free (wa);
  if (ra != NULL)
    archive_read_free (ra);
  g_unlink (tmp_path);
  g_free (tmp_path);
  return FALSE;
}

static RewriteTaskData *
rewrite_task_data_new (FrArchive *self)
{
  RewriteTaskData *data = g_new0 (RewriteTaskData, 1);

  data->archive_path = g_file_get_path (self->file);
  data->password = g_strdup (self->password);
  data->format = fr_archive_get_writable_format (self);
  data->compression_level = self->compression_level;
  data->excludes = g_hash_table_new_full (g_str_hash, g_str_equal,
                                          g_free, NULL);
  data->exclude_dirs = g_ptr_array_new_with_free_func (g_free);
  data->renames = g_hash_table_new_full (g_str_hash, g_str_equal,
                                         g_free, g_free);
  data->rename_dirs = g_ptr_array_new_with_free_func (g_free);
  data->add_dest = g_strdup ("");
  data->total_bytes = self->total_size;
  return data;
}

static void
rewrite_thread_func (GTask        *task,
                     gpointer      source_object,
                     gpointer      task_data,
                     GCancellable *cancellable)
{
  RewriteTaskData *data = task_data;
  GError *error = NULL;
  gboolean ok;

  (void) source_object;
  (void) cancellable;
  ok = rewrite_archive_sync (data, &error);
  if (!ok)
    g_task_return_error (task, error);
  else
    g_task_return_boolean (task, TRUE);
}

static void
fr_archive_rewrite_async_internal (FrArchive          *self,
                                   RewriteTaskData    *data,
                                   GCancellable       *cancellable,
                                   FrProgressCallback  progress_callback,
                                   gpointer            progress_data,
                                   GAsyncReadyCallback callback,
                                   gpointer            user_data)
{
  GTask *task;

  data->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;
  data->progress_callback = progress_callback;
  data->progress_data = progress_data;

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, data, rewrite_task_data_free);
  g_task_run_in_thread (task, rewrite_thread_func);
  g_object_unref (task);
}

static gboolean
fr_archive_rewrite_finish_internal (FrArchive    *self,
                                    GAsyncResult *result,
                                    GError      **error)
{
  gboolean ok;

  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);

  ok = g_task_propagate_boolean (G_TASK (result), error);
  if (ok && self->file != NULL)
    {
      self->archive_size = query_file_size (self->file);
      g_object_notify_by_pspec (G_OBJECT (self),
                                properties[PROP_ARCHIVE_SIZE]);
    }
  return ok;
}

void
fr_archive_add_async (FrArchive         *self,
                      GList             *files,
                      const gchar       *dest_path,
                      GCancellable      *cancellable,
                      FrProgressCallback progress_callback,
                      gpointer           progress_data,
                      GAsyncReadyCallback callback,
                      gpointer           user_data)
{
  RewriteTaskData *data;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);

  data = rewrite_task_data_new (self);
  g_free (data->add_dest);
  data->add_dest = fr_archive_file_sanitize_path (dest_path);
  if (data->add_dest == NULL)
    data->add_dest = g_strdup ("");

  for (GList *l = files; l != NULL; l = l->next)
    {
      gchar *archive_path;

      data->add_files = g_list_append (data->add_files,
                                       g_object_ref (l->data));
      data->total_bytes += local_file_total_size (l->data);

      /* Adding replaces: an existing entry with the same path (and,
       * for folders, everything below it) is dropped instead of
       * ending up twice in the archive. */
      archive_path = archive_path_for_added_file (data, l->data);
      g_hash_table_add (data->excludes, g_strdup (archive_path));
      g_ptr_array_add (data->exclude_dirs, archive_path);
    }

  fr_archive_rewrite_async_internal (self, data, cancellable,
                                     progress_callback, progress_data,
                                     callback, user_data);
}

gboolean
fr_archive_add_finish (FrArchive    *self,
                       GAsyncResult *result,
                       GError      **error)
{
  return fr_archive_rewrite_finish_internal (self, result, error);
}

void
fr_archive_delete_async (FrArchive         *self,
                         GPtrArray         *files,
                         GCancellable      *cancellable,
                         FrProgressCallback progress_callback,
                         gpointer           progress_data,
                         GAsyncReadyCallback callback,
                         gpointer           user_data)
{
  RewriteTaskData *data;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);
  g_return_if_fail (files != NULL);

  data = rewrite_task_data_new (self);
  for (guint i = 0; i < files->len; i++)
    {
      FrArchiveFile *file = g_ptr_array_index (files, i);
      const gchar *full_path = fr_archive_file_get_full_path (file);

      g_hash_table_add (data->excludes, g_strdup (full_path));
      /* Deleting a folder deletes its contents too; otherwise the
       * children would be left behind as orphans. */
      if (fr_archive_file_get_is_directory (file))
        g_ptr_array_add (data->exclude_dirs, g_strdup (full_path));
    }

  fr_archive_rewrite_async_internal (self, data, cancellable,
                                     progress_callback, progress_data,
                                     callback, user_data);
}

gboolean
fr_archive_delete_finish (FrArchive    *self,
                          GAsyncResult *result,
                          GError      **error)
{
  return fr_archive_rewrite_finish_internal (self, result, error);
}

void
fr_archive_rename_async (FrArchive         *self,
                         FrArchiveFile     *file,
                         const gchar       *new_full_path,
                         GCancellable      *cancellable,
                         GAsyncReadyCallback callback,
                         gpointer           user_data)
{
  RewriteTaskData *data;
  gchar *safe_new_path;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);
  g_return_if_fail (FR_IS_ARCHIVE_FILE (file));
  g_return_if_fail (new_full_path != NULL);

  safe_new_path = fr_archive_file_sanitize_path (new_full_path);
  if (safe_new_path == NULL)
    {
      g_task_report_new_error (self, callback, user_data,
                               fr_archive_rename_async,
                               G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                               _("“%s” is not a valid name"), new_full_path);
      return;
    }

  data = rewrite_task_data_new (self);
  g_hash_table_insert (data->renames,
                       g_strdup (fr_archive_file_get_full_path (file)),
                       safe_new_path);
  if (fr_archive_file_get_is_directory (file))
    g_ptr_array_add (data->rename_dirs,
                     g_strdup (fr_archive_file_get_full_path (file)));

  fr_archive_rewrite_async_internal (self, data, cancellable,
                                     NULL, NULL, callback, user_data);
}

gboolean
fr_archive_rename_finish (FrArchive    *self,
                          GAsyncResult *result,
                          GError      **error)
{
  return fr_archive_rewrite_finish_internal (self, result, error);
}

/* ------------------------------------------------------------------ */
/* Test integrity                                                     */

typedef struct
{
  gchar            *path;
  gchar            *password;
  GCancellable     *cancellable;
  FrProgressCallback progress_callback;
  gpointer          progress_data;
} TestTaskData;

static void
test_task_data_free (gpointer data)
{
  TestTaskData *task_data = data;

  g_free (task_data->path);
  g_free (task_data->password);
  g_clear_object (&task_data->cancellable);
  g_free (task_data);
}

static void
test_thread_func (GTask        *task,
                  gpointer      source_object,
                  gpointer      task_data,
                  GCancellable *cancellable)
{
  TestTaskData *data = task_data;
  struct archive *a;
  struct archive_entry *entry;
  GError *error = NULL;
  int r;
  guint count = 0;

  a = open_read_archive (data->path, data->password, &error);
  if (a == NULL)
    {
      g_task_return_error (task, error);
      return;
    }

  (void) source_object;

  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK)
    {
      count++;
      if (check_cancelled (cancellable, &error))
        {
          archive_read_free (a);
          g_task_return_error (task, error);
          return;
        }
      /* Reading the headers works without the password, but the
       * data cannot be verified. (This has to be checked per entry:
       * before the first header libarchive does not know yet.) */
      if (archive_entry_is_encrypted (entry) &&
          (data->password == NULL || data->password[0] == '\0'))
        {
          g_set_error (&error, FR_ARCHIVE_ERROR,
                       FR_ARCHIVE_ERROR_PASSWORD_NEEDED,
                       _("A password is needed to test this archive"));
          archive_read_free (a);
          g_task_return_error (task, error);
          return;
        }
      if (data->progress_callback != NULL)
        data->progress_callback (-1.0,
                                 archive_entry_pathname_utf8 (entry),
                                 data->progress_data);

      /* Decompress (and thereby CRC-check) every block without
       * copying it anywhere: the data itself is not needed. */
      while (TRUE)
        {
          const void *block;
          size_t size;
          la_int64_t offset;
          int dr = archive_read_data_block (a, &block, &size, &offset);

          if (dr == ARCHIVE_EOF)
            break;
          if (dr < ARCHIVE_OK)
            {
              set_libarchive_error (&error, a,
                                    _("The archive is damaged"));
              archive_read_free (a);
              g_task_return_error (task, error);
              return;
            }
          if (check_cancelled (cancellable, &error))
            {
              archive_read_free (a);
              g_task_return_error (task, error);
              return;
            }
        }
    }

  if (r != ARCHIVE_EOF)
    {
      set_libarchive_error (&error, a, _("The archive is damaged"));
      archive_read_free (a);
      g_task_return_error (task, error);
      return;
    }
  archive_read_free (a);
  (void) count;

  if (data->progress_callback != NULL)
    data->progress_callback (1.0, NULL, data->progress_data);
  g_task_return_boolean (task, TRUE);
}

void
fr_archive_test_async (FrArchive         *self,
                       GCancellable      *cancellable,
                       FrProgressCallback progress_callback,
                       gpointer           progress_data,
                       GAsyncReadyCallback callback,
                       gpointer           user_data)
{
  TestTaskData *data;
  GTask *task;

  g_return_if_fail (FR_IS_ARCHIVE (self));
  g_return_if_fail (self->file != NULL);

  data = g_new0 (TestTaskData, 1);
  data->path = g_file_get_path (self->file);
  data->password = g_strdup (self->password);
  data->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;
  data->progress_callback = progress_callback;
  data->progress_data = progress_data;

  task = g_task_new (self, cancellable, callback, user_data);
  g_task_set_task_data (task, data, test_task_data_free);
  g_task_run_in_thread (task, test_thread_func);
  g_object_unref (task);
}

gboolean
fr_archive_test_finish (FrArchive    *self,
                        GAsyncResult *result,
                        GError      **error)
{
  g_return_val_if_fail (FR_IS_ARCHIVE (self), FALSE);
  g_return_val_if_fail (g_task_is_valid (result, self), FALSE);
  return g_task_propagate_boolean (G_TASK (result), error);
}
