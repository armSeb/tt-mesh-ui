# CLAUDE.md

Guidance for Claude Code (and for anyone) changing tt-mesh-ui. Human-oriented details are in
[docs/development.md](docs/development.md) ([français](docs/development.fr.md)).

## What this is

A free firmware (`ttsystem`) for the TomTom ONE 2nd Edition ("CORK", 320×240, 32 MB) and the TomTom
XL IQ Routes ("Livorno", 480×272, 64 MB): TomTom GPL kernel 2.6.13 + BusyBox + an LVGL 9.2 interface
(`app/`), all built from source by `make`. Main app: MeshCore LoRa messaging with a companion radio on
UART0.

## Build and test

    make                    # out/ttsystem and out/ttn (sources fetched by scripts/fetch.sh into src/)
    make ttui               # the interface only: build/app/tt-mesh-ui
    head -c 153600 /dev/zero > fb.raw     # 320x240 (ONE); 261120 bytes = 480x272 (XL)
    qemu-arm build/app/tt-mesh-ui --lang en --sim fb.raw <view> && python3 tools/shot.py fb.raw shot.png

Build needs `gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386 zip`; the simulator needs
`qemu-user`. View numbers are listed in docs/development.md. MeshCore views (16-40) want a fake radio:
`python3 tools/fake_radio.py &` first. Look at the screenshots: check both screen sizes and both
languages for anything you change on screen.

## Rules

- **No TomTom binary may be distributed.** The only closed parts (GPS daemons `gltt` / `glgps`) are
  extracted on the device from its own original firmware by `rootfs/etc/rc`. Never add a blob.
- **Every user-visible string goes through `TR("français", "English")`** (`app/i18n.h`), French
  first. Not usable in static initializers: keep two columns or two arrays. Numbers and dates follow
  the language (`tz_date_long`, `tz_date_short`, decimal comma in French). Code comments, identifiers,
  commit messages and log lines are in English.
- **UART0 (`/dev/ttySAC0`) belongs to the MeshCore radio**: nothing else may write to it (kernel, rc,
  debug output).
- **Never write to stdout** from the interface (`--ttbl-sec0` streams a file there). Use `tt_puts`
  (stderr → `/tmp/tt-mesh-ui.log`).
- The interface is a static binary for an **OABI** 2.6.13 kernel: no libc at run time, system calls
  through `app/tt_sys.h`. Keep it `-march=armv4t`, soft float, no new runtime dependencies.
- Layouts are written for 320×240 and grow with `DW`/`DH`; never assume one screen size.
- LVGL: a clickable child takes the press (`ui_plain()` makes non-clickable objects); text from the
  network goes through `emoji_label_set_text()`.
- Power off is `mem` in `/sys/power/state`, restart is `standby`; `reboot(2)` leaves the device dead.
- Settings live in `/mnt/flash/tt-mesh-ui.cfg` (`hw.c`); keep old keys readable when adding new ones.
- Performance matters (ARM9 at ~200-266 MHz, no FPU): integers in hot paths, no per-frame allocation.
- **Bump `VERSION`** for every change that reaches a device, and add a line to both `CHANGELOG.md`
  and `CHANGELOG.fr.md`.
- **Documentation is bilingual**: every `.md` has an English file and a `.fr.md` twin (this file
  excepted); change both. Its pictures (`docs/images/`) come from `tools/screenshots.py`: take them
  again when a screen changes, never edit them by hand.
- New third-party code or assets: record source, revision and licence in `THIRD_PARTY.md` and
  `THIRD_PARTY.fr.md`. tt-mesh-ui's own code is GPL-2.0-or-later.
- Never put personal e-mail addresses in commits, code or docs.

## Where things are

- `app/ui.c` shell (status bar, desktop, grid, view stack); `app/app_*.c` one file per app;
  `app/mc.c` MeshCore protocol and storage, `app/app_mesh.c` its screens.
- `app/map/ttmap.c` map renderer shared with the PC tool `tools/mkmap/maprender.c` (bit-identical).
- `rootfs/etc/rc` boot script; `patches/kernel/` kernel changes; `config/` kernel and BusyBox configs.
- `docs/` installation, user-guide, messaging (MeshCore app), meshcore (the radio), maps, building,
  hardware, development.
- `meshcore/` patch for the companion radio firmware (MIT, like MeshCore).
