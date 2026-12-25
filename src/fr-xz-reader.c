/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   threaded .xz decoder for libarchive read callbacks (liblzma >= 5.8.1).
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
 * fr-xz-reader.c — multi-threaded .xz front end for libarchive.
 * See fr-xz-reader.h for the rationale and the security constraint.
 */
#define _GNU_SOURCE 1

#include "fr-config.h"
#include "fr-xz-reader.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <glib/gi18n.h>

#ifdef HAVE_LZMA_MT
#include <lzma.h>
#endif

static const guint8 xz_magic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0x00 };

#define XZ_MAX_THREADS   32u
#define XZ_IN_BUFFER     (1u << 20)   /* bytes read from disk per call   */
#define XZ_OUT_BUFFER    (4u << 20)   /* decompressed bytes handed over  */

/* ARCHIMEDES_XZ_THREADS: unset/0 = automatic, 1 = plain libarchive,
 * N = N decoder threads. Mirrors ARCHIMEDES_EXTRACT_THREADS. */
static gint xz_threads_forced = 0;   /* fr_xz_set_threads() */
static gint xz_mt_opens = 0;

void
fr_xz_set_threads (gint threads)
{
  g_atomic_int_set (&xz_threads_forced, CLAMP (threads, 0, (gint) XZ_MAX_THREADS));
}

guint
fr_xz_mt_open_count (void)
{
  return (guint) g_atomic_int_get (&xz_mt_opens);
}

static gint
xz_threads_override (void)
{
  const gchar *env = g_getenv ("ARCHIMEDES_XZ_THREADS");
  gchar *end = NULL;
  guint64 n;
  gint forced = g_atomic_int_get (&xz_threads_forced);

  if (forced > 0)
    return forced;
  if (env == NULL || env[0] == '\0')
    return 0;
  n = g_ascii_strtoull (env, &end, 10);
  if (end == env || *end != '\0')
    return 0;
  return (gint) MIN (n, XZ_MAX_THREADS);
}

guint
fr_xz_mt_threads (void)
{
  gint forced = xz_threads_override ();

  if (forced > 0)
    return (guint) forced;
  return MAX (1u, MIN ((guint) g_get_num_processors (), XZ_MAX_THREADS));
}

