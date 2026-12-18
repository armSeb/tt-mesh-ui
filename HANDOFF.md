# tt-mesh-ui — fichier de passation

État au 16/12/2026, version **0.9.1**. Ce fichier sert à reprendre le projet dans une nouvelle
conversation (mode projet) : joindre ce fichier et l'archive `tt-mesh-ui-src.tar.gz`.

## Le projet en bref

Firmware libre pour **TomTom ONE 2nd Edition (4N00.005, carte « CORK »)** : un `ttsystem` complet
(noyau + busybox + interface LVGL) compilé **entièrement depuis les sources**, sans aucun binaire
TomTom distribué. Interface système façon montre/smartphone, cartes vectorielles OSM, et à terme un
compagnon **MeshCore** (LoRa). Dépôt GitHub : `armSeb/tt-mesh-ui`.

Contraintes fixées par Seb :
- **Aucun blob d'origine** dans ce qui est distribué. Seule exception tolérée : `gltt` (moteur GPS
  Global Locate, fermé, sans alternative), **extrait au premier démarrage du firmware d'origine de
  l'appareil** (`ttsystem.orig` sur la SD ou mémoire interne), jamais distribué.
- Compilable et distribuable sans dépendre de personne ; releases binaires via GitHub Actions.
- Fluide, ergonomique, optimisé (CPU au maximum pour les cartes).
- Ne jamais écrire son adresse Gmail en clair dans quoi que ce soit de public (commits, docs).
- Réponses en français.

## Matériel (CORK)

- Samsung **S3C2412** (ARM926EJ-S, ARMv5TEJ, sans FPU, ~200-266 MHz, cpufreq DVS), 32 Mo SDRAM
  (K4M56163), NOR EON EN29LV (`/mnt/flash`, ngffs), écran 320×240 RGB565 `/dev/fb`, tactile `/dev/ts`.
- Charge : **LTC3455** (vu sur la carte). Courant de charge = 1000 × V(PROG) / 2,49 kΩ, lu sur l'ADC
  voie `ADC_CHRG` (`/dev/adc`, index 1). Pas de capteur de courant de décharge. Batterie 1100 mAh.
- Codec WM8711 (`/dev/dsp`, `/dev/sound`), GPS **Global Locate** (gltt → FIFO `/var/run/gpspipe`),
  Bluetooth **CSR BlueCore** (noyau : BC3 ; marquage à confirmer sous le blindage) sur ttySAC2
  460800 bauds, horloge 26 MHz.
- SD et mémoire interne partagent le lecteur : SD insérée = prioritaire au démarrage, interne invisible.
- Noyau 2.6.13, **ABI OABI** : appels système `swi 0x900000+NR`.
- Bouton On/Off : `/dev/hwstatus` ; notre patch noyau ajoute l'état temps réel (appui court/long).
- **TP17 = TX de l'UART0 (`/dev/ttySAC0`)**, identifié par Seb le 15/12, réservé au compagnon MeshCore.
  RX pas encore trouvé.
- **J3** (non peuplé, 8 broches) : 1 = 3,3 V, 8 = GND, 2-7 inconnues (JTAG probable : 6 signaux ;
  ou UART). À tester : continuité avec TP17, tension au repos, activité au boot.
  UART0 sert aussi au TMC du dock (mini-USB) ; le bootloader y écrit peut-être.
- Broches utiles (LoRa SPI envisagé) : GPG2 = FACTORY_TEST_POINT = **EINT10** (réveil possible),
  GPH2/GPH3 = UART0 dock (TXD/RXD, via la mini-USB pour le TMC), GPG6/GPG7/GPG3 = SPI écran
  (partageable si CS écran inactif). Port G partagé avec le tactile → module noyau obligatoire.
  Pas de pastille identifiée avec certitude (BGA) : prévu un « chercheur de broches » (module qui
  fait clignoter une broche à la fois).
- Seb possède aussi un **XL IQ Routes** (carte Livorno) : voir la section 0.7.0.

## Architecture

