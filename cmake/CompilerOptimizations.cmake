# CompilerOptimizations.cmake — profile flags for Archimedes, in the
# spirit of Cargo's `dev` / `release` profiles.
#
# Provides the INTERFACE library `project_opt_options` and these options:
#
#   ENABLE_LTO          ON   Release: link-time optimisation when the
#                            toolchain supports it (CheckIPOSupported)
#   ENABLE_GC_SECTIONS  ON   Release: -ffunction-sections -fdata-sections
#                            + -Wl,--gc-sections
#   ENABLE_HARDENING    ON   stack protector, FORTIFY_SOURCE (Release),
#                            RELRO/BIND_NOW, PIE
#   ENABLE_NATIVE_OPT   OFF  -march=native -mtune=native (not portable!)
#   ENABLE_FAST_MATH    OFF  -ffast-math in Release
#   ENABLE_SANITIZERS   OFF  AddressSanitizer + UndefinedBehaviorSanitizer
#   ENABLE_WERROR       OFF  -Werror
#   ARCHIMEDES_DEBUG_OPT "0" Debug optimisation level: 0 (-O0) or g (-Og)
#
# Profiles:
#   Release         -O3 -DNDEBUG [+LTO] [+gc-sections] [+hardening]
#   RelWithDebInfo  -O2 -g -DNDEBUG [+LTO]
#   MinSizeRel      -Os -DNDEBUG [+gc-sections]
#   Debug           -O0 -g3 (or -Og -g3), warnings, [+sanitizers]
#
# Every flag is probed before use so GCC, Clang and MCST lcc all work.

include_guard(GLOBAL)
include(CheckCCompilerFlag)
include(CheckCSourceCompiles)
include(CheckIPOSupported)
include(CheckPIESupported)
include(CheckLinkerFlag)

