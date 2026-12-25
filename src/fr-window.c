/*
 * Archimedes — archive manager of the GNOME-PLUS suite.
 * Derived from GNOME File Roller <https://gitlab.gnome.org/GNOME/file-roller>;
 * this module is the Archimedes counterpart of
 *   File Roller src/fr-window.c and
 *     src/fr-window-actions-callbacks.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 2007, 2013 Free Software Foundation, Inc.
 *   (GNOME File Roller, written by Paolo Bacchilega and the GNOME contributors)
 * Copyright (C) 2025-2026 The GNOME-PLUS Project (Archimedes contributors)
 *
 * Modified for Archimedes, 2025-2026 (notice under GPL-2.0 section 2(a)):
 *   rewritten for GTK 4 / libadwaita: GtkListView + GListModel instead of
 *   GtkTreeView, AdwToolbarView / AdwDialog instead of GtkDialog, GAction
 *   table instead of GtkUIManager; location bar, search and sorting redone.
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
#include "fr-window-private.h"
#include "fr-benchmark-dialog.h"

#include <string.h>

/**
 * SECTION: fr-window
 * @short_description: The main window
 *
 * GTK 3 → GTK 4 / libadwaita migration highlights:
 *  - GtkTreeView + GtkTreeStore → GtkListView + GListStore wrapped
 *    in GtkSortListModel + GtkFilterListModel + GtkSingleSelection,
 *    rows built by a GtkSignalListItemFactory (no more cell renderers,
 *    no more GtkTreeIter gymnastics).
 *  - GtkHeaderBar holding everything → AdwToolbarView with an
 *    AdwHeaderBar on top and a bottom bar for selection/progress.
 *  - GtkStack + GtkStackSwitcher for the welcome screen →
 *    AdwStatusPage inside a GtkStack.
 *  - GtkMenu shell with GtkMenuItems → GMenuModel shown in a
 *    GtkMenuButton and in GtkPopoverMenu context menus.
 *  - Keyboard/auto-complete plumbing by hand → GtkApplication
 *    accelerators set in fr-application.c.
 *  - Drag-and-drop: GtkDragSource/GtkDropTarget with
 *    GdkContentProvider (the GTK 3 GtkTargetList API is gone).
 *  - Responsive layout: AdwBreakpointBin collapses the header bar
 *    on narrow windows instead of custom size-allocate handlers.
 */

enum
{
  SORT_BY_NAME = 0,
  SORT_BY_SIZE = 1,
  SORT_BY_MODIFIED = 2,
  SORT_BY_TYPE = 3,
};

static void navigate_up (FrWindow *self);
static gboolean is_parent_entry (FrWindow *self, FrArchiveFile *file);

G_DEFINE_TYPE (FrWindow, fr_window, ADW_TYPE_APPLICATION_WINDOW)

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */

static void
set_action_enabled (FrWindow   *self,
                    const gchar *name,
                    gboolean     enabled)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (self), name);

  if (action != NULL)
    g_object_set (action, "enabled", enabled, NULL);
}

gboolean
fr_window_delete_recursively (const gchar *path)
{
  GFile *file = g_file_new_for_path (path);
  GError *error = NULL;
  gboolean ok;

  ok = g_file_delete (file, NULL, &error);
  if (!ok && error != NULL &&
      error->domain == G_IO_ERROR && error->code == G_IO_ERROR_NOT_EMPTY)
    {
      /* g_file_delete only removes empty dirs: recurse manually. */
      GFileEnumerator *enumerator = g_file_enumerate_children (
        file, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NONE,
        NULL, NULL);
      g_clear_error (&error);
      if (enumerator != NULL)
        {
          GFileInfo *info;
          while ((info = g_file_enumerator_next_file (enumerator, NULL, NULL)) != NULL)
            {
              GFile *child = g_file_get_child (file,
                                               g_file_info_get_name (info));
              gchar *child_path = g_file_get_path (child);
              fr_window_delete_recursively (child_path);
              g_free (child_path);
              g_object_unref (child);
              g_object_unref (info);
            }
          g_object_unref (enumerator);
        }
      ok = g_file_delete (file, NULL, &error);
    }
  g_clear_error (&error);
  g_object_unref (file);
  return ok;
}

void
fr_window_clear_undo (FrWindow *self)
{
  if (self->undo_backup != NULL)
    {
      GFile *dir = g_file_get_parent (self->undo_backup);
      gchar *dir_path = dir != NULL ? g_file_get_path (dir) : NULL;

      /* The backup lives alone in a private archimedes-backup-XXXXXX
       * folder; remove the folder, not just the file. */
      if (dir_path != NULL)
        fr_window_delete_recursively (dir_path);
      g_free (dir_path);
      g_clear_object (&dir);
    }
  g_clear_object (&self->undo_backup);
  g_clear_object (&self->undo_archive);
}

static GtkBitset *
selected_bitset (FrWindow *self)
{
  if (self->selection == NULL)
    return NULL;
  return gtk_selection_model_get_selection (GTK_SELECTION_MODEL (self->selection));
}

guint
fr_window_get_selected_files (FrWindow *self, GPtrArray *out_array)
{
  GtkBitset *bits;
  GtkBitsetIter iter;
  guint index;

  bits = selected_bitset (self);
  if (bits == NULL)
    return 0;

  if (gtk_bitset_iter_init_first (&iter, bits, &index))
    {
      do
        {
          FrArchiveFile *file;

          file = FR_ARCHIVE_FILE (g_list_model_get_item (
                                    G_LIST_MODEL (self->selection), index));
          if (file != NULL && !is_parent_entry (self, file))
            g_ptr_array_add (out_array, file);
          else if (file != NULL)
            g_object_unref (file);
        }
      while (gtk_bitset_iter_next (&iter, &index));
    }
  gtk_bitset_unref (bits);
  return out_array->len;
}

gboolean
fr_window_file_is_selected (FrWindow *self, FrArchiveFile *file)
{
  GPtrArray *selected;
  gboolean found = FALSE;

  selected = g_ptr_array_new_with_free_func (g_object_unref);
  fr_window_get_selected_files (self, selected);
  for (guint i = 0; i < selected->len; i++)
    {
      if (g_ptr_array_index (selected, i) == file)
        {
          found = TRUE;
          break;
        }
    }
  g_ptr_array_free (selected, TRUE);
  return found;
}

GFile *
fr_window_get_extract_default_dir (FrWindow *self)
{
  GFile *archive_file;

  if (self->extract_dir != NULL)
    return g_object_ref (self->extract_dir);

  archive_file = fr_archive_get_file (self->archive);
  if (archive_file != NULL)
    {
      GFile *parent = g_file_get_parent (archive_file);
      if (parent != NULL)
        return parent;
    }
  return g_file_new_for_path (g_get_home_dir ());
}

/* ------------------------------------------------------------------ */
/* Filtering & sorting                                                */

gboolean
fr_window_entry_matches (FrWindow *self, FrArchiveFile *file)
{
  gboolean matches;

  if (file == NULL || !FR_IS_ARCHIVE_FILE (file))
    return FALSE;

  if (self->search_query != NULL && self->search_query[0] != '\0')
    {
      gchar *folded = g_utf8_casefold (fr_archive_file_get_full_path (file), -1);
      matches = strstr (folded, self->search_query) != NULL;
      g_free (folded);
      return matches;
    }

  return g_strcmp0 (fr_archive_file_peek_parent_path (file),
                    self->current_path) == 0;
}

static gboolean
filter_func (gpointer item, gpointer user_data)
{
  FrWindow *self = user_data;

  return fr_window_entry_matches (self, FR_ARCHIVE_FILE (item));
}

static gint
compare_files (FrArchiveFile *fa, FrArchiveFile *fb, gint key)
{
  gboolean a_dir = fr_archive_file_get_is_directory (fa);
  gboolean b_dir = fr_archive_file_get_is_directory (fb);
  gint result = 0;

  /* Folders first (in ascending order). */
  if (a_dir != b_dir)
    return a_dir ? -1 : 1;

  switch (key)
    {
    case SORT_BY_SIZE:
      {
        guint64 sa = fr_archive_file_get_size (fa);
        guint64 sb = fr_archive_file_get_size (fb);
        result = sa < sb ? -1 : (sa > sb ? 1 : 0);
        break;
      }
    case SORT_BY_MODIFIED:
      {
        gint64 sa = fr_archive_file_get_modified (fa);
        gint64 sb = fr_archive_file_get_modified (fb);
        result = sa < sb ? -1 : (sa > sb ? 1 : 0);
        break;
      }
    case SORT_BY_TYPE:
      /* Cached description: the old version built two strings (and
       * queried the shared-mime database) on every comparison. */
      result = g_strcmp0 (fr_archive_file_get_description (fa),
                          fr_archive_file_get_description (fb));
      break;
    case SORT_BY_NAME:
    default:
      break;
    }

  if (result == 0)
    {
      /* Natural order ("file2" < "file10"), case-insensitive, with a
       * cached collation key: no allocation per comparison. */
      result = strcmp (fr_archive_file_get_collate_key (fa),
                       fr_archive_file_get_collate_key (fb));
      if (result == 0)
        result = g_strcmp0 (fr_archive_file_get_name (fa),
                            fr_archive_file_get_name (fb));
    }

  return result;
}

static GtkOrdering
column_sort_func (gconstpointer a, gconstpointer b, gpointer user_data)
{
  gint key = GPOINTER_TO_INT (user_data);
  gint result = compare_files (FR_ARCHIVE_FILE ((gpointer) a),
                               FR_ARCHIVE_FILE ((gpointer) b), key);

  return result < 0 ? GTK_ORDERING_SMALLER
         : result > 0 ? GTK_ORDERING_LARGER : GTK_ORDERING_EQUAL;
}

void
fr_window_sort_changed (FrWindow *self)
{
  gchar *column = g_settings_get_string (self->settings, "sort-column");
  gchar *order = g_settings_get_string (self->settings, "sort-order");
  GtkColumnViewColumn *sort_column = NULL;

  if (g_strcmp0 (column, "size") == 0)
    self->sort_column = SORT_BY_SIZE;
  else if (g_strcmp0 (column, "modified") == 0)
    self->sort_column = SORT_BY_MODIFIED;
  else if (g_strcmp0 (column, "type") == 0)
    self->sort_column = SORT_BY_TYPE;
  else
    self->sort_column = SORT_BY_NAME;

  self->sort_descending = g_strcmp0 (order, "descending") == 0;
  g_free (column);
  g_free (order);

  if (self->list_view == NULL)
    return;

  switch (self->sort_column)
    {
    case SORT_BY_SIZE:     sort_column = self->size_column; break;
    case SORT_BY_MODIFIED: sort_column = self->modified_column; break;
    case SORT_BY_TYPE:     sort_column = self->type_column; break;
    default:               sort_column = self->name_column; break;
    }

  self->applying_sort = TRUE;
  gtk_column_view_sort_by_column (
    self->list_view, sort_column,
    self->sort_descending ? GTK_SORT_DESCENDING
                          : GTK_SORT_ASCENDING);
  self->applying_sort = FALSE;
}

