[English](README.md) | [العربية](README.ar.md) | [中文](README.zh_CN.md) | [Español](README.es.md) | **Français** | [Русский](README.ru.md)

# Archimedes

[![License](https://img.shields.io/badge/license-GPL--2.0--or--later-blue.svg)](COPYING)
[![GTK](https://img.shields.io/badge/GTK-4.12%2B-lightgrey.svg)](#compilation)
[![libadwaita](https://img.shields.io/badge/libadwaita-1.5%2B-lightgrey.svg)](#compilation)

Archimedes est un archiveur de la suite logicielle **GNOME-PLUS**, écrit
en C avec une interface **GTK 4** / **libadwaita** et un moteur
**libarchive**. Identifiant de l'application : `org.gnome.Archimedes`.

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
- **Chiffrement** : ZIP et 7z avec AES-256 ; le mot de passe est demandé
  lors de l'extraction et du test d'une archive chiffrée.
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
plus Meson, Ninja et gettext.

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

### Commandes de compilation

```sh
git clone --depth 1 --branch main --no-tags https://github.com/AINOnoko/GNOME-Plus-Archimedes.git
cd GNOME-Plus-Archimedes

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
```

## Licence

GPL-2.0-or-later. Les textes complets sont dans les fichiers
[COPYING](COPYING) et [LICENSE](LICENSE).
