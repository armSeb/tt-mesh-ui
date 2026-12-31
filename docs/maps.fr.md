[English](maps.md) · **Français**

# Faire une carte

L'appli Carte lit des fichiers `.ttm`, compilés sur un PC à partir des données
[OpenStreetMap](https://www.openstreetmap.org/). N'importe quelle machine Linux convient.

<p align="center">
  <img src="images/fr/map.png" width="49%" alt="Les rues au zoom 16">
  <img src="images/fr/map-nodes.png" width="49%" alt="Une île entière au zoom 11">
</p>

## Une région

1. Télécharger l'extrait `.osm.pbf` de sa région sur [Geofabrik](https://download.geofabrik.de/).
2. Dans le dossier de tt-mesh-ui :

       pip install osmium shapely pillow
       make map PBF=mayotte-latest.osm.pbf          # -> out/mayotte-latest.ttm

3. Copier le `.ttm` dans `tt-mesh-ui/maps/` sur le TomTom, ou à la racine de la carte SD.

L'appli ouvre la première carte trouvée : n'en laisser qu'une. Pour donner une idée, l'île de Mayotte (11 Mo de `.pbf`)
prend moins d'une minute.

## Un pays entier

    sudo apt install osmium-tool                    # facultatif, plus rapide
    python3 tools/mkmap/mkmap.py --light --lvgl src/lvgl france-latest.osm.pbf france.ttm

`src/lvgl` vient avec les sources : lancer `make fetch` une fois si le projet n'a pas été compilé.

| Option | Effet |
|---|---|
| `--light` | bien plus petit : pas de bâtiments, contours simplifiés, rues agrandies depuis le zoom 15 avec leurs noms |
| `--drop GRASS,PATH` | retire prés et sentiers |
| `--jobs N`, `--mem Go` | processus et mémoire à utiliser (tout, par défaut) |

Le pays est découpé en cellules, converties en parallèle puis fusionnées. Un calcul interrompu puis relancé **reprend**
où il en était. La France sur un Atom 4 cœurs avec 16 Go : environ 13 heures, dont presque 3 pour lire l'extrait, avec
quelque 25 Go de disque libre à côté de la sortie.

Au-delà de 2 Go, une carte est en plusieurs fichiers (`france.ttm`, `france.2.ttm`…) : les copier tous, côte à côte. Sur
la mémoire FAT32 du XL, compter 3,9 Go en tout.

## Cartes d'une version précédente

Depuis la 1.3.0, les cartes sont compressées, environ un tiers plus petites, et demandent un firmware 1.3.0 ou plus
récent. Une ancienne carte se convertit en quelques minutes, sans l'extrait :

    python3 tools/mkmap/repack.py france.ttm france-v2.ttm      # --drop marche aussi ici

## Partager une carte

Les données sont © les contributeurs OpenStreetMap, sous licence
[ODbL](https://www.openstreetmap.org/copyright) : une carte distribuée doit le mentionner.

Format des fichiers, moteur de rendu et mesures : [Développement](development.fr.md#cartes-vectorielles).
