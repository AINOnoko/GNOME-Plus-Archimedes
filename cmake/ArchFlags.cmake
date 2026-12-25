# ArchFlags.cmake — target-architecture selection for Archimedes.
#
# Provides the INTERFACE library `project_arch_options` carrying the
# -march/-mabi style flags and the ARCH_* preprocessor macros for the
# selected target, and the cache variables
#
#   ARCHIMEDES_TARGET_ARCH  auto | x86 | x86-64 | x86-64-v3 | x86-64-v4 |
#                           arm | arm64 | riscv | e2k
#   ARCHIMEDES_E2K_CPU      Elbrus generation for -march (default elbrus-v6,
#                           falls back to older generations the compiler
#                           accepts)
#
# "auto" picks the architecture family of the compiler target
# (CMAKE_SYSTEM_PROCESSOR); the CPU-feature level (v3/v4) is chosen by
# scripts/build.sh from /proc/cpuinfo, never here, so that a plain
# `cmake` configure always yields a portable binary.
#
# Every flag is probed with CheckCCompilerFlag so the module works with
# GCC, Clang and MCST lcc alike.

include_guard(GLOBAL)
include(CheckCCompilerFlag)
include(CheckCSourceCompiles)

set(ARCHIMEDES_TARGET_ARCH "auto" CACHE STRING
    "Target architecture: auto, x86, x86-64, x86-64-v3, x86-64-v4, arm, arm64, riscv, e2k")
set_property(CACHE ARCHIMEDES_TARGET_ARCH PROPERTY STRINGS
             auto x86 x86-64 x86-64-v3 x86-64-v4 arm arm64 riscv e2k)
set(ARCHIMEDES_E2K_CPU "elbrus-v6" CACHE STRING
    "Elbrus CPU generation for -march (elbrus-v6, elbrus-v5, elbrus-v4, elbrus-v3, elbrus-8c, ...)")

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

# Turn a flag into a valid cache variable name for the check result.
function(_archimedes_flag_var flag out_var)
  string(MAKE_C_IDENTIFIER "ARCHIMEDES_HAVE_FLAG${flag}" var)
  set(${out_var} "${var}" PARENT_SCOPE)
endfunction()

# Append `flag` to the compile (and, when LINK is given, link) options of
# `target` if the compiler accepts it. Result is reported through
# `result_var` (TRUE/FALSE). Extra flags needed to make the probe
# meaningful (e.g. -m32 while probing -march=i686) go in REQUIRED.
function(archimedes_target_flag_if_supported target flag result_var)
  cmake_parse_arguments(ARG "LINK" "" "REQUIRED" ${ARGN})
  _archimedes_flag_var("${flag}" var)
  set(_saved_flags "${CMAKE_REQUIRED_FLAGS}")
  set(_saved_link "${CMAKE_REQUIRED_LINK_OPTIONS}")
  set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} ${ARG_REQUIRED}")
  if(ARG_LINK)
    # Probe the link step too: -m32 compiles fine without multilib
    # libraries but fails to link.
    list(APPEND CMAKE_REQUIRED_LINK_OPTIONS ${flag} ${ARG_REQUIRED})
    check_c_source_compiles("int main(void) { return 0; }" ${var})
  else()
    check_c_compiler_flag("${flag}" ${var})
  endif()
  set(CMAKE_REQUIRED_FLAGS "${_saved_flags}")
  set(CMAKE_REQUIRED_LINK_OPTIONS "${_saved_link}")
  if(${var})
    target_compile_options(${target} INTERFACE ${flag})
    if(ARG_LINK)
      target_link_options(${target} INTERFACE ${flag})
    endif()
    set(${result_var} TRUE PARENT_SCOPE)
  else()
    set(${result_var} FALSE PARENT_SCOPE)
  endif()
endfunction()

