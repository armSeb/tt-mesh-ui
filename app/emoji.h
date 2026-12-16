#ifndef EMOJI_H
#define EMOJI_H
#include <stddef.h>
#include "lvgl.h"

/* emoji sequences (ZWJ, keycaps, tags, flags) -> one private code point each */
size_t emoji_text(const char *in, char *out, size_t cap);
void emoji_label_set_text(lv_obj_t *label, const char *utf8);

extern const lv_font_t tt_emoji_18, tt_emoji_24;

#endif