/* Header clicks change the view's GtkColumnViewSorter; mirror the
 * choice into GSettings (and thereby into the Sort By menu).
 * GtkColumnView itself has no "sort-column"/"sort-order"
 * properties — the earlier notify:: handlers never fired. */
static void
sort_column_changed (GtkSorter       *sorter,
                     GtkSorterChange  change,
                     gpointer         user_data)
{
  FrWindow *self = user_data;
  GtkColumnViewSorter *view_sorter = GTK_COLUMN_VIEW_SORTER (sorter);
  GtkColumnViewColumn *column;
  GtkSortType order;
  const gchar *key = NULL;

  (void) change;
  if (self->applying_sort || self->list_view == NULL)
    return;

  column = gtk_column_view_sorter_get_primary_sort_column (view_sorter);
  order = gtk_column_view_sorter_get_primary_sort_order (view_sorter);
  if (column == self->name_column)
    key = "name";
  else if (column == self->size_column)
    key = "size";
  else if (column == self->type_column)
    key = "type";
  else if (column == self->modified_column)
    key = "modified";
  if (key == NULL)
    return;

  g_settings_set_string (self->settings, "sort-column", key);
  g_settings_set_string (self->settings, "sort-order",
                         order == GTK_SORT_DESCENDING
                           ? "descending" : "ascending");
}

static void update_parent_entry (FrWindow *self);

void
fr_window_filter_changed (FrWindow *self)
{
  if (self->custom_filter != NULL)
    gtk_filter_changed (GTK_FILTER (self->custom_filter),
                        GTK_FILTER_CHANGE_DIFFERENT);
  /* Keep the ".." row in sync on every navigation/search change. */
  update_parent_entry (self);
  fr_window_update_visible_state (self);
}

/* ------------------------------------------------------------------ */
/* Context menu (GtkPopoverMenu)                                      */

static GMenuItem *
menu_item (const gchar *label, const gchar *action)
{
  return g_menu_item_new (label, action);
}

static gboolean
fr_window_popover_unparent_idle (gpointer user_data)
{
  GtkWidget *popover = user_data;

  if (gtk_widget_get_parent (popover) != NULL)
    gtk_widget_unparent (popover);
  g_object_unref (popover);
  return G_SOURCE_REMOVE;
}

static gboolean fr_window_popover_popup_idle (gpointer user_data);

static void
fr_window_popover_closed (GtkPopover *popover, gpointer user_data)
{
  (void) user_data;
  /* Do NOT unparent synchronously here: when a menu item is
   * activated, GtkModelButton pops the popover down (emitting
   * "closed") BEFORE GtkMenuSectionBox activates the tracker item.
   * Unparenting at that point severs the action-muxer chain, the
   * tracker item receives "action removed" and can_activate goes
   * false, so the activation is silently dropped. Deferring the
   * unparent to an idle callback lets activation complete first. */
  g_object_ref (popover);
  g_idle_add (fr_window_popover_unparent_idle, popover);
}

static void
show_context_menu (FrWindow      *self,
                   GtkWidget     *row,
                   FrArchiveFile *file,
                   double         x,
                   double         y)
{
  GMenu *menu;
  GMenu *section;
  GtkWidget *popover;
  GdkRectangle rect;
  gboolean writable = fr_archive_get_writable (self->archive);

  menu = g_menu_new ();

  section = g_menu_new ();
  if (fr_archive_file_get_is_directory (file))
    g_menu_append_item (section, menu_item (_("Open Folder"), "win.open-selected"));
  else
    g_menu_append_item (section, menu_item (_("Open"), "win.open-selected"));
  g_menu_append_item (section, menu_item (_("Extract…"), "win.extract"));
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  g_menu_append_item (section, menu_item (_("Copy"), "win.copy"));
  if (writable)
    g_menu_append_item (section, menu_item (_("Cut"), "win.cut"));
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  if (writable)
    {
      section = g_menu_new ();
      if (!fr_archive_file_get_is_directory (file))
        g_menu_append_item (section, menu_item (_("Rename…"), "win.rename"));
      g_menu_append_item (section, menu_item (_("Delete"), "win.delete"));
      g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
      g_object_unref (section);
    }

  popover = gtk_popover_menu_new_from_model (G_MENU_MODEL (menu));
  g_object_unref (menu);

  /* GTK 4: popovers are parented to their anchor widget. Parent to
   * the list view (not the row) so the action muxer chain reaches the
   * window actions reliably; translate the point accordingly. */
  gtk_widget_set_parent (popover, GTK_WIDGET (self->list_view));

  rect.x = (gint) x;
  rect.y = (gint) y;
  {
    graphene_point_t point = { (float) x, (float) y };
    graphene_point_t translated;

    if (gtk_widget_compute_point (row, GTK_WIDGET (self->list_view),
                                   &point, &translated))
      {
        rect.x = (gint) translated.x;
        rect.y = (gint) translated.y;
      }
  }
  rect.width = 1;
  rect.height = 1;
  gtk_popover_set_pointing_to (GTK_POPOVER (popover), &rect);
  gtk_popover_set_position (GTK_POPOVER (popover), GTK_POS_BOTTOM);

  g_signal_connect (popover, "closed",
                    G_CALLBACK (fr_window_popover_closed), NULL);

  /* Popup on the next idle turn: GtkMenuSectionBox schedules an
   * idle callback to sync separators/margins after building the
   * items, and measuring the popover's natural height before that
   * runs under-allocates it (the last item, "Delete", ends up
   * clipped). Our idle callback is added after theirs, so it runs
   * after the sync. */
  g_object_ref (popover);
  g_idle_add (fr_window_popover_popup_idle, popover);
}

static gboolean
fr_window_popover_popup_idle (gpointer user_data)
{
  GtkWidget *popover = user_data;

  if (gtk_widget_get_parent (popover) != NULL)
    gtk_popover_popup (GTK_POPOVER (popover));
  g_object_unref (popover);
  return G_SOURCE_REMOVE;
}

static void
select_file_in_view (FrWindow *self, FrArchiveFile *file)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->selection));

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *candidate = FR_ARCHIVE_FILE (
        g_list_model_get_item (G_LIST_MODEL (self->selection), i));
      gboolean found = candidate == file;
      g_object_unref (candidate);
      if (found)
        {
          gtk_selection_model_select_item (
            GTK_SELECTION_MODEL (self->selection), i, TRUE);
          return;
        }
    }
}

static gboolean
is_parent_entry (FrWindow *self, FrArchiveFile *file)
{
  return file != NULL && file == self->parent_file;
}

/* Keep the ".." entry (like in WinRAR) in its one-item model while
 * browsing a subfolder. The model is flattened *after* the sort
 * model, so ".." always stays the first row, whatever the sort. */
static void
update_parent_entry (FrWindow *self)
{
  gboolean in_subdir;
  guint n;

  if (self->parent_model == NULL)
    return;

  in_subdir = self->current_path != NULL && self->current_path[0] != '\0';
  n = g_list_model_get_n_items (G_LIST_MODEL (self->parent_model));

  if (in_subdir && n == 0)
    g_list_store_append (self->parent_model, self->parent_file);
  else if (!in_subdir && n > 0)
    g_list_store_remove (self->parent_model, 0);
}

static void
row_secondary_pressed (GtkGestureClick *gesture,
                       gint             n_press,
                       double           x,
                       double           y,
                       gpointer         user_data)
{
  FrWindow *self = user_data;
  GtkWidget *row;
  FrArchiveFile *file;

  (void) n_press;
  if (gtk_gesture_single_get_current_button (GTK_GESTURE_SINGLE (gesture)) != GDK_BUTTON_SECONDARY)
    return;

  row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  file = g_object_get_data (G_OBJECT (row), "file");
  if (file == NULL)
    return;

  if (is_parent_entry (self, file))
    {
      navigate_up (self);
      return;
    }

  select_file_in_view (self, file);
  show_context_menu (self, row, file, x, y);
}

static void
row_long_pressed (GtkGestureLongPress *gesture,
                  double               x,
                  double               y,
                  gpointer             user_data)
{
  FrWindow *self = user_data;
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  FrArchiveFile *file = g_object_get_data (G_OBJECT (row), "file");

  if (file == NULL)
    return;

  if (is_parent_entry (self, file))
    {
      navigate_up (self);
      return;
    }

  select_file_in_view (self, file);
  show_context_menu (self, row, file, x, y);
}

static GdkContentProvider *
row_drag_prepare (GtkDragSource *source,
                  double         x,
                  double         y,
                  gpointer       user_data)
{
  FrWindow *self = user_data;
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (source));

  (void) x;
  (void) y;

  if (is_parent_entry (self, g_object_get_data (G_OBJECT (row), "file")))
    return NULL;

  return fr_window_prepare_drag (self, row);
}

/* ------------------------------------------------------------------ */
/* List factory                                                       */

/* Column factories ------------------------------------------------- */

enum
{
  COL_NAME,
  COL_SIZE,
  COL_TYPE,
  COL_MODIFIED
};

static void
attach_cell_controllers (GtkWidget *cell, FrWindow *self)
{
  GtkGestureClick *click;
  GtkGestureLongPress *long_press;
  GtkDragSource *drag_source;

  click = GTK_GESTURE_CLICK (gtk_gesture_click_new ());
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click),
                                 GDK_BUTTON_SECONDARY);
  g_signal_connect (click, "pressed",
                    G_CALLBACK (row_secondary_pressed), self);
  gtk_widget_add_controller (cell, GTK_EVENT_CONTROLLER (click));

  long_press = GTK_GESTURE_LONG_PRESS (gtk_gesture_long_press_new ());
  g_signal_connect (long_press, "pressed",
                    G_CALLBACK (row_long_pressed), self);
  gtk_widget_add_controller (cell, GTK_EVENT_CONTROLLER (long_press));

  drag_source = gtk_drag_source_new ();
  gtk_drag_source_set_actions (drag_source, GDK_ACTION_COPY);
  g_signal_connect (drag_source, "prepare",
                    G_CALLBACK (row_drag_prepare), self);
  gtk_widget_add_controller (cell, GTK_EVENT_CONTROLLER (drag_source));
}