option(ENABLE_LTO         "Enable link-time optimisation in Release builds" ON)
option(ENABLE_GC_SECTIONS "Place functions/data in sections and let the linker drop unused ones" ON)
option(ENABLE_HARDENING   "Stack protector, FORTIFY_SOURCE, RELRO, PIE" ON)
option(ENABLE_NATIVE_OPT  "Optimise for the build machine (-march=native); binary is not portable" OFF)
option(ENABLE_FAST_MATH   "Enable -ffast-math in Release builds" OFF)
option(ENABLE_SANITIZERS  "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_WERROR      "Treat warnings as errors" OFF)
set(ARCHIMEDES_DEBUG_OPT "0" CACHE STRING "Optimisation level for Debug builds: 0 or g")
set_property(CACHE ARCHIMEDES_DEBUG_OPT PROPERTY STRINGS 0 g)

add_library(project_opt_options INTERFACE)
add_library(archimedes::opt ALIAS project_opt_options)

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

function(_archimedes_opt_var flag out_var)
  string(MAKE_C_IDENTIFIER "ARCHIMEDES_OPT_HAVE${flag}" var)
  set(${out_var} "${var}" PARENT_SCOPE)
endfunction()

# archimedes_opt_compile_flag(<flag> [CONFIGS cfg...] [LINK])
#   Add a compile flag (and with LINK also a link flag) when the compiler
#   accepts it, optionally restricted to the given configurations.
function(archimedes_opt_compile_flag flag)
  cmake_parse_arguments(ARG "LINK" "" "CONFIGS" ${ARGN})
  _archimedes_opt_var("${flag}" var)
  check_c_compiler_flag("${flag}" ${var})
  if(NOT ${var})
    return()
  endif()
  if(ARG_CONFIGS)
    string(REPLACE ";" "," cfgs "${ARG_CONFIGS}")
    set(expr "$<$<CONFIG:${cfgs}>:${flag}>")
  else()
    set(expr "${flag}")
  endif()
  target_compile_options(project_opt_options INTERFACE "${expr}")
  if(ARG_LINK)
    target_link_options(project_opt_options INTERFACE "${expr}")
  endif()
endfunction()

# archimedes_opt_link_flag(<flag> [CONFIGS cfg...])
function(archimedes_opt_link_flag flag)
  cmake_parse_arguments(ARG "" "" "CONFIGS" ${ARGN})
  _archimedes_opt_var("LINK${flag}" var)
  check_linker_flag(C "${flag}" ${var})
  if(NOT ${var})
    return()
  endif()
  if(ARG_CONFIGS)
    string(REPLACE ";" "," cfgs "${ARG_CONFIGS}")
    target_link_options(project_opt_options INTERFACE "$<$<CONFIG:${cfgs}>:${flag}>")
  else()
    target_link_options(project_opt_options INTERFACE "${flag}")
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Optimisation levels per profile
# ---------------------------------------------------------------------------

# CMake already seeds -O3/-O2/-Os/-g for GCC-like compilers; adding them
# explicitly keeps the profile honest even with exotic toolchain files.
archimedes_opt_compile_flag("-O3" CONFIGS Release)
archimedes_opt_compile_flag("-O2" CONFIGS RelWithDebInfo)
archimedes_opt_compile_flag("-Os" CONFIGS MinSizeRel)
target_compile_definitions(project_opt_options INTERFACE
  "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:NDEBUG>")

if(ARCHIMEDES_DEBUG_OPT STREQUAL "g")
  archimedes_opt_compile_flag("-Og" CONFIGS Debug)
else()
  archimedes_opt_compile_flag("-O0" CONFIGS Debug)
endif()
archimedes_opt_compile_flag("-g3" CONFIGS Debug)
archimedes_opt_compile_flag("-g"  CONFIGS RelWithDebInfo)
# Keep frame pointers in Debug: nicer backtraces, required by ASan anyway.
archimedes_opt_compile_flag("-fno-omit-frame-pointer" CONFIGS Debug)

# ---------------------------------------------------------------------------
# Warnings (all profiles; -Werror only on request)
# ---------------------------------------------------------------------------

set(_warnings
  -Wall
  -Wextra
  -Wformat=2
  -Wformat-security
  -Wimplicit-fallthrough
  -Wmissing-prototypes
  -Wstrict-prototypes
  -Wpointer-arith
  -Wshadow
  -Wundef
  -Wvla
  # GLib/GTK idioms: callbacks with unused parameters, GActionEntry /
  # GOptionEntry tables with trailing fields left out.
  -Wno-unused-parameter
  -Wno-missing-field-initializers
  # Do not fail on a deprecation flood from new GTK releases.
  -Wno-deprecated-declarations
)
foreach(w IN LISTS _warnings)
  archimedes_opt_compile_flag("${w}")
endforeach()
if(ENABLE_WERROR)
  archimedes_opt_compile_flag("-Werror")
endif()

# ---------------------------------------------------------------------------
# Release: LTO / IPO
# ---------------------------------------------------------------------------

set(ARCHIMEDES_LTO_ENABLED OFF)
if(ENABLE_LTO)
  check_ipo_supported(RESULT _ipo_ok OUTPUT _ipo_out LANGUAGES C)
  if(_ipo_ok)
    # Per-configuration switch: Release and RelWithDebInfo get IPO,
    # Debug stays fast to build and easy to debug.
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON CACHE BOOL "IPO/LTO for Release" FORCE)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON CACHE BOOL "IPO/LTO for RelWithDebInfo" FORCE)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON CACHE BOOL "IPO/LTO for MinSizeRel" FORCE)
    if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
      set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON CACHE BOOL "IPO/LTO" FORCE)
      set(ARCHIMEDES_LTO_ENABLED ON)
    elseif(CMAKE_CONFIGURATION_TYPES)
      set(ARCHIMEDES_LTO_ENABLED "ON (Release configs)")
    endif()
  else()
    message(STATUS "LTO requested but not supported by this toolchain:\n${_ipo_out}")
  endif()
endif()
set(ARCHIMEDES_LTO_ENABLED "${ARCHIMEDES_LTO_ENABLED}" CACHE INTERNAL "LTO state for the summary")

# ---------------------------------------------------------------------------
# Release: dead-code elimination
# ---------------------------------------------------------------------------

if(ENABLE_GC_SECTIONS)
  archimedes_opt_compile_flag("-ffunction-sections" CONFIGS Release MinSizeRel)
  archimedes_opt_compile_flag("-fdata-sections"     CONFIGS Release MinSizeRel)
  archimedes_opt_link_flag("-Wl,--gc-sections"      CONFIGS Release MinSizeRel)
