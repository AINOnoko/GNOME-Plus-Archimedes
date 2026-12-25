# Toolchain: 32-bit x86 (i686) built with the host x86-64 compiler and
# -m32. Not a real cross build: no sysroot, but pkg-config has to look
# at the 32-bit development files (Debian: libgtk-4-dev:i386 etc.).
#   cmake --preset x86-release
# Override the pkg-config directory with PKG_CONFIG_LIBDIR if your
# distribution keeps 32-bit .pc files elsewhere.
include_guard(GLOBAL)
# Deliberately no CMAKE_SYSTEM_NAME here: this is a native build with a
# different ABI, not a cross build (tests still run, -march=native works).
if(NOT DEFINED ENV{PKG_CONFIG_LIBDIR} OR "$ENV{PKG_CONFIG_LIBDIR}" STREQUAL "")
  set(_cands /usr/lib/i386-linux-gnu/pkgconfig /usr/lib32/pkgconfig /usr/lib/pkgconfig)
  set(_found "")
  foreach(d IN LISTS _cands)
    if(IS_DIRECTORY "${d}")
      set(_found "${d}")
      break()
    endif()
  endforeach()
  if(_found)
    set(ENV{PKG_CONFIG_LIBDIR} "${_found}:/usr/share/pkgconfig")
  endif()
endif()
set(ARCHIMEDES_TARGET_ARCH "x86" CACHE STRING "Target architecture" FORCE)
