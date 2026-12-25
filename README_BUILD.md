# Building Archimedes with CMake

Archimedes can be built either with **Meson** (`meson setup build && ninja -C build`,
the historical way, still fully supported) or with **CMake ≥ 3.21 + Ninja**,
described here. Both produce the same binary, the same data files and the same
installation layout. The CMake build adds per-architecture presets, Cargo-style
`debug`/`release` profiles and two convenience scripts.

```
scripts/build.sh                  # release build for this machine → build/<preset>/
scripts/build.sh --profile debug --test
scripts/install.sh                # build + test + install into ~/.local
sudo scripts/install.sh --system  # … or /usr/local
```

---

## 1. Requirements

| What | Minimum | Debian / Ubuntu package | Fedora package |
|------|---------|-------------------------|----------------|
| CMake | 3.21 | `cmake` | `cmake` |
| Ninja (recommended) or GNU Make | any | `ninja-build` | `ninja-build` |
| C compiler | GCC 10 / Clang 12 / MCST lcc 1.26 | `gcc` | `gcc` |
| pkg-config | 0.29 | `pkgconf` | `pkgconf-pkg-config` |
| GTK | 4.12 | `libgtk-4-dev` | `gtk4-devel` |
| libadwaita | 1.5 | `libadwaita-1-dev` | `libadwaita-devel` |
| GLib / GIO / GObject | 2.76 | (pulled in by GTK) | `glib2-devel` |
| libarchive | 3.6 | `libarchive-dev` | `libarchive-devel` |
| zlib | 1.2.11 | `zlib1g-dev` | `zlib-devel` |
| optional: liblzma | 5.8.1 (threaded .xz decoding, see below) | `liblzma-dev` | `xz-devel` |
| glib-compile-resources, glib-compile-schemas | — | `libglib2.0-dev-bin` | `glib2-devel` |
| gettext (`msgfmt`, `xgettext`) | 0.19.8 | `gettext` | `gettext` |
| optional: `desktop-file-validate`, `appstreamcli` | — | `desktop-file-utils`, `appstream` | same |

The `scripts/build.sh` summary shows which compiler and features were picked.

## 2. The scripts

### `scripts/build.sh`

Configures, builds and (optionally) tests one preset. With no arguments it
behaves like `cargo build --release` for the machine it runs on:

* `--arch auto` (default) looks at `uname -m` and `/proc/cpuinfo`:
  on x86-64 it picks `x86-64-v4` when the CPU has AVX-512 F/BW/CD/DQ/VL,
  `x86-64-v3` with AVX2+BMI1+BMI2+FMA+MOVBE, otherwise the portable baseline;
  on ARM / RISC-V / Elbrus the matching architecture.
* Ninja is used when installed, otherwise Unix Makefiles; `-j` defaults to `nproc`.
* Prints a configuration summary (host, target arch, SIMD level, compiler,
  profile, LTO, sanitizers, jobs, install prefix) before compiling.

```
scripts/build.sh [--arch auto|x86|x86-64|x86-64-v3|x86-64-v4|arm|arm64|riscv|e2k]
                 [--profile release|debug] [--native] [--sanitizers] [--fast-math]
                 [--no-lto] [--zlib-ng auto|on|off] [--e2k-cpu elbrus-v5]
                 [--sysroot DIR] [--cc COMPILER]
                 [--generator Ninja|"Unix Makefiles"] [--jobs N] [--prefix DIR]
                 [--clean] [--configure-only] [--test] [--verbose]
                 [-D VAR=VALUE ...] [-- extra cmake args]
```

Typical invocations:

```bash
scripts/build.sh                                 # release, best arch for this CPU
scripts/build.sh --profile debug --test          # debug + ctest
scripts/build.sh --profile debug --sanitizers --test   # ASan + UBSan
scripts/build.sh --arch x86-64 --prefix ~/.local # portable binary
scripts/build.sh --native                        # -march=native, this CPU only
scripts/build.sh --clean --arch x86-64-v3 --test
```

### `scripts/install.sh`

`build.sh` (release, auto arch) → `ctest` → `cmake --install` → desktop cache
updates. Options `--arch`, `--native`, `--jobs`, `--profile` are forwarded to
`build.sh`; anything after `--` too.

* Prefix: `/usr/local` when run as root or with `--system`, otherwise
  `$HOME/.local` (prints a hint if `~/.local/bin` is not in `PATH`).
  `--prefix DIR` overrides both.
* `--skip-tests` skips ctest, `--skip-build` installs an existing tree,
  `--destdir DIR` stages for packaging (post-install hooks are skipped).
