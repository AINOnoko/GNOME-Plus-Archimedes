/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   in-place ZIP editing (append, raw-copy delete/rename, comment).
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
 * fr-zip-edit.c — in-place editing of ZIP archives without repacking.
 * See fr-zip-edit.h for the overview.
 *
 * References: PKWARE APPNOTE.TXT 6.3.x (local file header 4.3.7,
 * central directory 4.3.12, Zip64 end records 4.3.14/4.3.15, end of
 * central directory 4.3.16, extra fields 4.5), Info-ZIP extra fields
 * 0x5455 (UT) and 0x7075 (Unicode path).
 */
#define _GNU_SOURCE 1

#include "fr-config.h"
#include "fr-zip-edit.h"
#include "fr-archive-file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <zlib.h>

/* ------------------------------------------------------------------ */
/* Constants                                                          */

#define SIG_LOCAL       0x04034b50u
#define SIG_CENTRAL     0x02014b50u
#define SIG_EOCD        0x06054b50u
#define SIG_ZIP64_EOCD  0x06064b50u
#define SIG_ZIP64_LOC   0x07064b50u

#define LOCAL_LEN       30
#define CENTRAL_LEN     46
#define EOCD_LEN        22
#define ZIP64_EOCD_LEN  56
#define ZIP64_LOC_LEN   20

#define FLAG_ENCRYPTED      0x0001
#define FLAG_DESCRIPTOR     0x0008
#define FLAG_PATCHED        0x0020
#define FLAG_STRONG_CRYPT   0x0040
#define FLAG_UTF8           0x0800

#define METHOD_STORE    0
#define METHOD_DEFLATE  8
#define METHOD_AES      99

#define EXTRA_ZIP64     0x0001
#define EXTRA_UT        0x5455
#define EXTRA_UNICODE   0x7075

#define VERSION_DEFLATE 20
#define VERSION_ZIP64   45
#define MADE_BY_UNIX    (3u << 8)

#define OUT_BUFFER      (1u << 20)
#define COPY_CHUNK      (8u << 20)
#define MAX_ENTRIES     (1u << 24)     /* sanity cap on directory size */
#define MAX_CD_BYTES    (1ULL << 31)

/* Deflate output can exceed the input by 5 bytes per 16 KiB block;
 * files this large get a Zip64 local extra reserved up front. */
#define ZIP64_RESERVE_SIZE  0xFFE00000ULL

/* ------------------------------------------------------------------ */
/* Little-endian helpers                                              */

static inline guint16 rd16 (const guint8 *p) { return (guint16) (p[0] | (p[1] << 8)); }
static inline guint32 rd32 (const guint8 *p) { return (guint32) p[0] | ((guint32) p[1] << 8) | ((guint32) p[2] << 16) | ((guint32) p[3] << 24); }
static inline guint64 rd64 (const guint8 *p) { return (guint64) rd32 (p) | ((guint64) rd32 (p + 4) << 32); }

static void put16 (GByteArray *b, guint16 v) { guint8 x[2] = { v & 0xFF, v >> 8 }; g_byte_array_append (b, x, 2); }
static void put32 (GByteArray *b, guint32 v) { guint8 x[4] = { v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24 }; g_byte_array_append (b, x, 4); }
static void put64 (GByteArray *b, guint64 v) { put32 (b, (guint32) v); put32 (b, (guint32) (v >> 32)); }

/* ------------------------------------------------------------------ */
/* Parsed directory                                                   */

typedef struct
{
  guint16  version_made;
  guint16  version_needed;
  guint16  flags;
  guint16  method;
  guint16  dos_time;
  guint16  dos_date;
  guint32  crc;
  guint64  csize;
  guint64  usize;
  guint64  local_offset;
  guint16  int_attrs;
  guint32  ext_attrs;
  guint8  *name;        gsize name_len;
  guint8  *extra;       gsize extra_len;     /* central extra, verbatim */
  guint8  *comment;     gsize comment_len;
  const guint8 *record; gsize record_len;    /* raw central record     */
  gchar   *key;                              /* sanitized name or NULL */
} ZipEntry;

typedef struct
{
  int           fd;
  guint8       *buf;
  gsize         len;
  guint64       pos;          /* logical bytes written             */
} OutFile;

struct _FrZipEditor
{
  gchar        *path;
  guint64       file_size;
  guint8       *tail;         /* bytes from cd_offset to EOF         */
  gsize         tail_len;
  guint64       cd_offset;
  guint64       cd_size;
  guint8       *comment;      /* archive comment                     */
  gsize         comment_len;
  GArray       *entries;      /* ZipEntry                            */

  /* edit state */
  gboolean      begun;
  gboolean      in_place;     /* append; else temporary file         */
  gboolean      committed;
  gchar        *tmp_path;
  OutFile       out;
  int           in_fd;        /* original archive, read              */
  GByteArray   *new_cd;       /* central records for written entries */
  guint         new_count;
  gint          level;
  GCancellable *cancellable;
  FrZipProgressFunc progress;
  gpointer      progress_data;

  /* current regular file being written */
  gboolean      file_open;
  gchar        *file_name;    /* archive path                        */
  GFile        *file_source;
  guint64       file_header_pos;
  guint64       file_data_pos;
  guint64       file_usize;
  guint64       file_csize;
  guint32       file_crc;
  guint16       file_method;
  guint16       file_flags;
  guint32       file_mode;
  gint64        file_mtime;
  gboolean      file_zip64;   /* zip64 extra reserved in local header */
  gsize         file_local_len;
  z_stream      zs;
  gboolean      zs_active;
  guint8       *zbuf;
};

/* ------------------------------------------------------------------ */
/* Small utilities                                                    */

gboolean
fr_zip_edit_enabled (void)
{
  const gchar *env = g_getenv ("ARCHIMEDES_ZIP_FASTPATH");

  return env == NULL || g_strcmp0 (env, "0") != 0;
}

static void
set_io_error (GError **error, const gchar *what)
{
  int e = errno;

  g_set_error (error, G_IO_ERROR, g_io_error_from_errno (e), "%s: %s",
               what, g_strerror (e));
}

static gboolean
pread_full (int fd, guint64 offset, void *buf, gsize len)
{
  guint8 *p = buf;

  while (len > 0)
    {
      gssize n = pread (fd, p, len, (off_t) offset);

      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return FALSE;
      p += n;
      len -= (gsize) n;
      offset += (guint64) n;
    }
  return TRUE;
}

static gboolean
write_full (int fd, const void *buf, gsize len)
{
  const guint8 *p = buf;

  while (len > 0)
    {
      gssize n = write (fd, p, len);

      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return FALSE;
      p += n;
      len -= (gsize) n;
    }
  return TRUE;
}

static gboolean
pwrite_full (int fd, guint64 offset, const void *buf, gsize len)
{
  const guint8 *p = buf;

  while (len > 0)
    {
      gssize n = pwrite (fd, p, len, (off_t) offset);

      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return FALSE;
      p += n;
      len -= (gsize) n;
      offset += (guint64) n;
    }
  return TRUE;
}

