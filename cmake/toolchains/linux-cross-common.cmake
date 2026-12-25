# linux-cross-common.cmake — shared logic for the cross toolchain files.
#
# Usage from <arch>-linux.cmake:
#
#   include("${CMAKE_CURRENT_LIST_DIR}/linux-cross-common.cmake")
#   archimedes_cross_setup(
#     ARCH       arm64                 # value for ARCHIMEDES_TARGET_ARCH
#     PROCESSOR  aarch64               # CMAKE_SYSTEM_PROCESSOR
#     TRIPLE     aarch64-linux-gnu     # default GNU triple
#     COMPILERS  aarch64-linux-gnu-gcc clang   # tried in order
#     LIBDIRS    lib/aarch64-linux-gnu lib64 lib   # under ${SYSROOT}/usr
#   )
#
# Inputs (environment or -D on the command line, in this priority):
#
#   SYSROOT / CMAKE_SYSROOT   Root file system of the target that contains
#                             the GTK4 / libadwaita / libarchive development
#                             files. "/" (or empty) means a Debian-style
#                             multiarch host where libgtk-4-dev:<arch> is
#                             installed next to the native packages — no
#                             sysroot prefixing is done, only the pkg-config
#                             search path is switched.
#   CROSS_TRIPLE              Override the GNU triple (e.g. aarch64-linux-musl).
#   CC                        Override the compiler.
#   PKG_CONFIG                Override the pkg-config executable.
#
# Toolchain files are evaluated several times (once per try_compile), so
# everything here is idempotent.

include_guard(GLOBAL)

