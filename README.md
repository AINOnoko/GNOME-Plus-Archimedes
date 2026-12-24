# File Roller 4

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#cборка)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#cборка)

Современный архиватор для рабочего стола GNOME на **GTK 4** и **libadwaita**,
написанный на C с бэкендом на **libarchive**. Идентификатор приложения —
`org.gnome.FileRoller4`.

![Главное окно File Roller 4](docs/screenshot.png)

## Возможности

- **Просмотр архивов**: навигация по папкам, хлебные крошки, поиск, сортировка
  по имени/размеру/дате, список недавних архивов.
- **Создание и запись**: ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2, TAR.ZST, TAR.LZ4.
- **Чтение**: RAR, ISO, CAB, DEB и другие форматы, поддерживаемые libarchive.
- **Извлечение** всех файлов или только выбранных, с сохранением структуры
  папок и выбором политики перезаписи.
- **Редактирование архивов**: добавление, удаление и переименование записей
  с отменой последнего удаления (Undo).
- **Шифрование**: ZIP и 7z с AES-256; пароль запрашивается при извлечении
  и проверке зашифрованного архива.
- **Проверка целостности** (`Тест`) и диалог **Свойств** архива.
- **Drag-and-drop**: файлы можно перетаскивать прямо в окно приложения.
- **Локализация**: по умолчанию интерфейс английский (исходные строки); переводы для всех официальных языков ООН — арабского, китайского (упрощённого), испанского, русского и французского (`po/*.po`), с plural-формами по правилам каждого языка. Язык выбирается локалью системы.

## Сборка

### Зависимости

Требуются: GTK ≥ 4.12, libadwaita ≥ 1.5, GLib ≥ 2.76, libarchive ≥ 3.6,
а также Meson, Ninja и gettext.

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

### Команды сборки

```sh
git clone https://github.com/USERNAME/file-roller-gtk4.git
cd file-roller-gtk4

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
file-roller-gtk4                 # стартовый экран с недавними архивами
file-roller-gtk4 archive.zip     # открыть конкретный архив
```

Также приложение появляется в меню приложений (файл
`org.gnome.FileRoller4.desktop`) и поддерживает действие «Новый архив».

## Структура проекта

```
src/        исходный код на C (окно, операции, диалоги, бэкенд libarchive)
data/       схема GSettings, .desktop, метаинформация, иконки
po/         переводы gettext: ar, es, fr, ru, zh_CN
tests/      headless-тест roundtrip бэкенда
docs/       скриншоты для README
```

## Лицензия

GPL-2.0-or-later. Полный текст — в файле [COPYING](COPYING).
