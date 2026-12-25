# GnomeHelpers.cmake — the pieces of Meson's `gnome` and `i18n` modules
# that Archimedes needs:
#
#   archimedes_find_gnome_tools()
#   archimedes_add_gresources(<target> XML <file> [C_NAME <name>] [SOURCE_DIR <dir>])
#   archimedes_add_gsettings_schema(<schema.xml>...)
#   archimedes_add_desktop_file(INPUT <in> OUTPUT <name> PO_DIR <dir> [INSTALL_DIR <dir>])
#   archimedes_add_metainfo_file(INPUT <in> OUTPUT <name> PO_DIR <dir> [INSTALL_DIR <dir>])
#   archimedes_add_translations(DOMAIN <d> PO_DIR <dir> [LINGUAS <file>] [POTFILES <file>] [XGETTEXT_ARGS ...])
#   archimedes_add_post_install_hooks()
#   archimedes_add_uninstall_target()
#
# Host tools are looked up with find_program(); the toolchain files set
# CMAKE_FIND_ROOT_PATH_MODE_PROGRAM to NEVER so cross builds still use
# the build machine's glib-compile-resources / msgfmt.

include_guard(GLOBAL)
include(GNUInstallDirs)

option(ENABLE_NLS "Build and install gettext translations" ON)
option(ARCHIMEDES_POST_INSTALL "Run glib-compile-schemas / icon cache / desktop database updates on install" ON)
option(ARCHIMEDES_VALIDATE_DESKTOP "Add a ctest that runs desktop-file-validate when available" ON)
option(ARCHIMEDES_VALIDATE_APPSTREAM "Add a ctest that runs appstreamcli validate when available" OFF)

