/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   threaded .xz decoder for libarchive read callbacks.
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
 * fr-xz-reader.h — multi-threaded .xz front end for libarchive.
 *
 * libarchive decompresses xz streams on one thread. Archives written
 * by Archimedes (xz "threads=0") and by `xz -T` are multi-block, which
 * liblzma's threaded decoder (lzma_stream_decoder_mt, xz >= 5.4) can
 * decompress on all cores. This module feeds libarchive the
 * decompressed bytes through archive_read_open2() so every format
 * reader (tar, cpio…) works unchanged on top of it.
 *
 * Built only with HAVE_LZMA_MT, which the build system defines when
 * liblzma >= 5.8.1 is available: older threaded decoders are affected
 * by CVE-2025-31115 (use-after-free / crash on crafted input) and are
 * never used. Without it every function is a no-op and callers take
 * the plain libarchive path.
 */
#pragma once

#include <archive.h>
#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum
{
  FR_XZ_OPEN_UNAVAILABLE,   /* not an xz file, no MT decoder: fall back */
  FR_XZ_OPEN_OK,            /* archive_read_open2() succeeded          */
  FR_XZ_OPEN_FAILED         /* error set; `a` must be freed            */
} FrXzOpenResult;

/* TRUE when the threaded decoder was compiled in, the runtime liblzma
 * is >= 5.8.1 and ARCHIMEDES_XZ_THREADS is not "1"/"0". */
gboolean        fr_xz_mt_available   (void);

/* Number of decoder threads that would be used (>= 1). */
guint           fr_xz_mt_threads     (void);

/* Programmatic equivalent of ARCHIMEDES_XZ_THREADS, taking precedence
 * over it: 0 = automatic, 1 = libarchive's decoder, N = N threads.
 * Used by the built-in benchmark; not meant for general use. */
void            fr_xz_set_threads    (gint threads);

/* How many times the threaded decoder has been started in this
 * process (lets the self-test prove the fast path really ran). */
guint           fr_xz_mt_open_count  (void);

/* TRUE when the file starts with the .xz magic bytes. */
gboolean        fr_xz_file_is_xz     (const gchar *path);

/* Number of blocks in an .xz file (from its index), 0 when unknown or
 * when the threaded decoder was not compiled in. */
guint64         fr_xz_file_block_count (const gchar *path);

/* Opens `path` through the threaded decoder and attaches it to the
 * already configured (formats/filters/passphrases) read handle `a`.
 * Returns FR_XZ_OPEN_UNAVAILABLE without touching `a` when the file is
 * not xz or the decoder cannot be initialised, so the caller can use
 * archive_read_open_filename() instead. The GCancellable is polled
 * from the read callback; a cancelled read fails the libarchive call
 * with errno ECANCELED. */
FrXzOpenResult  fr_xz_reader_open    (struct archive *a,
                                      const gchar    *path,
                                      GCancellable   *cancellable,
                                      GError        **error);

/* The first failure of the xz read callback for handle `a` (errno
 * and message), if any. libarchive's format readers replace the
 * error a callback sets with their own, so callers building a GError
 * should ask here first. `out_message` is newly allocated. */
gboolean        fr_xz_reader_get_error (struct archive *a,
                                        int            *out_errno,
                                        gchar         **out_message);

G_END_DECLS
