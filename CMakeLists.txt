# Archimedes — CMake build (alternative to meson.build, which stays the
# reference for the GNOME tooling).
#
#   cmake --preset x86-64-release && cmake --build --preset x86-64-release
#   ctest --preset x86-64-release
#   cmake --install build/x86-64-release --prefix ~/.local
#
# or simply  scripts/build.sh  /  scripts/install.sh.  See README_BUILD.md.

cmake_minimum_required(VERSION 3.21)

# Keep the version in one place: meson.build is the source of truth.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/meson.build" _meson_version_line
     REGEX "^[ \t]*version[ \t]*:[ \t]*'[0-9]+\\.[0-9]+(\\.[0-9]+)?'")
string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" ARCHIMEDES_VERSION "${_meson_version_line}")
if(NOT ARCHIMEDES_VERSION)
  set(ARCHIMEDES_VERSION 1.0.0)
endif()

project(archimedes
  VERSION ${ARCHIMEDES_VERSION}
  DESCRIPTION "Archive manager of the GNOME-PLUS suite (GTK 4 / libadwaita / libarchive)"
  HOMEPAGE_URL "https://github.com/AINOnoko/GNOME-Plus-Archimedes"
  LANGUAGES C)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ---------------------------------------------------------------------------
# Project-wide settings
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)                 # gnu11, as in meson.build
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Single-config generators default to Release (Cargo's --release is the
# profile people want from an install; Debug is one preset away).
get_property(_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _is_multi_config AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type: Debug, Release, RelWithDebInfo, MinSizeRel" FORCE)
endif()
set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)

include(GNUInstallDirs)
include(CTest)                             # BUILD_TESTING (default ON)

set(APP_ID          "org.gnome.Archimedes")
set(APP_NAME        "Archimedes")
set(GETTEXT_PACKAGE "archimedes")
set(ICON_NAME       "${APP_ID}")
set(LOCALEDIR       "${CMAKE_INSTALL_FULL_LOCALEDIR}")
set(PKGDATADIR      "${CMAKE_INSTALL_FULL_DATADIR}/${PROJECT_NAME}")
set(VERSION         "${PROJECT_VERSION}")

# ---------------------------------------------------------------------------
# Architecture / optimisation profiles / GNOME helpers
# ---------------------------------------------------------------------------
include(ArchFlags)                 # project_arch_options, ARCHIMEDES_ARCH
include(CompilerOptimizations)     # project_opt_options
include(GnomeHelpers)
archimedes_find_gnome_tools()

# ---------------------------------------------------------------------------
# Dependencies (pkg-config, like meson's dependency())
# ---------------------------------------------------------------------------
find_package(PkgConfig 0.29 REQUIRED)
pkg_check_modules(GTK4      REQUIRED IMPORTED_TARGET gtk4>=4.12)
pkg_check_modules(ADWAITA   REQUIRED IMPORTED_TARGET libadwaita-1>=1.5)
pkg_check_modules(GLIB      REQUIRED IMPORTED_TARGET glib-2.0>=2.76 gio-2.0>=2.76 gobject-2.0>=2.76)
pkg_check_modules(LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive>=3.6)
find_library(M_LIBRARY m)
include(ZlibNg)                    # optional: archimedes_zlibng, USE_ZLIB_NG

# zlib is used directly by the ZIP editor (deflate, crc32). With zlib-ng
# in compat mode the same header and library serve both.
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib>=1.2.11)