static gboolean
cancelled (FrZipEditor *ed, GError **error)
{
  if (ed->cancellable != NULL && g_cancellable_is_cancelled (ed->cancellable))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED,
                   _("Operation cancelled"));
      return TRUE;
    }
  return FALSE;
}

/* ------------------------------------------------------------------ */
/* Output file                                                        */

static void
out_init (OutFile *o, int fd, guint64 pos)
{
  o->fd = fd;
  o->buf = g_malloc (OUT_BUFFER);
  o->len = 0;
  o->pos = pos;
}

static void
out_clear (OutFile *o)
{
  g_clear_pointer (&o->buf, g_free);
  if (o->fd >= 0)
    close (o->fd);
  o->fd = -1;
}

static gboolean
out_flush (OutFile *o, GError **error)
{
  if (o->len > 0)
    {
      if (!write_full (o->fd, o->buf, o->len))
        {
          set_io_error (error, _("Could not write the archive"));
          return FALSE;
        }
      o->len = 0;
    }
  return TRUE;
}

static gboolean
out_write (OutFile *o, const void *data, gsize len, GError **error)
{
  const guint8 *p = data;

  while (len > 0)
    {
      gsize room = OUT_BUFFER - o->len;
      gsize n = MIN (room, len);

      if (n == 0)
        {
          if (!out_flush (o, error))
            return FALSE;
          continue;
        }
      memcpy (o->buf + o->len, p, n);
      o->len += n;
      o->pos += n;
      p += n;
      len -= n;
    }
  return TRUE;
}

/* Overwrite bytes already written (local header patching). */
static gboolean
out_patch (OutFile *o, guint64 offset, const void *data, gsize len, GError **error)
{
  if (!out_flush (o, error))
    return FALSE;
  if (!pwrite_full (o->fd, offset, data, len))
    {
      set_io_error (error, _("Could not write the archive"));
      return FALSE;
    }
  return TRUE;
}

/* Drop everything written at or after `pos` (deflate did not help). */
static gboolean
out_rewind (OutFile *o, guint64 pos, GError **error)
{
  if (!out_flush (o, error))
    return FALSE;
  if (ftruncate (o->fd, (off_t) pos) != 0 ||
      lseek (o->fd, (off_t) pos, SEEK_SET) != (off_t) pos)
    {
      set_io_error (error, _("Could not write the archive"));
      return FALSE;
    }
  o->pos = pos;
  return TRUE;
}

/* Copy `len` bytes of `in_fd` starting at `in_off` to the output,
 * with copy_file_range() when the kernel/filesystem allows it and a
 * pread/write loop otherwise. */
static gboolean
out_copy_range (OutFile      *o,
                FrZipEditor  *ed,
                int           in_fd,
                guint64       in_off,
                guint64       len,
                guint64       progress_total,   /* reported for all of `len` */
                const gchar  *entry,
                GError      **error)
{
  gboolean try_cfr = TRUE;
  guint64 total = len, copied = 0, reported = 0;

  if (!out_flush (o, error))
    return FALSE;
  while (len > 0)
    {
      gsize chunk = (gsize) MIN (len, (guint64) COPY_CHUNK);
      gssize n = -1;

      if (cancelled (ed, error))
        return FALSE;
      if (try_cfr)
        {
          off_t off_in = (off_t) in_off;

          n = copy_file_range (in_fd, &off_in, o->fd, NULL, chunk, 0);
          if (n < 0)
            {
              if (errno == EINTR)
                continue;
              /* EXDEV/EINVAL/ENOSYS/EOPNOTSUPP…: use the loop. */
              try_cfr = FALSE;
              n = -1;
            }
          else if (n == 0)
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           _("The archive is damaged"));
              return FALSE;
            }
        }
      if (n < 0)
        {
          gsize part = MIN (chunk, (gsize) OUT_BUFFER);

          if (!pread_full (in_fd, in_off, o->buf, part))
            {
              g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           _("The archive is damaged"));
              return FALSE;
            }
          if (!write_full (o->fd, o->buf, part))
            {
              set_io_error (error, _("Could not write the archive"));
              return FALSE;
            }
          n = (gssize) part;
        }
      in_off += (guint64) n;
      len -= (guint64) n;
      o->pos += (guint64) n;
      copied += (guint64) n;
      if (ed->progress != NULL && total > 0)
        {
          /* Progress is counted in uncompressed bytes like the rest
           * of the application: scale the copied payload. */
          guint64 now = (guint64) ((double) progress_total * (double) copied / (double) total);

          if (now > reported)
            {
              ed->progress (now - reported, entry, ed->progress_data);
              reported = now;
            }
        }
    }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Parsing                                                            */

static void
zip_entry_clear (gpointer data)
{
  ZipEntry *e = data;

  g_free (e->name);
  g_free (e->extra);
  g_free (e->comment);
  g_free (e->key);
}

/* Walks the extra fields and returns the Zip64 one, if any. Tolerates
 * a few trailing bytes of junk like every other reader. */
static const guint8 *
find_extra (const guint8 *extra, gsize len, guint16 id, gsize *out_len)
{
  gsize pos = 0;

  while (pos + 4 <= len)
    {
      guint16 fid = rd16 (extra + pos);
      guint16 flen = rd16 (extra + pos + 2);

      if (pos + 4 + flen > len)
        break;
      if (fid == id)
        {
          *out_len = flen;
          return extra + pos + 4;
        }
      pos += 4 + flen;
    }
  return NULL;
}

/* Copies `extra` without the fields in `drop` (0-terminated list). */
static void
append_extra_without (GByteArray *out, const guint8 *extra, gsize len, const guint16 *drop)
{
  gsize pos = 0;

  while (pos + 4 <= len)
    {
      guint16 fid = rd16 (extra + pos);
      guint16 flen = rd16 (extra + pos + 2);
      gboolean skip = FALSE;

      if (pos + 4 + flen > len)
        break;
      for (const guint16 *d = drop; *d != 0; d++)
        if (*d == fid)
          skip = TRUE;
      if (!skip)
        g_byte_array_append (out, extra + pos, 4 + flen);
      pos += 4 + flen;
    }
}

