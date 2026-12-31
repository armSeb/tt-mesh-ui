**English** · [Français](README.fr.md)

# tt-mesh-ui

**A free system for old TomTom navigators, built 100 % from source.** It turns a TomTom ONE or XL into a
small Linux device: [MeshCore](https://github.com/meshcore-dev/MeshCore) messages over LoRa radio, without
any network, OpenStreetMap maps, GPS, music, games.

<p align="center">
  <img src="docs/images/en/desktop.png" width="49%" alt="Desktop with the clock and the shortcuts">
  <img src="docs/images/en/mesh-chat.png" width="49%" alt="A MeshCore channel">
  <img src="docs/images/en/map.png" width="49%" alt="OpenStreetMap map and GPS position">
  <img src="docs/images/en/tux-river.png" width="49%" alt="Tux Racer, Frozen River course">
</p>

- **A mesh messenger**: channels, private messages, repeaters, telemetry, with a companion radio soldered
  inside the TomTom.
- **Offline maps** of a town or of a whole country, made on your PC from OpenStreetMap.
- **Nothing hidden**: kernel, BusyBox and interface are compiled by one `make`. No TomTom binary is
  distributed.
- **Nothing to lose**: the original firmware is kept, and putting one file back restores it.

## Which TomTom?

| | TomTom ONE 2nd Edition | TomTom XL IQ Routes |
|---|---|---|
| Model / board | 4N00.005, "CORK" | "Livorno" |
| Screen, memory | 320×240, 32 MB | 480×272, 64 MB |
| Storage | SD card or internal memory | internal memory (3.9 GB) |
| Interface, maps, GPS, music, games | ✓ | ✓ |
| MeshCore radio | TX pad known, RX not found yet | ✓ both ways |
| Assistant (language model) | not enough memory | ✓ |

Other models have not been tried. Details: [hardware notes](docs/hardware.md).

## Getting started

1. Get `ttsystem`: from the [releases](https://github.com/armSeb/tt-mesh-ui/releases), or
   [build it](docs/building.md) (about 2 minutes).
2. Plug the TomTom in over USB, rename its `ttsystem` to `ttsystem.orig`, copy the new one in its place.
3. Unplug, press reset.

The [installation guide](docs/installation.md) covers the rest: first start, GPS, optional files, going back.

## A quick tour

### MeshCore

<p align="center">
  <img src="docs/images/en/mesh-chats.png" width="49%" alt="Chats with unread counts">
  <img src="docs/images/en/mesh-keyboard.png" width="49%" alt="Message keyboard">
  <img src="docs/images/en/mesh-repeaters.png" width="49%" alt="Known repeaters and repeaters in range">
  <img src="docs/images/en/mesh-telemetry.png" width="49%" alt="Status and telemetry of a repeater">
</p>

Channels and private messages with their delivery state, colour emoji, quick messages, regions, repeaters in
range, telemetry, 6000 messages of history. The radio keeps receiving while the TomTom sleeps.
→ [Using MeshCore](docs/messaging.md) · [Building the radio](docs/meshcore.md)

### Map and GPS

<p align="center">
  <img src="docs/images/en/map-nodes.png" width="49%" alt="MeshCore nodes on the map">
  <img src="docs/images/en/satellites.png" width="49%" alt="Satellites in view">
</p>

Anti-aliased vector maps up to street names, GPS position, and the MeshCore nodes that share their position.
→ [Making a map](docs/maps.md)

### And also

<p align="center">
  <img src="docs/images/en/music-spectrum.png" width="49%" alt="Tracker module player">
  <img src="docs/images/en/energy.png" width="49%" alt="Battery and runtime">
  <img src="docs/images/en/demo-5.png" width="49%" alt="MAILLAGE demo">
  <img src="docs/images/en/stories.png" width="49%" alt="Stories made up by a tiny language model">
</p>

An XM / MOD / S3M / IT player, a battery page, *MAILLAGE* (a 5 min 42 demo computed live), Tux Racer with its
five courses, and two small language models that run on the TomTom itself.
→ [User guide](docs/user-guide.md)

On the TomTom ONE, the same interface fits in 320×240:

<p align="center">
  <img src="docs/images/en/one-desktop.png" width="32%" alt="Desktop on the ONE">
  <img src="docs/images/en/one-apps.png" width="32%" alt="Apps on the ONE">
  <img src="docs/images/en/one-map.png" width="32%" alt="Map on the ONE">
</p>

## Documentation

| For | Read |
|---|---|
| Putting it on a TomTom | [Installation](docs/installation.md) |
| Using it | [User guide](docs/user-guide.md) · [MeshCore messages](docs/messaging.md) |
| Adding the LoRa radio | [MeshCore radio](docs/meshcore.md) · [Hardware notes](docs/hardware.md) |
| Making a map | [Maps](docs/maps.md) |
| Compiling | [Building](docs/building.md) |
| Changing the code | [Development](docs/development.md) · [CLAUDE.md](CLAUDE.md) (project rules) |
| Knowing what changed | [Changelog](CHANGELOG.md) |

## Licence

tt-mesh-ui's code is under the **GNU GPL v2 or later** ([LICENSE](LICENSE)). Third-party components
keep their own licences (kernel and BusyBox GPL v2, glibc LGPL, LVGL and libxmp MIT, fonts OFL,
Twemoji CC BY 4.0…): see [THIRD_PARTY.md](THIRD_PARTY.md). Maps are © OpenStreetMap contributors.

The GPS of these devices needs a closed TomTom program. It is **not** distributed here: the TomTom extracts it
from its own original firmware ([how](docs/installation.md#the-gps-and-the-original-firmware)).

TomTom is a trademark of TomTom N.V. This project is neither affiliated with nor endorsed by TomTom.
