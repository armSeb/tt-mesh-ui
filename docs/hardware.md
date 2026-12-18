**English** · [Français](hardware.fr.md)

# Hardware notes

What follows comes from TomTom's kernel sources (golinux-tt1114405), `/proc/barcelona/*` and
measurements on the devices. Points marked "to be confirmed" are not confirmed yet.

## TomTom ONE 2nd Edition (4N00.005, "CORK" board)

- Samsung **S3C2412** (ARM926EJ-S, ARMv5TEJ, no FPU, ~200-266 MHz, DVS cpufreq), 32 MB SDRAM,
  EON EN29LV NOR (`/mnt/flash`, ngffs), 320×240 RGB565 screen (`/dev/fb`), resistive touchscreen (`/dev/ts`).
- Charger: **LTC3455**. Charge current = 1000 × V(PROG) / 2.49 kΩ, read on the ADC (`/dev/adc`,
  `ADC_CHRG` channel). No discharge current sensor (the Energy app estimates the draw from the slope
  of the level). 1100 mAh battery.
- **WM8711** codec (`/dev/dsp`), **Global Locate** GPS (`gltt` daemon → `/var/run/gpspipe` FIFO),
  **CSR BlueCore3** Bluetooth on ttySAC2 (460800 baud, 26 MHz clock).
- The SD card and the internal memory share one reader: an inserted card boots first and hides the
  internal memory.
- Kernel 2.6.13, **OABI**: system calls are `swi 0x900000+NR` (see `app/tt_sys.h`).
- On/Off button: `/dev/hwstatus`; `patches/kernel/0001` adds the live state (short / long press).
- **UART0** (`/dev/ttySAC0`): **TP17 = TX**. RX not found on the board yet. UART0 also goes to the
  dock (mini-USB). The kernel decompressor used to write to it at boot: `patches/kernel/0002` silences
  it; the UART is kept for the MeshCore radio.
- **J3** (8 pins, not fitted): 1 = 3.3 V, 8 = ground, 2-7 unknown (probably JTAG).
- Interesting pins: GPG2 = FACTORY_TEST_POINT = EINT10 (can wake the device), GPH2/GPH3 = UART0,
  GPG6/GPG7/GPG3 = screen SPI.

## TomTom XL IQ Routes ("Livorno" board)

- Same S3C2412 (264 MHz), **64 MB** RAM, **480×272** screen (AUO A043FW03V1, tfttype 19, or Samsung
  LMS430HF12), same WM8711 codec, same LTC3455 charger (PROG resistor 2260 Ω, modelid 35).
- **Broadcom BCM4750 "Barracuda"** GPS (gpstype 130): `glgps` daemon + `/etc/glconfig.xml`. The chip
  reports a date 1024 weeks early (GPS week rollover): `app/gps.c` corrects it.
- No Bluetooth, no SD reader: internal memory only (3.9 GB, FAT32).
- Backlight through `/sys/class/backlight/s3c` (PWM on timer 1, inverted); `patches/kernel/0004`
  turns it back on after the screen sleeps. `patches/kernel/0003`: the touchscreen driver scaled
  touches to 320×240 with this panel.
- **UART0**: 2×6 row of pads at the edge of the shield; seen from the TomTom, TX bottom left and RX top
  left. Link checked both ways with the MeshCore radio.
- The XL's `ttsystem` has the kernel in the first section and the initramfs in the second (the
  opposite of the ONE); the boot loader accepts images signed by `tools/mkttimage`.

## Storage and files

| Path | Use |
|---|---|
| `/mnt/flash/tt-mesh-ui.cfg` | settings (copy in `tt-mesh-ui/` on the card) |
| `/mnt/flash/tt-mesh-ui.cal` | touchscreen calibration (copy `calib.txt` on the card) |
| `/mnt/flash/tt-mesh-ui.regions`, `.chregions` | known MeshCore regions, region of each channel |
| `tt-mesh-ui/gltt`, `glgps`, `gllib/` | GPS daemon extracted from the original firmware |
| `tt-mesh-ui/meshcore/messages.txt`, `unread.txt` | MeshCore history and unread counts |
| `tt-mesh-ui/maps/*.ttm` | maps |
| `/tmp/rc.log`, `/tmp/tt-mesh-ui.log` | boot log, interface errors |
