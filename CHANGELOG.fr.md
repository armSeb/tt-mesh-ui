[English](CHANGELOG.md) · **Français**

# Historique des versions

## 1.8.2 — Nouvelle documentation, en images

- Documentation réécrite, en anglais et en français : installation, guide d'utilisation, messages MeshCore, cartes,
  compilation, avec des images de la vraie interface. L'archive des releases la contient désormais.
- `tools/screenshots.py` refait toutes les images avec le simulateur.
- Simulateur : batterie avec une heure d'historique, messages d'exemple dans la langue de l'interface, position GPS
  lue dans un fichier. Rien ne change sur l'appareil.

## 1.8.1 — réveil par le tactile désactivable

- Paramètres › Veille › **Réveil par le tactile** : désactivé, seul le bouton On/Off rallume l'écran. Activé par défaut.

## 1.8.0 — Assistant : un modèle généraliste, en 4 bits

- Nouvelle appli **Assistant** : Supra2.5 Pro (65 millions de poids) répond à des questions courtes, en anglais, sur le
  TomTom même. Il est lent et se trompe souvent : une curiosité, pas une source d'information. Pour le XL (64 Mo) ; le
  ONE n'a pas assez de RAM.
- Le modèle est `assistant.dat` (36 Mo), à copier dans `tt-mesh-ui/` sur la carte mémoire. Il est chargé pendant que
  l'on tape la question.
- Moteur : poids sur 4 bits avec une échelle pour 32 (arrondis par GPTQ), modèles de type Qwen3, contexte gardé en
  octets, et découpage en tokens par paires d'octets de ces modèles.
- `tt-mesh-ui --chat-bench "question"` chronomètre une réponse et affiche la mémoire restante, par telnet.

## 1.7.0 — Histoires : un modèle de langage sur le TomTom

- Nouvelle appli **Histoires** : un tout petit modèle de langage (TinyStories 15M, type Llama) invente une histoire en
  anglais, mot après mot, avec le nombre de tokens par seconde. On choisit un héros ou on tape le début. Rien ne sort
  du TomTom.
- Le modèle est `stories.dat` (8 Mo), à copier dans `tt-mesh-ui/` sur la carte mémoire ; il est projeté en mémoire
  depuis la carte, et n'occupe rien quand l'appli est fermée.
- Le moteur (`app/llm/`) n'utilise que des entiers : poids sur 8 bits, multiplications ARMv5TE. Les 32000 tokens du
  modèle d'origine sont réduits aux 5109 qu'il utilise vraiment, ce qui divise le travail par deux.
- `tt-mesh-ui --llm-bench` écrit une histoire et la chronomètre, par telnet.

## 1.6.5 — mer près de la fin d'un trait de côte

- mkmap : un trait de côte qui s'arrête dans une tuile (coupé par la limite de l'extrait, par
  exemple la France à la frontière espagnole) ne peint plus toute la tuile en mer (Biarritz / Bayonne
  au z9) ni en terre : il est prolongé tout droit jusqu'au bord de la tuile. Il faut reconvertir la
  carte pour en profiter.

## 1.6.4 — Tux Racer : un sol plus léger

- Mesuré sur le XL avec la 1.6.3 : 49 ms par image, dont 30 pour le sol (20 en 1.6.2).
- Les cellules, les triangles et les points du sol sont maintenant traités tour à tour, par quelques dizaines : le
  code de chaque étape tient dans le cache d'instructions de 8 Ko du processeur.
- Les faces cachées sont écartées plus tôt, le sol à plus de 34 m n'a plus de texture, et les détails noyés dans la
  brume sont davantage simplifiés.

## 1.6.3 — Tux Racer : des pics bien pleins

- Path of Daggers : les pics ne paraissent plus transparents. Loin du départ, une erreur d'arrondi sur la longueur
  de la piste faisait dessiner dans le mauvais ordre le sol autour de la caméra.
- Les pics n'apparaissent et ne disparaissent plus au loin : le sol n'est simplifié que là où cela ne se voit pas.
- Les murs tout près de la caméra ne sont plus ouverts, et le sol est complet quand la vue se retourne vers le haut
  de la pente.
- Tux n'est plus coupé par le relief raide sur lequel il glisse.

## 1.6.2 — Tux Racer : ciel et sol plus rapides

- Mesuré sur le XL avec la 1.6.1 : 49 ms par image, dont 35 pour le ciel (12) et le sol (23).
- Le ciel n'est dessiné que là où le sol ne le cache pas, et calculé sur une grille plus large.
- Les points partent en mémoire huit par huit ; les arbres et les harengs sont dessinés par morceaux opaques,
  sans tester chaque point ; le relief vu par-dessous est ignoré.