```
tt-mesh-ui/
  Makefile            make (ttsystem), make release, make map PBF=..., make maprender, make install DEST=
  VERSION             numéro affiché dans À propos (compilé dans app_settings.o)
  scripts/fetch.sh    sources épinglées (noyau LeddaZ/opentom-kernel, busybox 1.22.1, LVGL 9.2, libxmp,
                      toolchain TomTom gcc 3.3.4 depuis navit-gps/dependencies)
  patches/kernel/     0001 : état temps réel du bouton On/Off (ONOFF_HELD 0x8000 / SUPPORTED 0x4000) ;
                      0002 : décompresseur muet (UART0 libre pour MeshCore) ;
                      0003 : tactile en 480×272 pour tous les écrans 4,3"/5" (XL) ;
                      0004 : rétroéclairage du XL rallumé après une veille écran
  config/             config noyau (OpenTom no_console), busybox, nœuds /dev
  rootfs/etc/rc       démarrage rapide ; SD montée en UTF-8 ; extraction gltt ; boucle gltt sauf si
                      /tmp/gps.off ; boucle principale /bin/tt-mesh-ui
  app/                interface (binaire statique arm-none-eabi, newlib, appels OABI maison)
    main.c            framebuffer, tactile (calibration d'usine), boucle ; options --sim, --render,
                      --ttbl-sec0, --map-bench, --map-tile
    ui.c              shell : barre d'état, bureau (horloge), grille d'apps, pile de vues, réglages
                      rapides, menu Alimentation
    app_gps.c (GPS + Satellites), app_map.c (Carte), app_music.c, app_energy.c, app_settings.c
    map_proc.c        processus de rendu des tuiles (fork au démarrage, cache 32 tuiles en mémoire partagée)
    hw.c power.c gps.c audio.c tz.c tt_util.c tt_sys.h
    map/ttmap.c       moteur de rendu vectoriel (entiers, AA), partagé avec le PC
    fonts/            générées par tools/mkfonts.sh (Montserrat + DejaVu + FontAwesome + Noto Emoji)
  tools/mkmap/        mkmap.py (OSM .pbf → .ttm), classes.py, maprender.c (rendu PC)
  tools/              mkttimage (signature TTBL), ttsystem_extract.py, mkinitramfs.py, shot.py, mkfonts.sh
  .github/workflows/build.yml   build à chaque push, release sur tag vX.Y.Z
```

Réglages : `/mnt/flash/tt-mesh-ui.cfg` + copie `/mnt/sdcard/tt-mesh-ui/tt-mesh-ui.cfg`
(reprise automatique des anciens `ttui.cfg` / dossier `opentom`). gltt et `gl.log` dans `tt-mesh-ui/`.
Cartes : `.ttm` dans `tt-mesh-ui/maps/` ou à la racine de la SD (la première trouvée est ouverte).

## Ce qui marche (validé par Seb sur l'appareil)

Démarrage rapide depuis SD seule ; GPS (gltt extrait) qui règle l'heure ; lecture XM/MOD/S3M/IT
fluide avec spectre/VU/vue tracker et navigation dans les dossiers ; veille écran, cpufreq, veille
profonde (`mem`), redémarrage (`standby`) ; UI système 0.5/0.6 (bureau, barre d'état, grille,
réglages rapides, paramètres, à propos) ; signe ≈ corrigé ; tuiles de la grille cliquables.

## À vérifier sur l'appareil (pas encore confirmé)

- Appui court / long sur On/Off (patch noyau).
- Montage SD avec l'option `utf8`.
- Courant de charge lu sur l'ADC (voie 6 supposée être PROG sur CORK).
- **App Carte 0.6.2** : rendu dans le processus séparé (fluidité pendant le rendu), aperçus de zoom.

## Cartes vectorielles

- `mkmap.py` : pbf → classes (classes.py), mer reconstruite depuis `natural=coastline` (pas besoin des
  water polygons), projection Mercator, simplification par zoom, tuiles 256 px clippées en quadtree,
  coordonnées int16 1/16 px en delta+varint, étiquettes placées et dédoublonnées sur PC (noms de rues
  qui suivent la route), atlas de glyphes avec halo dans le fichier.
