/*
 * Archimedes — archive manager of the GNOME-PLUS suite, based on
 * GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>.
 * This file is new in Archimedes (no File Roller counterpart):
 *   built-in backend self-test (--self-test).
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
