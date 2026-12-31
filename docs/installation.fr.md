[English](installation.md) · **Français**

# Installation

tt-mesh-ui tient en un fichier, `ttsystem`, que le TomTom démarre à la place du sien. L'installer, c'est échanger
ce fichier ; revenir en arrière, c'est l'échanger à nouveau.

## 1. Obtenir le fichier

- **Release** : `ttsystem` sur la [page des releases](https://github.com/armSeb/tt-mesh-ui/releases), quand il y en
  a une.
- **Dernière compilation** : connecté à GitHub, l'artefact `tt-mesh-ui` d'une exécution de la
  [page Actions](https://github.com/armSeb/tt-mesh-ui/actions).
- **La vôtre** : `make`, voir [Compilation](building.fr.md).

## 2. Le copier

1. Brancher le TomTom en USB. Il apparaît comme un disque.
2. Renommer son `ttsystem` en `ttsystem.orig`. **Garder ce fichier** : le GPS en a besoin, et c'est lui qui permet
   de revenir en arrière.
3. Copier le nouveau `ttsystem` au même endroit, à la racine du disque.
4. Éjecter le disque, débrancher, appuyer sur reset.

Depuis un dossier de compilation, `make install DEST=/media/$USER/INTERNAL` fait les étapes 2 et 3.

> **TomTom ONE : essayer d'abord sur une carte SD.** Avec une carte insérée, c'est elle qui démarre, et la mémoire
> interne est masquée. Mettre `ttsystem` à la racine d'une carte FAT32, et `ttsystem.orig` à côté pour le GPS.
> Retirer la carte pour retrouver le TomTom d'origine.

## 3. Premier démarrage

<p align="center">
  <img src="images/fr/desktop.png" width="49%" alt="Bureau">
  <img src="images/fr/language.png" width="49%" alt="Choix de la langue">
</p>

Le bureau apparaît en quelques secondes. Ensuite :

- **Langue** : l'interface démarre en anglais. Settings › Langue · Language la passe en français.
- **Heure** : réglée par le GPS à sa première position (ou par la radio MeshCore). Choisir le fuseau dans
  Paramètres › Date et heure.
- **Tactile** : si les appuis tombent à côté du doigt, Paramètres › Affichage › Calibrer le tactile.

<p align="center">
  <img src="images/fr/clock.png" width="49%" alt="Date et heure">
  <img src="images/fr/calibration.png" width="49%" alt="Calibration du tactile">
</p>

## Le GPS et le firmware d'origine

La plupart de ces TomTom ont une puce GPS que seul un programme fermé de TomTom sait piloter (`gltt` sur le ONE,
`glgps` sur le XL). Il n'a pas d'alternative libre et n'est pas distribué ici : au premier démarrage, le TomTom
**l'extrait de son propre firmware d'origine**, `ttsystem.orig`, sur la carte ou en mémoire. Le résultat est gardé
dans le dossier `tt-mesh-ui`.

- Sans le firmware d'origine, tout fonctionne sauf le GPS.
- Le `ttsystem` d'origine d'un ONE convient aussi au XL.
- Les firmwares modifiés qui gardent les programmes en mémoire (`bin/`, `9510/`) sont aussi reconnus.
- Les appareils à puce SiRF n'ont besoin de rien : elle parle directement NMEA.

## Fichiers sur la carte

« La carte » désigne la carte SD d'un ONE, ou la mémoire interne s'il n'y en a pas (toujours le cas sur le XL).
Tout ce qui suit est facultatif et va dans son dossier `tt-mesh-ui`, créé au premier démarrage.

| Fichier | Pour | Taille | D'où il vient |
|---|---|---|---|
| `maps/*.ttm` | Carte | de quelques Mo (une île) à quelques Go (un pays) | [Faire une carte](maps.fr.md) |
| `tuxracer.dat` | Tux Racer : quatre pistes de plus, musique et bruitages | 3,6 Mo | [`make tuxracer`](building.fr.md#fichiers-facultatifs) |
| `stories.dat` | Histoires | 8 Mo | [`make stories`](building.fr.md#fichiers-facultatifs) |
| `assistant.dat` | Assistant (XL) | 36 Mo | [`make assistant`](building.fr.md#fichiers-facultatifs) |

La musique (`.xm`, `.mod`, `.s3m`, `.it`) peut être dans n'importe quel dossier de la carte. L'interface y écrit
aussi : une copie des réglages, l'historique MeshCore, le programme GPS extrait
([liste complète](hardware.fr.md#mémoire-de-masse-et-fichiers)).

## Mettre à jour

Remplacer `ttsystem` par le nouveau et appuyer sur reset. Réglages, messages et cartes restent. **Ne pas renommer
l'ancien fichier de tt-mesh-ui en `ttsystem.orig`** : ce nom est réservé à celui de TomTom.

## Revenir à TomTom

Supprimer `ttsystem`, renommer `ttsystem.orig` en `ttsystem`, appuyer sur reset. Le dossier `tt-mesh-ui` peut être
supprimé.

## En cas de problème

Le TomTom est une carte réseau USB avec telnet, active par défaut, même quand l'écran reste noir : le brancher à un
PC et

    telnet 192.168.2.10

| Ce que l'on voit | Où regarder |
|---|---|
| Rien ne démarre | Appuyer encore sur reset ; remettre `ttsystem.orig` ; vérifier que le fichier a été copié en entier |
| « Aucune carte » | Un fichier `.ttm` dans `tt-mesh-ui/maps/` ou à la racine de la carte |
| Le GPS ne démarre jamais | `tt-mesh-ui/gl.log` : « introuvable » veut dire que le firmware d'origine n'a pas été trouvé |
| Le GPS cherche longtemps | La première position demande un ciel dégagé ; voir l'appli Satellites |
| « Radio MeshCore non détectée » | [Câblage et firmware de la radio](meshcore.fr.md) |
| L'interface redémarre | `/tmp/tt-mesh-ui.log` et `/tmp/rc.log`, par telnet |

Telnet n'a pas de mot de passe : couper le réseau USB dans Paramètres › Réseau USB si le TomTom est branché à un
ordinateur qui n'est pas de confiance.
