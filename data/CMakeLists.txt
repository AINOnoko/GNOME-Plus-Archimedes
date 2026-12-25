# Desktop integration: GSettings schema, .desktop, AppStream metainfo, icons.

archimedes_add_gsettings_schema(org.gnome.Archimedes.gschema.xml)

archimedes_add_desktop_file(
  INPUT  org.gnome.Archimedes.desktop.in
  OUTPUT org.gnome.Archimedes.desktop
  PO_DIR "${CMAKE_SOURCE_DIR}/po"
  INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/applications"
)

# Same location as meson.build (share/appdata, legacy but still scanned
# by appstream); switch to the modern share/metainfo with
# -DARCHIMEDES_METAINFO_DIR=share/metainfo. meson installs the file
# untranslated because plain gettext lacks the AppStream ITS rules; here
# msgfmt merges the translations when its gettext ships those rules
# (>= 0.19.8) and silently falls back to the same untranslated copy
# otherwise, so the result is never worse than the meson one.
set(ARCHIMEDES_METAINFO_DIR "${CMAKE_INSTALL_DATADIR}/appdata" CACHE STRING
    "Where to install the AppStream metainfo (relative to the prefix)")
archimedes_add_metainfo_file(
  INPUT  org.gnome.Archimedes.metainfo.xml.in
  OUTPUT org.gnome.Archimedes.metainfo.xml
  PO_DIR "${CMAKE_SOURCE_DIR}/po"
  INSTALL_DIR "${ARCHIMEDES_METAINFO_DIR}"
)

install(FILES icons/hicolor/scalable/apps/org.gnome.Archimedes.svg
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
install(FILES icons/hicolor/symbolic/apps/org.gnome.Archimedes-symbolic.svg
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/symbolic/apps")