# liblzma's threaded decoder (lzma_stream_decoder_mt) is used for
# .tar.xz only from 5.8.1 on: earlier versions are affected by
# CVE-2025-31115 in exactly that code path. Older or missing liblzma
# means plain single-threaded xz through libarchive — never an error.
option(ENABLE_LZMA_MT "Multi-threaded .xz decoding through liblzma >= 5.8.1 (AUTO/ON/OFF)" ON)
set(ARCHIMEDES_LZMA_MT_STATUS "disabled (ENABLE_LZMA_MT=OFF)")
set(ARCHIMEDES_LZMA_MT_ENABLED OFF)
if(ENABLE_LZMA_MT)
  pkg_check_modules(LZMA IMPORTED_TARGET liblzma)
  if(LZMA_FOUND AND LZMA_VERSION VERSION_GREATER_EQUAL 5.8.1)
    set(ARCHIMEDES_LZMA_MT_ENABLED ON)
    set(ARCHIMEDES_LZMA_MT_STATUS "liblzma ${LZMA_VERSION} (threaded .xz decoder)")
  elseif(LZMA_FOUND)
    set(ARCHIMEDES_LZMA_MT_STATUS "liblzma ${LZMA_VERSION} < 5.8.1 (CVE-2025-31115) — single-threaded xz through libarchive")
  else()
    set(ARCHIMEDES_LZMA_MT_STATUS "liblzma not found — single-threaded xz through libarchive")
  endif()
endif()
set(ARCHIMEDES_LZMA_MT_STATUS "${ARCHIMEDES_LZMA_MT_STATUS}" CACHE INTERNAL "liblzma MT decoder status")
set(ARCHIMEDES_LZMA_MT_ENABLED "${ARCHIMEDES_LZMA_MT_ENABLED}" CACHE INTERNAL "liblzma MT decoder enabled")

# ---------------------------------------------------------------------------
# Components
# ---------------------------------------------------------------------------
add_subdirectory(data)
add_subdirectory(src)
add_subdirectory(po)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

archimedes_add_post_install_hooks()
archimedes_add_uninstall_target()

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
if(_is_multi_config)
  set(_cfg "multi-config (${CMAKE_CONFIGURATION_TYPES})")
else()
  set(_cfg "${CMAKE_BUILD_TYPE}")
endif()
string(REPLACE ";" " " _arch_flags "${ARCHIMEDES_ARCH_FLAGS}")
if(NOT _arch_flags)
  set(_arch_flags "(compiler default)")
endif()
if(ENABLE_NLS)
  string(REPLACE ";" " " _langs "${ARCHIMEDES_LINGUAS}")
else()
  set(_langs "disabled")
endif()
if(CMAKE_CROSSCOMPILING)
  set(_cross "yes (sysroot: ${CMAKE_SYSROOT})")
else()
  set(_cross "no")
endif()

message(STATUS "")
message(STATUS "Archimedes ${PROJECT_VERSION}")
message(STATUS "  Profile ............ ${_cfg}")
message(STATUS "  Target arch ........ ${ARCHIMEDES_ARCH}  [${_arch_flags}]")
message(STATUS "  Compiler ........... ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} (${CMAKE_C_COMPILER})")
message(STATUS "  Cross-compiling .... ${_cross}")
message(STATUS "  LTO / IPO .......... ${ARCHIMEDES_LTO_ENABLED}")
message(STATUS "  Native tuning ...... ${ARCHIMEDES_NATIVE_ENABLED}")
message(STATUS "  Fast math .......... ${ENABLE_FAST_MATH}")
message(STATUS "  Sanitizers ......... ${ARCHIMEDES_SANITIZERS_ENABLED}")
message(STATUS "  Hardening .......... ${ENABLE_HARDENING}")
message(STATUS "  GTK ................ ${GTK4_VERSION}, libadwaita ${ADWAITA_VERSION}, GLib ${GLIB_glib-2.0_VERSION}, libarchive ${LIBARCHIVE_VERSION}")
message(STATUS "  zlib-ng ............ ${ARCHIMEDES_ZLIB_NG_STATUS}")
message(STATUS "  xz threads ......... ${ARCHIMEDES_LZMA_MT_STATUS}")
message(STATUS "  Translations ....... ${_langs}")
message(STATUS "  Tests .............. ${BUILD_TESTING}")
message(STATUS "  Install prefix ..... ${CMAKE_INSTALL_PREFIX}")
message(STATUS "")
