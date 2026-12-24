# GSettings schema — compiled at install time (gnome.post_install)
# and on demand with `glib-compile-schemas data/` during development.
install_data('org.gnome.Archimedes.gschema.xml',
  install_dir : join_paths(get_option('datadir'), 'glib-2.0/schemas'),
)

desktop_file = i18n.merge_file(
  input : 'org.gnome.Archimedes.desktop.in',
  output : 'org.gnome.Archimedes.desktop',
  type : 'desktop',
  po_dir : '../po',
  install : true,
  install_dir : join_paths(get_option('datadir'), 'applications'),
)

# The metainfo is installed untranslated on purpose: translating
# AppStream XML with msgfmt needs ITS rules for the appdata format,
# which are not part of a plain gettext installation. The strings
# stay in English in the metainfo; the UI itself is fully translated.
install_data('org.gnome.Archimedes.metainfo.xml.in',
  install_dir : join_paths(get_option('datadir'), 'appdata'),
  rename : 'org.gnome.Archimedes.metainfo.xml',
)

install_data('icons/hicolor/scalable/apps/org.gnome.Archimedes.svg',
  install_dir : join_paths(get_option('datadir'), 'icons/hicolor/scalable/apps'),
)
install_data('icons/hicolor/symbolic/apps/org.gnome.Archimedes-symbolic.svg',
  install_dir : join_paths(get_option('datadir'), 'icons/hicolor/symbolic/apps'),
)
