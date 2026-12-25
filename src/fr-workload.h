/*
 * fr-workload.h — shared plumbing for the built-in self-test and
 * benchmark: deterministic data sets, SHA-256 verification, temporary
 * trees and synchronous wrappers around the asynchronous FrArchive API
 * that work from any thread (each call spins its own GMainContext).
 *
 * Part of archimedes-core; no GTK.
 */
#pragma once

#include "fr-archive.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/* Data sets                                                          */

typedef struct
{
  gchar  *rel_path;   /* relative to the data set root               */
  guint64 size;
  gchar  *sha256;
} FrWorkloadFile;

typedef struct
{
  gchar     *root;    /* directory holding the files                 */
  GPtrArray *files;   /* FrWorkloadFile*, in creation order          */
  guint64    total_bytes;
} FrWorkload;

/* Writes `n_text` compressible text files of `text_size` bytes and
 * `n_binary` incompressible files of `binary_size` bytes below
 * `root`/text and `root`/bin. Everything is derived from `seed`, so
 * the same arguments always produce byte-identical files. */
FrWorkload *fr_workload_generate      (const gchar   *root,
                                       guint32        seed,
                                       guint          n_text,
                                       guint64        text_size,
                                       guint          n_binary,
                                       guint64        binary_size,
                                       GCancellable  *cancellable,
                                       GError       **error);

/* Writes one extra generated file (text when `compressible`); it is
 * *not* part of any workload list. */
gboolean    fr_workload_write_file    (const gchar   *path,
                                       guint32        seed,
                                       guint64        size,
                                       gboolean       compressible,
                                       GError       **error);

/* Every file of the workload must exist below `dir` with the same
 * size and SHA-256. On mismatch `error` names the first offender. */
gboolean    fr_workload_verify        (FrWorkload    *workload,
                                       const gchar   *dir,
                                       GError       **error);

void        fr_workload_free          (FrWorkload    *workload);

gchar      *fr_workload_sha256_file   (const gchar   *path);

/* Recursively removes a directory tree we created ourselves. Never
 * follows symbolic links. Missing paths are not an error. */
void        fr_workload_delete_tree   (const gchar   *path);

/* ------------------------------------------------------------------ */
/* Synchronous FrArchive operations (any thread)                      */

gboolean    fr_sync_load              (FrArchive     *archive,
                                       const gchar   *password,
                                       GCancellable  *cancellable,
                                       GError       **error);
gboolean    fr_sync_create            (FrArchive     *archive,
                                       GFile         *destination,
                                       FrArchiveOptions *options,
                                       GCancellable  *cancellable,
                                       GError       **error);
gboolean    fr_sync_add               (FrArchive     *archive,
                                       GList         *files,
                                       const gchar   *dest_path,
                                       GCancellable  *cancellable,
                                       FrProgressCallback progress,
                                       gpointer       progress_data,
                                       GError       **error);
gboolean    fr_sync_delete            (FrArchive     *archive,
                                       GPtrArray     *files,
                                       GCancellable  *cancellable,
                                       FrProgressCallback progress,
                                       gpointer       progress_data,
                                       GError       **error);
gboolean    fr_sync_rename            (FrArchive     *archive,
                                       FrArchiveFile *file,
                                       const gchar   *new_full_path,
                                       GCancellable  *cancellable,
                                       GError       **error);
gboolean    fr_sync_extract_all       (FrArchive     *archive,
                                       const gchar   *destination_dir,
                                       GCancellable  *cancellable,
                                       FrProgressCallback progress,
                                       gpointer       progress_data,
                                       GError       **error);
gboolean    fr_sync_test              (FrArchive     *archive,
                                       GCancellable  *cancellable,
                                       GError       **error);

/* Entry with exactly this normalized path, or NULL. Transfer full. */
FrArchiveFile *fr_archive_find_entry  (FrArchive     *archive,
                                       const gchar   *full_path);

/* Creates `path` as a new archive of format `format_id` and adds the
 * children of `source_dir` (or the given files) to it. */
gboolean    fr_sync_pack_directory    (const gchar   *archive_path,
                                       const gchar   *format_id,
                                       gint           compression_level,
                                       const gchar   *source_dir,
                                       GCancellable  *cancellable,
                                       FrProgressCallback progress,
                                       gpointer       progress_data,
                                       GError       **error);

G_END_DECLS
