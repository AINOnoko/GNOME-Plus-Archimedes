#!/usr/bin/env bash
# scripts/build.sh — configure, build and optionally test Archimedes with
# CMake presets, picking the best target for this machine by default.
#
#   ./scripts/build.sh                         # release, best arch for this CPU
#   ./scripts/build.sh --profile debug --test  # debug build + ctest
#   ./scripts/build.sh --arch arm64            # cross build (needs SYSROOT)
#
# Everything the script decides can be overridden with a flag; run with
# --help for the full list. Build artefacts go to build/<preset>/.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

# --------------------------------------------------------------------------
# Output helpers
# --------------------------------------------------------------------------
if [[ -t 1 && -z "${NO_COLOR:-}" ]]; then
  C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'; C_GREEN=$'\033[32m'; C_YELLOW=$'\033[33m'
  C_RED=$'\033[31m'; C_CYAN=$'\033[36m'; C_RESET=$'\033[0m'
else
  C_BOLD=''; C_DIM=''; C_GREEN=''; C_YELLOW=''; C_RED=''; C_CYAN=''; C_RESET=''
fi
info()  { printf '%s==>%s %s\n' "${C_GREEN}${C_BOLD}" "${C_RESET}" "$*"; }
note()  { printf '%s   %s%s\n' "${C_DIM}" "$*" "${C_RESET}"; }
warn()  { printf '%swarning:%s %s\n' "${C_YELLOW}${C_BOLD}" "${C_RESET}" "$*" >&2; }
die()   { printf '%serror:%s %s\n' "${C_RED}${C_BOLD}" "${C_RESET}" "$*" >&2; exit 1; }

usage() {
  cat <<EOF
${C_BOLD}Usage:${C_RESET} scripts/build.sh [options] [-- <extra cmake configure args>]

${C_BOLD}Target selection${C_RESET}
  --arch <name>        auto (default) | x86 | x86-64 | x86-64-v3 | x86-64-v4 |
                       arm | arm64 | riscv | e2k
                       "auto" = this machine's architecture; on x86-64 the
                       highest psABI level the CPU supports (v4 > v3 > base).
  --profile <p>        release (default) | debug
  --native             -march=native / -mtune=native (ENABLE_NATIVE_OPT=ON);
                       the binary only runs well on this very CPU
  --sanitizers         ASan + UBSan (ENABLE_SANITIZERS=ON), meant for --profile debug
  --fast-math          ENABLE_FAST_MATH=ON (release only)
  --no-lto             ENABLE_LTO=OFF
  --zlib-ng <mode>     auto (default) | on | off — link zlib-ng (compat ABI)
                       ahead of libarchive for SIMD inflate (USE_ZLIB_NG)
  --e2k-cpu <gen>      Elbrus generation, e.g. elbrus-v5 (default elbrus-v6)
  --sysroot <dir>      Target root file system for cross builds (also \$SYSROOT)
  --cc <compiler>      C compiler to use (also \$CC)

${C_BOLD}Build${C_RESET}
  --generator <g>      Ninja (default when available) | "Unix Makefiles"
  --jobs <n>, -j <n>   Parallel jobs (default: nproc)
  --prefix <dir>       CMAKE_INSTALL_PREFIX (default /usr/local; used by install.sh)
  --build-dir <dir>    Override build directory (default build/<preset>)
  --clean              Remove the build directory before configuring
  --configure-only     Stop after the configure step
  --test               Run ctest after a successful build
  --verbose, -v        Verbose compiler command lines
  -D VAR=VALUE         Extra CMake cache entry (repeatable)
  -h, --help           This help

${C_BOLD}Examples${C_RESET}
  scripts/build.sh                              # cargo build --release equivalent
  scripts/build.sh --profile debug --sanitizers --test
  scripts/build.sh --arch x86-64 --prefix ~/.local
  scripts/build.sh --native --test
  SYSROOT=/srv/sysroots/arm64 scripts/build.sh --arch arm64
  CC=/opt/mcst/lcc-1.27/bin/lcc scripts/build.sh --arch e2k --e2k-cpu elbrus-v5
  scripts/build.sh -- -DENABLE_WERROR=ON        # anything else goes to cmake

Presets are defined in CMakePresets.json; the script just picks one
(<arch>-<profile>) and adds the options above. Artefacts: build/<preset>/.
EOF
}

# --------------------------------------------------------------------------
# Defaults and argument parsing
# --------------------------------------------------------------------------
ARCH="auto"
PROFILE="release"
NATIVE=0
SANITIZERS=0
FAST_MATH=0
LTO=1
ZLIB_NG=""
RUN_TESTS=0
CLEAN=0
CONFIGURE_ONLY=0
VERBOSE=0
JOBS=""
GENERATOR=""
PREFIX=""
BUILD_DIR=""
E2K_CPU=""
SYSROOT_ARG="${SYSROOT:-}"
CC_ARG="${CC:-}"
EXTRA_DEFS=()
EXTRA_ARGS=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --arch)          ARCH="${2:?--arch needs a value}"; shift 2 ;;
    --arch=*)        ARCH="${1#*=}"; shift ;;
    --profile)       PROFILE="${2:?--profile needs a value}"; shift 2 ;;
    --profile=*)     PROFILE="${1#*=}"; shift ;;
    --native)        NATIVE=1; shift ;;
    --sanitizers|--sanitize) SANITIZERS=1; shift ;;
    --fast-math)     FAST_MATH=1; shift ;;
    --no-lto)        LTO=0; shift ;;
    --zlib-ng)       ZLIB_NG="${2:?--zlib-ng needs auto|on|off}"; shift 2 ;;
    --zlib-ng=*)     ZLIB_NG="${1#*=}"; shift ;;
    --e2k-cpu)       E2K_CPU="${2:?--e2k-cpu needs a value}"; shift 2 ;;
    --e2k-cpu=*)     E2K_CPU="${1#*=}"; shift ;;
    --sysroot)       SYSROOT_ARG="${2:?--sysroot needs a value}"; shift 2 ;;
    --sysroot=*)     SYSROOT_ARG="${1#*=}"; shift ;;
    --cc)            CC_ARG="${2:?--cc needs a value}"; shift 2 ;;
    --cc=*)          CC_ARG="${1#*=}"; shift ;;
    --generator|-G)  GENERATOR="${2:?--generator needs a value}"; shift 2 ;;
    --generator=*)   GENERATOR="${1#*=}"; shift ;;
    --jobs|-j)       JOBS="${2:?--jobs needs a value}"; shift 2 ;;
    --jobs=*)        JOBS="${1#*=}"; shift ;;
    -j[0-9]*)        JOBS="${1#-j}"; shift ;;
    --prefix)        PREFIX="${2:?--prefix needs a value}"; shift 2 ;;
    --prefix=*)      PREFIX="${1#*=}"; shift ;;
    --build-dir)     BUILD_DIR="${2:?--build-dir needs a value}"; shift 2 ;;
    --build-dir=*)   BUILD_DIR="${1#*=}"; shift ;;
    --clean)         CLEAN=1; shift ;;
    --configure-only) CONFIGURE_ONLY=1; shift ;;
    --test)          RUN_TESTS=1; shift ;;
    --verbose|-v)    VERBOSE=1; shift ;;
    -D)              EXTRA_DEFS+=("-D${2:?-D needs VAR=VALUE}"); shift 2 ;;
    -D*)             EXTRA_DEFS+=("$1"); shift ;;
    -h|--help)       usage; exit 0 ;;
    --)              shift; EXTRA_ARGS+=("$@"); break ;;
    *)               die "unknown option '$1' (see --help)" ;;
  esac
