# tt-mesh-ui : builds a complete TomTom ONE / XL ttsystem from source (GPL-2.0-or-later, see LICENSE)
#
#   make                         -> out/ttsystem   (kernel + busybox + tt-mesh-ui + rootfs, signed)
#   make install DEST=/media/... -> copy to the mounted TomTom (backs up the old ttsystem)
#
# Everything is built from source: no TomTom binary is used or shipped.
# (On Global Locate GPS units, /etc/rc fetches the closed GPS engine (gltt, or glgps on the XL) from
#  the unit's own firmware at first boot; see rootfs/etc/rc.)

SRC      ?= src
BUILD    ?= build
OUT      ?= out

TC       := $(abspath $(SRC))/gcc-3.3.4_glibc-2.3.2
SYSROOT  := $(TC)/arm-linux/sys-root
XPATH    := $(TC)/bin:$(PATH)
KVER     := 2.6.13
KMAKE    := PATH=$(XPATH) $(MAKE) -C $(BUILD)/kernel ARCH=arm CROSS_COMPILE=arm-linux- EXTRAVERSION=
KMODS    := drivers/usb/gadget/s3c24xx_udc.ko drivers/usb/gadget/g_ether.ko
LIBS     := ld-linux.so.2 libc.so.6 libcrypt.so.1 libm.so.6 libnss_files.so.2 libpthread.so.0 libdl.so.2 librt.so.1
ROOTFS   := $(BUILD)/rootfs
JOBS     ?= -j$(shell nproc)

ZIMAGE   := $(BUILD)/kernel/arch/arm/boot/zImage
BUSYBOX  := $(BUILD)/busybox/busybox
TTUI     := $(BUILD)/app/tt-mesh-ui
VERSION  := $(shell cat VERSION)
MKTT     := $(BUILD)/tools/mkttimage

all: $(OUT)/ttsystem

# ------------------------------------------------------------------ sources
$(SRC)/.fetched: scripts/fetch.sh
	sh scripts/fetch.sh $(SRC)
	touch $@
fetch: $(SRC)/.fetched