gboolean
fr_xz_file_is_xz (const gchar *path)
{
  guint8 head[sizeof xz_magic];
  gboolean is_xz = FALSE;
  int fd;

  fd = open (path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return FALSE;
  if (read (fd, head, sizeof head) == (gssize) sizeof head)
    is_xz = memcmp (head, xz_magic, sizeof head) == 0;
  close (fd);
  return is_xz;
}

#ifdef HAVE_LZMA_MT

/* 5.8.1 fixed CVE-2025-31115 in the threaded decoder. The build
 * already requires it; the runtime library is checked as well in
 * case the binary was moved to a host with an older liblzma. */
#define XZ_MIN_VERSION  50080010u   /* 5.8.1, any stability */

gboolean
fr_xz_mt_available (void)
{
  if (xz_threads_override () == 1)
    return FALSE;
  return lzma_version_number () >= XZ_MIN_VERSION;
}

typedef struct
{
  int           fd;
  lzma_stream   strm;
  guint8       *in;
  guint8       *out;
  gboolean      in_eof;          /* read() returned 0                 */
  gboolean      stream_end;      /* decoder reported LZMA_STREAM_END  */
  GCancellable *cancellable;
  int           err_no;          /* first failure of the read callback */
  gchar        *err_message;
} XzReader;

/* libarchive overwrites the error a read callback sets with its own
 * ("Truncated input file"), so the first failure is kept here, keyed
 * by the handle, for fr_xz_reader_get_error(). */
static GMutex      readers_lock;
static GHashTable *readers;      /* struct archive * -> XzReader *     */

static void
xz_reader_fail (struct archive *a, XzReader *r, int err_no, const gchar *message)
{
  if (r->err_message == NULL)
    {
      r->err_no = err_no;
      r->err_message = g_strdup (message);
    }
  archive_set_error (a, err_no, "%s", message);
}

static void
xz_reader_free (XzReader *r)
{
  if (r == NULL)
    return;
  /* lzma_end() joins and frees the worker threads: it must run on
   * every exit path, including libarchive giving up half-way. */
  lzma_end (&r->strm);
  if (r->fd >= 0)
    close (r->fd);
  g_clear_object (&r->cancellable);
  g_free (r->in);
  g_free (r->out);
  g_free (r->err_message);
  g_free (r);
}

static const gchar *
xz_strerror (lzma_ret ret)
{
  switch (ret)
    {
    case LZMA_MEM_ERROR:      return "memory allocation failed";
    case LZMA_MEMLIMIT_ERROR: return "memory usage limit reached";
    case LZMA_FORMAT_ERROR:   return "not a valid xz file";
    case LZMA_OPTIONS_ERROR:  return "unsupported xz options";
    case LZMA_DATA_ERROR:     return "compressed data is corrupt";
    case LZMA_BUF_ERROR:      return "compressed data is truncated";
    default:                  return "xz decoder error";
    }
}

/* Number of blocks in the file (all streams), 0 when it cannot be
 * determined. Single-block files gain nothing from the threaded
 * decoder — it only costs an extra copy — so they take the plain
 * path. Uses the index at the end of the file, like `xz --list`. */
static guint64
xz_count_blocks (int fd)
{
  lzma_stream strm = LZMA_STREAM_INIT;
  lzma_index *index = NULL;
  guint8 buf[64 * 1024];
  off_t size = lseek (fd, 0, SEEK_END);
  guint64 blocks = 0;
  lzma_ret ret;

  if (size <= 0 || lseek (fd, 0, SEEK_SET) != 0)
    return 0;
  if (lzma_file_info_decoder (&strm, &index, UINT64_MAX, (guint64) size) != LZMA_OK)
    return 0;
  for (;;)
    {
      if (strm.avail_in == 0)
        {
          gssize n;

          do
            n = read (fd, buf, sizeof buf);
          while (n < 0 && errno == EINTR);
          if (n <= 0)
            break;
          strm.next_in = buf;
          strm.avail_in = (size_t) n;
        }
      ret = lzma_code (&strm, LZMA_RUN);
      if (ret == LZMA_SEEK_NEEDED)
        {
          if (strm.seek_pos > (guint64) size ||
              lseek (fd, (off_t) strm.seek_pos, SEEK_SET) != (off_t) strm.seek_pos)
            break;
          strm.avail_in = 0;
          continue;
        }
      if (ret == LZMA_STREAM_END)
        {
          blocks = lzma_index_block_count (index);
          break;
        }
      if (ret != LZMA_OK)
        break;
    }
  lzma_end (&strm);
  if (index != NULL)
    lzma_index_end (index, NULL);
  (void) lseek (fd, 0, SEEK_SET);
  return blocks;
}

static la_ssize_t
xz_read_cb (struct archive *a, void *client_data, const void **buff)
{
  XzReader *r = client_data;

  if (r->stream_end)
    return 0;

  for (;;)
    {
      lzma_ret ret;
      gsize produced;

      if (r->cancellable != NULL && g_cancellable_is_cancelled (r->cancellable))
        {
          xz_reader_fail (a, r, ECANCELED, _("Operation cancelled"));
          return -1;
        }

      if (r->strm.avail_in == 0 && !r->in_eof)
        {
          gssize n;

          do
            n = read (r->fd, r->in, XZ_IN_BUFFER);
          while (n < 0 && errno == EINTR);
          if (n < 0)
            {
              xz_reader_fail (a, r, errno, g_strerror (errno));
              return -1;
            }
          if (n == 0)
            r->in_eof = TRUE;
          r->strm.next_in = r->in;
          r->strm.avail_in = (size_t) n;
        }

      r->strm.next_out = r->out;
      r->strm.avail_out = XZ_OUT_BUFFER;
      /* LZMA_FINISH once the input is exhausted makes the threaded
       * decoder flush everything that is still in flight instead of
       * waiting for input that will never come. */
      ret = lzma_code (&r->strm, r->in_eof ? LZMA_FINISH : LZMA_RUN);
      produced = XZ_OUT_BUFFER - r->strm.avail_out;

      if (ret == LZMA_STREAM_END)
        r->stream_end = TRUE;
      else if (ret != LZMA_OK)
        {
          gchar *message = g_strdup_printf ("xz: %s", xz_strerror (ret));

          xz_reader_fail (a, r, EINVAL, message);
          g_free (message);
          return -1;
        }

      if (produced > 0)
        {
          *buff = r->out;
          return (la_ssize_t) produced;
        }
      if (r->stream_end)
        return 0;
      /* Nothing came out: the decoder wants more input or its
       * workers are still busy — just go round again. */
    }
}

static int
xz_close_cb (struct archive *a, void *client_data)
{
  g_mutex_lock (&readers_lock);
  if (readers != NULL)
    g_hash_table_remove (readers, a);
  g_mutex_unlock (&readers_lock);
  xz_reader_free (client_data);
  return ARCHIVE_OK;
}

gboolean
fr_xz_reader_get_error (struct archive *a,
                        int            *out_errno,
                        gchar         **out_message)
{
  XzReader *r;
  gboolean found = FALSE;

  g_mutex_lock (&readers_lock);
  r = readers != NULL ? g_hash_table_lookup (readers, a) : NULL;
  if (r != NULL && r->err_message != NULL)
    {
      found = TRUE;
      if (out_errno != NULL)
        *out_errno = r->err_no;
      if (out_message != NULL)
        *out_message = g_strdup (r->err_message);
    }
  g_mutex_unlock (&readers_lock);
  return found;
}

guint64
fr_xz_file_block_count (const gchar *path)
{
  int fd = open (path, O_RDONLY | O_CLOEXEC);
  guint64 blocks;

  if (fd < 0)
    return 0;
  blocks = xz_count_blocks (fd);
  close (fd);
  return blocks;
}

FrXzOpenResult
fr_xz_reader_open (struct archive *a,
                   const gchar    *path,
                   GCancellable   *cancellable,
                   GError        **error)
{
  XzReader *r;
  lzma_mt mt;
  lzma_ret ret;
  guint64 physmem;
  guint8 head[sizeof xz_magic];
  gssize n;

  if (!fr_xz_mt_available ())
    return FR_XZ_OPEN_UNAVAILABLE;

  r = g_new0 (XzReader, 1);
  r->fd = open (path, O_RDONLY | O_CLOEXEC);
  if (r->fd < 0)
    {
      g_free (r);
      return FR_XZ_OPEN_UNAVAILABLE;      /* let libarchive report it */
    }
  n = read (r->fd, head, sizeof head);
  if (n != (gssize) sizeof head || memcmp (head, xz_magic, sizeof head) != 0 ||
      lseek (r->fd, 0, SEEK_SET) != 0)
    {
      close (r->fd);
      g_free (r);
      return FR_XZ_OPEN_UNAVAILABLE;
    }

  memset (&mt, 0, sizeof mt);
  mt.flags = LZMA_CONCATENATED;
  mt.threads = fr_xz_mt_threads ();
  if (mt.threads > 1 && xz_threads_override () == 0)
    {
      guint64 blocks = xz_count_blocks (r->fd);

      if (blocks < 2)
        {
          g_debug ("xz: %s block(s), using libarchive's decoder",
                   blocks == 0 ? "unknown" : "1");
          close (r->fd);
          g_free (r);
          return FR_XZ_OPEN_UNAVAILABLE;
        }
      mt.threads = (guint32) MIN ((guint64) mt.threads, blocks);
    }
  mt.timeout = 0;
  /* Soft limit: above it liblzma falls back to fewer threads (down
   * to one) instead of failing; no hard limit, so that whatever a
   * single-threaded decoder could handle still decompresses. */
  physmem = lzma_physmem ();
  mt.memlimit_threading = physmem > 0 ? physmem / 4 : (guint64) 1 << 30;
  mt.memlimit_stop = UINT64_MAX;

  r->strm = (lzma_stream) LZMA_STREAM_INIT;
  ret = lzma_stream_decoder_mt (&r->strm, &mt);
  if (ret != LZMA_OK)
    {
      /* Decoder unavailable (memory, options): the plain path is
       * always correct, use it. */
      g_debug ("xz: threaded decoder init failed (%s), using libarchive",
               xz_strerror (ret));
      close (r->fd);
      g_free (r);
      return FR_XZ_OPEN_UNAVAILABLE;
    }

  r->in = g_malloc (XZ_IN_BUFFER);
  r->out = g_malloc (XZ_OUT_BUFFER);
  r->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;

  g_debug ("xz: threaded decoder, %u thread(s), memlimit %" G_GUINT64_FORMAT " MiB",
           mt.threads, mt.memlimit_threading >> 20);
  g_atomic_int_inc (&xz_mt_opens);

  g_mutex_lock (&readers_lock);
  if (readers == NULL)
    readers = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_hash_table_insert (readers, a, r);
  g_mutex_unlock (&readers_lock);

  /* From here on libarchive owns the reader: the close callback runs
   * on archive_read_close()/archive_read_free() whether or not the
   * open itself succeeded. */
  if (archive_read_open2 (a, r, NULL, xz_read_cb, NULL, xz_close_cb) != ARCHIVE_OK)
    {
      const gchar *message = archive_error_string (a);

      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                   message != NULL ? message : _("Could not open the archive"));
      return FR_XZ_OPEN_FAILED;
    }
  return FR_XZ_OPEN_OK;
}

#else /* !HAVE_LZMA_MT */

gboolean
fr_xz_mt_available (void)
{
  return FALSE;
}

guint64
fr_xz_file_block_count (const gchar *path)
{
  (void) path;
  return 0;
}

gboolean
fr_xz_reader_get_error (struct archive *a,
                        int            *out_errno,
                        gchar         **out_message)
{
  (void) a;
  (void) out_errno;
  (void) out_message;
  return FALSE;
}

FrXzOpenResult
fr_xz_reader_open (struct archive *a,
                   const gchar    *path,
                   GCancellable   *cancellable,
                   GError        **error)
{
  (void) a;
  (void) path;
  (void) cancellable;
  (void) error;
  return FR_XZ_OPEN_UNAVAILABLE;
}

#endif /* HAVE_LZMA_MT */