static GtkWidget *
make_cell (gint column, FrWindow *self)
{
  GtkWidget *cell;
  GtkWidget *icon;
  GtkWidget *label;

  if (column == COL_NAME)
    {
      GtkBox *box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));

      gtk_widget_add_css_class (GTK_WIDGET (box), "file-row");
      icon = gtk_image_new ();
      gtk_image_set_pixel_size (GTK_IMAGE (icon), 24);
      gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
      gtk_box_append (box, icon);

      label = gtk_label_new (NULL);
      gtk_label_set_xalign (GTK_LABEL (label), 0.0);
      gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (label, TRUE);
      gtk_widget_set_valign (label, GTK_ALIGN_CENTER);
      gtk_box_append (box, label);

      g_object_set_data (G_OBJECT (box), "icon", icon);
      g_object_set_data (G_OBJECT (box), "label", label);
      attach_cell_controllers (GTK_WIDGET (box), self);
      return GTK_WIDGET (box);
    }

  label = gtk_label_new ("—");
  gtk_widget_add_css_class (label, "file-row");
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_valign (label, GTK_ALIGN_CENTER);
  if (column == COL_SIZE)
    gtk_label_set_xalign (GTK_LABEL (label), 1.0);
  else
    {
      gtk_label_set_xalign (GTK_LABEL (label), 0.0);
      gtk_widget_set_hexpand (label, TRUE);
    }
  cell = label;
  g_object_set_data (G_OBJECT (cell), "label", label);
  attach_cell_controllers (cell, self);
  return cell;
}

static void
column_factory_setup (GtkSignalListItemFactory *factory,
                      GtkListItem              *list_item,
                      gpointer                  user_data)
{
  gint column = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (factory),
                                                    "column-id"));

  gtk_list_item_set_child (list_item,
                           make_cell (column, FR_WINDOW (user_data)));
}

static void
column_factory_bind (GtkSignalListItemFactory *factory,
                     GtkListItem              *list_item,
                     gpointer                  user_data)
{
  gint column = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (factory),
                                                    "column-id"));
  FrArchiveFile *file;
  GtkWidget *cell;
  GtkWidget *label;
  gchar *text;

  (void) user_data;

  file = FR_ARCHIVE_FILE (gtk_list_item_get_item (list_item));
  cell = gtk_list_item_get_child (list_item);
  label = g_object_get_data (G_OBJECT (cell), "label");
  g_object_set_data (G_OBJECT (cell), "file", file);

  switch (column)
    {
    case COL_NAME:
      {
        GtkWidget *icon = g_object_get_data (G_OBJECT (cell), "icon");
        GIcon *gicon;

        if (fr_archive_file_get_is_directory (file))
          gicon = g_themed_icon_new ("folder-symbolic");
        else
          gicon = g_content_type_get_icon (
                    fr_archive_file_get_mime_type (file));
        gtk_image_set_from_gicon (GTK_IMAGE (icon), gicon);
        g_object_unref (gicon);
        gtk_label_set_text (GTK_LABEL (label),
                            fr_archive_file_get_name (file));
        break;
      }
    case COL_SIZE:
      if (fr_archive_file_get_is_directory (file))
        gtk_label_set_text (GTK_LABEL (label), "—");
      else
        {
          text = g_format_size (fr_archive_file_get_size (file));
          gtk_label_set_text (GTK_LABEL (label), text);
          g_free (text);
        }
      break;
    case COL_TYPE:
      gtk_label_set_text (GTK_LABEL (label),
                          fr_archive_file_get_description (file));
      break;
    case COL_MODIFIED:
      if (fr_archive_file_get_modified (file) > 0)
        {
          GDateTime *date = g_date_time_new_from_unix_local (
                              (gint64) fr_archive_file_get_modified (file));
          text = g_date_time_format (date, "%d %b %Y, %H:%M");
          gtk_label_set_text (GTK_LABEL (label), text);
          g_free (text);
          g_date_time_unref (date);
        }
      else
        gtk_label_set_text (GTK_LABEL (label), "—");
      break;
    }
}

static void
column_factory_unbind (GtkSignalListItemFactory *factory,
                       GtkListItem              *list_item,
                       gpointer                  user_data)
{
  gint column = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (factory),
                                                    "column-id"));
  GtkWidget *cell = gtk_list_item_get_child (list_item);

  (void) user_data;
  g_object_set_data (G_OBJECT (cell), "file", NULL);
  if (column == COL_NAME)
    {
      GtkWidget *icon = g_object_get_data (G_OBJECT (cell), "icon");
      if (icon != NULL)
        gtk_image_clear (GTK_IMAGE (icon));
    }
}

static GtkColumnViewColumn *
make_column (FrWindow    *self,
             const gchar *title,
             gint         column_id,
             gint         sort_key,
             guint        width,
             gboolean     expand)
{
  GtkSignalListItemFactory *factory =
    GTK_SIGNAL_LIST_ITEM_FACTORY (gtk_signal_list_item_factory_new ());
  GtkColumnViewColumn *column;
  GtkCustomSorter *sorter;

  g_object_set_data (G_OBJECT (factory), "column-id",
                     GINT_TO_POINTER (column_id));
  g_signal_connect (factory, "setup",
                    G_CALLBACK (column_factory_setup), self);
  g_signal_connect (factory, "bind",
                    G_CALLBACK (column_factory_bind), self);
  g_signal_connect (factory, "unbind",
                    G_CALLBACK (column_factory_unbind), self);

  column = gtk_column_view_column_new (title,
                                       GTK_LIST_ITEM_FACTORY (factory));

  sorter = gtk_custom_sorter_new (column_sort_func,
                                  GINT_TO_POINTER (sort_key), NULL);
  gtk_column_view_column_set_sorter (column, GTK_SORTER (sorter));

  gtk_column_view_column_set_resizable (column, TRUE);
  if (expand)
    gtk_column_view_column_set_expand (column, TRUE);
  else if (width > 0)
    gtk_column_view_column_set_fixed_width (column, width);

  return column;
}

static void
list_activated (GtkListView *list_view,
                guint        position,
                gpointer     user_data)
{
  FrWindow *self = user_data;
  FrArchiveFile *file;

  (void) list_view;
  file = FR_ARCHIVE_FILE (g_list_model_get_item (
                            G_LIST_MODEL (self->selection), position));
  if (file == NULL)
    return;

  if (is_parent_entry (self, file))
    navigate_up (self);
  else if (fr_archive_file_get_is_directory (file))
    fr_window_navigate_to (self, fr_archive_file_get_full_path (file));
  else
    gtk_widget_activate_action (GTK_WIDGET (self), "win.open-selected", NULL);

  g_object_unref (file);
}

/* ------------------------------------------------------------------ */
/* Navigation                                                         */

static void
clear_queue (GQueue *queue)
{
  gchar *path;
  while ((path = g_queue_pop_head (queue)) != NULL)
    g_free (path);
}

void
fr_window_reset_navigation (FrWindow *self)
{
  g_free (self->current_path);
  self->current_path = g_strdup ("");
  clear_queue (&self->back_queue);
  clear_queue (&self->forward_queue);
  update_parent_entry (self);
}

static void
set_current_path (FrWindow *self, const gchar *path)
{
  g_free (self->current_path);
  self->current_path = g_strdup (path != NULL ? path : "");
  fr_window_filter_changed (self);
  fr_window_refresh_pathbar (self);
  fr_window_refresh_title (self);
  fr_window_refresh_actions (self);
  update_parent_entry (self);
}

void
fr_window_navigate_to (FrWindow *self, const gchar *path)
{
  const gchar *target = path != NULL ? path : "";

  if (g_strcmp0 (target, self->current_path) == 0)
    return;

  g_queue_push_tail (&self->back_queue, g_strdup (self->current_path));
  clear_queue (&self->forward_queue);
  set_current_path (self, target);
}

static void
navigate_back (FrWindow *self)
{
  gchar *target;

  if (g_queue_is_empty (&self->back_queue))
    return;
  target = g_queue_pop_tail (&self->back_queue);
  g_queue_push_tail (&self->forward_queue, g_strdup (self->current_path));
  set_current_path (self, target);
  g_free (target);
}

static void
navigate_forward (FrWindow *self)
{
  gchar *target;

  if (g_queue_is_empty (&self->forward_queue))
    return;
  target = g_queue_pop_tail (&self->forward_queue);
  g_queue_push_tail (&self->back_queue, g_strdup (self->current_path));
  set_current_path (self, target);
  g_free (target);
}

static void
navigate_up (FrWindow *self)
{
  gchar *slash;

  if (self->current_path == NULL || self->current_path[0] == '\0')
    return;
  slash = strrchr (self->current_path, '/');
  if (slash == NULL)
    fr_window_navigate_to (self, "");
  else
    {
      gchar *parent = g_strndup (self->current_path,
                                 slash - self->current_path);
      fr_window_navigate_to (self, parent);
      g_free (parent);
    }
}

/* ------------------------------------------------------------------ */
/* Title, selection label, visible state                              */

void
fr_window_refresh_title (FrWindow *self)
{
  GFile *file = fr_archive_get_file (self->archive);

  if (file == NULL)
    gtk_window_set_title (GTK_WINDOW (self), _("Archimedes"));
  else
    {
      gchar *name = g_file_get_basename (file);
      gtk_window_set_title (GTK_WINDOW (self), name);
      g_free (name);
    }

  /* Sidebar comment section: shown only when the archive has a comment */
  if (self->comment_label != NULL)
    {
      const gchar *comment = file != NULL
                               ? fr_archive_get_comment (self->archive)
                               : NULL;

      if (comment != NULL && comment[0] != '\0')
        {
          gtk_label_set_text (self->comment_label, comment);
          gtk_widget_set_visible (self->comment_section, TRUE);
        }
      else
        gtk_widget_set_visible (self->comment_section, FALSE);
    }
}

static void
update_selection_label (FrWindow *self)
{
  GtkBitset *bits;
  guint64 selected = 0;
  gchar *text;

  if (fr_archive_get_file (self->archive) == NULL)
    {
      gtk_label_set_text (self->selection_label, "");
      return;
    }

  bits = selected_bitset (self);
  if (bits != NULL)
    {
      selected = gtk_bitset_get_size (bits);
      gtk_bitset_unref (bits);
    }

  gchar *size = g_format_size (fr_archive_get_total_size (self->archive));
  if (selected > 0)
    {
      /* Compute the size of the selection only when needed. */
      GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);
      guint64 selected_size = 0;
      fr_window_get_selected_files (self, files);
      selected = files->len;
      for (guint i = 0; i < files->len; i++)
        {
          FrArchiveFile *file = g_ptr_array_index (files, i);
          if (!fr_archive_file_get_is_directory (file))
            selected_size += fr_archive_file_get_size (file);
        }
      g_ptr_array_free (files, TRUE);
      if (selected > 0)
        {
          gchar *selected_size_str = g_format_size (selected_size);
          text = g_strdup_printf (ngettext ("%u file selected · %s",
                                            "%u files selected · %s",
                                            (unsigned) selected),
                                  (unsigned) selected, selected_size_str);
          g_free (selected_size_str);
        }
    }
  if (selected == 0)
    {
      text = g_strdup_printf (ngettext ("%u file · %s",
                                        "%u files · %s",
                                        fr_archive_get_file_count (self->archive)),
                              fr_archive_get_file_count (self->archive), size);
    }
  g_free (size);

  gtk_label_set_text (self->selection_label, text);
  g_free (text);
}

