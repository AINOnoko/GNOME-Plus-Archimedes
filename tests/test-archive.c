/*
 * test-archive.c — roundtrip test for the libarchive backend.
 *
 * Exercises FrArchive without any GUI: create, add, load, extract,
 * rename, delete, integrity test, tar.gz and encrypted ZIP.
 * Run with `meson test`.
 */
#include "../src/fr-archive.h"
#include "../src/fr-zip-edit.h"
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef HAVE_LZMA_MT
#include <lzma.h>
#endif

static GMainLoop *loop;
static int failures = 0;
#define CHECK(cond,msg) do{ if(!(cond)){ printf("FAIL: %s\n",msg); failures++; } else printf("ok: %s\n",msg);}while(0)

typedef struct { GAsyncResult *result; } Wait;
static void wait_cb (GObject *o, GAsyncResult *r, gpointer u) {
  (void)o; ((Wait*)u)->result = g_object_ref(r); g_main_loop_quit(loop);
}

static gboolean find_path (FrArchive *ar, const gchar *path) {
  GListStore *s = fr_archive_get_files(ar);
  guint n = g_list_model_get_n_items(G_LIST_MODEL(s));
  for (guint i=0;i<n;i++) {
    FrArchiveFile *f = g_list_model_get_item(G_LIST_MODEL(s), i);
    const gchar *p = fr_archive_file_get_full_path(f);
    gboolean found = g_strcmp0(p,path)==0;
    if (found) printf("  entry: %s dir=%d size=%" G_GUINT64_FORMAT "\n", p, fr_archive_file_get_is_directory(f), fr_archive_file_get_size(f));
    g_object_unref(f);
    if (found) return TRUE;
  }
  return FALSE;
}
static FrArchiveFile *get_path_obj (FrArchive *ar, const gchar *path) {
  GListStore *s = fr_archive_get_files(ar);
  guint n = g_list_model_get_n_items(G_LIST_MODEL(s));
  for (guint i=0;i<n;i++) {
    FrArchiveFile *f = g_list_model_get_item(G_LIST_MODEL(s), i);
    if (g_strcmp0(fr_archive_file_get_full_path(f),path)==0) return f;
    g_object_unref(f);
  }
  return NULL;
}


static gboolean load_sync (FrArchive *ar, const gchar *password, GError **error) {
  Wait w = {NULL};
  gboolean ok;
  fr_archive_load_async(ar, password, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar, w.result, error);
  g_clear_object(&w.result);
  return ok;
}

/* Write a hand-crafted, uncompressed ZIP (stored entries) so the
 * test does not depend on any external tool. `symlink_target`, when
 * not NULL, makes the entry a symbolic link (unix mode in the
 * external attributes, like Info-ZIP does). */
typedef struct { const gchar *name; const gchar *data; const gchar *symlink_target; } ZipSpec;

static guint32 crc32_of (const guint8 *buf, gsize len) {
  guint32 crc = 0xffffffffu;
  for (gsize i = 0; i < len; i++) {
    crc ^= buf[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
  }
  return crc ^ 0xffffffffu;
}
static void put16 (GByteArray *b, guint16 v) { guint8 x[2] = { v & 0xff, v >> 8 }; g_byte_array_append(b, x, 2); }
static void put32 (GByteArray *b, guint32 v) { guint8 x[4] = { v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, v >> 24 }; g_byte_array_append(b, x, 4); }

static void write_zip (const gchar *path, const ZipSpec *specs, guint n) {
  GByteArray *out = g_byte_array_new ();
  GByteArray *cd = g_byte_array_new ();
  for (guint i = 0; i < n; i++) {
    const gchar *data = specs[i].symlink_target ? specs[i].symlink_target : specs[i].data;
    gsize dlen = strlen (data), nlen = strlen (specs[i].name);
    guint32 crc = crc32_of ((const guint8 *) data, dlen);
    guint32 offset = out->len;
    guint32 attrs = specs[i].symlink_target ? (0120777u << 16) : (0100644u << 16);
    /* local header */
    put32(out, 0x04034b50); put16(out, 20); put16(out, 0x0800); put16(out, 0);
    put16(out, 0); put16(out, 0x21); put32(out, crc); put32(out, dlen); put32(out, dlen);
    put16(out, nlen); put16(out, 0);
    g_byte_array_append (out, (const guint8 *) specs[i].name, nlen);
    g_byte_array_append (out, (const guint8 *) data, dlen);
    /* central directory */
    put32(cd, 0x02014b50); put16(cd, 0x031e); put16(cd, 20); put16(cd, 0x0800); put16(cd, 0);
    put16(cd, 0); put16(cd, 0x21); put32(cd, crc); put32(cd, dlen); put32(cd, dlen);
    put16(cd, nlen); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0);
    put32(cd, attrs); put32(cd, offset);
    g_byte_array_append (cd, (const guint8 *) specs[i].name, nlen);
  }
  guint32 cd_offset = out->len;
  g_byte_array_append (out, cd->data, cd->len);
  put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, n); put16(out, n);
  put32(out, cd->len); put32(out, cd_offset); put16(out, 0);
  g_file_set_contents (path, (const gchar *) out->data, out->len, NULL);
  g_byte_array_unref (out);
  g_byte_array_unref (cd);
}