- Format TTMAP v1 : en-tête 64 o (magic `TTMAP\1`, zmin, zmax, flags bit0 = mer hors boîte, boîte
  des données), table des zooms, index trié (y, x) de 16 o par tuile, table de glyphes 16 o, bitmaps,
  blobs de tuiles (couches : classe, type, nb, octets ; puis étiquettes : couleur, halo, police, glyphes).
- `ttmap.c` : rasteriseur scanline non-zéro, 4 sous-lignes, couverture horizontale exacte 1/16 px,
  union par classe ; traits = quads + disques (jointures/bouts), pointillés ; glyphes tournés en
  bilinéaire ; zooms > zmax dessinés depuis zmax. Rendu ARM identique au bit près au rendu PC.
- Test : Mayotte (`mayotte-261214.osm.pbf`, 11 Mo) → 19 Mo, 41 000 tuiles z9-17, 40 s.
- `mkmap.py --light` (pays entiers ; mémoire interne de 1 Go si le slot SD est retiré pour le module
  MeshCore) : géométrie jusqu'au z16 (`--gzmax`), z17 = tuiles d'étiquettes seules (noms de rues
  du z17 sur la géométrie z16 agrandie ; octet haut des flags de l'en-tête = gzmax, lu depuis la
  0.6.8 : une ancienne version afficherait un z17 vide), sans bâtiments, surfaces mini ×4, contours
  de surfaces simplifiés à 1 px (routes à 0,35), chemins gardés. Mayotte 19,3 → 6,4 Mo.
- Noms de rues : MINOR dès z15, SERVICE dès z16 (0.6.8). Les z16-17 font 3/4
  d'une carte complète ; les forêts dominent ensuite (37 %). Estimation France complète ≈ 8 Go.
  Émulation ARM : ~19 ms/tuile en moyenne au z16 (non représentatif du vrai ARM9).
- Pièges corrigés : ne jamais vider le tampon d'arêtes au milieu d'une forme ; garder les arêtes à
  droite de la tuile (elles ferment les segments) ; les disques doivent être fermés (n divise 256).

## Mesures réelles (0.6.1, Mayotte, ⏱ sur 4 tuiles)

z19 : 24 ms/tuile (2762 arêtes) ; z14 : 153 ms moy., 269 pire (65480 arêtes) ; z12 : 70 ms moy.,
132 pire (40877 arêtes). Temps ≈ nombre d'arêtes. Seb : « pas plus lent que le TomTom d'origine ».
Décision : pas d'assembleur pour l'instant.

## 0.8.0 : app MeshCore (compagnon sur UART0)

- Radio : Pro Micro nRF52840 + HT-RA62 (SX1262) avec le firmware compagnon MeshCore patché pour un vrai
  UART (`meshcore/` : patch, README, variantes `ProMicro_companion_radio_serial[_ble]`), 115200 8N1.
  Sur le XL : UART0 sur la rangée de pastilles 2×6 au bord du blindage (vu du TomTom : TX en bas à
  gauche, RX en haut à gauche). Liaison validée dans les deux sens par Seb le 16/12.
- `app/mc.c` : protocole compagnon (v3) sur /dev/ttySAC0, une commande en vol à la fois, pushes
  (0x83 → SYNC_NEXT_MESSAGE, adverts, ACK 0x82). Au branchement : DEVICE_QUERY, APP_START, heure GPS
  (SET_DEVICE_TIME), contacts, canaux 0-39, messages en attente ; batterie de la radio toutes les 30 s.
  Historique : `tt-mesh-ui/meshcore/messages.txt` (une ligne par message, rechargé au démarrage, 400 en mémoire).
  Textes coupés sans casser l'UTF-8 ; limite MeshCore 160 octets (canal : moins « nom: »).
- `app/app_mesh.c` : onglets Discussions (canaux + messages privés, non-lus), Contacts, Relais
  (répéteurs, salons, capteurs ; appui long = fiche), discussion en bulles avec séparateurs de jour,
  état envoi/envoyé/reçu (✓ / ✓✓), clavier AZERTY + accents + couche emoji, compteur d'octets restants.
  Barre d'état : icône et nombre de messages non lus.