static gboolean
parse_central_entry (FrZipEditor *ed, const guint8 *p, gsize avail, ZipEntry *e, gsize *consumed)
{
  gsize nlen, xlen, clen, total;

  if (avail < CENTRAL_LEN || rd32 (p) != SIG_CENTRAL)
    return FALSE;
  memset (e, 0, sizeof *e);
  e->version_made = rd16 (p + 4);
  e->version_needed = rd16 (p + 6);
  e->flags = rd16 (p + 8);
  e->method = rd16 (p + 10);
  e->dos_time = rd16 (p + 12);
  e->dos_date = rd16 (p + 14);
  e->crc = rd32 (p + 16);
  e->csize = rd32 (p + 20);
  e->usize = rd32 (p + 24);
  nlen = rd16 (p + 28);
  xlen = rd16 (p + 30);
  clen = rd16 (p + 32);
  e->int_attrs = rd16 (p + 36);
  e->ext_attrs = rd32 (p + 38);
  e->local_offset = rd32 (p + 42);
  total = CENTRAL_LEN + nlen + xlen + clen;
  if (total > avail || nlen == 0)
    return FALSE;
  if (rd16 (p + 34) != 0 && rd16 (p + 34) != 0xFFFF)
    return FALSE;                               /* multi-disk */

  e->name = g_memdup2 (p + CENTRAL_LEN, nlen);
  e->name_len = nlen;
  e->extra = g_memdup2 (p + CENTRAL_LEN + nlen, xlen);
  e->extra_len = xlen;
  e->comment = g_memdup2 (p + CENTRAL_LEN + nlen + xlen, clen);
  e->comment_len = clen;
  e->record = p;
  e->record_len = total;

  /* Zip64: the fields marked 0xFFFFFFFF live in the extra, in order. */
  {
    gsize zlen = 0;
    const guint8 *z = find_extra (e->extra, e->extra_len, EXTRA_ZIP64, &zlen);
    gsize zpos = 0;

    if (e->usize == 0xFFFFFFFFu)
      {
        if (z == NULL || zpos + 8 > zlen) return FALSE;
        e->usize = rd64 (z + zpos); zpos += 8;
      }
    if (e->csize == 0xFFFFFFFFu)
      {
        if (z == NULL || zpos + 8 > zlen) return FALSE;
        e->csize = rd64 (z + zpos); zpos += 8;
      }
    if (e->local_offset == 0xFFFFFFFFu)
      {
        if (z == NULL || zpos + 8 > zlen) return FALSE;
        e->local_offset = rd64 (z + zpos); zpos += 8;
      }
    if (rd16 (p + 34) == 0xFFFF)
      {
        if (z == NULL || zpos + 4 > zlen || rd32 (z + zpos) != 0) return FALSE;
      }
  }

  if (e->local_offset + LOCAL_LEN + nlen > ed->cd_offset)
    return FALSE;
  {
    gchar *name = g_strndup ((const gchar *) e->name, nlen);

    e->key = fr_archive_file_sanitize_path (name);
    g_free (name);
  }
  *consumed = total;
  return TRUE;
}

static const gchar *
entry_unsupported_reason (const ZipEntry *e)
{
  if (e->flags & FLAG_ENCRYPTED)
    return "encrypted entry";
  if (e->flags & FLAG_STRONG_CRYPT)
    return "strong encryption flag";
  if (e->flags & FLAG_PATCHED)
    return "patched data flag";
  if (e->method == METHOD_AES)
    return "AES encryption";
  return NULL;
}

/* Reads and validates the whole directory. */
static gboolean
parse_directory (FrZipEditor *ed, int fd, const gchar **reason)
{
  struct stat st;
  gsize tail_len, eocd_pos = 0;
  gboolean found = FALSE;
  guint64 n_entries, cd_size, cd_offset;
  const guint8 *eocd, *cd;
  gsize clen;

  if (fstat (fd, &st) != 0 || !S_ISREG (st.st_mode))
    {
      *reason = "not a regular file";
      return FALSE;
    }
  ed->file_size = (guint64) st.st_size;
  if (ed->file_size < EOCD_LEN)
    {
      *reason = "too small";
      return FALSE;
    }

  /* End record: last 22 bytes, or further back with a comment. */
  tail_len = (gsize) MIN (ed->file_size, (guint64) (EOCD_LEN + 0xFFFF + ZIP64_LOC_LEN + ZIP64_EOCD_LEN));
  {
    guint8 *probe = g_malloc (tail_len);
    gsize i;

    if (!pread_full (fd, ed->file_size - tail_len, probe, tail_len))
      {
        g_free (probe);
        *reason = "read error";
        return FALSE;
      }
    for (i = tail_len - EOCD_LEN + 1; i-- > 0;)
      {
        if (rd32 (probe + i) == SIG_EOCD &&
            (gsize) rd16 (probe + i + 20) == tail_len - i - EOCD_LEN)
          {
            found = TRUE;
            eocd_pos = i;
            break;
          }
      }
    if (!found)
      {
        g_free (probe);
        *reason = "no end-of-central-directory record";
        return FALSE;
      }
    eocd = probe + eocd_pos;
    /* Disk numbers: 0, or 0xFFFF as the Zip64 marker; anything else
     * is a multi-disk set. Entry counts must agree. */
    if ((rd16 (eocd + 4) != 0 && rd16 (eocd + 4) != 0xFFFF) ||
        (rd16 (eocd + 6) != 0 && rd16 (eocd + 6) != 0xFFFF) ||
        rd16 (eocd + 8) != rd16 (eocd + 10))
      {
        g_free (probe);
        *reason = "multi-disk archive";
        return FALSE;
      }
    n_entries = rd16 (eocd + 10);
    cd_size = rd32 (eocd + 12);
    cd_offset = rd32 (eocd + 16);
    clen = rd16 (eocd + 20);
    ed->comment = g_memdup2 (eocd + EOCD_LEN, clen);
    ed->comment_len = clen;

    /* Zip64 end records, when the locator sits right before. */
    if (eocd_pos >= ZIP64_LOC_LEN && rd32 (probe + eocd_pos - ZIP64_LOC_LEN) == SIG_ZIP64_LOC)
      {
        const guint8 *loc = probe + eocd_pos - ZIP64_LOC_LEN;
        guint64 z64_pos = rd64 (loc + 8);
        guint8 z64[ZIP64_EOCD_LEN];

        if (rd32 (loc + 4) != 0 || rd32 (loc + 16) != 1 ||
            z64_pos + ZIP64_EOCD_LEN > ed->file_size - tail_len + eocd_pos - ZIP64_LOC_LEN ||
            !pread_full (fd, z64_pos, z64, sizeof z64) ||
            rd32 (z64) != SIG_ZIP64_EOCD)
          {
            g_free (probe);
            *reason = "bad Zip64 end record";
            return FALSE;
          }
        if (rd32 (z64 + 16) != 0 || rd32 (z64 + 20) != 0 || rd64 (z64 + 24) != rd64 (z64 + 32))
          {
            g_free (probe);
            *reason = "multi-disk Zip64 archive";
            return FALSE;
          }
        n_entries = rd64 (z64 + 32);
        cd_size = rd64 (z64 + 40);
        cd_offset = rd64 (z64 + 48);
        /* The directory must end exactly at the Zip64 end record. */
        if (cd_offset + cd_size != z64_pos)
          {
            g_free (probe);
            *reason = "central directory does not end at the Zip64 record";
            return FALSE;
          }
      }
    else if (cd_offset + cd_size != ed->file_size - tail_len + eocd_pos)
      {
        g_free (probe);
        *reason = "central directory does not end at the end record (prepended data?)";
        return FALSE;
      }
    g_free (probe);
  }

  if (n_entries > MAX_ENTRIES || cd_size > MAX_CD_BYTES || cd_offset > ed->file_size)
    {
      *reason = "implausible directory size";
      return FALSE;
    }
  ed->cd_offset = cd_offset;
  ed->cd_size = cd_size;

  /* Everything from the directory to EOF, kept verbatim: it is what
   * an append overwrites (and restores on failure), and the raw
   * directory records are reused as they are. */
  ed->tail_len = (gsize) (ed->file_size - cd_offset);
  ed->tail = g_malloc (ed->tail_len);
  if (!pread_full (fd, cd_offset, ed->tail, ed->tail_len))
    {
      *reason = "read error";
      return FALSE;
    }
  cd = ed->tail;

  ed->entries = g_array_sized_new (FALSE, FALSE, sizeof (ZipEntry), (guint) n_entries);
  g_array_set_clear_func (ed->entries, zip_entry_clear);
  {
    gsize pos = 0;

    for (guint64 i = 0; i < n_entries; i++)
      {
        ZipEntry e;
        gsize used = 0;

        if (!parse_central_entry (ed, cd + pos, (gsize) cd_size - pos, &e, &used))
          {
            *reason = "malformed central directory entry";
            return FALSE;
          }
        if (entry_unsupported_reason (&e) != NULL)
          {
            *reason = entry_unsupported_reason (&e);
            zip_entry_clear (&e);
            return FALSE;
          }
        g_array_append_val (ed->entries, e);
        pos += used;
      }
    if (pos != cd_size)
      {
        *reason = "central directory size mismatch";
        return FALSE;
      }
  }
  return TRUE;
}

