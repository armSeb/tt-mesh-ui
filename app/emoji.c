/*
 * emoji.c - colour emoji (Twemoji), as on the T-Watch Ultra.
 *
 * The pack (fonts/tt_emoji_pack.c, tools/mkemoji.py) holds every emoji,
 * flags, keycaps and ZWJ sequences, in two sizes, raw deflate. Two LVGL fonts
 * (tt_emoji_18 behind the 12/14 px text fonts, tt_emoji_24 behind the 20 px
 * one) draw:
 *   - code points U+F0000 + i: entry i of the pack, put there by emoji_text()
 *     for sequences (ZWJ families, keycaps, tags...) in message texts;
 *   - plain single code points, and flags (two regional indicators: the
 *     first is drawn as the flag, the second takes no room), so a text area
 *     or a key shows them without emoji_text();
 *   - variation selectors, ZWJ, skin tones and tags as nothing.
 * Images are inflated on first use and kept (EMOJI_CACHE per size).
 */
#include "emoji.h"
#include "lvgl.h"
#include "src/libs/lodepng/lodepng.h"
#include <string.h>
#include <stdlib.h>

#define PUA_BASE    0xF0000u
#define MAX_SEQ     10
#define EMOJI_CACHE 256

extern const uint8_t tt_emoji_pack[];
extern const uint32_t tt_emoji_pack_size;

static int count, ent_sz, nsizes;
static uint32_t off_seq, off_img;

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static const uint8_t *entry(int i) { return tt_emoji_pack + 20 + (size_t)i * ent_sz; }

static void init(void)
{
    if(count || memcmp(tt_emoji_pack, "EMJ1", 4)) return;
    nsizes = tt_emoji_pack[6];
    ent_sz = 8 + 8 * nsizes;
    off_seq = rd32(tt_emoji_pack + 12);
    off_img = rd32(tt_emoji_pack + 16);
    count = tt_emoji_pack[4] | tt_emoji_pack[5] << 8;
}

static int cmp(int i, const uint32_t *seq, int n)
{
    const uint8_t *e = entry(i), *sp = tt_emoji_pack + off_seq + rd32(e);
    int m = e[4];
    for(int k = 0; k < m && k < n; k++) {
        uint32_t a = rd32(sp + 4 * k);
        if(a != seq[k]) return a < seq[k] ? -1 : 1;
    }
    return m - n;
}