- Test sans matériel : `python3 tools/fake_radio.py &` puis le simulateur (vues 16-22 : discussions,
  contacts, relais, discussion, clavier, envoi, emoji).
- Le BLE de la radio peut rester actif (variante `_ble`), mais un seul client doit lire les messages.
- 0.8.1 : emojis en couleur (`app/fonts/tt_emoji_color.c`, 1402 emojis Noto Color Emoji 16 px RGB565A8,
  générés par `tools/mkemoji.py` ; ~1 Mo dans le binaire) ; sélecteurs de variante, ZWJ et teintes de
  peau invisibles. Clavier : touche ▼ et toucher la conversation pour le fermer. Toucher un message de
  canal = réponse « @[nom] ». Son (ACMD_CHIME) + bandeau sur message privé ou mention, réglable
  (`mesh_sound=`). Messages privés : 3 essais (le dernier en flood après RESET_PATH), délai = estimation
  de la radio + 25 %, temps d'ACK affiché. Page Radio (toucher l'en-tête) : nom, annonces flood/0 saut,
  position GPS dans les annonces (`mesh_gps=`, SET_OTHER_PARAMS + SET_ADVERT_LATLON toutes les 5 min si
  déplacement), puissance, PIN BLE, redémarrage, resynchro. Fiche d'un nœud : distance/cap, réinitialiser
  le chemin, supprimer. Heure : sans GPS ni horloge valide, l'heure de la radio (GET_DEVICE_TIME) règle
  le TomTom ; avec le GPS, l'heure part vers la radio toutes les 30 min.
- 0.8.2 : longueur de chemin MeshCore décodée (bits 0-5 = sauts, bits 6-7 = taille du hash - 1, 0xFF =
  aucun chemin) : nombre de sauts juste en hash 2/3 octets ; la fiche du nœud montre la taille du hash.
- 0.8.3 : la calibration du tactile est enregistrée dans `/mnt/flash/tt-mesh-ui.cal` (lue au démarrage)
  avec une copie `/mnt/sdcard/calib.txt` : la carte SD est montée en arrière-plan après le lancement de
  l'UI, donc avant elle n'était jamais relue au redémarrage. Un ancien calib.txt est repris sur la flash.
- 0.8.4 : historique MeshCore (`tt-mesh-ui/meshcore/messages.txt`) : la radio n'est ouverte qu'une fois
  la carte SD montée (ou après 25 s sans carte), l'historique est donc relu au démarrage et rien n'est écrit
  sur le disque RAM sous le point de montage. Fichier ramené aux 400 derniers messages au-delà de 200 Ko.
  Les messages relus n'ont pas de nombre de sauts (MC_HOPS_UNKNOWN).
- 0.9.0 (demandes de Seb) : onglet Radio (4e onglet, plus d'en-tête sur l'écran principal) ; clavier AZERTY
  10 touches par rangée, accents par appui long (popup, on glisse puis on relâche, `kb_vars`), majuscule
  ponctuelle / verrouillée (double appui), effacement qui se répète ; emojis en 6 pages (catégories en bas)
  dont 30 drapeaux : `tools/mkemoji.py` rend aussi les 259 drapeaux de Noto (paires d'indicateurs
  régionaux, code points virtuels 0xF0000 + 26*a + b, choisis dans get_glyph_dsc grâce à `next`, état
  gardé car LVGL dessine sans `next`). Répétitions des messages de canal : PUSH_LOG_RX_DATA (0x88), paquet
  GRP_TXT déchiffré (AES-128, 1er bloc, `app/mc_crypto.c`) avec le secret du canal, horodatage = notre
  message → « répété N× · k sauts ». Privés : « reçu · 0,8 s », « envoyé · en attente », « non reçu ».
  Régions : CMD_SET/GET_DEFAULT_FLOOD_SCOPE (63/64), clé = SHA-256("#nom")[0..15], noms déjà utilisés dans
  `/mnt/flash/tt-mesh-ui.regions`. Barre d'état plus haute (32 px XL, 26 px ONE), palette plus claire
  (bleu ardoise, `COL_MINE`, `COL_FAILED`).
