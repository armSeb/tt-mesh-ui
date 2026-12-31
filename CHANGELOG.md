**English** · [Français](CHANGELOG.fr.md)

# Changelog

## 1.8.2 — New documentation, with pictures

- Documentation written again, in English and French: installation, user guide, MeshCore messages, maps, building, with
  pictures of the real interface. The release archive now contains it.
- `tools/screenshots.py` takes all the pictures again from the simulator.
- Simulator: battery with an hour of history, sample messages in the language of the interface, GPS position from a
  file. Nothing changes on the device.

## 1.8.1 — Wake on touch can be turned off

- Settings › Sleep › **Wake on touch**: when off, only the On/Off button turns the screen back on. On by default.

## 1.8.0 — Assistant: a general chat model, in 4 bits

- New **Assistant** app: Supra2.5 Pro (65 million weights) answers short questions in English, on the TomTom itself.
  It is slow and often wrong: a curiosity, not a source of information. For the XL (64 MB); the ONE has too little RAM.
- The model is `assistant.dat` (36 MB), to copy to `tt-mesh-ui/` on the memory card. It is loaded while the question
  is being typed.
- Engine: 4-bit weights with a scale for every 32 (rounded with GPTQ), Qwen3 type models, context kept in bytes, and
  the byte pair tokenizer of these models.
- `tt-mesh-ui --chat-bench "question"` times an answer and shows the memory left, over telnet.

## 1.7.0 — Stories: a language model on the TomTom

- New **Stories** app: a tiny language model (TinyStories 15M, Llama type) makes up a story in English, word by word,
  with the number of tokens per second. Choose a hero or type the opening. Nothing leaves the TomTom.
- The model is `stories.dat` (8 MB), to copy to `tt-mesh-ui/` on the memory card; it is mapped, not loaded, and
  nothing is added to the RAM in use while the app is closed.
- The engine (`app/llm/`) only uses integers: 8-bit weights, ARMv5TE multiplies. The 32000 tokens of the original
  model are cut down to the 5109 it really uses, which halves the work.
- `tt-mesh-ui --llm-bench` writes a story and times it, over telnet.

## 1.6.5 — sea near the end of a coastline

- mkmap: a coastline that stops inside a tile (cut by the extract's border, e.g. France at the
  Spanish border) no longer paints the whole tile as sea (Biarritz / Bayonne at z9) or as land: it
  is carried on straight to the edge of the tile. Maps must be converted again to get the fix.

## 1.6.4 — Tux Racer: a lighter ground

- Measured on the XL with 1.6.3: 49 ms per picture, 30 of them for the ground (20 in 1.6.2).
- Cells, triangles and pixels of the ground are now done in turns, a few dozen at a time: the code of one step
  fits in the processor's 8 KB instruction cache.
- Hidden faces are dropped earlier, ground more than 34 m away has no texture, and details lost in the fog are
  simplified more.

## 1.6.3 — Tux Racer: solid peaks

- Path of Daggers: peaks no longer look transparent. Far from the start, a rounding error in the length of the
  course made the ground around the camera be drawn in the wrong order.
- Peaks no longer appear and vanish in the distance: the ground is simplified only where it does not show.
- Walls right beside the camera are no longer cut open, and the ground is complete when the view turns back up
  the slope.
- Tux is no longer cut by the steep ground he slides on.

## 1.6.2 — Tux Racer: a faster sky and ground

- Measured on the XL with 1.6.1: 49 ms per picture, 35 of them for the sky (12) and the ground (23).
- The sky is only drawn where the ground does not hide it, and computed on a coarser grid.
- Pixels go to memory eight at a time; sprites draw their opaque runs without testing every pixel; ground
  seen from below is skipped.

## 1.6.1 — Tux Racer: sounds on time

- The herring and tree sounds were heard about 0.7 s late: the sound driver queues 64 KB. The game now
  keeps about 8 KB in that queue, which leaves around 0.14 s.
- The pause screen shows the time per picture of each stage (physics, sky, ground, Tux, copy).

## 1.6.0 — Tux Racer: five courses, music, faster

- The five **classic courses** of the game: Bunny Hill, Twisty Slope, Bumpy Ride, Frozen River and Path of
  Daggers, chosen from a menu. The original goals (herring and time) give one to three stars; best times
  and stars are kept (`etr_best=`).
- **Music and sounds** of the original: race, victory and defeat tunes, sliding on snow, ice and rock,
  trees, herring. A button in the menu turns them off (`etr_sound=`). Music already playing in the
  Music app goes on instead.
- Bunny Hill is built in. The other courses and the sounds are in **`tuxracer.dat`** (3.6 MB), to copy to
  `tt-mesh-ui/` or to the root of the card; the music is read from there bit by bit. `make tuxracer` makes it.
- **Faster picture**: about a third less computing time per picture in the simulator (no more divisions
  in the renderer, pixels written two by two, ground beside the picture skipped).
- Courses longer than 655 m or deeper than 256 m no longer overflow.

## 1.5.0 — Extreme Tux Racer (trial)

- **Tux Racer** tile: first trial of a port of [Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/)
  0.8.4, with its real Bunny Hill course, its textures, Tux and the original sliding physics. OpenGL is
  replaced by a small software renderer (integers, ground simplified with the distance, same 75 m fog).
- One finger: left or right to steer, top of the screen to load a jump, bottom to brake; Tux paddles by
  himself at low speed. The frame rate is always shown, and time per stage goes to the log.
- No sound yet, and only one course.

## 1.4.0 — MeshCore nodes on the map

