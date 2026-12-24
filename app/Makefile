# tt-mesh-ui - static OABI-compatible LVGL system UI for TomTom ONE (ARM9, kernel 2.6.13)
# Built with a modern arm-none-eabi gcc (no libc at runtime, see tt_sys.h).
CC      := arm-none-eabi-gcc
STRIP   := arm-none-eabi-strip
LVGL    ?= ../src/lvgl
XMP     ?= ../src/libxmp
XZ      ?= ../src/xz-embedded
BUILD   ?= ../build/app
OUT     ?= $(BUILD)/tt-mesh-ui
VERSION ?= $(shell cat ../VERSION 2>/dev/null || echo dev)
DATE    := $(shell date -u -d @$${SOURCE_DATE_EPOCH:-$$(date +%s)} +%Y-%m-%d)

ARCH    := -marm -march=armv4t -mtune=arm9tdmi -mfloat-abi=soft
COMMON  := $(ARCH) -O2 -ffunction-sections -fdata-sections -fno-common
CFLAGS  := $(COMMON) -Wall -Wno-unused-function -Wno-format-truncation \
           -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE \
           -DTT_VERSION='"$(VERSION)"' -DTT_BUILD_DATE='"$(DATE)"' -I. -I$(LVGL) -I$(XMP)/include \
           -DXZ_DEC_SINGLE -I$(XZ)/linux/include/linux -I$(XZ)/userspace
XMPFLAGS:= $(COMMON) -w -DLIBXMP_CORE_PLAYER -DLIBXMP_STATIC -I$(XMP)/include -I$(XMP)/src
LDFLAGS := $(ARCH) -nostartfiles -static -Wl,--gc-sections \
           -Wl,-Ttext-segment=0x8000 -Wl,-z,max-page-size=4096 -Wl,--build-id=none

XMP_SRC := $(addprefix $(XMP)/src/,virtual.c format.c period.c player.c read_event.c misc.c \
           dataio.c lfo.c scan.c control.c filter.c effects.c flow.c mixer.c mix_all.c \
           load_helpers.c load.c filetype.c hio.c smix.c memio.c rng.c win32.c \
           loaders/common.c loaders/itsex.c loaders/sample.c loaders/xm_load.c \
           loaders/mod_load.c loaders/s3m_load.c loaders/it_load.c)
LV_SRC  := $(shell find $(LVGL)/src -name '*.c')
XZ_SRC  := $(addprefix $(XZ)/linux/lib/xz/,xz_crc32.c xz_dec_stream.c xz_dec_lzma2.c)
APP     := main.c ui.c calib.c app_gps.c app_map.c app_music.c app_energy.c app_settings.c app_mesh.c app_stories.c mc.c mc_crypto.c emoji.c tz.c \
           gps.c audio.c hw.c power.c tt_util.c map_proc.c map/ttmap.c $(wildcard fonts/*.c) \
           demo/demo.c demo/scenes.c demo/gfx.c demo/synth.c \
           etr/etr.c etr/phys.c etr/course.c etr/pack.c etr/snd.c etr/r3d.c etr/etr_data.c \
           llm/llm.c
OBJ     := $(BUILD)/start.o $(patsubst %.c,$(BUILD)/app/%.o,$(APP)) \
           $(patsubst $(LVGL)/%.c,$(BUILD)/lvgl/%.o,$(LV_SRC)) \
           $(patsubst $(XMP)/src/%.c,$(BUILD)/xmp/%.o,$(XMP_SRC)) \
           $(patsubst $(XZ)/%.c,$(BUILD)/xz/%.o,$(XZ_SRC))

all: $(OUT)

$(OUT): $(OBJ)
	$(CC) $(LDFLAGS) -o $@.elf $(OBJ) -lm -lc -lgcc
	$(STRIP) -o $@ $@.elf
	python3 -I fixflags.py $@

$(BUILD)/start.o: start.S
	@mkdir -p $(dir $@)
	$(CC) $(ARCH) -c -o $@ $<

# version and build date are compiled into the About page
$(BUILD)/app/app_settings.o: ../VERSION

# the map renderer uses the ARM926EJ-S's ARMv5TE instructions (faster multiplies)
$(BUILD)/app/map/ttmap.o: CFLAGS += -march=armv5te -mtune=arm926ej-s -O3
# so do the demo's renderer and synthesizer (inner loops: -O3, ARMv5TE)
$(BUILD)/app/demo/%.o: CFLAGS += -march=armv5te -mtune=arm926ej-s -O3

# and the language model of Stories (SMLAxy multiplies)
$(BUILD)/app/llm/%.o: CFLAGS += -march=armv5te -mtune=arm926ej-s -O3

# and the Extreme Tux Racer port (its physics uses soft floats)
$(BUILD)/app/etr/%.o: CFLAGS += -march=armv5te -mtune=arm926ej-s -O3

$(BUILD)/app/%.o: %.c $(wildcard *.h) $(wildcard map/*.h) $(wildcard demo/*.h) $(wildcard etr/*.h) $(wildcard llm/*.h) lv_conf.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

# xz-embedded (format 2 maps): -O3, ARMv5TE like the renderer
$(BUILD)/xz/%.o: $(XZ)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(COMMON) -march=armv5te -mtune=arm926ej-s -O3 -w -DXZ_DEC_SINGLE -I$(XZ)/linux/include/linux -I$(XZ)/userspace -c -o $@ $<

$(BUILD)/lvgl/%.o: $(LVGL)/%.c lv_conf.h
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/xmp/%.o: $(XMP)/src/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(XMPFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD)

.PHONY: all clean
