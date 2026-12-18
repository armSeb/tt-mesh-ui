[English](hardware.md) · **Français**

# Notes matérielles

Ce qui suit vient des sources du noyau TomTom (golinux-tt1114405), de `/proc/barcelona/*` et de
mesures sur les appareils. Les points marqués « à confirmer » ne le sont pas encore.

## TomTom ONE 2nd Edition (4N00.005, carte « CORK »)

- Samsung **S3C2412** (ARM926EJ-S, ARMv5TEJ, sans FPU, ~200-266 MHz, cpufreq DVS), 32 Mo de SDRAM,
  NOR EON EN29LV (`/mnt/flash`, ngffs), écran 320×240 RGB565 (`/dev/fb`), tactile résistif (`/dev/ts`).
- Charge : **LTC3455**. Courant de charge = 1000 × V(PROG) / 2,49 kΩ, lu sur l'ADC (`/dev/adc`, voie
  `ADC_CHRG`). Pas de capteur de courant de décharge (l'appli Énergie estime la consommation à partir
  de la pente du niveau). Batterie 1100 mAh.
- Codec **WM8711** (`/dev/dsp`), GPS **Global Locate** (démon `gltt` → FIFO `/var/run/gpspipe`),
  Bluetooth **CSR BlueCore3** sur ttySAC2 (460800 bauds, horloge 26 MHz).
- La carte SD et la mémoire interne partagent le lecteur : une SD insérée démarre en priorité et
  masque la mémoire interne.
- Noyau 2.6.13, **ABI OABI** : appels système `swi 0x900000+NR` (voir `app/tt_sys.h`).
- Bouton On/Off : `/dev/hwstatus` ; `patches/kernel/0001` ajoute l'état temps réel (appui court / long).
- **UART0** (`/dev/ttySAC0`) : **TP17 = TX**. RX pas encore trouvé sur la carte. UART0 sert aussi au
  dock (mini-USB). Le décompresseur du noyau y écrivait au démarrage : `patches/kernel/0002` le rend
  muet, l'UART est réservé à la radio MeshCore.
- **J3** (8 broches, non peuplé) : 1 = 3,3 V, 8 = masse, 2-7 inconnues (JTAG probable).
- Broches intéressantes : GPG2 = FACTORY_TEST_POINT = EINT10 (peut réveiller l'appareil), GPH2/GPH3 =
  UART0, GPG6/GPG7/GPG3 = SPI de l'écran.

## TomTom XL IQ Routes (carte « Livorno »)

- Même S3C2412 (264 MHz), **64 Mo** de RAM, écran **480×272** (AUO A043FW03V1, tfttype 19, ou Samsung
  LMS430HF12), même codec WM8711, même chargeur LTC3455 (résistance PROG 2260 Ω, modelid 35).
- GPS **Broadcom BCM4750 « Barracuda »** (gpstype 130) : démon `glgps` + `/etc/glconfig.xml`. La puce
  renvoie une date décalée de 1024 semaines (rollover GPS) : `app/gps.c` la corrige.
- Pas de Bluetooth, pas de lecteur SD : mémoire interne seule (3,9 Go, FAT32).
- Rétroéclairage par `/sys/class/backlight/s3c` (PWM sur le timer 1, inversé) ; `patches/kernel/0004`
  le rallume après une veille écran. `patches/kernel/0003` : le pilote tactile ramenait les appuis à
  320×240 avec cet écran.
- **UART0** : rangée de pastilles 2×6 au bord du blindage ; vu du TomTom, TX en bas à gauche et RX en
  haut à gauche. Liaison validée dans les deux sens avec la radio MeshCore.
- Le `ttsystem` du XL met le noyau en première section et l'initramfs en seconde (l'inverse du ONE) ;
  le chargeur d'amorçage accepte les images signées par `tools/mkttimage`.

## Mémoire de masse et fichiers

| Chemin | Rôle |
|---|---|
| `/mnt/flash/tt-mesh-ui.cfg` | réglages (copie dans `tt-mesh-ui/` sur la carte) |
| `/mnt/flash/tt-mesh-ui.cal` | calibration du tactile (copie `calib.txt` sur la carte) |
| `/mnt/flash/tt-mesh-ui.regions`, `.chregions` | régions MeshCore connues, région de chaque canal |
| `tt-mesh-ui/gltt`, `glgps`, `gllib/` | démon GPS extrait du firmware d'origine |
| `tt-mesh-ui/meshcore/messages.txt`, `unread.txt` | historique et non-lus MeshCore |
| `tt-mesh-ui/maps/*.ttm` | cartes |
| `/tmp/rc.log`, `/tmp/tt-mesh-ui.log` | journal de démarrage, erreurs de l'interface |
