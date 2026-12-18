/*
 * gfx.c - the demo's 8-bit software renderer (see gfx.h). Integer only.
 */
#include "gfx.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

int W, H, FOV = 256;
uint8_t *cv, *cv2;
uint8_t **rows, **rows2;
uint8_t pal_rgb[256][3];
int16_t SIN[4096];

static uint8_t *buf_a, *buf_b, **rows_a, **rows_b;

int gfx_init(int w, int h)
{
    W = w; H = h;
    buf_a = malloc(w * h); buf_b = malloc(w * h);
    rows_a = malloc(h * sizeof(*rows_a)); rows_b = malloc(h * sizeof(*rows_b));
    if(!buf_a || !buf_b || !rows_a || !rows_b) return -1;
    memset(buf_a, 0, w * h); memset(buf_b, 0, w * h);
    for(int y = 0; y < h; y++) { rows_a[y] = buf_a + y * w; rows_b[y] = buf_b + y * w; }
    cv = buf_a; cv2 = buf_b; rows = rows_a; rows2 = rows_b;
    for(int i = 0; i < 4096; i++) SIN[i] = (int16_t)lrintf(16384.0f * sinf(6.28318531f * i / 4096));
    FOV = h * 16 / 15;                           /* 256 on the ONE, 290 on the XL */
    return 0;
}

void gfx_free(void)
{
    free(buf_a); free(buf_b); free(rows_a); free(rows_b);
    buf_a = buf_b = 0; rows_a = rows_b = 0;
}

static uint32_t rs = 0x9E3779B9;
void rnd_seed(uint32_t s) { rs = s ? s : 1; }
uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }

