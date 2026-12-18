# tt-mesh-ui : système libre pour TomTom ONE et XL, construit 100 % depuis les sources

`tt-mesh-ui` transforme un TomTom ONE (2nd Edition, 4N00.005, carte « CORK », S3C2412,
320×240) ou un TomTom XL IQ Routes (carte « Livorno », S3C2412, 480×272, 64 Mo) en petit appareil Linux à interface LVGL : bureau avec horloge, grille d'applications,
GPS, satellites, lecteur de modules musicaux, énergie, paramètres. La suite visée est un
compagnon [MeshCore](https://github.com/meshcore-dev/MeshCore) (LoRa).

Une commande produit un `ttsystem` signé et démarrable :

* **noyau** TomTom GPL 2.6.13 (golinux-tt1114405 + patch OpenTom : cpufreq DVS, gadget USB,
  + `patches/kernel/` : état temps réel du bouton On/Off pour l'appui long),
  compilé avec la toolchain TomTom gcc 3.3.4 / glibc 2.3.2 (OABI) ;
* **busybox** 1.22.1 (config OpenTom) + glibc 2.3.2 de la toolchain ;
* **tt-mesh-ui** (LVGL 9.2 + libxmp) : binaire statique, compilé avec arm-none-eabi-gcc ;
* `/etc/rc` de démarrage rapide, image initramfs générée sans droits root ;
* signature TTBL (`mkttimage` d'OpenTom).

Sources épinglées et récupérées sur GitHub (`scripts/fetch.sh`). Les serveurs GPL TomTom n'existent plus.

## Fonctions

* **Bureau** : grande horloge (fuseau + heure d'été), date, raccourcis musique et GPS,
  bouton ou glissement vers le haut pour la grille d'applications.
* **Barre d'état** : retour, heure (toucher = bureau), volume, Bluetooth, GPS, batterie, bouton
  Alimentation. Toucher les icônes ouvre les **réglages rapides** : luminosité, volume, GPS,
  Bluetooth, USB, veille.
* **Bouton On/Off** : appui court = écran éteint/allumé, appui long = menu Alimentation
  (veille écran, éteindre = veille profonde, redémarrer). Toucher l'écran le rallume aussi.
* **GPS** (vitesse, cap, position, DOP) et **Satellites** (vue du ciel, niveaux de signal).
  Le GPS règle l'horloge système (UTC), recopiée dans l'horloge temps réel.
* **Musique** : modules XM/MOD/S3M/IT de la carte SD, navigation dans les dossiers, spectre,
  VU-mètres par voie, vue tracker.
* **Démo** : « MAILLAGE », démo façon demoscene de 5 min 42 (11 scènes : sphère géodésique et
  paquets, tunnel, nœuds chromés, ondes, paysage voxel, ville de cubes, particules, kaléidoscope,
  globe maillé, générique). Tout est calculé en direct, en entiers : moteur 3D 8 bits avec palette
  (triangles texturés / environment mapping, lignes anticrénelées, police vectorielle, rétroaction),
  et musique jouée par un synthétiseur maison (polyBLEP, filtres, delay, réverbération) dans le
  processus audio, image synchronisée sur ce que joue le haut-parleur. Toucher l'écran affiche les
  images/s, toucher encore quitte. Sources : `app/demo/`.
* **Énergie** : niveau, tension, courant de charge (broche PROG du LTC3455), consommation estimée
  sur batterie (pente du niveau, le ONE n'a pas de capteur de courant de décharge), capacité,
  autonomie, courbe de la dernière heure.
* **Paramètres** : affichage, son, veille, GPS (marche/arrêt), Bluetooth, date et heure
  (22 fuseaux, heure d'été automatique UE / USA / Australie / Nouvelle-Zélande), réseau USB,
  à propos (version, mémoire, stockage, durée de fonctionnement...).
* **UTF-8** partout : latin étendu, cyrillique, grec, symboles, emoji en couleur ([Twemoji](https://github.com/jdecked/twemoji), CC BY 4.0 : drapeaux, séquences ZWJ, keycaps) avec repli sur Noto Emoji monochrome.
  La carte SD est montée avec des noms de fichiers UTF-8.
* **Réseau USB** : Ethernet USB + telnet, TomTom en `192.168.2.10`, DHCP `192.168.2.100-102`.

## Aucun binaire TomTom

Tout est compilé depuis les sources et peut être redistribué (GPL/LGPL/MIT/OFL).

* **Calibration du tactile** : faite par l'interface elle-même, avec les valeurs d'usine de
  `/mnt/flash/sysfile/cal` (ou `calib.txt` sur la SD).
* **GPS SiRF** : la puce sort directement du NMEA.
* **GPS Global Locate** (`/proc/barcelona/gldetected` = 1, cas du ONE « CORK ») : le calcul de
  position est fait par `gltt`, programme fermé de TomTom sans alternative libre. Il n'est pas
  distribué : au premier démarrage, `/etc/rc` l'extrait du firmware d'origine du TomTom lui-même
  (`ttsystem` de la mémoire interne, ou `ttsystem.orig` laissé par `make install`) et le garde dans
  `tt-mesh-ui/gltt` sur la carte. Sans firmware d'origine, tout fonctionne sauf le GPS.
* **GPS Broadcom BCM4750 « Barracuda »** (`gpstype` = 130, cas du XL IQ Routes) : même principe
  avec `glgps` et `/etc/glconfig.xml`. Le `ttsystem` TomTom contient les deux démons : celui
  d'origine d'un ONE convient aussi, copié sur le XL sous le nom `ttsystem.orig`. Les firmwares
  modifiés qui gardent les programmes dans la mémoire (`bin/`, `9510/`) sont aussi reconnus.
* **Bluetooth** (CSR BlueCore3) : l'initialisation libre (BCSP + BCCMD) est en cours d'écriture.

## Installation d'une release

1. Télécharger `ttsystem` depuis la page *Releases* du dépôt.
2. TomTom branché en USB : renommer le `ttsystem` existant en `ttsystem.orig` (gardé pour gltt
   et pour revenir en arrière), copier le nouveau `ttsystem` à la racine.
3. Débrancher, appuyer sur reset. Pour revenir au firmware TomTom : remettre `ttsystem.orig`.

Avec une carte SD, c'est elle qui démarre en priorité : on peut tout tester sans toucher
à la mémoire interne.

## Compilation (Debian / Ubuntu / Mint)

    sudo apt install build-essential git python3 zip patch gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386
    make                                      # ~2 min la première fois
    make install DEST=/media/$USER/INTERNAL   # TomTom branché en USB (sauvegarde ttsystem.orig)
    make release                              # out/tt-mesh-ui-<version>.zip + SHA256SUMS

`libc6-i386` est nécessaire parce que la toolchain TomTom est en binaires x86 32 bits.
Avec Docker : `docker build -t tt-mesh-ui-build docker/` puis
`docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make`.

Sorties : `out/ttsystem` (image complète) et `out/ttn` (l'interface seule, qu'un ttsystem officiel
lance depuis la racine de la carte à la place de la navigation).

Cibles partielles : `make fetch | kernel | busybox | ttui`, `make clean`, `make distclean`.
Polices : `sh tools/mkfonts.sh src/lvgl NotoEmoji.ttf` (lv_font_conv). Emoji couleur : `python3 tools/mkemoji.py …/twemoji/assets/72x72`.

**GitHub Actions** (`.github/workflows/build.yml`) compile chaque push ; un tag `vX.Y.Z` publie
une release avec `ttsystem`, l'archive et les sommes SHA-256.

## Cartes vectorielles (en cours)

Les cartes sont compilées sur PC depuis un extrait OpenStreetMap (`.osm.pbf` de Geofabrik) :

    pip install osmium shapely pillow
    make map PBF=mayotte-latest.osm.pbf        # -> out/mayotte-latest.ttm
    make maprender && build/tools/maprender out/mayotte-latest.ttm view 16 45.2275 -12.7806 640 480 vue.ppm

`tools/mkmap/mkmap.py` fait tout le travail lourd une fois pour toutes : classement des objets,
mer reconstruite depuis le trait de côte, projection, simplification par zoom, découpe en tuiles
de 256 px (coordonnées entières 1/16 px), noms placés et dédoublonnés, glyphes avec halo.
Le TomTom ne fait que dessiner (`app/map/ttmap.c`, entiers uniquement, anticrénelé), avec le même
code que `maprender` sur PC : les deux rendus sont identiques au bit près.

Mesure sur le TomTom : `tt-mesh-ui --map-bench /mnt/sdcard/carte.ttm 16 <lon> <lat>`.

## Tests sur PC (qemu-arm)

    qemu-arm build/app/tt-mesh-ui --sim fb.raw <vue> [module.xm] [vis]   # rendu RGB565 ; fb.raw de
    #  320*240*2 octets = ONE, 480*272*2 = XL (head -c 261120 /dev/zero > fb.raw)
    #  vues : 0 bureau, 1 grille, 2 GPS, 3 satellites, 4 musique, 5 énergie, 6 paramètres,
    #         7 à propos, 8 réglages rapides, 9 alimentation, 10 fichiers, 11 fuseaux, 12 affichage, 13 heure,
    #         14 carte, 15 calibration du tactile
    python3 tools/shot.py fb.raw capture.png
    qemu-arm build/app/tt-mesh-ui --render module.xm out.raw 9           # décodage audio
    qemu-arm build/app/tt-mesh-ui --demo-shot fb.raw 100000              # démo : image à t = 100 s
    tt-mesh-ui --demo-bench [320 240 60]                                 # démo : ms/image par scène (sur l'appareil)
    make -C tools/demo                                                   # démo sur PC : vidéo + musique
    tools/demo/preview video 320 240 25 > f.rgb; tools/demo/preview wav > m.raw
    ffmpeg -f rawvideo -pix_fmt rgb24 -s 320x240 -r 25 -i f.rgb -f s16le -ar 22050 -ac 1 -i m.raw demo.mp4

## Arborescence

    app/          sources de l'interface (LVGL, libxmp, appels système OABI)
    config/       configs noyau et busybox, liste des nœuds /dev
    patches/      correctifs du noyau
    rootfs/etc/   rc (démarrage), passwd, udhcpd.conf...
    tools/        mkttimage, polices, extraction/création d'images, captures
    scripts/      fetch.sh (sources épinglées)
