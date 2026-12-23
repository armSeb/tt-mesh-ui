/*
 * r3d.h - small RGB565 triangle and sprite renderer of the Extreme Tux Racer port (integer only).
 *
 * World units are Q8 metres (x right, y up, z down the slope), relative to the
 * camera once transformed; matrices are Q14; screen coordinates 1/16 px.
 */
#ifndef ETR_R3D_H
#define ETR_R3D_H
#include <stdint.h>

typedef struct { int32_t x, y, z; } p3_t;
typedef struct { int32_t x, y; } p2_t;

extern int RW, RH;                       /* picture size */
extern uint16_t *rcv;                    /* picture, RW pixels per line */
extern int r_bgr;                        /* framebuffer with red in the low bits */
extern int32_t r_cam[9];                 /* world -> camera, Q14 */
extern int r_ntri;                       /* triangles drawn since the last r_begin */

#define R_NEAR 26                        /* 0.1 m, like the original: a wall beside the camera must not open */

int  r_init(int w, int h, int bgr);
void r_free(void);
int  r_sin(int a);                       /* Q14, 4096 = full turn */
#define r_cos(a) r_sin((a) + 1024)
void r_camera(int yaw, int pitch_down, int roll);
uint16_t r_rgb(int r, int g, int b);     /* clamped, in the framebuffer's order */

p3_t r_xform(int32_t x, int32_t y, int32_t z);
int  r_project(const p3_t *p, p2_t *s);  /* 0 when too close */
/* camera space vertex: u, v in Q8 texels, l = light in Q8 (0..31) */
typedef struct { p3_t p; p2_t s; int32_t u, v, l; int8_t side, ok; } vtx_t;        /* side, ok: draw_cell in etr.c */

/* seen from above (projected vertices); the others are behind the ridge that hides them */
static inline int r_front(const vtx_t *a, const vtx_t *b, const vtx_t *c)
{
    return (int64_t)(b->s.x - a->s.x) * (c->s.y - a->s.y) < (int64_t)(c->s.x - a->s.x) * (b->s.y - a->s.y);
}

/* lut = 32 light levels of 16 colours; tex = 1 << bits texels wide (u, v are for 64), 0 = colour 0 only */
void r_tri_lit(const vtx_t *a, const vtx_t *b, const vtx_t *c, const uint8_t *tex, int bits, const uint16_t *lut);
void r_tri_dark(const vtx_t *a, const vtx_t *b, const vtx_t *c, int strong);   /* shadows and tracks */

/* sprite: w x h pixels with its bottom centre at x, y; index 0 is transparent */
void r_sprite(int x, int y, int w, int h, const uint8_t *px, int size, const uint16_t *rows, const uint8_t *runs, const uint16_t *pal);

/* depth buffered part of the picture (Tux) */
int  r_zbegin(int x0, int y0, int x1, int y1);
void r_ztri(const p3_t *a, const p3_t *b, const p3_t *c, int la, int lb, int lc, const uint16_t *lut);  /* x, y in 1/16 px */

void r_hline(int y, int x0, int x1, uint16_t col);
void r_rect(int x, int y, int w, int h, uint16_t col);
void r_shade(int x, int y, int w, int h);              /* darkens by half */
void r_copy(void *d, const void *s, int n);            /* n = multiple of 32 */
uint32_t r_recip(uint32_t a, int *s);                  /* 1/a = r_recip(a) / 2^(62 - s) */

/* eight pixels in one burst; d aligned on 4 */
static inline uint16_t *r_put8(uint16_t *d, uint32_t a, uint32_t b, uint32_t c, uint32_t e)
{
#ifdef __arm__
    register uint32_t r4 __asm__("r4") = a, r5 __asm__("r5") = b, r6 __asm__("r6") = c, r8 __asm__("r8") = e;
    __asm__ volatile("stmia %0!, {r4, r5, r6, r8}" : "+r"(d) : "r"(r4), "r"(r5), "r"(r6), "r"(r8) : "memory");
    return d;
#else
    uint32_t *w = (uint32_t *)d;
    w[0] = a; w[1] = b; w[2] = c; w[3] = e;
    return d + 8;
#endif
}
#endif