static int find(const uint32_t *seq, int n)
{
    init();
    int lo = 0, hi = count - 1;
    while(lo <= hi) {
        int mid = (lo + hi) / 2, c = cmp(mid, seq, n);
        if(!c) return mid;
        if(c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static int is_skin(uint32_t c) { return c >= 0x1F3FB && c <= 0x1F3FF; }
static int is_ri(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
static int invisible(uint32_t c)
{
    return c == 0xFE0F || c == 0xFE0E || c == 0x200D || c == 0x20E3 || is_skin(c) || (c >= 0xE0020 && c <= 0xE007F);
}

/* ------------------------------------------------------------------ text */

static int utf8_get(const uint8_t *s, uint32_t *cp)
{
    uint8_t b = s[0];
    int len = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
    if(!len) { *cp = 0xFFFD; return 1; }
    uint32_t c = len == 1 ? b : len == 2 ? b & 0x1F : len == 3 ? b & 0x0F : b & 0x07;
    for(int i = 1; i < len; i++) {
        if((s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return i; }
        c = c << 6 | (s[i] & 0x3F);
    }
    *cp = c;
    return len;
}

static int utf8_put(char *o, uint32_t c)
{
    if(c < 0x80) { o[0] = c; return 1; }
    if(c < 0x800) { o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 0x3F); return 2; }
    if(c < 0x10000) { o[0] = 0xE0 | c >> 12; o[1] = 0x80 | (c >> 6 & 0x3F); o[2] = 0x80 | (c & 0x3F); return 3; }
    o[0] = 0xF0 | c >> 18; o[1] = 0x80 | (c >> 12 & 0x3F); o[2] = 0x80 | (c >> 6 & 0x3F); o[3] = 0x80 | (c & 0x3F);
    return 4;
}

/* multi-code-point emoji (ZWJ, keycaps, tags, flags) become one private code
 * point; the rest is copied. Single emoji stay as they are (the fonts know them). */
size_t emoji_text(const char *in, char *out, size_t cap)
{
    const uint8_t *s = (const uint8_t *)in;
    size_t o = 0;
    if(!cap) return 0;
    init();
    while(*s) {
        uint32_t c;
        int l = utf8_get(s, &c), used = l;
        uint32_t put = c;
        int keycap = (c == '#' || c == '*' || (c >= '0' && c <= '9')) &&
                     (!strncmp((const char *)s + 1, "\xEF\xB8\x8F\xE2\x83\xA3", 6) || !strncmp((const char *)s + 1, "\xE2\x83\xA3", 3));
        if(count && (c >= 0xA9 || keycap)) {
            uint32_t seq[MAX_SEQ];
            int end[MAX_SEQ], n = 0, pos = 0;
            while(s[pos] && n < MAX_SEQ) {
                uint32_t d;
                int dl = utf8_get(s + pos, &d);
                if(n > 0 && is_skin(d)) { pos += dl; end[n - 1] = pos; continue; }
                if(d == 0xFE0F || d == 0xFE0E) { pos += dl; if(n) end[n - 1] = pos; continue; }
                if(n > 0) {                       /* a sequence goes on only after ZWJ, keycap, flag, tag */
                    uint32_t prev = seq[n - 1];
                    int cont = prev == 0x200D || d == 0x200D || d == 0x20E3 || (d >= 0xE0020 && d <= 0xE007F) ||
                               (is_ri(prev) && is_ri(d) && n == 1);
                    if(!cont) break;
                }
                seq[n] = d; pos += dl; end[n++] = pos;
            }
            for(int k = n; k > 1; k--) {         /* longest known sequence; single ones stay */
                if(seq[k - 1] == 0x200D) continue;
                int idx = find(seq, k);
                if(idx < 0) continue;
                put = PUA_BASE + idx;
                used = end[k - 1];
                break;
            }
        }
        s += used;
        char b[4];
        int pl = utf8_put(b, put);
        if(o + pl >= cap) break;
        memcpy(out + o, b, pl);
        o += pl;
    }
    out[o] = 0;
    return o;
}

void emoji_label_set_text(lv_obj_t *label, const char *utf8)
{
    static char buf[1024];
    emoji_text(utf8, buf, sizeof(buf));
    lv_label_set_text(label, buf);
}

/* ------------------------------------------------------------------ fonts */

typedef struct {
    uint8_t si, px;
    int8_t ofs_y;
    int n, next;
    uint16_t idx[EMOJI_CACHE];
    lv_image_dsc_t img[EMOJI_CACHE];
} efont_t;

static const lv_image_dsc_t *decode(efont_t *f, int idx)
{
    for(int i = 0; i < f->n; i++) if(f->idx[i] == idx) return &f->img[i];
    const uint8_t *e = entry(idx) + 8 + 8 * f->si;
    unsigned char *out = 0;
    size_t outsize = 0;
    if(lodepng_inflate(&out, &outsize, tt_emoji_pack + off_img + rd32(e), rd32(e + 4), &lodepng_default_decompress_settings)
       || outsize != (size_t)f->px * f->px * 3) { free(out); return 0; }
    int slot = f->n < EMOJI_CACHE ? f->n++ : f->next++ % EMOJI_CACHE;   /* full: replace the oldest */
    lv_image_dsc_t *im = &f->img[slot];
    if(im->data) free((void *)im->data);
    memset(im, 0, sizeof(*im));
    im->header.magic = LV_IMAGE_HEADER_MAGIC;
    im->header.cf = LV_COLOR_FORMAT_RGB565A8;
    im->header.w = f->px; im->header.h = f->px; im->header.stride = f->px * 2;
    im->data_size = outsize;
    im->data = out;
    f->idx[slot] = idx;
    return im;
}

static bool get_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *g, uint32_t c, uint32_t next)
{
    efont_t *f = (efont_t *)font->dsc;
    static uint32_t flag_second, last_in, last_out;     /* LVGL draws a letter without `next`, right after measuring it */
    init();
    int idx = -1;
    if(c >= PUA_BASE && c < PUA_BASE + (uint32_t)count) idx = c - PUA_BASE;
    else if(is_ri(c)) {
        uint32_t in = c, outc = c;
        if(!next && c == last_in) outc = last_out;
        else if(c == flag_second) { flag_second = 0; outc = 0x200D; }
        else if(is_ri(next)) {
            uint32_t s2[2] = { c, next };
            int k = find(s2, 2);
            if(k >= 0) { flag_second = next; outc = PUA_BASE + k; }
        }
        last_in = in; last_out = outc;
        if(outc >= PUA_BASE) idx = outc - PUA_BASE;
        else if(outc == 0x200D) c = 0x200D;
    } else flag_second = 0;
    if(idx < 0 && invisible(c)) {
        g->adv_w = 0; g->box_w = 0; g->box_h = 0; g->ofs_x = 0; g->ofs_y = 0;
        g->format = LV_FONT_GLYPH_FORMAT_NONE; g->is_placeholder = 0;
        return true;
    }
    if(idx < 0) idx = find(&c, 1);
    if(idx < 0) return false;
    const lv_image_dsc_t *im = decode(f, idx);
    if(!im) return false;
    g->adv_w = f->px + 2; g->box_w = f->px; g->box_h = f->px;
    g->ofs_x = 1; g->ofs_y = f->ofs_y;
    g->format = LV_FONT_GLYPH_FORMAT_IMAGE;
    g->is_placeholder = 0;
    g->gid.src = im;
    return true;
}

static const void *get_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *b) { (void)b; return g->gid.src; }

static efont_t f18 = { .si = 0, .px = 18, .ofs_y = -4 }, f24 = { .si = 1, .px = 24, .ofs_y = -5 };

extern const lv_font_t tt_font_emoji;
const lv_font_t tt_emoji_18 = {
    .get_glyph_dsc = get_dsc, .get_glyph_bitmap = get_bitmap, .line_height = 18, .base_line = 4,
    .subpx = LV_FONT_SUBPX_NONE, .dsc = &f18, .fallback = &tt_font_emoji,
};
const lv_font_t tt_emoji_24 = {
    .get_glyph_dsc = get_dsc, .get_glyph_bitmap = get_bitmap, .line_height = 24, .base_line = 5,
    .subpx = LV_FONT_SUBPX_NONE, .dsc = &f24, .fallback = &tt_font_emoji,
};
