/*
 * fr-benchmark-dialog.h — GTK front end of fr-benchmark (Alt+B).
 */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Presents the benchmark dialog on `parent`. The run itself happens
 * in a GTask thread; Stop or closing the dialog cancels it. */
void fr_benchmark_dialog_show (GtkWindow *parent);

G_END_DECLS