FrZipEditor *
fr_zip_editor_open (const gchar *path)
{
  FrZipEditor *ed;
  const gchar *reason = "unknown";
  int fd;

  if (!fr_zip_edit_enabled ())
    return NULL;
  fd = open (path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return NULL;

  ed = g_new0 (FrZipEditor, 1);
  ed->path = g_strdup (path);
  ed->in_fd = -1;
  ed->out.fd = -1;
  ed->level = -1;
  if (!parse_directory (ed, fd, &reason))
    {
      g_debug ("zip fast path: %s: %s - using libarchive", path, reason);
      close (fd);
      fr_zip_editor_free (ed);
      return NULL;
    }
  close (fd);
  return ed;
}

guint
fr_zip_editor_get_entry_count (FrZipEditor *editor)
{
  return editor->entries != NULL ? editor->entries->len : 0;
}

gboolean
fr_zip_editor_is_in_place (FrZipEditor *editor)
{
  return editor->in_place;
}

/* ------------------------------------------------------------------ */
/* Record builders                                                    */

static void
dos_datetime (gint64 mtime, guint16 *dos_time, guint16 *dos_date)
{
  time_t t = (time_t) mtime;
  struct tm tm;

  if (localtime_r (&t, &tm) == NULL || tm.tm_year + 1900 < 1980)
    {
      *dos_time = 0;
      *dos_date = (1 << 5) | 1;                 /* 1980-01-01 */
      return;
    }
  if (tm.tm_year + 1900 > 2107)
    {
      *dos_time = (23 << 11) | (59 << 5) | 29;
      *dos_date = (guint16) ((127 << 9) | (12 << 5) | 31);
      return;
    }
  *dos_time = (guint16) ((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
  *dos_date = (guint16) (((tm.tm_year + 1900 - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
}

static gboolean
name_needs_utf8_flag (const gchar *name)
{
  for (const gchar *p = name; *p != '\0'; p++)
    if ((guchar) *p >= 0x80)
      return g_utf8_validate (name, -1, NULL);
  return FALSE;
}

/* Info-ZIP "UT" extra: mtime only, same bytes locally and centrally. */
static void
append_ut_extra (GByteArray *b, gint64 mtime)
{
  if (mtime < G_MININT32 || mtime > G_MAXINT32)
    return;
  put16 (b, EXTRA_UT);
  put16 (b, 5);
  g_byte_array_append (b, (const guint8 *) "\x01", 1);
  put32 (b, (guint32) (gint32) mtime);
}

/* Central record for an entry this editor wrote (new or copied). The
 * Zip64 extra is emitted only for the fields that need it. */
static void
append_central_record (GByteArray    *cd,
                       guint16        version_made,
                       guint16        version_needed,
                       guint16        flags,
                       guint16        method,
                       guint16        dos_time,
                       guint16        dos_date,
                       guint32        crc,
                       guint64        csize,
                       guint64        usize,
                       guint64        local_offset,
                       guint16        int_attrs,
                       guint32        ext_attrs,
                       const guint8  *name,
                       gsize          name_len,
                       const guint8  *extra,
                       gsize          extra_len,
                       const guint8  *comment,
                       gsize          comment_len)
{
  GByteArray *z64 = g_byte_array_new ();
  gboolean need_z64;

  if (usize >= 0xFFFFFFFFu) put64 (z64, usize);
  if (csize >= 0xFFFFFFFFu) put64 (z64, csize);
  if (local_offset >= 0xFFFFFFFFu) put64 (z64, local_offset);
  need_z64 = z64->len > 0;
  if (need_z64)
    version_needed = MAX (version_needed, VERSION_ZIP64);

  put32 (cd, SIG_CENTRAL);
  put16 (cd, version_made);
  put16 (cd, version_needed);
  put16 (cd, flags);
  put16 (cd, method);
  put16 (cd, dos_time);
  put16 (cd, dos_date);
  put32 (cd, crc);
  put32 (cd, csize >= 0xFFFFFFFFu ? 0xFFFFFFFFu : (guint32) csize);
  put32 (cd, usize >= 0xFFFFFFFFu ? 0xFFFFFFFFu : (guint32) usize);
  put16 (cd, (guint16) name_len);
  put16 (cd, (guint16) (extra_len + (need_z64 ? 4 + z64->len : 0)));
  put16 (cd, (guint16) comment_len);
  put16 (cd, 0);                                /* disk */
  put16 (cd, int_attrs);
  put32 (cd, ext_attrs);
  put32 (cd, local_offset >= 0xFFFFFFFFu ? 0xFFFFFFFFu : (guint32) local_offset);
  g_byte_array_append (cd, name, name_len);
  if (extra_len > 0)
    g_byte_array_append (cd, extra, extra_len);
  if (need_z64)
    {
      put16 (cd, EXTRA_ZIP64);
      put16 (cd, (guint16) z64->len);
      g_byte_array_append (cd, z64->data, z64->len);
    }
  if (comment_len > 0)
    g_byte_array_append (cd, comment, comment_len);
  g_byte_array_unref (z64);
}

/* Local header. With `zip64` the 16-byte Zip64 extra (both sizes) is
 * present and the 32-bit size fields carry 0xFFFFFFFF. */
static void
append_local_header (GByteArray    *b,
                     guint16        version_needed,
                     guint16        flags,
                     guint16        method,
                     guint16        dos_time,
                     guint16        dos_date,
                     guint32        crc,
                     guint64        csize,
                     guint64        usize,
                     const guint8  *name,
                     gsize          name_len,
                     const guint8  *extra,
                     gsize          extra_len,
                     gboolean       zip64)
{
  put32 (b, SIG_LOCAL);
  put16 (b, zip64 ? MAX (version_needed, VERSION_ZIP64) : version_needed);
  put16 (b, flags);
  put16 (b, method);
  put16 (b, dos_time);
  put16 (b, dos_date);
  put32 (b, crc);
  put32 (b, zip64 ? 0xFFFFFFFFu : (guint32) csize);
  put32 (b, zip64 ? 0xFFFFFFFFu : (guint32) usize);
  put16 (b, (guint16) name_len);
  put16 (b, (guint16) (extra_len + (zip64 ? 20 : 0)));
  g_byte_array_append (b, name, name_len);
  if (extra_len > 0)
    g_byte_array_append (b, extra, extra_len);
  if (zip64)
    {
      put16 (b, EXTRA_ZIP64);
      put16 (b, 16);
      put64 (b, usize);
      put64 (b, csize);
    }
}

/* ------------------------------------------------------------------ */
/* Raw copy of an existing entry                                      */

static gboolean
copy_existing_entry (FrZipEditor *ed, const ZipEntry *e, const gchar *new_name, GError **error)
{
  guint8 lh[LOCAL_LEN];
  gsize lnlen, lxlen;
  guint8 *lextra = NULL;
  GByteArray *rec, *extra_out;
  const guint8 *name;
  gsize name_len;
  guint16 flags = e->flags & ~FLAG_DESCRIPTOR;
  guint64 data_off, local_offset;
  gboolean zip64;
  static const guint16 drop_plain[] = { EXTRA_ZIP64, 0 };
  static const guint16 drop_renamed[] = { EXTRA_ZIP64, EXTRA_UNICODE, 0 };
  const guint16 *drop = new_name != NULL ? drop_renamed : drop_plain;
  gchar *dir_name = NULL;

  if (!pread_full (ed->in_fd, e->local_offset, lh, sizeof lh) || rd32 (lh) != SIG_LOCAL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("The archive is damaged"));
      return FALSE;
    }
  lnlen = rd16 (lh + 26);
  lxlen = rd16 (lh + 28);
  data_off = e->local_offset + LOCAL_LEN + lnlen + lxlen;
  if (lnlen != e->name_len || data_off + e->csize > ed->cd_offset)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("The archive is damaged"));
      return FALSE;
    }
  if (lxlen > 0)
    {
      lextra = g_malloc (lxlen);
      if (!pread_full (ed->in_fd, e->local_offset + LOCAL_LEN + lnlen, lextra, lxlen))
        {
          g_free (lextra);
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       _("The archive is damaged"));
          return FALSE;
        }
    }

  if (new_name != NULL)
    {
      /* Folders keep their trailing slash. */
      if (e->name_len > 0 && e->name[e->name_len - 1] == '/')
        {
          dir_name = g_strconcat (new_name, "/", NULL);
          name = (const guint8 *) dir_name;
        }
      else
        name = (const guint8 *) new_name;
      name_len = strlen ((const gchar *) name);
      if (name_needs_utf8_flag ((const gchar *) name))
        flags |= FLAG_UTF8;
    }
  else
    {
      name = e->name;
      name_len = e->name_len;
    }

  zip64 = e->csize >= 0xFFFFFFFFu || e->usize >= 0xFFFFFFFFu;
  local_offset = ed->out.pos;

  /* Local header: sizes and CRC always filled in (no descriptor). */
  rec = g_byte_array_new ();
  extra_out = g_byte_array_new ();
  append_extra_without (extra_out, lextra, lxlen, drop);
  append_local_header (rec, e->version_needed, flags, e->method,
                       e->dos_time, e->dos_date, e->crc, e->csize, e->usize,
                       name, name_len, extra_out->data, extra_out->len, zip64);
  if (!out_write (&ed->out, rec->data, rec->len, error))
    goto fail;
  if (!out_copy_range (&ed->out, ed, ed->in_fd, data_off, e->csize, e->usize, e->key, error))
    goto fail;

  /* Central record. */
  g_byte_array_set_size (extra_out, 0);
  append_extra_without (extra_out, e->extra, e->extra_len, drop);
  append_central_record (ed->new_cd, e->version_made, e->version_needed, flags,
                         e->method, e->dos_time, e->dos_date, e->crc,
                         e->csize, e->usize, local_offset, e->int_attrs,
                         e->ext_attrs, name, name_len,
                         extra_out->data, extra_out->len,
                         e->comment, e->comment_len);
  ed->new_count++;

  g_byte_array_unref (rec);
  g_byte_array_unref (extra_out);
  g_free (lextra);
  g_free (dir_name);
  return TRUE;

fail:
  g_byte_array_unref (rec);
  g_byte_array_unref (extra_out);
  g_free (lextra);
  g_free (dir_name);
  return FALSE;
}

/* ------------------------------------------------------------------ */
/* Begin                                                              */

gboolean
fr_zip_editor_begin (FrZipEditor          *ed,
                     const FrZipEditRules *rules,
                     gint                  compression_level,
                     GCancellable         *cancellable,
                     FrZipProgressFunc     progress,
                     gpointer              progress_data,
                     GError              **error)
{
  gboolean rewrite = FALSE;
  struct stat st;

  g_return_val_if_fail (!ed->begun, FALSE);
  ed->begun = TRUE;
  ed->level = CLAMP (compression_level, -1, 9);
  ed->cancellable = cancellable != NULL ? g_object_ref (cancellable) : NULL;
  ed->progress = progress;
  ed->progress_data = progress_data;
  ed->new_cd = g_byte_array_new ();

  /* Decide: does any existing entry change? */
  for (guint i = 0; i < ed->entries->len && !rewrite; i++)
    {
      ZipEntry *e = &g_array_index (ed->entries, ZipEntry, i);

      if (e->key == NULL || rules == NULL)
        continue;
      if (rules->is_excluded != NULL && rules->is_excluded (e->key, rules->user_data))
        rewrite = TRUE;
      else if (rules->renamed != NULL)
        {
          gchar *n = rules->renamed (e->key, rules->user_data);

          if (n != NULL)
            rewrite = TRUE;
          g_free (n);
        }
    }

  ed->in_fd = open (ed->path, rewrite ? (O_RDONLY | O_CLOEXEC) : (O_RDWR | O_CLOEXEC));
  if (ed->in_fd < 0)
    {
      set_io_error (error, _("Could not open the archive"));
      return FALSE;
    }
  /* The file must not have changed since it was parsed. */
  if (fstat (ed->in_fd, &st) != 0 || (guint64) st.st_size != ed->file_size)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("The archive changed while it was being edited"));
      return FALSE;
    }

  if (!rewrite)
    {
      int fd = dup (ed->in_fd);

      if (fd < 0 || lseek (fd, (off_t) ed->cd_offset, SEEK_SET) != (off_t) ed->cd_offset)
        {
          set_io_error (error, _("Could not open the archive"));
          if (fd >= 0)
            close (fd);
          return FALSE;
        }
      ed->in_place = TRUE;
      out_init (&ed->out, fd, ed->cd_offset);
      g_debug ("zip fast path: appending to %s (%u entries kept in place)",
               ed->path, ed->entries->len);
      return TRUE;
    }

  /* Rewrite: temporary file next to the archive, same permissions. */
  ed->tmp_path = g_strconcat (ed->path, ".XXXXXX", NULL);
  {
    int fd = g_mkstemp (ed->tmp_path);

    if (fd < 0)
      {
        set_io_error (error, _("Could not create a temporary file"));
        g_clear_pointer (&ed->tmp_path, g_free);
        return FALSE;
      }
    (void) fchmod (fd, st.st_mode & 07777);
    out_init (&ed->out, fd, 0);
  }
  g_debug ("zip fast path: rewriting %s (%u entries) by raw copy",
           ed->path, ed->entries->len);

  for (guint i = 0; i < ed->entries->len; i++)
    {
      ZipEntry *e = &g_array_index (ed->entries, ZipEntry, i);
      gchar *new_name = NULL;

      if (cancelled (ed, error))
        return FALSE;
      if (e->key != NULL)
        {
          if (rules->is_excluded != NULL && rules->is_excluded (e->key, rules->user_data))
            continue;
          if (rules->renamed != NULL)
            new_name = rules->renamed (e->key, rules->user_data);
        }
      if (!copy_existing_entry (ed, e, new_name, error))
        {
          g_free (new_name);
          return FALSE;
        }
      g_free (new_name);
    }
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* New entries                                                        */

static gboolean
write_simple_entry (FrZipEditor  *ed,
                    const gchar  *archive_path,
                    const guint8 *data,
                    gsize         len,
                    guint32       ext_attrs,
                    gint64        mtime,
                    GError      **error)
{
  GByteArray *rec = g_byte_array_new ();
  GByteArray *extra = g_byte_array_new ();
  guint16 flags = name_needs_utf8_flag (archive_path) ? FLAG_UTF8 : 0;
  guint16 dos_time, dos_date;
  guint32 crc = len > 0 ? (guint32) crc32 (0, data, (uInt) len) : 0;
  guint64 local_offset = ed->out.pos;
  gboolean ok;

  if (cancelled (ed, error))
    {
      g_byte_array_unref (rec);
      g_byte_array_unref (extra);
      return FALSE;
    }
  dos_datetime (mtime, &dos_time, &dos_date);
  append_ut_extra (extra, mtime);
  append_local_header (rec, VERSION_DEFLATE, flags, METHOD_STORE, dos_time, dos_date,
                       crc, len, len, (const guint8 *) archive_path, strlen (archive_path),
                       extra->data, extra->len, FALSE);
  if (len > 0)
    g_byte_array_append (rec, data, len);
  ok = out_write (&ed->out, rec->data, rec->len, error);
  if (ok)
    {
      append_central_record (ed->new_cd, MADE_BY_UNIX | VERSION_DEFLATE, VERSION_DEFLATE,
                             flags, METHOD_STORE, dos_time, dos_date, crc, len, len,
                             local_offset, 0, ext_attrs,
                             (const guint8 *) archive_path, strlen (archive_path),
                             extra->data, extra->len, NULL, 0);
      ed->new_count++;
    }
  g_byte_array_unref (rec);
  g_byte_array_unref (extra);
  return ok;
}

gboolean
fr_zip_editor_add_dir (FrZipEditor  *ed,
                       const gchar  *archive_path,
                       guint32       mode,
                       gint64        mtime,
                       GError      **error)
{
  gchar *name = g_str_has_suffix (archive_path, "/")
                ? g_strdup (archive_path) : g_strconcat (archive_path, "/", NULL);
  guint32 ext = ((guint32) (S_IFDIR | (mode & 07777)) << 16) | 0x10;
  gboolean ok = write_simple_entry (ed, name, NULL, 0, ext, mtime, error);

  g_free (name);
  return ok;
}

gboolean
fr_zip_editor_add_symlink (FrZipEditor  *ed,
                           const gchar  *archive_path,
                           const gchar  *target,
                           gint64        mtime,
                           GError      **error)
{
  guint32 ext = (guint32) (S_IFLNK | 0777) << 16;

  return write_simple_entry (ed, archive_path, (const guint8 *) target,
                             strlen (target), ext, mtime, error);
}

/* Already-compressed formats: deflating them wastes CPU for nothing. */
static gboolean
extension_is_compressed (const gchar *name)
{
  static const gchar *const exts[] = {
    ".zip", ".jar", ".apk", ".7z", ".rar", ".gz", ".tgz", ".bz2", ".xz",
    ".txz", ".zst", ".lz4", ".lz", ".lzma", ".br", ".cab", ".deb", ".rpm",
    ".jpg", ".jpeg", ".png", ".gif", ".webp", ".avif", ".heic", ".jxl",
    ".mp3", ".aac", ".ogg", ".oga", ".opus", ".flac", ".m4a", ".wma",
    ".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".wmv", ".flv",
    ".pdf", ".docx", ".xlsx", ".pptx", ".odt", ".ods", ".odp", ".epub",
    ".woff", ".woff2", ".svgz", ".whl", ".crx", ".xpi", ".ipa", ".dmg",
    NULL
  };
  const gchar *dot = strrchr (name, '.');

  if (dot == NULL)
    return FALSE;
  for (guint i = 0; exts[i] != NULL; i++)
    if (g_ascii_strcasecmp (dot, exts[i]) == 0)
      return TRUE;
  return FALSE;
}

gboolean
fr_zip_editor_begin_file (FrZipEditor  *ed,
                          const gchar  *archive_path,
                          GFile        *source,
                          guint64       expected_size,
                          guint32       mode,
                          gint64        mtime,
                          GError      **error)
{
  GByteArray *rec, *extra;
  guint16 dos_time, dos_date;
  gboolean ok;

  g_return_val_if_fail (!ed->file_open, FALSE);
  if (cancelled (ed, error))
    return FALSE;

  ed->file_open = TRUE;
  ed->file_name = g_strdup (archive_path);
  ed->file_source = source != NULL ? g_object_ref (source) : NULL;
  ed->file_header_pos = ed->out.pos;
  ed->file_usize = 0;
  ed->file_csize = 0;
  ed->file_crc = 0;
  ed->file_mode = mode;
  ed->file_mtime = mtime;
  ed->file_flags = name_needs_utf8_flag (archive_path) ? FLAG_UTF8 : 0;
  ed->file_zip64 = expected_size >= ZIP64_RESERVE_SIZE;
  ed->file_method = (ed->level == 0 || extension_is_compressed (archive_path))
                    ? METHOD_STORE : METHOD_DEFLATE;

  if (ed->file_method == METHOD_DEFLATE)
    {
      memset (&ed->zs, 0, sizeof ed->zs);
      if (deflateInit2 (&ed->zs, ed->level < 0 ? Z_DEFAULT_COMPRESSION : ed->level,
                        Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       _("Could not initialise the compressor"));
          return FALSE;
        }
      ed->zs_active = TRUE;
      if (ed->zbuf == NULL)
        ed->zbuf = g_malloc (OUT_BUFFER);
    }

  /* Placeholder header: CRC and sizes are patched in end_file(). */
  dos_datetime (mtime, &dos_time, &dos_date);
  rec = g_byte_array_new ();
  extra = g_byte_array_new ();
  append_ut_extra (extra, mtime);
  append_local_header (rec, VERSION_DEFLATE, ed->file_flags, ed->file_method,
                       dos_time, dos_date, 0, 0, 0,
                       (const guint8 *) archive_path, strlen (archive_path),
                       extra->data, extra->len, ed->file_zip64);
  ed->file_local_len = rec->len;
  ok = out_write (&ed->out, rec->data, rec->len, error);
  ed->file_data_pos = ed->out.pos;
  g_byte_array_unref (rec);
  g_byte_array_unref (extra);
  return ok;
}

static gboolean
deflate_chunk (FrZipEditor *ed, const void *data, gsize len, int flush, GError **error)
{
  ed->zs.next_in = (Bytef *) data;
  ed->zs.avail_in = (uInt) len;
  do
    {
      int r;
      gsize produced;

      ed->zs.next_out = ed->zbuf;
      ed->zs.avail_out = OUT_BUFFER;
      r = deflate (&ed->zs, flush);
      if (r == Z_STREAM_ERROR)
        {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "deflate: stream error");
          return FALSE;
        }
      produced = OUT_BUFFER - ed->zs.avail_out;
      if (produced > 0)
        {
          if (!out_write (&ed->out, ed->zbuf, produced, error))
            return FALSE;
          ed->file_csize += produced;
        }
      if (flush == Z_FINISH && r == Z_STREAM_END)
        break;
    }
  while (ed->zs.avail_out == 0 || ed->zs.avail_in > 0);
  return TRUE;
}

