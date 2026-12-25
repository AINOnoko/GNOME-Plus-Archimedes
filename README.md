**English** | [العربية](README.ar.md) | [中文](README.zh_CN.md) | [Español](README.es.md) | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#building)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#building)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Archimedes is an archiver from the **GNOME-PLUS** software suite, written
in C with a **GTK 4** / **libadwaita** interface and a **libarchive**
backend. Application ID: `org.gnome.Archimedes`.

Archimedes is a fork — a derivative work — of
[**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller) by Paolo Bacchilega and the GNOME
contributors, reworked for the modern GTK 4 / libadwaita stack with a
direct `libarchive` backend and multi-threaded optimisations
(see [Origin and credits](#origin-and-credits)).

![Archimedes main window — light and dark themes](docs/screenshot.png)

## Interface

- **Header bar**: back/forward navigation buttons, **Open**, search, the
  path field (`Ctrl+L`) with a folder-menu button, **Add Files**, and the
  primary (hamburger) menu. The primary menu contains: New / Open /
  Save As / Add Files; Extract / Delete / Test / Properties; Sort By ▸;
  Preferences / Keyboard Shortcuts / Help / About / Quit.
- **File table**: Name / Size / Type / Modified columns with icons and
  type descriptions; sorting by clicking a column header (or from the
  menu); columns can be reordered and resized with the mouse.
- **".." entry** as the first row in subfolders — go one level up,
  WinRAR-style (there is no such entry at the archive root: there is
  nowhere to go up to).
- **Archive comment** as a section above the file list, when the archive
  has a comment.
- **Context menu** on right-click: Open, Extract…, Copy, Cut, Rename…,
  Delete.
- **Start screen** with no archive open: a list of recent archives.

## Features

- **Browsing archives**: folder navigation, path field, search, sorting
  by name/size/type/date, recent archives list. In subfolders the first
  row is always the ".." entry to go one level up.
- **Creating and writing**: ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2,
  TAR.ZST, TAR.LZ4.
- **Reading**: RAR, ISO, CAB, DEB and other formats supported by libarchive.
- **Extracting** all files or only the selected ones, preserving the
  folder structure, with a choice of overwrite policy.
- **Editing archives**: adding, deleting and renaming entries, with undo
  for the last deletion.
- **Archive comment**: reading the ZIP archive comment (EOCD record);
  shown above the file list only when non-empty.
- **Encryption**: ZIP with AES-256; the password is asked when
  extracting and testing an encrypted archive. 7z and tar are created
  without encryption (libarchive's 7z writer cannot encrypt), so no
  password is offered for them and the backend refuses one.
- **Integrity check** (`Test`) and an archive **Properties** dialog.
- **Built-in benchmark** (`Alt+B`, or `archimedes --benchmark` in a
  terminal): a WinRAR-style performance test of the real code paths —
  ZIP compress/extract (1 thread vs the worker pool), in-place ZIP
  editing, multi-threaded tar.xz and tar.zst — with a per-stage MB/s
  table, a build summary (target architecture, zlib-ng, threaded
  liblzma, ZIP fast path) and a single overall score; the report can be
  copied as Markdown. `archimedes --self-test` runs the backend
  integrity checks headlessly (CI/SSH friendly).

  ![Benchmark dialog](docs/benchmark-dialog.png)
- **Drag-and-drop both ways**: files can be dropped into the app window,
  and dragged from an archive into a file manager (Nautilus etc.) — files
  are extracted to a temporary folder and passed as a standard URI list.
- **Localization**: English by default (source strings); translations for
  all official UN languages — Arabic, Simplified Chinese, Spanish,
  Russian and French (`po/*.po`), with plural forms following each
  language's rules. The language follows the system locale.

## Building

Verified on Debian 13 (trixie: GTK 4.18, libadwaita 1.7) and on
Debian sid (GTK 4.24, libadwaita 1.10).

### Dependencies

Requires: GTK ≥ 4.12, libadwaita ≥ 1.5, GLib ≥ 2.76, libarchive ≥ 3.6,
plus Ninja, gettext and either Meson or CMake ≥ 3.21 (both build
systems are supported and produce the same result).

**Debian / Ubuntu**

```sh
sudo apt install meson cmake ninja-build gettext \
    libgtk-4-dev libadwaita-1-dev libarchive-dev libglib2.0-dev
```

**Fedora**

```sh
sudo dnf install meson cmake ninja-build gettext \
    gtk4-devel libadwaita-devel libarchive-devel glib2-devel
```

**Arch Linux**

```sh
sudo pacman -S meson cmake ninja gettext gtk4 libadwaita libarchive glib2
```

### Quick build with CMake (recommended)

The CMake build picks the right preset for your machine (on x86-64 it
detects the `x86-64-v3`/`x86-64-v4` instruction level from the CPU),
builds in release mode with LTO and prints a configuration summary:

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # install into ~/.local (no sudo)
sudo scripts/install.sh --system     # … or into /usr/local
```

Useful variants: `scripts/build.sh --profile debug --sanitizers --test`,
`scripts/build.sh --arch x86-64` (portable binary), `scripts/build.sh --native`,
`scripts/install.sh --uninstall`. Plain CMake presets work too:

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

Presets exist for x86 (32-bit), x86-64, x86-64-v3, x86-64-v4, ARMv7,
AArch64, RISC-V 64 and Elbrus (e2k, lcc/GNU), with toolchain files for
cross builds. All options, profiles and cross-compilation examples are
in [README_BUILD.md](README_BUILD.md).

### Build with Meson

```sh
meson setup build
meson compile -C build
meson test -C build        # headless backend roundtrip test
sudo meson install -C build
```

Install into the home directory without `sudo`:

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### Running

```sh
archimedes                 # start screen with recent archives
archimedes archive.zip     # open a specific archive
archimedes --self-test     # headless backend checks, [PASS]/[FAIL] lines, exit 0/1
archimedes --benchmark     # headless performance test, table + score
archimedes --benchmark-json > report.json   # same, machine-readable
```

The three headless modes run before GTK is initialised, so they work
over SSH and in CI containers without a display. `Ctrl+C` stops a
running benchmark/self-test cleanly (the temporary directory is removed).
Inside the application the benchmark lives in the main menu
(**Benchmark**, `Alt+B`).

The application also appears in the applications menu (the
`org.gnome.Archimedes.desktop` file) and supports the "New Archive" action.

## Project structure

```
src/        C source code: GTK window, operations, dialogs, benchmark dialog;
            libarchimedes-core (fr-archive*, fr-xz-reader, fr-zip-edit,
            fr-selftest, fr-benchmark, fr-workload) shared with the tests
data/       GSettings schema, .desktop, metainfo, icons
po/         gettext translations: ar, es, fr, ru, zh_CN
tests/      headless tests: archive-roundtrip, cli-self-test; timing harnesses
docs/       screenshots for the README
cmake/      CMake modules (arch flags, optimisation profiles, GNOME helpers, toolchains)
scripts/    build.sh / install.sh — one-command CMake build and install
```

Build entry points: `meson.build` (Meson) and `CMakeLists.txt` +
`CMakePresets.json` (CMake, see [README_BUILD.md](README_BUILD.md)).

## Origin and credits

Archimedes is based on [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller), the archive manager of
the GNOME desktop, originally written by **Paolo Bacchilega** and
maintained by the GNOME contributors. The window, archive and dialog
modules keep File Roller's structure and naming (`fr-window`,
`fr-archive`, `fr-application`, `FileData` → `FrArchiveFile`, `dlg-*` →
`fr-dialogs`) and were reimplemented for GTK 4 / libadwaita; the helper
processes of File Roller were replaced by a direct `libarchive` backend
with a parallel extraction pool, a threaded `.xz` decoder and in-place
ZIP editing. Every source file in `src/` carries an SPDX identifier,
the original copyright notice where a File Roller counterpart exists and
a change notice as required by GPL-2.0 §2(a). See [AUTHORS](AUTHORS).

## License

GPL-2.0-or-later (GNU General Public License version 2 or, at your
option, any later version). Full texts are in the [COPYING](COPYING) and
[LICENSE](LICENSE) files.

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller,
  Paolo Bacchilega and the GNOME contributors
* Copyright © 2025–2026 The GNOME-PLUS Project — Archimedes contributors
