[English](README.md) · **Français**

# tt-mesh-ui

**Un système libre pour les vieux GPS TomTom, construit 100 % depuis les sources.** Il transforme un TomTom ONE
ou XL en petit appareil Linux : messages [MeshCore](https://github.com/meshcore-dev/MeshCore) par radio LoRa,
sans aucun réseau, cartes OpenStreetMap, GPS, musique, jeux.

<p align="center">
  <img src="docs/images/fr/desktop.png" width="49%" alt="Bureau avec l'horloge et les raccourcis">
  <img src="docs/images/fr/mesh-chat.png" width="49%" alt="Un canal MeshCore">
  <img src="docs/images/fr/map.png" width="49%" alt="Carte OpenStreetMap et position GPS">
  <img src="docs/images/fr/tux-river.png" width="49%" alt="Tux Racer, piste Frozen River">
</p>

- **Une messagerie maillée** : canaux, messages privés, relais, télémétrie, avec une radio compagnon soudée
  dans le TomTom.
- **Des cartes hors ligne** d'une ville ou d'un pays entier, faites sur votre PC à partir d'OpenStreetMap.
- **Rien de caché** : noyau, BusyBox et interface sont compilés par un seul `make`. Aucun binaire TomTom n'est
  distribué.
- **Rien à perdre** : le firmware d'origine est gardé, et remettre un seul fichier le rétablit.

## Quel TomTom ?

| | TomTom ONE 2nd Edition | TomTom XL IQ Routes |
|---|---|---|
| Modèle / carte | 4N00.005, « CORK » | « Livorno » |
| Écran, mémoire | 320×240, 32 Mo | 480×272, 64 Mo |
| Stockage | carte SD ou mémoire interne | mémoire interne (3,9 Go) |
| Interface, cartes, GPS, musique, jeux | ✓ | ✓ |
| Radio MeshCore | pastille TX connue, RX pas encore trouvée | ✓ dans les deux sens |
| Assistant (modèle de langage) | pas assez de mémoire | ✓ |

Les autres modèles n'ont pas été essayés. Détails : [notes matérielles](docs/hardware.fr.md).

## Pour commencer

1. Obtenir `ttsystem` : depuis les [releases](https://github.com/armSeb/tt-mesh-ui/releases), ou en le
   [compilant](docs/building.fr.md) (environ 2 minutes).
2. Brancher le TomTom en USB, renommer son `ttsystem` en `ttsystem.orig`, copier le nouveau à la place.
3. Débrancher, appuyer sur reset.

Le [guide d'installation](docs/installation.fr.md) explique le reste : premier démarrage, GPS, fichiers
facultatifs, retour en arrière.

## Visite rapide

### MeshCore

<p align="center">
  <img src="docs/images/fr/mesh-chats.png" width="49%" alt="Discussions avec les non-lus">
  <img src="docs/images/fr/mesh-keyboard.png" width="49%" alt="Clavier des messages">
  <img src="docs/images/fr/mesh-repeaters.png" width="49%" alt="Relais connus et relais à portée">
  <img src="docs/images/fr/mesh-telemetry.png" width="49%" alt="État et télémétrie d'un répéteur">
</p>

Canaux et messages privés avec leur état d'envoi, emojis en couleur, messages rapides, régions, relais à portée,
télémétrie, 6000 messages d'historique. La radio continue de recevoir pendant que le TomTom dort.
→ [Utiliser MeshCore](docs/messaging.fr.md) · [Fabriquer la radio](docs/meshcore.fr.md)

### Carte et GPS

<p align="center">
  <img src="docs/images/fr/map-nodes.png" width="49%" alt="Nœuds MeshCore sur la carte">
  <img src="docs/images/fr/satellites.png" width="49%" alt="Satellites visibles">
</p>

Cartes vectorielles anticrénelées jusqu'aux noms de rue, position GPS, et les nœuds MeshCore qui partagent leur
position. → [Faire une carte](docs/maps.fr.md)

### Et aussi

<p align="center">
  <img src="docs/images/fr/music-spectrum.png" width="49%" alt="Lecteur de modules">
  <img src="docs/images/fr/energy.png" width="49%" alt="Batterie et autonomie">
  <img src="docs/images/en/demo-5.png" width="49%" alt="Démo MAILLAGE">
  <img src="docs/images/fr/stories.png" width="49%" alt="Histoires inventées par un tout petit modèle de langage">
</p>

Un lecteur XM / MOD / S3M / IT, une page batterie, *MAILLAGE* (une démo de 5 min 42 calculée en direct), Tux Racer
et ses cinq pistes, et deux petits modèles de langage qui tournent sur le TomTom même.
→ [Guide d'utilisation](docs/user-guide.fr.md)

Sur le TomTom ONE, la même interface tient en 320×240 :

<p align="center">
  <img src="docs/images/fr/one-desktop.png" width="32%" alt="Bureau sur le ONE">
  <img src="docs/images/fr/one-apps.png" width="32%" alt="Applications sur le ONE">
  <img src="docs/images/fr/one-map.png" width="32%" alt="Carte sur le ONE">
</p>

## Documentation

| Pour | Lire |
|---|---|
| L'installer sur un TomTom | [Installation](docs/installation.fr.md) |
| S'en servir | [Guide d'utilisation](docs/user-guide.fr.md) · [Messages MeshCore](docs/messaging.fr.md) |
| Ajouter la radio LoRa | [Radio MeshCore](docs/meshcore.fr.md) · [Notes matérielles](docs/hardware.fr.md) |
| Faire une carte | [Cartes](docs/maps.fr.md) |
| Compiler | [Compilation](docs/building.fr.md) |
| Modifier le code | [Développement](docs/development.fr.md) · [CLAUDE.md](CLAUDE.md) (règles du projet, en anglais) |
| Savoir ce qui a changé | [Historique des versions](CHANGELOG.fr.md) |

## Licence

Le code de tt-mesh-ui est sous **GNU GPL v2 ou ultérieure** ([LICENSE](LICENSE)). Les composants
tiers gardent leur licence (noyau et BusyBox GPL v2, glibc LGPL, LVGL et libxmp MIT, polices OFL,
Twemoji CC BY 4.0…) : voir [THIRD_PARTY.fr.md](THIRD_PARTY.fr.md). Les cartes sont © les contributeurs
OpenStreetMap.

Le GPS de ces appareils a besoin d'un programme fermé de TomTom. Il n'est **pas** distribué ici : le TomTom
l'extrait de son propre firmware d'origine ([comment](docs/installation.fr.md#le-gps-et-le-firmware-dorigine)).

TomTom est une marque de TomTom N.V. Ce projet n'est ni affilié à TomTom ni soutenu par TomTom.
