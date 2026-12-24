[English](README.md) · **Français**

# tt-mesh-ui : système libre pour TomTom ONE et XL, construit 100 % depuis les sources

`tt-mesh-ui` transforme un TomTom ONE (2nd Edition, 4N00.005, carte « CORK », S3C2412, 320×240)
ou un TomTom XL IQ Routes (carte « Livorno », S3C2412, 480×272, 64 Mo) en petit appareil Linux à
interface tactile LVGL : bureau avec horloge, grille d'applications, messagerie
[MeshCore](https://github.com/meshcore-dev/MeshCore) (LoRa), carte vectorielle OpenStreetMap, GPS,
satellites, lecteur de modules musicaux, énergie, paramètres. L'interface existe en **anglais et en
français**.

Une commande produit un `ttsystem` signé et démarrable :

* **noyau** TomTom GPL 2.6.13 (golinux-tt1114405 + patch OpenTom : cpufreq DVS, gadget USB,
  + `patches/kernel/` : bouton On/Off, UART0 muet, tactile et rétroéclairage du XL),
  compilé avec la toolchain TomTom gcc 3.3.4 / glibc 2.3.2 (OABI) ;
* **BusyBox** 1.22.1 complet (346 applets) + glibc 2.3.2 de la toolchain ;
* **tt-mesh-ui** (LVGL 9.2 + libxmp) : binaire statique, compilé avec arm-none-eabi-gcc ;
* `/etc/rc` de démarrage rapide, image initramfs générée sans droits root ;
* signature TTBL (`mkttimage` d'OpenTom).

Sources épinglées et récupérées sur GitHub (`scripts/fetch.sh`). Les serveurs GPL de TomTom n'existent plus.

## Fonctions

* **Bureau** : grande horloge (fuseau + heure d'été), date, raccourcis musique et GPS,
  bouton ou glissement vers le haut pour la grille d'applications.
* **Barre d'état** : retour, heure (toucher = bureau), messages MeshCore non lus, volume, Bluetooth,
  GPS, batterie, bouton Alimentation. Toucher les icônes ouvre les **réglages rapides** : luminosité,
  volume, GPS, Bluetooth, USB, veille.
* **Bouton On/Off** : appui court = écran éteint/allumé, appui long = menu Alimentation
  (veille écran, veille profonde, redémarrer ; la radio MeshCore reçoit toujours en veille profonde).
  Toucher l'écran le rallume aussi.
* **MeshCore** : messagerie LoRa avec une radio compagnon branchée sur l'UART du TomTom
  (voir [docs/meshcore.fr.md](docs/meshcore.fr.md)). Discussions (canaux et messages privés), contacts,
  relais, bulles avec état d'envoi (✓ / ✓✓, répétitions), clavier AZERTY ou QWERTY avec accents,
  emojis et majuscules automatiques, messages rapides, régions (portée du flood), relais à portée, état
  et télémétrie des répéteurs et capteurs, recherche, historique sur la carte SD, synchronisation au
  réveil, horloge de la radio réglée par le GPS.
* **Carte** : cartes vectorielles OpenStreetMap compilées sur PC (`make map`), rendu anticrénelé en
  entiers dans un processus séparé, position GPS, relais et contacts MeshCore qui annoncent une position.
* **GPS** (vitesse, cap, position, DOP) et **Satellites** (vue du ciel, niveaux de signal).
  Le GPS règle l'horloge système (UTC), recopiée dans l'horloge temps réel.
* **Musique** : modules XM/MOD/S3M/IT de la carte SD, navigation dans les dossiers, spectre,
  VU-mètres par voie, vue tracker.
* **Démo** : « MAILLAGE », démo façon demoscene de 5 min 42 (11 scènes : sphère géodésique et
  paquets, tunnel, nœuds chromés, ondes, paysage voxel, ville de cubes, particules, kaléidoscope,
  globe maillé, générique). Tout est calculé en direct, en entiers : moteur 3D 8 bits avec palette,
  et musique jouée par un synthétiseur maison dans le processus audio, image synchronisée sur ce que
  joue le haut-parleur. Toucher l'écran affiche les images/s, toucher encore quitte. Sources : `app/demo/`.
* **Tux Racer** : portage d'Extreme Tux Racer avec ses cinq pistes classiques, sa musique et ses bruitages, au
  doigt. Bunny Hill est intégrée ; copier `tuxracer.dat` dans `tt-mesh-ui/` sur la carte pour le reste.
  Sources : `app/etr/`.
* **Histoires** : un tout petit modèle de langage (15 millions de poids) invente des histoires pour enfants, en
  anglais, sur le TomTom même, à partir d'un héros ou du début que l'on tape. Copier `stories.dat` (8 Mo,
  `make stories`) dans `tt-mesh-ui/` sur la carte. Sources : `app/llm/`.
* **Assistant** (XL) : un petit modèle généraliste (65 millions de poids, en 4 bits) répond à des questions en anglais,
  lentement et en se trompant souvent. Copier `assistant.dat` (36 Mo, `make assistant`) dans `tt-mesh-ui/` sur la carte.
* **Énergie** : niveau, tension, courant de charge (broche PROG du LTC3455), consommation estimée
  sur batterie, capacité, autonomie, courbe de la dernière heure.
* **Paramètres** : affichage (luminosité, calibration du tactile), son, veille, GPS, Bluetooth,
  date et heure (22 fuseaux, heure d'été automatique UE / USA / Australie / Nouvelle-Zélande),
  **langue** (English / Français), réseau USB, à propos.
* **UTF-8** partout : latin étendu, cyrillique, grec, symboles, emojis en couleur
  ([Twemoji](https://github.com/jdecked/twemoji) : drapeaux, séquences ZWJ, keycaps).
  La carte SD est montée avec des noms de fichiers UTF-8.
* **Réseau USB** : Ethernet USB + telnet, TomTom en `192.168.2.10`, DHCP `192.168.2.100-102`.

## Langue

Paramètres › **Langue · Language**. L'interface redémarre en quelques secondes dans la langue choisie
(clé `lang=en` ou `lang=fr` de `/mnt/flash/tt-mesh-ui.cfg`). Une nouvelle installation démarre en
anglais ; une configuration d'une version précédente (en français seulement) reste en français.
Le clavier des messages est en QWERTY en anglais, en AZERTY en français.

## Aucun binaire TomTom

Tout est compilé depuis les sources et peut être redistribué (voir [THIRD_PARTY.fr.md](THIRD_PARTY.fr.md)).

* **Calibration du tactile** : faite par l'interface elle-même, avec les valeurs d'usine de
  `/mnt/flash/sysfile/cal`, ou recalibrée dans Paramètres › Affichage.
* **GPS SiRF** : la puce sort directement du NMEA.
* **GPS Global Locate** (`/proc/barcelona/gldetected` = 1, cas du ONE « CORK ») : le calcul de
  position est fait par `gltt`, programme fermé de TomTom sans alternative libre. Il n'est pas
  distribué : au premier démarrage, `/etc/rc` l'extrait du firmware d'origine du TomTom lui-même
  (`ttsystem` de la mémoire interne, ou `ttsystem.orig` laissé par `make install`) et le garde dans
  `tt-mesh-ui/gltt` sur la carte. Sans firmware d'origine, tout fonctionne sauf le GPS.
* **GPS Broadcom BCM4750 « Barracuda »** (`gpstype` = 130, cas du XL IQ Routes) : même principe
  avec `glgps` et `/etc/glconfig.xml`. Le `ttsystem` d'origine d'un ONE convient aussi, copié sur le
  XL sous le nom `ttsystem.orig`. Les firmwares modifiés qui gardent les programmes dans la mémoire
  (`bin/`, `9510/`) sont aussi reconnus.
* **Bluetooth** (CSR BlueCore3) : l'initialisation libre (BCSP + BCCMD) est en cours d'écriture.

## Installation d'une release

1. Télécharger `ttsystem` depuis la page *Releases* du dépôt.
2. TomTom branché en USB : renommer le `ttsystem` existant en `ttsystem.orig` (gardé pour le GPS
   et pour revenir en arrière), copier le nouveau `ttsystem` à la racine.
3. Débrancher, appuyer sur reset. Pour revenir au firmware TomTom : remettre `ttsystem.orig`.

Avec une carte SD, c'est elle qui démarre en priorité : on peut tout tester sans toucher
à la mémoire interne. `ttn` (dans l'archive) est l'interface seule, qu'un `ttsystem` officiel lance
depuis la racine de la carte à la place de la navigation.

## Compilation (Debian / Ubuntu / Mint)

    sudo apt install build-essential git python3 zip patch gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386
    make                                      # ~2 min la première fois
    make install DEST=/media/$USER/INTERNAL   # TomTom branché en USB (sauvegarde ttsystem.orig)
    make release                              # out/tt-mesh-ui-<version>.zip + SHA256SUMS

`libc6-i386` est nécessaire parce que la toolchain TomTom est en binaires x86 32 bits.
Avec Docker : `docker build -t tt-mesh-ui-build docker/` puis
`docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make`.

Sorties : `out/ttsystem` (image complète) et `out/ttn` (l'interface seule).
Cibles partielles : `make fetch | kernel | busybox | ttui`, `make clean`, `make distclean`.

**GitHub Actions** (`.github/workflows/build.yml`) compile chaque push ; un tag `vX.Y.Z` publie
une release avec `ttsystem`, l'archive et les sommes SHA-256.

## Cartes vectorielles

Les cartes sont compilées sur PC depuis un extrait OpenStreetMap (`.osm.pbf` de Geofabrik) :

    pip install osmium shapely pillow
    make map PBF=mayotte-latest.osm.pbf        # -> out/mayotte-latest.ttm
    sudo apt install osmium-tool               # pour un pays entier (facultatif, plus rapide)
    python3 tools/mkmap/mkmap.py --light --lvgl src/lvgl france-latest.osm.pbf france.ttm   # pays entier
    python3 tools/mkmap/mkmap.py --light --drop GRASS,PATH ...   # plus petit : sans prés ni sentiers

Un pays entier est découpé en cellules converties en parallèle sur tous les cœurs, dans la mémoire
disponible, puis fusionnées (`--jobs N`, `--mem Go` ; relancé, un calcul interrompu reprend). La
France sur un Atom 4 cœurs avec 16 Go : environ 13 heures (dont 2h47 de lecture de l'extrait), avec
quelque 25 Go de disque libre à côté de la sortie.

Depuis la 1.3.0, les cartes sont compressées (format 2, environ un tiers plus petites ; il faut un
firmware 1.3.0 ou plus récent). Une carte faite par une version précédente se convertit en quelques
minutes, sans repartir de l'extrait : `python3 tools/mkmap/repack.py france.ttm france-v2.ttm`
(`--drop GRASS,PATH` y marche aussi).

Copier le `.ttm` dans `tt-mesh-ui/maps/` ou à la racine de la carte SD. Au-delà de 2 Go, une carte
est en plusieurs fichiers (`france.ttm`, `france.2.ttm`...) : les copier tous, côte à côte. Les données cartographiques
sont © les contributeurs OpenStreetMap, sous licence ODbL : une carte distribuée doit le mentionner.
Détails du format et du rendu : [docs/development.fr.md](docs/development.fr.md).

## Documentation

* [docs/meshcore.fr.md](docs/meshcore.fr.md) : radio compagnon MeshCore (Pro Micro nRF52840 + SX1262), câblage, firmware.
* [docs/hardware.fr.md](docs/hardware.fr.md) : notes matérielles (ONE « CORK », XL « Livorno », broches, UART).
* [docs/development.fr.md](docs/development.fr.md) : architecture, simulateur, tests, format des cartes, protocole MeshCore.
* [CHANGELOG.fr.md](CHANGELOG.fr.md) : historique des versions.
* [CLAUDE.md](CLAUDE.md) : règles du projet pour qui le modifie (et pour Claude Code).

## Licence

Le code de tt-mesh-ui est sous **GNU GPL v2 ou ultérieure** ([LICENSE](LICENSE)). Les composants
tiers gardent leur licence (noyau et BusyBox GPL v2, glibc LGPL, LVGL et libxmp MIT, polices OFL,
Twemoji CC BY 4.0…) : voir [THIRD_PARTY.fr.md](THIRD_PARTY.fr.md).

TomTom est une marque de TomTom N.V. Ce projet n'est ni affilié à TomTom ni soutenu par TomTom.