void
fr_window_update_visible_state (FrWindow *self)
{
  GListStore *store;
  guint count = 0;

  if (fr_archive_get_file (self->archive) == NULL)
    {
      gtk_stack_set_visible_child_name (self->main_stack, "welcome");
      return;
    }

  store = fr_archive_get_files (self->archive);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (store));

  if (n == 0)
    {
      gtk_stack_set_visible_child_name (self->main_stack, "empty-archive");
      return;
    }
  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *file = FR_ARCHIVE_FILE (
        g_list_model_get_item (G_LIST_MODEL (store), i));
      if (fr_window_entry_matches (self, file))
        count++;
      g_object_unref (file);
    }

  if (count > 0)
    gtk_stack_set_visible_child_name (self->main_stack, "list");
  else if (self->current_path != NULL && self->current_path[0] != '\0')
    /* In a subfolder the ".." row is always present in the list (it
     * bypasses the filter), so keep the list page visible even when
     * nothing matches: the user can still go up one level. */
    gtk_stack_set_visible_child_name (self->main_stack, "list");
  else if (self->search_query != NULL && self->search_query[0] != '\0')
    gtk_stack_set_visible_child_name (self->main_stack, "no-results");
  else
    gtk_stack_set_visible_child_name (self->main_stack, "empty");
}

void
fr_window_refresh_actions (FrWindow *self)
{
  gboolean has_archive;
  gboolean writable;
  gboolean busy = self->busy;
  guint64 selected = 0;
  gboolean single_selected = FALSE;
  gboolean selected_is_dir = FALSE;

  has_archive = fr_archive_get_file (self->archive) != NULL;
  writable = has_archive && fr_archive_get_writable (self->archive);

  /* Count only real files: the ".." entry is selectable in the
   * view but must never enable copy/cut/delete/open actions. */
  {
    GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);
    fr_window_get_selected_files (self, files);
    selected = files->len;
    if (files->len == 1)
      {
        single_selected = TRUE;
        selected_is_dir = fr_archive_file_get_is_directory (
                            g_ptr_array_index (files, 0));
      }
    g_ptr_array_free (files, TRUE);
  }

  set_action_enabled (self, "new", !busy);
  set_action_enabled (self, "open", !busy);
  set_action_enabled (self, "save-as", has_archive && !busy);
  set_action_enabled (self, "extract", has_archive && !busy);
  set_action_enabled (self, "add-files", writable && !busy);
  set_action_enabled (self, "open-selected", single_selected && !busy);
  set_action_enabled (self, "copy", selected > 0 && !busy);
  set_action_enabled (self, "cut", selected > 0 && writable && !busy);
  set_action_enabled (self, "delete", selected > 0 && writable && !busy);
  set_action_enabled (self, "rename",
                      single_selected && !selected_is_dir && writable && !busy);
  set_action_enabled (self, "test", has_archive && !busy);
  set_action_enabled (self, "properties", has_archive && !busy);
  set_action_enabled (self, "close", has_archive && !busy);
  set_action_enabled (self, "find", has_archive && !busy);
  set_action_enabled (self, "location", has_archive && !busy);
  set_action_enabled (self, "select-all", has_archive && !busy);
  set_action_enabled (self, "up",
                      has_archive && !busy &&
                      self->current_path != NULL &&
                      self->current_path[0] != '\0');
  set_action_enabled (self, "back", !busy && !g_queue_is_empty (&self->back_queue));
  set_action_enabled (self, "forward",
                      !busy && !g_queue_is_empty (&self->forward_queue));
  set_action_enabled (self, "stop", busy);
  set_action_enabled (self, "undo-delete",
                      self->undo_backup != NULL && !busy && has_archive &&
                      self->undo_archive != NULL &&
                      g_file_equal (self->undo_archive,
                                    fr_archive_get_file (self->archive)));
  set_action_enabled (self, "sort-by", has_archive && !busy);
  set_action_enabled (self, "sort-order", has_archive && !busy);

  gtk_widget_set_sensitive (GTK_WIDGET (self->back_button),
                            !busy && !g_queue_is_empty (&self->back_queue));
  gtk_widget_set_sensitive (GTK_WIDGET (self->forward_button),
                            !busy && !g_queue_is_empty (&self->forward_queue));
  gtk_widget_set_sensitive (GTK_WIDGET (self->add_button), writable && !busy);
  gtk_widget_set_sensitive (GTK_WIDGET (self->search_button),
                            has_archive && !busy);

  update_selection_label (self);
}

/* ------------------------------------------------------------------ */
/* Path bar                                                           */

void
fr_window_refresh_pathbar (FrWindow *self)
{
  gchar *text;

  /* The location entry lives in the header bar and always shows the
   * current folder. Never overwrite text the user is typing. */
  if (gtk_widget_has_focus (GTK_WIDGET (self->location_entry)))
    return;

  if (self->current_path != NULL && self->current_path[0] != '\0')
    text = g_strconcat ("/", self->current_path, NULL);
  else
    text = g_strdup ("/");

  gtk_editable_set_text (GTK_EDITABLE (self->location_entry), text);
  g_free (text);
}

static gboolean
location_key_pressed (GtkEventControllerKey *controller,
                      guint                  keyval,
                      guint                  keycode,
                      guint                  state,
                      gpointer               user_data)
{
  FrWindow *self = user_data;

  (void) controller;
  (void) keycode;
  (void) state;
  if (keyval == GDK_KEY_Escape)
    {
      gchar *text;

      if (self->current_path != NULL && self->current_path[0] != '\0')
        text = g_strconcat ("/", self->current_path, NULL);
      else
        text = g_strdup ("/");
      gtk_editable_set_text (GTK_EDITABLE (self->location_entry), text);
      g_free (text);
      gtk_widget_grab_focus (GTK_WIDGET (self->list_view));
      return TRUE;
    }
  return FALSE;
}

static gboolean
folder_exists_in_archive (FrWindow *self, const gchar *path)
{
  GListStore *store = fr_archive_get_files (self->archive);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (store));

  if (path == NULL || path[0] == '\0')
    return TRUE;

  for (guint i = 0; i < n; i++)
    {
      FrArchiveFile *file = FR_ARCHIVE_FILE (
        g_list_model_get_item (G_LIST_MODEL (store), i));
      gboolean exists =
        g_strcmp0 (fr_archive_file_peek_parent_path (file), path) == 0 ||
        (fr_archive_file_get_is_directory (file) &&
         g_strcmp0 (fr_archive_file_get_full_path (file), path) == 0);
      g_object_unref (file);
      if (exists)
        return TRUE;
    }
  return FALSE;
}

static void
location_activated (GtkEntry *entry, gpointer user_data)
{
  FrWindow *self = user_data;
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (entry));
  const gchar *path = text;

  while (path != NULL && path[0] == '/')
    path++;

  if (!folder_exists_in_archive (self, path))
    {
      fr_window_show_error (self, _("Folder not found"),
                            text != NULL ? text : "");
      return;
    }

  fr_window_navigate_to (self, path);
  gtk_widget_grab_focus (GTK_WIDGET (self->list_view));
}

/* ------------------------------------------------------------------ */
/* Search                                                             */

static void
search_changed (GtkSearchEntry *entry, gpointer user_data)
{
  FrWindow *self = user_data;
  const gchar *text = gtk_editable_get_text (GTK_EDITABLE (entry));

  g_free (self->search_query);
  self->search_query = (text != NULL && text[0] != '\0')
                         ? g_utf8_casefold (text, -1)
                         : NULL;
  fr_window_filter_changed (self);
  fr_window_refresh_title (self);
}

static void
search_toggled (GtkToggleButton *button, gpointer user_data)
{
  FrWindow *self = user_data;
  gboolean active = gtk_toggle_button_get_active (button);

  gtk_search_bar_set_search_mode (self->search_bar, active);
  if (active)
    gtk_widget_grab_focus (GTK_WIDGET (self->search_entry));
  else
    {
      gtk_editable_set_text (GTK_EDITABLE (self->search_entry), "");
      gtk_widget_grab_focus (GTK_WIDGET (self->list_view));
    }
}

static void
search_stop (GtkSearchEntry *entry, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) entry;
  gtk_toggle_button_set_active (self->search_button, FALSE);
}

static void
clear_search_clicked (GtkButton *button, gpointer user_data)
{
  (void) button;
  gtk_widget_activate_action (GTK_WIDGET (user_data), "win.find", NULL);
}

/* ------------------------------------------------------------------ */
/* Operations: progress, toasts, errors, reload                       */

/* Minimum interval between two pushes into the progress widgets.
 * The backend reports after every 64 KiB block, i.e. ~16000 times
 * per GiB; without a limit each report allocated a message, woke
 * the main loop and relaid out the label, and the main loop fell
 * behind on fast disks. */
#define PROGRESS_INTERVAL_US (G_USEC_PER_SEC / 30)

static gboolean
progress_source_func (gpointer user_data)
{
  FrWindow *self = user_data;
  double fraction;
  gchar *file = NULL;

  g_mutex_lock (&self->progress_lock);
  self->progress_source = 0;
  self->progress_shown_at = g_get_monotonic_time ();
  fraction = self->progress_fraction;
  if (self->progress_file_dirty)
    {
      file = g_strdup (self->progress_file);
      self->progress_file_dirty = FALSE;
    }
  g_mutex_unlock (&self->progress_lock);

  if (self->progress_bar != NULL)
    {
      if (fraction >= 0)
        gtk_progress_bar_set_fraction (self->progress_bar, fraction);
      else
        gtk_progress_bar_pulse (self->progress_bar);
      if (file != NULL)
        gtk_label_set_text (self->progress_label, file);
    }

  g_free (file);
  return G_SOURCE_REMOVE;
}

void
fr_window_progress_callback (double       fraction,
                             const gchar *current_file,
                             gpointer     user_data)
{
  FrWindow *self = user_data;

  /* Called on the worker thread: record the newest state and make
   * sure exactly one main-loop source is pending, scheduled no
   * earlier than PROGRESS_INTERVAL_US after the previous push. */
  g_mutex_lock (&self->progress_lock);
  self->progress_fraction = fraction;
  if (current_file != NULL &&
      g_strcmp0 (current_file, self->progress_file) != 0)
    {
      g_free (self->progress_file);
      self->progress_file = g_strdup (current_file);
      self->progress_file_dirty = TRUE;
    }
  if (self->progress_source == 0)
    {
      gint64 elapsed = g_get_monotonic_time () - self->progress_shown_at;
      guint delay_ms = 0;

      if (elapsed < PROGRESS_INTERVAL_US)
        delay_ms = (guint) ((PROGRESS_INTERVAL_US - elapsed) / 1000) + 1;
      /* g_timeout_add_full() is safe from any thread; the source is
       * attached to the default main context (the GTK one). */
      self->progress_source =
        g_timeout_add_full (G_PRIORITY_DEFAULT, delay_ms,
                            progress_source_func,
                            g_object_ref (self), g_object_unref);
    }
  g_mutex_unlock (&self->progress_lock);
}

