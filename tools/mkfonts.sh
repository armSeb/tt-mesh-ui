#!/bin/sh
# Regenerates app/fonts/*.c (needs node + lv_font_conv: npm i -g lv_font_conv).
#   sh tools/mkfonts.sh <lvgl source dir> <NotoEmoji[wght].ttf>
# Fonts: Montserrat (OFL) + DejaVu Sans (Bitstream Vera licence) + Font Awesome 5
# Free (OFL), shipped with LVGL; Noto Emoji monochrome (OFL), from google/fonts.
# Text is UTF-8 everywhere; glyphs missing from a size fall back to the colour emoji
# (app/emoji.c: Twemoji, tt_emoji_18 behind 12/14 px, tt_emoji_24 behind 20 px), then to the monochrome emoji font.
set -e
LV=${1:-src/lvgl}/scripts/built_in_font
EMOJI=${2:-NotoEmoji.ttf}
OUT=app/fonts
mkdir -p $OUT

# Latin-1 + Latin Extended-A + Cyrillic + punctuation, euro, numero, trade mark
TXT=0x20-0x7E,0xA0-0x17F,0x218-0x21B,0x400-0x45F,0x490-0x491,0x2010-0x2027,0x2030,0x2039-0x203A,0x20AC,0x2116,0x2122
# from DejaVu: Greek, arrows, a few common symbols (check marks, stars, hearts...)
SYM=0x370-0x3FF,0x2190-0x2199,0x2022,0x2605-0x2606,0x2610-0x2612,0x2665,0x2713-0x2718,0x2248,0x2260,0x2264-0x2265
# Font Awesome: LVGL's LV_SYMBOL_* set + the icons used by the UI (see ui_common.h)
FA=61441,61448,61451,61452,61453,61457,61459,61461,61465,61468,61473,61478,61479,61480,61502,61507,61512,61515,61516,61517,61521,61522,61523,61524,61543,61544,61550,61552,61553,61556,61559,61560,61561,61563,61587,61589,61636,61637,61639,61641,61664,61671,61674,61683,61724,61732,61787,61931,62016,62017,62018,62019,62020,62087,62099,62212,62189,62810,63426,63650
FA=$FA,0xF002,0xF00A,0xF017,0xF201,0xF05A,0xF0AC,0xF186,0xF185,0xF14E,0xF3FD,0xF1E6,0xF1DE,0xF2DB,0xF6FF,0xF075,0xF3C5,0xF7BF,0xF1AB,0xF254,0xF0F3,0xF1D8,0xF007,0xF519,0xF292,0xF086,0xF560,0xF0C0,0xF4AD
EMO=0x1F300-0x1F5FF,0x1F600-0x1F64F,0x1F680-0x1F6FF,0x1F900-0x1F9FF

conv() { lv_font_conv --no-compress --bpp 4 --format lvgl --lv-include lvgl.h --force-fast-kern-format "$@"; }

conv --size 16 --font "$EMOJI" -r $EMO --lv-font-name tt_font_emoji -o $OUT/tt_font_emoji.c
for s in 12 14 20; do
  conv --size $s --font $LV/Montserrat-Medium.ttf -r $TXT --font $LV/DejaVuSans.ttf -r $SYM \
       --font $LV/FontAwesome5-Solid+Brands+Regular.woff -r $FA \
       --lv-fallback $([ $s = 20 ] && echo tt_emoji_24 || echo tt_emoji_18) --lv-font-name tt_font_$s -o $OUT/tt_font_$s.c
done
conv --size 32 --font $LV/Montserrat-Medium.ttf -r 0x20-0x7E,0xA0-0x17F,0x20AC \
     --font $LV/FontAwesome5-Solid+Brands+Regular.woff -r $FA --lv-font-name tt_font_32 -o $OUT/tt_font_32.c
conv --size 64 --font $LV/Montserrat-Medium.ttf -r 0x30-0x3A,0x20,0x2D --lv-font-name tt_font_clock -o $OUT/tt_font_clock.c
ls -l $OUT