done

case "${ZLIB_NG,,}" in
  ""|auto|on|off) ZLIB_NG="${ZLIB_NG^^}" ;;
  *) die "--zlib-ng must be auto, on or off (got '$ZLIB_NG')" ;;
esac

case "$PROFILE" in
  release|debug) ;;
  Release) PROFILE=release ;;
  Debug)   PROFILE=debug ;;
  *) die "--profile must be 'release' or 'debug' (got '$PROFILE')" ;;
esac

# --------------------------------------------------------------------------
# Tool checks
# --------------------------------------------------------------------------
command -v cmake >/dev/null 2>&1 || die "cmake not found (need >= 3.21)"
CMAKE_VERSION="$(cmake --version | head -n1 | sed -E 's/[^0-9]*([0-9]+\.[0-9]+(\.[0-9]+)?).*/\1/')"
version_ge() { [[ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" == "$2" ]]; }
version_ge "$CMAKE_VERSION" "3.21" || die "cmake $CMAKE_VERSION is too old, 3.21 or newer is required"

if [[ -z "$GENERATOR" ]]; then
  if command -v ninja >/dev/null 2>&1 || command -v ninja-build >/dev/null 2>&1; then
    GENERATOR="Ninja"
  else
    GENERATOR="Unix Makefiles"
    note "ninja not found, falling back to Unix Makefiles"
  fi
fi

if [[ -z "$JOBS" ]]; then
  if command -v nproc >/dev/null 2>&1; then JOBS="$(nproc)"
  elif command -v getconf >/dev/null 2>&1; then JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"
  else JOBS=1; fi
fi

# --------------------------------------------------------------------------
# Host detection
# --------------------------------------------------------------------------
HOST_MACHINE="$(uname -m 2>/dev/null || echo unknown)"
CPU_FLAGS=""
if [[ -r /proc/cpuinfo ]]; then
  # x86: "flags", arm: "Features"; take the first CPU's line.
  CPU_FLAGS="$(awk -F: '/^(flags|Features)[[:space:]]*:/ { print $2; exit }' /proc/cpuinfo 2>/dev/null || true)"
fi
has_cpu_flags() {
  local f
  for f in "$@"; do
    [[ " $CPU_FLAGS " == *" $f "* ]] || return 1
  done
  return 0
}

host_arch_family() {
  case "$HOST_MACHINE" in
    x86_64|amd64)            echo x86-64 ;;
    i386|i486|i586|i686)     echo x86 ;;
    aarch64|arm64)           echo arm64 ;;
    armv7*|armv8l|armhf|arm) echo arm ;;
    riscv64)                 echo riscv ;;
    e2k)                     echo e2k ;;
    *)                       echo unknown ;;
  esac
}