void
fr_window_begin_operation (FrWindow *self, const gchar *label)
{
  if (self->busy)
    return;
  self->busy = TRUE;

  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();

  /* Forget leftovers of the previous operation so that a late
   * source cannot overwrite the new label and the first report of
   * the new run is always pushed. */
  g_mutex_lock (&self->progress_lock);
  if (self->progress_source != 0)
    {
      g_source_remove (self->progress_source);
      self->progress_source = 0;
    }
  g_clear_pointer (&self->progress_file, g_free);
  self->progress_file_dirty = FALSE;
  self->progress_fraction = 0.0;
  self->progress_shown_at = 0;
  g_mutex_unlock (&self->progress_lock);

  gtk_label_set_text (self->progress_label, label != NULL ? label : "");
  gtk_progress_bar_set_fraction (self->progress_bar, 0.0);
  gtk_stack_set_visible_child_name (self->bottom_stack, "progress");
  fr_window_refresh_actions (self);
}

void
fr_window_end_operation (FrWindow *self)
{
  self->busy = FALSE;
  g_clear_object (&self->cancellable);
  gtk_stack_set_visible_child_name (self->bottom_stack, "selection");
  fr_window_refresh_actions (self);
}

void
fr_window_show_toast (FrWindow    *self,
                      const gchar *title,
                      const gchar *button_label,
                      const gchar *action_name,
                      GVariant    *action_target)
{
  AdwToast *toast;

  if (self->toast_overlay == NULL || title == NULL)
    return;

  toast = adw_toast_new (title);
  if (button_label != NULL && action_name != NULL)
    {
      adw_toast_set_button_label (toast, button_label);
      adw_toast_set_action_name (toast, action_name);
      if (action_target != NULL)
        adw_toast_set_action_target_value (toast, action_target);
    }
  adw_toast_set_timeout (toast, 10);
  adw_toast_overlay_add_toast (self->toast_overlay, toast);
}

void
fr_window_show_error (FrWindow *self, const gchar *heading,
                      const gchar *message)
{
  fr_show_error_dialog (GTK_WINDOW (self), heading, message);
}

static void
reload_done (GObject      *source,
             GAsyncResult *result,
             gpointer      user_data)
{
  FrWindow *self = user_data;
  GError *error = NULL;

  (void) source;
  fr_window_end_operation (self);

  if (fr_archive_load_finish (self->archive, result, &error))
    fr_window_after_load_success (self);
  else
    {
      fr_window_show_error (self, _("Could not reload the archive"),
                            error != NULL ? error->message : "");
      fr_window_update_visible_state (self);
    }
  g_clear_error (&error);
}

void
fr_window_reload_archive (FrWindow *self)
{
  if (fr_archive_get_file (self->archive) == NULL)
    return;
  fr_window_begin_operation (self, _("Loading…"));
  fr_archive_load_async (self->archive, NULL, self->cancellable,
                         reload_done, self);
}

void
fr_window_after_load_success (FrWindow *self)
{
  fr_window_reset_navigation (self);
  fr_window_filter_changed (self);
  fr_window_refresh_pathbar (self);
  fr_window_refresh_title (self);
  fr_window_refresh_actions (self);
  fr_window_add_recent (self, fr_archive_get_file (self->archive));
  fr_window_refresh_recents (self);
}

/* ------------------------------------------------------------------ */
/* Recent archives                                                    */

void
fr_window_add_recent (FrWindow *self, GFile *file)
{
  GtkRecentManager *manager;
  GtkRecentData data;
  gchar *uri, *basename, *content_type, *mime;

  (void) self;
  if (file == NULL)
    return;
  if (!g_settings_get_boolean (self->settings, "add-to-recents"))
    return;

  manager = gtk_recent_manager_get_default ();
  basename = g_file_get_basename (file);
  content_type = g_content_type_guess (basename, NULL, 0, NULL);
  mime = g_content_type_get_mime_type (content_type != NULL
                                          ? content_type
                                          : "application/octet-stream");
  uri = g_file_get_uri (file);

  memset (&data, 0, sizeof (data));
  data.display_name = basename;
  data.description = _("Archive");
  data.mime_type = mime;
  data.app_name = "Archimedes";
  data.app_exec = "archimedes %u";

  gtk_recent_manager_add_full (manager, uri, &data);

  g_free (uri);
  g_free (basename);
  g_free (content_type);
  g_free (mime);
}

static void
recent_row_activated (GtkListBox    *list,
                      GtkListBoxRow *row,
                      gpointer       user_data)
{
  FrWindow *self = user_data;
  GFile *file = g_object_get_data (G_OBJECT (row), "file");

  (void) list;
  if (file != NULL)
    fr_window_open_file (self, file);
}

void
fr_window_refresh_recents (FrWindow *self)
{
  GtkRecentManager *manager;
  GList *items, *l;
  GtkWidget *child;
  guint shown = 0;

  if (self->recent_list == NULL)
    return;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self->recent_list))) != NULL)
    gtk_list_box_remove (self->recent_list, child);

  manager = gtk_recent_manager_get_default ();
  items = gtk_recent_manager_get_items (manager);

  for (l = items; l != NULL && shown < 5; l = l->next)
    {
      GtkRecentInfo *info = l->data;
      const gchar *mime;
      const gchar *uri;
      AdwActionRow *row;
      GFile *file;
      gchar *path;

      mime = gtk_recent_info_get_mime_type (info);
      if (mime == NULL || !g_str_has_prefix (mime, "application/"))
        continue;
      uri = gtk_recent_info_get_uri (info);
      if (uri == NULL)
        continue;

      row = ADW_ACTION_ROW (adw_action_row_new ());
      adw_preferences_row_set_title (ADW_PREFERENCES_ROW (row),
                                     gtk_recent_info_get_display_name (info));

      path = g_filename_from_uri (uri, NULL, NULL);
      adw_action_row_set_subtitle (row, path != NULL ? path : uri);
      g_free (path);

      adw_action_row_add_prefix (row,
                                 gtk_image_new_from_icon_name ("package-x-generic-symbolic"));

      file = g_file_new_for_uri (uri);
      g_object_set_data_full (G_OBJECT (row), "file", file,
                              (GDestroyNotify) g_object_unref);
      gtk_list_box_append (self->recent_list, GTK_WIDGET (row));
      shown++;
    }

  g_list_free_full (items, (GDestroyNotify) gtk_recent_info_unref);
  gtk_widget_set_visible (GTK_WIDGET (self->recent_section), shown > 0);
}

/* ------------------------------------------------------------------ */
/* Window-local actions                                               */

static void
act_back (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  navigate_back (FR_WINDOW (user_data));
}

static void
act_forward (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  navigate_forward (FR_WINDOW (user_data));
}

static void
act_up (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  navigate_up (FR_WINDOW (user_data));
}

static void
act_find (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  gtk_toggle_button_set_active (
    self->search_button,
    !gtk_toggle_button_get_active (self->search_button));
}

static void
act_location (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  gtk_widget_grab_focus (GTK_WIDGET (self->location_entry));
  gtk_editable_select_region (GTK_EDITABLE (self->location_entry), 0, -1);
}

static void
act_select_all (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  gtk_selection_model_select_all (GTK_SELECTION_MODEL (self->selection));
}

static void
act_stop (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  if (self->cancellable != NULL)
    g_cancellable_cancel (self->cancellable);
}

static void
act_close (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  if (self->busy)
    return;

  fr_archive_set_file (self->archive, NULL);
  fr_archive_set_password (self->archive, NULL);
  fr_window_clear_undo (self);
  gtk_toggle_button_set_active (self->search_button, FALSE);
  fr_window_reset_navigation (self);
  fr_window_refresh_pathbar (self);
  fr_window_refresh_title (self);
  fr_window_refresh_actions (self);
  fr_window_update_visible_state (self);
  fr_window_refresh_recents (self);
}

static void
act_properties (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  fr_properties_dialog_show (GTK_WINDOW (user_data),
                             FR_WINDOW (user_data)->archive);
}

static void
act_preferences (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = user_data;

  (void) action; (void) parameter;
  fr_preferences_dialog_show (GTK_WINDOW (self), self->settings);
}

static void
act_shortcuts (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  fr_shortcuts_dialog_show (GTK_WINDOW (user_data));
}

static void
act_benchmark (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  (void) action; (void) parameter;
  fr_benchmark_dialog_show (GTK_WINDOW (user_data));
}

static void
act_about (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  AdwAboutDialog *dialog;

  (void) action; (void) parameter;
  /* Attribution: Archimedes is a derivative work of GNOME File Roller
   * (GPL-2.0-or-later). Both copyright holders and the original
   * developer are named here, as in AUTHORS and the source headers. */
  const gchar *developers[] = {
    N_("The GNOME-PLUS Project (Archimedes)"),
    N_("Paolo Bacchilega (GNOME File Roller)"),
    N_("The GNOME File Roller contributors"),
    NULL
  };
  const gchar *upstream[] = {
    "GNOME File Roller https://gitlab.gnome.org/GNOME/file-roller",
    NULL
  };
  gchar *translated_developers[G_N_ELEMENTS (developers)];
  guint i;

  for (i = 0; developers[i] != NULL; i++)
    translated_developers[i] = g_strdup (_(developers[i]));
  translated_developers[i] = NULL;

  dialog = ADW_ABOUT_DIALOG (adw_about_dialog_new ());
  adw_about_dialog_set_application_name (dialog, _("Archimedes"));
  adw_about_dialog_set_application_icon (dialog, ICON_NAME);
  adw_about_dialog_set_version (dialog, VERSION);
  adw_about_dialog_set_developer_name (dialog, _("The GNOME-PLUS Project"));
  adw_about_dialog_set_website (dialog, "https://github.com/AINOnoko/GNOME-Plus-Archimedes");
  adw_about_dialog_set_issue_url (dialog, "https://github.com/AINOnoko/GNOME-Plus-Archimedes/issues");
  adw_about_dialog_set_copyright (dialog,
                                  _("Copyright © 2025–2026 The GNOME-PLUS Project (Archimedes contributors)\n"
                                    "Copyright © 2001–2024 Free Software Foundation, Inc. — "
                                    "GNOME File Roller, Paolo Bacchilega and the GNOME contributors"));
  adw_about_dialog_set_comments (dialog,
                                 _("Create and modify archives.\n"
                                   "Archimedes is part of the GNOME-PLUS suite. "
                                   "It is based on GNOME File Roller, reworked for GTK 4 "
                                   "and libadwaita with a direct libarchive backend."));
  adw_about_dialog_set_developers (dialog, (const gchar **) translated_developers);
  adw_about_dialog_add_acknowledgement_section (dialog,
                                                _("Based on GNOME File Roller"),
                                                upstream);
  /* Translators: credit for the translation of this program; replace with
   * your name(s) and, optionally, e-mail addresses, one per line. */
  adw_about_dialog_set_translator_credits (dialog, _("translator-credits"));
  adw_about_dialog_set_license_type (dialog, GTK_LICENSE_GPL_2_0);
  adw_dialog_present (ADW_DIALOG (dialog), GTK_WIDGET (user_data));

  for (i = 0; translated_developers[i] != NULL; i++)
    g_free (translated_developers[i]);
}