# Map the compiler's real target to one of our architecture names.
# `-dumpmachine` (gcc, clang, lcc) is more trustworthy than
# CMAKE_SYSTEM_PROCESSOR, which a toolchain file sets by hand and which is
# wrong when the host compiler got picked up instead of the cross one.
function(archimedes_detect_arch out_var)
  set(proc "")
  if(CMAKE_C_COMPILER)
    execute_process(COMMAND "${CMAKE_C_COMPILER}" ${CMAKE_C_COMPILER_ARG1} -dumpmachine
                    OUTPUT_VARIABLE _triple OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET RESULT_VARIABLE _rc TIMEOUT 10)
    if(_rc EQUAL 0 AND _triple MATCHES "^([A-Za-z0-9_]+)-")
      set(proc "${CMAKE_MATCH_1}")
    endif()
  endif()
  if(NOT proc)
    set(proc "${CMAKE_SYSTEM_PROCESSOR}")
  endif()
  string(TOLOWER "${proc}" proc)
  if(proc MATCHES "^(x86_64|amd64|x64)$")
    set(arch "x86-64")
  elseif(proc MATCHES "^(i[3-6]86|x86|i86pc)$")
    set(arch "x86")
  elseif(proc MATCHES "^(aarch64|arm64|armv8.*|armv9.*)$")
    set(arch "arm64")
  elseif(proc MATCHES "^arm")
    set(arch "arm")
  elseif(proc MATCHES "^riscv64")
    set(arch "riscv")
  elseif(proc MATCHES "^e2k")
    set(arch "e2k")
  else()
    set(arch "generic")
  endif()
  set(${out_var} "${arch}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# Resolve the requested architecture
# ---------------------------------------------------------------------------

archimedes_detect_arch(ARCHIMEDES_HOST_ARCH_FAMILY)

if(ARCHIMEDES_TARGET_ARCH STREQUAL "auto")
  set(ARCHIMEDES_ARCH "${ARCHIMEDES_HOST_ARCH_FAMILY}")
else()
  set(ARCHIMEDES_ARCH "${ARCHIMEDES_TARGET_ARCH}")
endif()

# Family the compiler actually targets, to catch "arm64 preset but x86
# compiler" early with a readable message instead of 50 probe failures.
set(_archimedes_family_of_x86 "x86")
foreach(_a x86-64 x86-64-v3 x86-64-v4)
  set(_archimedes_family_of_${_a} "x86-64")
endforeach()
foreach(_a arm arm64 riscv e2k generic)
  set(_archimedes_family_of_${_a} "${_a}")
endforeach()
set(_want_family "${_archimedes_family_of_${ARCHIMEDES_ARCH}}")
if(NOT _want_family)
  message(FATAL_ERROR "Unknown ARCHIMEDES_TARGET_ARCH='${ARCHIMEDES_TARGET_ARCH}'. "
          "Valid values: auto x86 x86-64 x86-64-v3 x86-64-v4 arm arm64 riscv e2k")
endif()

# x86 (32-bit) is produced from an x86-64 compiler with -m32, everything
# else must match the compiler's own target.
set(_mismatch FALSE)
if(_want_family STREQUAL "x86")
  if(NOT ARCHIMEDES_HOST_ARCH_FAMILY MATCHES "^(x86|x86-64)$")
    set(_mismatch TRUE)
  endif()
elseif(NOT _want_family STREQUAL ARCHIMEDES_HOST_ARCH_FAMILY AND NOT ARCHIMEDES_HOST_ARCH_FAMILY STREQUAL "generic")
  set(_mismatch TRUE)
endif()
if(_mismatch)
  message(FATAL_ERROR
    "ARCHIMEDES_TARGET_ARCH=${ARCHIMEDES_ARCH} but the C compiler "
    "(${CMAKE_C_COMPILER}) generates code for '${ARCHIMEDES_HOST_ARCH_FAMILY}'.\n"
    "Cross builds need a cross compiler and a sysroot, e.g.\n"
    "  SYSROOT=/path/to/${ARCHIMEDES_ARCH}-rootfs cmake --preset ${ARCHIMEDES_ARCH}-release\n"
    "  CC=/opt/toolchain/bin/<triple>-gcc SYSROOT=... cmake --preset ${ARCHIMEDES_ARCH}-release\n"
    "(presets use cmake/toolchains/<arch>-linux.cmake; see README_BUILD.md).")
endif()

# ---------------------------------------------------------------------------
# The interface target
# ---------------------------------------------------------------------------

add_library(project_arch_options INTERFACE)
add_library(archimedes::arch ALIAS project_arch_options)

set(ARCHIMEDES_ARCH_FLAGS "")          # for the configure summary
set(ARCHIMEDES_ARCH_DEFINES "")

function(_archimedes_arch_define)
  target_compile_definitions(project_arch_options INTERFACE ${ARGN})
  list(APPEND ARCHIMEDES_ARCH_DEFINES ${ARGN})
  set(ARCHIMEDES_ARCH_DEFINES "${ARCHIMEDES_ARCH_DEFINES}" PARENT_SCOPE)
endfunction()

# Try flags in order; the first accepted one wins. Used for the
# "-march=x86-64-v3, else the equivalent feature list" style fallbacks.
function(_archimedes_first_supported out_var)
  cmake_parse_arguments(ARG "" "" "CANDIDATES;REQUIRED" ${ARGN})
  set(chosen "")
  foreach(cand IN LISTS ARG_CANDIDATES)
    # A candidate may be several flags separated by spaces.
    separate_arguments(cand_list UNIX_COMMAND "${cand}")
    _archimedes_flag_var("${cand}" var)
    set(_saved "${CMAKE_REQUIRED_FLAGS}")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} ${ARG_REQUIRED}")
    check_c_compiler_flag("${cand_list}" ${var})
    set(CMAKE_REQUIRED_FLAGS "${_saved}")
    if(${var})
      set(chosen "${cand_list}")
      break()
    endif()
  endforeach()
  set(${out_var} "${chosen}" PARENT_SCOPE)
