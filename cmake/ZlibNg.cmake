# ZlibNg.cmake — optional zlib-ng (compat ABI) for faster inflate.
#
# Archimedes never calls zlib itself: libarchive does, through the
# classic zlib ABI (inflate(), inflateInit2_(), ...). zlib-ng built in
# *compat* mode exports exactly that ABI with SIMD-accelerated
# implementations (SSE4.2/AVX2/AVX-512 on x86, NEON on ARM, RVV on
# RISC-V), so linking it *before* libarchive is enough: the dynamic
# linker binds libarchive's inflate() to the first DSO that defines it,
# which is zlib-ng. No C changes, +40-60 % on DEFLATE-heavy archives
# (ZIP, tar.gz, 7z with deflate).
#
#   USE_ZLIB_NG   AUTO (default) — use it when found, silently fall back
#                 ON            — required, FATAL_ERROR when missing
#                 OFF           — never
#
# What counts as "found":
#   1. a pkg-config module named zlib-ng-compat (some distros / manual
#      installs with -DZLIB_COMPAT=ON -DZLIB_ENABLE_TESTS=OFF);
#   2. a pkg-config module `zlib` whose zlib.h defines ZLIBNG_VERSION,
#      i.e. the system zlib *is* zlib-ng in compat mode (Fedora >= 40,
#      Arch "zlib-ng-compat", openSUSE). Linking it explicitly is then
#      redundant but harmless; the status line tells the user.
# A plain zlib-ng (zlib-ng.pc, zng_* symbols) cannot be interposed and
# is deliberately not used.
#
# Result: INTERFACE target `archimedes_zlibng` (empty when unused) and
# cache entries ARCHIMEDES_ZLIB_NG_ENABLED / ARCHIMEDES_ZLIB_NG_STATUS
# for the configure summaries.

include_guard(GLOBAL)
include(CheckCSourceCompiles)
include(CMakePushCheckState)

set(USE_ZLIB_NG "AUTO" CACHE STRING
    "Link zlib-ng (compat ABI) ahead of libarchive for SIMD inflate: AUTO, ON or OFF")
set_property(CACHE USE_ZLIB_NG PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${USE_ZLIB_NG}" _zng_mode)
if(NOT _zng_mode MATCHES "^(AUTO|ON|OFF|TRUE|FALSE|YES|NO|1|0)$")
  message(FATAL_ERROR "USE_ZLIB_NG must be AUTO, ON or OFF (got '${USE_ZLIB_NG}')")
endif()
if(_zng_mode MATCHES "^(TRUE|YES|1)$")
  set(_zng_mode ON)
elseif(_zng_mode MATCHES "^(FALSE|NO|0)$")
  set(_zng_mode OFF)
endif()

add_library(archimedes_zlibng INTERFACE)
add_library(archimedes::zlibng ALIAS archimedes_zlibng)

set(_zng_enabled FALSE)
set(_zng_status "disabled (USE_ZLIB_NG=OFF)")
set(_zng_pc "")

function(_archimedes_zlibng_is_ng prefix out_var)
  # Does <zlib.h> from this module come from zlib-ng in compat mode?
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_INCLUDES "${${prefix}_INCLUDE_DIRS}")
  set(CMAKE_REQUIRED_FLAGS "${${prefix}_CFLAGS_OTHER}")
  check_c_source_compiles("
#include <zlib.h>
#ifndef ZLIBNG_VERSION
#error not zlib-ng
#endif
int main(void) { return 0; }
" ${out_var})
  cmake_pop_check_state()
  set(${out_var} "${${out_var}}" PARENT_SCOPE)
endfunction()

if(NOT _zng_mode STREQUAL "OFF")
  find_package(PkgConfig QUIET REQUIRED)

  # 1. dedicated compat module
  pkg_check_modules(ZLIBNG_COMPAT QUIET IMPORTED_TARGET zlib-ng-compat)
  if(ZLIBNG_COMPAT_FOUND)
    set(_zng_pc "zlib-ng-compat")
    set(_zng_prefix ZLIBNG_COMPAT)
    set(_zng_status "zlib-ng ${ZLIBNG_COMPAT_VERSION} (zlib-ng-compat.pc)")
  else()
    # 2. the system zlib is zlib-ng in disguise
    pkg_check_modules(ZLIB_SYS QUIET IMPORTED_TARGET zlib)
    if(ZLIB_SYS_FOUND)
      _archimedes_zlibng_is_ng(ZLIB_SYS ARCHIMEDES_ZLIB_IS_ZLIB_NG)
      if(ARCHIMEDES_ZLIB_IS_ZLIB_NG)
        set(_zng_pc "zlib")
        set(_zng_prefix ZLIB_SYS)
        set(_zng_status "zlib-ng ${ZLIB_SYS_VERSION} (system zlib.pc is zlib-ng compat)")
      endif()
    endif()
  endif()

  if(_zng_pc)
    set(_zng_enabled TRUE)
    # --no-as-needed: the application references no zlib symbol itself,
    # so an --as-needed linker (Debian/Ubuntu default flags) would drop
    # the DSO and the interposition with it. push/pop keeps the change
    # local to this one library (GNU ld >= 2.25, lld, mold).
    set(_zng_libs ${${_zng_prefix}_LINK_LIBRARIES})
    if(NOT _zng_libs)
      set(_zng_libs ${${_zng_prefix}_LIBRARIES})
    endif()
    target_link_libraries(archimedes_zlibng INTERFACE
      "$<$<C_COMPILER_ID:GNU,Clang,LCC>:-Wl,--push-state,--no-as-needed>"
      ${_zng_libs}
      "$<$<C_COMPILER_ID:GNU,Clang,LCC>:-Wl,--pop-state>")
    if(${_zng_prefix}_LIBRARY_DIRS)
      target_link_directories(archimedes_zlibng INTERFACE ${${_zng_prefix}_LIBRARY_DIRS})
    endif()
    target_compile_definitions(archimedes_zlibng INTERFACE ARCHIMEDES_HAVE_ZLIB_NG=1)
    # Both zlib and zlib-ng-compat use the soname libz.so.1. When zlib-ng
    # lives outside the default search path (/opt, ~/.local), the
    # installed binary must keep an RPATH to it or the loader would pick
    # the system zlib again. Implicit system directories are never added.
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
  elseif(_zng_mode STREQUAL "ON")
    message(FATAL_ERROR
      "USE_ZLIB_NG=ON but no zlib-ng with the zlib-compatible ABI was found.\n"
      "pkg-config looked for 'zlib-ng-compat' and for a 'zlib' whose zlib.h defines ZLIBNG_VERSION.\n"
      "Install it (Fedora: zlib-ng-compat-devel; Arch: zlib-ng-compat; "
      "from source: cmake -DZLIB_COMPAT=ON) or configure with -DUSE_ZLIB_NG=AUTO/OFF.")
  else()
    set(_zng_status "not found — using the system zlib through libarchive (USE_ZLIB_NG=AUTO)")
  endif()
endif()

set(ARCHIMEDES_ZLIB_NG_ENABLED "${_zng_enabled}" CACHE INTERNAL "zlib-ng in use")
set(ARCHIMEDES_ZLIB_NG_STATUS "${_zng_status}" CACHE INTERNAL "zlib-ng status for summaries")