static void
act_help (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  FrWindow *self = FR_WINDOW (user_data);
  GAppInfo *help_app;
  gboolean launched = FALSE;

  (void) action; (void) parameter;

  /* Standard GNOME help URI. When no help viewer is installed we
   * fall back to a short usage dialog. (gtk_show_uri is void in
   * GTK 4, so probe for a "help" handler first.) */
  help_app = g_app_info_get_default_for_uri_scheme ("help");
  if (help_app != NULL)
    {
      GtkUriLauncher *launcher =
        gtk_uri_launcher_new ("help:org.gnome.Archimedes");

      gtk_uri_launcher_launch (launcher, GTK_WINDOW (self), NULL, NULL, NULL);
      g_object_unref (launcher);
      g_object_unref (help_app);
      launched = TRUE;
    }

  if (!launched)
    {
      AdwDialog *dialog;

      dialog = adw_alert_dialog_new (
                 _("Archimedes Help"),
                 _("Open an archive with the Open button, or drag files onto the "
                   "window. Double-click a folder to browse inside it; the \"..\" row "
                   "goes up one level. Use the main menu to extract, add, delete or "
                   "test files. Press Ctrl+F to search."));
      adw_alert_dialog_add_response (ADW_ALERT_DIALOG (dialog),
                                     "close", _("Close"));
      adw_alert_dialog_set_default_response (ADW_ALERT_DIALOG (dialog),
                                             "close");
      adw_dialog_present (dialog, GTK_WIDGET (self));
    }
}

/* Sort actions (stateful, backed by GSettings) ---------------------- */

static void
sync_sort_action_states (FrWindow *self)
{
  GAction *action;
  gchar *column, *order;

  column = g_settings_get_string (self->settings, "sort-column");
  action = g_action_map_lookup_action (G_ACTION_MAP (self), "sort-by");
  if (action != NULL)
    g_simple_action_set_state (G_SIMPLE_ACTION (action),
                               g_variant_new_string (column));
  g_free (column);

  order = g_settings_get_string (self->settings, "sort-order");
  action = g_action_map_lookup_action (G_ACTION_MAP (self), "sort-order");
  if (action != NULL)
    g_simple_action_set_state (G_SIMPLE_ACTION (action),
                               g_variant_new_boolean (g_strcmp0 (order, "descending") == 0));
  g_free (order);
}

static void
on_settings_sort_changed (GSettings *settings,
                          gchar     *key,
                          gpointer   user_data)
{
  FrWindow *self = user_data;

  (void) settings;
  (void) key;
  fr_window_sort_changed (self);
  sync_sort_action_states (self);
}

static void
sort_by_change_state (GSimpleAction *action,
                      GVariant      *value,
                      gpointer       user_data)
{
  FrWindow *self = user_data;

  g_simple_action_set_state (action, value);
  g_settings_set_string (self->settings, "sort-column",
                         g_variant_get_string (value, NULL));
}

static void
sort_order_change_state (GSimpleAction *action,
                         GVariant      *value,
                         gpointer       user_data)
{
  FrWindow *self = user_data;
  gboolean descending = g_variant_get_boolean (value);

  g_simple_action_set_state (action, value);
  g_settings_set_string (self->settings, "sort-order",
                         descending ? "descending" : "ascending");
}

/* ------------------------------------------------------------------ */
/* Primary menu                                                       */

static void
append_radio_item (GMenu       *menu,
                   const gchar *label,
                   const gchar *action_name,
                   GVariant    *target)
{
  GMenuItem *item = g_menu_item_new (label, NULL);

  g_menu_item_set_action_and_target_value (item, action_name, target);
  g_menu_append_item (menu, item);
  g_object_unref (item);
}