macro(archimedes_cross_setup)
  cmake_parse_arguments(XC "" "ARCH;PROCESSOR;TRIPLE" "COMPILERS;LIBDIRS" ${ARGN})

  # Only declare a cross build when the build machine is a different
  # architecture; on the target itself (e.g. lcc on an Elbrus
  # workstation) the file just selects compiler and pkg-config paths and
  # ctest keeps running the test binaries.
  string(TOLOWER "${CMAKE_HOST_SYSTEM_PROCESSOR}" _host_proc)
  set(_native FALSE)
  if(_host_proc STREQUAL "${XC_PROCESSOR}")
    set(_native TRUE)
  elseif(XC_PROCESSOR STREQUAL "aarch64" AND _host_proc STREQUAL "arm64")
    set(_native TRUE)
  elseif(XC_PROCESSOR STREQUAL "armv7l" AND _host_proc MATCHES "^armv[78]")
    set(_native TRUE)
  endif()
  if(NOT _native)
    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SYSTEM_PROCESSOR "${XC_PROCESSOR}")
  endif()

  # --- triple ---------------------------------------------------------
  if(DEFINED ENV{CROSS_TRIPLE} AND NOT "$ENV{CROSS_TRIPLE}" STREQUAL "")
    set(ARCHIMEDES_CROSS_TRIPLE "$ENV{CROSS_TRIPLE}")
  elseif(NOT ARCHIMEDES_CROSS_TRIPLE)
    set(ARCHIMEDES_CROSS_TRIPLE "${XC_TRIPLE}")
  endif()
  set(ARCHIMEDES_CROSS_TRIPLE "${ARCHIMEDES_CROSS_TRIPLE}" CACHE STRING "GNU triple of the target")

  # --- compiler -------------------------------------------------------
  if(NOT CMAKE_C_COMPILER)
    if(DEFINED ENV{CC} AND NOT "$ENV{CC}" STREQUAL "")
      set(CMAKE_C_COMPILER "$ENV{CC}")
    else()
      foreach(cand IN ITEMS ${XC_COMPILERS})
        string(REPLACE "@TRIPLE@" "${ARCHIMEDES_CROSS_TRIPLE}" cand "${cand}")
        find_program(_archimedes_cc_${XC_ARCH} NAMES "${cand}")
        if(_archimedes_cc_${XC_ARCH})
          set(CMAKE_C_COMPILER "${_archimedes_cc_${XC_ARCH}}")
          break()
        endif()
      endforeach()
    endif()
    if(NOT CMAKE_C_COMPILER)
      string(REPLACE "@TRIPLE@" "${ARCHIMEDES_CROSS_TRIPLE}" _tried "${XC_COMPILERS}")
      list(REMOVE_DUPLICATES _tried)
      string(REPLACE ";" ", " _tried "${_tried}")
      if(XC_ARCH STREQUAL "e2k")
        set(_hint "lcc comes with the MCST toolchain (native on Elbrus OS / Alt Linux e2k, or a cross kit under /opt/mcst)")
      else()
        set(_hint "Debian/Ubuntu: apt install gcc-${ARCHIMEDES_CROSS_TRIPLE}; Fedora: dnf install gcc-${XC_PROCESSOR}-linux-gnu; or any clang with the target installed")
      endif()
      message(FATAL_ERROR
        "No cross compiler for ${XC_ARCH} found in PATH (tried: ${_tried}).\n"
        "${_hint}.\n"
        "Alternatively point CC at the compiler: CC=/path/to/compiler cmake --preset ${XC_ARCH}-release")
    endif()
  endif()
  # clang needs to be told the target explicitly.
  if(CMAKE_C_COMPILER MATCHES "clang")
    set(CMAKE_C_COMPILER_TARGET "${ARCHIMEDES_CROSS_TRIPLE}")
  endif()

  # --- sysroot --------------------------------------------------------
  if(DEFINED ENV{SYSROOT} AND NOT "$ENV{SYSROOT}" STREQUAL "")
    set(_sysroot "$ENV{SYSROOT}")
  elseif(CMAKE_SYSROOT)
    set(_sysroot "${CMAKE_SYSROOT}")
  elseif(ARCHIMEDES_SYSROOT)
    set(_sysroot "${ARCHIMEDES_SYSROOT}")
  else()
    set(_sysroot "")
  endif()
  if(_sysroot STREQUAL "/")
    set(_sysroot "")
  endif()
  set(ARCHIMEDES_SYSROOT "${_sysroot}" CACHE PATH "Target root file system (empty = multiarch host)")

  if(_sysroot)
    get_filename_component(_sysroot "${_sysroot}" ABSOLUTE)
    if(NOT IS_DIRECTORY "${_sysroot}")
      message(FATAL_ERROR "SYSROOT=${_sysroot} is not a directory")
    endif()
    set(CMAKE_SYSROOT "${_sysroot}")
    set(CMAKE_FIND_ROOT_PATH "${_sysroot}")
    set(_pc_prefix "${_sysroot}")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${_sysroot}")
  else()
    set(_pc_prefix "")
    unset(ENV{PKG_CONFIG_SYSROOT_DIR})
  endif()

  # Programs (glib-compile-resources, msgfmt, ...) always from the host;
  # headers, libraries and CMake packages only from the sysroot.
  set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
  if(_sysroot)
    set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
    set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
  endif()

  # --- pkg-config -----------------------------------------------------
  # This is the part that decides whether GTK4/libadwaita/libarchive are
  # found: PKG_CONFIG_LIBDIR replaces (not extends) the default search
  # path so host .pc files can never leak in.
  set(_pc_dirs "")
  foreach(d IN ITEMS ${XC_LIBDIRS})
    list(APPEND _pc_dirs "${_pc_prefix}/usr/${d}/pkgconfig")
  endforeach()
  list(APPEND _pc_dirs "${_pc_prefix}/usr/share/pkgconfig")
  string(REPLACE ";" ":" _pc_libdir "${_pc_dirs}")
  set(ENV{PKG_CONFIG_LIBDIR} "${_pc_libdir}")
  unset(ENV{PKG_CONFIG_PATH})
  # Prefer a triple-prefixed pkg-config wrapper when the distro ships one.
  if(NOT PKG_CONFIG_EXECUTABLE)
    if(DEFINED ENV{PKG_CONFIG} AND NOT "$ENV{PKG_CONFIG}" STREQUAL "")
      set(PKG_CONFIG_EXECUTABLE "$ENV{PKG_CONFIG}" CACHE FILEPATH "pkg-config")
    else()
      find_program(_archimedes_pc_${XC_ARCH} NAMES "${ARCHIMEDES_CROSS_TRIPLE}-pkg-config" pkgconf pkg-config)
      if(_archimedes_pc_${XC_ARCH})
        set(PKG_CONFIG_EXECUTABLE "${_archimedes_pc_${XC_ARCH}}" CACHE FILEPATH "pkg-config")
      endif()
    endif()
  endif()

  set(ARCHIMEDES_TARGET_ARCH "${XC_ARCH}" CACHE STRING "Target architecture" FORCE)
endmacro()
