**English** · [Français](building.fr.md)

# Building

One command compiles the kernel, BusyBox and the interface, and signs the image. The sources are pinned and fetched from
GitHub by `scripts/fetch.sh` (TomTom's own GPL servers are gone).

## On Debian, Ubuntu or Mint

    sudo apt install build-essential git python3 zip patch gcc-arm-none-eabi libnewlib-arm-none-eabi libc6-i386
    git clone https://github.com/armSeb/tt-mesh-ui && cd tt-mesh-ui
    make                                      # about 2 minutes the first time

`libc6-i386` is there because the TomTom toolchain is made of 32-bit x86 programs.

| Result | What it is |
|---|---|
| `out/ttsystem` | the whole system, to [install](installation.md) |
| `out/ttn` | the interface alone: an official `ttsystem` starts it from the root of the card instead of the navigation |

## With Docker

    docker build -t tt-mesh-ui-build docker/
    docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make

## Targets

| Command | Effect |
|---|---|
| `make install DEST=/media/$USER/INTERNAL` | copies to the plugged-in TomTom, after saving `ttsystem.orig` |
| `make release` | `out/tt-mesh-ui-<version>.zip` and `SHA256SUMS` |
| `make fetch`, `kernel`, `busybox`, `ttui` | one part only |
| `make map PBF=…` | a [map](maps.md) |
| `make clean`, `make distclean` | removes the results, or the sources as well |

## Optional files

These go in the `tt-mesh-ui` folder of the TomTom. They are not in the repository.

| Command | Makes | From |
|---|---|---|
| `make tuxracer ETR=path/to/etr-0.8.4` | `out/tuxracer.dat` | the sources of [Extreme Tux Racer](https://sourceforge.net/projects/extremetuxracer/) 0.8.4 |
| `make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin` | `out/stories.dat` | [tinyllamas](https://huggingface.co/karpathy/tinyllamas) and [llama2.c](https://github.com/karpathy/llama2.c) |
| `make assistant MODEL=Supra2.5-Pro-Instruct/` | `out/assistant.dat` | [Supra2.5-Pro-Instruct](https://huggingface.co/SupraLabs/Supra2.5-Pro-Instruct) |

They need `pip install numpy`, plus `pillow` and ffmpeg for Tux Racer, and `"tokenizers<1"` for the assistant.

## What is inside

- **Kernel**: TomTom GPL 2.6.13 (golinux-tt1114405) with the OpenTom patch (frequency scaling, USB gadget) and
  `patches/kernel/` (On/Off button, silent UART0, touchscreen and backlight of the XL), built with TomTom's gcc 3.3.4 and
  glibc 2.3.2 (OABI).
- **BusyBox** 1.22.1, complete (346 commands).
- **tt-mesh-ui**: LVGL 9.2 and libxmp, one static program built with `arm-none-eabi-gcc`.
- A fast `/etc/rc`, an initramfs made without root privileges, and the TTBL signature of OpenTom's `mkttimage`.

Origins and licences: [THIRD_PARTY.md](../THIRD_PARTY.md).

## GitHub Actions

`.github/workflows/build.yml` builds every pull request and every push to `main`, and keeps the result as an artifact. A
`vX.Y.Z` tag publishes a release with `ttsystem`, the archive and the SHA-256 sums.
