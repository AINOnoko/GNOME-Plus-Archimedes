/*
 * test-archive.c — roundtrip test for the libarchive backend.
 *
 * Exercises FrArchive without any GUI: create, add, load, extract,
 * rename, delete, integrity test, tar.gz and encrypted ZIP.
 * Run with `meson test`.
 */
#include "../src/fr-archive.h"
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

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

  printf("\n%s (%d failures)\n", failures?"FAILURES":"ALL OK", failures);
  return failures;
}
