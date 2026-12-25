configure_file(
  input : 'fr-config.h.in',
  output : 'fr-config.h',
  configuration : cdata,
)

math_dep = cc.find_library('m', required : false)

# archimedes-core: the non-GUI backend plus the built-in self-test and
# benchmark, shared by the app and the headless tests. No GTK.
core_sources = files(
  'fr-archive.c',
  'fr-archive-file.c',
  'fr-xz-reader.c',
  'fr-zip-edit.c',
  'fr-workload.c',
  'fr-selftest.c',
  'fr-benchmark.c',
)

core_deps = [
  glib_dep,
  gio_dep,
  gobject_dep,
  libarchive_dep,
  zlib_dep,
  lzma_dep,
  math_dep,
]

archimedes_core = static_library('archimedes-core',
  core_sources,
  include_directories : include_directories('.'),
  dependencies : core_deps,
  install : false,
)

archimedes_core_dep = declare_dependency(
  link_with : archimedes_core,
  include_directories : include_directories('.'),
  dependencies : core_deps,
)

sources = files(
  'fr-main.c',
  'fr-application.c',
  'fr-window.c',
  'fr-window-ops.c',
  'fr-dialogs.c',
  'fr-benchmark-dialog.c',
)

resources = gnome.compile_resources(
  'archimedes-resources',
  'archimedes.gresource.xml',
  c_name : 'fr',
)

archimedes_exe = executable('archimedes',
  sources,
  resources,
  include_directories : include_directories('.'),
  dependencies : [
    archimedes_core_dep,
    gtk_dep,
    adwaita_dep,
  ],
  install : true,
)
