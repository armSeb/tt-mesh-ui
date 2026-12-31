**English** · [Français](installation.fr.md)

# Installation

tt-mesh-ui is one file, `ttsystem`, which the TomTom starts instead of its own. Installing it means swapping
that file; going back means swapping it again.

## 1. Get the file

- **Release**: `ttsystem` on the [releases page](https://github.com/armSeb/tt-mesh-ui/releases), when there is one.
- **Latest build**: signed in to GitHub, the `tt-mesh-ui` artifact of a run on the
  [Actions page](https://github.com/armSeb/tt-mesh-ui/actions).
- **Your own**: `make`, see [Building](building.md).

## 2. Copy it

1. Plug the TomTom in over USB. It shows up as a drive.
2. Rename its `ttsystem` to `ttsystem.orig`. **Keep this file**: the GPS needs it, and it is your way back.
3. Copy the new `ttsystem` to the same place, the root of the drive.
4. Eject the drive, unplug, press reset.

From a build folder, `make install DEST=/media/$USER/INTERNAL` does steps 2 and 3.

> **TomTom ONE: try it first on an SD card.** With a card inserted, the card starts and the internal memory is
> hidden. Put `ttsystem` at the root of a FAT32 card, and `ttsystem.orig` next to it for the GPS. Take the card
> out to find the original TomTom again.

## 3. First start

<p align="center">
  <img src="images/en/desktop.png" width="49%" alt="Desktop">
  <img src="images/en/language.png" width="49%" alt="Choosing the language">
</p>

The desktop appears within seconds. Then:

- **Language**: the interface starts in English. Settings › Langue · Language switches to French.
- **Time**: set by the GPS on its first fix (or by the MeshCore radio). Choose your time zone in
  Settings › Date and time.
- **Touch**: if touches land beside your finger, Settings › Display › Calibrate touch.

<p align="center">
  <img src="images/en/clock.png" width="49%" alt="Date and time">
  <img src="images/en/calibration.png" width="49%" alt="Touch calibration">
</p>

## The GPS and the original firmware

Most of these TomToms have a GPS chip that only a closed TomTom program can drive (`gltt` on the ONE,
`glgps` on the XL). There is no free alternative and it is not distributed here, so at first boot the TomTom
**extracts it from its own original firmware**: `ttsystem.orig`, on the card or in the memory. The result is kept
in the `tt-mesh-ui` folder.

- Without the original firmware, everything works except the GPS.
- The original `ttsystem` of a ONE also suits the XL.
- Modified firmwares that keep the programs in the memory (`bin/`, `9510/`) are found too.
- Devices with a SiRF chip need nothing: it speaks NMEA directly.

## Files on the card

"The card" is the SD card of a ONE, or the internal memory when there is none (always the case on the XL).
Everything below is optional and goes in its `tt-mesh-ui` folder, created at first start.

| File | For | Size | Where it comes from |
|---|---|---|---|
| `maps/*.ttm` | Map | from a few MB (an island) to a few GB (a country) | [Making a map](maps.md) |
| `tuxracer.dat` | Tux Racer: four more courses, music and sounds | 3.6 MB | [`make tuxracer`](building.md#optional-files) |
| `stories.dat` | Stories | 8 MB | [`make stories`](building.md#optional-files) |
| `assistant.dat` | Assistant (XL) | 36 MB | [`make assistant`](building.md#optional-files) |

Music (`.xm`, `.mod`, `.s3m`, `.it`) can be in any folder of the card. The interface writes there too: a copy of
the settings, the MeshCore history, the extracted GPS program ([full list](hardware.md#storage-and-files)).

## Updating

Replace `ttsystem` with the new one and press reset. Settings, messages and maps stay. **Do not rename the old
tt-mesh-ui file to `ttsystem.orig`**: that name is for TomTom's.

## Going back to TomTom

Delete `ttsystem`, rename `ttsystem.orig` to `ttsystem`, press reset. The `tt-mesh-ui` folder can be deleted.

## If something goes wrong

The TomTom is a USB network card with telnet, on by default, even when the screen stays dark: plug it into a PC
and

    telnet 192.168.2.10

| What you see | Where to look |
|---|---|
| Nothing starts | Press reset again; put `ttsystem.orig` back; check that the file was copied whole |
| "No map" | A `.ttm` file in `tt-mesh-ui/maps/` or at the root of the card |
| The GPS never starts | `tt-mesh-ui/gl.log`: "introuvable" means the original firmware was not found |
| The GPS searches for a long time | The first fix wants a clear view of the sky; see the Satellites app |
| "No MeshCore radio found" | [Wiring and firmware of the radio](meshcore.md) |
| The interface restarts | `/tmp/tt-mesh-ui.log` and `/tmp/rc.log`, over telnet |

Telnet has no password: turn the USB network off in Settings › USB network if the TomTom is plugged into a
computer you do not trust.
