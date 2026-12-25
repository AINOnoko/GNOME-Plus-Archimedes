[English](README.md) | [العربية](README.ar.md) | [中文](README.zh_CN.md) | **Español** | [Français](README.fr.md) | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#compilación)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#compilación)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Archimedes es un archivador de la suite de programas **GNOME-PLUS**,
escrito en C con una interfaz **GTK 4** / **libadwaita** y un motor
**libarchive**. Identificador de la aplicación: `org.gnome.Archimedes`.

Archimedes es una bifurcación — una obra derivada — de
[**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller), de Paolo Bacchilega y los colaboradores de
GNOME, reelaborada para la pila moderna GTK 4 / libadwaita con un motor
`libarchive` directo y optimizaciones multihilo
(véase [Origen y créditos](#origen-y-créditos)).

![Ventana principal de Archimedes — temas claro y oscuro](docs/screenshot.png)

## Interfaz

- **Barra de cabecera**: botones de navegación atrás/adelante, **Abrir**,
  búsqueda, campo de ruta (`Ctrl+L`) con un botón de menú de carpeta,
  **Añadir archivos** y el menú principal (hamburguesa). El menú principal
  contiene: Nuevo / Abrir / Guardar como / Añadir archivos; Extraer /
  Eliminar / Comprobar / Propiedades; Ordenar por ▸; Preferencias /
  Atajos de teclado / Ayuda / Acerca de / Salir.
- **Tabla de archivos**: columnas Nombre / Tamaño / Tipo / Modificado con
  iconos y descripciones de tipos; ordenación al hacer clic en un
  encabezado de columna (o desde el menú); las columnas pueden
  reordenarse y redimensionarse con el ratón.
- **Entrada «..»** como primera fila en las subcarpetas: subir un nivel,
  al estilo WinRAR (en la raíz del archivo no existe: no hay adónde subir).
- **Comentario del archivo** como sección sobre la lista de archivos,
  cuando el archivo tiene comentario.
- **Menú contextual** con el clic derecho: Abrir, Extraer…, Copiar,
  Cortar, Renombrar…, Eliminar.
- **Pantalla de inicio** sin ningún archivo abierto: lista de archivos
  recientes.

## Características

- **Exploración de archivos**: navegación por carpetas, campo de ruta,
  búsqueda, ordenación por nombre/tamaño/tipo/fecha, lista de archivos
  recientes. En las subcarpetas, la primera fila es siempre la entrada
  «..» para subir un nivel.
- **Creación y escritura**: ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2,
  TAR.ZST, TAR.LZ4.
- **Lectura**: RAR, ISO, CAB, DEB y otros formatos compatibles con libarchive.
- **Extracción** de todos los archivos o solo de los seleccionados,
  conservando la estructura de carpetas y con elección de la política de
  sobrescritura.
- **Edición de archivos**: añadir, eliminar y renombrar entradas, con
  deshacer la última eliminación.
- **Comentario del archivo**: lectura del comentario ZIP (registro EOCD);
  se muestra sobre la lista de archivos solo si no está vacío.
- **Cifrado**: ZIP con AES-256; la contraseña se solicita al extraer
  y al comprobar un archivo cifrado. 7z y tar se crean sin cifrado (el
  escritor 7z de libarchive no puede cifrar), así que no se ofrece
  contraseña para ellos y el backend la rechaza.
- **Comprobación de integridad** (`Comprobar`) y diálogo de
  **Propiedades** del archivo.
- **Arrastrar y soltar en ambos sentidos**: los archivos pueden soltarse
  en la ventana de la aplicación y arrastrarse desde un archivo al gestor
  de archivos (Nautilus, etc.): los archivos se extraen en una carpeta
  temporal y se pasan como lista URI estándar.
- **Localización**: inglés por defecto (cadenas fuente); traducciones
  para todas las lenguas oficiales de la ONU: árabe, chino simplificado,
  español, ruso y francés (`po/*.po`), con las formas de plural según
  las reglas de cada idioma. El idioma sigue la configuración regional
  del sistema.

## Compilación

Verificado en Debian 13 (trixie: GTK 4.18, libadwaita 1.7) y en
Debian sid (GTK 4.24, libadwaita 1.10).

### Dependencias

Requisitos: GTK ≥ 4.12, libadwaita ≥ 1.5, GLib ≥ 2.76, libarchive ≥ 3.6,
más Ninja, gettext y Meson o CMake ≥ 3.21 (ambos sistemas de compilación
están soportados y producen el mismo resultado).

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

### Compilación rápida con CMake (recomendado)

La compilación con CMake elige el preset adecuado para su máquina (en
x86-64 detecta el nivel de instrucciones `x86-64-v3`/`x86-64-v4` a partir
de la CPU), compila en modo release con LTO y muestra un resumen de la
configuración:

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # instalar en ~/.local (sin sudo)
sudo scripts/install.sh --system     # … o en /usr/local
```

Variantes útiles: `scripts/build.sh --profile debug --sanitizers --test`,
`scripts/build.sh --arch x86-64` (binario portable), `scripts/build.sh --native`,
`scripts/install.sh --uninstall`. Los presets de CMake también funcionan directamente:

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

Hay presets para x86 (32 bits), x86-64, x86-64-v3, x86-64-v4, ARMv7,
AArch64, RISC-V 64 y Elbrus (e2k, lcc/GNU), con archivos de toolchain para
compilación cruzada. Todas las opciones, perfiles y ejemplos están en
[README_BUILD.md](README_BUILD.md).

### Compilación con Meson

```sh
meson setup build
meson compile -C build
meson test -C build        # prueba headless roundtrip del motor
sudo meson install -C build
```

Instalación en el directorio personal sin `sudo`:

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### Ejecución

```sh
archimedes                 # pantalla de inicio con archivos recientes
archimedes archive.zip     # abrir un archivo concreto
```

La aplicación también aparece en el menú de aplicaciones (archivo
`org.gnome.Archimedes.desktop`) y admite la acción «New Archive».

## Estructura del proyecto

```
src/        código fuente C (ventana, operaciones, diálogos, motor libarchive)
data/       esquema GSettings, .desktop, metainformación, iconos
po/         traducciones gettext: ar, es, fr, ru, zh_CN
tests/      prueba headless roundtrip del motor
docs/       capturas de pantalla para el README
cmake/      módulos de CMake (flags de arquitectura, perfiles de optimización, helpers GNOME, toolchains)
scripts/    build.sh / install.sh — compilación e instalación con CMake en un solo comando
```

Puntos de entrada de la compilación: `meson.build` (Meson) y `CMakeLists.txt` +
`CMakePresets.json` (CMake, véase [README_BUILD.md](README_BUILD.md)).

## Origen y créditos

Archimedes se basa en [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller), el gestor de archivadores
del escritorio GNOME, escrito originalmente por **Paolo Bacchilega** y
mantenido por los colaboradores de GNOME. Los módulos de ventana, archivador
y diálogos conservan la estructura y los nombres de File Roller
(`fr-window`, `fr-archive`, `fr-application`, `FileData` → `FrArchiveFile`,
`dlg-*` → `fr-dialogs`) y se reimplementaron para GTK 4 / libadwaita; los
procesos auxiliares de File Roller se sustituyeron por un motor `libarchive`
directo con extracción paralela, descodificador `.xz` multihilo y edición
de ZIP en el sitio. Cada archivo de `src/` lleva un identificador SPDX, el
aviso de copyright original cuando existe un equivalente en File Roller y
un aviso de modificaciones conforme a la GPL-2.0 §2(a). Véase
[AUTHORS](AUTHORS).

## Licencia

GPL-2.0-or-later (GNU General Public License versión 2 o, a su elección,
cualquier versión posterior). Los textos completos están en los archivos
[COPYING](COPYING) y [LICENSE](LICENSE).

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller,
  Paolo Bacchilega y los colaboradores de GNOME
* Copyright © 2025–2026 The GNOME-PLUS Project — colaboradores de Archimedes