- 0.9.1 : emojis comme la T-Watch Ultra de Seb (dépôt armSeb/Twatch-ultra, main/emoji.c) : Twemoji
  (CC BY 4.0), 1949 emojis sans teinte de peau, drapeaux, keycaps, séquences ZWJ, en 18 et 24 px RGB565A8
  deflate (`app/fonts/tt_emoji_pack.c` par `tools/mkemoji.py`, 2,2 Mo), décompressés à la demande par
  lodepng (LV_USE_LODEPNG 1), cache de 256 images par taille (`app/emoji.c`). `emoji_text()` remplace
  les séquences par U+F0000 + index ; à utiliser (emoji_label_set_text) pour tout texte venant du
  réseau. Les emojis simples et les drapeaux s'affichent aussi sans conversion (zone de saisie, touches).
  Touche 💬 au clavier : messages rapides de la montre. tt_emoji_color.c (Noto) supprimé.
- 0.9.3 (demandes de Seb du 17/12) :
  - Régions par canal : le firmware n'a qu'une portée de flood ; avant chaque envoi dans un canal qui a la
    sienne, CMD_SET_FLOOD_SCOPE_KEY (54, clé 16 octets ; [54,0] = retour au défaut, [54,1] = sans région),
    puis retour au défaut. Choix enregistrés par nom de canal dans `/mnt/flash/tt-mesh-ui.chregions`
    (« canal\trégion », « - » = aucune). Bandeau en haut d'un canal (région) → page du canal : comme la
    radio / aucune / régions connues / nouvelle / découvrir / quitter le canal.
  - Région d'un message reçu : PUSH_LOG_RX_DATA, flood « transport » (route 0) : code = 2 premiers octets
    de HMAC-SHA256(clé, type || payload) (0→1, FFFF→FFFE, `mc_hmac_sha256`), essayé avec chaque région
    connue ; sinon un dictionnaire de ~130 noms (pays, régions, départements, villes) toutes les 3 s au plus.
    Le GRP_TXT déchiffré donne (canal, horodatage) pour retrouver le message (rx_reg[32]). « · #landes » ou
    « · région inconnue » dans la bulle ; 7e champ de l'historique (« - » aucune, « ? » inconnue).
  - Découverte : SEND_ANON_REQ (57) type 0x01 (régions) aux répéteurs au chemin connu, chemin de retour =
    le nôtre inversé ; réponse PUSH_BINARY_RESPONSE 0x8C [tag4][horloge4]["nom,nom,"]. Régions dans
    `mc.regions` (MC_RG_USER/RADIO/REPEATER/HEARD, nb de relais, nb de paquets entendus),
    `/mnt/flash/tt-mesh-ui.regions`.
  - Rejoindre un canal #mot-clé (clé = SHA-256("#nom")[0..15], CMD_SET_CHANNEL 32) ; quitter (nom vide).
  - Historique : 6000 messages en mémoire (fichier ramené à 6000 au-delà de 3 Mo, écrit par tampon vidé
    chaque seconde). Discussion : 40 derniers messages (tous les non-lus au moins, ligne « N nouveaux
    messages », ouverture dessus), les plus anciens par 30 en arrivant en haut (position gardée), bouton
    ↓ N quand on lit plus haut. LVGL sur le tas C (LV_STDLIB_CLIB) : plus de limite de 768 Ko.
  - Non-lus gardés au redémarrage (`tt-mesh-ui/meshcore/unread.txt`).
  - Synchro : SYNC_NEXT_MESSAGE passe devant la file (après les canaux), pastille « Synchronisation des
    messages… N » et ⟳ N dans la barre d'état, liste reconstruite au plus toutes les 1,5 s pendant la
    synchro, un seul bandeau à la fin (« N messages reçus, dont k pour vous »).
  - Clavier emoji : le premier emoji d'une page (👍, 😀…) était pris pour la touche de catégorie (même
    texte) : les catégories sont reconnues par position (id 32-37).
  - Vues du simulateur 29-37 ; `tools/fake_radio.py --many N` (synchro lente), régions, découverte, canaux.