detect_best_arch() {
  local family
  family="$(host_arch_family)"
  case "$family" in
    x86-64)
      if has_cpu_flags avx512f avx512bw avx512cd avx512dq avx512vl; then
        echo x86-64-v4
      elif has_cpu_flags avx2 bmi1 bmi2 fma movbe; then
        echo x86-64-v3
      else
        echo x86-64
      fi ;;
    unknown)
      warn "unknown machine type '$HOST_MACHINE'; building with the compiler defaults"
      echo x86-64 ;;   # the preset only sets ARCHIMEDES_TARGET_ARCH; cmake will complain if it does not fit
    *) echo "$family" ;;
  esac
}

simd_level_description() {
  case "$1" in
    x86)       echo "i686 baseline (no SSE requirement)" ;;
    x86-64)    echo "SSE2 (x86-64 psABI baseline)" ;;
    x86-64-v3) echo "AVX2 + BMI1/2 + FMA + MOVBE + F16C (x86-64-v3)" ;;
    x86-64-v4) echo "AVX-512 F/BW/CD/DQ/VL (x86-64-v4)" ;;
    arm)       echo "NEON (VFPv4, hard-float ABI)" ;;
    arm64)     echo "ASIMD/NEON (ARMv8-A baseline)" ;;
    riscv)     echo "rv64gc (IMAFDC), lp64d" ;;
    e2k)       echo "Elbrus VLIW (${E2K_CPU:-elbrus-v6}, with fallback)" ;;
    *)         echo "-" ;;
  esac
}

AUTO_DETECTED=0
if [[ "$ARCH" == "auto" ]]; then
  ARCH="$(detect_best_arch)"
  AUTO_DETECTED=1
fi
case "$ARCH" in
  x86|x86-64|x86-64-v3|x86-64-v4|arm|arm64|riscv|e2k) ;;
  x86_64|amd64) ARCH=x86-64 ;;
  aarch64)      ARCH=arm64 ;;
  riscv64)      ARCH=riscv ;;
  *) die "unknown --arch '$ARCH' (auto, x86, x86-64, x86-64-v3, x86-64-v4, arm, arm64, riscv, e2k)" ;;
esac

# Warn when the explicit choice cannot run here (still allowed: cross builds,
# or building a v4 binary for another machine).
HOST_FAMILY="$(host_arch_family)"
case "$ARCH" in
  x86-64-v3) [[ "$HOST_FAMILY" != x86-64 ]] || has_cpu_flags avx2 bmi1 bmi2 fma movbe || warn "this CPU lacks AVX2/BMI/FMA: an x86-64-v3 binary will not run on it" ;;
  x86-64-v4) [[ "$HOST_FAMILY" != x86-64 ]] || has_cpu_flags avx512f avx512bw avx512cd avx512dq avx512vl || warn "this CPU lacks AVX-512: an x86-64-v4 binary will not run on it" ;;
