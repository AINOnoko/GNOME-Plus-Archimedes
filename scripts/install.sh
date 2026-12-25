#!/usr/bin/env bash
# scripts/install.sh — build Archimedes in release mode and install it.
#
#   ./scripts/install.sh                     # → ~/.local  (no root needed)
#   sudo ./scripts/install.sh --system       # → /usr/local
#   ./scripts/install.sh --prefix /opt/archimedes
#   ./scripts/install.sh --uninstall         # remove what a previous run installed
#
# Steps: scripts/build.sh (release, auto arch) → ctest → cmake --install →
# glib-compile-schemas / gtk4-update-icon-cache / update-desktop-database.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

if [[ -t 1 && -z "${NO_COLOR:-}" ]]; then
  C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'; C_GREEN=$'\033[32m'; C_YELLOW=$'\033[33m'
  C_RED=$'\033[31m'; C_RESET=$'\033[0m'
else
  C_BOLD=''; C_DIM=''; C_GREEN=''; C_YELLOW=''; C_RED=''; C_RESET=''
fi
info()  { printf '%s==>%s %s\n' "${C_GREEN}${C_BOLD}" "${C_RESET}" "$*"; }
note()  { printf '%s   %s%s\n' "${C_DIM}" "$*" "${C_RESET}"; }
warn()  { printf '%swarning:%s %s\n' "${C_YELLOW}${C_BOLD}" "${C_RESET}" "$*" >&2; }
die()   { printf '%serror:%s %s\n' "${C_RED}${C_BOLD}" "${C_RESET}" "$*" >&2; exit 1; }

usage() {
  cat <<EOF
${C_BOLD}Usage:${C_RESET} scripts/install.sh [options] [-- <extra build.sh args>]

  --prefix <dir>     Install prefix. Default: /usr/local when running as
                     root or with --system, otherwise \$HOME/.local
  --system           Shorthand for --prefix /usr/local
  --arch <name>      Forwarded to build.sh (auto | x86 | x86-64 | x86-64-v3 |
                     x86-64-v4 | arm | arm64 | riscv | e2k)
  --native           Forwarded to build.sh (-march=native)
  --profile <p>      release (default) | debug
  --jobs <n>         Forwarded to build.sh
  --skip-tests       Do not run ctest before installing
  --skip-build       Only install an already built tree (build/<preset>)
  --no-post-install  Skip schema/icon/desktop cache updates
  --destdir <dir>    Staged install (packaging); post-install hooks are skipped
  --uninstall        Remove the files listed in build/<preset>/install_manifest.txt
  --dry-run          Print what would be done
  -h, --help         This help

Anything after "--" is passed to scripts/build.sh unchanged
(e.g. -- --sanitizers, -- --sysroot /srv/rootfs).
EOF
}

PREFIX=""
SYSTEM=0
ARCH="auto"
PROFILE="release"
NATIVE=0
JOBS=""
SKIP_TESTS=0
SKIP_BUILD=0
POST_INSTALL=1
DESTDIR_ARG="${DESTDIR:-}"
UNINSTALL=0
DRY_RUN=0
BUILD_EXTRA=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --prefix)      PREFIX="${2:?--prefix needs a value}"; shift 2 ;;
    --prefix=*)    PREFIX="${1#*=}"; shift ;;
    --system)      SYSTEM=1; shift ;;
    --arch)        ARCH="${2:?--arch needs a value}"; shift 2 ;;
    --arch=*)      ARCH="${1#*=}"; shift ;;
    --profile)     PROFILE="${2:?--profile needs a value}"; shift 2 ;;
    --profile=*)   PROFILE="${1#*=}"; shift ;;
    --native)      NATIVE=1; shift ;;
    --jobs|-j)     JOBS="${2:?--jobs needs a value}"; shift 2 ;;
    --jobs=*)      JOBS="${1#*=}"; shift ;;
    --skip-tests)  SKIP_TESTS=1; shift ;;
    --skip-build)  SKIP_BUILD=1; shift ;;
    --no-post-install) POST_INSTALL=0; shift ;;
    --destdir)     DESTDIR_ARG="${2:?--destdir needs a value}"; shift 2 ;;
    --destdir=*)   DESTDIR_ARG="${1#*=}"; shift ;;
    --uninstall)   UNINSTALL=1; shift ;;
    --dry-run)     DRY_RUN=1; shift ;;
    -h|--help)     usage; exit 0 ;;
    --)            shift; BUILD_EXTRA+=("$@"); break ;;
    *)             die "unknown option '$1' (see --help)" ;;
  esac
