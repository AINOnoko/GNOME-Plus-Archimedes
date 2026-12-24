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
  fr_archive_extract_async(ar, items, NULL, NULL, NULL, wait_cb, &w);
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
  if (aobj) g_object_unref(aobj);

  printf("\n%s (%d failures)\n", failures?"FAILURES":"ALL OK", failures);
  return failures;
}