gboolean
fr_zip_editor_write (FrZipEditor  *ed,
                     const void   *data,
                     gsize         len,
                     GError      **error)
{
  const guint8 *p = data;

  g_return_val_if_fail (ed->file_open, FALSE);
  if (len == 0)
    return TRUE;
  if (cancelled (ed, error))
    return FALSE;

  ed->file_usize += len;
  /* crc32() and deflate() take 32-bit lengths: feed them in pieces. */
  while (len > 0)
    {
      gsize n = MIN (len, (gsize) (1u << 30));

      ed->file_crc = (guint32) crc32 (ed->file_crc, p, (uInt) n);
      if (ed->file_method == METHOD_DEFLATE)
        {
          if (!deflate_chunk (ed, p, n, Z_NO_FLUSH, error))
            return FALSE;
        }
      else
        {
          if (!out_write (&ed->out, p, n, error))
            return FALSE;
          ed->file_csize += n;
        }
      p += n;
      len -= n;
    }
  return TRUE;
}

/* Deflate made the file bigger: store it instead, re-reading the
 * source. Only possible when the caller gave us a GFile. */
static gboolean
store_instead (FrZipEditor *ed, GError **error)
{
  GInputStream *in;
  guint8 *buf;
  guint64 total = 0;
  guint32 crc = 0;

  if (ed->file_source == NULL)
    return TRUE;                              /* keep the deflate result */
  in = G_INPUT_STREAM (g_file_read (ed->file_source, ed->cancellable, error));
  if (in == NULL)
    return FALSE;
  if (!out_rewind (&ed->out, ed->file_data_pos, error))
    {
      g_object_unref (in);
      return FALSE;
    }
  buf = g_malloc (OUT_BUFFER);
  for (;;)
    {
      gssize n = g_input_stream_read (in, buf, OUT_BUFFER, ed->cancellable, error);

      if (n < 0)
        {
          g_free (buf);
          g_object_unref (in);
          return FALSE;
        }
      if (n == 0)
        break;
      crc = (guint32) crc32 (crc, buf, (uInt) n);
      total += (guint64) n;
      if (!out_write (&ed->out, buf, (gsize) n, error))
        {
          g_free (buf);
          g_object_unref (in);
          return FALSE;
        }
    }
  g_free (buf);
  g_object_unref (in);
  if (total != ed->file_usize || crc != ed->file_crc)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("“%s” changed while it was being added"), ed->file_name);
      return FALSE;
    }
  ed->file_method = METHOD_STORE;
  ed->file_csize = total;
  return TRUE;
}

