/*
 * gfx.h - tiny 8-bit software renderer for the demo (integer only).
 *
 * Every scene draws palette indices into an 8-bit canvas; the palette (and
 * the beat flashes) are applied once per frame when the canvas is copied to
 * the RGB565 framebuffer. Additive drawing saturates at 255.
 */
#ifndef DEMO_GFX_H
#define DEMO_GFX_H
#include <stdint.h>

extern int W, H;                 /* canvas size (= screen) */
extern uint8_t *cv, *cv2;        /* current canvas and a second one for feedback */
extern uint8_t **rows, **rows2;  /* row pointers */
extern uint8_t pal_rgb[256][3];
extern int16_t SIN[4096];        /* Q14, 4096 = full turn */

#define ISIN(a) SIN[(a) & 4095]
#define ICOS(a) SIN[((a) + 1024) & 4095]
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))

int  gfx_init(int w, int h);
void gfx_free(void);
uint32_t rnd(void);
void rnd_seed(uint32_t s);
int  isqrt(uint32_t v);
int  iatan2(int y, int x);       /* 0..4095 */

/* palette from key colours: 0xIIRRGGBB, II = index, increasing */
void pal_keys(const uint32_t *k, int n);
void pal_to565(uint16_t *out, int bright, int flash, int bgr);   /* bright 0..256, flash 0..255 add */

/* canvas */
void swap_cv(void);
void clear(uint8_t v);
void fade(int shift);            /* d -= d >> shift (1..4) */
void zoom_feedback(int scale, int cx, int cy, int shift);   /* cv = fade(cv2 zoomed by scale/65536 around cx,cy) */
void gradient_rows(int y0, int y1, int c0, int c1);

static inline void plot_add(int x, int y, int v)
{
    if((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H) {
        uint8_t *p = rows[y] + x;
        int s = *p + v; *p = s > 255 ? 255 : s;
    }
}
void blob(int x16, int y16, int r, int v);   /* additive round glow, r 1..12, centre in 1/16 px */
void line_add(int x0, int y0, int x1, int y1, int v);   /* anti-aliased, additive, 1/16 px */
void line_thick(int x0, int y0, int x1, int y1, int v);

/* triangles: x, y in 1/16 px; a, u, v in Q16 */
typedef struct { int x, y, a, u, v; } vtx_t;
enum { TRI_FLAT, TRI_GOURAUD, TRI_TEX, TRI_TEX_ADD };
void tri(const vtx_t *a, const vtx_t *b, const vtx_t *c, int mode, int color, const uint8_t *tex);

/* 3D (Q12 world units, Q14 matrices) */
typedef struct { int32_t x, y, z; } v3_t;
typedef struct { int32_t m[9]; } mat_t;
void mat_rot(mat_t *m, int ax, int ay, int az);
void mat_cam(mat_t *m, int pitch, int yaw);      /* yaw first, then pitch */
static inline v3_t xform(const mat_t *m, v3_t p)
{
    v3_t r = { (m->m[0] * p.x + m->m[1] * p.y + m->m[2] * p.z) >> 14,
               (m->m[3] * p.x + m->m[4] * p.y + m->m[5] * p.z) >> 14,
               (m->m[6] * p.x + m->m[7] * p.y + m->m[8] * p.z) >> 14 };
    return r;
}
extern int FOV;                  /* projection scale, pixels */
#define NEAR 256
static inline int project(v3_t p, int *sx, int *sy)   /* 1/16 px; 0 if behind */
{
    if(p.z < NEAR) return 0;
    int32_t k = (FOV << 16) / p.z;
    *sx = (W << 3) + (int32_t)(((int64_t)p.x * k) >> 12);
    *sy = (H << 3) - (int32_t)(((int64_t)p.y * k) >> 12);
    return 1;
}

/* stroke font: 4x6 grid, A-Z 0-9 and a few signs */
int  text_width(const char *s);                 /* in grid units (6 per char) */
void text_draw(const char *s, int x16, int y16, int size16, int v, int thick);   /* size16 = 1/16 px per unit */
typedef void (*text_seg_cb)(int x0, int y0, int x1, int y1, void *ud);   /* grid units x16 */
void text_segments(const char *s, text_seg_cb cb, void *ud);

#endif