- 0.9.4 (retour de Seb) : les bandeaux (toast) n'affichaient que « ... » (LONG_DOT + largeur au contenu) :
  LONG_WRAP. Découverte : les relais sans chemin connu (cas courant : les annonces ne donnent pas de chemin)
  passent d'abord par une découverte de chemin (CMD 52 → PUSH 0x8D), chemin écrit dans la radio
  (CMD_ADD_UPDATE_CONTACT 9) puis demande des régions ; 24 relais au plus, les plus récents ; bandeau de
  bilan à la fin. Régions gardées avec leur origine et leurs compteurs (« nom\tsrc\tnrep\theard »).
- 0.9.5 (remarque de Seb : la 0.9.4 inondait le réseau) : plus de découverte de chemin. Comme sur la
  T-Watch Ultra : seuls les relais joignables en direct sont interrogés : chemin du contact, sinon chemin de
  sa dernière annonce entendue par la radio (CMD_GET_ADVERT_PATH 42 → RESP 22, origine → nous : route =
  inversée, écrite dans le contact de la radio qui n'en avait pas ; retour = tel quel). 12 au plus, les
  plus courts, un toutes les 1,5 s, réponses attendues 15 s après le dernier, appariées par tag (la radio
  relaie aussi les réponses des requêtes précédentes, même format 0x8C).
- 0.9.6 : salons vides au démarrage (retour de Seb). `hw_sd_mounted()` lisait /proc/mounts dans 2 Ko : au-delà,
  la carte paraissait absente (ni historique lu, ni écrit) ; 8 Ko et résultat gardé 2 s (appelé à chaque
  message). Si la carte arrive après l'ouverture de la radio (20 s), `mc_hist_check()` lit l'historique dès
  qu'elle est montée, remet les messages reçus entre-temps après et les écrit ; idem à l'ouverture de l'app ou
  d'une discussion si tout est vide et que le fichier existe. `mc.reload` : la discussion ouverte est refaite.
  Régions : un relais n'annonce que ses régions où il relaie le flood (exportNamesTo(..., REGION_DENY_FLOOD)).
- 0.9.7 (demandes de Seb) : « Relais à portée » (onglet Relais) : découverte de nœuds à 0 saut comme les
  applis (CMD_SEND_CONTROL_DATA 55 [0x80, filtre 1<<2, tag, since] ; réponses PUSH 0x8E [snr, rssi, path_len,
  0x92, snr, tag, clé 32]) ; écoute 30 s ; relais inconnu ajouté à la radio (ADD_UPDATE_CONTACT, chemin
  direct, nom provisoire « Relais xxxxxxxx » jusqu'à son annonce), relais connu sans chemin → direct.
  Classements : Discussions = Public, puis non lus, puis non vides, puis vides, A→Z (sans « # ») ; Relais =
  directs puis plus récents ; Contacts = avec conversation puis plus récents. Recherche rapide (ligne
  « Rechercher » en tête de liste → barre + clavier, filtre au fil de la frappe, sans casse ni accents).
  Icône F002 (loupe) ajoutée aux polices (tools/mkfonts.sh, ICON_SEARCH).
- 0.9.8 (Seb, 18/12) : après une veille profonde, les messages reçus par la radio pendant la veille
  n'étaient pas relus (le PUSH_MSG_WAITING part vers un UART suspendu et se perd). mc_resume() (appelé par
  pm_deep_sleep au réveil, ou si l'horloge murale saute de >30 s par rapport à la monotone) : remet le
  décodeur à zéro, donne l'heure à la radio, vide sa file (SYNC_NEXT en tête, pastille de synchro), second
  essai 4 s après. Filet : SYNC_NEXT toutes les 2 min hors synchro. Test : fake_radio.py --lost T (messages
  en file sans push), /tmp/mc-sim-resume (faux réveil), /tmp/mc-sim-ms (durée du simulateur).

## 0.7.0 : TomTom XL IQ Routes (Livorno)

- Même noyau (la carte Livorno y est), même S3C2412 ; 64 Mo, écran 480×272 (AUO A043FW03V1 sur
  l'appareil de Seb, tfttype 19), GPS BCM4750 « Barracuda » (gpstype 130 → glgps + glconfig.xml),
  pas de Bluetooth, mémoire interne 3,9 Go seulement. La 0.6.8 du ONE y démarrait déjà (telnet OK).
- Interface : taille lue sur /dev/fb ; `SCR_W/SCR_H` = variables, mises en page pensées pour
  320×240 qui grandissent de `DW/DH`. Simulateur : fb.raw de 480*272*2 octets = XL.
- rc : extraction de gltt OU glgps + glconfig.xml (+ libstdc++/libgcc_s de TomTom dans
  `tt-mesh-ui/gllib`), depuis ttsystem.orig (celui d'un ONE convient) puis `/mnt/sdcard/bin` et
  `/mnt/sdcard/9510` (firmwares modifiés). `--ttbl-sec0` prend la section gzip où qu'elle soit
  (le ttsystem du XL met le noyau en premier). Erreurs du démon dans /tmp/gl.err.
- Courant de charge : RPROG 2260 Ω si modelid 35.
- 0.7.1 : patch noyau 0003, le pilote tactile ne connaissait pas l'écran AUO A043FW03V1 (et d'autres
  480×272) et ramenait les appuis à 320×240 : calibration fausse en plein écran sur le XL.
- 0.7.2 : rétroéclairage du XL par /sys/class/backlight/s3c (brightness 0-100, power 0/4) : sur
  Livorno le PWM est sur le timer 1, inversé, avec table ; /dev/pwm pilote le timer 0 (sans effet).
- 0.7.3 : patch noyau 0004, FBIOBLANK (lcdoff) coupe BACKLIGHT_EN et s3c_bl ne le rallumait
  jamais : écran noir après une veille sur le XL. Rallumé dans s3cbl_set_power(UNBLANK).
- 0.7.4 : le BCM4750 du XL renvoie une date antérieure de 1024 semaines (rollover GPS, 2007 en 2026) :
  l'heure n'était jamais réglée (année < 2020). gps.c corrige la date. rc : /tmp/gl.restarts (départs
  et codes de sortie du démon) ; l'écran GPS indique « plus de trames depuis N s » au lieu du log de boot.
- 0.7.5 : calibration du tactile (Paramètres > Affichage, app/calib.c) : 4 cibles en mode brut
  (TS_SET_RAW_ON), bornes recalculées, test avec retour à l'ancien réglage après 20 s, enregistrement
  dans /mnt/sdcard/calib.txt (format ttcalib) ; « Revenir au réglage d'usine » supprime ce fichier.
  Simulateur : vue 15 = écran de calibration. Étude : /mnt/project-files/etudes/one-xl.md.

## 0.6.6

- 0.6.7 : décompresseur du noyau rendu muet (patch 0002), UART0 silencieux au boot (validé par Seb).
- UART0 (`/dev/ttySAC0`, TX = TP17) réservé par Seb à l'interface **MeshCore** (compagnon série) :
  rien ne doit y écrire. Le journal série de la 0.6.5 a été retiré ; journal de démarrage dans
  `/tmp/rc.log` (version, cmdline, réseau USB, SD, GPS). `/etc/version` écrit au build.

## Débogage sans écran 0.6.4

- `/etc/rc` démarre le réseau USB (g_ether, udhcpd, telnetd) **avant** l'UI, sauf `usb_net=0` dans
  `/mnt/flash/tt-mesh-ui.cfg` ; l'UI ne le relance pas si `/sys/class/net/usb0` existe.
- stderr de l'UI dans `/tmp/tt-mesh-ui.log` (tourne à 200 Ko), redémarrages dans `/tmp/tt-mesh-ui.restarts`.
- Sans `/dev/fb` utilisable, l'UI tourne sans écran (framebuffer en mémoire) au lieu de quitter.

## Réglages 0.6.3

- Réseau USB (Ethernet + telnet) actif par défaut, clé `usb_net=` (l'ancienne `usb_debug=0` est ignorée).
- Sauvegarde : si ngffs refuse le rename du .tmp, écriture directe ; l'ancien `ttui.cfg` est supprimé
  dès qu'une sauvegarde réussit (il pouvait être relu à la place) ; nouvel essai si l'écriture échoue.

## Carte 0.6.2

- `map_proc.c` : un processus de rendu forké au démarrage (nice 5, sous l'UI ; l'audio est à -10).
  Cache de 32 tuiles (4 Mo) en mmap partagé anonyme ; requête dans le bloc partagé + 1 octet dans un
  pipe pour réveiller ; l'UI interroge à chaque pas (20 ms). Si fork/mmap échoue ou si le processus
  meurt : rendu sur place comme avant. SIGPIPE ignoré. Tué avant ttn et le redémarrage (umount).
- Aperçus : tuile manquante = tuile 1 à 4 zooms au-dessus agrandie (plus proche voisin), ou les 4
  tuiles du zoom inférieur réduites (moyenne 2×2). Remplacées dès que la vraie tuile arrive.
- ⏱ mesure maintenant dans le processus de rendu (temps réel de rendu, hors UI).

## Prochaines étapes (ordre proposé)

1. Valider la 0.6.2 sur l'appareil. Si le z14 reste gênant : alléger les bâtiments au z14-15
   (mkmap, simple), l'assembleur seulement si un profil montre que le remplissage domine.
2. App Carte : choix de la carte, thème nuit, rotation cap en haut, traces GPX, POI.
3. Plus tard : moteur Navit (routage/recherche) derrière une interface LVGL (Navit = GPLv2 → tout
   le projet en GPLv2 ; licence du dépôt encore à choisir par Seb).
4. Bluetooth sans blob : BCSP + BCCMD (PSKEY baud/horloge 26 MHz/BD addr depuis /mnt/flash/sysfile/mac),
   attache N_HCI (TIOCSETD 0x5423, N_HCI 15, HCIUARTSETPROTO 0x400455C8, BCSP 2), puis page de scan
   (code prêt dans wip/bt.c de l'ancien espace de travail, à réécrire si perdu).
5. LoRa / MeshCore : SX1262 en SPI direct (réveil sur DIO1 → EINT10 via patch de
   `tomtomgo_before_sleep()`), ou nRF52840 compagnon en UART (GPH2/GPH3). Seb préfère SPI direct,
   modules collés sur le blindage. D'abord le chercheur de broches.
6. Pousser sur GitHub (identifiant Seb à demander, auteur anonymisé), choisir la licence.

## Méthode de travail / tests

- `make` (≈ 1 min 30 depuis zéro), `make release`, `make map PBF=...`.
- Simulateur : `qemu-arm build/app/tt-mesh-ui --sim fb.raw <vue>` puis `python3 tools/shot.py fb.raw x.png`.
  Vues : 0 bureau, 1 grille, 2 GPS, 3 satellites, 4 musique, 5 énergie, 6 paramètres, 7 à propos,
  8 réglages rapides, 9 alimentation, 10 fichiers, 11 fuseaux, 12 affichage, 13 heure, 14 carte, 15 calibration,
  16-29 MeshCore (23 onglet Radio, 26 régions, 27 accents, 28 chiffres, 29 messages rapides).
  La vue Carte cherche les `.ttm` dans `/mnt/sdcard` de la machine hôte.
- Toujours monter `VERSION` à chaque livraison (sinon Seb ne distingue pas les images).
- LVGL : un enfant cliquable capte l'appui (`ui_plain()` crée des objets **non** cliquables).
- Ne jamais écrire sur stdout dans le binaire (sortie de `--ttbl-sec0`) : `tt_puts` écrit sur stderr.
- Extinction = `/sys/power/state` « mem », redémarrage = « standby » (reboot(2) laisse l'appareil mort).