endfunction()

# With -march=native the explicit ISA level is pointless (and would be
# overridden by whichever -march comes last); only the macros stay.
set(_skip_march FALSE)
if(ENABLE_NATIVE_OPT AND NOT CMAKE_CROSSCOMPILING)
  set(_skip_march TRUE)
endif()

set(_flags "")

if(ARCHIMEDES_ARCH STREQUAL "x86")
  _archimedes_arch_define(ARCH_X86=1 ARCH_X86_32=1)
  archimedes_target_flag_if_supported(project_arch_options "-m32" ok LINK)
  if(NOT ok)
    message(FATAL_ERROR "The compiler cannot produce 32-bit x86 code (-m32). "
            "Install the multilib support (Debian: gcc-multilib and the i386 "
            "development packages, Fedora: glibc-devel.i686) or build on a 32-bit host.")
  endif()
  list(APPEND _flags "-m32")
  if(NOT _skip_march)
    _archimedes_first_supported(march CANDIDATES "-march=i686" REQUIRED "-m32")
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march} -mtune=generic)
      list(APPEND _flags ${march} -mtune=generic)
    endif()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "x86-64")
  _archimedes_arch_define(ARCH_X86=1 ARCH_X86_64=1)
  if(NOT _skip_march)
    _archimedes_first_supported(march CANDIDATES "-march=x86-64")
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march} -mtune=generic)
      list(APPEND _flags ${march} -mtune=generic)
    endif()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "x86-64-v3")
  _archimedes_arch_define(ARCH_X86=1 ARCH_X86_64=1 ARCH_X86_64_V3=1)
  if(NOT _skip_march)
    # GCC >= 11 / Clang >= 12 know the psABI levels; older compilers
    # get the equivalent feature set spelled out.
    _archimedes_first_supported(march CANDIDATES
      "-march=x86-64-v3"
      "-march=x86-64 -mavx -mavx2 -mbmi -mbmi2 -mf16c -mfma -mlzcnt -mmovbe -mpopcnt -mxsave")
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march} -mtune=generic)
      list(APPEND _flags ${march} -mtune=generic)
    else()
      message(WARNING "Compiler accepts neither -march=x86-64-v3 nor its feature flags; building baseline x86-64.")
    endif()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "x86-64-v4")
  _archimedes_arch_define(ARCH_X86=1 ARCH_X86_64=1 ARCH_X86_64_V3=1 ARCH_X86_64_V4=1)
  if(NOT _skip_march)
    _archimedes_first_supported(march CANDIDATES
      "-march=x86-64-v4"
      "-march=x86-64 -mavx -mavx2 -mbmi -mbmi2 -mf16c -mfma -mlzcnt -mmovbe -mpopcnt -mxsave -mavx512f -mavx512bw -mavx512cd -mavx512dq -mavx512vl")
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march} -mtune=generic)
      list(APPEND _flags ${march} -mtune=generic)
    else()
      message(WARNING "Compiler accepts neither -march=x86-64-v4 nor its feature flags; building baseline x86-64.")
    endif()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "arm")
  _archimedes_arch_define(ARCH_ARM=1 ARCH_ARM32=1)
  if(NOT _skip_march)
    foreach(flag "-march=armv7-a" "-mfpu=neon-vfpv4" "-mfloat-abi=hard" "-mthumb")
      archimedes_target_flag_if_supported(project_arch_options "${flag}" ok)
      if(ok)
        list(APPEND _flags "${flag}")
      elseif(flag STREQUAL "-mfloat-abi=hard")
        message(WARNING "Compiler rejects -mfloat-abi=hard: this toolchain is not an armhf one; the binary will use the soft-float ABI.")
      endif()
    endforeach()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "arm64")
  _archimedes_arch_define(ARCH_ARM64=1 ARCH_AARCH64=1)
  if(NOT _skip_march)
    _archimedes_first_supported(march CANDIDATES "-march=armv8-a")
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march})
      list(APPEND _flags ${march})
    endif()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "riscv")
  _archimedes_arch_define(ARCH_RISCV=1 ARCH_RISCV64=1)
  if(NOT _skip_march)
    foreach(flag "-march=rv64gc" "-mabi=lp64d")
      archimedes_target_flag_if_supported(project_arch_options "${flag}" ok REQUIRED "-march=rv64gc -mabi=lp64d")
      if(ok)
        list(APPEND _flags "${flag}")
      endif()
    endforeach()
  endif()

