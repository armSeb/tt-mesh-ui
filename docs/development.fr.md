[English](development.md) · **Français**

# Développement

Comment le projet est construit, comment le tester sans appareil, et ce qu'il faut savoir avant de
modifier l'interface. Les règles courtes sont dans [CLAUDE.md](../CLAUDE.md). Pour compiler : [Compilation](building.fr.md).

## Arborescence

```
Makefile            make (ttsystem), make release, make map PBF=..., make maprender, make install DEST=
VERSION             version affichée dans À propos, montée à chaque livraison
scripts/fetch.sh    sources épinglées (noyau, BusyBox, LVGL, libxmp, toolchain TomTom)
patches/kernel/     0001 bouton On/Off, 0002 décompresseur muet (UART0 libre),
                    0003 tactile des écrans 480×272, 0004 rétroéclairage du XL après une veille
patches/busybox/    BusyBox 1.22.1 avec les en-têtes du noyau 2.6.13
config/             configs noyau et BusyBox, nœuds /dev
rootfs/etc/rc       démarrage : réseau USB, SD en tâche de fond, extraction du démon GPS, boucle de l'UI
app/                interface (binaire statique arm-none-eabi, newlib, appels système OABI maison)
  main.c            framebuffer, tactile, boucle ; options --sim, --lang, --render, --map-bench, --ttbl-sec0
  ui.c              barre d'état, bureau, grille, pile de vues, réglages rapides, menu Alimentation
  i18n.h            TR("français", "English") : toutes les chaînes affichées
  app_*.c           applis : mesh (MeshCore), map, gps (+ satellites), music, energy, settings
  mc.c mc_crypto.c  protocole compagnon MeshCore, historique, régions ; SHA-256, AES, HMAC
  emoji.c           Twemoji : séquences → glyphes, décompression à la demande
  map_proc.c        processus de rendu des tuiles (cache partagé de 32 tuiles)
  map/ttmap.c       moteur de rendu vectoriel (entiers, anticrénelé), le même que sur PC
  demo/             démo « MAILLAGE » : gfx.c (rendu 8 bits), scenes.c, synth.c + song.h, demo.c
  etr/              portage d'Extreme Tux Racer : etr.c (jeu, scène), phys.c, course.c, r3d.c (rendu), snd.c, pack.c, etr_data.c
  app_stories.c     Histoires et Assistant : pages et processus qui écrit ; llm/llm.c : le modèle de langage, en entiers
  hw.c power.c gps.c audio.c tz.c tt_util.c tt_sys.h
  fonts/            polices générées (tools/mkfonts.sh, tools/mkemoji.py)
meshcore/           patch du firmware compagnon (UART matériel)
tools/              mkttimage (signature TTBL), mkinitramfs.py, ttsystem_extract.py, mkfonts.sh,
                    mkemoji.py, shot.py, screenshots.py (doc), fake_radio.py, mkmap/ (cartes)
docker/             environnement de compilation reproductible
.github/workflows/  compilation à chaque push, release sur tag vX.Y.Z
```

## L'interface

- Binaire **statique** compilé avec un gcc moderne (`arm-none-eabi`, newlib) pour un noyau 2.6.13 en
  **OABI** : pas de libc à l'exécution, les appels système passent par `app/tt_sys.h`
  (`swi 0x900000+NR`). La glibc de la toolchain TomTom ne sert qu'à BusyBox.
- Taille de l'écran lue sur `/dev/fb` : `SCR_W/SCR_H` sont des variables. Les mises en page sont
  pensées pour 320×240 et grandissent de `DW/DH` (480×272 sur le XL).
- Vues empilées : bureau → grille → appli → sous-pages (`ui_push_page`). Une appli construit sa page
  à la première ouverture (démarrage rapide). `tick` est appelé toutes les 500 ms tant qu'elle est visible.
- Trois processus : l'UI, l'audio (forké tôt, priorité -10, possède `/dev/dsp`) et le rendu de carte
  (nice 5, cache de 32 tuiles en mmap partagé). Si un fork échoue, le travail se fait sur place.
- Pièges LVGL : un enfant cliquable capte l'appui (`ui_plain()` crée des objets non cliquables) ;
  le texte venant du réseau passe par `emoji_label_set_text()`.