* After installing it runs `glib-compile-schemas`, `gtk4-update-icon-cache`
  (or `gtk-update-icon-cache`) and `update-desktop-database` when they exist;
  missing tools are reported, never fatal.
* `--uninstall [--prefix DIR]` removes everything listed in
  `build/*/install_manifest.txt` under that prefix. The CMake tree also has an
  `uninstall` target: `cmake --build build/<preset> --target uninstall`.

## 3. Presets (`CMakePresets.json`)

Every configure preset has a build and a test preset with the same name, and
every preset writes to **`build/<preset-name>/`**.

| Configure preset | Toolchain | Flags |
|------------------|-----------|-------|
| `x86-debug` / `x86-release` | `cmake/toolchains/x86-linux.cmake` | `-m32 -march=i686 -mtune=generic` |
| `x86-64-debug` / `x86-64-release` | native | `-march=x86-64 -mtune=generic` |
| `x86-64-v3-debug` / `x86-64-v3-release` | native | `-march=x86-64-v3` |
| `x86-64-v4-debug` / `x86-64-v4-release` | native | `-march=x86-64-v4` |
| `arm-debug` / `arm-release` | `arm-linux.cmake` | `-march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb` |
| `arm64-debug` / `arm64-release` | `arm64-linux.cmake` | `-march=armv8-a` |
| `riscv-debug` / `riscv-release` | `riscv64-linux.cmake` | `-march=rv64gc -mabi=lp64d` |
| `e2k-debug` / `e2k-release` | `e2k-linux.cmake` | `-march=${ARCHIMEDES_E2K_CPU}` (default `elbrus-v6`, falls back to v5 → v4 → v3 → v2 → compiler default) |
| `default` / `debug` / `sanitize` | native | compiler's own architecture |
| `native-release` / `native-debug` | native | `-march=native -mtune=native` |

Each architecture flag is probed with `CheckCCompilerFlag`; a flag the
compiler rejects is dropped with a warning, never passed blindly.

```bash
cmake --preset x86-64-v3-release
cmake --build --preset x86-64-v3-release
ctest  --preset x86-64-v3-release
cmake --install build/x86-64-v3-release --prefix ~/.local
```

Target macros available to the sources (defined by `project_arch_options`,
cumulative: a v4 build also has `ARCH_X86_64_V3`, `ARCH_X86_64`, `ARCH_X86`):
`ARCH_X86` / `ARCH_X86_32`, `ARCH_X86_64`, `ARCH_X86_64_V3`, `ARCH_X86_64_V4`,
`ARCH_ARM` / `ARCH_ARM32`, `ARCH_ARM64` / `ARCH_AARCH64`, `ARCH_RISCV` / `ARCH_RISCV64`,
`ARCH_E2K` / `ARCH_ELBRUS` (+ `ARCH_E2K_CPU="elbrus-v6"`), `ARCH_GENERIC`, and
`ARCHIMEDES_TARGET_ARCH="<arch>"`.

### Profiles

| | `*-release` (`CMAKE_BUILD_TYPE=Release`) | `*-debug` (`Debug`) |
|-|-------------------------------------------|---------------------|
| Optimisation | `-O3 -DNDEBUG` | `-O0 -g3` (`-DARCHIMEDES_DEBUG_OPT=g` for `-Og`) |
| LTO | `CheckIPOSupported` → `INTERPROCEDURAL_OPTIMIZATION` (`ENABLE_LTO`, default ON) | off |
| Dead code | `-ffunction-sections -fdata-sections -Wl,--gc-sections` (`ENABLE_GC_SECTIONS`) | off |
| Hardening | `-fstack-protector-strong`, `_FORTIFY_SOURCE=2`, `-fcf-protection` (x86), RELRO, PIE (`ENABLE_HARDENING`) | off |
| Warnings | `-Wall -Wextra` + a small lcc-safe set | same |
| Sanitizers | — | `ENABLE_SANITIZERS=ON` → ASan + UBSan |
| Extras | `ENABLE_NATIVE_OPT` (`-march=native`), `ENABLE_FAST_MATH` (default **OFF**) | |

### zlib-ng (`USE_ZLIB_NG`, default `AUTO`)

