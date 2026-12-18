**English** · [Français](meshcore.fr.md)

# MeshCore radio

tt-mesh-ui's MeshCore app talks to a [MeshCore](https://github.com/meshcore-dev/MeshCore) **companion**
radio wired to the TomTom's UART0 (`/dev/ttySAC0`, 115200 8N1, 3.3 V), with the same protocol as the
phone app (frames `<` + 16-bit LE length + data to the radio, `>` the other way).

Tested setup: **Pro Micro nRF52840** (nice!nano clone) + **SX1262** module (HT-RA62), MeshCore
companion firmware v1.19.0 with the `meshcore/0001-*.patch` patch, which adds a real hardware UART to
the serial companion (the official one only talks over USB).

## Firmware

    git clone https://github.com/meshcore-dev/MeshCore && cd MeshCore
    git checkout 0ec9083 && git am ../tt-mesh-ui/meshcore/0001-*.patch
    pio run -e ProMicro_companion_radio_serial -t create_uf2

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

## On the TomTom

- The radio is opened once the SD card is mounted (or after 25 s without a card), so that the
  history `tt-mesh-ui/meshcore/messages.txt` is read first.
- On connection: identification, time (GPS, otherwise the radio's clock sets the TomTom), contacts,
  channels, waiting messages. After deep sleep, the messages the radio received are fetched again.
- Nothing else may write to UART0 (neither the kernel nor `/etc/rc`): see `patches/kernel/0002`.
- Testing without a radio: `python3 tools/fake_radio.py &` then the simulator (see
  [development.md](development.md)).