endif()
archimedes_opt_link_flag("-Wl,--as-needed")

# ---------------------------------------------------------------------------
# Optional: native tuning, fast math
# ---------------------------------------------------------------------------

set(ARCHIMEDES_NATIVE_ENABLED OFF)
if(ENABLE_NATIVE_OPT)
  if(CMAKE_CROSSCOMPILING)
    message(WARNING "ENABLE_NATIVE_OPT ignored: -march=native makes no sense when cross-compiling.")
  else()
    archimedes_opt_compile_flag("-march=native")
    archimedes_opt_compile_flag("-mtune=native")
    set(ARCHIMEDES_NATIVE_ENABLED ON)
  endif()
endif()
set(ARCHIMEDES_NATIVE_ENABLED "${ARCHIMEDES_NATIVE_ENABLED}" CACHE INTERNAL "")

if(ENABLE_FAST_MATH)
  archimedes_opt_compile_flag("-ffast-math" CONFIGS Release RelWithDebInfo)
endif()

# ---------------------------------------------------------------------------
# Hardening (an archiver eats untrusted input)
# ---------------------------------------------------------------------------

if(ENABLE_HARDENING)
  check_pie_supported(OUTPUT_VARIABLE _pie_out LANGUAGES C)
  if(CMAKE_C_LINK_PIE_SUPPORTED)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  endif()
  archimedes_opt_compile_flag("-fstack-protector-strong")
  archimedes_opt_compile_flag("-fstack-clash-protection")
  if(ARCHIMEDES_ARCH MATCHES "^x86")
    archimedes_opt_compile_flag("-fcf-protection=full")
  endif()
  # FORTIFY needs optimisation; glibc warns loudly at -O0.
  target_compile_definitions(project_opt_options INTERFACE
    "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:_FORTIFY_SOURCE=2>")
  archimedes_opt_link_flag("-Wl,-z,relro")
  archimedes_opt_link_flag("-Wl,-z,now")
  archimedes_opt_link_flag("-Wl,-z,noexecstack")
endif()

# ---------------------------------------------------------------------------
# Sanitizers (meant for the Debug profile; scripts/build.sh --sanitizers)
# ---------------------------------------------------------------------------

set(ARCHIMEDES_SANITIZERS_ENABLED OFF)
if(ENABLE_SANITIZERS)
  set(_san_flags -fsanitize=address,undefined -fno-omit-frame-pointer)
  set(_saved_link "${CMAKE_REQUIRED_LINK_OPTIONS}")
  set(_saved_flags "${CMAKE_REQUIRED_FLAGS}")
  set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -fsanitize=address,undefined -fno-omit-frame-pointer")
  list(APPEND CMAKE_REQUIRED_LINK_OPTIONS ${_san_flags})
  check_c_source_compiles("int main(void) { return 0; }" ARCHIMEDES_OPT_HAVE_SANITIZERS)
  set(CMAKE_REQUIRED_LINK_OPTIONS "${_saved_link}")
  set(CMAKE_REQUIRED_FLAGS "${_saved_flags}")
  if(ARCHIMEDES_OPT_HAVE_SANITIZERS)
    target_compile_options(project_opt_options INTERFACE ${_san_flags})
    target_link_options(project_opt_options INTERFACE ${_san_flags})
    # Sanitizer runtimes and LTO do not mix well on every toolchain.
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "IPO/LTO" FORCE)
    set(ARCHIMEDES_LTO_ENABLED OFF CACHE INTERNAL "")
    set(ARCHIMEDES_SANITIZERS_ENABLED ON)
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
      message(WARNING "ENABLE_SANITIZERS is intended for Debug builds; "
              "CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} will be slow and may hide bugs behind optimisation.")
    endif()
  else()
    message(WARNING "ENABLE_SANITIZERS requested but the toolchain cannot link ASan/UBSan (missing libasan/libubsan?). Continuing without.")
  endif()
endif()
set(ARCHIMEDES_SANITIZERS_ENABLED "${ARCHIMEDES_SANITIZERS_ENABLED}" CACHE INTERNAL "")