static void run_security_checks (const gchar *root, const gchar *fa) {
  GError *error = NULL;
  Wait w = {NULL};
  gboolean ok;

  /* 1. sanitize_path */
  gchar *s;
  s = fr_archive_file_sanitize_path("../../etc/passwd"); CHECK(s == NULL, "sanitize rejects ../");
  s = fr_archive_file_sanitize_path("a/../../b");        CHECK(s == NULL, "sanitize rejects inner ..");
  s = fr_archive_file_sanitize_path("/etc/passwd");      CHECK(g_strcmp0(s, "etc/passwd") == 0, "sanitize strips leading /"); g_free(s);
  s = fr_archive_file_sanitize_path("./a//b/./c/");      CHECK(g_strcmp0(s, "a/b/c") == 0, "sanitize collapses ./ and //"); g_free(s);
  s = fr_archive_file_sanitize_path("./");               CHECK(s == NULL, "sanitize rejects empty");

  /* 2. Zip Slip: a "../" entry must be hidden by the loader and an
   *    explicit escape target must be refused by the extractor. */
  gchar *evil_zip = g_build_filename(root, "evil.zip", NULL);
  gchar *victim = g_build_filename(root, "pwned.txt", NULL);
  ZipSpec evil[] = {
    { "../pwned.txt", "owned\n", NULL },
    { "/abs/path.txt", "abs\n", NULL },
    { "ok.txt", "fine\n", NULL },
  };
  write_zip(evil_zip, evil, G_N_ELEMENTS(evil));
  FrArchive *ev = fr_archive_new();
  GFile *evf = g_file_new_for_path(evil_zip);
  fr_archive_set_file(ev, evf);
  ok = load_sync(ev, NULL, &error);
  CHECK(ok, "load evil zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  CHECK(!find_path(ev, "../pwned.txt"), "../ entry is not listed");
  CHECK(find_path(ev, "abs/path.txt"), "absolute entry is listed relative");
  CHECK(find_path(ev, "ok.txt"), "normal entry listed");

  gchar *dest = g_build_filename(root, "evil-out", NULL);
  g_mkdir_with_parents(dest, 0755);
  FrArchiveFile *okobj = get_path_obj(ev, "ok.txt");
  GPtrArray *items = g_ptr_array_new_with_free_func(fr_extract_item_free);
  g_ptr_array_add(items, fr_extract_item_new(okobj, victim));   /* target outside dest */
  fr_archive_extract_async(ev, dest, items, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_extract_finish(ev, w.result, &error);
  CHECK(!ok && !g_file_test(victim, G_FILE_TEST_EXISTS), "extractor refuses target outside destination");
  if(error){printf("  (expected) err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  g_ptr_array_free(items, TRUE);

  gchar *inside = g_build_filename(dest, "ok.txt", NULL);
  items = g_ptr_array_new_with_free_func(fr_extract_item_free);
  g_ptr_array_add(items, fr_extract_item_new(okobj, inside));
  fr_archive_extract_async(ev, dest, items, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_extract_finish(ev, w.result, &error);
  CHECK(ok && g_file_test(inside, G_FILE_TEST_IS_REGULAR), "extractor accepts target inside destination");
  if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  g_ptr_array_free(items, TRUE);
  g_object_unref(okobj);
  g_free(inside); g_free(dest); g_free(victim); g_free(evil_zip);
  g_object_unref(evf); g_object_unref(ev);

  /* 3. Symlink attack: "lnk -> <outside dir>" followed by "lnk/x.txt" */
  gchar *outside = g_build_filename(root, "outside", NULL);
  g_mkdir_with_parents(outside, 0755);
  gchar *sl_zip = g_build_filename(root, "symlink.zip", NULL);
  ZipSpec sl[] = {
    { "lnk", NULL, outside },
    { "lnk/x.txt", "through the link\n", NULL },
  };
  write_zip(sl_zip, sl, G_N_ELEMENTS(sl));
  FrArchive *sa = fr_archive_new();
  GFile *saf = g_file_new_for_path(sl_zip);
  fr_archive_set_file(sa, saf);
  ok = load_sync(sa, NULL, &error);
  CHECK(ok, "load symlink zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  FrArchiveFile *lnk = get_path_obj(sa, "lnk");
  FrArchiveFile *lx = get_path_obj(sa, "lnk/x.txt");
  CHECK(lnk && fr_archive_file_get_is_link(lnk), "symlink entry recognised as link");
  gchar *sdest = g_build_filename(root, "sl-out", NULL);
  g_mkdir_with_parents(sdest, 0755);
  items = g_ptr_array_new_with_free_func(fr_extract_item_free);
  gchar *t1 = g_build_filename(sdest, "lnk", NULL);
  gchar *t2 = g_build_filename(sdest, "lnk", "x.txt", NULL);
  if (lnk) g_ptr_array_add(items, fr_extract_item_new(lnk, t1));
  if (lx)  g_ptr_array_add(items, fr_extract_item_new(lx, t2));
  fr_archive_extract_async(sa, sdest, items, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_extract_finish(sa, w.result, &error);
  gchar *escaped = g_build_filename(outside, "x.txt", NULL);
  CHECK(!ok, "extraction through symlink is refused");
  CHECK(!g_file_test(escaped, G_FILE_TEST_EXISTS), "nothing written outside through the link");
  if(error){printf("  (expected) err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  g_ptr_array_free(items, TRUE);
  g_free(t1); g_free(t2); g_free(escaped); g_free(sdest); g_free(outside); g_free(sl_zip);
  if (lnk) g_object_unref(lnk);
  if (lx) g_object_unref(lx);
  g_object_unref(saf); g_object_unref(sa);

  /* 4. Deleting a folder removes its children; adding replaces. */
  FrArchive *da = fr_archive_new();
  gchar *dzip = g_build_filename(root, "dirs.zip", NULL);
  GFile *dzf = g_file_new_for_path(dzip);
  FrArchiveOptions *dopt = fr_archive_options_new("zip", 1, NULL);
  fr_archive_create_async(da, dzf, dopt, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_create_finish(da, w.result, &error);
  g_clear_object(&w.result);
  fr_archive_options_free(dopt);
  gchar *indir = g_build_filename(root, "input", NULL);
  GList *add = g_list_append(NULL, g_file_new_for_path(indir));
  fr_archive_add_async(da, add, "", NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_add_finish(da, w.result, &error);
  g_clear_object(&w.result);
  CHECK(ok && load_sync(da, NULL, &error) && find_path(da, "input/sub/b.txt"), "folder added recursively");
  if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  /* add the same folder again: no duplicates */
  fr_archive_add_async(da, add, "", NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_add_finish(da, w.result, &error);
  g_clear_object(&w.result);
  guint before = fr_archive_get_file_count(da);
  ok = ok && load_sync(da, NULL, &error);
  CHECK(ok && fr_archive_get_file_count(da) == before, "re-adding replaces instead of duplicating");
  if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_list_free_full(add, g_object_unref);
  /* delete the "input/sub" folder */
  FrArchiveFile *subobj = get_path_obj(da, "input/sub");
  GPtrArray *del = g_ptr_array_new();
  g_ptr_array_add(del, subobj);
  fr_archive_delete_async(da, del, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_delete_finish(da, w.result, &error);
  g_clear_object(&w.result);
  g_ptr_array_free(del, TRUE);
  if (subobj) g_object_unref(subobj);
  ok = ok && load_sync(da, NULL, &error);
  CHECK(ok && !find_path(da, "input/sub/b.txt") && !find_path(da, "input/sub") && find_path(da, "input/a.txt"),
        "deleting a folder removes its contents only");
  if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  /* rename rejects unsafe names */
  FrArchiveFile *aobj2 = get_path_obj(da, "input/a.txt");
  fr_archive_rename_async(da, aobj2, "../escape.txt", NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_rename_finish(da, w.result, &error);
  CHECK(!ok, "rename to ../ is rejected");
  if(error){printf("  (expected) err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  if (aobj2) g_object_unref(aobj2);
  g_free(indir); g_free(dzip);
  g_object_unref(dzf); g_object_unref(da);
  (void) fa;
}

/* fr_archive_collect_extract_items(): selection expansion must match
 * the old nested-loop semantics — descendants follow the first
 * selected ancestor, nothing is listed twice, unsafe names are
 * skipped, NULL roots skip their top entry. */
static void run_collect_checks (const gchar *root) {
  gchar *zip = g_build_path("/", root, "collect.zip", NULL);
  ZipSpec specs[] = {
    { "a/",        "",   NULL },
    { "a/x.txt",   "x",  NULL },
    { "a/b/",      "",   NULL },
    { "a/b/y.txt", "y",  NULL },
    { "a/b/c/z.txt","z", NULL },
    { "ab/w.txt",  "w",  NULL },   /* shares the prefix "a" but is not inside a/ */
    { "top.txt",   "t",  NULL },
  };
  write_zip(zip, specs, G_N_ELEMENTS(specs));
  FrArchive *ar = fr_archive_new();
  GFile *f = g_file_new_for_path(zip);
  fr_archive_set_file(ar, f);
  GError *error = NULL;
  gboolean ok = load_sync(ar, NULL, &error);
  CHECK(ok, "collect: load archive");
  if (error) { printf("  err=%s\n", error->message); g_clear_error(&error); }

  FrArchiveFile *a = get_path_obj(ar, "a");
  FrArchiveFile *ab = get_path_obj(ar, "a/b");
  FrArchiveFile *top = get_path_obj(ar, "top.txt");
  CHECK(a && ab && top, "collect: entries present");

  /* a first, then a/b: everything below a/b goes under a's root */
  GPtrArray *tops = g_ptr_array_new();
  GPtrArray *roots = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(tops, a);   g_ptr_array_add(roots, g_strdup("/dest/a"));
  g_ptr_array_add(tops, ab);  g_ptr_array_add(roots, g_strdup("/dest/b-alone"));
  g_ptr_array_add(tops, top); g_ptr_array_add(roots, NULL);
  GPtrArray *items = fr_archive_collect_extract_items(ar, tops, roots);
  CHECK(items && items->len == 6, "collect: a + a/b (+ skipped top) -> 6 items (incl. implicit a/b/c)");
  if (items) {
    GHashTable *map = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < items->len; i++) {
      FrExtractItem *it = g_ptr_array_index(items, i);
      g_hash_table_insert(map, (gpointer) fr_archive_file_get_full_path(it->file), it->target_path);
    }
    CHECK(g_strcmp0(g_hash_table_lookup(map, "a/b/c/z.txt"), "/dest/a/b/c/z.txt") == 0,
          "collect: nested entry follows the first selected ancestor");
    CHECK(g_strcmp0(g_hash_table_lookup(map, "a/b"), "/dest/b-alone") == 0,
          "collect: explicitly selected a/b keeps its own root");
    CHECK(g_hash_table_lookup(map, "ab/w.txt") == NULL, "collect: prefix 'ab' is not a descendant of 'a'");
    CHECK(g_hash_table_lookup(map, "top.txt") == NULL, "collect: NULL root skips the entry");
    CHECK(g_strcmp0(g_hash_table_lookup(map, "a/b/c"), "/dest/a/b/c") == 0,
          "collect: implicit directory a/b/c is listed once");
    g_hash_table_destroy(map);
    g_ptr_array_free(items, TRUE);
  }
  g_ptr_array_set_size(tops, 0); g_ptr_array_set_size(roots, 0);

  /* reversed order: a/b first -> its subtree belongs to a/b's root */
  g_ptr_array_add(tops, ab);  g_ptr_array_add(roots, g_strdup("/dest/b-alone"));
  g_ptr_array_add(tops, a);   g_ptr_array_add(roots, g_strdup("/dest/a"));
  items = fr_archive_collect_extract_items(ar, tops, roots);
  CHECK(items && items->len == 6, "collect: reversed order -> 6 items");
  if (items) {
    gboolean found = FALSE;
    for (guint i = 0; i < items->len; i++) {
      FrExtractItem *it = g_ptr_array_index(items, i);
      if (g_strcmp0(fr_archive_file_get_full_path(it->file), "a/b/c/z.txt") == 0)
        found = g_strcmp0(it->target_path, "/dest/b-alone/c/z.txt") == 0;
    }
    CHECK(found, "collect: reversed order -> nested entry under a/b's root");
    g_ptr_array_free(items, TRUE);
  }
  g_ptr_array_free(tops, TRUE); g_ptr_array_unref(roots);
  g_object_unref(a); g_object_unref(ab); g_object_unref(top);
  g_object_unref(f); g_object_unref(ar); g_free(zip);
}

/* Zero-copy extraction must still produce byte-identical output,
 * including sparse tar entries (holes in the middle and at the end). */
static void run_sparse_checks (const gchar *root) {
  gchar *tar_path = g_build_path("/", root, "sparse.tar", NULL);
  gchar *src_dir = g_build_path("/", root, "sparse-src", NULL);
  gchar *src = g_build_path("/", src_dir, "holes.bin", NULL);
  gchar *out_dir = g_build_path("/", root, "sparse-out", NULL);
  gchar *tar_prog = g_find_program_in_path("tar");
  if (tar_prog == NULL) { printf("skip: sparse checks (no tar)\n"); goto done; }
  g_mkdir_with_parents(src_dir, 0755);
  g_mkdir_with_parents(out_dir, 0755);
  {
    /* 1 MiB hole, 4 KiB data, 1 MiB hole, 4 KiB data, 1 MiB trailing hole */
    FILE *fp = fopen(src, "wb");
    char data[4096]; memset(data, 'S', sizeof data);
    fseek(fp, 1 << 20, SEEK_SET); fwrite(data, 1, sizeof data, fp);
    fseek(fp, (2 << 20) + 4096, SEEK_SET); fwrite(data, 1, sizeof data, fp);
    fclose(fp);
    if (truncate(src, (3 << 20) + 8192) != 0) { printf("skip: sparse checks (truncate failed)\n"); goto done; }
  }
  {
    gchar *argv[] = { tar_prog, "--sparse", "-cf", tar_path, "-C", src_dir, "holes.bin", NULL };
    gint status = 0;
    g_spawn_sync(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, NULL);
    if (!g_spawn_check_wait_status(status, NULL)) { printf("skip: sparse checks (tar failed)\n"); goto done; }
  }
  {
    FrArchive *ar = fr_archive_new();
    GFile *f = g_file_new_for_path(tar_path);
    GError *error = NULL;
    fr_archive_set_file(ar, f);
    gboolean ok = load_sync(ar, NULL, &error);
    CHECK(ok, "sparse: load tar");
    if (error) { printf("  err=%s\n", error->message); g_clear_error(&error); }
    FrArchiveFile *obj = get_path_obj(ar, "holes.bin");
    gchar *target = g_build_path("/", out_dir, "holes.bin", NULL);
    GPtrArray *items = g_ptr_array_new_with_free_func(fr_extract_item_free);
    if (obj) g_ptr_array_add(items, fr_extract_item_new(obj, target));
    ok = obj && fr_archive_extract_items_sync(ar, out_dir, items, NULL, &error);
    CHECK(ok, "sparse: extract");
    if (error) { printf("  err=%s\n", error->message); g_clear_error(&error); }
    gchar *c1 = NULL, *c2 = NULL; gsize l1 = 0, l2 = 0;
    g_file_get_contents(src, &c1, &l1, NULL);
    g_file_get_contents(target, &c2, &l2, NULL);
    CHECK(l1 == (3u << 20) + 8192 && l1 == l2 && memcmp(c1, c2, l1) == 0,
          "sparse: extracted file is byte-identical (holes + trailing hole)");
    g_free(c1); g_free(c2);
    g_ptr_array_free(items, TRUE); g_free(target);
    if (obj) g_object_unref(obj);
    g_object_unref(f); g_object_unref(ar);
  }
done:
  g_free(tar_prog); g_free(tar_path); g_free(src_dir); g_free(src); g_free(out_dir);
}

/* ------------------------------------------------------------------ */
/* Parallel extraction (worker pool) checks                           */

/* Fixture written with libarchive: nested folders (explicit and
 * implicit), empty files, sizes from 1 byte to a few MiB, a symbolic
 * link, and for tar also a hard link. Contents are deterministic so
 * every extracted file can be checked against a SHA-256. */
typedef struct {
  const gchar *name;      /* archive path                              */
  gsize        size;      /* regular file size; ignored for links/dirs */
  const gchar *link;      /* symlink target                            */
  const gchar *hardlink;  /* hard link target                          */
  gboolean     dir;
} FixSpec;

static const FixSpec fixture[] = {
  { "deep",                    0, NULL, NULL, TRUE  },
  { "deep/a",                  0, NULL, NULL, TRUE  },
  { "deep/a/b",                0, NULL, NULL, TRUE  },
  { "deep/a/b/big1.bin",       (2u << 20) + 123, NULL, NULL, FALSE },
  { "deep/a/big2.bin",         (1u << 20) + 7,   NULL, NULL, FALSE },
  { "deep/mid.bin",            (640u << 10),     NULL, NULL, FALSE },
  { "implicit/dir/one.txt",    1,                NULL, NULL, FALSE },
  { "implicit/dir/empty.txt",  0,                NULL, NULL, FALSE },
  { "implicit/page.bin",       4096,             NULL, NULL, FALSE },
  { "implicit/page-1.bin",     4095,             NULL, NULL, FALSE },
  { "implicit/page+1.bin",     4097,             NULL, NULL, FALSE },
  { "root-empty.bin",          0,                NULL, NULL, FALSE },
  { "root-small.bin",          65537,            NULL, NULL, FALSE },
  { "root-big3.bin",           (1u << 20) + 1,   NULL, NULL, FALSE },
  { "link-to-mid",             0, "deep/mid.bin", NULL, FALSE },
  { "hard-to-small",           0, NULL, "root-small.bin", FALSE },
};

static guint8 *fixture_data (const FixSpec *f) {
  /* Compressible but not trivial: a per-file LCG mixed with runs. */
  guint8 *d = g_malloc (f->size + 1);
  guint32 x = 0x9E3779B9u ^ g_str_hash (f->name);
  for (gsize i = 0; i < f->size; i++) {
    x = x * 1664525u + 1013904223u;
    d[i] = (i & 64) ? (guint8) (x >> 24) : (guint8) ('a' + (x >> 29));
  }
  return d;
}

static gchar *fixture_sha256 (const FixSpec *f) {
  guint8 *d = fixture_data (f);
  gchar *s = g_compute_checksum_for_data (G_CHECKSUM_SHA256, d, f->size);
  g_free (d);
  return s;
}

static gboolean write_fixture (const gchar *path, const gchar *format, gboolean with_hardlink) {
  struct archive *a = archive_write_new ();
  gboolean ok = TRUE;
  if (g_strcmp0 (format, "zip") == 0) archive_write_set_format_zip (a);
  else archive_write_set_format_pax_restricted (a);
  if (archive_write_open_filename (a, path) != ARCHIVE_OK) { printf ("  fixture: %s\n", archive_error_string (a)); archive_write_free (a); return FALSE; }
  for (guint i = 0; i < G_N_ELEMENTS (fixture); i++) {
    const FixSpec *f = &fixture[i];
    struct archive_entry *e;
    if (f->hardlink && !with_hardlink) continue;
    e = archive_entry_new ();
    archive_entry_set_pathname (e, f->name);
    archive_entry_set_mtime (e, 1700000000 + i, 0);
    if (f->dir) { archive_entry_set_filetype (e, AE_IFDIR); archive_entry_set_perm (e, 0755); }
    else if (f->link) { archive_entry_set_filetype (e, AE_IFLNK); archive_entry_set_perm (e, 0777); archive_entry_set_symlink (e, f->link); }
    else if (f->hardlink) { archive_entry_set_filetype (e, AE_IFREG); archive_entry_set_perm (e, 0644); archive_entry_set_hardlink (e, f->hardlink); archive_entry_set_size (e, 0); }
    else { archive_entry_set_filetype (e, AE_IFREG); archive_entry_set_perm (e, 0644); archive_entry_set_size (e, f->size); }
    if (archive_write_header (a, e) != ARCHIVE_OK) { printf ("  fixture %s: %s\n", f->name, archive_error_string (a)); ok = FALSE; }
    else if (!f->dir && !f->link && !f->hardlink && f->size > 0) {
      guint8 *d = fixture_data (f);
      if (archive_write_data (a, d, f->size) != (la_ssize_t) f->size) ok = FALSE;
      g_free (d);
    }
    archive_entry_free (e);
  }
  if (archive_write_close (a) != ARCHIVE_OK) ok = FALSE;
  archive_write_free (a);
  return ok;
}

/* Builds the item list for every entry of the archive, mirroring
 * "extract all". */
static GPtrArray *all_items (FrArchive *ar, const gchar *dest) {
  GListStore *s = fr_archive_get_files (ar);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (s));
  GPtrArray *items = g_ptr_array_new_with_free_func (fr_extract_item_free);
  for (guint i = 0; i < n; i++) {
    FrArchiveFile *f = g_list_model_get_item (G_LIST_MODEL (s), i);
    gchar *t = g_build_filename (dest, fr_archive_file_get_full_path (f), NULL);
    g_ptr_array_add (items, fr_extract_item_new (f, t));
    g_free (t); g_object_unref (f);
  }
  return items;
}

static guint count_regular_files (const gchar *dir) {
  GDir *d = g_dir_open (dir, 0, NULL); const gchar *n; guint c = 0;
  if (!d) return 0;
  while ((n = g_dir_read_name (d))) {
    gchar *p = g_build_filename (dir, n, NULL);
    if (g_file_test (p, G_FILE_TEST_IS_SYMLINK)) { /* not counted */ }
    else if (g_file_test (p, G_FILE_TEST_IS_DIR)) c += count_regular_files (p);
    else if (g_file_test (p, G_FILE_TEST_IS_REGULAR)) c++;
    g_free (p);
  }
  g_dir_close (d);
  return c;
}

/* Extracts `archive` into `dest` and verifies every fixture entry. */
static void verify_extraction (const gchar *archive, const gchar *dest, const gchar *label, gboolean expect_hardlink) {
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (archive);
  gchar *msg;
  guint expected_regular = 0;
  fr_archive_set_file (ar, f);
  gboolean ok = load_sync (ar, NULL, &error);
  msg = g_strdup_printf ("%s: load", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  g_mkdir_with_parents (dest, 0755);
  GPtrArray *items = all_items (ar, dest);
  ok = fr_archive_extract_items_sync (ar, dest, items, NULL, &error);
  msg = g_strdup_printf ("%s: extract %u items", label, items->len); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  for (guint i = 0; i < G_N_ELEMENTS (fixture); i++) {
    const FixSpec *fx = &fixture[i];
    gchar *p = g_build_filename (dest, fx->name, NULL);
    if (fx->dir) {
      msg = g_strdup_printf ("%s: directory %s", label, fx->name);
      CHECK (g_file_test (p, G_FILE_TEST_IS_DIR), msg); g_free (msg);
    } else if (fx->link) {
      gchar *t = g_file_read_link (p, NULL);
      msg = g_strdup_printf ("%s: symlink %s -> %s", label, fx->name, fx->link);
      CHECK (t && g_strcmp0 (t, fx->link) == 0, msg); g_free (msg); g_free (t);
    } else if (fx->hardlink) {
      if (expect_hardlink) {
        struct stat s1, s2; gchar *o = g_build_filename (dest, fx->hardlink, NULL);
        msg = g_strdup_printf ("%s: hard link %s shares inode with %s", label, fx->name, fx->hardlink);
        CHECK (stat (p, &s1) == 0 && stat (o, &s2) == 0 && s1.st_ino == s2.st_ino && s1.st_nlink >= 2, msg);
        g_free (msg); g_free (o);
        expected_regular++;
      }
    } else {
      gchar *c = NULL; gsize l = 0;
      gchar *want = fixture_sha256 (fx), *got = NULL;
      if (g_file_get_contents (p, &c, &l, NULL)) got = g_compute_checksum_for_data (G_CHECKSUM_SHA256, (guint8 *) c, l);
      msg = g_strdup_printf ("%s: sha256 %s (%" G_GSIZE_FORMAT " bytes)", label, fx->name, fx->size);
      CHECK (l == fx->size && g_strcmp0 (want, got) == 0, msg); g_free (msg);
      msg = g_strdup_printf ("%s: %s is a regular file, not a link", label, fx->name);
      CHECK (g_file_test (p, G_FILE_TEST_IS_REGULAR) && !g_file_test (p, G_FILE_TEST_IS_SYMLINK), msg); g_free (msg);
      g_free (c); g_free (want); g_free (got);
      expected_regular++;
    }
    g_free (p);
  }
  msg = g_strdup_printf ("%s: no stray files (%u regular files)", label, expected_regular);
  CHECK (count_regular_files (dest) == expected_regular, msg); g_free (msg);
  g_ptr_array_free (items, TRUE);
  g_object_unref (f); g_object_unref (ar);
}

typedef struct { GCancellable *cancellable; gint calls; } CancelCtx;
static void cancel_on_progress (double fraction, const gchar *file, gpointer data) {
  CancelCtx *c = data; (void) fraction; (void) file;
  if (g_atomic_int_add (&c->calls, 1) == 0) g_cancellable_cancel (c->cancellable);
}

static void run_parallel_checks (const gchar *root) {
  gchar *zip = g_build_filename (root, "pool.zip", NULL);
  gchar *tar = g_build_filename (root, "pool.tar", NULL);
  const gchar *saved = g_getenv ("ARCHIMEDES_EXTRACT_THREADS");
  gchar *saved_copy = g_strdup (saved);

  CHECK (write_fixture (zip, "zip", FALSE), "pool: write zip fixture (libarchive)");
  CHECK (write_fixture (tar, "tar", TRUE), "pool: write tar fixture (libarchive)");

  /* 1. Forced pool of 3 workers on a 2-CPU box or bigger: exercises
   *    worker assignment, skipping, the post-pass for the symlink. */
  g_setenv ("ARCHIMEDES_EXTRACT_THREADS", "3", TRUE);
  { gchar *d = g_build_filename (root, "pool-out-3", NULL); verify_extraction (zip, d, "pool x3", FALSE); g_free (d); }
  /* 2. Same archive, sequential path: both must agree. */
  g_setenv ("ARCHIMEDES_EXTRACT_THREADS", "1", TRUE);
  { gchar *d = g_build_filename (root, "pool-out-1", NULL); verify_extraction (zip, d, "pool x1", FALSE); g_free (d); }
  /* 3. Automatic decision (this fixture is above both thresholds). */
  g_unsetenv ("ARCHIMEDES_EXTRACT_THREADS");
  { gchar *d = g_build_filename (root, "pool-out-auto", NULL); verify_extraction (zip, d, "pool auto", FALSE); g_free (d); }
  /* 4. tar carries the hard link; it always takes the sequential path. */
  g_setenv ("ARCHIMEDES_EXTRACT_THREADS", "3", TRUE);
  { gchar *d = g_build_filename (root, "pool-out-tar", NULL); verify_extraction (tar, d, "tar hardlink", TRUE); g_free (d); }

  /* 5. Cancellation: cancel from the first progress report; the
   *    extraction must stop with G_IO_ERROR_CANCELLED and leave the
   *    destination incomplete. */
  {
    GError *error = NULL;
    FrArchive *ar = fr_archive_new ();
    GFile *f = g_file_new_for_path (zip);
    gchar *d = g_build_filename (root, "pool-out-cancel", NULL);
    CancelCtx cc = { g_cancellable_new (), 0 };
    Wait w = { NULL };
    fr_archive_set_file (ar, f);
    if (load_sync (ar, NULL, &error)) {
      g_mkdir_with_parents (d, 0755);
      GPtrArray *items = all_items (ar, d);
      fr_archive_extract_async (ar, d, items, cc.cancellable, cancel_on_progress, &cc, wait_cb, &w);
      g_main_loop_run (loop);
      gboolean ok = fr_archive_extract_finish (ar, w.result, &error);
      CHECK (!ok && error && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED), "pool: cancellation reports G_IO_ERROR_CANCELLED");
      CHECK (cc.calls >= 1, "pool: progress callback was invoked");
      CHECK (count_regular_files (d) < 11, "pool: cancelled extraction did not write everything");
      if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
      g_clear_object (&w.result);
      g_ptr_array_free (items, TRUE);
    } else { CHECK (FALSE, "pool: load for cancellation test"); g_clear_error (&error); }
    g_object_unref (cc.cancellable); g_object_unref (f); g_object_unref (ar); g_free (d);
  }

  /* 6. Pre-cancelled: nothing at all must be written. */
  {
    GError *error = NULL;
    FrArchive *ar = fr_archive_new ();
    GFile *f = g_file_new_for_path (zip);
    gchar *d = g_build_filename (root, "pool-out-precancel", NULL);
    GCancellable *c = g_cancellable_new ();
    fr_archive_set_file (ar, f);
    if (load_sync (ar, NULL, &error)) {
      g_mkdir_with_parents (d, 0755);
      GPtrArray *items = all_items (ar, d);
      g_cancellable_cancel (c);
      gboolean ok = fr_archive_extract_items_sync (ar, d, items, c, &error);
      CHECK (!ok && error && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED), "pool: pre-cancelled extraction is refused");
      CHECK (count_regular_files (d) == 0, "pool: pre-cancelled extraction wrote nothing");
      g_clear_error (&error);
      g_ptr_array_free (items, TRUE);
    } else { CHECK (FALSE, "pool: load for pre-cancel test"); g_clear_error (&error); }
    g_object_unref (c); g_object_unref (f); g_object_unref (ar); g_free (d);
  }

  if (saved_copy) g_setenv ("ARCHIMEDES_EXTRACT_THREADS", saved_copy, TRUE);
  else g_unsetenv ("ARCHIMEDES_EXTRACT_THREADS");
  g_free (saved_copy); g_free (zip); g_free (tar);
}

/* ---- Iteration C: threaded .xz decoding ---------------------------- */

static gchar *sha256_of_file (const gchar *path) {
  gchar *c = NULL; gsize l = 0; gchar *s = NULL;
  if (g_file_get_contents (path, &c, &l, NULL)) s = g_compute_checksum_for_data (G_CHECKSUM_SHA256, (guint8 *) c, l);
  g_free (c);
  return s;
}

#ifdef HAVE_LZMA_MT
/* Compresses `src` into `dst` with liblzma's threaded encoder and a
 * small block size, so the result is a multi-block .xz regardless of
 * the CPU count (xz -T0 would produce a single block for small input). */
static gboolean write_multiblock_xz (const gchar *src, const gchar *dst, guint64 block_size) {
  gchar *in = NULL; gsize in_len = 0;
  if (!g_file_get_contents (src, &in, &in_len, NULL)) return FALSE;
  lzma_mt mt = { 0 };
  mt.flags = 0; mt.block_size = block_size; mt.timeout = 0;
  mt.preset = 1; mt.filters = NULL; mt.check = LZMA_CHECK_CRC64;
  mt.threads = MAX (g_get_num_processors (), 2);
  lzma_stream strm = LZMA_STREAM_INIT;
  if (lzma_stream_encoder_mt (&strm, &mt) != LZMA_OK) { g_free (in); return FALSE; }
  gsize cap = in_len / 2 + (1 << 16);
  guint8 *out = g_malloc (cap);
  strm.next_in = (guint8 *) in; strm.avail_in = in_len;
  strm.next_out = out; strm.avail_out = cap;
  lzma_ret r;
  while ((r = lzma_code (&strm, LZMA_FINISH)) == LZMA_OK) {
    if (strm.avail_out == 0) { gsize used = cap; cap *= 2; out = g_realloc (out, cap); strm.next_out = out + used; strm.avail_out = cap - used; }
  }
  gboolean ok = (r == LZMA_STREAM_END);
  gsize out_len = cap - strm.avail_out;
  lzma_end (&strm);
  if (ok) ok = g_file_set_contents (dst, (gchar *) out, out_len, NULL);
  g_free (out); g_free (in);
  return ok;
}

/* Number of blocks in the .xz index (lzma_file_info_decoder). */
static guint count_xz_blocks (const gchar *path) {
  gchar *c = NULL; gsize l = 0; guint n = 0;
  if (!g_file_get_contents (path, &c, &l, NULL)) return 0;
  lzma_index *idx = NULL; guint64 memlimit = 64u << 20;
  lzma_stream strm = LZMA_STREAM_INIT;
  if (lzma_file_info_decoder (&strm, &idx, memlimit, l) == LZMA_OK) {
    strm.next_in = (guint8 *) c; strm.avail_in = l;
    lzma_ret r;
    while ((r = lzma_code (&strm, LZMA_RUN)) == LZMA_SEEK_NEEDED) { strm.next_in = (guint8 *) c + strm.seek_pos; strm.avail_in = l - strm.seek_pos; }
    if (r == LZMA_STREAM_END && idx != NULL) { n = (guint) lzma_index_block_count (idx); lzma_index_end (idx, NULL); }
    lzma_end (&strm);
  }
  g_free (c);
  return n;
}
#endif

static void set_env_or_unset (const gchar *name, const gchar *value) {
  if (value) g_setenv (name, value, TRUE); else g_unsetenv (name);
}

static void run_xz_checks (const gchar *root) {
#ifdef HAVE_LZMA_MT
  gchar *tar = g_build_filename (root, "mt.tar", NULL);
  gchar *txz = g_build_filename (root, "mt.tar.xz", NULL);
  gchar *saved = g_strdup (g_getenv ("ARCHIMEDES_XZ_THREADS"));

  CHECK (write_fixture (tar, "tar", TRUE), "xz: write tar fixture");
  CHECK (write_multiblock_xz (tar, txz, 1u << 20), "xz: compress with lzma_stream_encoder_mt (1 MiB blocks)");
  guint blocks = count_xz_blocks (txz);
  printf ("  mt.tar.xz: %u block(s)\n", blocks);
  CHECK (blocks >= 2, "xz: fixture is a multi-block stream");

  /* Threaded decoder (auto picks it for >= 2 blocks) and libarchive's
   * own decoder must produce byte-identical trees; SHA-256 per file. */
  g_unsetenv ("ARCHIMEDES_XZ_THREADS");
  { gchar *d = g_build_filename (root, "xz-out-mt", NULL); verify_extraction (txz, d, "xz mt", TRUE); g_free (d); }
  g_setenv ("ARCHIMEDES_XZ_THREADS", "1", TRUE);
  { gchar *d = g_build_filename (root, "xz-out-1", NULL); verify_extraction (txz, d, "xz libarchive", TRUE); g_free (d); }
  g_setenv ("ARCHIMEDES_XZ_THREADS", "4", TRUE);
  { gchar *d = g_build_filename (root, "xz-out-4", NULL); verify_extraction (txz, d, "xz 4 threads", TRUE); g_free (d); }

  /* Cancellation through the threaded reader: the extraction must stop
   * with G_IO_ERROR_CANCELLED and the decoder must be torn down cleanly
   * (ASan/LSan would flag a missing lzma_end). */
  g_unsetenv ("ARCHIMEDES_XZ_THREADS");
  {
    GError *error = NULL;
    FrArchive *ar = fr_archive_new ();
    GFile *f = g_file_new_for_path (txz);
    gchar *d = g_build_filename (root, "xz-out-cancel", NULL);
    CancelCtx cc = { g_cancellable_new (), 0 };
    Wait w = { NULL };
    fr_archive_set_file (ar, f);
    if (load_sync (ar, NULL, &error)) {
      g_mkdir_with_parents (d, 0755);
      GPtrArray *items = all_items (ar, d);
      fr_archive_extract_async (ar, d, items, cc.cancellable, cancel_on_progress, &cc, wait_cb, &w);
      g_main_loop_run (loop);
      gboolean ok = fr_archive_extract_finish (ar, w.result, &error);
      CHECK (!ok && error && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED), "xz: cancellation reports G_IO_ERROR_CANCELLED");
      CHECK (count_regular_files (d) < 11, "xz: cancelled extraction did not write everything");
      if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
      g_clear_object (&w.result);
      g_ptr_array_free (items, TRUE);
    } else { CHECK (FALSE, "xz: load for cancellation test"); g_clear_error (&error); }
    g_object_unref (cc.cancellable); g_object_unref (f); g_object_unref (ar); g_free (d);
  }

  /* Corrupted payload: the error must come from the xz decoder, not a
   * misleading "truncated" message, and nothing must crash. */
  {
    gchar *bad = g_build_filename (root, "bad.tar.xz", NULL);
    gchar *c = NULL; gsize l = 0;
    if (g_file_get_contents (txz, &c, &l, NULL) && l > 4096) {
      memset (c + l / 2, 'X', 64);
      g_file_set_contents (bad, c, l, NULL);
      FrArchive *ar = fr_archive_new ();
      GFile *f = g_file_new_for_path (bad);
      GError *error = NULL;
      fr_archive_set_file (ar, f);
      gboolean loaded = load_sync (ar, NULL, &error);
      if (loaded) {
        gchar *d = g_build_filename (root, "xz-out-bad", NULL);
        g_mkdir_with_parents (d, 0755);
        GPtrArray *items = all_items (ar, d);
        loaded = fr_archive_extract_items_sync (ar, d, items, NULL, &error);
        g_ptr_array_free (items, TRUE); g_free (d);
      }
      CHECK (!loaded && error != NULL, "xz: corrupt stream is reported as an error");
      if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
      g_object_unref (f); g_object_unref (ar);
    }
    g_free (c); g_free (bad);
  }

  set_env_or_unset ("ARCHIMEDES_XZ_THREADS", saved);
  g_free (saved); g_free (tar); g_free (txz);
#else
  (void) root;
  printf ("skip: xz checks (built without HAVE_LZMA_MT)\n");
#endif
}

/* ---- Iteration C: ZIP fast path ------------------------------------ */

/* Appends an archive comment to a ZIP by patching its EOCD (which is
 * the last 22 bytes when there is no comment yet). */
static gboolean zip_set_comment (const gchar *path, const gchar *comment) {
  gchar *c = NULL; gsize l = 0;
  if (!g_file_get_contents (path, &c, &l, NULL) || l < 22) { g_free (c); return FALSE; }
  guint8 *eocd = (guint8 *) c + l - 22;
  if (memcmp (eocd, "PK\005\006", 4) != 0) { g_free (c); return FALSE; }
  gsize clen = strlen (comment);
  eocd[20] = clen & 0xff; eocd[21] = (clen >> 8) & 0xff;
  GByteArray *b = g_byte_array_new ();
  g_byte_array_append (b, (guint8 *) c, l);
  g_byte_array_append (b, (const guint8 *) comment, clen);
  gboolean ok = g_file_set_contents (path, (gchar *) b->data, b->len, NULL);
  g_byte_array_unref (b); g_free (c);
  return ok;
}

static gboolean unzip_test (const gchar *path, const gchar *label) {
  gchar *unzip = g_find_program_in_path ("unzip");
  if (unzip == NULL) { printf ("skip: %s (no `unzip` in PATH)\n", label); return TRUE; }
  gchar *argv[] = { unzip, "-tqq", (gchar *) path, NULL };
  gint status = -1; gchar *err = NULL;
  gboolean spawned = g_spawn_sync (NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, &err, &status, NULL);
  gboolean ok = spawned && g_spawn_check_wait_status (status, NULL);
  if (!ok && err && *err) printf ("  unzip: %s\n", err);
  g_free (err); g_free (unzip);
  return ok;
}

static guint count_dir_entries (const gchar *dir) {
  GDir *d = g_dir_open (dir, 0, NULL); guint n = 0;
  if (!d) return 0;
  while (g_dir_read_name (d)) n++;
  g_dir_close (d);
  return n;
}

static gboolean add_sync (FrArchive *ar, GList *files, const gchar *dest, GCancellable *c, FrProgressCallback cb, gpointer cbdata, GError **error) {
  Wait w = { NULL };
  fr_archive_add_async (ar, files, dest, c, cb, cbdata, wait_cb, &w);
  g_main_loop_run (loop);
  gboolean ok = fr_archive_add_finish (ar, w.result, error);
  g_clear_object (&w.result);
  return ok;
}

static gboolean delete_sync (FrArchive *ar, const gchar *path, GError **error) {
  FrArchiveFile *f = get_path_obj (ar, path);
  if (f == NULL) { g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no entry %s", path); return FALSE; }
  GPtrArray *del = g_ptr_array_new_with_free_func (g_object_unref);
  g_ptr_array_add (del, f);
  Wait w = { NULL };
  fr_archive_delete_async (ar, del, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run (loop);
  gboolean ok = fr_archive_delete_finish (ar, w.result, error);
  g_clear_object (&w.result); g_ptr_array_unref (del);
  return ok;
}

static gboolean rename_sync (FrArchive *ar, const gchar *path, const gchar *new_path, GError **error) {
  FrArchiveFile *f = get_path_obj (ar, path);
  if (f == NULL) { g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no entry %s", path); return FALSE; }
  Wait w = { NULL };
  fr_archive_rename_async (ar, f, new_path, NULL, wait_cb, &w);
  g_main_loop_run (loop);
  gboolean ok = fr_archive_rename_finish (ar, w.result, error);
  g_clear_object (&w.result); g_object_unref (f);
  return ok;
}

/* ---- Containment fixes: hard links, symlinked folders, 7z password - */

/* Generic tar writer (pax restricted): entries are written in the
 * given order, which is what the attacks below rely on. */
typedef struct { const gchar *name; const gchar *content; const gchar *symlink; const gchar *hardlink; gboolean dir; } TarEnt;

static gboolean write_tar (const gchar *path, const TarEnt *ents, guint n) {
  struct archive *a = archive_write_new ();
  gboolean ok = TRUE;
  archive_write_set_format_pax_restricted (a);
  if (archive_write_open_filename (a, path) != ARCHIVE_OK) { printf ("  tar: %s\n", archive_error_string (a)); archive_write_free (a); return FALSE; }
  for (guint i = 0; i < n; i++) {
    const TarEnt *t = &ents[i];
    struct archive_entry *e = archive_entry_new ();
    gsize len = t->content ? strlen (t->content) : 0;
    archive_entry_set_pathname (e, t->name);
    archive_entry_set_mtime (e, 1700000000 + i, 0);
    if (t->dir) { archive_entry_set_filetype (e, AE_IFDIR); archive_entry_set_perm (e, 0755); }
    else if (t->symlink) { archive_entry_set_filetype (e, AE_IFLNK); archive_entry_set_perm (e, 0777); archive_entry_set_symlink (e, t->symlink); }
    else if (t->hardlink) { archive_entry_set_filetype (e, AE_IFREG); archive_entry_set_perm (e, 0644); archive_entry_set_hardlink (e, t->hardlink); archive_entry_set_size (e, 0); }
    else { archive_entry_set_filetype (e, AE_IFREG); archive_entry_set_perm (e, 0644); archive_entry_set_size (e, len); }
    if (archive_write_header (a, e) != ARCHIVE_OK) { printf ("  tar %s: %s\n", t->name, archive_error_string (a)); ok = FALSE; }
    else if (len > 0 && archive_write_data (a, t->content, len) != (la_ssize_t) len) ok = FALSE;
    archive_entry_free (e);
  }
  if (archive_write_close (a) != ARCHIVE_OK) ok = FALSE;
  archive_write_free (a);
  return ok;
}

/* Loads `archive` and extracts every entry below `dest`; returns the
 * result of the extraction (the load must succeed). */
static gboolean extract_all (const gchar *archive, const gchar *dest, GError **error) {
  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (archive);
  gboolean ok;
  fr_archive_set_file (ar, f);
  ok = load_sync (ar, NULL, error);
  if (ok) {
    GPtrArray *items;
    g_mkdir_with_parents (dest, 0755);
    items = all_items (ar, dest);
    ok = fr_archive_extract_items_sync (ar, dest, items, NULL, error);
    g_ptr_array_free (items, TRUE);
  }
  g_object_unref (f); g_object_unref (ar);
  return ok;
}

static gchar *read_small (const gchar *path) {
  gchar *c = NULL;
  g_file_get_contents (path, &c, NULL, NULL);
  return c;
}

static nlink_t nlink_of (const gchar *path) {
  struct stat st;
  return lstat (path, &st) == 0 ? st.st_nlink : 0;
}

static gboolean same_inode (const gchar *a, const gchar *b) {
  struct stat s1, s2;
  return stat (a, &s1) == 0 && stat (b, &s2) == 0 && s1.st_ino == s2.st_ino && s1.st_dev == s2.st_dev;
}

/* Issue 1: the hard-link source was checked lexically only, and a
 * regular file was written with O_TRUNC into whatever inode already
 * sat at its path. */
static void run_hardlink_containment_checks (const gchar *root) {
  GError *error = NULL;
  gchar *outside = g_build_filename (root, "hl-outside", NULL);
  gchar *secret = g_build_filename (outside, "secret", NULL);
  gchar *tar = g_build_filename (root, "hl-attack.tar", NULL);
  gchar *dest = g_build_filename (root, "hl-out", NULL);
  gchar *got;
  gboolean ok;

  g_mkdir_with_parents (outside, 0755);
  g_file_set_contents (secret, "original\n", -1, NULL);

  {
    TarEnt ents[] = {
      { "lnk",        NULL,      outside, NULL, FALSE },   /* lnk -> outside     */
      { "x",          NULL,      NULL, "lnk/secret", FALSE }, /* hard link via lnk  */
      { "d",          NULL,      ".",     NULL, FALSE },   /* d -> .             */
      { "d/x",        "pwned\n", NULL,    NULL, FALSE },   /* writes into x's inode */
      { "lnk/secret", "",        NULL,    NULL, FALSE },   /* makes lnk/secret an item */
    };
    CHECK (write_tar (tar, ents, G_N_ELEMENTS (ents)), "hardlink attack: write tar");
  }
  ok = extract_all (tar, dest, &error);
  CHECK (!ok, "hardlink attack: extraction is refused");
  if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
  got = read_small (secret);
  CHECK (g_strcmp0 (got, "original\n") == 0, "hardlink attack: outside/secret is untouched");
  CHECK (nlink_of (secret) == 1, "hardlink attack: outside/secret gained no extra link");
  g_free (got);

  /* Invariant: writing an entry never touches an existing inode. A
   * file already in the destination that is hard-linked elsewhere
   * must be replaced, not rewritten in place. Sequential (tar) ... */
  gchar *keep = g_build_filename (outside, "keep", NULL);
  gchar *dest2 = g_build_filename (root, "hl-out-2", NULL);
  gchar *pre = g_build_filename (dest2, "pre.txt", NULL);
  gchar *tar2 = g_build_filename (root, "hl-plain.tar", NULL);
  g_mkdir_with_parents (dest2, 0755);
  g_file_set_contents (keep, "keep me\n", -1, NULL);
  CHECK (link (keep, pre) == 0, "inode: pre-link dest/pre.txt to outside/keep");
  {
    TarEnt ents[] = {
      { "pre.txt", "new content\n", NULL, NULL, FALSE },
      { "other.txt", "other\n", NULL, NULL, FALSE },
    };
    CHECK (write_tar (tar2, ents, G_N_ELEMENTS (ents)), "inode: write tar");
  }
  ok = extract_all (tar2, dest2, &error);
  CHECK (ok, "inode: sequential extraction succeeds");
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  got = read_small (pre);  CHECK (g_strcmp0 (got, "new content\n") == 0, "inode: dest/pre.txt has the new content"); g_free (got);
  got = read_small (keep); CHECK (g_strcmp0 (got, "keep me\n") == 0, "inode: outside/keep still has the old content (sequential)"); g_free (got);
  CHECK (nlink_of (keep) == 1 && !same_inode (keep, pre), "inode: dest/pre.txt is a fresh inode (sequential)");

  /* ... and parallel (zip, forced pool). */
  gchar *dest3 = g_build_filename (root, "hl-out-3", NULL);
  gchar *pre3 = g_build_filename (dest3, "pre.txt", NULL);
  gchar *zip3 = g_build_filename (root, "hl-plain.zip", NULL);
  const gchar *saved = g_getenv ("ARCHIMEDES_EXTRACT_THREADS");
  gchar *saved_copy = g_strdup (saved);
  g_mkdir_with_parents (dest3, 0755);
  g_file_set_contents (keep, "keep me\n", -1, NULL);
  CHECK (link (keep, pre3) == 0, "inode: pre-link dest3/pre.txt to outside/keep");
  {
    ZipSpec specs[] = {
      { "pre.txt", "new content\n", NULL },
      { "other.txt", "other\n", NULL },
      { "third.txt", "third\n", NULL },
    };
    write_zip (zip3, specs, G_N_ELEMENTS (specs));
  }
  g_setenv ("ARCHIMEDES_EXTRACT_THREADS", "3", TRUE);
  ok = extract_all (zip3, dest3, &error);
  if (saved_copy) g_setenv ("ARCHIMEDES_EXTRACT_THREADS", saved_copy, TRUE); else g_unsetenv ("ARCHIMEDES_EXTRACT_THREADS");
  CHECK (ok, "inode: parallel extraction succeeds");
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  got = read_small (pre3); CHECK (g_strcmp0 (got, "new content\n") == 0, "inode: dest3/pre.txt has the new content"); g_free (got);
  got = read_small (keep); CHECK (g_strcmp0 (got, "keep me\n") == 0, "inode: outside/keep still has the old content (parallel)"); g_free (got);
  CHECK (nlink_of (keep) == 1 && !same_inode (keep, pre3), "inode: dest3/pre.txt is a fresh inode (parallel)");

  /* A legitimate hard link whose source is reached through a symlink
   * that stays inside the destination keeps working. */
  gchar *tar4 = g_build_filename (root, "hl-inside.tar", NULL);
  gchar *dest4 = g_build_filename (root, "hl-out-4", NULL);
  {
    TarEnt ents[] = {
      { "d",       NULL,     ".",  NULL, FALSE },
      { "d/a.txt", "data\n", NULL, NULL, FALSE },        /* lands in a.txt via d -> . */
      { "lnk-a",   NULL,     NULL, "d/a.txt", FALSE },  /* hard link via d -> . */
    };
    CHECK (write_tar (tar4, ents, G_N_ELEMENTS (ents)), "inside hardlink: write tar");
  }
  ok = extract_all (tar4, dest4, &error);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  {
    gchar *a = g_build_filename (dest4, "a.txt", NULL), *l = g_build_filename (dest4, "lnk-a", NULL);
    CHECK (ok && same_inode (a, l), "inside hardlink: link through an inside symlink works");
    g_free (a); g_free (l);
  }

  g_free (saved_copy); g_free (zip3); g_free (pre3); g_free (dest3);
  g_free (tar4); g_free (dest4);
  g_free (keep); g_free (dest2); g_free (pre); g_free (tar2);
  g_free (outside); g_free (secret); g_free (tar); g_free (dest);
}

/* Issue 4: folders were created with g_mkdir_with_parents() *before*
 * the realpath() check, so "lnk -> outside" + "lnk/a/b/c" left a/b
 * behind in outside. Symlinks that stay inside must keep working. */
static void run_mkdir_containment_checks (const gchar *root) {
  GError *error = NULL;
  gchar *outside = g_build_filename (root, "mk-outside", NULL);
  gchar *tar = g_build_filename (root, "mk-attack.tar", NULL);
  gchar *dest = g_build_filename (root, "mk-out", NULL);
  gchar *leaked = g_build_filename (outside, "a", NULL);
  gchar *leaked_dir = g_build_filename (outside, "evil", NULL);
  gboolean ok;

  g_mkdir_with_parents (outside, 0755);
  {
    TarEnt ents[] = {
      { "lnk",         NULL,   outside, NULL, FALSE },
      { "lnk/a/b/c.txt", "x\n", NULL,   NULL, FALSE },   /* prepare_target() */
    };
    CHECK (write_tar (tar, ents, G_N_ELEMENTS (ents)), "mkdir attack: write tar (file)");
  }
  ok = extract_all (tar, dest, &error);
  CHECK (!ok, "mkdir attack: file below a symlinked folder is refused");
  if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
  CHECK (!g_file_test (leaked, G_FILE_TEST_EXISTS), "mkdir attack: no folder created outside (file entry)");

  {
    TarEnt ents[] = {
      { "lnk",       NULL, outside, NULL, FALSE },
      { "lnk/evil/deeper/", NULL, NULL, NULL, TRUE },     /* make_directory_target() */
    };
    CHECK (write_tar (tar, ents, G_N_ELEMENTS (ents)), "mkdir attack: write tar (dir)");
  }
  ok = extract_all (tar, dest, &error);
  CHECK (!ok, "mkdir attack: folder entry below a symlinked folder is refused");
  if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
  CHECK (!g_file_test (leaked_dir, G_FILE_TEST_EXISTS), "mkdir attack: no folder created outside (dir entry)");

  /* Parallel path: extract_parallel() pre-creates the parents of all
   * regular files. A symlink already sitting in the destination must
   * not redirect that. */
  {
    gchar *pdest = g_build_filename (root, "mk-out-par", NULL);
    gchar *plnk = g_build_filename (pdest, "lnk", NULL);
    gchar *zip = g_build_filename (root, "mk-attack.zip", NULL);
    gchar *pleaked = g_build_filename (outside, "p", NULL);
    const gchar *saved = g_getenv ("ARCHIMEDES_EXTRACT_THREADS");
    gchar *saved_copy = g_strdup (saved);
    ZipSpec specs[] = {
      { "one.txt", "1\n", NULL },
      { "two.txt", "2\n", NULL },
      { "lnk/p/q/three.txt", "3\n", NULL },
    };
    g_mkdir_with_parents (pdest, 0755);
    CHECK (symlink (outside, plnk) == 0, "mkdir attack (parallel): plant symlink in destination");
    write_zip (zip, specs, G_N_ELEMENTS (specs));
    g_setenv ("ARCHIMEDES_EXTRACT_THREADS", "3", TRUE);
    ok = extract_all (zip, pdest, &error);
    if (saved_copy) g_setenv ("ARCHIMEDES_EXTRACT_THREADS", saved_copy, TRUE); else g_unsetenv ("ARCHIMEDES_EXTRACT_THREADS");
    CHECK (!ok, "mkdir attack (parallel): refused");
    if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
    CHECK (!g_file_test (pleaked, G_FILE_TEST_EXISTS), "mkdir attack (parallel): no folder created outside");
    g_free (saved_copy); g_free (pleaked); g_free (zip); g_free (plnk); g_free (pdest);
  }

  /* Symlinks that stay inside the destination keep working, for
   * files, folders and nested folders. */
  {
    gchar *idest = g_build_filename (root, "mk-out-inside", NULL);
    gchar *itar = g_build_filename (root, "mk-inside.tar", NULL);
    TarEnt ents[] = {
      { "real/",          NULL,   NULL,   NULL, TRUE },
      { "d",              NULL,   ".",    NULL, FALSE },
      { "to-real",        NULL,   "real", NULL, FALSE },
      { "d/sub/",         NULL,   NULL,   NULL, TRUE },
      { "d/sub/f.txt",    "f\n",  NULL,   NULL, FALSE },
      { "to-real/g/h.txt", "h\n", NULL,   NULL, FALSE },
      { "d/to-real/i.txt", "i\n", NULL,   NULL, FALSE },
    };
    CHECK (write_tar (itar, ents, G_N_ELEMENTS (ents)), "inside symlink: write tar");
    ok = extract_all (itar, idest, &error);
    CHECK (ok, "inside symlink: extraction succeeds");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    gchar *p1 = g_build_filename (idest, "sub", "f.txt", NULL);
    gchar *p2 = g_build_filename (idest, "real", "g", "h.txt", NULL);
    gchar *p3 = g_build_filename (idest, "real", "i.txt", NULL);
    CHECK (g_file_test (p1, G_FILE_TEST_IS_REGULAR), "inside symlink: d/sub/f.txt landed in sub/f.txt");
    CHECK (g_file_test (p2, G_FILE_TEST_IS_REGULAR), "inside symlink: to-real/g/h.txt landed in real/g/h.txt");
    CHECK (g_file_test (p3, G_FILE_TEST_IS_REGULAR), "inside symlink: d/to-real/i.txt landed in real/i.txt");
    g_free (p1); g_free (p2); g_free (p3); g_free (itar); g_free (idest);
  }

  g_free (leaked_dir); g_free (leaked); g_free (outside); g_free (tar); g_free (dest);
}

/* Issue 2: libarchive does not encrypt 7z. The format must not offer a
 * password and the backend must refuse one instead of writing an
 * unencrypted archive. */
static void run_7z_password_checks (const gchar *root, const gchar *fa) {
  GError *error = NULL;
  Wait w = { NULL };
  const FrFormatInfo *info = fr_archive_format_info_by_id ("7zip");
  gchar *path = g_build_filename (root, "pw.7z", NULL);
  GFile *f = g_file_new_for_path (path);
  gboolean ok;

  CHECK (info != NULL && !info->can_encrypt, "7z: format table does not offer encryption");
  info = fr_archive_format_info_by_id ("zip");
  CHECK (info != NULL && info->can_encrypt, "7z: zip still offers encryption");

  /* create with a password: must fail, nothing usable left behind */
  {
    FrArchive *ar = fr_archive_new ();
    FrArchiveOptions *opt = fr_archive_options_new ("7zip", 6, "s3cret");
    fr_archive_create_async (ar, f, opt, NULL, wait_cb, &w);
    g_main_loop_run (loop);
    ok = fr_archive_create_finish (ar, w.result, &error);
    g_clear_object (&w.result);
    CHECK (!ok && error != NULL, "7z: creating with a password is refused");
    if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
    fr_archive_options_free (opt);
    g_object_unref (ar);
  }
  g_unlink (path);

  /* create without a password, then add with a password set on the
   * object: must fail and leave the archive as it was */
  {
    FrArchive *ar = fr_archive_new ();
    FrArchiveOptions *opt = fr_archive_options_new ("7zip", 6, NULL);
    fr_archive_create_async (ar, f, opt, NULL, wait_cb, &w);
    g_main_loop_run (loop);
    ok = fr_archive_create_finish (ar, w.result, &error);
    g_clear_object (&w.result);
    CHECK (ok, "7z: creating without a password works");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    fr_archive_set_password (ar, "s3cret");
    GList *files = g_list_append (NULL, g_file_new_for_path (fa));
    ok = add_sync (ar, files, "", NULL, NULL, NULL, &error);
    CHECK (!ok && error != NULL, "7z: adding with a password is refused");
    if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
    g_list_free_full (files, g_object_unref);
    fr_archive_set_password (ar, NULL);
    CHECK (load_sync (ar, NULL, &error) && fr_archive_get_file_count (ar) == 0, "7z: archive left untouched after the refused add");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    fr_archive_options_free (opt);
    g_object_unref (ar);
  }
  g_object_unref (f); g_free (path);
}

/* Issue 3: deleting or renaming the source of tar hard links. */
static void run_tar_hardlink_edit_checks (const gchar *root) {
  GError *error = NULL;
  static const TarEnt ents[] = {
    { "a.txt",     "hello\n", NULL, NULL,        FALSE },
    { "l1",        NULL,      NULL, "a.txt",     FALSE },
    { "l2",        NULL,      NULL, "a.txt",     FALSE },
    { "sub/",      NULL,      NULL, NULL,        TRUE  },
    { "sub/s.txt", "sss\n",   NULL, NULL,        FALSE },
    { "sub/l3",    NULL,      NULL, "sub/s.txt", FALSE },
  };
  const gchar *cases[] = { "delete-source", "rename-source", "rename-folder", "delete-link" };

  for (guint c = 0; c < G_N_ELEMENTS (cases); c++) {
    gchar *tar = g_strdup_printf ("%s/hl-edit-%s.tar", root, cases[c]);
    gchar *dest = g_strdup_printf ("%s/hl-edit-%s-out", root, cases[c]);
    gchar *msg;
    FrArchive *ar = fr_archive_new ();
    GFile *f = g_file_new_for_path (tar);
    gboolean ok;

    msg = g_strdup_printf ("hl-edit %s: write tar", cases[c]);
    CHECK (write_tar (tar, ents, G_N_ELEMENTS (ents)), msg); g_free (msg);
    fr_archive_set_file (ar, f);
    ok = load_sync (ar, NULL, &error);
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    if (ok) {
      switch (c) {
        case 0: ok = delete_sync (ar, "a.txt", &error); break;
        case 1: ok = rename_sync (ar, "a.txt", "b.txt", &error); break;
        case 2: ok = rename_sync (ar, "sub", "sub2", &error); break;
        default: ok = delete_sync (ar, "l1", &error); break;
      }
    }
    msg = g_strdup_printf ("hl-edit %s: operation succeeds", cases[c]);
    CHECK (ok, msg); g_free (msg);
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    g_object_unref (f); g_object_unref (ar);

    ok = extract_all (tar, dest, &error);
    msg = g_strdup_printf ("hl-edit %s: extraction of the edited tar succeeds", cases[c]);
    CHECK (ok, msg); g_free (msg);
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }

    gchar *a = g_build_filename (dest, "a.txt", NULL);
    gchar *b = g_build_filename (dest, "b.txt", NULL);
    gchar *l1 = g_build_filename (dest, "l1", NULL);
    gchar *l2 = g_build_filename (dest, "l2", NULL);
    gchar *got1 = read_small (l1), *got2 = read_small (l2);
    switch (c) {
      case 0:  /* a.txt gone: data lives in l1, l2 linked to it */
        CHECK (!g_file_test (a, G_FILE_TEST_EXISTS), "hl-edit delete-source: a.txt is gone");
        CHECK (g_strcmp0 (got1, "hello\n") == 0, "hl-edit delete-source: l1 kept the data");
        CHECK (g_strcmp0 (got2, "hello\n") == 0 && same_inode (l1, l2), "hl-edit delete-source: l2 is a hard link to l1");
        break;
      case 1:  /* a.txt -> b.txt: links follow */
        CHECK (!g_file_test (a, G_FILE_TEST_EXISTS) && g_file_test (b, G_FILE_TEST_IS_REGULAR), "hl-edit rename-source: b.txt exists");
        CHECK (g_strcmp0 (got1, "hello\n") == 0 && same_inode (b, l1), "hl-edit rename-source: l1 links to b.txt");
        CHECK (g_strcmp0 (got2, "hello\n") == 0 && same_inode (b, l2), "hl-edit rename-source: l2 links to b.txt");
        break;
      case 2: {  /* sub -> sub2: sub2/l3 links to sub2/s.txt */
        gchar *s = g_build_filename (dest, "sub2", "s.txt", NULL);
        gchar *l3 = g_build_filename (dest, "sub2", "l3", NULL);
        gchar *got3 = read_small (l3);
        CHECK (g_strcmp0 (got3, "sss\n") == 0 && same_inode (s, l3), "hl-edit rename-folder: sub2/l3 links to sub2/s.txt");
        CHECK (same_inode (a, l1) && same_inode (a, l2), "hl-edit rename-folder: untouched links still fine");
        g_free (s); g_free (l3); g_free (got3);
        break;
      }
      default:  /* l1 gone: a.txt and l2 intact */
        CHECK (!g_file_test (l1, G_FILE_TEST_EXISTS), "hl-edit delete-link: l1 is gone");
        CHECK (g_strcmp0 (got2, "hello\n") == 0 && same_inode (a, l2), "hl-edit delete-link: l2 still links to a.txt");
        break;
    }
    g_free (got1); g_free (got2);
    g_free (a); g_free (b); g_free (l1); g_free (l2);
    g_free (tar); g_free (dest);
  }
}

/* Lists "path\tsize\tsha256-of-extracted" for every entry, sorted, so two
 * archives can be compared regardless of how they were produced. */
static gchar *archive_fingerprint (const gchar *archive, const gchar *dest) {
  GError *error = NULL;
  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (archive);
  GString *out = g_string_new (NULL);
  fr_archive_set_file (ar, f);
  if (load_sync (ar, NULL, &error)) {
    g_mkdir_with_parents (dest, 0755);
    GPtrArray *items = all_items (ar, dest);
    if (!fr_archive_extract_items_sync (ar, dest, items, NULL, &error)) g_string_append_printf (out, "EXTRACT FAILED: %s\n", error->message);
    g_ptr_array_free (items, TRUE);
    GListModel *m = G_LIST_MODEL (fr_archive_get_files (ar));
    GPtrArray *lines = g_ptr_array_new_with_free_func (g_free);
    for (guint i = 0; i < g_list_model_get_n_items (m); i++) {
      FrArchiveFile *e = g_list_model_get_item (m, i);
      gchar *p = g_build_filename (dest, fr_archive_file_get_full_path (e), NULL);
      gchar *sum = fr_archive_file_get_is_directory (e) ? g_strdup ("dir") : fr_archive_file_get_is_link (e) ? g_file_read_link (p, NULL) : sha256_of_file (p);
      g_ptr_array_add (lines, g_strdup_printf ("%s\t%" G_GUINT64_FORMAT "\t%s", fr_archive_file_get_full_path (e), fr_archive_file_get_size (e), sum ? sum : "?"));
      g_free (sum); g_free (p); g_object_unref (e);
    }
    g_ptr_array_sort_values (lines, (GCompareFunc) g_strcmp0);
    for (guint i = 0; i < lines->len; i++) { g_string_append (out, g_ptr_array_index (lines, i)); g_string_append_c (out, '\n'); }
    g_ptr_array_free (lines, TRUE);
  } else g_string_append_printf (out, "LOAD FAILED: %s\n", error->message);
  g_clear_error (&error);
  g_object_unref (f); g_object_unref (ar);
  return g_string_free (out, FALSE);
}

static gboolean rules_exclude_mid (const gchar *key, gpointer u) { (void) u; return g_strcmp0 (key, "deep/mid.bin") == 0; }
static gchar *rules_rename_implicit (const gchar *key, gpointer u) {
  (void) u;
  if (g_str_has_prefix (key, "implicit/")) return g_strconcat ("moved/", key + strlen ("implicit/"), NULL);
  return NULL;
}

/* Runs the whole add/delete/rename scenario once; `label` tells the
 * two runs (fast path on / off) apart. Returns the fingerprint. */
static gchar *run_zip_edit_scenario (const gchar *root, const gchar *label, const gchar *local_dir, const gchar *empty_file, const gchar *jpg_file) {
  GError *error = NULL;
  gchar *zip = g_strdup_printf ("%s/edit-%s.zip", root, label);
  gchar *msg;
  CHECK (write_fixture (zip, "zip", FALSE), "edit: write zip fixture");
  CHECK (zip_set_comment (zip, "Archimedes test comment"), "edit: set archive comment");
  struct stat before; stat (zip, &before);
  guint entries_before = count_dir_entries (root);

  FrArchive *ar = fr_archive_new ();
  GFile *f = g_file_new_for_path (zip);
  fr_archive_set_file (ar, f);
  CHECK (load_sync (ar, NULL, &error), "edit: load fixture");
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }

  /* 1. Add: a folder tree (nested paths, an empty file, an already
   *    compressed extension) below a nested destination plus a root
   *    level empty file. */
  GList *files = NULL;
  files = g_list_append (files, g_file_new_for_path (local_dir));
  files = g_list_append (files, g_file_new_for_path (jpg_file));
  gboolean ok = add_sync (ar, files, "nested/deeper", NULL, NULL, NULL, &error);
  msg = g_strdup_printf ("%s: add folder below nested/deeper", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  g_list_free_full (files, g_object_unref);
  files = g_list_append (NULL, g_file_new_for_path (empty_file));
  ok = add_sync (ar, files, "", NULL, NULL, NULL, &error);
  msg = g_strdup_printf ("%s: add empty file at root", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  g_list_free_full (files, g_object_unref);
  CHECK (load_sync (ar, NULL, &error), "edit: reload after add");
  CHECK (find_path (ar, "nested/deeper/local/sub/inner.txt") && find_path (ar, "nested/deeper/local/zero.txt") && find_path (ar, "nested/deeper/photo.jpg") && find_path (ar, "empty-root.txt"), "edit: added entries present");
  /* libarchive's ZIP writer has no comment support: only the fast path
   * can keep it, so the rewrite run does not check it. */
  gboolean fast = g_strcmp0 (label, "fast") == 0;
  if (fast) { msg = g_strdup_printf ("%s: comment survives add", label); CHECK (g_strcmp0 (fr_archive_get_comment (ar), "Archimedes test comment") == 0, msg); g_free (msg); }

  /* 2. Delete a file and a whole folder. */
  ok = delete_sync (ar, "deep/mid.bin", &error);
  msg = g_strdup_printf ("%s: delete deep/mid.bin", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  CHECK (load_sync (ar, NULL, &error), "edit: reload after delete");
  ok = delete_sync (ar, "nested/deeper/local/sub", &error);
  msg = g_strdup_printf ("%s: delete folder nested/deeper/local/sub", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  CHECK (load_sync (ar, NULL, &error), "edit: reload after folder delete");
  CHECK (!find_path (ar, "deep/mid.bin") && !find_path (ar, "nested/deeper/local/sub/inner.txt") && find_path (ar, "nested/deeper/local/zero.txt"), "edit: deleted entries gone, siblings intact");

  /* 3. Rename a file and a folder. */
  ok = rename_sync (ar, "root-small.bin", "renamed/small.bin", &error);
  msg = g_strdup_printf ("%s: rename root-small.bin", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  CHECK (load_sync (ar, NULL, &error), "edit: reload after rename");
  ok = rename_sync (ar, "implicit", "moved", &error);
  msg = g_strdup_printf ("%s: rename folder implicit -> moved", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  CHECK (load_sync (ar, NULL, &error), "edit: reload after folder rename");
  CHECK (find_path (ar, "renamed/small.bin") && find_path (ar, "moved/dir/empty.txt") && !find_path (ar, "implicit/page.bin"), "edit: renamed entries present");
  if (fast) { msg = g_strdup_printf ("%s: comment survives delete/rename", label); CHECK (g_strcmp0 (fr_archive_get_comment (ar), "Archimedes test comment") == 0, msg); g_free (msg); }

  /* 4. Integrity by libarchive and by Info-ZIP. */
  { Wait w = { NULL }; fr_archive_test_async (ar, NULL, NULL, NULL, wait_cb, &w); g_main_loop_run (loop);
    ok = fr_archive_test_finish (ar, w.result, &error); g_clear_object (&w.result); }
  msg = g_strdup_printf ("%s: libarchive integrity test", label); CHECK (ok, msg); g_free (msg);
  if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
  msg = g_strdup_printf ("%s: unzip -t accepts the result", label); CHECK (unzip_test (zip, msg), msg); g_free (msg);
  msg = g_strdup_printf ("%s: no temporary files left behind", label); CHECK (count_dir_entries (root) == entries_before, msg); g_free (msg);

  gchar *dest = g_strdup_printf ("%s/edit-%s-out", root, label);
  gchar *fp = archive_fingerprint (zip, dest);
  g_free (dest); g_object_unref (f); g_object_unref (ar); g_free (zip);
  return fp;
}

static gboolean cancel_add_cb_called;
static void cancel_add_cb (double fraction, const gchar *file, gpointer data) {
  (void) fraction; (void) file;
  cancel_add_cb_called = TRUE;
  g_cancellable_cancel (data);
}

static void run_zip_edit_checks (const gchar *root) {
  GError *error = NULL;
  gchar *saved = g_strdup (g_getenv ("ARCHIMEDES_ZIP_FASTPATH"));

  /* Local material to add. */
  gchar *local = g_build_filename (root, "local", NULL);
  gchar *local_sub = g_build_filename (local, "sub", NULL);
  gchar *inner = g_build_filename (local_sub, "inner.txt", NULL);
  gchar *zero = g_build_filename (local, "zero.txt", NULL);
  gchar *big = g_build_filename (local, "big.txt", NULL);
  gchar *jpg = g_build_filename (root, "photo.jpg", NULL);
  gchar *empty_root = g_build_filename (root, "empty-root.txt", NULL);
  g_mkdir_with_parents (local_sub, 0755);
  g_file_set_contents (inner, "inner text\n", -1, NULL);
  g_file_set_contents (zero, "", 0, NULL);
  { GString *s = g_string_new (NULL); for (guint i = 0; i < 200000; i++) g_string_append_printf (s, "line %u of the big text file\n", i); g_file_set_contents (big, s->str, s->len, NULL); g_string_free (s, TRUE); }
  { guint8 *d = g_malloc (300000); guint32 x = 12345; for (gsize i = 0; i < 300000; i++) { x = x * 1664525u + 1013904223u; d[i] = x >> 24; } g_file_set_contents (jpg, (gchar *) d, 300000, NULL); g_free (d); }
  g_file_set_contents (empty_root, "", 0, NULL);

  /* The editor must accept the libarchive-written fixture and refuse
   * what it cannot handle. */
  {
    gchar *zip = g_build_filename (root, "probe.zip", NULL);
    CHECK (write_fixture (zip, "zip", FALSE), "probe: write zip fixture");
    CHECK (zip_set_comment (zip, "c"), "probe: set comment");
    FrZipEditor *ed = fr_zip_editor_open (zip);
    CHECK (ed != NULL, "probe: editor accepts a plain ZIP with comment");
    if (ed) { CHECK (fr_zip_editor_get_entry_count (ed) == G_N_ELEMENTS (fixture) - 1, "probe: entry count matches fixture"); fr_zip_editor_free (ed); }

    /* Direct API: delete + rename by raw copy, then verify. */
    ed = fr_zip_editor_open (zip);
    if (ed) {
      FrZipEditRules rules = { rules_exclude_mid, rules_rename_implicit, NULL };
      gboolean ok = fr_zip_editor_begin (ed, &rules, 6, NULL, NULL, NULL, &error);
      CHECK (ok && !fr_zip_editor_is_in_place (ed), "probe: begin() chooses raw copy for delete/rename");
      if (ok) ok = fr_zip_editor_add_dir (ed, "added-dir", 0755, 1700000000, &error);
      if (ok) ok = fr_zip_editor_add_symlink (ed, "added-link", "deep/a/big2.bin", 1700000000, &error);
      if (ok) { GFile *src = g_file_new_for_path (inner); ok = fr_zip_editor_begin_file (ed, "added-dir/inner.txt", src, 11, 0644, 1700000000, &error) && fr_zip_editor_write (ed, "inner text\n", 11, &error) && fr_zip_editor_end_file (ed, &error); g_object_unref (src); }
      if (ok) ok = fr_zip_editor_commit (ed, &error);
      CHECK (ok, "probe: direct edit commits");
      if (!ok) { fr_zip_editor_abort (ed); printf ("  err=%s\n", error ? error->message : "?"); g_clear_error (&error); }
      fr_zip_editor_free (ed);
      FrArchive *ar = fr_archive_new (); GFile *f = g_file_new_for_path (zip); fr_archive_set_file (ar, f);
      CHECK (load_sync (ar, NULL, &error), "probe: libarchive loads the edited archive");
      CHECK (!find_path (ar, "deep/mid.bin") && find_path (ar, "moved/page.bin") && !find_path (ar, "implicit/page.bin") && find_path (ar, "added-dir/inner.txt") && find_path (ar, "added-link"), "probe: raw-copied edit has the expected entries");
      CHECK (g_strcmp0 (fr_archive_get_comment (ar), "c") == 0, "probe: comment kept by raw copy");
      CHECK (unzip_test (zip, "probe: unzip -t"), "probe: unzip -t accepts the raw-copied archive");
      g_clear_error (&error); g_object_unref (f); g_object_unref (ar);
    }

    /* Prepended data (self-extractor style) is refused. */
    gchar *sfx = g_build_filename (root, "sfx.zip", NULL);
    { gchar *c = NULL; gsize l = 0; g_file_get_contents (zip, &c, &l, NULL); GByteArray *b = g_byte_array_new (); g_byte_array_append (b, (guint8 *) "STUB", 4); g_byte_array_append (b, (guint8 *) c, l); g_file_set_contents (sfx, (gchar *) b->data, b->len, NULL); g_byte_array_unref (b); g_free (c); }
    CHECK (fr_zip_editor_open (sfx) == NULL, "probe: editor refuses prepended data");
    /* Truncated archive is refused. */
    gchar *trunc = g_build_filename (root, "trunc.zip", NULL);
    { gchar *c = NULL; gsize l = 0; g_file_get_contents (zip, &c, &l, NULL); g_file_set_contents (trunc, c, l - 7, NULL); g_free (c); }
    CHECK (fr_zip_editor_open (trunc) == NULL, "probe: editor refuses a truncated archive");
    g_free (trunc); g_free (sfx); g_free (zip);
  }

  /* Same scenario through FrArchive with the fast path on and off:
   * identical contents either way. */
  g_unsetenv ("ARCHIMEDES_ZIP_FASTPATH");
  gchar *fp_fast = run_zip_edit_scenario (root, "fast", local, empty_root, jpg);
  g_setenv ("ARCHIMEDES_ZIP_FASTPATH", "0", TRUE);
  gchar *fp_slow = run_zip_edit_scenario (root, "libarchive", local, empty_root, jpg);
  g_unsetenv ("ARCHIMEDES_ZIP_FASTPATH");
  CHECK (g_strcmp0 (fp_fast, fp_slow) == 0 && strstr (fp_fast, "FAILED") == NULL, "edit: fast path and libarchive rewrite give identical contents");
  if (g_strcmp0 (fp_fast, fp_slow) != 0) printf ("--- fast ---\n%s--- libarchive ---\n%s", fp_fast, fp_slow);
  g_free (fp_fast); g_free (fp_slow);

  /* Append in place keeps the inode (no temp file); an error or a
   * cancellation while appending restores the original byte for byte. */
  {
    gchar *zip = g_build_filename (root, "inplace.zip", NULL);
    CHECK (write_fixture (zip, "zip", FALSE), "inplace: write zip fixture");
    struct stat s1, s2;
    FrArchive *ar = fr_archive_new (); GFile *f = g_file_new_for_path (zip); fr_archive_set_file (ar, f);
    CHECK (load_sync (ar, NULL, &error), "inplace: load");
    stat (zip, &s1);
    GList *files = g_list_append (NULL, g_file_new_for_path (big));
    gboolean ok = add_sync (ar, files, "", NULL, NULL, NULL, &error);
    g_list_free_full (files, g_object_unref);
    stat (zip, &s2);
    CHECK (ok && s1.st_ino == s2.st_ino && s2.st_size > s1.st_size, "inplace: append keeps the same inode");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    CHECK (load_sync (ar, NULL, &error) && find_path (ar, "big.txt"), "inplace: appended entry is there");

    gchar *before = sha256_of_file (zip);
    GCancellable *c = g_cancellable_new ();
    cancel_add_cb_called = FALSE;
    files = g_list_append (NULL, g_file_new_for_path (local));
    ok = add_sync (ar, files, "cancelled", c, cancel_add_cb, c, &error);
    g_list_free_full (files, g_object_unref);
    CHECK (!ok && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED), "inplace: cancelled add reports G_IO_ERROR_CANCELLED");
    CHECK (cancel_add_cb_called, "inplace: progress callback ran before cancelling");
    if (error) { printf ("  (expected) err=%s\n", error->message); g_clear_error (&error); }
    gchar *after = sha256_of_file (zip);
    CHECK (g_strcmp0 (before, after) == 0, "inplace: archive is byte-identical after a cancelled append");
    CHECK (unzip_test (zip, "inplace: unzip -t"), "inplace: unzip -t accepts the restored archive");
    g_free (before); g_free (after); g_object_unref (c);
    g_object_unref (f); g_object_unref (ar); g_free (zip);
  }

  /* Encrypted archives stay with libarchive and stay encrypted. */
  {
    gchar *zip = g_build_filename (root, "enc-edit.zip", NULL);
    GFile *f = g_file_new_for_path (zip);
    FrArchive *ar = fr_archive_new ();
    FrArchiveOptions *opt = fr_archive_options_new ("zip", 6, "pw");
    Wait w = { NULL };
    fr_archive_create_async (ar, f, opt, NULL, wait_cb, &w); g_main_loop_run (loop);
    gboolean ok = fr_archive_create_finish (ar, w.result, &error); g_clear_object (&w.result);
    GList *files = g_list_append (NULL, g_file_new_for_path (inner));
    if (ok) ok = add_sync (ar, files, "", NULL, NULL, NULL, &error);
    g_list_free_full (files, g_object_unref);
    CHECK (ok, "enc: create encrypted zip with one entry");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    CHECK (fr_zip_editor_open (zip) == NULL, "enc: editor refuses an encrypted archive");
    files = g_list_append (NULL, g_file_new_for_path (zero));
    ok = add_sync (ar, files, "", NULL, NULL, NULL, &error);
    g_list_free_full (files, g_object_unref);
    CHECK (ok, "enc: add to encrypted zip (libarchive path)");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    FrArchive *ar2 = fr_archive_new (); fr_archive_set_file (ar2, f);
    gboolean loaded = FALSE;
    { Wait w2 = { NULL }; fr_archive_load_async (ar2, "pw", NULL, wait_cb, &w2); g_main_loop_run (loop); loaded = fr_archive_load_finish (ar2, w2.result, &error); g_clear_object (&w2.result); }
    CHECK (loaded && fr_archive_get_encrypted (ar2) && find_path (ar2, "inner.txt") && find_path (ar2, "zero.txt"), "enc: result still encrypted with both entries");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    ok = delete_sync (ar2, "zero.txt", &error);
    CHECK (ok, "enc: delete from encrypted zip (libarchive path)");
    if (error) { printf ("  err=%s\n", error->message); g_clear_error (&error); }
    fr_archive_options_free (opt); g_object_unref (ar2); g_object_unref (ar); g_object_unref (f); g_free (zip);
  }

  set_env_or_unset ("ARCHIMEDES_ZIP_FASTPATH", saved);
  g_free (saved);
  g_free (local); g_free (local_sub); g_free (inner); g_free (zero); g_free (big); g_free (jpg); g_free (empty_root);
}

int main (void) {
  GError *error = NULL;
  gchar *root = g_dir_make_tmp ("frtestXXXXXX", &error);
  if (!root) { printf("tmp fail %s\n", error->message); return 1; }
  printf("root=%s\n", root);
  gchar *indir = g_build_path("/", root, "input", NULL);
  gchar *subdir = g_build_path("/", indir, "sub", NULL);
  g_mkdir_with_parents(subdir,0755);
  gchar *fa = g_build_path("/", indir, "a.txt", NULL);
  gchar *fb = g_build_path("/", subdir, "b.txt", NULL);
  g_file_set_contents(fa, "hello a\n", -1, &error);
  g_file_set_contents(fb, "hello b content longer\n", -1, &error);

  loop = g_main_loop_new(NULL,FALSE);
  Wait w = {NULL};
  FrArchive *ar = fr_archive_new();

  /* create zip */
  gchar *zip = g_build_path("/", root, "test.zip", NULL);
  GFile *zipf = g_file_new_for_path(zip);
  FrArchiveOptions *opt = fr_archive_options_new("zip", 6, NULL);
  fr_archive_create_async(ar, zipf, opt, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  gboolean ok = fr_archive_create_finish(ar, w.result, &error);
  CHECK(ok, "create zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);

  /* add a.txt and sub/ */
  GList *files = NULL;
  files = g_list_append(files, g_file_new_for_path(fa));
  files = g_list_append(files, g_file_new_for_path(subdir));
  fr_archive_add_async(ar, files, "", NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_add_finish(ar, w.result, &error);
  CHECK(ok, "add files to zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  g_list_free_full(files, g_object_unref);

  /* load */
  fr_archive_load_async(ar, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar, w.result, &error);
  CHECK(ok, "load zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  printf("format=%s writable=%d count=%u total=%" G_GUINT64_FORMAT "\n",
         fr_archive_get_format_name(ar), fr_archive_get_writable(ar),
         fr_archive_get_file_count(ar), fr_archive_get_total_size(ar));
  CHECK(find_path(ar,"a.txt"), "zip contains a.txt");
  CHECK(find_path(ar,"sub/b.txt"), "zip contains sub/b.txt");
  CHECK(find_path(ar,"sub"), "zip contains sub dir");

  /* extract sub/b.txt */
  gchar *outdir = g_build_path("/", root, "out", NULL);
  g_mkdir_with_parents(outdir,0755);
  gchar *target = g_build_path("/", outdir, "b.txt", NULL);
  FrArchiveFile *fbobj = get_path_obj(ar,"sub/b.txt");
  GPtrArray *items = g_ptr_array_new_with_free_func(fr_extract_item_free);
  g_ptr_array_add(items, fr_extract_item_new(fbobj, target));
  fr_archive_extract_async(ar, outdir, items, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_extract_finish(ar, w.result, &error);
  CHECK(ok, "extract sub/b.txt"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result); g_object_unref(fbobj);
  gchar *content=NULL; gsize len=0;
  CHECK(g_file_get_contents(target,&content,&len,&error) && content && strstr(content,"hello b"), "extracted content matches");
  g_free(content);
  g_ptr_array_free(items, TRUE);

  /* rename a.txt -> renamed.txt */
  FrArchiveFile *faobj = get_path_obj(ar,"a.txt");
  fr_archive_rename_async(ar, faobj, "renamed.txt", NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_rename_finish(ar, w.result, &error);
  CHECK(ok, "rename a.txt"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result); g_object_unref(faobj);

  fr_archive_load_async(ar, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar, w.result, &error);
  CHECK(ok && find_path(ar,"renamed.txt") && !find_path(ar,"a.txt"), "renamed entry present, old gone");
  if(error) g_clear_error(&error);
  g_clear_object(&w.result);

  /* test integrity */
  fr_archive_test_async(ar, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_test_finish(ar, w.result, &error);
  CHECK(ok, "test integrity zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);

  /* delete renamed.txt */
  FrArchiveFile *robj = get_path_obj(ar,"renamed.txt");
  GPtrArray *del = g_ptr_array_new();
  g_ptr_array_add(del, robj);
  fr_archive_delete_async(ar, del, NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_delete_finish(ar, w.result, &error);
  CHECK(ok, "delete renamed.txt"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  g_ptr_array_free(del, TRUE); g_object_unref(robj);

  fr_archive_load_async(ar, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar, w.result, &error);
  CHECK(ok && !find_path(ar,"renamed.txt") && find_path(ar,"sub/b.txt"), "deleted gone, rest intact");
  if(error) g_clear_error(&error);
  g_clear_object(&w.result);

  /* tar.gz roundtrip */
  FrArchive *ar2 = fr_archive_new();
  gchar *tgz = g_build_path("/", root, "test.tar.gz", NULL);
  GFile *tgzf = g_file_new_for_path(tgz);
  FrArchiveOptions *opt2 = fr_archive_options_new("tar.gz", 6, NULL);
  fr_archive_create_async(ar2, tgzf, opt2, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_create_finish(ar2, w.result, &error);
  CHECK(ok, "create tar.gz"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  GList *f2=NULL; f2=g_list_append(f2,g_file_new_for_path(fa));
  fr_archive_add_async(ar2, f2, "docs", NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_add_finish(ar2, w.result, &error);
  CHECK(ok, "add to tar.gz docs/"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result); g_list_free_full(f2,g_object_unref);
  fr_archive_load_async(ar2, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar2, w.result, &error);
  CHECK(ok && find_path(ar2,"docs/a.txt"), "tar.gz contains docs/a.txt");
  if(error) g_clear_error(&error);
  g_clear_object(&w.result);

  /* encrypted zip */
  FrArchive *ar3 = fr_archive_new();
  gchar *ezip = g_build_path("/", root, "secret.zip", NULL);
  GFile *ezipf = g_file_new_for_path(ezip);
  FrArchiveOptions *opt3 = fr_archive_options_new("zip", 6, "s3cret");
  fr_archive_create_async(ar3, ezipf, opt3, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_create_finish(ar3, w.result, &error);
  CHECK(ok, "create encrypted zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result);
  GList *f3=NULL; f3=g_list_append(f3,g_file_new_for_path(fa));
  fr_archive_add_async(ar3, f3, "", NULL, NULL, NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_add_finish(ar3, w.result, &error);
  CHECK(ok, "add to encrypted zip"); if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  g_clear_object(&w.result); g_list_free_full(f3,g_object_unref);
  printf("encrypted flag=%d expected 1\n", fr_archive_get_encrypted(ar3));
  /* fresh archive object, load with password */
  FrArchive *ar4 = fr_archive_new();
  fr_archive_set_file(ar4, ezipf);
  fr_archive_load_async(ar4, "s3cret", NULL, wait_cb, &w);
  g_main_loop_run(loop);
  ok = fr_archive_load_finish(ar4, w.result, &error);
  CHECK(ok && find_path(ar4,"a.txt"), "load encrypted zip with password");
  if(error){printf("  err=%s (%d)\n",error->message,error->code); g_clear_error(&error);}
  g_clear_object(&w.result);
  /* extract to temp sync */
  FrArchiveFile *aobj = get_path_obj(ar4,"a.txt");
  gchar *tmpout=NULL;
  ok = fr_archive_extract_to_temp_sync(ar4, aobj, &tmpout, &error);
  CHECK(ok && tmpout!=NULL, "extract encrypted to temp sync");
  if(error){printf("  err=%s\n",error->message); g_clear_error(&error);}
  /* out_path must be the extracted file itself, not its folder */
  CHECK(tmpout && g_str_has_suffix(tmpout, "/a.txt") &&
        g_file_test(tmpout, G_FILE_TEST_IS_REGULAR), "temp sync path points at the file");
  g_free(tmpout);
  if (aobj) g_object_unref(aobj);

  /* ---- security / regression checks ---------------------------- */
  run_security_checks(root, fa);

  /* ---- performance refactoring regression checks -------------- */
  run_collect_checks(root);
  run_sparse_checks(root);
  run_parallel_checks(root);

  /* ---- containment fixes: hard links, symlinked folders, 7z password */
  run_hardlink_containment_checks(root);
  run_mkdir_containment_checks(root);
  run_7z_password_checks(root, fa);
  run_tar_hardlink_edit_checks(root);

  /* ---- Iteration C: threaded xz, ZIP fast path ------------------- */
  run_xz_checks(root);
  run_zip_edit_checks(root);

  /* Everything main() allocated: the test must be LSan-clean. */
  g_object_unref(ar); g_object_unref(ar2); g_object_unref(ar3); g_object_unref(ar4);
  g_object_unref(zipf); g_object_unref(tgzf); g_object_unref(ezipf);
  fr_archive_options_free(opt); fr_archive_options_free(opt2); fr_archive_options_free(opt3);
  g_free(zip); g_free(tgz); g_free(ezip); g_free(outdir); g_free(target);
  g_free(fa); g_free(fb); g_free(indir); g_free(subdir);
  g_main_loop_unref(loop);
  if (!g_getenv("TEST_KEEP")) { gchar *rm[] = { "rm", "-rf", "--", root, NULL }; g_spawn_sync(NULL, rm, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL); }
  g_free(root);

  printf("\n%s (%d failures)\n", failures?"FAILURES":"ALL OK", failures);
  return failures;
}
