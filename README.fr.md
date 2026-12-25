[English](README.md) | [العربية](README.ar.md) | [中文](README.zh_CN.md) | [Español](README.es.md) | **Français** | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#compilation)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#compilation)
[![Build](https://img.shields.io/badge/build-Meson%20%7C%20CMake%20%E2%89%A5%203.21-brightgreen.svg)](README_BUILD.md)

Archimedes est un archiveur de la suite logicielle **GNOME-PLUS**, écrit
en C avec une interface **GTK 4** / **libadwaita** et un moteur
**libarchive**. Identifiant de l'application : `org.gnome.Archimedes`.

Archimedes est un fork — une œuvre dérivée — de
[**GNOME File Roller**](https://gitlab.gnome.org/GNOME/file-roller), de Paolo Bacchilega et des contributeurs
GNOME, retravaillé pour la pile moderne GTK 4 / libadwaita avec un moteur
`libarchive` direct et des optimisations multifil
(voir [Origine et crédits](#origine-et-crédits)).

![Fenêtre principale d'Archimedes — thèmes clair et sombre](docs/screenshot.png)

## Interface

- **Barre d'en-tête** : boutons de navigation précédent/suivant,
  **Ouvrir**, recherche, champ de chemin (`Ctrl+L`) avec un bouton de
  menu de dossier, **Ajouter des fichiers**, et le menu principal
  (hamburger). Le menu principal contient : Nouveau / Ouvrir /
  Enregistrer sous / Ajouter des fichiers ; Extraire / Supprimer /
  Tester / Propriétés ; Trier par ▸ ; Préférences / Raccourcis clavier /
  Aide / À propos / Quitter.
- **Table des fichiers** : colonnes Nom / Taille / Type / Modifié avec
  icônes et descriptions de types ; tri en cliquant sur un en-tête de
  colonne (ou depuis le menu) ; les colonnes peuvent être réordonnées et
  redimensionnées à la souris.
- **Entrée « .. »** en première ligne dans les sous-dossiers — remonter
  d'un niveau, comme dans WinRAR (il n'y a pas d'entrée à la racine de
  l'archive : il n'y a nulle part où monter).
- **Commentaire de l'archive** sous forme de section au-dessus de la
  liste des fichiers, lorsque l'archive a un commentaire.
- **Menu contextuel** au clic droit : Ouvrir, Extraire…, Copier, Couper,
  Renommer…, Supprimer.
- **Écran d'accueil** sans archive ouverte : liste des archives récentes.

## Fonctionnalités

- **Parcourir les archives** : navigation dans les dossiers, champ de
  chemin, recherche, tri par nom/taille/type/date, liste des archives
  récentes. Dans les sous-dossiers, la première ligne est toujours
  l'entrée « .. » pour remonter d'un niveau.
- **Création et écriture** : ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.BZ2,
  TAR.ZST, TAR.LZ4.
- **Lecture** : RAR, ISO, CAB, DEB et autres formats pris en charge par libarchive.
- **Extraction** de tous les fichiers ou seulement de ceux sélectionnés,
  en conservant l'arborescence des dossiers et avec choix de la politique
  de remplacement.
- **Modification d'archives** : ajout, suppression et renommage
  d'entrées, avec annulation de la dernière suppression.
- **Commentaire d'archive** : lecture du commentaire ZIP (enregistrement
  EOCD) ; affiché au-dessus de la liste des fichiers uniquement s'il
  n'est pas vide.
- **Chiffrement** : ZIP avec AES-256 ; le mot de passe est demandé
  lors de l'extraction et du test d'une archive chiffrée. 7z et tar sont
  créés sans chiffrement (l'écrivain 7z de libarchive ne sait pas
  chiffrer) : aucun mot de passe n'est proposé pour eux et le backend le
  refuse.
- **Vérification d'intégrité** (`Tester`) et dialogue **Propriétés** de
  l'archive.
- **Glisser-déposer dans les deux sens** : les fichiers peuvent être
  déposés dans la fenêtre de l'application, et glissés depuis une archive
  vers un gestionnaire de fichiers (Nautilus, etc.) — les fichiers sont
  extraits dans un dossier temporaire et transmis sous forme de liste
  d'URI standard.
- **Localisation** : anglais par défaut (chaînes sources) ; traductions
  pour toutes les langues officielles de l'ONU — arabe, chinois
  simplifié, espagnol, russe et français (`po/*.po`), avec les formes
  du pluriel selon les règles de chaque langue. La langue suit la locale
  du système.

## Compilation

Vérifié sous Debian 13 (trixie : GTK 4.18, libadwaita 1.7) et sous
Debian sid (GTK 4.24, libadwaita 1.10).

### Dépendances

Requises : GTK ≥ 4.12, libadwaita ≥ 1.5, GLib ≥ 2.76, libarchive ≥ 3.6,
plus Ninja, gettext et Meson ou CMake ≥ 3.21 (les deux systèmes de
compilation sont pris en charge et donnent le même résultat).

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

### Compilation rapide avec CMake (recommandé)

La compilation CMake choisit le preset adapté à votre machine (sur x86-64
le niveau d'instructions `x86-64-v3`/`x86-64-v4` est détecté d'après le
processeur), compile en mode release avec LTO et affiche un résumé de la
configuration :

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

scripts/build.sh --test              # build/<arch>-release/ + ctest
scripts/install.sh                   # installation dans ~/.local (sans sudo)
sudo scripts/install.sh --system     # … ou dans /usr/local
```

Variantes utiles : `scripts/build.sh --profile debug --sanitizers --test`,
`scripts/build.sh --arch x86-64` (binaire portable), `scripts/build.sh --native`,
`scripts/install.sh --uninstall`. Les presets CMake fonctionnent aussi directement :

```sh
cmake --preset x86-64-release && cmake --build --preset x86-64-release
ctest --preset x86-64-release
cmake --install build/x86-64-release --prefix ~/.local
```

Des presets existent pour x86 (32 bits), x86-64, x86-64-v3, x86-64-v4,
ARMv7, AArch64, RISC-V 64 et Elbrus (e2k, lcc/GNU), avec des fichiers de
toolchain pour la compilation croisée. Toutes les options, les profils et
les exemples sont dans [README_BUILD.md](README_BUILD.md).

### Compilation avec Meson

```sh
meson setup build
meson compile -C build
meson test -C build        # test aller-retour du moteur (headless)
sudo meson install -C build
```

Installation dans le dossier personnel sans `sudo` :

```sh
meson setup --prefix="$HOME/.local" build
meson compile -C build
meson install -C build
```

### Lancement

```sh
archimedes                 # écran d'accueil avec les archives récentes
archimedes archive.zip     # ouvrir une archive précise
```

L'application apparaît également dans le menu des applications (fichier
`org.gnome.Archimedes.desktop`) et prend en charge l'action « New Archive ».

## Structure du projet

```
src/        code source C (fenêtre, opérations, dialogues, moteur libarchive)
data/       schéma GSettings, .desktop, métainformations, icônes
po/         traductions gettext : ar, es, fr, ru, zh_CN
tests/      test aller-retour headless du moteur
docs/       captures d'écran pour le README
cmake/      modules CMake (flags d'architecture, profils d'optimisation, helpers GNOME, toolchains)
scripts/    build.sh / install.sh — compilation et installation CMake en une commande
```

Points d'entrée de la compilation : `meson.build` (Meson) et `CMakeLists.txt` +
`CMakePresets.json` (CMake, voir [README_BUILD.md](README_BUILD.md)).

## Origine et crédits

Archimedes est fondé sur [GNOME File Roller](https://gitlab.gnome.org/GNOME/file-roller), le gestionnaire
d'archives du bureau GNOME, écrit à l'origine par **Paolo Bacchilega** et
maintenu par les contributeurs GNOME. Les modules fenêtre, archive et
dialogues conservent la structure et les noms de File Roller (`fr-window`,
`fr-archive`, `fr-application`, `FileData` → `FrArchiveFile`, `dlg-*` →
`fr-dialogs`) et ont été réimplémentés pour GTK 4 / libadwaita ; les
processus auxiliaires de File Roller ont été remplacés par un moteur
`libarchive` direct avec extraction parallèle, décodeur `.xz` multifil et
édition de ZIP sur place. Chaque fichier de `src/` porte un identifiant
SPDX, la mention de copyright d'origine lorsqu'un équivalent existe dans
File Roller et un avis de modification conforme à la GPL-2.0 §2(a). Voir
[AUTHORS](AUTHORS).

## Licence

GPL-2.0-or-later (GNU General Public License version 2 ou, à votre choix,
toute version ultérieure). Les textes complets sont dans les fichiers
[COPYING](COPYING) et [LICENSE](LICENSE).

* Copyright © 2001–2024 Free Software Foundation, Inc. — GNOME File Roller,
  Paolo Bacchilega et les contributeurs GNOME
* Copyright © 2025–2026 The GNOME-PLUS Project — contributeurs d'Archimedes
