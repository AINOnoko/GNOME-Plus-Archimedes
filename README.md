**English** | [العربية](README.ar.md) | [中文](README.zh_CN.md) | [Español](README.es.md) | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#building)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#building)

Archimedes is an archiver from the **GNOME-PLUS** software suite, written
in C with a **GTK 4** / **libadwaita** interface and a **libarchive**
backend. Application ID: `org.gnome.Archimedes`.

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
- **Encryption**: ZIP and 7z with AES-256; the password is asked when
  extracting and testing an encrypted archive.
- **Integrity check** (`Test`) and an archive **Properties** dialog.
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
plus Meson, Ninja and gettext.

**Debian / Ubuntu**

```sh
sudo apt install meson ninja-build gettext \
    libgtk-4-dev libadwaita-1-dev libarchive-dev libglib2.0-dev
```

**Fedora**

```sh
sudo dnf install meson ninja-build gettext \
    gtk4-devel libadwaita-devel libarchive-devel glib2-devel
```

**Arch Linux**

```sh
sudo pacman -S meson ninja gettext gtk4 libadwaita libarchive glib2
```

### Build commands

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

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
```

The application also appears in the applications menu (the
`org.gnome.Archimedes.desktop` file) and supports the "New Archive" action.

## Project structure

```
src/        C source code (window, operations, dialogs, libarchive backend)
data/       GSettings schema, .desktop, metainfo, icons
po/         gettext translations: ar, es, fr, ru, zh_CN
tests/      headless backend roundtrip test
docs/       screenshots for the README
```

## License

GPL-2.0-or-later. Full texts are in the [COPYING](COPYING) and
[LICENSE](LICENSE) files.
