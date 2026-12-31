**English** · [Français](meshcore.fr.md)

# MeshCore radio

This page explains how to build the [MeshCore](https://github.com/meshcore-dev/MeshCore) **companion radio** and wire it
inside the TomTom. To send messages once it works: [MeshCore messages](messaging.md).

<p align="center">
  <img src="images/en/mesh-radio.png" width="49%" alt="Radio tab, radio connected">
  <img src="images/en/mesh-repeaters.png" width="49%" alt="Repeaters in range">
</p>

## What you need

| Part | Tested setup |
|---|---|
| TomTom | XL IQ Routes (link checked both ways); on the ONE, the RX pad is still missing |
| Microcontroller | Pro Micro nRF52840 (nice!nano clone) |
| Radio | SX1262 module (HT-RA62) and its antenna, **connected before transmitting** |
| Firmware | MeshCore companion v1.19.0 with the two patches of `meshcore/` |

The steps: prepare the firmware, flash it, wire the SX1262, then run three wires to the TomTom (TX, RX, ground).

## Firmware

    git clone https://github.com/meshcore-dev/MeshCore && cd MeshCore
    git checkout 0ec9083 && git am ../tt-mesh-ui/meshcore/0*.patch
    pio run -e ProMicro_companion_radio_serial -t create_uf2

The two patches, in `meshcore/`: `0001-*.patch` adds a real hardware UART to the serial companion (the official one only
talks over USB); `0002-*.patch` lets the TomTom turn the radio's Bluetooth on and off (`get ble`, `set ble on|off` in the
CLI).

Two variants:

- `ProMicro_companion_radio_serial`: UART + USB.
- `ProMicro_companion_radio_serial_ble`: UART + USB + BLE (phone app), PIN 123456 (can be changed in
  the app). Every interface gets every frame: in practice one client at a time (the phone to set it up,
  then the TomTom), otherwise they steal each other's waiting messages.

Flashing: double-press RST (reset to ground), the `NICENANO` drive shows up, copy the `.uf2` to it.

## Wiring

Companion UART: **D0 = P0.08 = RX**, **D1 = P0.06 = TX**. Pro Micro TX to TomTom RX, Pro Micro RX
from TomTom TX, common ground. Where UART0 is on the TomTom: [hardware.md](hardware.md). The Pro
Micro's USB stays active; the firmware's GPS is disabled (its driver also uses Serial1).

SX1262 (MeshCore's `promicro` variant):

| SX1262 | Pro Micro | nRF |
|---|---|---|
| NSS | D13 | P1.13 |
| SCK | D12 | P1.11 |
| MOSI | D14 | P1.15 |
| MISO | D15 | P0.02 |
| BUSY | D16 | P0.29 |
| DIO1 | D11 | P0.10 |
| RESET | D10 | P0.09 |
| RXEN | D2 | P0.17 (if the module has one) |

DIO2 = RF switch, 1.8 V TCXO on DIO3, 3.3 V supply.

## Checking

On the TomTom, open MeshCore: the dot of the **Radio** tab turns green, and the page shows the radio's name, frequency and
battery. Otherwise:

- "No MeshCore radio found": are TX and RX crossed? Is the ground common? Does the firmware have patch `0001`?
- The radio is opened a few seconds after boot: wait half a minute before drawing conclusions.
- Set the frequency, the name and private channels with the phone app (BLE variant), then disconnect it.

## Protocol and behaviour

The link is the TomTom's UART0 (`/dev/ttySAC0`, 115200 8N1, 3.3 V), with the same protocol as the phone app: frames `<` +
16-bit LE length + data to the radio, `>` the other way.

- The radio is opened once the SD card is mounted (or after 25 s without a card), so that the
  history `tt-mesh-ui/meshcore/messages.txt` is read first.
- On connection: identification, time (GPS, otherwise the radio's clock sets the TomTom), contacts,
  channels, waiting messages. After deep sleep, the messages the radio received are fetched again.
- Radio clock: as soon as the GPS has a fix, its time goes to the radio, then every 30 minutes. A
  MeshCore clock never goes back (others would take its messages for replays): a radio that is ahead
  refuses it, and the Radio tab says by how much.
- Bluetooth: with the `0002` patch, Settings › Sleep (or the Radio tab) can turn the radio's
  Bluetooth off during deep sleep: the phone lets go of the radio and its battery lasts longer. It
  comes back on at wake-up (and whenever the TomTom finds it off while awake). Not saved in the radio:
  it always starts with Bluetooth on, and turns it back on by itself 12 h after `set ble off`, in case
  the TomTom is gone. The patch also adds `start dfu`: the radio restarts into its bootloader's
  Bluetooth OTA mode, to update it with the build's `firmware.zip` (nRF DFU or nRF Connect).
- Status and telemetry of a repeater, room server or sensor (touch and hold it, then "Status and
  telemetry"): the TomTom logs in (blank password = guest on a repeater; otherwise it asks, and keeps
  the password in `/mnt/flash/tt-mesh-ui.logins`), then asks for the status (battery, uptime, noise
  floor, last signal, packets, airtime, duplicates) and the Cayenne LPP readings (voltage,
  temperature, humidity, pressure, position...). A guest only gets the basic readings.
- Map: the nodes of the radio's contact list whose advert carries a position are shown on the Map. A
  node that does not share its position, or that the radio did not keep as a contact, is not there.
- Nothing else may write to UART0 (neither the kernel nor `/etc/rc`): see `patches/kernel/0002`.
- Testing without a radio: `python3 tools/fake_radio.py &` then the simulator (see
  [development.md](development.md)).