static GMenu *
build_sort_menu_model (void)
{
  GMenu *sort_menu = g_menu_new ();
  GMenu *section;

  section = g_menu_new ();
  append_radio_item (section, _("Name"), "win.sort-by",
                     g_variant_new_string ("name"));
  append_radio_item (section, _("Size"), "win.sort-by",
                     g_variant_new_string ("size"));
  append_radio_item (section, _("Type"), "win.sort-by",
                     g_variant_new_string ("type"));
  append_radio_item (section, _("Modified"), "win.sort-by",
                     g_variant_new_string ("modified"));
  g_menu_append_section (sort_menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  section = g_menu_new ();
  append_radio_item (section, _("Ascending"), "win.sort-order",
                     g_variant_new_boolean (FALSE));
  append_radio_item (section, _("Descending"), "win.sort-order",
                     g_variant_new_boolean (TRUE));
  g_menu_append_section (sort_menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  return sort_menu;
}

static GMenu *
build_primary_menu (void)
{
  GMenu *menu = g_menu_new ();
  GMenu *section;

  /* File */
  section = g_menu_new ();
  g_menu_append_item (section, menu_item (_("New Archive"), "win.new"));
  g_menu_append_item (section, menu_item (_("Open…"), "win.open"));
  g_menu_append_item (section, menu_item (_("Save Archive As…"), "win.save-as"));
  g_menu_append_item (section, menu_item (_("Add Files…"), "win.add-files"));
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* Edit / archive operations */
  section = g_menu_new ();
  g_menu_append_item (section, menu_item (_("Extract…"), "win.extract"));
  g_menu_append_item (section, menu_item (_("Delete"), "win.delete"));
  g_menu_append_item (section, menu_item (_("Test Integrity"), "win.test"));
  g_menu_append_item (section, menu_item (_("Properties"), "win.properties"));
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* Sort submenu */
  {
    GMenu *sort_menu = build_sort_menu_model ();
    GMenuItem *sort_item = g_menu_item_new_submenu (
                             _("Sort By"), G_MENU_MODEL (sort_menu));

    section = g_menu_new ();
    g_menu_append_item (section, sort_item);
    g_object_unref (sort_item);
    g_object_unref (sort_menu);
    g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
    g_object_unref (section);
  }

  /* Application */
  section = g_menu_new ();
  g_menu_append_item (section, menu_item (_("Preferences"), "win.preferences"));
  g_menu_append_item (section, menu_item (_("Benchmark"), "win.benchmark"));
  g_menu_append_item (section, menu_item (_("Keyboard Shortcuts"), "win.shortcuts"));
  g_menu_append_item (section, menu_item (_("Help"), "win.help"));
  g_menu_append_item (section, menu_item (_("About Archimedes"), "win.about"));
  g_menu_append_item (section, menu_item (_("Quit"), "app.quit"));
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  return menu;
}

/* ------------------------------------------------------------------ */
/* Drop target                                                        */

static gboolean
drop_handler (GtkDropTarget *target,
              const GValue  *value,
              double         x,
              double         y,
              gpointer       user_data)
{
  FrWindow *self = user_data;
  GFile *file;
  GList *files;

  (void) target;
  (void) x;
  (void) y;

  file = g_value_get_object (value);
  if (file == NULL)
    return FALSE;

  files = g_list_append (NULL, g_object_ref (file));
  fr_window_handle_dropped_files (self, files);
  g_list_free_full (files, g_object_unref);
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* UI construction                                                    */

static GtkWidget *
icon_button (const gchar *icon_name,
             const gchar *action_name,
             const gchar *tooltip)
{
  GtkButton *button = GTK_BUTTON (gtk_button_new_from_icon_name (icon_name));

  if (action_name != NULL)
    g_object_set (button, "action-name", action_name, NULL);
  gtk_widget_set_tooltip_text (GTK_WIDGET (button), tooltip);
  return GTK_WIDGET (button);
}

static void
build_ui (FrWindow *self)
{
  AdwToolbarView *toolbar;
  AdwHeaderBar *header;
  GtkBox *root;
  GtkBox *bottom_bar, *selection_box, *progress_box;
  GtkStack *stack;

  toolbar = ADW_TOOLBAR_VIEW (adw_toolbar_view_new ());

  /* Content header bar --------------------------------------------- */
  header = ADW_HEADER_BAR (adw_header_bar_new ());

  self->back_button = GTK_BUTTON (icon_button ("go-previous-symbolic",
                                               "win.back", _("Back")));
  self->forward_button = GTK_BUTTON (icon_button ("go-next-symbolic",
                                                  "win.forward",
                                                  _("Forward")));
  adw_header_bar_pack_start (header, GTK_WIDGET (self->back_button));
  adw_header_bar_pack_start (header, GTK_WIDGET (self->forward_button));

  {
    GtkWidget *open_button =
      icon_button ("folder-open-symbolic", "win.open", _("Open…"));

    adw_header_bar_pack_start (header, open_button);
  }

  self->search_button = GTK_TOGGLE_BUTTON (gtk_toggle_button_new ());
  gtk_button_set_icon_name (GTK_BUTTON (self->search_button),
                            "system-search-symbolic");
  gtk_widget_set_tooltip_text (GTK_WIDGET (self->search_button),
                               _("Find (Ctrl+F)"));
  g_signal_connect (self->search_button, "toggled",
                    G_CALLBACK (search_toggled), self);
  adw_header_bar_pack_start (header, GTK_WIDGET (self->search_button));

  /* Location field with its menu button, used as the header title */
  {
    GtkBox *path_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
    GtkMenuButton *path_menu;
    GMenu *menu;
    GMenu *section;
    GtkEventController *key_controller;

    gtk_widget_add_css_class (GTK_WIDGET (path_box), "linked");
    gtk_widget_set_hexpand (GTK_WIDGET (path_box), TRUE);

    self->location_entry = GTK_ENTRY (gtk_entry_new ());
    gtk_entry_set_placeholder_text (self->location_entry,
                                    _("Folder path inside the archive…"));
    gtk_widget_set_hexpand (GTK_WIDGET (self->location_entry), TRUE);
    g_signal_connect (self->location_entry, "activate",
                      G_CALLBACK (location_activated), self);

    key_controller = gtk_event_controller_key_new ();
    g_signal_connect (key_controller, "key-pressed",
                      G_CALLBACK (location_key_pressed), self);
    gtk_widget_add_controller (GTK_WIDGET (self->location_entry),
                               GTK_EVENT_CONTROLLER (key_controller));
    gtk_box_append (path_box, GTK_WIDGET (self->location_entry));

    path_menu = GTK_MENU_BUTTON (gtk_menu_button_new ());
    gtk_menu_button_set_icon_name (path_menu, "view-more-symbolic");
    gtk_widget_set_tooltip_text (GTK_WIDGET (path_menu),
                                 _("Folder options"));

    menu = g_menu_new ();
    section = g_menu_new ();
    g_menu_append_item (section, menu_item (_("Up one level"), "win.up"));
    g_menu_append_item (section,
                        menu_item (_("Select All"), "win.select-all"));
    g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
    g_object_unref (section);
    section = g_menu_new ();
    g_menu_append_item (section, menu_item (_("Properties"),
                                            "win.properties"));
    g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
    g_object_unref (section);
    gtk_menu_button_set_menu_model (path_menu, G_MENU_MODEL (menu));
    g_object_unref (menu);
    gtk_box_append (path_box, GTK_WIDGET (path_menu));

    adw_header_bar_set_title_widget (header, GTK_WIDGET (path_box));
  }

  self->add_button = GTK_BUTTON (icon_button ("list-add-symbolic",
                                              "win.add-files",
                                              _("Add Files…")));

  {
    GtkMenuButton *menu_button = GTK_MENU_BUTTON (gtk_menu_button_new ());

    gtk_menu_button_set_icon_name (menu_button, "open-menu-symbolic");
    gtk_menu_button_set_menu_model (menu_button,
                                    G_MENU_MODEL (build_primary_menu ()));
    gtk_widget_set_tooltip_text (GTK_WIDGET (menu_button), _("Main Menu"));
    /* pack_end works towards the centre: pack the menu first so
     * the visual order is [add] [menu] [window controls]. */
    adw_header_bar_pack_end (header, GTK_WIDGET (menu_button));
  }
  adw_header_bar_pack_end (header, GTK_WIDGET (self->add_button));

  adw_toolbar_view_add_top_bar (toolbar, GTK_WIDGET (header));

  /* Content -------------------------------------------------------- */
  root = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));

  /* Search bar */
  self->search_bar = GTK_SEARCH_BAR (gtk_search_bar_new ());
  self->search_entry = GTK_SEARCH_ENTRY (gtk_search_entry_new ());
  gtk_search_entry_set_placeholder_text (self->search_entry,
                                         _("Search files…"));
  gtk_search_bar_set_child (self->search_bar, GTK_WIDGET (self->search_entry));
  gtk_search_bar_connect_entry (self->search_bar,
                                GTK_EDITABLE (self->search_entry));
  g_signal_connect (self->search_entry, "search-changed",
                    G_CALLBACK (search_changed), self);
  g_signal_connect (self->search_entry, "stop-search",
                    G_CALLBACK (search_stop), self);
  gtk_box_append (root, GTK_WIDGET (self->search_bar));

  /* Comment section: visible only when the opened archive has one */
  self->comment_section =
    gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_start (GTK_WIDGET (self->comment_section), 12);
  gtk_widget_set_margin_end (GTK_WIDGET (self->comment_section), 12);
  gtk_widget_set_margin_top (GTK_WIDGET (self->comment_section), 12);
  gtk_box_append (GTK_BOX (self->comment_section),
                  gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
  self->comment_label = GTK_LABEL (gtk_label_new (NULL));
  gtk_widget_add_css_class (GTK_WIDGET (self->comment_label),
                            "dim-label");
  gtk_label_set_xalign (self->comment_label, 0.0);
  gtk_label_set_wrap (self->comment_label, TRUE);
  gtk_box_append (GTK_BOX (self->comment_section),
                  GTK_WIDGET (self->comment_label));
  gtk_widget_set_visible (self->comment_section, FALSE);
  gtk_box_append (root, self->comment_section);

  /* Models: store -> filter -> sort -> flatten(.., sorted) -> selection -> column view.
   * The column view owns the sorter; the sort model must use it so
   * that header clicks actually sort (see GtkColumnView docs). */
  self->custom_filter = gtk_custom_filter_new (filter_func, self, NULL);
  self->filter_model = gtk_filter_list_model_new (
                         G_LIST_MODEL (fr_archive_get_files (self->archive)),
                         GTK_FILTER (self->custom_filter));

  self->list_view = GTK_COLUMN_VIEW (gtk_column_view_new (NULL));
  self->name_column = make_column (self, _("Name"), COL_NAME,
                                   SORT_BY_NAME, 0, TRUE);
  self->size_column = make_column (self, _("Size"), COL_SIZE,
                                   SORT_BY_SIZE, 120, FALSE);
  self->type_column = make_column (self, _("Type"), COL_TYPE,
                                   SORT_BY_TYPE, 180, FALSE);
  self->modified_column = make_column (self, _("Modified"), COL_MODIFIED,
                                       SORT_BY_MODIFIED, 190, FALSE);
  gtk_column_view_append_column (self->list_view, self->name_column);
  gtk_column_view_append_column (self->list_view, self->size_column);
  gtk_column_view_append_column (self->list_view, self->type_column);
  gtk_column_view_append_column (self->list_view, self->modified_column);
  g_signal_connect (gtk_column_view_get_sorter (self->list_view), "changed",
                    G_CALLBACK (sort_column_changed), self);
  g_signal_connect (self->list_view, "activate",
                    G_CALLBACK (list_activated), self);

  self->sort_model = gtk_sort_list_model_new (
                       G_LIST_MODEL (self->filter_model),
                       g_object_ref (gtk_column_view_get_sorter (
                                       self->list_view)));

  /* ".." entry (WinRAR-style): a one-item model flattened *after*
   * the sort model, so it always stays the first row in subfolders
   * and never ends up inside the archive store itself. */
  self->parent_file = fr_archive_file_new ("..", 0, 0, 0, TRUE, FALSE,
                                           NULL, 0, NULL, NULL);
  self->parent_model = g_list_store_new (FR_TYPE_ARCHIVE_FILE);
  {
    GListStore *models = g_list_store_new (G_TYPE_OBJECT);
    g_list_store_append (models, self->parent_model);
    g_list_store_append (models, self->sort_model);
    /* NOTE: keep our own reference in the window field and do not
     * unref it here: dropping it right after wrapping into the
     * selection model finalizes the flatten model and crashes in
     * its dispose (disconnecting from the submodels). */
    self->flatten_model = gtk_flatten_list_model_new (G_LIST_MODEL (models));
    g_object_unref (models);

    self->selection = gtk_single_selection_new (
                        G_LIST_MODEL (self->flatten_model));
  }
  gtk_single_selection_set_autoselect (self->selection, FALSE);
  gtk_single_selection_set_can_unselect (self->selection, TRUE);
  gtk_column_view_set_model (self->list_view,
                             GTK_SELECTION_MODEL (self->selection));

  fr_window_sort_changed (self);

  /* Main stack */
  stack = GTK_STACK (gtk_stack_new ());
  self->main_stack = stack;
  gtk_widget_set_vexpand (GTK_WIDGET (stack), TRUE);

  /* Welcome page */
  {
    AdwStatusPage *page = ADW_STATUS_PAGE (adw_status_page_new ());
    GtkBox *child_box, *buttons;
    GtkButton *open_button, *new_button;
    GtkLabel *recent_label;

    adw_status_page_set_icon_name (page, ICON_NAME);
    adw_status_page_set_title (page, _("No Archive Opened"));
    adw_status_page_set_description (
      page, _("Open an archive or create a new one to get started"));

    child_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 24));

    buttons = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
    gtk_widget_set_halign (GTK_WIDGET (buttons), GTK_ALIGN_CENTER);

    open_button = GTK_BUTTON (gtk_button_new_with_mnemonic (_("_Open…")));
    gtk_button_set_icon_name (open_button, "document-open-symbolic");
    g_object_set (open_button, "action-name", "win.open", NULL);
    gtk_box_append (buttons, GTK_WIDGET (open_button));

    new_button = GTK_BUTTON (gtk_button_new_with_mnemonic (_("_New Archive")));
    gtk_button_set_icon_name (new_button, "document-new-symbolic");
    g_object_set (new_button, "action-name", "win.new", NULL);
    gtk_widget_add_css_class (GTK_WIDGET (new_button), "suggested-action");
    gtk_box_append (buttons, GTK_WIDGET (new_button));

    gtk_box_append (child_box, GTK_WIDGET (buttons));

    self->recent_section = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 6));
    recent_label = GTK_LABEL (gtk_label_new (_("Recent Archives")));
    gtk_widget_add_css_class (GTK_WIDGET (recent_label), "heading");
    gtk_label_set_xalign (recent_label, 0.0);
    gtk_box_append (self->recent_section, GTK_WIDGET (recent_label));

    self->recent_list = GTK_LIST_BOX (gtk_list_box_new ());
    gtk_list_box_set_selection_mode (self->recent_list, GTK_SELECTION_NONE);
    gtk_widget_add_css_class (GTK_WIDGET (self->recent_list), "boxed-list");
    g_signal_connect (self->recent_list, "row-activated",
                      G_CALLBACK (recent_row_activated), self);
    gtk_box_append (self->recent_section, GTK_WIDGET (self->recent_list));
    gtk_box_append (child_box, GTK_WIDGET (self->recent_section));

    adw_status_page_set_child (page, GTK_WIDGET (child_box));
    gtk_stack_add_named (stack, GTK_WIDGET (page), "welcome");
  }

  /* File list page */
  {
    GtkWidget *scroller = gtk_scrolled_window_new ();

    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                    GTK_POLICY_AUTOMATIC,
                                    GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller),
                                   GTK_WIDGET (self->list_view));
    gtk_stack_add_named (stack, GTK_WIDGET (scroller), "list");
  }

  /* Loading page */
  {
    GtkBox *loading_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_VERTICAL, 12));
    GtkLabel *label;

    gtk_widget_set_halign (GTK_WIDGET (loading_box), GTK_ALIGN_CENTER);
    gtk_widget_set_valign (GTK_WIDGET (loading_box), GTK_ALIGN_CENTER);

    self->loading_spinner = GTK_SPINNER (gtk_spinner_new ());
    gtk_spinner_start (self->loading_spinner);
    gtk_box_append (loading_box, GTK_WIDGET (self->loading_spinner));

    label = GTK_LABEL (gtk_label_new (_("Loading archive…")));
    gtk_widget_add_css_class (GTK_WIDGET (label), "dim-label");
    gtk_box_append (loading_box, GTK_WIDGET (label));

    gtk_stack_add_named (stack, GTK_WIDGET (loading_box), "loading");
  }

  /* Empty folder page */
  {
    AdwStatusPage *page = ADW_STATUS_PAGE (adw_status_page_new ());

    adw_status_page_set_icon_name (page, "folder-open-symbolic");
    adw_status_page_set_title (page, _("Empty Folder"));
    adw_status_page_set_description (page, _("There are no files here"));
    gtk_stack_add_named (stack, GTK_WIDGET (page), "empty");
  }

  /* Empty archive page */
  {
    AdwStatusPage *page = ADW_STATUS_PAGE (adw_status_page_new ());

    adw_status_page_set_icon_name (page, "document-save-as-symbolic");
    adw_status_page_set_title (page, _("Archive is empty"));
    gtk_stack_add_named (stack, GTK_WIDGET (page), "empty-archive");
  }

  /* No results page */
  {
    AdwStatusPage *page = ADW_STATUS_PAGE (adw_status_page_new ());
    GtkButton *clear_button;

    adw_status_page_set_icon_name (page, "system-search-symbolic");
    adw_status_page_set_title (page, _("No Results Found"));
    adw_status_page_set_description (page, _("No files match your search"));

    clear_button = GTK_BUTTON (gtk_button_new_with_label (_("Clear Search")));
    gtk_widget_set_halign (GTK_WIDGET (clear_button), GTK_ALIGN_CENTER);
    g_signal_connect (clear_button, "clicked",
                      G_CALLBACK (clear_search_clicked), self);
    adw_status_page_set_child (page, GTK_WIDGET (clear_button));

    gtk_stack_add_named (stack, GTK_WIDGET (page), "no-results");
  }

  gtk_stack_set_visible_child_name (stack, "welcome");

  /* Toast overlay wraps the stack */
  self->toast_overlay = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  adw_toast_overlay_set_child (self->toast_overlay, GTK_WIDGET (stack));
  gtk_widget_set_vexpand (GTK_WIDGET (self->toast_overlay), TRUE);
  gtk_box_append (root, GTK_WIDGET (self->toast_overlay));

  adw_toolbar_view_set_content (toolbar, GTK_WIDGET (root));

  /* Bottom bar: selection info / progress */
  bottom_bar = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  gtk_widget_add_css_class (GTK_WIDGET (bottom_bar), "selection-bar");

  self->bottom_stack = GTK_STACK (gtk_stack_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (self->bottom_stack), TRUE);

  selection_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  self->selection_label = GTK_LABEL (gtk_label_new (""));
  gtk_label_set_xalign (self->selection_label, 0.0);
  gtk_label_set_ellipsize (self->selection_label, PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (GTK_WIDGET (self->selection_label), TRUE);
  gtk_box_append (selection_box, GTK_WIDGET (self->selection_label));

  /* Quick actions next to the selection summary, so extracting and
   * deleting do not require opening a menu. Sensitivity follows the
   * win.extract / win.delete actions automatically. */
  {
    GtkButton *extract_button = GTK_BUTTON (icon_button (
      "document-save-as-symbolic", "win.extract", _("Extract…")));
    gtk_box_append (selection_box, GTK_WIDGET (extract_button));

    GtkButton *delete_button = GTK_BUTTON (icon_button (
      "edit-delete-symbolic", "win.delete", _("Delete")));
    gtk_box_append (selection_box, GTK_WIDGET (delete_button));
  }
  gtk_stack_add_named (self->bottom_stack, GTK_WIDGET (selection_box),
                       "selection");

  progress_box = GTK_BOX (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12));
  self->progress_label = GTK_LABEL (gtk_label_new (""));
  gtk_label_set_width_chars (self->progress_label, 24);
  gtk_label_set_ellipsize (self->progress_label, PANGO_ELLIPSIZE_END);
  gtk_box_append (progress_box, GTK_WIDGET (self->progress_label));

  self->progress_bar = GTK_PROGRESS_BAR (gtk_progress_bar_new ());
  gtk_widget_set_hexpand (GTK_WIDGET (self->progress_bar), TRUE);
  gtk_widget_set_valign (GTK_WIDGET (self->progress_bar), GTK_ALIGN_CENTER);
  gtk_box_append (progress_box, GTK_WIDGET (self->progress_bar));

  {
    GtkButton *stop_button = GTK_BUTTON (icon_button (
      "process-stop-symbolic", "win.stop", _("Stop Operation")));
    gtk_box_append (progress_box, GTK_WIDGET (stop_button));
  }
  gtk_stack_add_named (self->bottom_stack, GTK_WIDGET (progress_box),
                       "progress");
  gtk_stack_set_visible_child_name (self->bottom_stack, "selection");

  gtk_box_append (bottom_bar, GTK_WIDGET (self->bottom_stack));
  adw_toolbar_view_add_bottom_bar (toolbar, GTK_WIDGET (bottom_bar));

  gtk_widget_set_size_request (GTK_WIDGET (toolbar), 320, 240);

  adw_application_window_set_content (ADW_APPLICATION_WINDOW (self),
                                      GTK_WIDGET (toolbar));
}

