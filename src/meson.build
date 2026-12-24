configure_file(
  input : 'fr-config.h.in',
  output : 'fr-config.h',
  configuration : cdata,
)

sources = files(
  'fr-main.c',
  'fr-application.c',
  'fr-window.c',
  'fr-window-ops.c',
  'fr-archive.c',
  'fr-archive-file.c',
  'fr-dialogs.c',
)

resources = gnome.compile_resources(
  'file-roller-gtk4-resources',
  'file-roller-gtk4.gresource.xml',
  c_name : 'fr',
)

math_dep = cc.find_library('m', required : false)

executable('file-roller-gtk4',
  sources,
  resources,
  include_directories : include_directories('.'),
  dependencies : [
    gtk_dep,
    adwaita_dep,
    glib_dep,
    gio_dep,
    gobject_dep,
    libarchive_dep,
    math_dep,
  ],
  install : true,
)