gboolean
fr_zip_editor_end_file (FrZipEditor  *ed,
                        GError      **error)
{
  GByteArray *rec, *extra;
  guint16 dos_time, dos_date;
  guint32 ext_attrs;
  gboolean ok = FALSE;

  g_return_val_if_fail (ed->file_open, FALSE);

  if (ed->file_method == METHOD_DEFLATE)
    {
      if (!deflate_chunk (ed, NULL, 0, Z_FINISH, error))
        goto out;
      deflateEnd (&ed->zs);
      ed->zs_active = FALSE;
      if (ed->file_csize >= ed->file_usize && !store_instead (ed, error))
        goto out;
    }
  if ((ed->file_csize >= 0xFFFFFFFFu || ed->file_usize >= 0xFFFFFFFFu) && !ed->file_zip64)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                   _("“%s” grew past 4 GiB while it was being added"), ed->file_name);
      goto out;
    }

  /* Patch the local header with the real method, CRC and sizes. */
  dos_datetime (ed->file_mtime, &dos_time, &dos_date);
  rec = g_byte_array_new ();
  extra = g_byte_array_new ();
  append_ut_extra (extra, ed->file_mtime);
  append_local_header (rec, VERSION_DEFLATE, ed->file_flags, ed->file_method,
                       dos_time, dos_date, ed->file_crc, ed->file_csize, ed->file_usize,
                       (const guint8 *) ed->file_name, strlen (ed->file_name),
                       extra->data, extra->len, ed->file_zip64);
  g_assert (rec->len == ed->file_local_len);
  ok = out_patch (&ed->out, ed->file_header_pos, rec->data, rec->len, error);
  if (ok)
    {
      ext_attrs = (guint32) (S_IFREG | (ed->file_mode & 07777)) << 16;
      append_central_record (ed->new_cd, MADE_BY_UNIX | VERSION_DEFLATE, VERSION_DEFLATE,
                             ed->file_flags, ed->file_method, dos_time, dos_date,
                             ed->file_crc, ed->file_csize, ed->file_usize,
                             ed->file_header_pos, 0, ext_attrs,
                             (const guint8 *) ed->file_name, strlen (ed->file_name),
                             extra->data, extra->len, NULL, 0);
      ed->new_count++;
    }
  g_byte_array_unref (rec);
  g_byte_array_unref (extra);

