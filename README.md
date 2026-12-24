# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#сборка)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#сборка)

Архиватор из пакета программ **GNOME-PLUS** на **GTK 4** и **libadwaita**,
написанный на C с бэкендом на **libarchive**. Идентификатор приложения —
`org.gnome.Archimedes`.

![Главное окно Archimedes](docs/screenshot.png)

## Интерфейс

- **Левый сайдбар**: поиск, главное меню и список действий
  Open / Extract / Delete / Archive; недоступные действия
  автоматически затеняются. Если у открытого архива есть комментарий,
  он показывается под действиями. Сайдбар скрывается и показывается
  кнопкой в шапке контента; на узких окнах (ниже ~720 px) он прячется
  автоматически — как в Nautilus (GNOME Files) — и возвращается при
  расширении окна. Состояние панели запоминается между запусками.
- **Таблица файлов**: колонки Name / Size / Type / Modified с иконками
  и описаниями типов; сортировка кликом по заголовку колонки (или из
  меню), перестановка и растягивание колонок мышью.
- **Поле пути в шапке контента**: ввод адреса папки внутри архива
  (`Ctrl+L`), кнопка меню папки (Up, Select All, Properties), переходы
  Back/Forward по истории навигации.

## Возможности

- **Просмотр архивов**: навигация по папкам, поле пути, поиск, сортировка
  по имени/размеру/типу/дате, список недавних архивов. В подпапках первой
  строкой всегда видна запись «..» для перехода на уровень вверх (как в WinRAR).
- **Создание и запись**: ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2, TAR.ZST, TAR.LZ4.
- **Чтение**: RAR, ISO, CAB, DEB и другие форматы, поддерживаемые libarchive.
- **Извлечение** всех файлов или только выбранных, с сохранением структуры
  папок и выбором политики перезаписи.
- **Редактирование архивов**: добавление, удаление и переименование записей
  с отменой последнего удаления (Undo).
- **Комментарий архива**: чтение комментария ZIP-архива (запись EOCD);
  показывается в сайдбаре, только если комментарий непустой.
- **Шифрование**: ZIP и 7z с AES-256; пароль запрашивается при извлечении
  и проверке зашифрованного архива.
- **Проверка целостности** (`Test`) и диалог **Properties** архива.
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
git clone https://github.com/USERNAME/archimedes.git
cd archimedes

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
```

## Лицензия

GPL-2.0-or-later. Полный текст — в файле [COPYING](COPYING).
