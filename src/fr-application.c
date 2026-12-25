/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-application.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2012 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   ported to GTK 4 / AdwApplication; accelerators registered with
 *   gtk_application_set_accels_for_action(); command-line handling rewritten.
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

#include "fr-config.h"
#include "fr-application.h"
#include "fr-window.h"

#include <glib/gi18n.h>
#include <string.h>

/**
 * SECTION: fr-application
 * @short_description: The GtkApplication object
 *
 * The GTK 3 application object already used GtkApplication; the
 * port moves it to AdwApplication (which registers the libadwaita
 * stylesheet) and sets all keyboard accelerators centrally with
 * gtk_application_set_accels_for_action() instead of the old
 * per-window GtkAccelGroup plumbing.
 *
 * Command line:
 *   archimedes [--new] [ARCHIVE…]
 * `--new` opens the "New Archive" save dialog in a fresh window.
 */

struct _FrApplication
{
  AdwApplication parent_instance;
};

G_DEFINE_TYPE (FrApplication, fr_application, ADW_TYPE_APPLICATION)

/* ------------------------------------------------------------------ */
/* Window management                                                  */

static FrWindow *
get_existing_window (FrApplication *self)
{
  GList *windows, *l;

  windows = gtk_application_get_windows (GTK_APPLICATION (self));
  for (l = windows; l != NULL; l = l->next)
    {
      if (FR_IS_WINDOW (l->data))
        {
          FrWindow *window = l->data;
          g_list_free (windows);
          return window;
        }
    }
  g_list_free (windows);
  return NULL;
}

static FrWindow *
create_window (FrApplication *self)
{
  GtkWidget *window = fr_window_new (GTK_APPLICATION (self));

  gtk_window_present (GTK_WINDOW (window));
  return FR_WINDOW (window);
}

static FrWindow *
get_or_create_window (FrApplication *self, gboolean reuse)
{
  FrWindow *window = reuse ? get_existing_window (self) : NULL;

  if (window == NULL)
    window = create_window (self);
  else
    gtk_window_present (GTK_WINDOW (window));
  return window;
}

static void
open_files_in_windows (FrApplication *self, GFile **files, guint n_files)
{
  FrWindow *window;

  if (n_files == 0)
    {
      get_or_create_window (self, TRUE);
      return;
    }

  window = get_or_create_window (self, TRUE);
  fr_window_open_file (window, files[0]);

  /* Additional files get their own windows, like the original. */
  for (guint i = 1; i < n_files; i++)
    {
      FrWindow *extra = create_window (self);
      fr_window_open_file (extra, files[i]);
    }
}

/* ------------------------------------------------------------------ */
/* GApplication vfuncs                                                */

static void
fr_application_activate (GApplication *application)
{
  get_or_create_window (FR_APPLICATION (application), TRUE);
}

static void
fr_application_open (GApplication *application,
                     GFile       **files,
                     gint          n_files,
                     const gchar  *hint)
{
  (void) hint;
  open_files_in_windows (FR_APPLICATION (application), files,
                         n_files > 0 ? (guint) n_files : 0);
}

static gboolean
idle_activate_new_action (gpointer user_data)
{
  GtkWidget *window = user_data;

  gtk_widget_activate_action (window, "win.new", NULL);
  g_object_unref (window);
  return G_SOURCE_REMOVE;
}

static gint
fr_application_command_line (GApplication            *application,
                             GApplicationCommandLine *command_line)
{
  GVariantDict *options;
  gboolean opt_new = FALSE;
  gchar **argv;
  GPtrArray *files;
  gboolean after_separator = FALSE;

  options = g_application_command_line_get_options_dict (command_line);
  if (options != NULL)
    g_variant_dict_lookup (options, "new", "b", &opt_new);

  /* Everything that is not an option is an archive to open. Paths
   * are resolved against the *caller's* working directory and URIs
   * are accepted as well (create_file_for_arg handles both), which
   * matters when the primary instance already runs elsewhere. */
  files = g_ptr_array_new_with_free_func (g_object_unref);
  argv = g_application_command_line_get_arguments (command_line, NULL);
  if (argv != NULL)
    {
      for (gint i = 1; argv[i] != NULL; i++)
        {
          const gchar *arg = argv[i];

          if (!after_separator && g_strcmp0 (arg, "--") == 0)
            {
              after_separator = TRUE;
              continue;
            }
          if (!after_separator && arg[0] == '-' && arg[1] != '\0')
            continue;   /* options were parsed by GApplication already */

          g_ptr_array_add (files,
                           g_application_command_line_create_file_for_arg (
                             command_line, arg));
        }
    }
  g_strfreev (argv);

  if (opt_new)
    {
      FrWindow *window = create_window (FR_APPLICATION (application));

      /* Trigger once the window is presented. */
      g_idle_add (idle_activate_new_action, g_object_ref (window));
    }
  else
    {
      open_files_in_windows (FR_APPLICATION (application),
                             (GFile **) files->pdata, files->len);
    }

  g_ptr_array_free (files, TRUE);
  return 0;
}