# ---------------------------------------------------------------------------
macro(archimedes_find_gnome_tools)
  find_program(GLIB_COMPILE_RESOURCES NAMES glib-compile-resources DOC "glib-compile-resources from GLib")
  find_program(GLIB_COMPILE_SCHEMAS   NAMES glib-compile-schemas   DOC "glib-compile-schemas from GLib")
  find_program(MSGFMT_EXECUTABLE      NAMES msgfmt                 DOC "msgfmt from gettext")
  find_program(XGETTEXT_EXECUTABLE    NAMES xgettext               DOC "xgettext from gettext")
  find_program(MSGMERGE_EXECUTABLE    NAMES msgmerge               DOC "msgmerge from gettext")
  find_program(DESKTOP_FILE_VALIDATE  NAMES desktop-file-validate  DOC "desktop-file-validate from desktop-file-utils")
  find_program(APPSTREAMCLI_EXECUTABLE NAMES appstreamcli          DOC "appstreamcli from AppStream")

  if(NOT GLIB_COMPILE_RESOURCES)
    message(FATAL_ERROR "glib-compile-resources not found. Install the GLib development tools "
            "(Debian/Ubuntu: libglib2.0-dev-bin, Fedora: glib2-devel, Arch: glib2).")
  endif()
  if(NOT GLIB_COMPILE_SCHEMAS)
    message(FATAL_ERROR "glib-compile-schemas not found. Install the GLib development tools "
            "(Debian/Ubuntu: libglib2.0-bin, Fedora: glib2, Arch: glib2).")
  endif()
  if(ENABLE_NLS AND NOT MSGFMT_EXECUTABLE)
    message(FATAL_ERROR "msgfmt not found but ENABLE_NLS=ON. Install gettext "
            "(Debian/Ubuntu: gettext, Fedora: gettext, Arch: gettext) or configure with -DENABLE_NLS=OFF.")
  endif()

  # msgfmt grew --desktop/--xml in 0.19; older ones fall back to plain copies.
  set(ARCHIMEDES_MSGFMT_HAS_DESKTOP FALSE)
  set(ARCHIMEDES_MSGFMT_HAS_XML FALSE)
  if(MSGFMT_EXECUTABLE)
    execute_process(COMMAND "${MSGFMT_EXECUTABLE}" --version
                    OUTPUT_VARIABLE _msgfmt_ver OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" ARCHIMEDES_MSGFMT_VERSION "${_msgfmt_ver}")
    if(ARCHIMEDES_MSGFMT_VERSION AND NOT ARCHIMEDES_MSGFMT_VERSION VERSION_LESS "0.19")
      set(ARCHIMEDES_MSGFMT_HAS_DESKTOP TRUE)
    endif()
    # ITS rules for AppStream metainfo ship with gettext >= 0.19.8.
    if(ARCHIMEDES_MSGFMT_VERSION AND NOT ARCHIMEDES_MSGFMT_VERSION VERSION_LESS "0.19.8")
      set(ARCHIMEDES_MSGFMT_HAS_XML TRUE)
    endif()
  endif()
endmacro()

# ---------------------------------------------------------------------------
# GResources → OBJECT library
# ---------------------------------------------------------------------------
function(archimedes_add_gresources target)
  cmake_parse_arguments(ARG "" "XML;C_NAME;SOURCE_DIR" "" ${ARGN})
  if(NOT ARG_XML)
    message(FATAL_ERROR "archimedes_add_gresources: XML <file> is required")
  endif()
  if(NOT ARG_SOURCE_DIR)
    set(ARG_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  get_filename_component(xml_abs "${ARG_XML}" ABSOLUTE)
  set(out_c "${CMAKE_CURRENT_BINARY_DIR}/${target}.c")
  set(out_h "${CMAKE_CURRENT_BINARY_DIR}/${target}.h")
  set(c_name_args "")
  if(ARG_C_NAME)
    set(c_name_args --c-name "${ARG_C_NAME}")
  endif()

  # Files referenced from the XML, so editing style.css triggers a rebuild
  # even with generators that ignore DEPFILE.
  execute_process(
    COMMAND "${GLIB_COMPILE_RESOURCES}" --sourcedir "${ARG_SOURCE_DIR}" --generate-dependencies "${xml_abs}"
    OUTPUT_VARIABLE deps OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "glib-compile-resources could not read ${xml_abs}")
  endif()
  string(REPLACE "\n" ";" deps "${deps}")
  set(dep_paths "")
  foreach(d IN LISTS deps)
    if(IS_ABSOLUTE "${d}")
      list(APPEND dep_paths "${d}")
    else()
      list(APPEND dep_paths "${ARG_SOURCE_DIR}/${d}")
    endif()
  endforeach()

  add_custom_command(
    OUTPUT "${out_c}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --sourcedir "${ARG_SOURCE_DIR}" --generate-source
            ${c_name_args} --target "${out_c}" --dependency-file "${out_c}.d" "${xml_abs}"
    DEPFILE "${out_c}.d"
    DEPENDS "${xml_abs}" ${dep_paths}
    COMMENT "Compiling GResources ${ARG_XML}"
    VERBATIM)
  add_custom_command(
    OUTPUT "${out_h}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --sourcedir "${ARG_SOURCE_DIR}" --generate-header
            ${c_name_args} --target "${out_h}" "${xml_abs}"
    DEPENDS "${xml_abs}"
    COMMENT "Generating GResources header ${target}.h"
    VERBATIM)

  add_library(${target} OBJECT "${out_c}" "${out_h}")
  target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
  # The generated table is plain data; keep warnings quiet for it.
  set_source_files_properties("${out_c}" PROPERTIES COMPILE_OPTIONS "-w")
endfunction()

# ---------------------------------------------------------------------------
# GSettings schemas: installed as XML (compiled by the post-install hook),
# compiled into the build tree for running uninstalled, validated by ctest.
# ---------------------------------------------------------------------------
function(archimedes_add_gsettings_schema)
  set(schemas "")
  foreach(s IN LISTS ARGN)
    get_filename_component(s_abs "${s}" ABSOLUTE)
    list(APPEND schemas "${s_abs}")
  endforeach()
  install(FILES ${schemas} DESTINATION "${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas")

  set(compiled "${CMAKE_CURRENT_BINARY_DIR}/gschemas.compiled")
  add_custom_command(
    OUTPUT "${compiled}"
    COMMAND "${GLIB_COMPILE_SCHEMAS}" --strict --targetdir "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS ${schemas}
    COMMENT "Compiling GSettings schemas (for running from the build tree: GSETTINGS_SCHEMA_DIR=${CMAKE_CURRENT_BINARY_DIR})"
    VERBATIM)
  add_custom_target(archimedes-gschemas ALL DEPENDS "${compiled}")

  if(BUILD_TESTING)
    add_test(NAME gsettings-schema-valid
             COMMAND "${GLIB_COMPILE_SCHEMAS}" --strict --dry-run "${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
endfunction()

# ---------------------------------------------------------------------------
# .desktop with merged translations (msgfmt --desktop)
# ---------------------------------------------------------------------------
function(archimedes_add_desktop_file)
  cmake_parse_arguments(ARG "" "INPUT;OUTPUT;PO_DIR;INSTALL_DIR" "" ${ARGN})
  get_filename_component(in_abs "${ARG_INPUT}" ABSOLUTE)
  get_filename_component(po_abs "${ARG_PO_DIR}" ABSOLUTE)
  set(out "${CMAKE_CURRENT_BINARY_DIR}/${ARG_OUTPUT}")
  if(NOT ARG_INSTALL_DIR)
    set(ARG_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/applications")
  endif()
  file(GLOB po_files "${po_abs}/*.po")

  if(ENABLE_NLS AND ARCHIMEDES_MSGFMT_HAS_DESKTOP)
    add_custom_command(
      OUTPUT "${out}"
      COMMAND "${MSGFMT_EXECUTABLE}" --desktop --template "${in_abs}" -d "${po_abs}" -o "${out}"
      DEPENDS "${in_abs}" ${po_files} "${po_abs}/LINGUAS"
      COMMENT "Merging translations into ${ARG_OUTPUT}"
      VERBATIM)
  else()
    add_custom_command(
      OUTPUT "${out}"
      COMMAND "${CMAKE_COMMAND}" -E copy "${in_abs}" "${out}"
      DEPENDS "${in_abs}"
      COMMENT "Copying ${ARG_OUTPUT} (translations not merged)"
      VERBATIM)
  endif()
  string(MAKE_C_IDENTIFIER "${ARG_OUTPUT}" tgt)
  add_custom_target(archimedes-desktop-${tgt} ALL DEPENDS "${out}")
  install(FILES "${out}" DESTINATION "${ARG_INSTALL_DIR}")

  if(BUILD_TESTING AND ARCHIMEDES_VALIDATE_DESKTOP AND DESKTOP_FILE_VALIDATE)
    add_test(NAME desktop-file-valid COMMAND "${DESKTOP_FILE_VALIDATE}" "${out}")
  endif()
endfunction()

# ---------------------------------------------------------------------------
# AppStream metainfo with merged translations (msgfmt --xml, ITS rules
# for metainfo ship with gettext >= 0.19.8)
# ---------------------------------------------------------------------------
function(archimedes_add_metainfo_file)
  cmake_parse_arguments(ARG "" "INPUT;OUTPUT;PO_DIR;INSTALL_DIR" "" ${ARGN})
  get_filename_component(in_abs "${ARG_INPUT}" ABSOLUTE)
  get_filename_component(po_abs "${ARG_PO_DIR}" ABSOLUTE)
  set(out "${CMAKE_CURRENT_BINARY_DIR}/${ARG_OUTPUT}")
  if(NOT ARG_INSTALL_DIR)
    set(ARG_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/metainfo")
  endif()
  file(GLOB po_files "${po_abs}/*.po")

  # Probe once at configure time: msgfmt must find ITS rules matching
  # the file name (*.metainfo.xml); without them it fails at build time.
  set(_can_merge FALSE)
  if(ENABLE_NLS AND ARCHIMEDES_MSGFMT_HAS_XML)
    set(_probe_dir "${CMAKE_CURRENT_BINARY_DIR}/metainfo-its-probe")
    file(MAKE_DIRECTORY "${_probe_dir}/po")
    execute_process(
      COMMAND "${MSGFMT_EXECUTABLE}" --xml --template "${in_abs}" -d "${_probe_dir}/po" -o "${_probe_dir}/${ARG_OUTPUT}"
      RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_VARIABLE _err)
    if(_rc EQUAL 0)
      set(_can_merge TRUE)
    else()
      message(STATUS "msgfmt cannot merge translations into ${ARG_OUTPUT} (${_err}); installing it untranslated")
    endif()
    file(REMOVE_RECURSE "${_probe_dir}")
  endif()

  if(_can_merge)
    add_custom_command(
      OUTPUT "${out}"
      COMMAND "${MSGFMT_EXECUTABLE}" --xml --template "${in_abs}" -d "${po_abs}" -o "${out}"
      DEPENDS "${in_abs}" ${po_files} "${po_abs}/LINGUAS"
      COMMENT "Merging translations into ${ARG_OUTPUT}"
      VERBATIM)
  else()
    add_custom_command(
      OUTPUT "${out}"
      COMMAND "${CMAKE_COMMAND}" -E copy "${in_abs}" "${out}"
      DEPENDS "${in_abs}"
      COMMENT "Copying ${ARG_OUTPUT} (translations not merged)"
      VERBATIM)
  endif()
  string(MAKE_C_IDENTIFIER "${ARG_OUTPUT}" tgt)
  add_custom_target(archimedes-metainfo-${tgt} ALL DEPENDS "${out}")
  install(FILES "${out}" DESTINATION "${ARG_INSTALL_DIR}")

  if(BUILD_TESTING AND ARCHIMEDES_VALIDATE_APPSTREAM AND APPSTREAMCLI_EXECUTABLE)
    add_test(NAME metainfo-valid COMMAND "${APPSTREAMCLI_EXECUTABLE}" validate --no-net "${out}")
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Translations: po/*.po → .mo, installed under share/locale; plus the
# maintainer targets `pot` (regenerate the template) and `update-po`.
# ---------------------------------------------------------------------------
function(archimedes_add_translations)
  cmake_parse_arguments(ARG "" "DOMAIN;PO_DIR;LINGUAS;POTFILES" "XGETTEXT_ARGS" ${ARGN})
  if(NOT ARG_DOMAIN OR NOT ARG_PO_DIR)
    message(FATAL_ERROR "archimedes_add_translations: DOMAIN and PO_DIR are required")
  endif()
  get_filename_component(po_abs "${ARG_PO_DIR}" ABSOLUTE)
  if(NOT ARG_LINGUAS)
    set(ARG_LINGUAS "${po_abs}/LINGUAS")
  endif()
  if(NOT ARG_POTFILES)
    set(ARG_POTFILES "${po_abs}/POTFILES.in")
  endif()

  # LINGUAS: one language per line, '#' comments, blank lines allowed.
  file(STRINGS "${ARG_LINGUAS}" linguas_raw)
  set(linguas "")
  foreach(line IN LISTS linguas_raw)
    string(REGEX REPLACE "#.*" "" line "${line}")
    string(STRIP "${line}" line)
    if(line)
      string(REPLACE " " ";" line "${line}")
      list(APPEND linguas ${line})
    endif()
  endforeach()
  set(ARCHIMEDES_LINGUAS "${linguas}" PARENT_SCOPE)

  if(NOT ENABLE_NLS)
    message(STATUS "Translations disabled (ENABLE_NLS=OFF): ${linguas}")
    return()
  endif()

  set(mo_files "")
  foreach(lang IN LISTS linguas)
    set(po "${po_abs}/${lang}.po")
    if(NOT EXISTS "${po}")
      message(WARNING "LINGUAS lists '${lang}' but ${po} does not exist; skipped")
      continue()
    endif()
    set(mo "${CMAKE_CURRENT_BINARY_DIR}/${lang}/LC_MESSAGES/${ARG_DOMAIN}.mo")
    add_custom_command(
      OUTPUT "${mo}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/${lang}/LC_MESSAGES"
      COMMAND "${MSGFMT_EXECUTABLE}" -o "${mo}" "${po}"
      DEPENDS "${po}"
      COMMENT "Compiling translation ${lang}"
      VERBATIM)
    list(APPEND mo_files "${mo}")
    install(FILES "${mo}"
            DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${lang}/LC_MESSAGES"
            RENAME "${ARG_DOMAIN}.mo")
  endforeach()
  add_custom_target(archimedes-pofiles ALL DEPENDS ${mo_files})

  # Maintainer helpers; silently absent when xgettext/msgmerge are missing.
  if(XGETTEXT_EXECUTABLE)
    add_custom_target(pot
      COMMAND "${XGETTEXT_EXECUTABLE}"
              --default-domain=${ARG_DOMAIN} --package-name=${ARG_DOMAIN}
              --files-from="${ARG_POTFILES}" --directory="${CMAKE_SOURCE_DIR}"
              --from-code=UTF-8 --add-comments --keyword=_ --keyword=N_ --keyword=C_:1c,2 --keyword=NC_:1c,2
              --output="${po_abs}/${ARG_DOMAIN}.pot" ${ARG_XGETTEXT_ARGS}
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
      COMMENT "Regenerating ${ARG_DOMAIN}.pot"
      VERBATIM)
    if(MSGMERGE_EXECUTABLE)
      set(merge_cmds "")
      foreach(lang IN LISTS linguas)
        list(APPEND merge_cmds
             COMMAND "${MSGMERGE_EXECUTABLE}" --quiet --update --backup=none
                     "${po_abs}/${lang}.po" "${po_abs}/${ARG_DOMAIN}.pot")
      endforeach()
      add_custom_target(update-po ${merge_cmds}
        DEPENDS pot
        COMMENT "Merging ${ARG_DOMAIN}.pot into po/*.po"
        VERBATIM)
    endif()
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Post-install: the equivalent of meson's gnome.post_install(). Skipped
# when packaging (DESTDIR set) or when the tools are not installed.
# ---------------------------------------------------------------------------
function(archimedes_add_post_install_hooks)
  if(NOT ARCHIMEDES_POST_INSTALL)
    return()
  endif()
  # install(CODE) does no @VAR@ substitution: pass the relative datadir
  # through a variable set in the install script itself.
  install(CODE "set(ARCHIMEDES_DATADIR_REL \"${CMAKE_INSTALL_DATADIR}\")")
  install(CODE [[
    if(DEFINED ENV{DESTDIR} AND NOT "$ENV{DESTDIR}" STREQUAL "")
      message(STATUS "DESTDIR set: skipping GNOME cache updates (the package's post-install step should run them)")
      return()
    endif()
    set(_datadir "${CMAKE_INSTALL_PREFIX}/${ARCHIMEDES_DATADIR_REL}")
    find_program(_gcs NAMES glib-compile-schemas)
    if(_gcs)
      message(STATUS "Compiling GSettings schemas in ${_datadir}/glib-2.0/schemas")
      execute_process(COMMAND "${_gcs}" "${_datadir}/glib-2.0/schemas" RESULT_VARIABLE _rc)
      if(NOT _rc EQUAL 0)
        message(WARNING "glib-compile-schemas failed (${_rc})")
      endif()
    endif()
    find_program(_guic NAMES gtk4-update-icon-cache gtk-update-icon-cache)
    if(_guic)
      message(STATUS "Updating icon cache in ${_datadir}/icons/hicolor")
      execute_process(COMMAND "${_guic}" -q -t -f "${_datadir}/icons/hicolor" RESULT_VARIABLE _rc)
      if(NOT _rc EQUAL 0)
        message(WARNING "icon cache update failed (${_rc})")
      endif()
    endif()
    find_program(_udd NAMES update-desktop-database)
    if(_udd)
      message(STATUS "Updating desktop database in ${_datadir}/applications")
      execute_process(COMMAND "${_udd}" -q "${_datadir}/applications" RESULT_VARIABLE _rc)
      if(NOT _rc EQUAL 0)
        message(WARNING "update-desktop-database failed (${_rc})")
      endif()
    endif()
  ]])
endfunction()

# ---------------------------------------------------------------------------
# `cmake --build . --target uninstall` based on install_manifest.txt
# ---------------------------------------------------------------------------
function(archimedes_add_uninstall_target)
  if(TARGET uninstall)
    return()
  endif()
  configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/cmake_uninstall.cmake.in"
                 "${CMAKE_BINARY_DIR}/cmake_uninstall.cmake" @ONLY)
  add_custom_target(uninstall
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_BINARY_DIR}/cmake_uninstall.cmake"
    COMMENT "Removing files listed in install_manifest.txt")
endfunction()