# ------------------------------------------------------------------- kernel
$(BUILD)/kernel/.config: $(SRC)/.fetched config/kernel.config $(wildcard patches/kernel/*.patch)
	rm -rf $(BUILD)/kernel && mkdir -p $(BUILD)
	cp -a $(SRC)/kernel $(BUILD)/kernel && rm -rf $(BUILD)/kernel/.git
	for p in patches/kernel/*.patch; do patch -d $(BUILD)/kernel -p1 < $$p || exit 1; done
	cp config/kernel.config $@
	yes '' | $(KMAKE) oldconfig >/dev/null

$(ZIMAGE): $(BUILD)/kernel/.config
	$(KMAKE) $(JOBS) zImage modules
	@touch $@
kernel: $(ZIMAGE)

# ------------------------------------------------------------------ busybox
# full busybox (defconfig = every applet); patches/busybox: builds with the old 2.6.13 kernel headers
# (nand/ubi tools and fstrim are off: no NAND, UBI or FITRIM in this kernel)
$(BUSYBOX): $(SRC)/.fetched config/busybox.config $(wildcard patches/busybox/*.patch)
	rm -rf $(BUILD)/busybox && mkdir -p $(BUILD)
	cp -a $(SRC)/busybox $(BUILD)/busybox && rm -rf $(BUILD)/busybox/.git
	for p in patches/busybox/*.patch; do patch -d $(BUILD)/busybox -p1 < $$p || exit 1; done
	cp config/busybox.config $(BUILD)/busybox/.config
	yes '' | PATH=$(XPATH) $(MAKE) -C $(BUILD)/busybox CROSS_COMPILE=arm-linux- oldconfig >/dev/null
	PATH=$(XPATH) $(MAKE) -C $(BUILD)/busybox CROSS_COMPILE=arm-linux- $(JOBS)
busybox: $(BUSYBOX)

# --------------------------------------------------------------------- ttui
$(TTUI): $(SRC)/.fetched VERSION $(wildcard app/*.c app/*.h app/*.S app/lv_conf.h app/fonts/*.c app/map/*.c app/map/*.h app/demo/*.c app/demo/*.h app/etr/*.c app/etr/*.h app/llm/*.c app/llm/*.h)
	$(MAKE) -C app $(JOBS) LVGL=$(abspath $(SRC))/lvgl XMP=$(abspath $(SRC))/libxmp BUILD=$(abspath $(BUILD))/app
ttui: $(TTUI)

# -------------------------------------------------------------------- tools
$(MKTT): tools/mkttimage.c tools/md5.c tools/blowfish.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -w -o $@ $^

# ------------------------------------------------------------------- rootfs
$(BUILD)/initramfs.cpio.gz: $(ZIMAGE) $(BUSYBOX) $(TTUI) VERSION config/devices.list $(wildcard rootfs/etc/*)
	rm -rf $(ROOTFS) && mkdir -p $(ROOTFS)/lib $(ROOTFS)/bin $(ROOTFS)/usr/sbin
	PATH=$(XPATH) $(MAKE) -C $(BUILD)/busybox CROSS_COMPILE=arm-linux- CONFIG_PREFIX=$(abspath $(ROOTFS)) install >/dev/null
	cp -a rootfs/. $(ROOTFS)/
	echo $(VERSION) > $(ROOTFS)/etc/version
	ln -sf etc/rc $(ROOTFS)/init
	for l in $(LIBS); do cp -L $(SYSROOT)/lib/$$l $(ROOTFS)/lib/$$l; done
	PATH=$(XPATH) arm-linux-strip --strip-unneeded $(ROOTFS)/lib/*.so* 2>/dev/null || true
	for m in $(KMODS); do mkdir -p $(ROOTFS)/lib/modules/$(KVER)/kernel/$$(dirname $$m); \
		cp $(BUILD)/kernel/$$m $(ROOTFS)/lib/modules/$(KVER)/kernel/$$m; done
	install -m 755 $(TTUI) $(ROOTFS)/bin/tt-mesh-ui
	python3 -I tools/mkinitramfs.py config/devices.list $(ROOTFS) $@

$(OUT)/ttsystem: $(BUILD)/initramfs.cpio.gz $(ZIMAGE) $(MKTT)
	@mkdir -p $(OUT)
	$(MKTT) $(BUILD)/initramfs.cpio.gz $(ZIMAGE) > $@
	cp $(TTUI) $(OUT)/ttn
	@ls -l $(OUT)/ttsystem $(OUT)/ttn
	@echo "== $(OUT)/ttsystem ready, tt-mesh-ui $(VERSION) ($(OUT)/ttn = the UI alone, to run it from an official ttsystem)"

# release archive: ttsystem + ttn + readme, changelog and licences, for GitHub releases
DOCS     := README.md README.fr.md CHANGELOG.md CHANGELOG.fr.md LICENSE THIRD_PARTY.md THIRD_PARTY.fr.md CLAUDE.md
release: $(OUT)/ttsystem
	rm -rf $(OUT)/tt-mesh-ui-$(VERSION) && mkdir -p $(OUT)/tt-mesh-ui-$(VERSION)
	cp -r $(OUT)/ttsystem $(OUT)/ttn $(DOCS) docs $(OUT)/tt-mesh-ui-$(VERSION)/
	if [ -f $(OUT)/tuxracer.dat ]; then cp $(OUT)/tuxracer.dat $(OUT)/tt-mesh-ui-$(VERSION)/; fi
	if [ -f $(OUT)/stories.dat ]; then cp $(OUT)/stories.dat $(OUT)/tt-mesh-ui-$(VERSION)/; fi
	cd $(OUT) && zip -qr tt-mesh-ui-$(VERSION).zip tt-mesh-ui-$(VERSION) && sha256sum ttsystem tt-mesh-ui-$(VERSION).zip > SHA256SUMS

# -------------------------------------------------------------------- maps
# make map PBF=region.osm.pbf  ->  out/<region>.ttm   (pip install osmium shapely pillow)
map: $(SRC)/.fetched
	@test -n "$(PBF)" || { echo "usage: make map PBF=region.osm.pbf"; exit 1; }
	@mkdir -p $(OUT)
	python3 tools/mkmap/mkmap.py --lvgl $(SRC)/lvgl $(PBF) $(OUT)/$(basename $(basename $(notdir $(PBF)))).ttm
XZDIR := $(SRC)/xz-embedded
maprender: tools/mkmap/maprender.c app/map/ttmap.c app/map/ttmap.h $(SRC)/.fetched
	@mkdir -p $(BUILD)/tools
	$(CC) -O2 -DTTMAP_HOST -DXZ_DEC_SINGLE -Iapp/map -I$(XZDIR)/linux/include/linux -I$(XZDIR)/userspace \
		-o $(BUILD)/tools/maprender tools/mkmap/maprender.c app/map/ttmap.c \
		$(addprefix $(XZDIR)/linux/lib/xz/,xz_crc32.c xz_dec_stream.c xz_dec_lzma2.c) -lm

# --------------------------------------------------------------- Tux Racer
# make tuxracer ETR=path/to/etr-0.8.4  ->  out/tuxracer.dat (courses, music, sounds) and app/etr/etr_data.c
# (pip install numpy pillow, and ffmpeg)
tuxracer:
	@test -n "$(ETR)" || { echo "usage: make tuxracer ETR=path/to/etr-0.8.4"; exit 1; }
	@mkdir -p $(OUT)
	python3 -I tools/etr/mketr.py $(ETR) app/etr/etr_data.c $(OUT)/tuxracer.dat

# ---------------------------------------------------------------- Stories
# make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin  ->  out/stories.dat   (pip install numpy, ~3 min)
# (https://huggingface.co/karpathy/tinyllamas and https://github.com/karpathy/llama2.c, both MIT)
stories:
	@test -n "$(MODEL)" && test -n "$(TOKENIZER)" || { echo "usage: make stories MODEL=stories15M.bin TOKENIZER=tokenizer.bin"; exit 1; }
	@mkdir -p $(OUT)
	python3 -I tools/llm/mkstories.py $(MODEL) $(TOKENIZER) $(OUT)/stories.dat
# make assistant MODEL=Supra2.5-Pro-Instruct/  ->  out/assistant.dat   (pip install numpy "tokenizers<1", ~3 min)
# (config.json, tokenizer.json and model.safetensors of https://huggingface.co/SupraLabs/Supra2.5-Pro-Instruct, Apache-2.0)
assistant:
	@test -n "$(MODEL)" || { echo "usage: make assistant MODEL=Supra2.5-Pro-Instruct/"; exit 1; }
	@mkdir -p $(OUT)
	python3 -I tools/llm/mkchat.py $(MODEL) $(OUT)/assistant.dat
llmrun: tools/llm/llmrun.c app/llm/llm.c app/llm/llm.h
	@mkdir -p $(BUILD)/tools
	$(CC) -O2 -Iapp/llm -o $(BUILD)/tools/llmrun tools/llm/llmrun.c app/llm/llm.c -lm

# ------------------------------------------------------------------ install
install: $(OUT)/ttsystem
	@test -n "$(DEST)" && test -d "$(DEST)" || { echo "usage: make install DEST=/media/<user>/<TomTom>"; exit 1; }
	@if [ -f "$(DEST)/ttsystem" ] && [ ! -f "$(DEST)/ttsystem.orig" ]; then \
		cp "$(DEST)/ttsystem" "$(DEST)/ttsystem.orig"; echo "* backup: $(DEST)/ttsystem.orig"; fi
	cp $(OUT)/ttsystem "$(DEST)/ttsystem"
	sync
	@echo "* installed: $(DEST)/ttsystem"

clean:
	rm -rf $(BUILD) $(OUT)
distclean: clean
	rm -rf $(SRC)

.PHONY: all fetch kernel busybox ttui install release map maprender tuxracer stories assistant llmrun clean distclean