Apart from the ZIP editor (raw deflate and CRC-32 for appended files)
Archimedes does not call zlib itself, libarchive does — through the
classic zlib ABI. [zlib-ng](https://github.com/zlib-ng/zlib-ng) built in *compat*
mode exports that ABI with SIMD inflate (SSE4.2/AVX2/AVX-512, NEON, RVV),
so linking it **ahead of libarchive** makes the dynamic linker bind
libarchive's `inflate()` to zlib-ng: +40–60 % on DEFLATE-heavy archives
(ZIP, tar.gz, deflate 7z) without a single line of C changed.

| `USE_ZLIB_NG` | behaviour |
|---------------|-----------|
| `AUTO` (default) | use zlib-ng when found, otherwise the system zlib, status in the summary |
| `ON` | required — `FATAL_ERROR` when not found |
| `OFF` | never |

"Found" means a pkg-config module `zlib-ng-compat`, or a `zlib` whose
`zlib.h` defines `ZLIBNG_VERSION` (Fedora ≥ 40, Arch `zlib-ng-compat`,
openSUSE — there the system zlib already *is* zlib-ng). The plain
`zlib-ng.pc` with `zng_*` symbols cannot be interposed and is ignored.

```bash
scripts/build.sh --zlib-ng on            # fail if zlib-ng is missing
cmake --preset x86-64-v3-release -DUSE_ZLIB_NG=OFF

# from source, into ~/.local, then build against it:
cmake -S zlib-ng -B zlib-ng/build -DZLIB_COMPAT=ON -DZLIB_ENABLE_TESTS=OFF \
      -DCMAKE_INSTALL_PREFIX=$HOME/.local && cmake --build zlib-ng/build --target install
PKG_CONFIG_PATH=$HOME/.local/lib/pkgconfig scripts/build.sh --zlib-ng on
```

The library is linked with `--no-as-needed` (the app references no zlib
symbol directly) and an install RPATH is kept when it sits outside the
system directories.

Other cache options: `ENABLE_WERROR`, `ENABLE_NLS`, `ARCHIMEDES_POST_INSTALL`,
`ARCHIMEDES_VALIDATE_DESKTOP`, `ARCHIMEDES_VALIDATE_APPSTREAM`,
`ARCHIMEDES_METAINFO_DIR` (default `share/appdata`, as in meson; the modern
location is `share/metainfo`), `BUILD_TESTING`.

### Extraction threads (`ARCHIMEDES_EXTRACT_THREADS`)

ZIP and non-solid 7z archives are extracted by a pool of worker
threads (one per CPU, at most one per file) once an archive has at
least 8 regular files and 4 MiB of data; solid 7z, tar and every other
format keep the single-threaded path. The environment variable
`ARCHIMEDES_EXTRACT_THREADS` overrides the decision: `1` forces the
sequential path, `N` forces a pool of N workers, unset or `0` is
automatic. `G_MESSAGES_DEBUG=all` prints the decision. A small timing
harness is available as `cmake --build <dir> --target bench-extract`
(`tests/bench-extract ARCHIVE DEST [REPEAT]`).

### Threaded .xz decoding (`ENABLE_LZMA_MT`, `ARCHIMEDES_XZ_THREADS`)

`.tar.xz` / `.txz` archives (detected by extension or by the xz magic)
are decoded with liblzma's threaded decoder when the stream has at
least two blocks (`xz -T0` writes such files); libarchive then only
parses the tar. This needs liblzma **>= 5.8.1** — the threaded decoder
of older releases has CVE-2025-31115 — so CMake defines `HAVE_LZMA_MT`
only when that version is found; otherwise, or with
`-DENABLE_LZMA_MT=OFF`, xz goes through libarchive's single-threaded
decoder as before. The summary line `xz threads:` shows the outcome.
`ARCHIMEDES_XZ_THREADS` overrides the runtime decision: `1` forces
libarchive, `N` forces N decoder threads, unset or `0` is automatic
(block count, `MIN(CPUs, 32)` threads, memory limit of a quarter of RAM).

### In-place ZIP editing (`ARCHIMEDES_ZIP_FASTPATH`)

Adding, deleting and renaming entries of a ZIP archive is done without
recompressing anything (`src/fr-zip-edit.c`): new files are appended
over the old central directory, deletions and renames copy the
compressed payloads verbatim into a temp file in the same directory
followed by an atomic rename. Archives the editor does not fully
understand (encrypted, multi-disk, self-extracting stubs, damaged
end records) and any archive with a password go through the libarchive
rewrite as before, as does any failure other than a cancellation.
`ARCHIMEDES_ZIP_FASTPATH=0` disables the fast path; `G_MESSAGES_DEBUG=all`
prints which path was taken. Timing harness:
`cmake --build <dir> --target bench-zip-edit`, then
`tests/bench-zip-edit add|delete|rename ARCHIVE …` (`BENCH_COPY=path`
works on a fresh copy each run).

### Tests

`ctest` runs `archive-roundtrip` (`tests/test-archive.c` against the
libarchive backend, 120 s timeout; in sanitizer builds LeakSanitizer is
on and the test must stay leak-free — `TEST_KEEP=1` keeps its temporary
directory), `cli-self-test` (`archimedes --self-test`, see below),
`gsettings-schema-valid` (`glib-compile-schemas --strict --dry-run`) and,
when `desktop-file-validate` is installed, `desktop-file-valid`. The
Meson build registers the same `archive-roundtrip` and `cli-self-test`.

Both test executables link `libarchimedes-core.a` (`src/fr-archive*`,
`fr-xz-reader`, `fr-zip-edit`, `fr-workload`, `fr-selftest`,
`fr-benchmark`) — the non-GUI half of the application, built once and
shared with the `archimedes` binary.

### Self-test and benchmark (`--self-test`, `--benchmark`, `--benchmark-json`, `Alt+B`)

The headless modes are handled in `main()` before GTK is initialised, so
they need neither a display nor a session bus:

```bash
build/<preset>/src/archimedes --self-test        # exit 0 only when every check passed
build/<preset>/src/archimedes --benchmark        # live progress on stderr, table on stdout
build/<preset>/src/archimedes --benchmark-json   # JSON report only (C locale)
```

`--self-test` creates `archimedes-selftest-XXXXXX` under `$TMPDIR` (always
removed, also on failure or `Ctrl+C`) and checks: a deterministic data set;
ZIP create + extraction through the worker pool with SHA-256
verification; the ZIP fast path (in-place append, raw-copy delete and
rename, EOCD comment); a multi-block `.tar.xz` through the threaded
decoder (skipped when liblzma < 5.8.1); `.tar.zst`; path-traversal
protection (`../` entry and a symlink escape in a crafted ZIP); and
GCancellable (extract/append/test stop with `G_IO_ERROR_CANCELLED`
leaving the archive byte-identical). Output is one `[PASS]`/`[FAIL]`/`[SKIP]`
line per check.

`--benchmark` generates a 32 MiB data set (20 MiB prose + 12 MiB random
bytes, identical on every machine) and times, in MB/s of uncompressed
data: ZIP Deflate compress; ZIP extract with 1 thread and with the
worker pool; ZIP fast-path add and delete; tar.xz compress with all
cores (`threads=0`) and extract with 1 thread vs the threaded decoder;
tar.zst compress and extract. The header lists `ARCHIMEDES_TARGET_ARCH`,
CPU count, libarchive/zlib (with a zlib-ng marker)/liblzma versions and
the ZIP fast-path status. The **score** is the geometric mean of the
scored stages × 10, so a single fast stage cannot mask a slow one;
compare scores only between runs of the same version. The same engine
drives the **Benchmark** dialog in the application (`Alt+B`, main
menu), which adds live progress bars, a Stop button and **Copy Report**
(Markdown table on the clipboard).

In sanitizer builds (`--profile debug --sanitizers`) both
`archimedes --self-test` and an interrupted `--benchmark` are expected to
report no leaks.

### Translation maintenance

```bash
cmake --build build/<preset> --target pot        # regenerate po/archimedes.pot
cmake --build build/<preset> --target update-po  # msgmerge into po/*.po
```

## 4. Cross-compiling

Cross builds need two things: a **cross compiler** in `PATH` (or `CC=…`) and a
**sysroot** — a root file system of the target that contains the GTK4,
libadwaita and libarchive development files. The toolchain files take the
sysroot from the `SYSROOT` environment variable (or `--sysroot` of `build.sh`)
and set `CMAKE_SYSROOT`, `PKG_CONFIG_SYSROOT_DIR` and `PKG_CONFIG_LIBDIR`
accordingly, so `pkg-config` sees only the target's `.pc` files.

### Obtaining a sysroot

Debian / Ubuntu, with `debootstrap` (or `mmdebstrap`, no root needed):

```bash
sudo debootstrap --arch=arm64 --include=libgtk-4-dev,libadwaita-1-dev,libarchive-dev \
     bookworm /srv/sysroots/arm64 http://deb.debian.org/debian
# or without root:
mmdebstrap --arch=riscv64 --include=libgtk-4-dev,libadwaita-1-dev,libarchive-dev \
     --variant=minbase trixie /srv/sysroots/riscv64
```

Any other distro image (Fedora `dnf --installroot --forcearch`, a Yocto SDK
sysroot, an unpacked board image) works as long as `usr/lib/<triple>/pkgconfig`
or `usr/lib64/pkgconfig` is present.

### Examples

```bash
# AArch64
sudo apt install gcc-aarch64-linux-gnu
SYSROOT=/srv/sysroots/arm64 scripts/build.sh --arch arm64
#   or:  SYSROOT=/srv/sysroots/arm64 cmake --preset arm64-release && cmake --build --preset arm64-release

# ARMv7 hard-float (armhf)
sudo apt install gcc-arm-linux-gnueabihf
SYSROOT=/srv/sysroots/armhf scripts/build.sh --arch arm

# RISC-V 64
sudo apt install gcc-riscv64-linux-gnu
SYSROOT=/srv/sysroots/riscv64 scripts/build.sh --arch riscv

# Elbrus — native on an e2k machine (Elbrus OS / Alt Linux): lcc is the default compiler
scripts/build.sh --arch e2k                       # or simply scripts/build.sh (auto)
scripts/build.sh --arch e2k --e2k-cpu elbrus-v5   # older generation
# Elbrus — cross with an MCST kit:
CC=/opt/mcst/lcc-1.27.20.e2k-v6.5.9/bin/lcc SYSROOT=/opt/mcst/lcc-1.27.20.e2k-v6.5.9/fs \
    scripts/build.sh --arch e2k

# Debian multiarch (no separate sysroot; dev packages installed for the foreign arch)
sudo dpkg --add-architecture arm64 && sudo apt install libgtk-4-dev:arm64 libadwaita-1-dev:arm64 libarchive-dev:arm64
scripts/build.sh --arch arm64            # PKG_CONFIG_LIBDIR → /usr/lib/aarch64-linux-gnu/pkgconfig

# 32-bit x86 on an x86-64 host (multilib + i386 dev packages required)
sudo dpkg --add-architecture i386 && sudo apt install gcc-multilib libgtk-4-dev:i386 libadwaita-1-dev:i386 libarchive-dev:i386
scripts/build.sh --arch x86
```

Overrides recognised by the toolchain files: `CC`, `CROSS_TRIPLE`
(e.g. `aarch64-linux-musl`), `PKG_CONFIG`, `SYSROOT`. Tests are compiled but
`build.sh --test` skips running them for a cross build (use `qemu-user` and
`ctest --test-dir build/<preset>` by hand if you want).

## 5. Layout of a build tree

```
build/<preset>/
├── src/archimedes                 the application
├── src/fr-config.h                configured from src/fr-config.h.in
├── src/archimedes-resources.c     glib-compile-resources output
├── data/org.gnome.Archimedes.desktop        merged with po/ translations
├── data/org.gnome.Archimedes.metainfo.xml   translated when gettext has ITS rules
├── data/gschemas.compiled         for running from the tree: GSETTINGS_SCHEMA_DIR=build/<preset>/data
├── po/<lang>/LC_MESSAGES/archimedes.mo
├── src/libarchimedes-core.a       backend + self-test + benchmark (shared with tests)
├── tests/test-archive
├── compile_commands.json          for clangd / IDEs
└── install_manifest.txt           after cmake --install (used by uninstall)
```

Installed files (prefix `P`): `P/bin/archimedes`,
`P/share/applications/org.gnome.Archimedes.desktop`,
`P/share/glib-2.0/schemas/org.gnome.Archimedes.gschema.xml`,
`P/share/appdata/org.gnome.Archimedes.metainfo.xml`,
`P/share/icons/hicolor/{scalable,symbolic}/apps/org.gnome.Archimedes*.svg`,
`P/share/locale/{ar,es,fr,ru,zh_CN}/LC_MESSAGES/archimedes.mo`.

## 6. Troubleshooting

* **`Package 'gtk4' not found`** — development files missing, or (cross)
  `SYSROOT` does not point at a root with `usr/lib/<triple>/pkgconfig/gtk4.pc`.
  Run `PKG_CONFIG_SYSROOT_DIR=$SYSROOT PKG_CONFIG_LIBDIR=$SYSROOT/usr/lib/<triple>/pkgconfig pkg-config --modversion gtk4`
  to see what pkg-config sees.
* **`No cross compiler for <arch> found`** — install `gcc-<triple>` or pass `CC=`.
* **`ARCHIMEDES_TARGET_ARCH=… but the C compiler generates code for …`** —
  the preset's architecture does not match the compiler; use a cross
  compiler or another preset.
* **`The compiler cannot produce 32-bit x86 code (-m32)`** — install multilib
  (`gcc-multilib`) and the i386 development packages.
* **LTO shown as OFF in Release** — the compiler's LTO plugin is missing
  (`CheckIPOSupported` failed); the build still works, just without IPO.
* The GTK app needs a display; `ctest` only runs headless tests
  (`archive-roundtrip`, `cli-self-test` — the latter is the real binary
  in `--self-test` mode, which returns before GTK is initialised), so a
  CI container without Wayland/X11 is fine.
