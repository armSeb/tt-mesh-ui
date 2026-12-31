[English](building.md) · **Français**

# Compilation

Une seule commande compile le noyau, BusyBox et l'interface, et signe l'image. Les sources sont épinglées et récupérées
sur GitHub par `scripts/fetch.sh` (les serveurs GPL de TomTom n'existent plus).

## Sous Debian, Ubuntu ou Mint

    sudo apt install build-essential git python3 zip patch gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386
    git clone https://github.com/armSeb/tt-mesh-ui && cd tt-mesh-ui
    make                                      # environ 2 minutes la première fois

`libc6-i386` est là parce que la toolchain TomTom est faite de programmes x86 32 bits.

| Résultat | Ce que c'est |
|---|---|
| `out/ttsystem` | le système complet, à [installer](installation.fr.md) |
| `out/ttn` | l'interface seule : un `ttsystem` officiel la lance depuis la racine de la carte à la place de la navigation |

## Avec Docker

    docker build -t tt-mesh-ui-build docker/
    docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make

## Cibles

| Commande | Effet |
|---|---|
| `make install DEST=/media/$USER/INTERNAL` | copie sur le TomTom branché, après avoir sauvegardé `ttsystem.orig` |
| `make release` | `out/tt-mesh-ui-<version>.zip` et `SHA256SUMS` |
| `make fetch`, `kernel`, `busybox`, `ttui` | une seule partie |
| `make map PBF=…` | une [carte](maps.fr.md) |
| `make clean`, `make distclean` | supprime les résultats, ou les sources aussi |

## Fichiers facultatifs

Ils vont dans le dossier `tt-mesh-ui` du TomTom. Ils ne sont pas dans le dépôt.

| Commande | Produit | À partir de |
|---|---|---|
| `make tuxracer ETR=chemin/etr-0.8.4` | `out/tuxracer.dat` | les sources d'[Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/) 0.8.4 |
| `make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin` | `out/stories.dat` | [tinyllamas](https://huggingface.co/karpathy/tinyllamas) et [llama2.c](https://github.com/karpathy/llama2.c) |
| `make assistant MODEL=Supra2.5-Pro-Instruct/` | `out/assistant.dat` | [Supra2.5-Pro-Instruct](https://huggingface.co/SupraLabs/Supra2.5-Pro-Instruct) |

Il leur faut `pip install numpy`, avec en plus `pillow` et ffmpeg pour Tux Racer, et `"tokenizers<1"` pour l'assistant.

## Ce qu'il y a dedans

- **Noyau** : TomTom GPL 2.6.13 (golinux-tt1114405) avec le patch OpenTom (fréquence variable, gadget USB) et
  `patches/kernel/` (bouton On/Off, UART0 muet, tactile et rétroéclairage du XL), compilé avec le gcc 3.3.4 et la glibc
  2.3.2 de TomTom (OABI).
- **BusyBox** 1.22.1 complet (346 commandes).
- **tt-mesh-ui** : LVGL 9.2 et libxmp, un seul programme statique compilé avec `arm-none-eabi-gcc`.
- Un `/etc/rc` rapide, une image initramfs faite sans droits root, et la signature TTBL du `mkttimage` d'OpenTom.

Origines et licences : [THIRD_PARTY.fr.md](../THIRD_PARTY.fr.md).

## GitHub Actions

`.github/workflows/build.yml` compile chaque pull request et chaque push sur `main`, et garde le résultat en artefact. Un
tag `vX.Y.Z` publie une release avec `ttsystem`, l'archive et les sommes SHA-256.
