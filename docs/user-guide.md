**English** · [Français](user-guide.fr.md)

# User guide

The pictures come from the 480×272 interface of the XL; the ONE has the same pages on a smaller screen. MeshCore
has [its own guide](messaging.md).

[Finding your way](#finding-your-way) · [Map](#map) · [GPS and satellites](#gps-and-satellites) · [Music](#music) ·
[Energy](#energy) · [Tux Racer](#tux-racer) · [Demo](#demo) · [Stories and Assistant](#stories-and-assistant) ·
[Settings](#settings)

## Finding your way

<p align="center">
  <img src="images/en/desktop.png" width="49%" alt="Desktop">
  <img src="images/en/apps.png" width="49%" alt="App grid">
</p>

**Desktop**: the clock, a music shortcut and a GPS shortcut. Touch **Apps**, or swipe up, to open the app grid.

**Status bar**, at the top of every page:

- the **arrow** on the left goes back one page;
- the **time** goes straight back to the desktop;
- the **icons** (unread messages, volume, GPS, battery) open the quick settings;
- the **power symbol** opens the Power menu.

<p align="center">
  <img src="images/en/quick-settings.png" width="49%" alt="Quick settings">
  <img src="images/en/power.png" width="49%" alt="Power menu">
</p>

**On/Off button**: a short press turns the screen off and on, a long press opens the Power menu.

| | Screen sleep | Deep sleep |
|---|---|---|
| What stops | the screen | everything |
| Music | goes on | stops |
| MeshCore radio | receives | receives; the messages are fetched at wake-up |
| Wakes up with | the button, or a touch | the button only |

Both also come on their own after a delay, chosen in [Settings › Sleep](#settings). Deep sleep waits while music
plays or USB is plugged in.

## Map

<p align="center">
  <img src="images/en/map.png" width="49%" alt="Map around the GPS position">
  <img src="images/en/map-nodes.png" width="49%" alt="MeshCore nodes on the map">
</p>

You need a map file: see [Making a map](maps.md).

- **Drag** to move, **+** and **−** to zoom.
- The **arrow** at the bottom right follows the GPS position (blue dot, with a point in the direction of travel).
  It goes out when you drag the map; touch it to come back.
- The **people button** chooses the MeshCore nodes: repeaters and contacts, repeaters only, or none.
- **Touch a node** for its distance, direction and last advert, then its card for the details. Nodes close together
  are grouped under a number: touching it zooms in, or lists them when they are at the same place.
- The **gauge button** times the drawing of the picture, for the curious.

## GPS and satellites

<p align="center">
  <img src="images/en/gps.png" width="49%" alt="GPS">
  <img src="images/en/satellites.png" width="49%" alt="Satellites">
</p>

**GPS** shows speed, heading, position, altitude and precision (the lower the HDOP, the better). **Satellites**
shows where they are in the sky and how well each one is received; green ones are used for the position.

The GPS also sets the clock. It can be turned off in the quick settings to save the battery.

## Music

<p align="center">
  <img src="images/en/music-spectrum.png" width="49%" alt="Spectrum and level of each channel">
  <img src="images/en/music-tracker.png" width="49%" alt="Tracker view">
</p>

Plays tracker modules (`.xm`, `.mod`, `.s3m`, `.it`) from any folder of the card. The **list** button opens the
folders; the files of a folder follow each other. Touch the picture to switch between the **spectrum** and the
**tracker view**. Music goes on in the other apps and with the screen off.

## Energy

<p align="center">
  <img src="images/en/energy.png" width="60%" alt="Energy">
</p>

Level, voltage, and the last hour as a graph. While charging: the measured current and the time to full. On
battery, the TomTom has no current sensor: draw and runtime are **estimated** from how fast the level drops, after
about 12 minutes.

## Tux Racer

<p align="center">
  <img src="images/en/tux-menu.png" width="49%" alt="The five courses">
  <img src="images/en/tux-race.png" width="49%" alt="Bunny Hill">
</p>

[Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/) and its original physics, with one finger:

- **left or right**: steer;
- **top of the screen**: hold to load a jump, let go to jump;
- **bottom**: brake.

Catch herring and beat the clock to win up to three stars. Bunny Hill is built in; the other courses, the music and
the sounds need [`tuxracer.dat`](installation.md#files-on-the-card). Expect about 24 pictures per second on the XL.

<p align="center">
  <img src="images/en/tux-river.png" width="49%" alt="Frozen River">
  <img src="images/en/tux-daggers.png" width="49%" alt="Path of Daggers">
</p>

## Demo

<p align="center">
  <img src="images/en/demo-1.png" width="32%" alt="Geodesic sphere">
  <img src="images/en/demo-2.png" width="32%" alt="Tunnel">
  <img src="images/en/demo-3.png" width="32%" alt="Chrome knot">
  <img src="images/en/demo-4.png" width="32%" alt="Waves">
  <img src="images/en/demo-5.png" width="32%" alt="Voxel landscape">
  <img src="images/en/demo-6.png" width="32%" alt="Kaleidoscope">
</p>

*MAILLAGE* ("mesh" in French): 5 min 42 and 11 scenes in the style of the demoscene. No video, no recording: the 3D
and the synthesizer are computed live, with integers only. Touch the screen for the frame rate, touch again to quit.

## Stories and Assistant

<p align="center">
  <img src="images/en/stories.png" width="49%" alt="Choosing a hero">
  <img src="images/en/story.png" width="49%" alt="A story">
  <img src="images/en/assistant.png" width="49%" alt="Assistant">
  <img src="images/en/answer.png" width="49%" alt="An answer">
</p>

Two small language models that run **on the TomTom itself**: nothing is sent anywhere. Both only speak English.

- **Stories** makes up a children's story from a hero, or from the opening you type. On the XL, it writes about 7
  tokens (pieces of words) per second.
- **Assistant** answers short questions. It is slow (a little under one token per second) and **often wrong**: a
  curiosity, not a source of information. It needs the 64 MB of the XL.

They need [`stories.dat` and `assistant.dat`](installation.md#files-on-the-card). The speeds in the pictures are those
of a PC.

## Settings

<p align="center">
  <img src="images/en/settings.png" width="49%" alt="Settings">
  <img src="images/en/sleep.png" width="49%" alt="Sleep">
</p>

| Page | What it holds |
|---|---|
| Display | brightness, touch calibration |
| Sound | volume |
| Sleep | delay of screen sleep and of deep sleep, wake on touch, radio Bluetooth off during deep sleep |
| GPS | on / off, state of the receiver |
| Bluetooth | the ONE's chip; its free driver is still being written |
| Date and time | time zone (22), automatic summer time |
| Langue · Language | English or French; the interface restarts, messages and settings are kept |
| USB network | Ethernet over USB and telnet (`192.168.2.10`) |
| About | version, model, memory, uptime |

**Calibrating touch**: touch the four targets with something thin, check that the dot follows your finger, then Save.
Without an answer, the old setting comes back after 20 seconds.