esac
IS_CROSS=0
case "$ARCH" in
  arm|arm64|riscv|e2k) [[ "$HOST_FAMILY" == "$ARCH" ]] || IS_CROSS=1 ;;
  x86) [[ "$HOST_FAMILY" == x86 || "$HOST_FAMILY" == x86-64 ]] || IS_CROSS=1 ;;
  *)   [[ "$HOST_FAMILY" == x86-64 || "$HOST_FAMILY" == unknown ]] || IS_CROSS=1 ;;
esac
if [[ $IS_CROSS -eq 1 && -z "$SYSROOT_ARG" ]]; then
  warn "cross build for $ARCH without SYSROOT: pkg-config will only find GTK4/libadwaita if your distribution installs the $ARCH development packages next to the native ones (Debian multiarch). Otherwise pass --sysroot <rootfs>."
fi
if [[ $NATIVE -eq 1 && $IS_CROSS -eq 1 ]]; then
  warn "--native ignored for a cross build"
  NATIVE=0
fi
if [[ $SANITIZERS -eq 1 && "$PROFILE" != debug ]]; then
  warn "--sanitizers is meant for --profile debug; enabling it in a release build anyway"
fi

PRESET="${ARCH}-${PROFILE}"
if [[ -z "$BUILD_DIR" ]]; then
  BUILD_DIR="${ROOT_DIR}/build/${PRESET}"
fi

# --------------------------------------------------------------------------
# Compiler description (for the summary)
# --------------------------------------------------------------------------
CC_DESC="(cmake default)"
CC_BIN="${CC_ARG:-}"
if [[ -z "$CC_BIN" ]]; then
  for cand in cc gcc clang lcc; do
    if command -v "$cand" >/dev/null 2>&1; then CC_BIN="$cand"; break; fi
  done
fi
if [[ -n "$CC_BIN" ]] && command -v "${CC_BIN%% *}" >/dev/null 2>&1; then
  CC_DESC="$("${CC_BIN%% *}" --version 2>/dev/null | head -n1 || echo "$CC_BIN")"
fi

# --------------------------------------------------------------------------
# Configure
# --------------------------------------------------------------------------
cd "$ROOT_DIR"

if [[ $CLEAN -eq 1 && -d "$BUILD_DIR" ]]; then
  info "Cleaning $BUILD_DIR"
  rm -rf -- "$BUILD_DIR"
fi

CMAKE_ARGS=(--preset "$PRESET" -G "$GENERATOR" -B "$BUILD_DIR")
[[ -n "$PREFIX" ]]      && CMAKE_ARGS+=("-DCMAKE_INSTALL_PREFIX=${PREFIX}")
[[ $NATIVE -eq 1 ]]     && CMAKE_ARGS+=(-DENABLE_NATIVE_OPT=ON)
[[ $SANITIZERS -eq 1 ]] && CMAKE_ARGS+=(-DENABLE_SANITIZERS=ON)
[[ $FAST_MATH -eq 1 ]]  && CMAKE_ARGS+=(-DENABLE_FAST_MATH=ON)
[[ $LTO -eq 0 ]]        && CMAKE_ARGS+=(-DENABLE_LTO=OFF)
[[ -n "$ZLIB_NG" ]]     && CMAKE_ARGS+=("-DUSE_ZLIB_NG=${ZLIB_NG}")
[[ -n "$E2K_CPU" ]]     && CMAKE_ARGS+=("-DARCHIMEDES_E2K_CPU=${E2K_CPU}")
[[ $VERBOSE -eq 1 ]]    && CMAKE_ARGS+=(-DCMAKE_VERBOSE_MAKEFILE=ON)
CMAKE_ARGS+=(${EXTRA_DEFS[@]+"${EXTRA_DEFS[@]}"} ${EXTRA_ARGS[@]+"${EXTRA_ARGS[@]}"})

# Toolchain files read these from the environment.
[[ -n "$SYSROOT_ARG" ]] && export SYSROOT="$SYSROOT_ARG"
[[ -n "$CC_ARG" ]]      && export CC="$CC_ARG"

info "Configuring preset ${C_CYAN}${PRESET}${C_RESET} → ${BUILD_DIR#"$ROOT_DIR"/}"
note "cmake ${CMAKE_ARGS[*]}"
cmake "${CMAKE_ARGS[@]}"