out:
  if (ed->zs_active)
    {
      deflateEnd (&ed->zs);
      ed->zs_active = FALSE;
    }
  g_clear_pointer (&ed->file_name, g_free);
  g_clear_object (&ed->file_source);
  ed->file_open = FALSE;
  return ok;
}

/* ------------------------------------------------------------------ */
/* Commit / abort                                                     */

static gboolean
restore_tail (FrZipEditor *ed)
{
  int fd = ed->in_fd;

  if (fd < 0)
    return FALSE;
  if (!pwrite_full (fd, ed->cd_offset, ed->tail, ed->tail_len))
    return FALSE;
  if (ftruncate (fd, (off_t) ed->file_size) != 0)
    return FALSE;
  (void) fsync (fd);
  return TRUE;
}

gboolean
fr_zip_editor_set_comment (FrZipEditor  *ed,
                           const gchar  *comment,
                           GError      **error)
{
  gsize len = comment != NULL ? strlen (comment) : 0;

  if (len > 0xFFFF)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   _("The archive comment is too long"));
      return FALSE;
    }
  g_free (ed->comment);
  ed->comment = len > 0 ? g_memdup2 (comment, len) : NULL;
  ed->comment_len = len;
  return TRUE;
}

gboolean
fr_zip_set_comment (const gchar  *path,
                    const gchar  *comment,
                    GError      **error)
{
  FrZipEditor *ed = fr_zip_editor_open (path);
  gboolean ok;

  if (ed == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   _("This archive cannot be edited in place"));
      return FALSE;
    }
  ok = fr_zip_editor_begin (ed, NULL, -1, NULL, NULL, NULL, error) &&
       fr_zip_editor_set_comment (ed, comment, error) &&
       fr_zip_editor_commit (ed, error);
  if (!ok)
    fr_zip_editor_abort (ed);
  fr_zip_editor_free (ed);
  return ok;
}

