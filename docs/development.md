**English** · [Français](development.fr.md)

# Development

How the project is built, how to test it without a device, and what to know before changing the
interface. The short rules are in [CLAUDE.md](../CLAUDE.md). To compile: [Building](building.md).

## Layout

```
Makefile            make (ttsystem), make release, make map PBF=..., make maprender, make install DEST=
VERSION             version shown in About, bumped for every delivery
scripts/fetch.sh    pinned sources (kernel, BusyBox, LVGL, libxmp, TomTom toolchain)
patches/kernel/     0001 On/Off button, 0002 silent decompressor (UART0 left free),
                    0003 touchscreen of 480×272 panels, 0004 XL backlight after sleep
patches/busybox/    BusyBox 1.22.1 with the 2.6.13 kernel headers
config/             kernel and BusyBox configs, /dev nodes
rootfs/etc/rc       boot: USB network, SD card in the background, GPS daemon extraction, UI loop
app/                interface (static arm-none-eabi binary, newlib, home-made OABI system calls)
  main.c            framebuffer, touchscreen, main loop; --sim, --lang, --render, --map-bench, --ttbl-sec0
  ui.c              status bar, desktop, grid, view stack, quick settings, Power menu
  i18n.h            TR("français", "English"): every string on screen
  app_*.c           apps: mesh (MeshCore), map, gps (+ satellites), music, energy, settings
  mc.c mc_crypto.c  MeshCore companion protocol, history, regions; SHA-256, AES, HMAC
  emoji.c           Twemoji: sequences → glyphs, inflated on demand
  map_proc.c        tile rendering process (shared cache of 32 tiles)
  map/ttmap.c       vector renderer (integers, anti-aliased), the same as on the PC
  demo/             "MAILLAGE" demo: gfx.c (8-bit rendering), scenes.c, synth.c + song.h, demo.c
  etr/              Extreme Tux Racer port: etr.c (game, scene), phys.c, course.c, r3d.c (renderer), snd.c, pack.c, etr_data.c
  app_stories.c     Stories and Assistant: pages and the process that writes; llm/llm.c: the language model, integers only
  hw.c power.c gps.c audio.c tz.c tt_util.c tt_sys.h
  fonts/            generated fonts (tools/mkfonts.sh, tools/mkemoji.py)
meshcore/           companion firmware patch (hardware UART)
tools/              mkttimage (TTBL signature), mkinitramfs.py, ttsystem_extract.py, mkfonts.sh,
                    mkemoji.py, shot.py, screenshots.py (docs), fake_radio.py, mkmap/ (maps)
docker/             reproducible build environment
.github/workflows/  build on every push, release on a vX.Y.Z tag
```

## The interface

- A **static** binary built with a modern gcc (`arm-none-eabi`, newlib) for a 2.6.13 kernel using the
  **OABI**: no libc at run time, system calls go through `app/tt_sys.h` (`swi 0x900000+NR`). The
  TomTom toolchain's glibc is only used by BusyBox.
- The screen size is read from `/dev/fb`: `SCR_W/SCR_H` are variables. Layouts are written for
  320×240 and grow by `DW/DH` (480×272 on the XL).
- Stacked views: desktop → grid → app → sub-pages (`ui_push_page`). An app builds its page the first
  time it is opened (fast boot). `tick` runs every 500 ms while it is on screen.
- Three processes: the UI, audio (forked early, priority -10, owns `/dev/dsp`) and map rendering
  (nice 5, cache of 32 tiles in shared mmap). If a fork fails, the work is done in place.
- LVGL traps: a clickable child takes the press (`ui_plain()` makes non-clickable objects); text
  coming from the network goes through `emoji_label_set_text()`.
- Never write to **stdout** (it is the output of `--ttbl-sec0`): `tt_puts` writes to stderr, which
  ends up in `/tmp/tt-mesh-ui.log`.
- Power off = `mem` in `/sys/power/state`, restart = `standby` (`reboot(2)` leaves the device dead).

## Languages

Every string on screen is written in both languages: `TR("Paramètres", "Settings")` (`app/i18n.h`,
French first). `TR()` picks one at run time from `settings.lang`; in a static initializer, keep two
columns (`tz.c`, `app_t.name/name_en`) or two arrays (keyboards, quick messages). Numbers follow the
language (decimal comma in French), and so do dates (`tz_date_long`, `tz_date_short`). Changing the
language restarts the interface (`hw_restart_ui`): pages never have to be rebuilt. The audio process is
forked before the settings are read: it reports errors in English, translated by the Music app.

