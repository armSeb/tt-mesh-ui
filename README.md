**English** · [Français](README.fr.md)

# tt-mesh-ui: a free system for the TomTom ONE and XL, built 100 % from source

`tt-mesh-ui` turns a TomTom ONE (2nd Edition, 4N00.005, "CORK" board, S3C2412, 320×240) or a
TomTom XL IQ Routes ("Livorno" board, S3C2412, 480×272, 64 MB) into a small Linux device with an
LVGL touch interface: desktop with a clock, app grid, [MeshCore](https://github.com/meshcore-dev/MeshCore)
(LoRa) messaging, OpenStreetMap vector map, GPS, satellites, tracker-module music player, energy,
settings. The interface is available in **English and French**.

One command builds a signed, bootable `ttsystem`:

* **kernel**: TomTom GPL 2.6.13 (golinux-tt1114405 + OpenTom patch: DVS cpufreq, USB gadget,
  + `patches/kernel/`: On/Off button, silent UART0, XL touchscreen and backlight),
  built with the TomTom gcc 3.3.4 / glibc 2.3.2 toolchain (OABI);
* full **BusyBox** 1.22.1 (346 applets) + glibc 2.3.2 from the toolchain;
* **tt-mesh-ui** (LVGL 9.2 + libxmp): a static binary built with arm-none-eabi-gcc;
* a fast-boot `/etc/rc`, initramfs image made without root privileges;
* TTBL signature (OpenTom's `mkttimage`).

Sources are pinned and fetched from GitHub (`scripts/fetch.sh`). TomTom's GPL servers are gone.

## Features

* **Desktop**: big clock (time zone + summer time), date, music and GPS shortcuts,
  button or swipe up for the app grid.
* **Status bar**: back, time (touch = desktop), unread MeshCore messages, volume, Bluetooth, GPS,
  battery, Power button. Touching the icons opens the **quick settings**: brightness, volume, GPS,
  Bluetooth, USB, sleep.
* **On/Off button**: short press = screen off/on, long press = Power menu
  (screen sleep, deep sleep, restart; the MeshCore radio keeps receiving in deep sleep). Touching
  the screen also wakes it.
* **MeshCore**: LoRa messaging with a companion radio wired to the TomTom's UART
  (see [docs/meshcore.md](docs/meshcore.md)). Chats (channels and private messages), contacts,
  repeaters, bubbles with delivery state (✓ / ✓✓, repeats), QWERTY or AZERTY keyboard with accents,
  emoji and automatic capitals, quick messages, regions (flood scope), repeaters in range, status and
  telemetry of repeaters and sensors, search, history on the SD card, sync after sleep, radio clock
  from the GPS.
* **Map**: OpenStreetMap vector maps compiled on a PC (`make map`), anti-aliased integer rendering in
  a separate process, GPS position, MeshCore repeaters and contacts that advertise a position.
* **GPS** (speed, heading, position, DOP) and **Satellites** (sky view, signal levels).
  The GPS sets the system clock (UTC), copied to the real-time clock.
* **Music**: XM/MOD/S3M/IT modules from the SD card, folder browser, spectrum, per-channel
  VU meters, tracker view.
* **Demo**: "MAILLAGE", a 5 min 42 demoscene-style demo (11 scenes: geodesic sphere and packets,
  tunnel, chrome knots, waves, voxel landscape, cube city, particles, kaleidoscope, meshed globe,
  credits). Everything is computed live, with integers: 8-bit palette 3D engine, and music played by a
  home-made synthesizer in the audio process, the picture following what the speaker plays. Touch the
  screen to see the frame rate, touch again to quit. Sources: `app/demo/`.
* **Tux Racer**: a port of Extreme Tux Racer with its five classic courses, music and sounds, driven with one
  finger. Bunny Hill is built in; copy `tuxracer.dat` to `tt-mesh-ui/` on the card for the rest.
  Sources: `app/etr/`.
* **Stories**: a tiny language model (15 million weights) makes up children's stories in English, on the TomTom
  itself, from a hero or from the opening you type. Copy `stories.dat` (8 MB, `make stories`) to `tt-mesh-ui/`
  on the card. Sources: `app/llm/`.
* **Assistant** (XL): a small general chat model (65 million weights, in 4 bits) answers questions in English, slowly
  and often wrongly. Copy `assistant.dat` (36 MB, `make assistant`) to `tt-mesh-ui/` on the card.
* **Energy**: level, voltage, charge current (LTC3455 PROG pin), estimated draw on battery,
  capacity, runtime, last hour graph.
* **Settings**: display (brightness, touch calibration), sound, sleep, GPS, Bluetooth,
  date and time (22 zones, automatic EU / USA / Australia / New Zealand summer time),
  **language** (English / Français), USB network, about.
* **UTF-8** everywhere: extended Latin, Cyrillic, Greek, symbols, colour emoji
  ([Twemoji](https://github.com/jdecked/twemoji): flags, ZWJ sequences, keycaps).
  The SD card is mounted with UTF-8 file names.
* **USB network**: USB Ethernet + telnet, TomTom at `192.168.2.10`, DHCP `192.168.2.100-102`.

## Language

Settings › **Langue · Language**. The interface restarts in the chosen language within a few seconds
(key `lang=en` or `lang=fr` in `/mnt/flash/tt-mesh-ui.cfg`). A new install starts in English; a
configuration from an earlier (French only) version stays in French. The message keyboard is QWERTY
in English and AZERTY in French.

## No TomTom binary

Everything is built from source and can be redistributed (see [THIRD_PARTY.md](THIRD_PARTY.md)).

* **Touchscreen calibration**: done by the interface itself, from the factory values in
  `/mnt/flash/sysfile/cal`, or calibrated again in Settings › Display.
* **SiRF GPS**: the chip outputs NMEA directly.
* **Global Locate GPS** (`/proc/barcelona/gldetected` = 1, the ONE "CORK"): positions are computed by
  `gltt`, a closed TomTom program with no free alternative. It is not distributed: at first boot,
  `/etc/rc` extracts it from the TomTom's own original firmware (`ttsystem` in the internal memory,
  or `ttsystem.orig` left by `make install`) and keeps it in `tt-mesh-ui/gltt` on the card. Without
  the original firmware, everything works except the GPS.
* **Broadcom BCM4750 "Barracuda" GPS** (`gpstype` = 130, the XL IQ Routes): same with `glgps` and
  `/etc/glconfig.xml`. A ONE's original `ttsystem` also works, copied to the XL as `ttsystem.orig`.
  Modified firmwares that keep the programs in the memory (`bin/`, `9510/`) are found too.
* **Bluetooth** (CSR BlueCore3): the free start-up code (BCSP + BCCMD) is being written.

## Installing a release

1. Download `ttsystem` from the repository's *Releases* page.
2. With the TomTom plugged in over USB: rename the existing `ttsystem` to `ttsystem.orig` (kept for
   the GPS and to go back), copy the new `ttsystem` to the root.
3. Unplug, press reset. To go back to the TomTom firmware: put `ttsystem.orig` back.

With an SD card inserted, the card boots first: everything can be tried without touching the
internal memory. `ttn` (in the archive) is the interface alone, which an official `ttsystem` starts
from the root of the card instead of the navigation.

## Building (Debian / Ubuntu / Mint)

    sudo apt install build-essential git python3 zip patch gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386
    make                                      # ~2 min the first time
    make install DEST=/media/$USER/INTERNAL   # TomTom plugged in over USB (backs up ttsystem.orig)
    make release                              # out/tt-mesh-ui-<version>.zip + SHA256SUMS

`libc6-i386` is needed because the TomTom toolchain is made of 32-bit x86 binaries.
With Docker: `docker build -t tt-mesh-ui-build docker/` then
`docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make`.

Outputs: `out/ttsystem` (the whole image) and `out/ttn` (the interface alone).
Partial targets: `make fetch | kernel | busybox | ttui`, `make clean`, `make distclean`.

**GitHub Actions** (`.github/workflows/build.yml`) builds every push; a `vX.Y.Z` tag publishes a
release with `ttsystem`, the archive and the SHA-256 sums.

## Vector maps

Maps are compiled on a PC from an OpenStreetMap extract (`.osm.pbf` from Geofabrik):

    pip install osmium shapely pillow
    make map PBF=mayotte-latest.osm.pbf        # -> out/mayotte-latest.ttm
    sudo apt install osmium-tool               # for a whole country (optional, makes it faster)
    python3 tools/mkmap/mkmap.py --light --lvgl src/lvgl france-latest.osm.pbf france.ttm   # whole country
    python3 tools/mkmap/mkmap.py --light --drop GRASS,PATH ...   # smaller: without meadows and footpaths

A whole country is cut into cells converted in parallel on every core, in the memory available, then
merged (`--jobs N`, `--mem GB`; started again, a stopped run resumes). France on a 4-core Atom with
16 GB: about 13 hours (2h47 of them to read the extract), with some 25 GB of free disk next to the
output.

Since 1.3.0 maps are compressed (format 2, about a third smaller; the firmware must be 1.3.0 or
later). A map made by an older version is converted in minutes, without starting over from the
extract: `python3 tools/mkmap/repack.py france.ttm france-v2.ttm` (`--drop GRASS,PATH` also works
there).

Copy the `.ttm` to `tt-mesh-ui/maps/` or to the root of the SD card. Above 2 GB a map comes in
several files (`france.ttm`, `france.2.ttm`...): copy them all, side by side. Map data is © OpenStreetMap
contributors, under the ODbL: a distributed map must say so.
Format and rendering details: [docs/development.md](docs/development.md).

## Documentation

* [docs/meshcore.md](docs/meshcore.md): MeshCore companion radio (Pro Micro nRF52840 + SX1262), wiring, firmware.
* [docs/hardware.md](docs/hardware.md): hardware notes (ONE "CORK", XL "Livorno", pins, UART).
* [docs/development.md](docs/development.md): architecture, simulator, tests, map format, MeshCore protocol.
* [CHANGELOG.md](CHANGELOG.md): version history.
* [CLAUDE.md](CLAUDE.md): project rules for anyone changing it (and for Claude Code).

## Licence

tt-mesh-ui's code is under the **GNU GPL v2 or later** ([LICENSE](LICENSE)). Third-party components
keep their own licences (kernel and BusyBox GPL v2, glibc LGPL, LVGL and libxmp MIT, fonts OFL,
Twemoji CC BY 4.0…): see [THIRD_PARTY.md](THIRD_PARTY.md).

TomTom is a trademark of TomTom N.V. This project is neither affiliated with nor endorsed by TomTom.