gboolean
fr_zip_editor_commit (FrZipEditor  *ed,
                      GError      **error)
{
  GByteArray *end = g_byte_array_new ();
  guint64 cd_offset, cd_size, total;
  gboolean zip64;

  g_return_val_if_fail (ed->begun && !ed->committed && !ed->file_open, FALSE);
  if (cancelled (ed, error))
    goto fail;

  cd_offset = ed->out.pos;
  total = ed->new_count;
  cd_size = ed->new_cd->len;
  if (ed->in_place)
    {
      /* Old records verbatim, then the new ones. */
      if (!out_write (&ed->out, ed->tail, (gsize) ed->cd_size, error))
        goto fail;
      cd_size += ed->cd_size;
      total += ed->entries->len;
    }
  if (!out_write (&ed->out, ed->new_cd->data, ed->new_cd->len, error))
    goto fail;

  zip64 = total >= 0xFFFF || cd_size >= 0xFFFFFFFFu || cd_offset >= 0xFFFFFFFFu;
  if (zip64)
    {
      guint64 z64_pos = ed->out.pos;

      put32 (end, SIG_ZIP64_EOCD);
      put64 (end, ZIP64_EOCD_LEN - 12);
      put16 (end, MADE_BY_UNIX | VERSION_ZIP64);
      put16 (end, VERSION_ZIP64);
      put32 (end, 0);
      put32 (end, 0);
      put64 (end, total);
      put64 (end, total);
      put64 (end, cd_size);
      put64 (end, cd_offset);
      put32 (end, SIG_ZIP64_LOC);
      put32 (end, 0);
      put64 (end, z64_pos);
      put32 (end, 1);
    }
  put32 (end, SIG_EOCD);
  put16 (end, 0);
  put16 (end, 0);
  put16 (end, total >= 0xFFFF ? 0xFFFF : (guint16) total);
  put16 (end, total >= 0xFFFF ? 0xFFFF : (guint16) total);
  put32 (end, cd_size >= 0xFFFFFFFFu ? 0xFFFFFFFFu : (guint32) cd_size);
  put32 (end, cd_offset >= 0xFFFFFFFFu ? 0xFFFFFFFFu : (guint32) cd_offset);
  put16 (end, (guint16) ed->comment_len);
  if (ed->comment_len > 0)
    g_byte_array_append (end, ed->comment, ed->comment_len);
  if (!out_write (&ed->out, end->data, end->len, error) ||
      !out_flush (&ed->out, error))
    goto fail;

  if (ed->in_place)
    {
      if (ftruncate (ed->out.fd, (off_t) ed->out.pos) != 0 || fsync (ed->out.fd) != 0)
        {
          set_io_error (error, _("Could not write the archive"));
          goto fail;
        }
    }
  else
    {
      gchar *dir;
      int dfd;

      if (fsync (ed->out.fd) != 0)
        {
          set_io_error (error, _("Could not write the archive"));
          goto fail;
        }
      if (g_rename (ed->tmp_path, ed->path) != 0)
        {
          set_io_error (error, _("Could not replace the archive"));
          goto fail;
        }
      g_clear_pointer (&ed->tmp_path, g_free);
      /* Make the rename durable too. */
      dir = g_path_get_dirname (ed->path);
      dfd = open (dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
      if (dfd >= 0)
        {
          (void) fsync (dfd);
          close (dfd);
        }
      g_free (dir);
    }
  ed->committed = TRUE;
  g_byte_array_unref (end);
  return TRUE;

fail:
  g_byte_array_unref (end);
  fr_zip_editor_abort (ed);
  return FALSE;
}

void
fr_zip_editor_abort (FrZipEditor *ed)
{
  if (!ed->begun || ed->committed)
    return;
  if (ed->zs_active)
    {
      deflateEnd (&ed->zs);
      ed->zs_active = FALSE;
    }
  ed->file_open = FALSE;
  g_clear_pointer (&ed->file_name, g_free);
  g_clear_object (&ed->file_source);
  if (ed->out.fd >= 0)
    {
      ed->out.len = 0;
      if (ed->in_place)
        {
          if (!restore_tail (ed))
            g_warning ("zip fast path: could not restore the directory of %s", ed->path);
        }
      out_clear (&ed->out);
    }
  if (ed->tmp_path != NULL)
    {
      g_unlink (ed->tmp_path);
      g_clear_pointer (&ed->tmp_path, g_free);
    }
  ed->committed = TRUE;        /* nothing more to undo */
}

void
fr_zip_editor_free (FrZipEditor *ed)
{
  if (ed == NULL)
    return;
  fr_zip_editor_abort (ed);
  if (ed->out.fd >= 0)
    out_clear (&ed->out);
  else
    g_clear_pointer (&ed->out.buf, g_free);
  if (ed->in_fd >= 0)
    close (ed->in_fd);
  g_clear_object (&ed->cancellable);
  if (ed->new_cd != NULL)
    g_byte_array_unref (ed->new_cd);
  if (ed->entries != NULL)
    g_array_unref (ed->entries);
  g_free (ed->tail);
  g_free (ed->comment);
  g_free (ed->zbuf);
  g_free (ed->path);
  g_free (ed->tmp_path);
  g_free (ed);
}