Adding a language: replace `TR(fr, en)` with a table indexed by `settings.lang` (or an N-argument
macro), add the value to `hw.c` (`lang=`) and a row to Settings › Language.

## Simulator (qemu-arm)

    sudo apt install qemu-user
    head -c 153600 /dev/zero > fb.raw          # 320*240*2 = ONE; 480*272*2 = 261120 = XL
    qemu-arm build/app/tt-mesh-ui --lang en --sim fb.raw <view> [module.xm] [vis]
    python3 tools/shot.py fb.raw screenshot.png

| Views | What they show |
|---|---|
| 0, 1 | desktop, app grid |
| 2, 3, 4, 5 | GPS, satellites, music, energy |
| 6, 7, 11, 12, 13, 41, 64 | settings: list, about, time zones, display, date and time, language, sleep |
| 8, 9, 10, 15 | quick settings, Power menu, music files, touch calibration |
| 14 | map |
| 16, 17, 18, 23 | MeshCore tabs: chats, contacts, repeaters, radio |
| 19, 21, 25 | a channel, a message being sent, private messages with retries |
| 20, 22, 27, 28, 29, 35, 42 | keyboard: letters, flags, accents, digits, quick messages, emoji, automatic capital |
| 24, 43, 44 | node details, telemetry of a repeater (44: scrolled down) |
| 26, 30, 31 | regions, a channel with its region, page of a channel |
| 32, 33, 34, 38, 39 | new messages line, sync, older messages, search, repeaters in range |
| 45, 46 | Radio tab: Bluetooth, clock |
| 36, 37, 40, 47-50 | live tests against the fake radio: regions, channel, range, telemetry, deep sleep |
| 51-56 | MeshCore nodes on the map (fake radio with `--map LAT,LON`, inside the `.ttm`) |
| 57, 58, 59 | Stories: first page, a story, typed opening (needs `stories.dat`) |
| 60, 61, 62, 63 | Assistant: first page, an answer, typed question, its answer (needs `assistant.dat`) |

`--lang en|fr` forces the language (otherwise English: there is no configuration on the PC).

The Map view looks for `.ttm` files in the host's `/mnt/sdcard`. MeshCore with a fake radio:

    python3 tools/fake_radio.py &             # writes the pty name to /tmp/mc-sim-dev
    qemu-arm build/app/tt-mesh-ui --sim fb.raw 16

`fake_radio.py --map LAT,LON` (40 nodes around a point), `--many N` (slow sync), `--lost T` (messages received during sleep),
`/tmp/mc-sim-resume` (fake wake-up), `/tmp/mc-sim-ms` (simulator run time), `/tmp/mc-sim-nmea` (NMEA sentences: another
GPS position).

Other tools: `tt-mesh-ui --render module.xm out.raw 9` (audio decoding),
`tt-mesh-ui --map-bench map.ttm 16 <lon> <lat>` (rendering time, on the device),
`tools/ttsystem_extract.py` (contents of a ttsystem).

Demo: `qemu-arm build/app/tt-mesh-ui --lang en --demo-shot fb.raw 100000` (picture at t = 100 s),
`tt-mesh-ui --demo-bench [320 240 60]` (ms per frame for each scene, on the device),
`make -C tools/demo` then `DEMO_LANG=en tools/demo/preview video 320 240 25 > f.rgb` and
`tools/demo/preview wav > m.raw` (video and music on a PC, to join with ffmpeg).

Tux Racer: `qemu-arm build/app/tt-mesh-ui --lang en --etr-shot fb.raw 9000` (the race after 9 s, driven by
an automatic pilot; 0 = start screen, -1 = pause, -2 = results), `tt-mesh-ui --etr-bench [480 272]` (ms per
stage over a whole race, on the device); both take a course number (0-4) at the end, and -3 as time = the menu.
`make tuxracer ETR=path/to/etr-0.8.4` converts the original sources into `etr_data.c` and `out/tuxracer.dat`
(magic `ETR1`, number of entries, then name on 12 bytes, offset and size of each; sounds are mono 22050 Hz IMA
ADPCM in blocks of 1024 bytes).

Stories: `make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin` makes `out/stories.dat`; `make llmrun` then
`build/tools/llmrun out/stories.dat "Once upon a time" 1` runs the same integer code on the PC, and
`tt-mesh-ui --llm-bench ["opening" [seed]]` on the device (same text for the same seed, and ms per token).