int isqrt(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while(b > v) b >>= 2;
    while(b) {
        if(v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return (int)r;
}

/* atan table for 0..1 in 257 steps, 1024 = 1/4 turn */
static int16_t atan_t[257];
static int atan_ok;
int iatan2(int y, int x)
{
    if(!atan_ok) { for(int i = 0; i <= 256; i++) atan_t[i] = (int16_t)lrintf(atanf(i / 256.0f) * 2048.0f / 3.14159265f); atan_ok = 1; }
    if(!x && !y) return 0;
    int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, a;
    if(ay <= ax) a = atan_t[(ay << 8) / ax];
    else a = 1024 - atan_t[(ax << 8) / ay];
    if(x < 0) a = 2048 - a;
    if(y < 0) a = 4096 - a;
    return a & 4095;
}

/* ----------------------------------------------------------- palette */

void pal_keys(const uint32_t *k, int n)
{
    for(int i = 0; i < n - 1; i++) {
        int i0 = k[i] >> 24, i1 = k[i + 1] >> 24;
        if(i1 <= i0) continue;
        for(int j = i0; j <= i1; j++)
            for(int c = 0; c < 3; c++) {
                int a = (k[i] >> (16 - 8 * c)) & 255, b = (k[i + 1] >> (16 - 8 * c)) & 255;
                pal_rgb[j][c] = (uint8_t)(a + (b - a) * (j - i0) / (i1 - i0));
            }
    }
}

void pal_to565(uint16_t *out, int bright, int flash, int bgr)
{
    for(int i = 0; i < 256; i++) {
        int r = (pal_rgb[i][0] * bright >> 8) + flash, g = (pal_rgb[i][1] * bright >> 8) + flash,
            b = (pal_rgb[i][2] * bright >> 8) + flash;
        r = r > 255 ? 255 : r; g = g > 255 ? 255 : g; b = b > 255 ? 255 : b;
        if(bgr) { int t = r; r = b; b = t; }
        out[i] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
}

/* ------------------------------------------------------------ canvas */

void swap_cv(void)
{
    uint8_t *t = cv; cv = cv2; cv2 = t;
    uint8_t **r = rows; rows = rows2; rows2 = r;
}

void clear(uint8_t v) { memset(cv, v, W * H); }

void fade(int shift)
{
    static const uint32_t mask[5] = { 0, 0x7F7F7F7F, 0x3F3F3F3F, 0x1F1F1F1F, 0x0F0F0F0F };
    uint32_t m = mask[shift], *p = (uint32_t *)cv, *e = p + W * H / 4;
    while(p < e) {
        uint32_t a = p[0], b = p[1], c = p[2], d = p[3];
        p[0] = a - ((a >> shift) & m); p[1] = b - ((b >> shift) & m);
        p[2] = c - ((c >> shift) & m); p[3] = d - ((d >> shift) & m);
        p += 4;
    }
}

void zoom_feedback(int scale, int cx, int cy, int shift)
{
    swap_cv();                                   /* cv2 = last frame */
    static const uint32_t mask[5] = { 0, 0x7F, 0x3F, 0x1F, 0x0F };
    int m = mask[shift];
    int32_t u0 = (cx << 16) - cx * scale;        /* source x of pixel 0 */
    for(int y = 0; y < H; y++) {
        int sy = cy + (((y - cy) * scale) >> 16);
        const uint8_t *s = rows2[CLAMP(sy, 0, H - 1)];
        uint8_t *d = rows[y];
        int32_t u = u0;
        for(int x = 0; x < W; x += 2) {
            int a = s[u >> 16]; u += scale;
            int b = s[u >> 16]; u += scale;
            d[x] = a - ((a >> shift) & m);
            d[x + 1] = b - ((b >> shift) & m);
        }
    }
}

void gradient_rows(int y0, int y1, int c0, int c1)
{
    if(y1 <= y0) return;
    for(int y = CLAMP(y0, 0, H); y < CLAMP(y1, 0, H); y++)
        memset(rows[y], c0 + (c1 - c0) * (y - y0) / (y1 - y0), W);
}

/* -------------------------------------------------------------- blobs */

#define BLOB_MAX 12
static uint8_t blob_spr[BLOB_MAX + 1][(2 * BLOB_MAX + 2) * (2 * BLOB_MAX + 2)];
static int blob_ok;

static void blob_init(void)
{
    for(int r = 1; r <= BLOB_MAX; r++) {
        int s = 2 * r + 2;
        for(int y = 0; y < s; y++)
            for(int x = 0; x < s; x++) {
                float dx = x - r - 0.5f, dy = y - r - 0.5f, d = sqrtf(dx * dx + dy * dy) / (r + 0.5f);
                float v = d >= 1 ? 0 : (1 - d) * (1 - d);
                blob_spr[r][y * s + x] = (uint8_t)(v * 255);
            }
    }
    blob_ok = 1;
}

void blob(int x16, int y16, int r, int v)
{
    if(!blob_ok) blob_init();
    if(r < 1) { plot_add(x16 >> 4, y16 >> 4, v); return; }
    if(r > BLOB_MAX) r = BLOB_MAX;
    int s = 2 * r + 2, x0 = (x16 >> 4) - r, y0 = (y16 >> 4) - r;
    if(x0 >= W || y0 >= H || x0 + s <= 0 || y0 + s <= 0) return;
    const uint8_t *sp = blob_spr[r];
    for(int y = 0; y < s; y++) {
        int yy = y0 + y;
        if((unsigned)yy >= (unsigned)H) continue;
        uint8_t *d = rows[yy];
        for(int x = 0; x < s; x++) {
            int xx = x0 + x, k = sp[y * s + x];
            if(!k || (unsigned)xx >= (unsigned)W) continue;
            int t = d[xx] + (k * v >> 8);
            d[xx] = t > 255 ? 255 : t;
        }
    }
}

/* -------------------------------------------------------------- lines */

static inline void add_px(int x, int y, int v)
{
    if((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H) {
        uint8_t *p = rows[y] + x;
        int s = *p + v; *p = s > 255 ? 255 : s;
    }
}

void line_add(int x0, int y0, int x1, int y1, int v)
{
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    /* trivial reject */
    if((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 >= W * 16 && x1 >= W * 16) || (y0 >= H * 16 && y1 >= H * 16)) return;
    if(adx > W * 64 || ady > H * 64) return;
    if(adx >= ady) {
        if(adx < 16) { add_px(x0 >> 4, y0 >> 4, v * adx >> 4); return; }
        if(x0 > x1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dy = -dy; }
        int32_t g = (dy << 16) / adx;                 /* y per x, Q16 */
        int xa = (x0 + 8) >> 4, xb = (x1 + 8) >> 4;
        int32_t y = (y0 << 12) + (int32_t)(((int64_t)g * ((xa << 4) + 8 - x0)) >> 4) - (8 << 12);
        if(xa < 0) { y += g * -xa; xa = 0; }
        if(xb > W) xb = W;
        for(int x = xa; x < xb; x++, y += g) {
            int yi = y >> 16, f = (y >> 8) & 255;
            add_px(x, yi, v * (256 - f) >> 8);
            add_px(x, yi + 1, v * f >> 8);
        }
    } else {
        if(y0 > y1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dx = -dx; }
        int32_t g = (dx << 16) / ady;
        int ya = (y0 + 8) >> 4, yb = (y1 + 8) >> 4;
        int32_t x = (x0 << 12) + (int32_t)(((int64_t)g * ((ya << 4) + 8 - y0)) >> 4) - (8 << 12);
        if(ya < 0) { x += g * -ya; ya = 0; }
        if(yb > H) yb = H;
        for(int y = ya; y < yb; y++, x += g) {
            int xi = x >> 16, f = (x >> 8) & 255;
            add_px(xi, y, v * (256 - f) >> 8);
            add_px(xi + 1, y, v * f >> 8);
        }
    }
}

void line_thick(int x0, int y0, int x1, int y1, int v)
{
    line_add(x0, y0, x1, y1, v);
    int dx = x1 - x0, dy = y1 - y0;
    if((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) { line_add(x0, y0 + 12, x1, y1 + 12, v >> 1); line_add(x0, y0 - 12, x1, y1 - 12, v >> 1); }
    else { line_add(x0 + 12, y0, x1 + 12, y1, v >> 1); line_add(x0 - 12, y0, x1 - 12, y1, v >> 1); }
}

/* ---------------------------------------------------------- triangles */

void tri(const vtx_t *a, const vtx_t *b, const vtx_t *c, int mode, int color, const uint8_t *tex)
{
    const vtx_t *t;
    if(a->y > b->y) { t = a; a = b; b = t; }
    if(b->y > c->y) { t = b; b = c; c = t; }
    if(a->y > b->y) { t = a; a = b; b = t; }
    if(c->y <= a->y) return;
    int lim = 16 * 4 * (W + H);
    if(a->x < -lim || a->x > lim || b->x < -lim || b->x > lim || c->x < -lim || c->x > lim || a->y < -lim || c->y > lim) return;

    int32_t x10 = b->x - a->x, y10 = b->y - a->y, x20 = c->x - a->x, y20 = c->y - a->y;
    int32_t den = x10 * y20 - x20 * y10;                     /* Q8 */
    if(!den) return;

    /* attribute planes: value at the centre of pixel (0,0), and per pixel steps */
    int32_t da_dx = 0, da_dy = 0, a00 = 0, du_dx = 0, du_dy = 0, u00 = 0, dv_dx = 0, dv_dy = 0, v00 = 0;
    int32_t ox = 8 - a->x, oy = 8 - a->y;                    /* from vertex a to pixel (0,0) centre, Q4 */
    if(mode == TRI_GOURAUD) {
        int64_t a10 = b->a - a->a, a20 = c->a - a->a;
        da_dx = (int32_t)(((a10 * y20 - a20 * y10) << 4) / den);
        da_dy = (int32_t)(((a20 * x10 - a10 * x20) << 4) / den);
        a00 = a->a + (int32_t)(((int64_t)da_dx * ox + (int64_t)da_dy * oy) >> 4);
    } else if(mode >= TRI_TEX) {
        int64_t u10 = b->u - a->u, u20 = c->u - a->u, v10 = b->v - a->v, v20 = c->v - a->v;
        du_dx = (int32_t)(((u10 * y20 - u20 * y10) << 4) / den);
        du_dy = (int32_t)(((u20 * x10 - u10 * x20) << 4) / den);
        dv_dx = (int32_t)(((v10 * y20 - v20 * y10) << 4) / den);
        dv_dy = (int32_t)(((v20 * x10 - v10 * x20) << 4) / den);
        u00 = (int32_t)((uint32_t)a->u + (uint32_t)(((int64_t)du_dx * ox + (int64_t)du_dy * oy) >> 4));
        v00 = (int32_t)((uint32_t)a->v + (uint32_t)(((int64_t)dv_dx * ox + (int64_t)dv_dy * oy) >> 4));
    }

    /* edges: long a->c, short a->b then b->c; x in Q16 pixels */
    int j0 = (a->y - 8 + 15) >> 4, j1 = (b->y - 8 + 15) >> 4, j2 = (c->y - 8 + 15) >> 4;
    int32_t sl = (int32_t)(((int64_t)x20 << 16) / y20);
    int mid_right = den < 0;
    for(int seg = 0; seg < 2; seg++) {
        const vtx_t *p = seg ? b : a, *q = seg ? c : b;
        int ys = seg ? j1 : j0, ye = seg ? j2 : j1;
        if(q->y == p->y) continue;
        int32_t ss = (int32_t)(((int64_t)(q->x - p->x) << 16) / (q->y - p->y));
        if(ys < 0) ys = 0;
        if(ye > H) ye = H;
        for(int j = ys; j < ye; j++) {
            int yc = j * 16 + 8;
            int32_t xl = (a->x << 12) + (int32_t)(((int64_t)sl * (yc - a->y)) >> 4);
            int32_t xr = (p->x << 12) + (int32_t)(((int64_t)ss * (yc - p->y)) >> 4);
            if(mid_right) { int32_t tt = xl; xl = xr; xr = tt; }
            int i0 = (xl - 32768 + 65535) >> 16, i1 = (xr - 32768 + 65535) >> 16;
            if(i0 < 0) i0 = 0;
            if(i1 > W) i1 = W;
            int n = i1 - i0;
            if(n <= 0) continue;
            uint8_t *d = rows[j] + i0;
            switch(mode) {
            case TRI_FLAT: memset(d, color, n); break;
            case TRI_GOURAUD: {
                uint32_t v = (uint32_t)a00 + (uint32_t)da_dy * j + (uint32_t)da_dx * i0;
                while(n--) { *d++ = (uint8_t)(v >> 16); v += da_dx; }
                break; }
            case TRI_TEX: {
                uint32_t u = (uint32_t)u00 + (uint32_t)du_dy * j + (uint32_t)du_dx * i0, v = (uint32_t)v00 + (uint32_t)dv_dy * j + (uint32_t)dv_dx * i0;
                while(n--) { *d++ = tex[((v >> 8) & 0xFF00) | (u >> 16 & 0xFF)]; u += du_dx; v += dv_dx; }
                break; }
            case TRI_TEX_ADD: {
                uint32_t u = (uint32_t)u00 + (uint32_t)du_dy * j + (uint32_t)du_dx * i0, v = (uint32_t)v00 + (uint32_t)dv_dy * j + (uint32_t)dv_dx * i0;
                while(n--) {
                    int s = *d + tex[((v >> 8) & 0xFF00) | (u >> 16 & 0xFF)];
                    *d++ = s > 255 ? 255 : s; u += du_dx; v += dv_dx;
                }
                break; }
            }
        }
    }
}

/* --------------------------------------------------------------- 3D */

void mat_rot(mat_t *m, int ax, int ay, int az)
{
    int32_t sx = ISIN(ax), cx = ICOS(ax), sy = ISIN(ay), cy = ICOS(ay), sz = ISIN(az), cz = ICOS(az);
    /* R = Rz * Ry * Rx */
    m->m[0] = (cz * cy) >> 14;
    m->m[1] = (((cz * sy) >> 14) * sx >> 14) - ((sz * cx) >> 14);
    m->m[2] = (((cz * sy) >> 14) * cx >> 14) + ((sz * sx) >> 14);
    m->m[3] = (sz * cy) >> 14;
    m->m[4] = (((sz * sy) >> 14) * sx >> 14) + ((cz * cx) >> 14);
    m->m[5] = (((sz * sy) >> 14) * cx >> 14) - ((cz * sx) >> 14);
    m->m[6] = -sy;
    m->m[7] = (cy * sx) >> 14;
    m->m[8] = (cy * cx) >> 14;
}

void mat_cam(mat_t *m, int pitch, int yaw)
{
    int32_t sx = ISIN(pitch), cx = ICOS(pitch), sy = ISIN(yaw), cy = ICOS(yaw);
    m->m[0] = cy;               m->m[1] = 0;  m->m[2] = sy;
    m->m[3] = (sx * sy) >> 14;  m->m[4] = cx; m->m[5] = -(sx * cy) >> 14;
    m->m[6] = -(cx * sy) >> 14; m->m[7] = sx; m->m[8] = (cx * cy) >> 14;
}

/* --------------------------------------------------------------- font */

/* segments x0 y0 x1 y1 on a 4x6 grid (y down) */
static const char *const glyphs[64] = {
    /* ' ' */ "", /* ! */ "2024 2526", /* " */ "1011 3031", /* # */ "1115 3135 0242 0444",
    /* $ */ "4130 3010 1001 0102 0213 1333 3344 4445 4536 3616 1605 2026",
    /* % */ "0046 0011 3545", /* & */ "4606 0603 0330 3041 4144", /* ' */ "2021",
    /* ( */ "2011 1115 1526", /* ) */ "2031 3135 3526", /* * */ "2125 0244 0442", /* + */ "1343 2224",
    /* , */ "2617", /* - */ "1343", /* . */ "2526", /* / */ "4006",
    /* 0 */ "1030 3041 4145 4536 3616 1605 0501 0110 0541", /* 1 */ "1120 2026 1636",
    /* 2 */ "0110 1030 3041 4142 4206 0646", /* 3 */ "0110 1030 3041 4142 4233 1333 3344 4445 4536 3616 1605",
    /* 4 */ "3004 0444 3036", /* 5 */ "4000 0003 0333 3344 4445 4536 3606",
    /* 6 */ "3010 1001 0105 0516 1636 3645 4544 4433 3313 1304", /* 7 */ "0040 4016",
    /* 8 */ "1030 3041 4142 4233 3313 1302 0201 0110 3344 4445 4536 3616 1605 0504 0413",
    /* 9 */ "1636 3645 4541 4130 3010 1001 0102 0213 1333 3342",
    /* : */ "2122 2425", /* ; */ "2122 2516", /* < */ "4103 0345", /* = */ "0242 0444", /* > */ "0143 4305",
    /* ? */ "0110 1030 3041 4142 4223 2324 2526", /* @ */ "3323 2324 2434 3432 3241 4130 3010 1001 0105 0516 1646",
    /* A */ "0602 0220 2042 4246 0444", /* B */ "0006 0030 3041 4142 4233 0333 3344 4445 4536 3606",
    /* C */ "4130 3010 1001 0105 0516 1636 3645", /* D */ "0006 0030 3041 4145 4536 3606",
    /* E */ "4000 0006 0646 0333", /* F */ "4000 0006 0333",
    /* G */ "4130 3010 1001 0105 0516 1636 3645 4543 4323", /* H */ "0006 4046 0343",
    /* I */ "1030 2026 1636", /* J */ "1040 4045 4536 3616 1605", /* K */ "0006 4004 1346",
    /* L */ "0006 0646", /* M */ "0600 0023 2340 4046", /* N */ "0600 0046 4640",
    /* O */ "1030 3041 4145 4536 3616 1605 0501 0110", /* P */ "0600 0030 3041 4142 4233 3303",
    /* Q */ "1030 3041 4145 4536 3616 1605 0501 0110 2446", /* R */ "0600 0030 3041 4142 4233 3303 2346",
    /* S */ "4130 3010 1001 0102 0213 1333 3344 4445 4536 3616 1605", /* T */ "0040 2026",
    /* U */ "0005 0516 1636 3645 4540", /* V */ "0026 2640", /* W */ "0016 1623 2336 3640",
    /* X */ "0046 4006", /* Y */ "0023 4023 2326", /* Z */ "0040 4006 0646",
    /* [ */ "2010 1016 1626", /* \ */ "0046", /* ] */ "2030 3036 3626", /* ^ */ "1120 2031", /* _ */ "0747",
};

/* UTF-8 French letters -> plain capitals */
static int next_char(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    int c = *s++;
    if(c == 0xC3 && *s) {
        int d = *s++;
        c = (d >= 0x80 && d <= 0x86) || (d >= 0xA0 && d <= 0xA6) ? 'A' : (d == 0x87 || d == 0xA7) ? 'C' :
            (d >= 0x88 && d <= 0x8B) || (d >= 0xA8 && d <= 0xAB) ? 'E' : (d >= 0x8C && d <= 0x8F) || (d >= 0xAC && d <= 0xAF) ? 'I' :
            (d >= 0x92 && d <= 0x96) || (d >= 0xB2 && d <= 0xB6) ? 'O' : (d >= 0x99 && d <= 0x9C) || (d >= 0xB9 && d <= 0xBC) ? 'U' : '?';
    } else if(c >= 0x80) { while((*s & 0xC0) == 0x80) s++; c = '?'; }
    if(c >= 'a' && c <= 'z') c -= 32;
    *ps = (const char *)s;
    return c;
}

int text_width(const char *s)
{
    int n = 0;
    while(*s) { next_char(&s); n++; }
    return n ? n * 6 - 2 : 0;
}

void text_segments(const char *s, text_seg_cb cb, void *ud)
{
    int x = 0;
    while(*s) {
        int c = next_char(&s);
        if(c >= 32 && c < 96) {
            const char *g = glyphs[c - 32];
            while(g[0] && g[1] && g[2] && g[3]) {
                cb((x + g[0] - '0') * 16, (g[1] - '0') * 16, (x + g[2] - '0') * 16, (g[3] - '0') * 16, ud);
                g += 4;
                if(*g == ' ') g++;
            }
        }
        x += 6;
    }
}

typedef struct { int x, y, size, v, thick; } td_t;
static void td_cb(int x0, int y0, int x1, int y1, void *ud)
{
    td_t *t = ud;
    int ax = t->x + (x0 * t->size >> 4), ay = t->y + (y0 * t->size >> 4);
    int bx = t->x + (x1 * t->size >> 4), by = t->y + (y1 * t->size >> 4);
    if(ax == bx && ay == by) bx += 8;
    if(t->thick) line_thick(ax, ay, bx, by, t->v); else line_add(ax, ay, bx, by, t->v);
}

void text_draw(const char *s, int x16, int y16, int size16, int v, int thick)
{
    td_t t = { x16, y16, size16, v, thick };
    text_segments(s, td_cb, &t);
}
