[English](user-guide.md) · **Français**

# Guide d'utilisation

Les images viennent de l'interface 480×272 du XL ; le ONE a les mêmes pages sur un écran plus petit. MeshCore a
[son propre guide](messaging.fr.md).

[S'y retrouver](#sy-retrouver) · [Carte](#carte) · [GPS et satellites](#gps-et-satellites) · [Musique](#musique) ·
[Énergie](#énergie) · [Tux Racer](#tux-racer) · [Démo](#démo) · [Histoires et Assistant](#histoires-et-assistant) ·
[Paramètres](#paramètres)

## S'y retrouver

<p align="center">
  <img src="images/fr/desktop.png" width="49%" alt="Bureau">
  <img src="images/fr/apps.png" width="49%" alt="Grille d'applications">
</p>

**Bureau** : l'horloge, un raccourci musique et un raccourci GPS. Toucher **Applications**, ou glisser vers le haut,
pour ouvrir la grille.

**Barre d'état**, en haut de chaque page :

- la **flèche** à gauche revient d'une page ;
- l'**heure** ramène directement au bureau ;
- les **icônes** (messages non lus, volume, GPS, batterie) ouvrent les réglages rapides ;
- le **symbole marche/arrêt** ouvre le menu Alimentation.

<p align="center">
  <img src="images/fr/quick-settings.png" width="49%" alt="Réglages rapides">
  <img src="images/fr/power.png" width="49%" alt="Menu Alimentation">
</p>

**Bouton On/Off** : un appui court éteint et rallume l'écran, un appui long ouvre le menu Alimentation.

| | Veille écran | Veille profonde |
|---|---|---|
| Ce qui s'arrête | l'écran | tout |
| Musique | continue | s'arrête |
| Radio MeshCore | reçoit | reçoit ; les messages sont relus au réveil |
| Réveil par | le bouton, ou un toucher | le bouton seulement |

Les deux viennent aussi d'elles-mêmes après un délai, choisi dans [Paramètres › Veille](#paramètres). La veille
profonde attend tant que la musique joue ou que l'USB est branché.

## Carte

<p align="center">
  <img src="images/fr/map.png" width="49%" alt="Carte autour de la position GPS">
  <img src="images/fr/map-nodes.png" width="49%" alt="Nœuds MeshCore sur la carte">
</p>

Il faut un fichier de carte : voir [Faire une carte](maps.fr.md).

- **Glisser** pour se déplacer, **+** et **−** pour zoomer.
- La **flèche** en bas à droite suit la position GPS (point bleu, avec une pointe dans le sens de la marche). Elle
  s'éteint quand on déplace la carte ; la toucher pour revenir.
- Le **bouton aux personnages** choisit les nœuds MeshCore : relais et contacts, relais seuls, ou rien.
- **Toucher un nœud** donne sa distance, sa direction et sa dernière annonce ; toucher sa fiche ouvre les détails.
  Les nœuds trop proches sont groupés sous un nombre : le toucher zoome, ou les liste s'ils sont au même endroit.
- Le **bouton au compteur** mesure le temps de dessin de l'image, pour les curieux.

## GPS et satellites

<p align="center">
  <img src="images/fr/gps.png" width="49%" alt="GPS">
  <img src="images/fr/satellites.png" width="49%" alt="Satellites">
</p>

**GPS** affiche vitesse, cap, position, altitude et précision (plus le HDOP est bas, mieux c'est). **Satellites**
montre où ils sont dans le ciel et comment chacun est reçu ; les verts servent au calcul de la position.

Le GPS règle aussi l'horloge. On peut le couper dans les réglages rapides pour ménager la batterie.

## Musique

<p align="center">
  <img src="images/fr/music-spectrum.png" width="49%" alt="Spectre et niveau de chaque voie">
  <img src="images/fr/music-tracker.png" width="49%" alt="Vue tracker">
</p>

Lit les modules (`.xm`, `.mod`, `.s3m`, `.it`) de n'importe quel dossier de la carte. Le bouton **liste** ouvre les
dossiers ; les fichiers d'un dossier s'enchaînent. Toucher l'image passe du **spectre** à la **vue tracker**. La
musique continue dans les autres applis et écran éteint.

## Énergie

<p align="center">
  <img src="images/fr/energy.png" width="60%" alt="Énergie">
</p>

Niveau, tension, et la dernière heure en courbe. En charge : le courant mesuré et le temps restant. Sur batterie, le
TomTom n'a pas de capteur de courant : consommation et autonomie sont **estimées** d'après la baisse du niveau, au
bout d'environ 12 minutes.

## Tux Racer

<p align="center">
  <img src="images/fr/tux-menu.png" width="49%" alt="Les cinq pistes">
  <img src="images/fr/tux-race.png" width="49%" alt="Bunny Hill">
</p>

[Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/) et sa physique d'origine, au doigt :

- **à gauche ou à droite** : tourner ;
- **en haut de l'écran** : maintenir pour charger un saut, relâcher pour sauter ;
- **en bas** : freiner.

Attraper des harengs et battre le temps donne jusqu'à trois étoiles. Bunny Hill est intégrée ; les autres pistes, la
musique et les bruitages demandent [`tuxracer.dat`](installation.fr.md#fichiers-sur-la-carte). Compter environ 24
images par seconde sur le XL.

<p align="center">
  <img src="images/fr/tux-river.png" width="49%" alt="Frozen River">
  <img src="images/fr/tux-daggers.png" width="49%" alt="Path of Daggers">
</p>

## Démo

<p align="center">
  <img src="images/en/demo-1.png" width="32%" alt="Sphère géodésique">
  <img src="images/en/demo-2.png" width="32%" alt="Tunnel">
  <img src="images/en/demo-3.png" width="32%" alt="Nœud chromé">
  <img src="images/fr/demo-4.png" width="32%" alt="Ondes">
  <img src="images/en/demo-5.png" width="32%" alt="Paysage voxel">
  <img src="images/en/demo-6.png" width="32%" alt="Kaléidoscope">
</p>

*MAILLAGE* : 5 min 42 et 11 scènes dans l'esprit de la demoscene. Pas de vidéo, pas d'enregistrement : la 3D et le
synthétiseur sont calculés en direct, en entiers seulement. Toucher l'écran affiche les images par seconde, toucher
encore quitte.

## Histoires et Assistant

<p align="center">
  <img src="images/fr/stories.png" width="49%" alt="Choix du héros">
  <img src="images/fr/story.png" width="49%" alt="Une histoire">
  <img src="images/fr/assistant.png" width="49%" alt="Assistant">
  <img src="images/fr/answer.png" width="49%" alt="Une réponse">
</p>

Deux petits modèles de langage qui tournent **sur le TomTom même** : rien n'est envoyé nulle part. Les deux ne parlent
qu'anglais.

- **Histoires** invente une histoire pour enfants à partir d'un héros, ou du début que l'on tape. Sur le XL, il écrit
  environ 7 tokens (morceaux de mots) par seconde.
- **Assistant** répond à des questions courtes. Il est lent (un peu moins d'un token par seconde) et **se trompe
  souvent** : une curiosité, pas une source d'information. Il lui faut les 64 Mo du XL.

Ils demandent [`stories.dat` et `assistant.dat`](installation.fr.md#fichiers-sur-la-carte). Les vitesses visibles sur
les images sont celles d'un PC.

## Paramètres

<p align="center">
  <img src="images/fr/settings.png" width="49%" alt="Paramètres">
  <img src="images/fr/sleep.png" width="49%" alt="Veille">
</p>

| Page | Ce qu'elle contient |
|---|---|
| Affichage | luminosité, calibration du tactile |
| Son | volume |
| Veille | délai de veille écran et de veille profonde, réveil par le tactile, Bluetooth de la radio coupé en veille profonde |
| GPS | marche / arrêt, état du récepteur |
| Bluetooth | la puce du ONE ; son pilote libre est encore en cours d'écriture |
| Date et heure | fuseau (22), heure d'été automatique |
| Langue · Language | anglais ou français ; l'interface redémarre, messages et réglages sont gardés |
| Réseau USB | Ethernet par USB et telnet (`192.168.2.10`) |
| À propos | version, modèle, mémoire, durée de marche |

**Calibrer le tactile** : toucher les quatre cibles avec un objet fin, vérifier que le point suit le doigt, puis
Enregistrer. Sans réponse, l'ancien réglage revient au bout de 20 secondes.