static void
fr_application_startup (GApplication *application)
{
  GtkCssProvider *provider;

  G_APPLICATION_CLASS (fr_application_parent_class)->startup (application);

  provider = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (
    provider, "/org/gnome/Archimedes/style.css");
  gtk_style_context_add_provider_for_display (
    gdk_display_get_default (),
    GTK_STYLE_PROVIDER (provider),
    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (provider);
}

/* ------------------------------------------------------------------ */
/* Accelerators                                                       */

static void
set_accels (GtkApplication *app, const gchar *action, const gchar *accel)
{
  const gchar *accels[] = { accel, NULL };

  gtk_application_set_accels_for_action (app, action, accels);
}

static void
setup_accelerators (GtkApplication *app)
{
  /* Window actions (scoped to the focused window) */
  set_accels (app, "win.new", "<Control>n");
  set_accels (app, "win.open", "<Control>o");
  set_accels (app, "win.save-as", "<Control><Shift>s");
  set_accels (app, "win.extract", "<Control>e");
  set_accels (app, "win.add-files", "<Control><Shift>a");
  set_accels (app, "win.find", "<Control>f");
  set_accels (app, "win.location", "<Control>l");
  set_accels (app, "win.select-all", "<Control>a");
  set_accels (app, "win.close", "<Control>w");
  set_accels (app, "win.delete", "Delete");
  set_accels (app, "win.properties", "<Alt>Return");
  set_accels (app, "win.preferences", "<Control>comma");
  set_accels (app, "win.benchmark", "<Alt>b");
  set_accels (app, "win.shortcuts", "<Control>question");
  set_accels (app, "win.stop", "<Control>period");
  set_accels (app, "win.back", "<Alt>Left");
  set_accels (app, "win.forward", "<Alt>Right");
  set_accels (app, "win.up", "<Alt>Up");

  /* Application actions */
  set_accels (app, "app.quit", "<Control>q");
}

/* ------------------------------------------------------------------ */
/* Class / instance init                                              */

static void
fr_application_class_init (FrApplicationClass *klass)
{
  GApplicationClass *application_class = G_APPLICATION_CLASS (klass);

  application_class->activate = fr_application_activate;
  application_class->open = fr_application_open;
  application_class->command_line = fr_application_command_line;
  application_class->startup = fr_application_startup;
}

static void
fr_application_init (FrApplication *self)
{
  g_application_add_main_option (G_APPLICATION (self),
                                 "new", 'n', 0, G_OPTION_ARG_NONE,
                                 _("Create a new archive"), NULL);
  /* The three headless modes are intercepted in main() before this
   * object exists; they are registered here only so that --help
   * lists them. */
  g_application_add_main_option (G_APPLICATION (self),
                                 "self-test", 0, 0, G_OPTION_ARG_NONE,
                                 _("Run the backend self-test and exit (no display needed)"), NULL);
  g_application_add_main_option (G_APPLICATION (self),
                                 "benchmark", 0, 0, G_OPTION_ARG_NONE,
                                 _("Run the performance benchmark and exit (no display needed)"), NULL);
  g_application_add_main_option (G_APPLICATION (self),
                                 "benchmark-json", 0, 0, G_OPTION_ARG_NONE,
                                 _("Like --benchmark, but print the report as JSON"), NULL);
  setup_accelerators (GTK_APPLICATION (self));
}

GtkApplication *
fr_application_new (void)
{
  /* HANDLES_COMMAND_LINE is what actually routes argv to the
   * command_line vfunc above (and makes "--new" work); HANDLES_OPEN
   * keeps the D-Bus Open() entry point for file managers. */
  return GTK_APPLICATION (g_object_new (FR_TYPE_APPLICATION,
                                        "application-id", APP_ID,
                                        "flags", G_APPLICATION_HANDLES_OPEN |
                                                 G_APPLICATION_HANDLES_COMMAND_LINE,
                                        NULL));
}