# Pull the facts CMake established (LTO support, compiler, arch flags).
cache_get() { sed -n -E "s/^$1(:[A-Z]+)?=(.*)$/\2/p" "$BUILD_DIR/CMakeCache.txt" | head -n1; }
LTO_STATE="$(cache_get ARCHIMEDES_LTO_ENABLED)"; LTO_STATE="${LTO_STATE:-OFF}"
SAN_STATE="$(cache_get ARCHIMEDES_SANITIZERS_ENABLED)"; SAN_STATE="${SAN_STATE:-OFF}"
NATIVE_STATE="$(cache_get ARCHIMEDES_NATIVE_ENABLED)"; NATIVE_STATE="${NATIVE_STATE:-OFF}"
ZLIB_NG_STATE="$(cache_get ARCHIMEDES_ZLIB_NG_STATUS)"; ZLIB_NG_STATE="${ZLIB_NG_STATE:-unknown}"
LZMA_MT_STATE="$(cache_get ARCHIMEDES_LZMA_MT_STATUS)"; LZMA_MT_STATE="${LZMA_MT_STATE:-unknown}"
ARCH_FLAGS="$(cache_get ARCHIMEDES_ARCH_FLAGS | tr ';' ' ')"
CC_PATH="$(cache_get CMAKE_C_COMPILER)"
INSTALL_PREFIX="$(cache_get CMAKE_INSTALL_PREFIX)"
if [[ -n "$CC_PATH" ]]; then
  CC_DESC="$("$CC_PATH" --version 2>/dev/null | head -n1 || echo "$CC_PATH")"
fi

# --------------------------------------------------------------------------
# Summary (before compiling, so a wrong choice is visible immediately)
# --------------------------------------------------------------------------
echo
printf '%s%s%s\n' "$C_BOLD" "Archimedes build configuration" "$C_RESET"
printf '  %-18s %s\n' "Host:"         "$HOST_MACHINE ($(host_arch_family))"
if [[ $AUTO_DETECTED -eq 1 ]]; then
  printf '  %-18s %s %s\n' "Target arch:" "$ARCH" "${C_DIM}(auto-detected from /proc/cpuinfo)${C_RESET}"
else
  printf '  %-18s %s\n' "Target arch:" "$ARCH"
fi
printf '  %-18s %s\n' "SIMD level:"   "$(simd_level_description "$ARCH")"
printf '  %-18s %s\n' "Arch flags:"   "${ARCH_FLAGS:-(compiler default)}"
printf '  %-18s %s\n' "Compiler:"     "$CC_DESC"
printf '  %-18s %s\n' "Profile:"      "$PROFILE"
printf '  %-18s %s\n' "LTO:"          "$LTO_STATE"
printf '  %-18s %s\n' "Native tuning:" "$NATIVE_STATE"
printf '  %-18s %s\n' "Sanitizers:"   "$SAN_STATE"
printf '  %-18s %s\n' "zlib-ng:"      "$ZLIB_NG_STATE"
printf '  %-18s %s\n' "xz threads:"   "$LZMA_MT_STATE"
printf '  %-18s %s\n' "Cross build:"  "$([[ $IS_CROSS -eq 1 ]] && echo "yes (SYSROOT=${SYSROOT_ARG:-<none>})" || echo no)"
printf '  %-18s %s\n' "Generator:"    "$GENERATOR"
printf '  %-18s %s\n' "Jobs:"         "$JOBS"
printf '  %-18s %s\n' "Build dir:"    "${BUILD_DIR#"$ROOT_DIR"/}"
printf '  %-18s %s\n' "Install prefix:" "$INSTALL_PREFIX"
echo

if [[ $CONFIGURE_ONLY -eq 1 ]]; then
  info "Configure only: done"
  exit 0
fi

# --------------------------------------------------------------------------
# Build
# --------------------------------------------------------------------------
info "Building (${JOBS} jobs)"
BUILD_ARGS=(--build "$BUILD_DIR" --parallel "$JOBS")
[[ $VERBOSE -eq 1 ]] && BUILD_ARGS+=(--verbose)
cmake "${BUILD_ARGS[@]}"

# --------------------------------------------------------------------------
# Test
# --------------------------------------------------------------------------
if [[ $RUN_TESTS -eq 1 ]]; then
  if [[ $IS_CROSS -eq 1 ]]; then
    warn "cross build: test binaries are for $ARCH and cannot run here, skipping ctest"
  else
    info "Running tests"
    ctest --test-dir "$BUILD_DIR" --output-on-failure --parallel "$JOBS"
  fi
fi

info "Done: ${BUILD_DIR#"$ROOT_DIR"/}/src/archimedes"
note "Install with: scripts/install.sh --arch ${ARCH}   or   cmake --install ${BUILD_DIR#"$ROOT_DIR"/} --prefix <dir>"