- `stories.dat` (magic `TLM1`): 64-byte header (sizes, constants, offsets), tables (2^-x, SiLU, rotary cosines), texts
  of the tokens, then the weights: bytes `w + 128` in the order 0 2 1 3, one multiplier per row, everything aligned
  on 32 bytes.
- Activations are int16 vectors with a shared power-of-two exponent; the state is int32 with a fixed one. K and V
  exponents come from a calibration on stories written by the float model.
- The last step compares the state with every token of the vocabulary: 9.2 of the 15.2 million multiplies per token.
  Keeping only the tokens that carry 99.95 % of the probability (5109 of 32000) leaves 7.4 million in all.
- The writer is a process of its own (nice 5), one per story, killed when the page closes and before an umount.

Assistant: `make assistant MODEL=Supra2.5-Pro-Instruct/` makes `out/assistant.dat` (magic `TLM2`; `llmrun` and
`--chat-bench "question"` run it). The differences:

- Weights are nibbles `w + 8`, in the order 0 2 4 6 1 3 5 7 in each word; a signed byte scales each group of 32, and a
  multiplier each row. They are rounded with GPTQ, on the model's own answers to 75 questions.
- A second header (96 bytes) holds the tokens around a question, the end token and the list of merges of the byte pair
  tokenizer. q and k are normalized head by head (Qwen3). K and V are bytes: 4 MB for 256 tokens.
- Everything must fit in RAM (36 MB mapped + 4 MB): below that, each token reads the file again from the card.
- `mkchat.py --check` writes float logits to compare with `llmrun --logits`.

## Pictures of the documentation

    make ttui && python3 tools/screenshots.py            # all of them, both languages, about 2 minutes
    python3 tools/screenshots.py --only map,settings     # only these

The simulator draws them into `docs/images/en` and `docs/images/fr`: run it again after changing a screen, look at the
result, and commit it with the change. The files it needs in `/mnt/sdcard` are listed at the top of the script; a
picture whose file is missing is left as it was. A new picture is one more line in its `SHOTS` table.

## On the device

- The USB network starts before the UI (unless `usb_net=0`): `telnet 192.168.2.10`.
- Logs: `/tmp/rc.log` (boot), `/tmp/tt-mesh-ui.log` (UI stderr, rotated at 200 KB),
  `/tmp/tt-mesh-ui.restarts`, `/tmp/gl.err` and `/tmp/gl.restarts` (GPS daemon).
- Without a usable `/dev/fb`, the UI runs headless (framebuffer in memory) to keep the network.
- `/etc/rc` restarts the UI if it stops.

## Vector maps

Making a map is explained in [maps.md](maps.md); here is how it works.

- `tools/mkmap/mkmap.py`: pbf → classes (`classes.py`), sea rebuilt from `natural=coastline`, Mercator
  projection, simplification per zoom, 256 px tiles cut as a quadtree, int16 coordinates in 1/16 px as
  delta + varint, labels placed and de-duplicated on the PC (street names follow the road), glyph
  atlas with halo inside the file.
- `--light` (whole countries): geometry up to z15, z16-17 = labels only over the enlarged z15
  geometry, no buildings, small areas dropped, simplified outlines, street names repeated every
  max(4 × width, 512 px) instead of max(2.5 × width, 260 px). `--drop GRASS,PATH` leaves classes out.
  France `--light` with the 1.1.0 settings: 3.7 GB, of which labels 42 % (z16-17 are almost only
  labels) and woods, grass and farmland 23 % (`ttmstat`-style counts).
- `tools/mkmap/repack.py old.ttm new.ttm [--drop ...]`: rewrites a format 1 map in format 2 in
  minutes (no new conversion); the picture is the same, bit for bit.
- Split mode (`tools/mkmap/split.py`, above 300 MB of `.pbf` or `--split yes`): `osmium tags-filter`,
  one scan that stores every feature whole and projected in buckets (z11 tiles, one file per first
  zoom of its class), then cells = tiles of the grid, as separate processes (`--jobs`, memory budget
  `--mem`). A cell too big for its share of memory makes only its own zoom(s) with what they draw and
  is cut into 16 cells two zooms below. Each tile belongs to one cell and each cell sees the features
  around it whole, with their whole size for the minimum-size rules: no seams. Place names are placed
  once for the whole map; a street name is kept only inside its cell. Work folder `OUT.work`: a run
  started again resumes.
