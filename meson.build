project('archimedes', 'c',
  version : '1.0.0',
  license : 'GPL-2.0-or-later',
  meson_version : '>= 1.0',
  default_options : [
    'c_std=gnu11',
    'warning_level=2',
    'buildtype=plain',
  ],
)

gnome = import('gnome')
i18n = import('i18n')
pkg = import('pkgconfig')

app_id = 'org.gnome.Archimedes'
gettext_package = 'archimedes'
icon_name = app_id

prefix = get_option('prefix')
datadir = join_paths(prefix, get_option('datadir'))
localedir = join_paths(prefix, get_option('localedir'))
pkgdatadir = join_paths(datadir, meson.project_name())

cc = meson.get_compiler('c')

# Runtime / build dependencies.
# GTK 4.12+ gives us GtkFileDialog, GtkAlertDialog-era APIs and
# GtkListView; libadwaita 1.5+ gives AdwDialog, AdwToolbarView,
# AdwAlertDialog and AdwPreferencesDialog. All of the GTK 3 widgets
# used by the original File Roller (GtkTreeView, GtkFileChooserDialog,
# GtkMessageDialog, GtkDialog, GtkHeaderBar-in-GtkWidget-hierarchy…)
# were removed in GTK 4 and have been replaced, see MIGRATION.md.
gtk_dep = dependency('gtk4', version : '>= 4.12')
adwaita_dep = dependency('libadwaita-1', version : '>= 1.5')
glib_dep = dependency('glib-2.0', version : '>= 2.76')
gio_dep = dependency('gio-2.0', version : '>= 2.76')
gobject_dep = dependency('gobject-2.0', version : '>= 2.76')
libarchive_dep = dependency('libarchive', version : '>= 3.6')
zlib_dep = dependency('zlib', version : '>= 1.2.11')

# liblzma's threaded .xz decoder is only used from 5.8.1 on
# (CVE-2025-31115 in earlier versions); otherwise xz stays
# single-threaded through libarchive. Same rule as CMakeLists.txt.
lzma_dep = dependency('liblzma', version : '>= 5.8.1', required : false)
if lzma_dep.found()
  add_project_arguments('-DHAVE_LZMA_MT=1', language : 'c')
endif

cdata = configuration_data()
cdata.set('APP_ID', app_id)
cdata.set('APP_NAME', 'Archimedes')
cdata.set('VERSION', meson.project_version())
cdata.set('GETTEXT_PACKAGE', gettext_package)
cdata.set('LOCALEDIR', localedir)
cdata.set('PKGDATADIR', pkgdatadir)
cdata.set('ICON_NAME', icon_name)

subdir('data')
subdir('src')
subdir('po')
subdir('tests')

gnome.post_install(
  glib_compile_schemas : true,
  gtk_update_icon_cache : true,
  update_desktop_database : true,
)
