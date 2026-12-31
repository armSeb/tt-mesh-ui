**English** · [Français](maps.fr.md)

# Making a map

The Map app reads `.ttm` files, compiled on a PC from [OpenStreetMap](https://www.openstreetmap.org/) data. Any Linux
machine will do.

<p align="center">
  <img src="images/en/map.png" width="49%" alt="Streets at zoom 16">
  <img src="images/en/map-nodes.png" width="49%" alt="A whole island at zoom 11">
</p>

## A region

1. Download the `.osm.pbf` extract of your region from [Geofabrik](https://download.geofabrik.de/).
2. In the tt-mesh-ui folder:

       pip install osmium shapely pillow
       make map PBF=mayotte-latest.osm.pbf          # -> out/mayotte-latest.ttm

3. Copy the `.ttm` to `tt-mesh-ui/maps/` on the TomTom, or to the root of the card.

The app opens the first map it finds: keep only one there. For scale, the island of Mayotte (11 MB of `.pbf`) takes
under a minute.

## A whole country

    sudo apt install osmium-tool                    # optional, makes it faster
    python3 tools/mkmap/mkmap.py --light --lvgl src/lvgl france-latest.osm.pbf france.ttm

`src/lvgl` comes with the sources: run `make fetch` once if you have not built the project.

| Option | Effect |
|---|---|
| `--light` | much smaller: no buildings, simplified outlines, streets enlarged from zoom 15 with their names |
| `--drop GRASS,PATH` | leaves out meadows and footpaths |
| `--jobs N`, `--mem GB` | processes and memory to use (everything, by default) |

The country is cut into cells, converted in parallel, then merged. A stopped run started again **resumes** where it was.
France on a 4-core Atom with 16 GB: about 13 hours, nearly 3 of them to read the extract, with some 25 GB of free disk
next to the output.

Above 2 GB, a map comes in several files (`france.ttm`, `france.2.ttm`…): copy them all, side by side. On the FAT32
memory of the XL, count on 3.9 GB in all.

## Maps from an older version

Since 1.3.0, maps are compressed, about a third smaller, and need a firmware 1.3.0 or later. An older map converts in
minutes, without the extract:

    python3 tools/mkmap/repack.py france.ttm france-v2.ttm      # --drop works here too

## Sharing a map

Map data is © OpenStreetMap contributors, under the
[ODbL](https://www.openstreetmap.org/copyright): a map you distribute must say so.

File format, renderer and measurements: [Development](development.md#vector-maps).