elseif(ARCHIMEDES_ARCH STREQUAL "e2k")
  _archimedes_arch_define(ARCH_E2K=1 ARCH_ELBRUS=1)
  # CMake >= 3.23 identifies MCST lcc as "LCC"; older releases report it
  # as GNU because of its gcc-compatible front end. Both are fine: lcc
  # and the MCST gcc port share the -march=elbrus-* spelling.
  if(CMAKE_C_COMPILER_ID STREQUAL "LCC")
    set(ARCHIMEDES_E2K_COMPILER "lcc")
  else()
    set(ARCHIMEDES_E2K_COMPILER "gnu")
  endif()
  if(NOT _skip_march)
    # Requested generation first, then every older one down to the
    # generic Elbrus ISA, so an older lcc still configures.
    set(_e2k_chain elbrus-v6 elbrus-v5 elbrus-v4 elbrus-v3 elbrus-v2)
    list(FIND _e2k_chain "${ARCHIMEDES_E2K_CPU}" _idx)
    set(_cands "-march=${ARCHIMEDES_E2K_CPU}")
    if(_idx GREATER -1)
      math(EXPR _idx "${_idx} + 1")
      list(SUBLIST _e2k_chain ${_idx} -1 _rest)
    else()
      set(_rest ${_e2k_chain})
    endif()
    foreach(g IN LISTS _rest)
      list(APPEND _cands "-march=${g}")
    endforeach()
    _archimedes_first_supported(march CANDIDATES ${_cands})
    if(march)
      target_compile_options(project_arch_options INTERFACE ${march})
      list(APPEND _flags ${march})
      if(NOT march STREQUAL "-march=${ARCHIMEDES_E2K_CPU}")
        message(STATUS "e2k: -march=${ARCHIMEDES_E2K_CPU} not accepted, falling back to ${march}")
      endif()
      string(REPLACE "-march=" "" _e2k_cpu_used "${march}")
      _archimedes_arch_define("ARCH_E2K_CPU=\"${_e2k_cpu_used}\"")
    else()
      message(WARNING "e2k: no -march=elbrus-* flag accepted; using the compiler default.")
    endif()
  endif()

else()
  _archimedes_arch_define(ARCH_GENERIC=1)
  message(STATUS "Unknown processor '${CMAKE_SYSTEM_PROCESSOR}': no architecture-specific flags.")
endif()

_archimedes_arch_define("ARCHIMEDES_TARGET_ARCH=\"${ARCHIMEDES_ARCH}\"")
set(ARCHIMEDES_ARCH_FLAGS "${_flags}")

# Export for the summary and for other modules.
set(ARCHIMEDES_ARCH "${ARCHIMEDES_ARCH}" CACHE INTERNAL "Resolved target architecture")
set(ARCHIMEDES_ARCH_FLAGS "${ARCHIMEDES_ARCH_FLAGS}" CACHE INTERNAL "Architecture flags in use")
