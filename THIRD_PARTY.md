**English** · [Français](THIRD_PARTY.fr.md)

# Third-party components and licences

tt-mesh-ui's own code (the interface in `app/`, the tools in `tools/` unless stated below,
`rootfs/`, `scripts/`, the build files and the documentation) is under the GNU GPL v2 or later:
see [LICENSE](LICENSE). The components below keep their own licences.

## In the `ttsystem` image

| Component | Version / source | Licence | Where |
|---|---|---|---|
| Linux kernel (TomTom golinux-tt1114405 + OpenTom patch) | [LeddaZ/opentom-kernel](https://github.com/LeddaZ/opentom-kernel) `cc70c3e`, + `patches/kernel/` | GPL-2.0-only | kernel, `g_ether` / `s3c24xx_udc` modules |
| BusyBox | 1.22.1, [mirror/busybox](https://github.com/mirror/busybox) `d9e0c43`, + `patches/busybox/` | GPL-2.0-only | `/bin`, `/sbin`, `/usr` |
| GNU C library (TomTom toolchain) | glibc 2.3.2, toolchain `toolchain_redhat_gcc-3.3.4_glibc-2.3.2-20060131a` mirrored by [navit-gps/dependencies](https://github.com/navit-gps/dependencies) | LGPL-2.1-or-later | `/lib` (shared libraries used by BusyBox) |
| LVGL | 9.2, [lvgl/lvgl](https://github.com/lvgl/lvgl) `933b235` (includes lodepng, zlib licence) | MIT | linked into `tt-mesh-ui` |
| libxmp | [libxmp/libxmp](https://github.com/libxmp/libxmp) `5c63c2f` | MIT | linked into `tt-mesh-ui` |
| XZ Embedded | [tukaani-project/xz-embedded](https://github.com/tukaani-project/xz-embedded) `52f2742` | 0BSD | linked into `tt-mesh-ui` (map decompression) and `maprender` |
| newlib, libgcc (arm-none-eabi) | Debian / Ubuntu `gcc-arm-none-eabi`, `libnewlib-arm-none-eabi` | BSD-style licences; GPL-3.0 with the GCC Runtime Library Exception | linked into `tt-mesh-ui` |
| Montserrat | shipped with LVGL | OFL-1.1 | `app/fonts/tt_font_*.c` |
| DejaVu Sans | shipped with LVGL | Bitstream Vera licence (+ public domain changes) | `app/fonts/tt_font_*.c` |
| Font Awesome 5 Free | shipped with LVGL | font: OFL-1.1; icons: CC BY 4.0 | `app/fonts/tt_font_*.c` |
| Noto Emoji (monochrome) | [google/fonts](https://github.com/google/fonts) | OFL-1.1 | `app/fonts/tt_font_emoji.c` |
| Twemoji | [jdecked/twemoji](https://github.com/jdecked/twemoji) | graphics: CC BY 4.0 (© Twitter, Inc. and other contributors) | `app/fonts/tt_emoji_pack.c` |
| Extreme Tux Racer (physics, five courses, textures, sky, Tux model, music, sounds) | 0.8.4, [SourceForge](https://sourceforge.net/projects/extremetuxracer/), `etr-0.8.4.tar.xz` SHA-256 `fa3285cc…4773e5` | GPL-2.0-or-later (© 1999-2001 Jasmin F. Patry, © 2010-2024 The Extreme Tux Racer Team; Tux by Larry Ewing) | `app/etr/` (`etr_data.c` and `tuxracer.dat` made by `tools/etr/mketr.py`) |
| TinyStories 15M (weights) and `tokenizer.bin` | [karpathy/tinyllamas](https://huggingface.co/karpathy/tinyllamas) `0bd21da`, `stories15M.bin` SHA-256 `cd590644…81f49a`; tokenizer from [karpathy/llama2.c](https://github.com/karpathy/llama2.c) | MIT (© 2023 Andrej) | `stories.dat`, made by `tools/llm/mkstories.py`; not in the repository nor in `ttsystem` |
| Supra2.5 Pro Instruct (weights, tokenizer) | [SupraLabs/Supra2.5-Pro-Instruct](https://huggingface.co/SupraLabs/Supra2.5-Pro-Instruct) `78901d9`, `model.safetensors` SHA-256 `1ec50901…5e0463` | Apache-2.0 (© SupraLabs 2026); changed: weights rounded to 4 bits | `assistant.dat`, made by `tools/llm/mkchat.py`; not in the repository nor in `ttsystem` |

Corresponding source: everything above is fetched at the pinned revisions by `scripts/fetch.sh`,
and every change applied to it is in this repository (`patches/`, `config/`). glibc 2.3.2 itself is
available from the GNU project (https://ftp.gnu.org/gnu/glibc/).

## Not distributed

- **TomTom GPS daemons** (`gltt`, `glgps`, `glconfig.xml`, their libraries): closed TomTom / Global
  Locate / Broadcom software. Never shipped: `/etc/rc` extracts them at first boot from the original
  firmware already on the user's own device.
- **Map data**: `.ttm` maps are built by the user from OpenStreetMap extracts. Map data is
  © OpenStreetMap contributors, under the Open Database Licence (ODbL 1.0); the Map app shows the
  attribution.

## Build tools (not in the image)

| File | Origin | Licence |
|---|---|---|
| `tools/mkttimage.c` | OpenTom (Thomas Kleffel, Matthias Kleffel, Christian Daniel, 2004) | GPL-2.0-or-later |
| `tools/blowfish.c`, `blowfish.h` | Paul Kocher, 1997 | LGPL-2.1-or-later |
| `tools/md5.c`, `md5.h` | Colin Plumb, 1993 | public domain |
| TomTom toolchain (gcc 3.3.4, binutils) | navit-gps/dependencies | GPL |

## MeshCore patch

`meshcore/0001-*.patch` modifies [MeshCore](https://github.com/meshcore-dev/MeshCore) and is under
MeshCore's licence, MIT.

## Trademarks

TomTom is a trademark of TomTom N.V.; MeshCore, LVGL and the other names belong to their owners.
This project is neither affiliated with nor endorsed by them.
