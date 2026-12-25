/*
 * test-archive.c — roundtrip test for the libarchive backend.
 *
 * Exercises FrArchive without any GUI: create, add, load, extract,
 * rename, delete, integrity test, tar.gz and encrypted ZIP.
 * Run with `meson test`.
 */
#include "../src/fr-archive.h"
#include <archive.h>
#include <archive_entry.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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

  printf("\n%s (%d failures)\n", failures?"FAILURES":"ALL OK", failures);
  return failures;
}
