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

#define R_NEAR 128                       /* 0.5 m */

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

/* lut = 32 light levels of 16 colours; tex = 1 << bits texels wide, 0 = colour 0 only */
void r_tri_lit(const vtx_t *a, const vtx_t *b, const vtx_t *c, const uint8_t *tex, int bits, const uint16_t *lut);
void r_tri_dark(const vtx_t *a, const vtx_t *b, const vtx_t *c, int strong);   /* shadows and tracks */

/* sprite: w x h pixels with its bottom centre at x, y; index 0 is transparent */
void r_sprite(int x, int y, int w, int h, const uint8_t *px, int size, const uint8_t *ext, const uint16_t *pal);

/* depth buffered part of the picture (Tux) */
int  r_zbegin(int x0, int y0, int x1, int y1);
void r_ztri(const p3_t *a, const p3_t *b, const p3_t *c, int la, int lb, int lc, const uint16_t *lut);  /* x, y in 1/16 px */

void r_hline(int y, int x0, int x1, uint16_t col);
void r_rect(int x, int y, int w, int h, uint16_t col);
void r_shade(int x, int y, int w, int h);              /* darkens by half */
void r_copy(void *d, const void *s, int n);            /* n = multiple of 32 */
#endif
