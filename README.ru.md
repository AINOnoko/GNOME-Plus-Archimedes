[English](README.md) | [العربية](README.ar.md) | [中文](README.zh_CN.md) | [Español](README.es.md) | [Français](README.fr.md) | **Русский**

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#сборка)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#сборка)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Архиватор из пакета программ **GNOME-PLUS** на **GTK 4** и **libadwaita**,
написанный на C с бэкендом на **libarchive**. Идентификатор приложения —
`org.gnome.Archimedes`.

Archimedes — форк (производная работа) [**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller)
Паоло Баккилеги (Paolo Bacchilega) и участников проекта GNOME,
переработанный под современный стек GTK 4 / libadwaita с прямым бэкендом
`libarchive` и многопоточными оптимизациями
(см. [Происхождение и благодарности](#происхождение-и-благодарности)).

![Главное окно Archimedes — светлая и тёмная темы](docs/screenshot.png)

## Интерфейс

- **Шапка окна**: кнопки «назад»/«вперёд» по истории навигации,
  **Open**, поиск, поле пути (`Ctrl+L`) с кнопкой меню папки,
  **Add Files** и главное (гамбургер) меню. В главном меню:
  New / Open / Save As / Add Files; Extract / Delete / Test / Properties;
  Sort By ▸; Preferences / Keyboard Shortcuts / Help / About / Quit.
- **Таблица файлов**: колонки Name / Size / Type / Modified с иконками
  и описаниями типов; сортировка кликом по заголовку колонки (или из
  меню); колонки можно переставлять и растягивать мышью.
- **Запись «..»** первой строкой в подпапках — переход на уровень вверх,
  как в WinRAR (в корне архива её нет: вверх идти некуда).
- **Комментарий архива** — секция над списком файлов, если у архива задан
  комментарий.
- **Контекстное меню** по правому клику на файле: Open, Extract…, Copy,
  Cut, Rename…, Delete.
- **Стартовый экран** без открытого архива: список недавних архивов.

## Возможности

- **Просмотр архивов**: навигация по папкам, поле пути, поиск, сортировка
  по имени/размеру/типу/дате, список недавних архивов. В подпапках первой
  строкой всегда видна запись «..» для перехода на уровень вверх.
- **Создание и запись**: ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2, TAR.ZST, TAR.LZ4.
- **Чтение**: RAR, ISO, CAB, DEB и другие форматы, поддерживаемые libarchive.
- **Извлечение** всех файлов или только выбранных, с сохранением структуры
  папок и выбором политики перезаписи.
- **Редактирование архивов**: добавление, удаление и переименование записей
  с отменой последнего удаления (Undo).
- **Комментарий архива**: чтение комментария ZIP-архива (запись EOCD);
  показывается над списком файлов, только если комментарий непустой.
- **Шифрование**: ZIP с AES-256; пароль запрашивается при извлечении
  и проверке зашифрованного архива. 7z и tar создаются без шифрования
  (писатель 7z в libarchive не умеет шифровать), поэтому пароль для них
  не предлагается, а бэкенд его отвергает.
- **Проверка целостности** (`Test`) и диалог **Properties** архива.
- **Drag-and-drop в обе стороны**: файлы можно перетаскивать в окно
  приложения, а также из архива в файловый менеджер (Nautilus и др.) —
  файлы при этом распаковываются во временную папку и передаются
  стандартным списком URI.
- **Локализация**: по умолчанию интерфейс английский (исходные строки);
  переводы для всех официальных языков ООН — арабского, китайского
  (упрощённого), испанского, русского и французского (`po/*.po`), с
  plural-формами по правилам каждого языка. Язык выбирается локалью системы.

## Сборка

Проверено на Debian 13 (trixie: GTK 4.18, libadwaita 1.7) и на Debian sid
(GTK 4.24, libadwaita 1.10).

### Зависимости

Требуются: GTK ≥ 4.12, libadwaita ≥ 1.5, GLib ≥ 2.76, libarchive ≥ 3.6,
а также Ninja, gettext и Meson либо CMake ≥ 3.21 (поддерживаются обе
системы сборки, результат одинаковый).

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

### Быстрая сборка через CMake (рекомендуется)

CMake-сборка сама выбирает пресет под вашу машину (на x86-64 уровень
инструкций `x86-64-v3`/`x86-64-v4` определяется по процессору), собирает
release-профиль с LTO и печатает сводку конфигурации:

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # установка в ~/.local (без sudo)
sudo scripts/install.sh --system     # … или в /usr/local
```

Полезные варианты: `scripts/build.sh --profile debug --sanitizers --test`,
`scripts/build.sh --arch x86-64` (переносимый бинарник), `scripts/build.sh --native`,
`scripts/install.sh --uninstall`. Обычные пресеты CMake тоже работают:

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

Пресеты есть для x86 (32 бит), x86-64, x86-64-v3, x86-64-v4, ARMv7,
AArch64, RISC-V 64 и «Эльбруса» (e2k, lcc/GNU), для кросс-сборки
предусмотрены toolchain-файлы. Все опции, профили и примеры
кросс-компиляции — в [README_BUILD.md](README_BUILD.md).

### Сборка через Meson

```sh
meson setup build
meson compile -C build
meson test -C build        # headless-тест бэкенда (roundtrip)
sudo meson install -C build
```

Установка в домашний каталог без `sudo`:

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### Запуск

```sh
archimedes                 # стартовый экран с недавними архивами
archimedes archive.zip     # открыть конкретный архив
```

Также приложение появляется в меню приложений (файл
`org.gnome.Archimedes.desktop`) и поддерживает действие «New Archive».

## Структура проекта

```
src/        исходный код на C (окно, операции, диалоги, бэкенд libarchive)
data/       схема GSettings, .desktop, метаинформация, иконки
po/         переводы gettext: ar, es, fr, ru, zh_CN
tests/      headless-тест roundtrip бэкенда
docs/       скриншоты для README
cmake/      модули CMake (флаги архитектур, профили оптимизации, GNOME-хелперы, toolchain-файлы)
scripts/    build.sh / install.sh — сборка и установка через CMake одной командой
```

Точки входа сборки: `meson.build` (Meson) и `CMakeLists.txt` +
`CMakePresets.json` (CMake, см. [README_BUILD.md](README_BUILD.md)).

## Происхождение и благодарности

Archimedes основан на [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller) — менеджере архивов
рабочего стола GNOME, созданном **Паоло Баккилегой (Paolo Bacchilega)** и
сопровождаемом участниками проекта GNOME. Модули окна, архива и диалогов
сохраняют структуру и имена File Roller (`fr-window`, `fr-archive`,
`fr-application`, `FileData` → `FrArchiveFile`, `dlg-*` → `fr-dialogs`) и
переписаны под GTK 4 / libadwaita; вспомогательные процессы File Roller
заменены прямым бэкендом `libarchive` с параллельным извлечением,
многопоточным декодером `.xz` и правкой ZIP на месте. Каждый файл в
`src/` содержит SPDX-идентификатор, исходное уведомление об авторских
правах (там, где есть аналог в File Roller) и уведомление об изменениях
согласно GPL-2.0 §2(a). См. [AUTHORS](AUTHORS).

## Лицензия

GPL-2.0-or-later (GNU General Public License версии 2 или, по вашему
выбору, любой более поздней). Полные тексты — в файлах [COPYING](COPYING)
и [LICENSE](LICENSE).

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller,
  Paolo Bacchilega и участники проекта GNOME
* Copyright © 2025–2026 The GNOME-PLUS Project — авторы Archimedes