done

run() {
  if [[ $DRY_RUN -eq 1 ]]; then
    printf '%s+ %s%s\n' "$C_DIM" "$*" "$C_RESET"
  else
    "$@"
  fi
}

# --------------------------------------------------------------------------
# Prefix
# --------------------------------------------------------------------------
USER_INSTALL=0
if [[ -z "$PREFIX" ]]; then
  if [[ $SYSTEM -eq 1 || ${EUID:-$(id -u)} -eq 0 ]]; then
    PREFIX="/usr/local"
  else
    PREFIX="${HOME}/.local"
    USER_INSTALL=1
  fi
fi
case "$PREFIX" in
  /*) ;;
  *)  PREFIX="$(pwd)/${PREFIX}" ;;
esac
# Normalise once so the manifest and messages agree.
PREFIX="${PREFIX%/}"

# --------------------------------------------------------------------------
# Build directory (same rule as build.sh: build/<arch>-<profile>)
# --------------------------------------------------------------------------
BUILD_ARGS=(--profile "$PROFILE" --arch "$ARCH" --prefix "$PREFIX")
[[ $NATIVE -eq 1 ]] && BUILD_ARGS+=(--native)
[[ -n "$JOBS" ]]    && BUILD_ARGS+=(--jobs "$JOBS")
BUILD_ARGS+=(${BUILD_EXTRA[@]+"${BUILD_EXTRA[@]}"})

if [[ $SKIP_TESTS -eq 0 && $UNINSTALL -eq 0 ]]; then
  BUILD_ARGS+=(--test)
fi

resolve_build_dir() {
  # Ask build.sh (configure-only) which preset it resolved; cheap because
  # CMake re-configures incrementally. Fall back to parsing its summary.
  local out
  if ! out="$("${SCRIPT_DIR}/build.sh" "${BUILD_ARGS[@]}" --configure-only 2>&1)"; then
    printf '%s\n' "$out" >&2
    die "configure failed"
  fi
  printf '%s\n' "$out" | sed -n -E 's/^[[:space:]]*Build dir:[[:space:]]+(.*)$/\1/p' | head -n1
}

# --------------------------------------------------------------------------
# Uninstall
# --------------------------------------------------------------------------
if [[ $UNINSTALL -eq 1 ]]; then
  info "Uninstalling Archimedes from $PREFIX"
  shopt -s nullglob
  manifests=("${ROOT_DIR}"/build/*/install_manifest.txt)
  shopt -u nullglob
  if [[ ${#manifests[@]} -eq 0 ]]; then
    die "no install_manifest.txt found under build/ — nothing was installed from this tree"
  fi
  removed=0
  for m in "${manifests[@]}"; do
    while IFS= read -r f; do
      [[ -z "$f" ]] && continue
      # Only touch files under the requested prefix.
      case "$f" in
        "$PREFIX"/*) ;;
        *) continue ;;
      esac
      target="${DESTDIR_ARG}${f}"
      if [[ -e "$target" || -L "$target" ]]; then
        note "rm $target"
        run rm -f -- "$target"
        removed=$((removed + 1))
      fi
    done < "$m"
  done
  # Prune empty dirs we created (only the project-specific ones).
  for d in "share/archimedes" "share/locale/*/LC_MESSAGES" "share/icons/hicolor/*/apps"; do
    # shellcheck disable=SC2086
    for p in "${DESTDIR_ARG}${PREFIX}"/$d; do
      if [[ -d "$p" && -z "$(ls -A "$p" 2>/dev/null)" ]]; then
        run rmdir -- "$p" 2>/dev/null || true
      fi
    done
  done
  if [[ $POST_INSTALL -eq 1 && -z "$DESTDIR_ARG" && $removed -gt 0 ]]; then
    if command -v glib-compile-schemas >/dev/null 2>&1 && [[ -d "$PREFIX/share/glib-2.0/schemas" ]]; then
      run glib-compile-schemas "$PREFIX/share/glib-2.0/schemas" || true
    fi
    if command -v update-desktop-database >/dev/null 2>&1 && [[ -d "$PREFIX/share/applications" ]]; then
      run update-desktop-database -q "$PREFIX/share/applications" || true
    fi
  fi
  info "Removed $removed file(s)"
  exit 0
fi

# --------------------------------------------------------------------------
# Build (+ tests)
# --------------------------------------------------------------------------
if [[ $SKIP_BUILD -eq 1 ]]; then
  BUILD_DIR="$(resolve_build_dir)"
  [[ -n "$BUILD_DIR" ]] || die "could not determine the build directory"
  [[ -d "$BUILD_DIR" ]] || die "$BUILD_DIR does not exist; run without --skip-build"
else
  info "Building release (arch=$ARCH)"
  if [[ $DRY_RUN -eq 1 ]]; then
    note "scripts/build.sh ${BUILD_ARGS[*]}"
    BUILD_DIR="$(resolve_build_dir)"
  else
    "${SCRIPT_DIR}/build.sh" "${BUILD_ARGS[@]}"
    BUILD_DIR="$(resolve_build_dir)"
  fi
fi
case "$BUILD_DIR" in
  /*) ;;
  *)  BUILD_DIR="${ROOT_DIR}/${BUILD_DIR}" ;;
esac

# --------------------------------------------------------------------------
# Install
# --------------------------------------------------------------------------
if [[ -n "$DESTDIR_ARG" ]]; then
  info "Installing to DESTDIR=$DESTDIR_ARG prefix=$PREFIX"
  export DESTDIR="$DESTDIR_ARG"
  POST_INSTALL=0
else
  info "Installing to $PREFIX"
  unset DESTDIR
  if [[ ! -w "$PREFIX" && -e "$PREFIX" ]] || [[ ! -e "$PREFIX" && ! -w "$(dirname "$PREFIX")" ]]; then
    die "$PREFIX is not writable; re-run with sudo (system install) or choose --prefix \$HOME/.local"
  fi
fi

# CMake's own post-install step (install(CODE) in GnomeHelpers) also runs
# the cache updates; the explicit calls below are for people who install
# a tree built with another prefix or a stale manifest.
run cmake --install "$BUILD_DIR" --prefix "$PREFIX"

if [[ $POST_INSTALL -eq 1 ]]; then
  info "Updating desktop caches"
  if command -v glib-compile-schemas >/dev/null 2>&1; then
    run glib-compile-schemas "$PREFIX/share/glib-2.0/schemas" || warn "glib-compile-schemas failed (non-fatal)"
  else
    note "glib-compile-schemas not found — GSettings will not see the schema until it is compiled"
  fi
  if command -v gtk4-update-icon-cache >/dev/null 2>&1; then
    run gtk4-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" || warn "gtk4-update-icon-cache failed (non-fatal)"
  elif command -v gtk-update-icon-cache >/dev/null 2>&1; then
    run gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" || warn "gtk-update-icon-cache failed (non-fatal)"
  else
    note "gtk4-update-icon-cache not found — skipping icon cache"
  fi
  if command -v update-desktop-database >/dev/null 2>&1; then
    run update-desktop-database -q "$PREFIX/share/applications" || warn "update-desktop-database failed (non-fatal)"
  else
    note "update-desktop-database not found — skipping desktop database"
  fi
fi

# --------------------------------------------------------------------------
# Done
# --------------------------------------------------------------------------
echo
info "Archimedes installed to $PREFIX"
note "binary:   $PREFIX/bin/archimedes"
note "desktop:  $PREFIX/share/applications/org.gnome.Archimedes.desktop"
note "manifest: ${BUILD_DIR#"$ROOT_DIR"/}/install_manifest.txt  (scripts/install.sh --uninstall --prefix $PREFIX)"

if [[ $USER_INSTALL -eq 1 ]]; then
  case ":${PATH}:" in
    *":${PREFIX}/bin:"*) ;;
    *)
      echo
      warn "$PREFIX/bin is not in your PATH. Add this to ~/.bashrc or ~/.profile:"
      # shellcheck disable=SC2016  # literal $PATH is intended: it is a snippet for the user's shell rc
      printf '    export PATH="%s/bin:$PATH"\n' "$PREFIX"
      ;;
  esac
  case ":${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:" in
    *":${PREFIX}/share:"*) ;;
    *)
      note "GNOME Shell only lists the launcher once \$XDG_DATA_DIRS contains $PREFIX/share (most desktops add it by default; log out/in if the icon is missing)."
      ;;
  esac
fi
