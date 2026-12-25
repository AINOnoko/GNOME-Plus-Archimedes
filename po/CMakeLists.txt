# gettext catalogues: ar es fr ru zh_CN (see LINGUAS).
#   cmake --build build/<preset> --target pot        # refresh archimedes.pot
#   cmake --build build/<preset> --target update-po  # merge into *.po

archimedes_add_translations(
  DOMAIN   "${GETTEXT_PACKAGE}"
  PO_DIR   "${CMAKE_CURRENT_SOURCE_DIR}"
  LINGUAS  "${CMAKE_CURRENT_SOURCE_DIR}/LINGUAS"
  POTFILES "${CMAKE_CURRENT_SOURCE_DIR}/POTFILES.in"
  XGETTEXT_ARGS --copyright-holder=GNOME-PLUS --msgid-bugs-address=https://github.com/AINOnoko/GNOME-Plus-Archimedes/issues
)
set(ARCHIMEDES_LINGUAS "${ARCHIMEDES_LINGUAS}" PARENT_SCOPE)
