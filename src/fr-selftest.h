/*
 * fr-selftest.h — built-in integrity checks of the archive backend
 * (`archimedes --self-test`). Runs synchronously on the calling thread
 * in a private temporary directory that is removed afterwards, also
 * on failure. Part of archimedes-core; no GTK.
 */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum
{
  FR_SELFTEST_PASS,
  FR_SELFTEST_FAIL,
  FR_SELFTEST_SKIP
} FrSelfTestStatus;

/* One line of the report. `detail` is NULL or a short explanation
 * (the error message on failure, the reason on skip). */
typedef void (*FrSelfTestReportFunc) (const gchar      *name,
                                      FrSelfTestStatus  status,
                                      const gchar      *detail,
                                      gpointer          user_data);

typedef struct
{
  guint passed;
  guint failed;
  guint skipped;
  gchar *temp_dir;   /* for the log; already deleted when run() returns */
} FrSelfTestSummary;

/* Returns TRUE when nothing failed. A cancelled run counts as failed.
 * `summary` may be NULL. */
gboolean fr_selftest_run (GCancellable         *cancellable,
                          FrSelfTestReportFunc  report,
                          gpointer              user_data,
                          FrSelfTestSummary    *summary);

G_END_DECLS