- The **Map shows the MeshCore repeaters, room servers, sensors and contacts** that advertise a
  position, with an icon and colour per type and their name where there is room. Nodes too close to
  each other are grouped under their number: touching it zooms in until they separate, or lists them
  when they are at the same place.
- Touching a node shows its distance, direction and last advert; touching that card opens its details.
- New button: repeaters and contacts, repeaters only, or nothing (remembered, `map_mesh=`).
- Node details: "Show on the map".
- Map: a finger that trembles during a tap no longer moves it. Distances under 10 km use the decimal
  comma in French.

## 1.3.0 — compressed maps

- **Maps about a third smaller** (format 2): tiles compressed by blocks (xz) and street names stored
  compactly, with the same picture. The firmware still reads older maps; maps of format 2 need
  this firmware (`MKMAP_FORMAT=1` makes maps for an older one).
- `tools/mkmap/repack.py`: converts an existing map to format 2 in minutes, without reading the
  OpenStreetMap extract again; `--drop GRASS,PATH` leaves classes out (also for mkmap).
- `--light` maps: geometry up to z15 (drawn enlarged at z16-17, with their street names) and street
  names repeated less often.

## 1.2.0 — automatic capitals, deep sleep, radio telemetry

- Message keyboard: automatic capital at the start of a message, after a reply's `@[name]` (as on
  the T-Watch Ultra) and after `. ! ?`. Shift still gives a lower-case letter; caps lock is untouched.
- "Power off" is now **Deep sleep** (Power menu, settings): it is a suspend, and the MeshCore radio
  keeps receiving.
- Setting to turn the radio's **Bluetooth off during deep sleep**, back on at wake-up (Settings ›
  Sleep, or the Radio tab). Needs the new companion patch `meshcore/0002-*.patch` (`get ble`,
  `set ble on|off`, back on by itself after 12 h; also `start dfu` for a Bluetooth OTA update).
- The radio's clock takes the GPS time as soon as the GPS has a fix (before: only after 30 min of
  running), then every 30 min. A radio whose clock is ahead refuses it (MeshCore never goes back): the
  Radio tab shows by how much.
- **Status and telemetry** of a repeater, room server or sensor (node details): login (guest, or a
  password kept in the flash), status (battery, uptime, noise floor, signal, packets, airtime) and
  Cayenne LPP readings.

## 1.1.0 — maps of a whole country

- `mkmap.py` converts a whole country (France, 4.8 GB of `.pbf`) on an ordinary PC: above 300 MB
  the extract is cut along the tile grid and the cells are converted in parallel on every core, in
  bounded memory (`--jobs`, `--mem`), then merged into one map without seams. A stopped run resumes.
- Sea rebuilt from coastlines that stop at a border (a country extract), not only from islands.
- Open sea is no longer stored at every zoom: the TomTom draws it from the zoom above.
- The TomTom reads the tile index from the card instead of loading it (millions of tiles), and opens
  maps split into several files above 2 GB (`france.ttm`, `france.2.ttm`...). Maps made by this
  `mkmap.py` need 1.1.0; older maps still open.

## 1.0.0 — first public release

- Interface in **English and French**: Settings › Langue · Language. A new install starts in English,
  an existing configuration stays in French. Dates, numbers, compass points, quick messages and the
  keyboard (QWERTY / AZERTY) follow the language.
- "MAILLAGE" demoscene-style demo (app grid).
- Bilingual documentation, `CLAUDE.md`, licence (GPL v2 or later) and list of third-party components.

## 0.9.x — MeshCore complete

- 0.9.10 / 0.9.9: "MAILLAGE" demo (3D, home-made synth, 5 min 42).
- 0.9.8: messages the radio received during deep sleep are fetched on wake-up.
- 0.9.7: repeaters in range (zero-hop discovery), list ordering, quick search.
- 0.9.3 to 0.9.6: per-channel region, region of received messages, region discovery from repeaters
  reachable directly, join / leave a #hashtag channel, 6000-message history, "new messages" line,
  visible sync, unread counts kept across restarts.
- 0.9.2: full BusyBox (346 applets).
- 0.9.1: colour Twemoji emoji (flags, ZWJ sequences, keycaps), quick messages.
- 0.9.0: Radio tab, AZERTY keyboard with long-press accents, channel message repeats, regions,
  lighter palette.

## 0.8.x — MeshCore app

- 0.8.4: MeshCore history kept across restarts.
- 0.8.3: touchscreen calibration kept in the flash.
- 0.8.2: MeshCore path length with 2- or 3-byte hashes.
- 0.8.1: colour emoji, replies, sound, private message retries, Radio page, time from the radio.
- 0.8.0: MeshCore app, companion radio on UART0 (`/dev/ttySAC0`).

## 0.7.x — TomTom XL IQ Routes

- 0.7.5: touchscreen calibration in Settings › Display.
- 0.7.4: BCM4750 GPS week rollover, glgps restart log.
- 0.7.1 to 0.7.3: touchscreen, backlight and screen wake-up on the 480×272 panel.
- 0.7.0: XL support (Livorno, 480×272, glgps GPS, kernel-first images).

## 0.6.x — first versions

- 0.6.8: street names on light maps.
- 0.6.7: silent kernel decompressor, UART0 left free for MeshCore.
- 0.6.4 / 0.6.3: USB network by default, headless operation, sturdier settings save.
- 0.6.2: map rendered in a separate process, 32-tile cache, zoom previews.
- 0.6.1: free system UI for the TomTom ONE (CORK), built from source.