## 1.6.1 — Tux Racer : bruitages à l'heure

- Les bruits des harengs et des arbres arrivaient environ 0,7 s en retard : le pilote du son met 64 Ko en
  file d'attente. Le jeu n'y garde plus qu'environ 8 Ko, soit un retard d'environ 0,14 s.
- L'écran de pause affiche le temps par image de chaque étape (calcul, ciel, sol, Tux, copie).

## 1.6.0 — Tux Racer : cinq pistes, musique, plus fluide

- Les cinq **pistes classiques** du jeu : Bunny Hill, Twisty Slope, Bumpy Ride, Frozen River et Path of
  Daggers, au choix dans un menu. Les objectifs d'origine (harengs et temps) donnent une à trois étoiles ;
  les meilleurs temps et les étoiles sont gardés (`etr_best=`).
- **Musique et bruitages** d'origine : course, victoire, défaite, glisse sur la neige, la glace et la
  roche, arbres, harengs. Un bouton du menu les coupe (`etr_sound=`). Une musique déjà lancée dans
  l'app Musique continue à la place.
- Bunny Hill est intégrée. Les autres pistes et le son sont dans **`tuxracer.dat`** (3,6 Mo), à copier dans
  `tt-mesh-ui/` ou à la racine de la carte ; la musique y est lue au fur et à mesure. `make tuxracer` le fabrique.