- Sea: the coastline (land on the left) cuts a rectangle into faces; a face is sea when the nearest
  coastline point has it on its right (land near a coastline cut by the extract border). A coastline
  that stops inside the rectangle is carried on straight to its edge, or it would split nothing. Tiles of
  open sea are written at zmin and every 6 zooms only; the renderer draws a missing tile from its
  nearest ancestor (up to 6 zooms, without labels).
- TTMAP format 1: 64-byte header (magic `TTMAP\1`, zmin, zmax, flags: bit 0 = sea outside the box,
  high byte = geometry max zoom; +44 number of parts, +45 this part, +48 offset of the index samples,
  +52 their step, 128), zoom table, (y, x) sorted index of 16 bytes per tile, samples (z, y, x of every
  128th entry), glyph table, bitmaps, then the tiles (layers: class, type, count, bytes; then labels:
  colour, halo, font, glyphs). The renderer keeps the samples and reads one 2 KB block of the index
  per lookup (4 blocks cached). Above 2 GiB, `france.2.ttm`... hold the next tiles (offsets stay
  below 2^31 for the device's signed `lseek`).
- Format 2 (magic `TTMAP\2`, written by mkmap since 1.3.0; `MKMAP_FORMAT=1` for older firmware): the
  same layout, but tiles go by blocks of up to 64 consecutive tiles and 64 KB, each stored as
  compressed size (u32), raw size (u32), then an xz stream (LZMA2, 64 KB dictionary, no check); the
  raw block starts with the offset of each tile (u32). An index entry gives the block's offset and, in
  its length field, the tile's place in the block (high byte) and its length (low 24 bits). Labels are
  compact: glyph id, x and y as differences from the previous glyph (zigzag varints), angle as a byte
  difference. Decoded by xz-embedded (single-call mode); 4 decompressed blocks are cached. Mayotte:
  −31 % (full map), −35 % (`--light`); gzip on a whole file gives about −20 % and cannot be read
  tile by tile.
- `app/map/ttmap.c`: non-zero scanline rasteriser, 4 sub-lines, exact horizontal coverage, union per
  class; strokes = quads + discs, dashes; glyphs rotated with bilinear filtering. The ARM rendering is
  bit-identical to the PC one (`make maprender`).
- Traps: never flush the edge buffer in the middle of a shape; keep edges right of the tile (they close
  the spans); discs must be closed.
- Measured (ONE, Mayotte): z19 24 ms/tile, z14 153 ms average, z12 70 ms; time follows the edge count.

## MeshCore (app/mc.c, app/app_mesh.c)

- Companion protocol v3 on `/dev/ttySAC0`, one command in flight at a time, pushes handled apart.
  On connection: DEVICE_QUERY, APP_START, time, contacts, channels 0-39, waiting messages
  (SYNC_NEXT_MESSAGE jumps the queue). After sleep: `mc_resume()` reads the queue again.
- History: `tt-mesh-ui/meshcore/messages.txt`, one line per message, 6000 in memory. Unread counts in
  `unread.txt`.
- Path length: bits 0-5 = hops, bits 6-7 = hash size - 1, 0xFF = no path.
- Private messages: 3 tries (the last one as flood), ACK time shown. Channel messages: repeats counted
  by decrypting our own packets (PUSH_LOG_RX_DATA, AES-128).
- Regions (flood scope): key = SHA-256("#name")[0..15]; per-channel region set before each send
  (CMD_SET_FLOOD_SCOPE_KEY); region of a received message found from its transport code
  (HMAC-SHA256); discovery only asks repeaters reachable directly (never a flood).
- Repeaters in range: zero-hop discovery (CMD_SEND_CONTROL_DATA), 30 s of listening.
- MeshCore limit of 160 bytes per message (channel: minus "name: "); text is cut without breaking UTF-8.

## Fonts and emoji

- `tools/mkfonts.sh` (lv_font_conv): Montserrat + DejaVu Sans + Font Awesome 5 (shipped with LVGL),
  Noto Emoji as a fallback. Adding an icon: its code in `FA=`, then an `ICON_*` macro in
  `app/ui_common.h`.
- `tools/mkemoji.py`: Twemoji at 18 and 24 px (deflated RGB565A8), flags, keycaps, ZWJ sequences.

## Delivering

Bump `VERSION`, build, test in the simulator (both screen sizes, both languages), add an entry to
`CHANGELOG.md` and `CHANGELOG.fr.md`, and take the pictures of the documentation again if a screen changed. A `vX.Y.Z` tag on `main` publishes the release.
