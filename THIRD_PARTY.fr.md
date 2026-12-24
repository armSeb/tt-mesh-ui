[English](THIRD_PARTY.md) · **Français**

# Composants tiers et licences

Le code propre à tt-mesh-ui (l'interface dans `app/`, les outils de `tools/` sauf mention ci-dessous,
`rootfs/`, `scripts/`, les fichiers de compilation et la documentation) est sous GNU GPL v2 ou
ultérieure : voir [LICENSE](LICENSE). Les composants ci-dessous gardent leur propre licence.

## Dans l'image `ttsystem`

| Composant | Version / source | Licence | Où |
|---|---|---|---|
| Noyau Linux (TomTom golinux-tt1114405 + patch OpenTom) | [LeddaZ/opentom-kernel](https://github.com/LeddaZ/opentom-kernel) `cc70c3e`, + `patches/kernel/` | GPL-2.0-only | noyau, modules `g_ether` / `s3c24xx_udc` |
| BusyBox | 1.22.1, [mirror/busybox](https://github.com/mirror/busybox) `d9e0c43`, + `patches/busybox/` | GPL-2.0-only | `/bin`, `/sbin`, `/usr` |
| Bibliothèque C GNU (toolchain TomTom) | glibc 2.3.2, toolchain `toolchain_redhat_gcc-3.3.4_glibc-2.3.2-20060131a` copiée par [navit-gps/dependencies](https://github.com/navit-gps/dependencies) | LGPL-2.1 ou ultérieure | `/lib` (bibliothèques partagées de BusyBox) |
| LVGL | 9.2, [lvgl/lvgl](https://github.com/lvgl/lvgl) `933b235` (contient lodepng, licence zlib) | MIT | liée dans `tt-mesh-ui` |
| libxmp | [libxmp/libxmp](https://github.com/libxmp/libxmp) `5c63c2f` | MIT | liée dans `tt-mesh-ui` |
| XZ Embedded | [tukaani-project/xz-embedded](https://github.com/tukaani-project/xz-embedded) `52f2742` | 0BSD | liée dans `tt-mesh-ui` (décompression des cartes) et `maprender` |
| newlib, libgcc (arm-none-eabi) | paquets Debian / Ubuntu `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi` | licences de type BSD ; GPL-3.0 avec l'exception GCC Runtime Library | liées dans `tt-mesh-ui` |
| Montserrat | fournie avec LVGL | OFL-1.1 | `app/fonts/tt_font_*.c` |
| DejaVu Sans | fournie avec LVGL | licence Bitstream Vera (+ modifications dans le domaine public) | `app/fonts/tt_font_*.c` |
| Font Awesome 5 Free | fournie avec LVGL | police : OFL-1.1 ; icônes : CC BY 4.0 | `app/fonts/tt_font_*.c` |
| Noto Emoji (monochrome) | [google/fonts](https://github.com/google/fonts) | OFL-1.1 | `app/fonts/tt_font_emoji.c` |
| Twemoji | [jdecked/twemoji](https://github.com/jdecked/twemoji) | images : CC BY 4.0 (© Twitter, Inc. et autres contributeurs) | `app/fonts/tt_emoji_pack.c` |
| Extreme Tux Racer (physique, cinq pistes, textures, ciel, modèle de Tux, musique, bruitages) | 0.8.4, [SourceForge](https://sourceforge.net/projects/extremetuxracer/), `etr-0.8.4.tar.xz` SHA-256 `fa3285cc…4773e5` | GPL-2.0 ou ultérieure (© 1999-2001 Jasmin F. Patry, © 2010-2024 The Extreme Tux Racer Team ; Tux par Larry Ewing) | `app/etr/` (`etr_data.c` et `tuxracer.dat` produits par `tools/etr/mketr.py`) |
| TinyStories 15M (poids) et `tokenizer.bin` | [karpathy/tinyllamas](https://huggingface.co/karpathy/tinyllamas) `0bd21da`, `stories15M.bin` SHA-256 `cd590644…81f49a` ; tokenizer de [karpathy/llama2.c](https://github.com/karpathy/llama2.c) | MIT (© 2023 Andrej) | `stories.dat`, produit par `tools/llm/mkstories.py` ; ni dans le dépôt ni dans `ttsystem` |
| Supra2.5 Pro Instruct (poids, tokenizer) | [SupraLabs/Supra2.5-Pro-Instruct](https://huggingface.co/SupraLabs/Supra2.5-Pro-Instruct) `78901d9`, `model.safetensors` SHA-256 `1ec50901…5e0463` | Apache-2.0 (© SupraLabs 2026) ; modifié : poids arrondis sur 4 bits | `assistant.dat`, produit par `tools/llm/mkchat.py` ; ni dans le dépôt ni dans `ttsystem` |

Sources correspondantes : tout ce qui précède est récupéré aux révisions épinglées par
`scripts/fetch.sh`, et toutes les modifications appliquées sont dans ce dépôt (`patches/`, `config/`).
Les sources de la glibc 2.3.2 sont disponibles auprès du projet GNU (https://ftp.gnu.org/gnu/glibc/).

## Non distribués

- **Démons GPS de TomTom** (`gltt`, `glgps`, `glconfig.xml`, leurs bibliothèques) : logiciels fermés
  de TomTom / Global Locate / Broadcom. Jamais distribués : `/etc/rc` les extrait au premier démarrage
  du firmware d'origine déjà présent sur l'appareil de l'utilisateur.
- **Données cartographiques** : les cartes `.ttm` sont fabriquées par l'utilisateur depuis des extraits
  OpenStreetMap. Données © les contributeurs OpenStreetMap, sous Open Database Licence (ODbL 1.0) ;
  l'appli Carte affiche l'attribution.

## Outils de compilation (absents de l'image)

| Fichier | Origine | Licence |
|---|---|---|
| `tools/mkttimage.c` | OpenTom (Thomas Kleffel, Matthias Kleffel, Christian Daniel, 2004) | GPL-2.0 ou ultérieure |
| `tools/blowfish.c`, `blowfish.h` | Paul Kocher, 1997 | LGPL-2.1 ou ultérieure |
| `tools/md5.c`, `md5.h` | Colin Plumb, 1993 | domaine public |
| Toolchain TomTom (gcc 3.3.4, binutils) | navit-gps/dependencies | GPL |

## Patch MeshCore

`meshcore/0001-*.patch` modifie [MeshCore](https://github.com/meshcore-dev/MeshCore) et suit la
licence de MeshCore, MIT.

## Marques

TomTom est une marque de TomTom N.V. ; MeshCore, LVGL et les autres noms appartiennent à leurs
propriétaires. Ce projet n'est ni affilié à eux ni soutenu par eux.