- **Image plus rapide** : environ un tiers de calcul en moins par image dans le simulateur (plus de
  divisions dans le moteur, pixels écrits deux par deux, relief hors de l'image ignoré).
- Les pistes de plus de 655 m de long ou 256 m de dénivelé ne débordent plus.

## 1.5.0 — Extreme Tux Racer (essai)

- Tuile **Tux Racer** : premier essai de portage d'[Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/)
  0.8.4, avec sa vraie piste Bunny Hill, ses textures, Tux et la physique de glisse d'origine. OpenGL est
  remplacé par un petit moteur logiciel (en entiers, relief simplifié avec la distance, même brouillard à 75 m).
- Au doigt : à gauche ou à droite pour tourner, en haut de l'écran pour charger un saut, en bas pour freiner ;
  Tux rame tout seul à basse vitesse. Les images/s restent affichées, et le temps par étape va dans le journal.
- Pas encore de son, et une seule piste.

## 1.4.0 — les nœuds MeshCore sur la carte

- La **Carte affiche les relais, salons, capteurs et contacts MeshCore** qui annoncent une position,
  avec une icône et une couleur par type, et leur nom quand il y a la place. Les nœuds trop proches
  sont regroupés sous leur nombre : le toucher zoome jusqu'à les séparer, ou en donne la liste quand
  ils sont au même endroit.
- Toucher un nœud affiche sa distance, sa direction et sa dernière annonce ; toucher cette fiche ouvre
  ses détails.
- Nouveau bouton : relais et contacts, relais seuls, ou rien (mémorisé, `map_mesh=`).
- Détails d'un nœud : « Voir sur la carte ».
- Carte : un doigt qui tremble pendant un appui ne la déplace plus. Les distances sous 10 km utilisent
  la virgule en français.

## 1.3.0 — cartes compressées

- **Cartes environ un tiers plus petites** (format 2) : tuiles compressées par blocs (xz) et noms de
  rues stockés en compact, avec la même image. Le firmware lit toujours les anciennes cartes ; les
  cartes au format 2 demandent ce firmware (`MKMAP_FORMAT=1` fait des cartes pour un plus ancien).
- `tools/mkmap/repack.py` : convertit une carte existante au format 2 en quelques minutes, sans
  relire l'extrait OpenStreetMap ; `--drop GRASS,PATH` retire des classes (aussi pour mkmap).
- Cartes `--light` : géométrie jusqu'au z15 (dessinée agrandie aux z16-17, avec leurs noms de rues)
  et noms de rues répétés moins souvent.

## 1.2.0 — majuscules automatiques, veille profonde, télémétrie radio

- Clavier des messages : majuscule automatique en début de message, après le `@[nom]` d'une réponse
  (comme sur la T-Watch Ultra) et après `. ! ?`. Maj donne toujours une minuscule ; le verrouillage
  majuscules n'est pas touché.
- « Éteindre » devient **Veille profonde** (menu Alimentation, paramètres) : c'est une mise en veille,
  et la radio MeshCore continue de recevoir.
- Réglage pour **couper le Bluetooth de la radio pendant la veille profonde**, rallumé au réveil
  (Paramètres › Veille, ou l'onglet Radio). Demande le nouveau patch du compagnon
  `meshcore/0002-*.patch` (`get ble`, `set ble on|off`, rallumé tout seul après 12 h ; aussi `start dfu`
  pour une mise à jour OTA par Bluetooth).
- L'horloge de la radio prend l'heure du GPS dès que le GPS a un fix (avant : seulement après 30 min
  de marche), puis toutes les 30 min. Une radio en avance la refuse (MeshCore ne recule jamais) :
  l'onglet Radio indique de combien.
- **État et télémétrie** d'un répéteur, d'un salon ou d'un capteur (fiche du nœud) : connexion
  (invité, ou mot de passe gardé en flash), état (batterie, durée de marche, bruit de fond, signal,
  paquets, temps d'antenne) et mesures Cayenne LPP.

## 1.1.0 — cartes d'un pays entier

- `mkmap.py` convertit un pays entier (la France, 4,8 Go de `.pbf`) sur un PC ordinaire : au-delà de
  300 Mo, l'extrait est découpé selon la grille des tuiles et les cellules sont converties en
  parallèle sur tous les cœurs, en mémoire bornée (`--jobs`, `--mem`), puis fusionnées en une seule
  carte, sans raccord visible. Un calcul interrompu reprend où il en était.
- Mer reconstruite à partir de côtes qui s'arrêtent à une frontière (extrait d'un pays), plus
  seulement d'îles.
- La pleine mer n'est plus stockée à chaque zoom : le TomTom la dessine depuis le zoom au-dessus.
- Le TomTom lit l'index des tuiles sur la carte au lieu de le charger (des millions de tuiles), et
  ouvre les cartes coupées en plusieurs fichiers au-delà de 2 Go (`france.ttm`, `france.2.ttm`...).
  Les cartes faites par ce `mkmap.py` demandent la 1.1.0 ; les anciennes s'ouvrent toujours.

## 1.0.0 — première release publique

- Interface en **anglais et en français** : Paramètres › Langue · Language. Une nouvelle installation
  démarre en anglais, une configuration existante reste en français. Dates, nombres, points cardinaux,
  messages rapides et clavier (QWERTY / AZERTY) suivent la langue.
- Démo « MAILLAGE » façon demoscene (grille d'applications).
- Documentation bilingue, `CLAUDE.md`, licence (GPL v2 ou ultérieure) et liste des composants tiers.

## 0.9.x — MeshCore complet

- 0.9.10 / 0.9.9 : démo « MAILLAGE » (3D, synthé maison, 5 min 42).
- 0.9.8 : les messages reçus par la radio pendant une veille profonde sont relus au réveil.
- 0.9.7 : relais à portée (découverte à 0 saut), classements des listes, recherche rapide.
- 0.9.3 à 0.9.6 : région par canal, région des messages reçus, découverte des régions auprès des
  relais joignables en direct, rejoindre / quitter un canal #mot-clé, historique de 6000 messages,
  ligne « nouveaux messages », synchronisation visible, non-lus gardés au redémarrage.
- 0.9.2 : BusyBox complet (346 applets).
- 0.9.1 : emojis Twemoji en couleur (drapeaux, séquences ZWJ, keycaps), messages rapides.
- 0.9.0 : onglet Radio, clavier AZERTY avec accents par appui long, répétitions des messages de canal,
  régions, palette plus claire.

## 0.8.x — appli MeshCore

- 0.8.4 : historique MeshCore gardé au redémarrage.
- 0.8.3 : calibration du tactile gardée dans la flash.
- 0.8.2 : longueur de chemin MeshCore avec hash de 2 ou 3 octets.
- 0.8.1 : emojis en couleur, réponses, son, réessais des messages privés, page Radio, heure de la radio.
- 0.8.0 : appli MeshCore, radio compagnon sur l'UART0 (`/dev/ttySAC0`).

## 0.7.x — TomTom XL IQ Routes

- 0.7.5 : calibration du tactile dans Paramètres › Affichage.
- 0.7.4 : rollover de semaine GPS du BCM4750, journal des redémarrages de glgps.
- 0.7.1 à 0.7.3 : tactile, rétroéclairage et retour de veille de l'écran 480×272.
- 0.7.0 : prise en charge du XL (Livorno, 480×272, GPS glgps, images noyau en premier).

## 0.6.x — premières versions

- 0.6.8 : noms de rue sur les cartes allégées.
- 0.6.7 : décompresseur du noyau muet, UART0 libre pour MeshCore.
- 0.6.4 / 0.6.3 : réseau USB par défaut, fonctionnement sans écran, sauvegarde des réglages fiabilisée.
- 0.6.2 : carte rendue dans un processus séparé, cache de 32 tuiles, aperçus de zoom.
- 0.6.1 : interface système libre pour le TomTom ONE (CORK), compilée depuis les sources.