- Ne jamais écrire sur **stdout** (c'est la sortie de `--ttbl-sec0`) : `tt_puts` écrit sur stderr,
  qui finit dans `/tmp/tt-mesh-ui.log`.
- Extinction = `mem` dans `/sys/power/state`, redémarrage = `standby` (`reboot(2)` laisse l'appareil
  sans vie).

## Langues

Chaque chaîne affichée est écrite dans les deux langues : `TR("Paramètres", "Settings")`
(`app/i18n.h`, français d'abord). `TR()` choisit à l'exécution selon `settings.lang` ; dans un
initialiseur statique, garder deux colonnes (`tz.c`, `app_t.name/name_en`) ou deux tableaux
(claviers, messages rapides). Les nombres suivent la langue (virgule décimale en français), les dates
aussi (`tz_date_long`, `tz_date_short`). Changer de langue relance l'interface (`hw_restart_ui`) : les
pages n'ont jamais à être reconstruites. Le processus audio est forké avant la lecture des réglages :
il rend ses erreurs en anglais, traduites par l'appli Musique.

Ajouter une langue : remplacer `TR(fr, en)` par une table indexée par `settings.lang` (ou une macro à
N arguments), ajouter la clé dans `hw.c` (`lang=`) et une ligne dans Paramètres › Langue.

## Simulateur (qemu-arm)

    sudo apt install qemu-user
    head -c 153600 /dev/zero > fb.raw          # 320*240*2 = ONE ; 480*272*2 = 261120 = XL
    qemu-arm build/app/tt-mesh-ui --lang fr --sim fb.raw <vue> [module.xm] [vis]
    python3 tools/shot.py fb.raw capture.png

| Vues | Contenu |
|---|---|
| 0, 1 | bureau, grille d'applications |
| 2, 3, 4, 5 | GPS, satellites, musique, énergie |
| 6, 7, 11, 12, 13, 41, 64 | paramètres : liste, à propos, fuseaux, affichage, date et heure, langue, veille |
| 8, 9, 10, 15 | réglages rapides, menu Alimentation, fichiers musicaux, calibration du tactile |
| 14 | carte |
| 16, 17, 18, 23 | onglets MeshCore : discussions, contacts, relais, radio |
| 19, 21, 25 | un canal, un message en cours d'envoi, messages privés avec nouveaux essais |
| 20, 22, 27, 28, 29, 35, 42 | clavier : lettres, drapeaux, accents, chiffres, messages rapides, emojis, majuscule automatique |
| 24, 43, 44 | détails d'un nœud, télémétrie d'un répéteur (44 : suite) |
| 26, 30, 31 | régions, un canal avec sa région, page d'un canal |
| 32, 33, 34, 38, 39 | trait des nouveaux messages, synchro, anciens messages, recherche, relais à portée |
| 45, 46 | onglet Radio : Bluetooth, horloge |
| 36, 37, 40, 47-50 | essais en direct avec la fausse radio : régions, canal, portée, télémétrie, veille profonde |
| 51-56 | nœuds MeshCore sur la carte (fausse radio avec `--map LAT,LON`, dans la zone du `.ttm`) |
| 57, 58, 59 | Histoires : première page, une histoire, début tapé (il faut `stories.dat`) |
| 60, 61, 62, 63 | Assistant : première page, une réponse, question tapée, sa réponse (il faut `assistant.dat`) |

`--lang en|fr` force la langue (sinon : anglais, aucune configuration sur le PC).

La vue Carte cherche les `.ttm` dans `/mnt/sdcard` de la machine hôte. MeshCore avec une fausse radio :

    python3 tools/fake_radio.py &             # écrit le pty dans /tmp/mc-sim-dev
    qemu-arm build/app/tt-mesh-ui --sim fb.raw 16

`fake_radio.py --map LAT,LON` (40 nœuds autour d'un point), `--many N` (synchro lente), `--lost T` (messages reçus pendant une veille),
`/tmp/mc-sim-resume` (faux réveil), `/tmp/mc-sim-ms` (durée du simulateur), `/tmp/mc-sim-nmea` (trames NMEA : une autre
position GPS).

Autres outils : `tt-mesh-ui --render module.xm out.raw 9` (décodage audio),
`tt-mesh-ui --map-bench carte.ttm 16 <lon> <lat>` (temps de rendu, sur l'appareil),
`tools/ttsystem_extract.py` (contenu d'un ttsystem).

Démo : `qemu-arm build/app/tt-mesh-ui --lang en --demo-shot fb.raw 100000` (image à t = 100 s),
`tt-mesh-ui --demo-bench [320 240 60]` (ms par image et par scène, sur l'appareil),
`make -C tools/demo` puis `DEMO_LANG=en tools/demo/preview video 320 240 25 > f.rgb` et
`tools/demo/preview wav > m.raw` (vidéo et musique sur PC, à assembler avec ffmpeg).

Tux Racer : `qemu-arm build/app/tt-mesh-ui --lang fr --etr-shot fb.raw 9000` (la course après 9 s, conduite
par un pilote automatique ; 0 = écran de départ, -1 = pause, -2 = résultats), `tt-mesh-ui --etr-bench [480 272]`
(ms par étape sur une course entière, sur l'appareil) ; les deux acceptent un numéro de piste (0-4) à la fin, et -3
comme temps = le menu. `make tuxracer ETR=chemin/etr-0.8.4` convertit les sources d'origine en `etr_data.c` et
`out/tuxracer.dat` (magique `ETR1`, nombre d'entrées, puis nom sur 12 octets, position et taille de chacune ; sons en
IMA ADPCM mono 22050 Hz par blocs de 1024 octets).

Histoires : `make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin` produit `out/stories.dat` ; `make llmrun` puis
`build/tools/llmrun out/stories.dat "Once upon a time" 1` exécute le même code entier sur le PC, et
`tt-mesh-ui --llm-bench ["début" [graine]]` sur l'appareil (même texte pour la même graine, et ms par token).

- `stories.dat` (magique `TLM1`) : en-tête de 64 octets (tailles, constantes, positions), tables (2^-x, SiLU, cosinus
  des rotations), textes des tokens, puis les poids : octets `w + 128` dans l'ordre 0 2 1 3, un multiplicateur par
  ligne, le tout aligné sur 32 octets.
- Les activations sont des vecteurs int16 avec un exposant commun (puissance de deux) ; l'état est en int32 avec un
  exposant fixe. Ceux de K et V viennent d'un calibrage sur des histoires écrites par le modèle flottant.
- La dernière étape compare l'état à chaque token du vocabulaire : 9,2 des 15,2 millions de multiplications par token.
  Ne garder que les tokens qui portent 99,95 % de la probabilité (5109 sur 32000) en laisse 7,4 millions en tout.
- L'écriture se fait dans un processus à part (nice 5), un par histoire, arrêté quand la page se ferme et avant un
  démontage de la carte.

Assistant : `make assistant MODEL=Supra2.5-Pro-Instruct/` produit `out/assistant.dat` (magique `TLM2` ; `llmrun` et
`--chat-bench "question"` l'exécutent). Les différences :

- Les poids sont des demi-octets `w + 8`, dans l'ordre 0 2 4 6 1 3 5 7 de chaque mot ; un octet signé donne l'échelle de
  chaque groupe de 32, et un multiplicateur celle de chaque ligne. Ils sont arrondis par GPTQ, sur les réponses du modèle
  lui-même à 75 questions.
- Un second en-tête (96 octets) contient les tokens qui entourent une question, le token de fin et la liste des fusions
  du découpage par paires d'octets. q et k sont normalisés tête par tête (Qwen3). K et V sont des octets : 4 Mo pour
  256 tokens.
- Tout doit tenir en RAM (36 Mo projetés + 4 Mo) : sinon, chaque token relit le fichier sur la carte.
- `mkchat.py --check` écrit les logits flottants, à comparer avec `llmrun --logits`.

## Images de la documentation

    make ttui && python3 tools/screenshots.py            # toutes, dans les deux langues, environ 2 minutes
    python3 tools/screenshots.py --only map,settings     # celles-ci seulement

Le simulateur les dessine dans `docs/images/en` et `docs/images/fr` : relancer le script après avoir modifié un écran,
regarder le résultat, et le committer avec la modification. Les fichiers à mettre dans `/mnt/sdcard` sont listés en tête
du script ; une image dont le fichier manque est laissée telle quelle. Une nouvelle image est une ligne de plus dans la
table `SHOTS`.

## Sur l'appareil

- Le réseau USB démarre avant l'UI (sauf `usb_net=0`) : `telnet 192.168.2.10`.
- Journaux : `/tmp/rc.log` (démarrage), `/tmp/tt-mesh-ui.log` (stderr de l'UI, tourne à 200 Ko),
  `/tmp/tt-mesh-ui.restarts`, `/tmp/gl.err` et `/tmp/gl.restarts` (démon GPS).
- Sans `/dev/fb` utilisable, l'UI tourne sans écran (framebuffer en mémoire) pour garder le réseau.
- `/etc/rc` relance l'UI si elle s'arrête.

## Cartes vectorielles

Faire une carte est expliqué dans [maps.fr.md](maps.fr.md) ; voici comment cela marche.

- `tools/mkmap/mkmap.py` : pbf → classes (`classes.py`), mer reconstruite depuis `natural=coastline`,
  projection Mercator, simplification par zoom, tuiles de 256 px découpées en quadtree, coordonnées
  int16 au 1/16 de pixel en delta + varint, étiquettes placées et dédoublonnées sur PC (les noms de rue
  suivent la route), atlas de glyphes avec halo dans le fichier.
- `--light` (pays entiers) : géométrie jusqu'au z15, z16-17 = étiquettes seules sur la géométrie z15
  agrandie, sans bâtiments, petites surfaces supprimées, contours simplifiés, noms de rue répétés tous
  les max(4 × largeur, 512 px) au lieu de max(2,5 × largeur, 260 px). `--drop GRASS,PATH` retire des
  classes. France `--light` avec les réglages de la 1.1.0 : 3,7 Go, dont 42 % d'étiquettes (les z16-17
  ne sont presque que des étiquettes) et 23 % de forêts, prés et champs.
- `tools/mkmap/repack.py ancienne.ttm nouvelle.ttm [--drop ...]` : réécrit une carte au format 1 au
  format 2 en quelques minutes (sans nouvelle conversion) ; l'image est la même au bit près.
- Mode découpé (`tools/mkmap/split.py`, au-delà de 300 Mo de `.pbf` ou `--split yes`) :
  `osmium tags-filter`, une lecture qui range chaque objet entier et projeté dans des seaux (tuiles
  z11, un fichier par premier zoom de sa classe), puis des cellules = tuiles de la grille, en
  processus séparés (`--jobs`, budget mémoire `--mem`). Une cellule trop grosse pour sa part de
  mémoire ne fait que son ou ses zooms, avec ce qu'ils dessinent, et se découpe en 16 cellules deux
  zooms plus bas. Chaque tuile appartient à une cellule et chaque cellule voit les objets autour
  d'elle entiers, avec leur taille entière pour les règles de taille minimale : pas de raccord. Les
  noms de lieux sont placés une fois pour toute la carte ; un nom de rue n'est gardé que dans sa
  cellule. Dossier de travail `SORTIE.work` : relancé, un calcul reprend.
- Mer : la côte (terre à gauche) coupe un rectangle en faces ; une face est en mer quand le point de
  côte le plus proche l'a à sa droite (terre près d'une côte coupée par le bord de l'extrait). Une
  côte qui s'arrête dans le rectangle est prolongée tout droit jusqu'à son bord, sinon elle ne
  séparerait rien. Les
  tuiles de pleine mer ne sont écrites qu'au zmin et tous les 6 zooms ; le moteur dessine une tuile
  absente depuis son ancêtre le plus proche (jusqu'à 6 zooms, sans étiquettes).
- Format TTMAP 1 : en-tête de 64 octets (magic `TTMAP\1`, zmin, zmax, drapeaux : bit 0 = mer hors de
  la boîte, octet haut = zoom max de la géométrie ; +44 nombre de parties, +45 cette partie, +48
  position des échantillons de l'index, +52 leur pas, 128), table des zooms, index trié (y, x) de 16
  octets par tuile, échantillons (z, y, x d'une entrée sur 128), table des glyphes, bitmaps, puis les
  tuiles (couches : classe, type, nombre, octets ; puis étiquettes : couleur, halo, police,
  glyphes). Le moteur garde les échantillons et lit un bloc de 2 Ko de l'index par recherche (4 blocs
  en cache). Au-delà de 2 Gio, `france.2.ttm`... portent les tuiles suivantes (positions sous 2^31
  pour le `lseek` signé de l'appareil).
- Format 2 (magic `TTMAP\2`, écrit par mkmap depuis la 1.3.0 ; `MKMAP_FORMAT=1` pour un firmware plus
  ancien) : même organisation, mais les tuiles vont par blocs d'au plus 64 tuiles consécutives et
  64 Ko, chacun stocké ainsi : taille compressée (u32), taille brute (u32), puis un flux xz (LZMA2,
  dictionnaire de 64 Ko, sans somme de contrôle) ; le bloc brut commence par la position de chaque
  tuile (u32). Une entrée d'index donne la position du bloc et, dans son champ longueur, la place de
  la tuile dans le bloc (octet haut) et sa longueur (24 bits bas). Étiquettes compactes : numéro de
  glyphe, x et y en écart avec le glyphe précédent (varints zigzag), angle en écart sur un octet.
  Décodé par xz-embedded (mode appel unique) ; 4 blocs décompressés en cache. Mayotte : −31 % (carte
  complète), −35 % (`--light`) ; un gzip du fichier entier donne environ −20 % et ne se lit pas tuile
  par tuile.
- `app/map/ttmap.c` : rasteriseur à balayage non nul, 4 sous-lignes, couverture horizontale exacte,
  union par classe ; traits = quadrilatères + disques, pointillés ; glyphes tournés en bilinéaire.
  Le rendu ARM est identique au bit près au rendu PC (`make maprender`).
- Pièges : ne jamais vider le tampon d'arêtes au milieu d'une forme ; garder les arêtes à droite de la
  tuile (elles ferment les segments) ; les disques doivent être fermés.
- Mesures (ONE, Mayotte) : z19 24 ms/tuile, z14 153 ms en moyenne, z12 70 ms ; le temps suit le nombre
  d'arêtes.

## MeshCore (app/mc.c, app/app_mesh.c)

- Protocole compagnon v3 sur `/dev/ttySAC0`, une commande en vol à la fois, pushes traités à part.
  Au branchement : DEVICE_QUERY, APP_START, heure, contacts, canaux 0-39, messages en attente
  (SYNC_NEXT_MESSAGE passe devant la file). Après une veille : `mc_resume()` relit la file.
- Historique : `tt-mesh-ui/meshcore/messages.txt`, une ligne par message, 6000 en mémoire. Non-lus
  dans `unread.txt`.
- Longueur de chemin : bits 0-5 = sauts, bits 6-7 = taille du hash - 1, 0xFF = aucun chemin.
- Messages privés : 3 essais (le dernier en flood), temps d'ACK affiché. Messages de canal :
  répétitions comptées en déchiffrant nos propres paquets (PUSH_LOG_RX_DATA, AES-128).
- Régions (portée du flood) : clé = SHA-256("#nom")[0..15] ; région par canal posée avant chaque
  envoi (CMD_SET_FLOOD_SCOPE_KEY) ; région d'un message reçu retrouvée par le code de transport
  (HMAC-SHA256) ; découverte auprès des relais joignables en direct seulement (jamais de flood).
- Relais à portée : découverte à 0 saut (CMD_SEND_CONTROL_DATA), écoute 30 s.
- Limite MeshCore de 160 octets par message (canal : moins « nom: ») ; textes coupés sans casser l'UTF-8.

## Polices et emojis

- `tools/mkfonts.sh` (lv_font_conv) : Montserrat + DejaVu Sans + Font Awesome 5 (fournies avec LVGL),
  Noto Emoji en secours. Ajouter une icône : son code dans `FA=` puis une macro `ICON_*` dans
  `app/ui_common.h`.
- `tools/mkemoji.py` : Twemoji en 18 et 24 px (RGB565A8 compressé), drapeaux, keycaps, séquences ZWJ.

## Livrer

Monter `VERSION`, compiler, tester dans le simulateur (les deux tailles d'écran, les deux langues),
ajouter une entrée à `CHANGELOG.md` et `CHANGELOG.fr.md`, et refaire les images de la documentation si un écran a changé. Un tag `vX.Y.Z` sur `main` publie la release.