/* ------------------------------------------------------------------ */
/* Class / instance init                                              */

static gboolean
window_close_request (GtkWindow *window, gpointer user_data)
{
  FrWindow *self = user_data;
  gint width = gtk_widget_get_width (GTK_WIDGET (window));
  gint height = gtk_widget_get_height (GTK_WIDGET (window));

  if (width > 0 && height > 0)
    {
      g_settings_set_int (self->settings, "window-width", width);
      g_settings_set_int (self->settings, "window-height", height);
    }
  g_settings_set_boolean (self->settings, "window-maximized",
                          gtk_window_is_maximized (window));
  return FALSE;
}

static void
selection_changed (GtkSelectionModel *model,
                   guint              position,
                   guint              n_items,
                   gpointer           user_data)
{
  (void) model;
  (void) position;
  (void) n_items;
  fr_window_refresh_actions (FR_WINDOW (user_data));
}

static const GActionEntry window_actions[] = {
  { "new",            fr_window_act_new },
  { "open",           fr_window_act_open },
  { "save-as",        fr_window_act_save_as },
  { "extract",        fr_window_act_extract },
  { "add-files",      fr_window_act_add_files },
  { "open-selected",  fr_window_act_open_selected },
  { "copy",           fr_window_act_copy },
  { "cut",            fr_window_act_cut },
  { "delete",         fr_window_act_delete },
  { "rename",         fr_window_act_rename },
  { "test",           fr_window_act_test },
  { "undo-delete",    fr_window_act_undo_delete },
  { "open-folder",    fr_window_act_open_folder, "s" },
  { "back",           act_back },
  { "forward",        act_forward },
  { "up",             act_up },
  { "find",           act_find },
  { "location",       act_location },
  { "select-all",     act_select_all },
  { "stop",           act_stop },
  { "close",          act_close },
  { "properties",     act_properties },
  { "preferences",    act_preferences },
  { "shortcuts",      act_shortcuts },
  { "help",           act_help },
  { "about",          act_about },
  { "benchmark",      act_benchmark },
};

static void
fr_window_dispose (GObject *object)
{
  FrWindow *self = FR_WINDOW (object);

  fr_window_clear_undo (self);
  g_mutex_lock (&self->progress_lock);
  if (self->progress_source != 0)
    {
      g_source_remove (self->progress_source);
      self->progress_source = 0;
    }
  g_mutex_unlock (&self->progress_lock);
  /* Template children go away with the widget tree; a late progress
   * source must not touch them. */
  self->progress_bar = NULL;
  self->progress_label = NULL;
  g_clear_object (&self->archive);
  g_clear_object (&self->settings);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->extract_dir);
  g_list_free_full (self->pending_drop_files, g_object_unref);
  self->pending_drop_files = NULL;
  g_free (self->current_path);
  self->current_path = NULL;
  g_free (self->search_query);
  self->search_query = NULL;
  clear_queue (&self->back_queue);
  clear_queue (&self->forward_queue);

  G_OBJECT_CLASS (fr_window_parent_class)->dispose (object);
}

static void
fr_window_finalize (GObject *object)
{
  FrWindow *self = FR_WINDOW (object);

  g_free (self->progress_file);
  g_mutex_clear (&self->progress_lock);

  G_OBJECT_CLASS (fr_window_parent_class)->finalize (object);
}

static void
fr_window_class_init (FrWindowClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->dispose = fr_window_dispose;
  object_class->finalize = fr_window_finalize;
}

static void
fr_window_init (FrWindow *self)
{
  GSimpleAction *sort_by_action, *sort_order_action;
  gchar *sort_column, *sort_order;
  GtkDropTarget *drop_target;

  g_queue_init (&self->back_queue);
  g_queue_init (&self->forward_queue);
  self->current_path = g_strdup ("");
  g_mutex_init (&self->progress_lock);

  self->settings = g_settings_new (APP_ID);
  self->archive = fr_archive_new ();

  gtk_window_set_title (GTK_WINDOW (self), _("Archimedes"));
  gtk_window_set_default_size (GTK_WINDOW (self),
                               g_settings_get_int (self->settings, "window-width"),
                               g_settings_get_int (self->settings, "window-height"));
  if (g_settings_get_boolean (self->settings, "window-maximized"))
    gtk_window_maximize (GTK_WINDOW (self));

  /* Stateful sort actions backed by GSettings */
  sort_column = g_settings_get_string (self->settings, "sort-column");
  sort_order = g_settings_get_string (self->settings, "sort-order");

  sort_by_action = g_simple_action_new_stateful (
    "sort-by", G_VARIANT_TYPE_STRING,
    g_variant_new_string (sort_column));
  g_signal_connect (sort_by_action, "change-state",
                    G_CALLBACK (sort_by_change_state), self);
  g_action_map_add_action (G_ACTION_MAP (self), G_ACTION (sort_by_action));
  g_object_unref (sort_by_action);

  sort_order_action = g_simple_action_new_stateful (
    "sort-order", G_VARIANT_TYPE_BOOLEAN,
    g_variant_new_boolean (g_strcmp0 (sort_order, "descending") == 0));
  g_signal_connect (sort_order_action, "change-state",
                    G_CALLBACK (sort_order_change_state), self);
  g_action_map_add_action (G_ACTION_MAP (self), G_ACTION (sort_order_action));
  g_object_unref (sort_order_action);

  g_free (sort_column);
  g_free (sort_order);

  g_action_map_add_action_entries (G_ACTION_MAP (self),
                                   window_actions,
                                   G_N_ELEMENTS (window_actions), self);

  g_signal_connect (self->settings, "changed::sort-column",
                    G_CALLBACK (on_settings_sort_changed), self);
  g_signal_connect (self->settings, "changed::sort-order",
                    G_CALLBACK (on_settings_sort_changed), self);
  g_signal_connect (self, "close-request",
                    G_CALLBACK (window_close_request), self);

  build_ui (self);

  fr_window_sort_changed (self);
  sync_sort_action_states (self);

  g_signal_connect (self->selection, "selection-changed",
                    G_CALLBACK (selection_changed), self);

  /* Drag & drop: files dropped on the window are added (or open a
   * new archive when none is loaded). */
  drop_target = gtk_drop_target_new (G_TYPE_FILE, GDK_ACTION_COPY);
  g_signal_connect (drop_target, "drop",
                    G_CALLBACK (drop_handler), self);
  gtk_widget_add_controller (GTK_WIDGET (self->main_stack),
                             GTK_EVENT_CONTROLLER (drop_target));

  fr_window_refresh_pathbar (self);
  fr_window_refresh_title (self);
  fr_window_refresh_recents (self);
  fr_window_refresh_actions (self);
}

GtkWidget *
fr_window_new (GtkApplication *application)
{
  return g_object_new (FR_TYPE_WINDOW,
                       "application", application,
                       NULL);
}
