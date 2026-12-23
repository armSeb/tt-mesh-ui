/*
 * etr.c - Extreme Tux Racer on the TomTom: real courses, Tux and the original physics (phys.c),
 * drawn by a small software renderer (r3d.c) instead of OpenGL.
 *
 * Course, textures, trees and the Tux model come from Extreme Tux Racer 0.8.4 (etr_data.c), and the
 * camera follows view.cpp. Copyright (C) 1999-2001 Jasmin F. Patry (Tuxracer), 2010-2024 Extreme Tux
 * Racer Team; ported for tt-mesh-ui in December 2026. GPL-2.0-or-later.
 *
 * LVGL is paused, like during the demo. One finger drives: left and right to steer, bottom of the
 * screen to brake, top to load a jump (it goes when the finger leaves the top).
 */
#include "r3d.h"
#include "phys.h"
#include "etr_data.h"
#include "../tt_sys.h"
#include "../gps.h"
#include "../mc.h"
#include "../ui_common.h"
#include "../audio.h"
#include "../hw.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

extern int demo_fb(uint8_t **mem, int *w, int *h, int *stride, int *bpp, int *bgr);
extern int demo_touch_xy(int *x, int *y);
extern void demo_touch_done(void);
extern int iatan2(int y, int x);                       /* demo/gfx.c: 4096 = full turn */
extern int isqrt(uint32_t v);

#define NX etr_course.nx
#define NY etr_course.ny
#define MAXCOL 128
#define MAXROOT 512                                     /* NY / 4 */
#define CUT_PIXELS 3                                    /* error of the ground on the picture */
#define FOGS 32
#define FLAT_FOG 14                                     /* ground without texture from this level on: 34 m */
#define FAR 75                                          /* metres, end of the fog like the original */

static int16_t *hq;                                     /* heights without the slope, Q7 metres */
static int32_t row_drop;                                /* the slope: metres per line, Q16 */
static uint16_t (*lut)[FOGS][512];                      /* terrain, fog, light << 4 | colour */
static uint16_t (*spal)[FOGS][64];                      /* sprites */
static uint16_t (*srow)[64 + 32 + 16];                   /* opaque runs of the sprites' lines (r_sprite) */
static uint8_t *srun;
static uint16_t skypal[128], matlut[4][32];
static uint16_t c_white, c_black, c_yellow, c_dim, c_blue;
static int32_t cxq, czq;                                /* cell size, Q16 metres */

static struct { vec_t pos, dir; int yaw, pitch, ready; float dist; vec_t plyr; } cam;
static int32_t camx, camy, camd;                        /* Q8; d = -z */
static uint32_t prof[4], prof_other, prof_n;            /* sky, ground + items, Tux, copy, the rest: ms; pictures */

/* ------------------------------------------------------------ tables */

/* the octahedron cut twice: 6, 18 and 66 vertices */
typedef struct { int8_t n[3]; } sv_t;
static float sph[66][3];
static uint8_t face1[32][3], face2[128][3];
static struct { int16_t p[3]; int8_t n[3]; } *pv;       /* vertices of every part, in its bone (Q12, Q7) */

static int mid(int *nv, int a, int b)
{
    float m[3], l = 0;
    for(int k = 0; k < 3; k++) { m[k] = sph[a][k] + sph[b][k]; l += m[k] * m[k]; }
    l = 1 / sqrtf(l);
    for(int k = 0; k < 3; k++) m[k] *= l;
    for(int i = 0; i < *nv; i++) if(fabsf(sph[i][0] - m[0]) + fabsf(sph[i][1] - m[1]) + fabsf(sph[i][2] - m[2]) < 1e-3f) return i;
    memcpy(sph[*nv], m, sizeof(m));
    return (*nv)++;
}

static void subdivide(const uint8_t (*in)[3], int n, uint8_t (*out)[3], int *nv)
{
    for(int i = 0; i < n; i++) {
        int a = in[i][0], b = in[i][1], c = in[i][2], ab = mid(nv, a, b), bc = mid(nv, b, c), ca = mid(nv, c, a);
        uint8_t f[4][3] = { { a, ab, ca }, { ab, b, bc }, { ca, bc, c }, { ab, bc, ca } };
        memcpy(out[4 * i], f, 12);
    }
}

static int part_verts(int i) { return etr_parts[i].vis >= 10 ? 66 : 18; }

static int build_tux(void)
{
    static const float oct[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const uint8_t face0[8][3] = { { 0, 2, 4 }, { 2, 1, 4 }, { 1, 3, 4 }, { 3, 0, 4 }, { 2, 0, 5 }, { 1, 2, 5 }, { 3, 1, 5 }, { 0, 3, 5 } };
    int nv = 6, total = 0;
    memcpy(sph, oct, sizeof(oct));
    subdivide(face0, 8, face1, &nv);
    subdivide(face1, 32, face2, &nv);
    for(int i = 0; i < etr_nparts; i++) total += part_verts(i);
    pv = malloc(total * sizeof(*pv));
    if(!pv) return -1;
    for(int i = 0, o = 0; i < etr_nparts; i++) {
        const float *m = etr_parts[i].m;
        /* normals: rows of the cofactor matrix (inverse transpose, times the determinant) */
        vec_t c0 = v3(m[0], m[4], m[8]), c1 = v3(m[1], m[5], m[9]), c2 = v3(m[2], m[6], m[10]);
        vec_t n0 = v_cross(c1, c2), n1 = v_cross(c2, c0), n2 = v_cross(c0, c1);
        for(int v = 0; v < part_verts(i); v++, o++) {
            const float *s = sph[v];
            vec_t n = v_norm(v_add(v_add(v_mul(n0, s[0] * 1e3f), v_mul(n1, s[1] * 1e3f)), v_mul(n2, s[2] * 1e3f)));
            for(int r = 0; r < 3; r++) pv[o].p[r] = (int16_t)((m[r * 4] * s[0] + m[r * 4 + 1] * s[1] + m[r * 4 + 2] * s[2] + m[r * 4 + 3]) * 4096);
            pv[o].n[0] = (int8_t)(n.x * 127); pv[o].n[1] = (int8_t)(n.y * 127); pv[o].n[2] = (int8_t)(n.z * 127);
        }
    }
    return 0;
}

/* light level 0..31 -> colour of the light in Q8 (env/tuxracer/sunny/light.lst: bluish ambient, warm sun) */
static void light_rgb(int l, int *c)
{
    static const int amb[3] = { 115, 136, 192 }, sun[3] = { 333, 300, 333 };
    for(int k = 0; k < 3; k++) { int v = amb[k] + sun[k] * l / 31; c[k] = v > 256 ? 256 : v; }
}

static int game_init(int w, int h, int bgr)
{
    lut = malloc(sizeof(*lut) * TR_KINDS); spal = malloc(sizeof(*spal) * IT_KINDS);
    srow = malloc(sizeof(*srow) * IT_KINDS); srun = malloc(65536);
    if(!lut || !spal || !srow || !srun || r_init(w, h, bgr) < 0 || build_tux() < 0) return -1;

    int lc[3];
    for(int l = 0; l < 32; l++) {
        light_rgb(l, lc);
        for(int t = 0; t < TR_KINDS; t++)
            for(int c = 0; c < 16; c++) {
                const uint8_t *p = etr_tex_pal + (t * 16 + c) * 3;
                int r = p[0] * lc[0] >> 8, g = p[1] * lc[1] >> 8, b = p[2] * lc[2] >> 8;
                for(int f = 0; f < FOGS; f++)
                    lut[t][f][l * 16 + c] = r_rgb(r + (255 - r) * f / (FOGS - 1), g + (255 - g) * f / (FOGS - 1), b + (255 - b) * f / (FOGS - 1));
            }
        for(int m = 0; m < 4; m++) {
            int sp = m == 1 ? 90 : 40, hi = l > 20 ? (l - 20) * (l - 20) * sp / 121 : 0;      /* a little shine */
            const uint8_t *p = etr_mats + m * 3;
            matlut[m][l] = r_rgb((p[0] * lc[0] >> 8) + hi, (p[1] * lc[1] >> 8) + hi, (p[2] * lc[2] >> 8) + hi);
        }
    }
    /* far ground without texture: colour 0 becomes the mean colour of the smallest texture, in the far fog levels */
    for(int t = 0; t < TR_KINDS; t++) {
        int s[3] = { 0, 0, 0 };
        for(int i = 0; i < 256; i++) for(int c = 0; c < 3; c++) s[c] += etr_tex_pal[(t * 16 + etr_tex[t * TEX_BYTES + 5120 + i]) * 3 + c];
        for(int f = FLAT_FOG; f < FOGS; f++)
            for(int l = 0; l < 32; l++) {
                light_rgb(l, lc);
                int c[3];
                for(int j = 0; j < 3; j++) { c[j] = (s[j] >> 8) * lc[j] >> 8; c[j] += (255 - c[j]) * f / (FOGS - 1); }
                lut[t][f][l * 16] = r_rgb(c[0], c[1], c[2]);
            }
    }
    int nrun = 0;
    for(int s = 0; s < IT_KINDS; s++) {
        for(int c = 0; c < 64; c++) {
            const uint8_t *p = etr_spr_pal + (s * 64 + c) * 3;
            for(int f = 0; f < FOGS; f++)
                spal[s][f][c] = r_rgb(p[0] + (255 - p[0]) * f / (FOGS - 1), p[1] + (255 - p[1]) * f / (FOGS - 1), p[2] + (255 - p[2]) * f / (FOGS - 1));
        }
        const uint8_t *px = etr_spr + s * TEX_BYTES;
        uint16_t *row = srow[s];
        for(int size = 64; size >= 16; size >>= 1)
            for(int y = 0; y < size; y++, px += size) {
                *row++ = (uint16_t)nrun;
                for(int x = 0; x < size;) {
                    while(x < size && !px[x]) x++;
                    if(x == size) break;
                    srun[nrun++] = x;
                    while(x < size && px[x]) x++;
                    srun[nrun++] = x;
                }
                srun[nrun++] = 255;
            }
    }
    { uint8_t *p = realloc(srun, nrun); if(p) srun = p; }          /* 65536 is more than the worst case */
    for(int c = 0; c < 128; c++) skypal[c] = r_rgb(etr_sky_pal[c * 3], etr_sky_pal[c * 3 + 1], etr_sky_pal[c * 3 + 2]);
    c_white = r_rgb(255, 255, 255); c_black = r_rgb(0, 0, 0); c_yellow = r_rgb(255, 214, 60); c_dim = r_rgb(190, 205, 225); c_blue = r_rgb(43, 122, 200);
    return 0;
}

static uint8_t *gerr[4];                                 /* error of every cell of levels 1-3, 1/16 m; never less than its parts */
static int ground_errors(void);

static int load_course(int i)
{
    free(hq); hq = 0;
    if(course_load(i) < 0 || !(hq = malloc(NX * NY * 2))) return -1;
    cxq = (int32_t)(etr_course.w * 65536 / (NX - 1)); czq = (int32_t)(etr_course.l * 65536 / (NY - 1));
    row_drop = (int32_t)(etr_course.l / NY * tanf(etr_course.angle * 3.14159265f / 180) * 65536);
    int32_t k = (int32_t)(etr_course.scale / 255 * 128 * 65536);
    const uint8_t *e = etr_elev;
    for(int n = 0; n < NX * NY; n++) hq[n] = (int16_t)(((e[n] - 127) * k) >> 16);
    return ground_errors();
}

static void game_free(void)
{
    course_free();
    free(gerr[1]); gerr[1] = 0;
    free(hq); free(lut); free(spal); free(srow); free(srun); free(pv); r_free();
    hq = 0; lut = 0; spal = 0; srow = 0; srun = 0; pv = 0;
}

/* ------------------------------------------------------------ camera */

static void cam_reset(void) { cam.ready = 0; cam.dist = 4.0f; }

/* view.cpp, FOLLOW: behind Tux along his course, turning with a little delay */
static void cam_update(float dt)
{
    float speed = v_len(tux.vel), rad = (etr_course.angle - 10 + 20) * 3.14159265f / 180;
    vec_t vp = v_norm(v3(tux.vel.x, 0, tux.vel.z));
    if(vp.x == 0 && vp.z == 0) vp.z = -1;
    if(tux.finished) cam.dist += 2 * dt;
    vec_t p = v_add(tux.pos, v3(-vp.x * cam.dist * cosf(rad), cam.dist * sinf(rad), -vp.z * cam.dist * cosf(rad)));
    float y = phys_y(p.x, p.z);
    if(p.y < y + 1.5f) p.y = y + 1.5f;
    if(cam.ready) {
        float mult = (speed - 2) / 2.5f;
        mult = mult < 0.01f ? 0.01f : mult > 1 ? 1 : mult;
        float a = 1 - expf(-dt * mult / 0.06f);
        if(a > 0.3f) a = 0.3f;
        a = 1 - (1 - a) * (1 - a);                      /* the original does it twice */
        vec_t v0 = v_norm(v_sub(cam.pos, cam.plyr)), v1 = v_norm(v_sub(p, tux.pos));
        v1 = v_norm(v_add(v0, v_mul(v_sub(v1, v0), a)));
        float hz = sqrtf(v1.x * v1.x + v1.z * v1.z);
        if(v1.y > 0.6428f && hz > 0.01f) { float k = 0.766f / hz; v1 = v3(v1.x * k, 0.6428f, v1.z * k); }   /* 40 degrees at most */
        p = v_add(tux.pos, v_mul(v1, cam.dist));
    }
    y = phys_y(p.x, p.z);
    if(p.y < y + 0.6f) p.y = y + 0.6f;
    /* looks 20 degrees above Tux */
    vec_t d = v_sub(tux.pos, p);
    float hz = sqrtf(d.x * d.x + d.z * d.z), pitch = atan2f(-d.y, hz) - 20 * 3.14159265f / 180;
    cam.pos = p; cam.plyr = tux.pos; cam.ready = 1;
    cam.yaw = (int)(atan2f(d.x, -d.z) * 651.8986f);
    cam.pitch = (int)(pitch * 651.8986f);
}

/* --------------------------------------------------------------- sky */

/* Only where the ground will not hide it: cover[] = first line of the ground in every 16 columns.
 * Blocks of 32 x 16 pixels, exact at their corners. */
static void draw_sky(const int16_t *cover)
{
    int focal = RH * 866 / 1000, cp = r_cos(cam.pitch), sp = r_sin(cam.pitch), nc = RW / 32 + 1;
    static int32_t gu[2][MAXCOL / 4], gv[2][MAXCOL / 4];
    int low = 0;
    for(int i = 0; i < RW / 16; i++) if(cover[i] > low) low = cover[i];
    for(int y = 0; y < low + 16; y += 16) {
        int32_t *u = gu[(y >> 4) & 1], *v = gv[(y >> 4) & 1], *pu = gu[!((y >> 4) & 1)], *pvv = gv[!((y >> 4) & 1)];
        int cy = RH / 2 - y, fh = (focal * cp + cy * sp) >> 10, up = (cy * cp - focal * sp) >> 10;     /* Q4 */
        for(int c = 0; c < nc; c++) {
            int cx = (c * 32 - RW / 2) * 16, az = iatan2(cx, fh), s;
            if(az > 2048) az -= 4096;
            u[c] = (384 << 16) + (cam.yaw + az) * 22119;                       /* 768 columns for 200 degrees */
            uint32_t q = r_recip(isqrt(cx * cx + fh * fh), &s) >> 1;
            v[c] = (80 << 16) - (int32_t)(((int64_t)(up * 160) * (int32_t)q) >> (45 - s));
        }
        if(!y) continue;
        for(int c = 0; c < nc - 1; c++) {
            int end = cover[2 * c] > cover[2 * c + 1] ? cover[2 * c] : cover[2 * c + 1];
            int n = end < y ? end - (y - 16) : 16;
            if(n > RH - (y - 16)) n = RH - (y - 16);
            if(n <= 0) continue;
            uint16_t *line = rcv + (y - 16) * RW + c * 32;
            if(pvv[c] >= SKY_H << 16 && pvv[c + 1] >= SKY_H << 16 && v[c] >= SKY_H << 16 && v[c + 1] >= SKY_H << 16) {
                uint32_t w = c_white | (uint32_t)c_white << 16;
                for(; n > 0; n--, line += RW) r_put8(r_put8(r_put8(r_put8(line, w, w, w, w), w, w, w, w), w, w, w, w), w, w, w, w);
                continue;
            }
            int32_t u0 = pu[c], u1 = pu[c + 1], v2 = pvv[c] + pvv[c + 1];
            int32_t du0 = (u[c] - u0) >> 4, du1 = (u[c + 1] - u1) >> 4, dv = (v[c] + v[c + 1] - v2) >> 4;
            for(; n > 0; n--, line += RW, u0 += du0, u1 += du1, v2 += dv) {
                int32_t t = u0, du = (u1 - u0) >> 5, sv = v2 >> 17;
                const uint8_t *s = etr_sky + (sv < 0 ? 0 : sv > SKY_H - 1 ? SKY_H - 1 : sv) * SKY_W;
                uint16_t *d = line;
                if(u0 < 0 || u1 < 0 || u0 >= SKY_W << 16 || u1 >= SKY_W << 16) {
                    for(int i = 0; i < 32; i++, t += du) { int k = t >> 16; *d++ = skypal[s[k < 0 ? 0 : k > SKY_W - 1 ? SKY_W - 1 : k]]; }
                    continue;
                }
                for(int i = 0; i < 4; i++) {
                    uint32_t w[4];
#define SKY2(k) w[k] = skypal[s[t >> 16]]; t += du; w[k] |= (uint32_t)skypal[s[t >> 16]] << 16; t += du
                    SKY2(0); SKY2(1); SKY2(2); SKY2(3);
                    d = r_put8(d, w[0], w[1], w[2], w[3]);
                }
            }
        }
    }
}

/* ------------------------------------------------------------ ground */

static int fog_of(int32_t z) { int f = z * (FOGS - 1) / (FAR * 256); return f < 0 ? 0 : f > FOGS - 1 ? FOGS - 1 : f; }

/* The ground is made of cells of 8 columns x 4 lines, cut into four (4 x 2, 2 x 1) then two (1 x 1) where it
 * is near, or where the bigger cell would be too far from the real surface: a peak stays whole at any distance.
 * A vertex in the middle of an edge goes on the straight line when the other side of the edge is not cut, so
 * the surface has no hole. Level 0 = 1 x 1 ... level 3 = 8 x 4. */
static uint8_t cut_from[MAXROOT], cut_err[MAXROOT];      /* per 4 lines: levels always cut, error that cuts the others */
static uint8_t err_at[FAR];                              /* the same error by distance in metres */
static int cam_row, cam_col, cam_u, cam_v;               /* cell of the camera; the same in Q8 */
static int32_t wide;                                     /* a little more than half the width, Q10 */
static vtx_t vring[8][MAXCOL];
static int16_t vtag[8][MAXCOL];                          /* line + 1 of what vring holds */
static struct { int row; int32_t bx, by, bz, vv, base; } vline[8];

static const uint8_t cstep[4] = { 1, 2, 4, 8 }, rstep[4] = { 1, 1, 2, 4 }, rshift[4] = { 0, 0, 1, 2 };
static int err_w[4];                                     /* cells per line */

static int ground_errors(void)
{
    int n[4] = { 0 };
    for(int m = 0; m < FAR; m++) {                       /* pixels -> 1/16 m; what the fog hides matters less */
        int e = m * 256 * CUT_PIXELS / (14 * RH) * (FAR * FAR) / ((FAR - m) * (FAR - m));
        err_at[m] = e > 254 ? 254 : e;
    }
    for(int l = 1; l < 4; l++) n[l] = (err_w[l] = (NX - 2 + cstep[l]) >> l) * ((NY - 1) / rstep[l] + 1);
    free(gerr[1]);
    if(!(gerr[1] = calloc(n[1] + n[2] + n[3], 1))) return -1;
    gerr[2] = gerr[1] + n[1]; gerr[3] = gerr[2] + n[2];
    for(int l = 1; l < 4; l++) {
        int rs = rstep[l], w = err_w[l];
        for(int r = 0; r + rs < NY; r += rs)
            for(int k = 0; k < w; k++) {
                int c0 = k << l, c1 = c0 + cstep[l] < NX - 1 ? c0 + cstep[l] : NX - 1, wc = c1 - c0, max = 0;
                const int16_t *a = hq + r * NX, *b = a + rs * NX;
                for(int y = 0; y <= rs; y++) {
                    /* along the line: from left to right, times rs * wc */
                    int32_t v = (a[c0] * (rs - y) + b[c0] * y) * wc, dv = (a[c1] - a[c0]) * (rs - y) + (b[c1] - b[c0]) * y;
                    const int16_t *h = a + y * NX + c0;
                    for(int x = 0; x <= wc; x++, v += dv) { int e = h[x] * rs * wc - v; if(e < 0) e = -e; if(e > max) max = e; }
                }
                max = (max / (rs * wc) + 7) >> 3;
                if(l > 1) {                              /* its parts */
                    int pw = err_w[l - 1], prs = rstep[l - 1];
                    for(int y = 0; y < rs; y += prs)
                        for(int x = 0; x < 2 && 2 * k + x < pw; x++) { int e = gerr[l - 1][((r + y) >> rshift[l - 1]) * pw + 2 * k + x]; if(e > max) max = e; }
                }
                gerr[l][(r >> rshift[l]) * w + k] = max > 255 ? 255 : max;
            }
    }
    return 0;
}

/* is the cell of level l at this place cut? yes outside the course: nothing there to join */
static inline int is_cut(int l, int r, int c)
{
    if(r < 0 || r >= NY - 1 || c < 0 || c >= NX - 1) return 1;
    return l >= cut_from[r >> 2] || gerr[l][(r >> rshift[l]) * err_w[l] + (c >> l)] > cut_err[r >> 2];
}

/* the line above a distance, and back (Q8 m); the course is long: no rounded cell size here */
static inline int row_at(int32_t d) { return d < 0 ? 0 : (int)(((int64_t)d << 8) / czq); }
static inline int32_t row_d(int r) { return (int32_t)(((int64_t)r * czq) >> 8); }

static void ground_begin(void)
{
    int32_t cell = czq >> 8;
    memset(vtag, 0, sizeof(vtag));
    wide = RW * 1200 / RH;
    for(int i = 0; i < 8; i++) vline[i].row = -1;
    cam_row = row_at(camd); cam_u = (int)((int64_t)camx * 65536 / cxq); cam_v = (int)((int64_t)camd * 65536 / czq); cam_col = cam_u >> 8;
    int far = (FAR * 256 / cell + 12) >> 2, i = (cam_row >> 2) - far, end = (cam_row >> 2) + far;
    if(i < 0) i = 0;
    if(end > (NY - 1) >> 2) end = (NY - 1) >> 2;
    for(; i <= end; i++) {
        int d = cam_row < i * 4 ? i * 4 - cam_row : cam_row > i * 4 + 3 ? cam_row - i * 4 - 3 : 0;
        int m = d * cell >> 8;
        cut_from[i] = m < 6 ? 1 : m < 12 ? 2 : m < 24 ? 3 : 4;
        cut_err[i] = err_at[m < FAR ? m : FAR - 1];
    }
}

static inline vtx_t *vertex(int r, int c);
static __attribute__((noinline)) vtx_t *new_vertex(int r, int c)
{
    int k = r & 7;
    vtx_t *o = &vring[k][c];
    vtag[k][c] = r + 1;
    (void)*(volatile int32_t *)&o->p; (void)*(volatile int32_t *)&o->l;       /* writes alone do not bring it into the cache */
    o->ok = 0;
    const int32_t *m = r_cam;
    int h = c == NX - 1 || !(c & 7) ? 3 : !(c & 3) ? 2 : !(c & 1), v = !(r & 3) ? 3 : !(r & 1) ? 2 : 1, l = (h < v ? h : v) + 1;
    const vtx_t *a = 0, *b = 0;
    int wa = 1, wb = 1;
    if(l < 4 && v >= l) {                                /* middle of an edge along the line */
        if(!is_cut(l, r, c) || !is_cut(l, r - rstep[l], c)) {
            int c0 = c >> l << l, c1 = c0 + cstep[l];
            if(c1 > NX - 1) { c1 = NX - 1; wa = c1 - c; wb = c - c0; }
            a = vertex(r, c0); b = vertex(r, c1);
        }
    } else if(l < 4 && h >= l) {                         /* of an edge down the slope */
        if(!is_cut(l, r, c) || !is_cut(l, r, c - 1)) { int r0 = r >> rshift[l] << rshift[l]; a = vertex(r0, c); b = vertex(r0 + rstep[l], c); }
    }
    if(a) {
#define BETWEEN(f) o->f = wa == wb ? (a->f + b->f) >> 1 : (a->f * wa + b->f * wb) / (wa + wb)
        BETWEEN(p.x); BETWEEN(p.y); BETWEEN(p.z); BETWEEN(u); BETWEEN(v); BETWEEN(l);
    } else {
        if(vline[k].row != r) {
            int32_t z = row_d(r) - camd;
            vline[k].row = r;
            vline[k].bx = m[2] * z; vline[k].by = m[5] * z; vline[k].bz = m[8] * z;
            vline[k].vv = (int32_t)(((int64_t)r * czq * 2731) >> 16);               /* texels, Q8: 64 for 6 m */
            vline[k].base = -(int32_t)(((int64_t)r * row_drop) >> 8) - camy;
        }
        int32_t wx = (c * cxq) >> 8, x = wx - camx, y = hq[r * NX + c] * 2 + vline[k].base;
        o->p.x = (m[0] * x + m[1] * y + vline[k].bx) >> 14;
        o->p.y = (m[3] * x + m[4] * y + vline[k].by) >> 14;
        o->p.z = (m[6] * x + m[7] * y + vline[k].bz) >> 14;
        o->u = (wx * 2731) >> 8; o->v = vline[k].vv; o->l = (etr_surf[r * NX + c] & 31) << 8;
    }
    int32_t lim = (o->p.z * wide) >> 11;
    o->side = o->p.x > lim ? 1 : -o->p.x > lim ? -1 : 0;
    return o;
}

static inline vtx_t *vertex(int r, int c) { return vtag[r & 7][c] == r + 1 ? &vring[r & 7][c] : new_vertex(r, c); }
static inline void project(vtx_t *v) { if(!v->ok) { v->ok = 1; r_project(&v->p, &v->s); } }

/* the vertices the ground has on a line, for the cells of this level and smaller */
static int line_part(vtx_t **o, int n, int l, int r, int c)
{
    if(l && is_cut(l, r, c) && is_cut(l, r - rstep[l], c)) {
        int half = cstep[l] >> 1;
        n = line_part(o, n, l - 1, r, c);
        return c + half < NX - 1 ? line_part(o, n, l - 1, r, c + half) : n;
    }
    o[n++] = vertex(r, c);
    return n;
}
static int line_vertices(vtx_t **o, int r)
{
    int l = !(r & 3) ? 3 : !(r & 1) ? 2 : 1, n = 0;
    for(int c = 0; c < NX - 1; c += cstep[l]) n = line_part(o, n, l, r, c);
    o[n++] = vertex(r, NX - 1);
    return n;
}

/* Where the ground surely hides the sky. Below a line of the course, down to the bottom of the picture,
 * there is ground everywhere as long as the sides of the course stay outside: the surface has no hole.
 * first, last: the lines draw_world draws. */
static void find_cover(int16_t *cover, int first, int last)
{
    static vtx_t *v[MAXCOL];
    int nb = RW / 16;
    int32_t left = -1 << 30, right = 1 << 30;
    for(int i = 0; i < nb; i++) cover[i] = RH;
    for(int r = first; r <= last; r += r >= NY - 1 ? 1 : (r & 3) || cut_from[r >> 2] < 3 ? 1 : cut_from[r >> 2] < 4 ? 2 : 4) {
        int near = r < cam_row + 9;                      /* the nearest lines hide little: only their ends */
        vtx_t *a = vertex(r, 0), *b = vertex(r, NX - 1);
        project(a); project(b);
        int32_t l = a->side == -1 ? -1 << 30 : a->p.z >= R_NEAR ? a->s.x : 1 << 30;
        int32_t e = b->side == 1 ? 1 << 30 : b->p.z >= R_NEAR ? b->s.x : -1 << 30;
        if(l > left) left = l;
        if(e < right) right = e;
        if(right - left < 256) return;
        if(near && r != first) continue;
        int n = line_vertices(v, r);
        for(int i = 0; i < n; i++) project(v[i]);
        if(near) {                                       /* the ground must start below the picture */
            for(int i = 0; i < n; i++) if(!v[i]->side && v[i]->p.z >= R_NEAR && v[i]->s.y < RH << 4) return;
            continue;
        }
        int16_t len[32], low[32];
        memset(len, 0, sizeof(len)); memset(low, 0, sizeof(low));
        int ok = 1;
        for(int i = 0; i < n - 1 && ok; i++) {
            const vtx_t *p = v[i], *q = v[i + 1];
            if((p->side && p->side == q->side) || p->p.z < R_NEAR || q->p.z < R_NEAR) continue;
            int32_t x0 = p->s.x, x1 = q->s.x;
            if(x1 <= x0) { ok = 0; break; }              /* folded */
            int y = (p->s.y > q->s.y ? p->s.y : q->s.y) + 31;
            if(x0 < 0) x0 = 0;
            if(x1 > nb * 256) x1 = nb * 256;
            for(int k = x0 >> 8; k < nb && k * 256 < x1; k++) {
                int from = x0 > k * 256 ? x0 : k * 256, to = x1 < k * 256 + 256 ? x1 : k * 256 + 256;
                len[k] += to - from;
                y = y < 0 ? 0 : y > RH << 4 ? RH << 4 : y;
                if(y > low[k]) low[k] = y;
            }
        }
        if(!ok) continue;
        for(int k = 0; k < nb; k++)
            if(len[k] == 256 && left <= k * 256 && right >= k * 256 + 256 && low[k] >> 4 < cover[k]) cover[k] = low[k] >> 4;
    }
}

static inline int major(int a, int b, int c) { return a == b || a == c ? a : b == c ? b : a; }

/* The code of the ground is bigger than the instruction cache (8 KB): cells, triangles and pixels are done in
 * turns, a few dozen at a time, in the same order. The vertices stay in vring for a whole draw_line. */
#define BATCH 48
static struct { vtx_t *a, *b, *c; uint8_t kind, fog, bits; } tri_q[BATCH + 2];
static struct { int16_t row; uint8_t col, lev; } cell_q[BATCH];
static int ntri_q, ncell_q;

static __attribute__((noinline)) void flush_tris(void)
{
    static const uint16_t off[7] = { 0, 0, 0, 0, 5120, 4096, 0 };
    for(int i = 0; i < ntri_q; i++) {
        int k = tri_q[i].kind, bits = tri_q[i].bits;
        r_tri_lit(tri_q[i].a, tri_q[i].b, tri_q[i].c, bits ? etr_tex + k * TEX_BYTES + off[bits] : 0, bits, lut[k][tri_q[i].fog]);
    }
    ntri_q = 0;
}

static inline void draw_cell(int lev, int row, int c0)
{
    int rstep_ = rstep[lev], c1 = c0 + cstep[lev] < NX - 1 ? c0 + cstep[lev] : NX - 1;
    vtx_t *a = vertex(row, c0), *b = vertex(row, c1), *c = vertex(row + rstep_, c0), *d = vertex(row + rstep_, c1);       /* c d down the slope */
    if(a->side && a->side == b->side && a->side == c->side && a->side == d->side) return;       /* beside the picture */
    if(a->p.z < R_NEAR && b->p.z < R_NEAR && c->p.z < R_NEAR && d->p.z < R_NEAR) return;
    project(a); project(b); project(c); project(d);
    int diag = (((row >> rshift[lev]) + (c0 >> lev)) & 1) == 0, one = 1, two = 1;               /* a-d or b-c; seen from above? */
    if(a->p.z >= R_NEAR && b->p.z >= R_NEAR && c->p.z >= R_NEAR && d->p.z >= R_NEAR) {
        int x1 = RW << 4, y1 = RH << 4;
        if((a->s.x < 0 && b->s.x < 0 && c->s.x < 0 && d->s.x < 0) || (a->s.x >= x1 && b->s.x >= x1 && c->s.x >= x1 && d->s.x >= x1) ||
           (a->s.y >= y1 && b->s.y >= y1 && c->s.y >= y1 && d->s.y >= y1) || (a->s.y < 0 && b->s.y < 0 && c->s.y < 0 && d->s.y < 0)) return;
        one = diag ? r_front(a, b, d) : r_front(a, b, c);
        two = diag ? r_front(a, d, c) : r_front(b, d, c);
        if(!one && !two) return;
    }
    const uint8_t *s0 = etr_surf + row * NX, *s1 = s0 + rstep_ * NX;
    int ta = s0[c0] >> 5, tb = s0[c1] >> 5, tc = s1[c0] >> 5, td = s1[c1] >> 5;
    int32_t z = (a->p.z + d->p.z) >> 1;
    int fog = fog_of(z), bits = fog >= FLAT_FOG ? 0 : z < 9 * 256 ? 6 : z < 20 * 256 ? 5 : 4;
#define TRI(A, B, C, T) do { tri_q[ntri_q].a = A; tri_q[ntri_q].b = B; tri_q[ntri_q].c = C; tri_q[ntri_q].kind = T; \
                             tri_q[ntri_q].fog = fog; tri_q[ntri_q++].bits = bits; } while(0)
    /* the triangle on the side of the camera hides the other one */
    int u = (cam_u - c0 * 256) * rstep_, v = (cam_v - row * 256) * cstep[lev];
    if(diag) {
        if(u < v) { if(one) TRI(a, b, d, major(ta, tb, td)); if(two) TRI(a, d, c, major(ta, td, tc)); }
        else      { if(two) TRI(a, d, c, major(ta, td, tc)); if(one) TRI(a, b, d, major(ta, tb, td)); }
    } else {
        if(u + v > 256 * rstep_ * cstep[lev]) { if(one) TRI(a, b, c, major(ta, tb, tc)); if(two) TRI(b, d, c, major(tb, td, tc)); }
        else { if(two) TRI(b, d, c, major(tb, td, tc)); if(one) TRI(a, b, c, major(ta, tb, tc)); }
    }
}

static __attribute__((noinline)) void flush_cells(void)
{
    for(int i = 0; i < ncell_q; i++) {
        draw_cell(cell_q[i].lev, cell_q[i].row, cell_q[i].col);
        if(ntri_q >= BATCH) flush_tris();
    }
    ncell_q = 0;
}

/* a cell and its parts, the farthest first */
static void draw_ground(int l, int r, int c)
{
    if(!l || !is_cut(l, r, c)) {
        cell_q[ncell_q].row = r; cell_q[ncell_q].col = c; cell_q[ncell_q].lev = l;
        if(++ncell_q == BATCH) flush_cells();
        return;
    }
    int hr = rstep[l] >> 1, hc = cstep[l] >> 1, c1 = c + 2 * hc < NX - 1 ? c + 2 * hc : NX - 1;
    if(l > 1) {                                          /* surely beside the picture or behind? 4 m more for what the corners do not tell */
        const vtx_t *v[4] = { vertex(r, c), vertex(r, c1), vertex(r + rstep[l], c), vertex(r + rstep[l], c1) };
        int in = 0, sd = 0;
        for(int i = 0; i < 4 && !in; i++) {
            int32_t z = v[i]->p.z + 1024, lim = (z * wide) >> 11;
            int k = z < 0 ? 2 : v[i]->p.x > lim ? 1 : -v[i]->p.x > lim ? -1 : 0;
            if(!k || (i && k != sd)) in = 1;
            sd = k;
        }
        if(!in) return;
    }
    int right_first = cam_col < c + hc, up = cam_row >= r + hr;
    for(int y = 0; y < (hr ? 2 : 1); y++) {
        int rr = r + (y ^ up ^ 1) * hr;
        for(int x = 0; x < 2; x++) { int cc = c + (x ^ right_first) * hc; if(cc < NX - 1) draw_ground(l - 1, rr, cc); }
    }
}

/* cells of one level, side by side, from both ends to the column under the camera */
static void draw_line(int l, int r)
{
    int n = err_w[l], k = cam_col >> l;
    k = k < 0 ? 0 : k > n ? n : k;
    for(int i = 0; i < k; i++) draw_ground(l, r, i << l);
    for(int i = n - 1; i >= k; i--) draw_ground(l, r, i << l);
    flush_cells();
    flush_tris();
}

static inline int32_t item_d(const etr_item_t *it) { return (int32_t)((uint32_t)it->d * 41943u >> 14); }      /* cm -> Q8 m */

static void draw_item(int i)
{
    const etr_item_t *it = &etr_items[i];
    if(it->kind == IT_HERRING && item_taken[i]) return;
    p3_t p = r_xform(((it->x * 41943) >> 14) - camx, (int32_t)(item_y[i] * 256) - camy, item_d(it) - camd);
    p2_t s;
    if(p.z < 200 || p.z > FAR * 256 || !r_project(&p, &s)) return;
    int f = RH * 866 / 1000, h = (it->h * 41943 >> 14) * f / p.z, w = (it->diam * 41943 >> 14) * f / p.z;
    if(h < 2) return;
    if(w < 1) w = 1;
    int size = h > 44 ? 64 : h > 22 ? 32 : 16, o = size == 64 ? 0 : size == 32 ? 4096 : 5120, e = size == 64 ? 0 : size == 32 ? 64 : 96;
    r_sprite(s.x >> 4, (s.y >> 4) + 1, w, h, etr_spr + it->kind * TEX_BYTES + o, size, srow[it->kind] + e, srun, spal[it->kind][fog_of(p.z)]);
}

/* ----------------------------------------------- tracks, shadow, spray */

#define TRACKS 40
static struct { vec_t l, r; uint8_t on; } track[TRACKS];
static int track_n;

static vtx_t ground_vtx(float x, float z)
{
    vtx_t v = { .p = r_xform((int32_t)(x * 256) - camx, (int32_t)((phys_y(x, z) + 0.03f) * 256) - camy, (int32_t)(-z * 256) - camd) };
    return v;
}

static vtx_t point_vtx(vec_t p)
{
    vtx_t v = { .p = r_xform((int32_t)(p.x * 256) - camx, (int32_t)(p.y * 256) - camy, (int32_t)(-p.z * 256) - camd) };
    return v;
}

static void track_add(void)
{
    static vec_t last;
    vec_t d = v_sub(tux.pos, last);
    if(track_n && v_dot(d, d) < 0.45f * 0.45f) return;
    last = tux.pos;
    vec_t s = v_mul(v_norm(v3(-tux.vel.z, 0, tux.vel.x)), 0.17f), p = tux.pos;
    int i = track_n++ % TRACKS;
    track[i].l = v3(p.x - s.x, phys_y(p.x - s.x, p.z - s.z) + 0.02f, p.z - s.z);
    track[i].r = v3(p.x + s.x, phys_y(p.x + s.x, p.z + s.z) + 0.02f, p.z + s.z);
    track[i].on = !tux.airborne && phys_terrain(p.x, p.z) == TR_SNOW;
}

static void draw_tracks(int32_t d0, int32_t d1)         /* those that start at a distance in [d0, d1), Q8 */
{
    for(int k = track_n - 1; k > 0 && k > track_n - TRACKS; k--) {
        int a = (k - 1) % TRACKS, b = k % TRACKS, d = (int)(-track[a].l.z * 256);
        if(d < d0 || d >= d1 || !track[a].on || !track[b].on) continue;
        vtx_t v[4] = { point_vtx(track[a].l), point_vtx(track[a].r), point_vtx(track[b].l), point_vtx(track[b].r) };
        r_tri_dark(&v[0], &v[1], &v[2], 0);
        r_tri_dark(&v[1], &v[3], &v[2], 0);
    }
}

static void draw_shadow(void)
{
    vec_t f = v_norm(v3(tux.vel.x, 0, tux.vel.z));
    vtx_t c = ground_vtx(tux.pos.x, tux.pos.z), v[9];
    for(int i = 0; i < 8; i++) {
        float a = r_cos(i * 512) * (0.62f / 16384), b = r_sin(i * 512) * (0.34f / 16384);
        v[i] = ground_vtx(tux.pos.x + f.x * a - f.z * b, tux.pos.z + f.z * a + f.x * b);
    }
    v[8] = v[0];
    for(int i = 0; i < 8; i++) r_tri_dark(&c, &v[i], &v[i + 1], 1);
}

#define SPRAY 32
static struct { vec_t p, v; float life; } spray[SPRAY];
static uint32_t seed = 1;
static float frnd(void) { seed = seed * 1664525 + 1013904223; return (seed >> 16) * (1 / 32768.0f) - 1; }

static void spray_step(float dt)
{
    static float due;
    static int next;
    float speed = v_len(tux.vel), rate = 0;
    if(!tux.airborne && phys_terrain(tux.pos.x, tux.pos.z) == TR_SNOW && speed > 4) rate = (fabsf(tux.turn) + tux.braking * 1.5f) * 40;
    for(due += rate * dt; due >= 1; due -= 1) {
        int i = next++ % SPRAY;
        spray[i].p = v_add(tux.pos, v3(frnd() * 0.3f, 0.05f, frnd() * 0.3f));
        spray[i].v = v3(tux.vel.x * 0.6f + frnd() * 1.5f, tux.vel.y * 0.6f + 2 + frnd(), tux.vel.z * 0.6f + frnd() * 1.5f);
        spray[i].life = 0.5f;
    }
    for(int i = 0; i < SPRAY; i++) {
        if(spray[i].life <= 0) continue;
        spray[i].life -= dt;
        spray[i].v.y -= 9.81f * dt;
        spray[i].p = v_add(spray[i].p, v_mul(spray[i].v, dt));
    }
}

static void draw_spray(void)
{
    for(int i = 0; i < SPRAY; i++) {
        if(spray[i].life <= 0) continue;
        vtx_t v = point_vtx(spray[i].p);
        if(!r_project(&v.p, &v.s)) continue;
        int s = 0.09f * 256 * RH * 0.866f / v.p.z;
        r_rect((v.s.x >> 4) - s / 2, (v.s.y >> 4) - s / 2, s < 1 ? 1 : s, s < 1 ? 1 : s, i & 1 ? c_white : c_dim);
    }
}

/* --------------------------------------------------------------- Tux */

static void draw_tux(void)
{
    static float b[ETR_NBONES][12];
    static p3_t tv[66];
    static int16_t tl[66];
    vec_t rel = v_sub(tux.pos, cam.pos);
    phys_bones(b);
    int focal = RH * 13856 / 1000;                       /* 1/16 px */
    /* camera matrix with z towards the front, floats */
    float cm[9];
    for(int i = 0; i < 9; i++) cm[i] = r_cam[i] * (1 / 16384.0f);
    float tx = cm[0] * rel.x + cm[1] * rel.y - cm[2] * rel.z, ty = cm[3] * rel.x + cm[4] * rel.y - cm[5] * rel.z, tz = cm[6] * rel.x + cm[7] * rel.y - cm[8] * rel.z;
    if(tz < 1.2f) return;
    int sx = RW / 2 + (int)(tx * RH * 0.866f / tz), sy = RH / 2 - (int)(ty * RH * 0.866f / tz), rad = (int)(1.0f * RH * 0.866f / tz);
    if(!r_zbegin(sx - rad, sy - rad - rad / 3, sx + rad, sy + rad * 2 / 3)) return;
    int32_t z0 = (int32_t)((tz - 1.7f) * 4096), M[ETR_NBONES][12], L[ETR_NBONES][6];
    for(int i = 0; i < ETR_NBONES; i++) {
        const float *m = b[i];
        for(int r = 0; r < 3; r++) {
            float cx = cm[r * 3], cy = cm[r * 3 + 1], cz = -cm[r * 3 + 2];
            for(int c = 0; c < 4; c++) M[i][r * 4 + c] = (int32_t)((cx * m[c] + cy * m[4 + c] + cz * m[8 + c] + (c == 3 ? (r == 0 ? tx : r == 1 ? ty : tz) : 0)) * (c == 3 ? 4096 : 16384));
        }
        for(int c = 0; c < 3; c++) {                     /* sun (1 1 0) and fill light (-1 1 2) in the bone, scaled to 0..31 in Q15 */
            L[i][c] = (int32_t)((m[c] + m[4 + c]) * 0.70711f * 1538);
            L[i][3 + c] = (int32_t)((-m[c] + m[4 + c] + 2 * m[8 + c]) * 0.40825f * 461);
        }
    }
    for(int i = 0, o = 0; i < etr_nparts; i++) {
        const etr_part_t *q = &etr_parts[i];
        const int32_t *m = M[q->bone], *l = L[q->bone];
        int nv = part_verts(i), behind = 0;
        for(int v = 0; v < nv; v++, o++) {
            const int16_t *p = pv[o].p;
            const int8_t *n = pv[o].n;
            int32_t x = ((m[0] * p[0] + m[1] * p[1] + m[2] * p[2]) >> 14) + m[3], y = ((m[4] * p[0] + m[5] * p[1] + m[6] * p[2]) >> 14) + m[7],
                    z = ((m[8] * p[0] + m[9] * p[1] + m[10] * p[2]) >> 14) + m[11];
            if(z < 1024) { behind = 1; z = 1024; }
            int sh;
            int32_t k = (int32_t)(((uint64_t)r_recip(z, &sh) * (uint32_t)focal) >> (48 - sh));        /* (focal << 14) / z */
            tv[v].x = (RW << 3) + (int32_t)(((int64_t)x * k) >> 14);
            tv[v].y = (RH << 3) - (int32_t)(((int64_t)y * k) >> 14);
            z = (z - z0) >> 2;                           /* 1/1024 m, 0..4095 */
            tv[v].z = z < 0 ? 0 : z > 4095 ? 4095 : z;
            int a = l[0] * n[0] + l[1] * n[1] + l[2] * n[2], c = l[3] * n[0] + l[4] * n[1] + l[5] * n[2];
            tl[v] = ((a > 0 ? a : 0) + (c > 0 ? c : 0)) * 4 >> 5;           /* 0..31, Q8 */
            if(tl[v] > 31 * 256) tl[v] = 31 * 256;
        }
        if(behind) continue;
        const uint8_t (*f)[3] = nv == 66 ? face2 : face1;
        for(int k = nv == 66 ? 128 : 32; k > 0; k--, f++) {
            const uint8_t *t = *f;
            r_ztri(&tv[t[0]], &tv[t[1]], &tv[t[2]], tl[t[0]], tl[t[1]], tl[t[2]], matlut[q->mat]);
        }
    }
}

/* ------------------------------------------------------------- scene */

/* nothing between the camera and Tux? */
static int tux_in_view(void)
{
    vec_t d = v_sub(v_add(tux.pos, v3(0, 0.3f, 0)), cam.pos);
    for(int i = 1; i < 7; i++) {
        vec_t p = v_add(cam.pos, v_mul(d, i * 0.125f));
        if(p.y < phys_y(p.x, p.z)) return 0;
    }
    return 1;
}

static int first_item(int32_t d)                         /* down the slope from d on, Q8 m */
{
    int a = 0, n = etr_nitems;
    while(a < n) { int m = (a + n) / 2; if(item_d(&etr_items[m]) < d) a = m + 1; else n = m; }
    return a;
}

static void draw_world(void)
{
    r_ntri = 0;
    camx = (int32_t)(cam.pos.x * 256); camy = (int32_t)(cam.pos.y * 256); camd = (int32_t)(-cam.pos.z * 256);
    r_camera(cam.yaw, cam.pitch, 0);
    uint32_t t0 = tt_ms(), tuxms = 0;
    ground_begin();

    /* how far the picture reaches down the slope and up: half of it is 46 degrees */
    int cell = czq >> 8, k0 = r_cos(cam.yaw - 569), k1 = r_cos(cam.yaw + 569), down = k0 > k1 ? k0 : k1, up = k0 < k1 ? -k0 : -k1;
    if(r_cos(cam.yaw) > 10531) down = 16384;             /* 50 degrees */
    if(r_cos(cam.yaw) < -10531) up = 16384;
    int first = cam_row - 1, last = cam_row + 2 + (down > 0 ? down * FAR / 64 / cell : 0), back = cam_row - 2 - (up > 0 ? up * FAR / 64 / cell : 0);
    if(first < 0) first = 0;
    if(last > NY - 1) last = NY - 1;
    last &= ~3;                                          /* lines are multiples of the step: the ground does not swim */
    back = back < 0 ? 0 : back & ~3;
    static int16_t cover[32];
    if(up > 0) for(int i = 0; i < 32; i++) cover[i] = RH;
    else find_cover(cover, first, last);
    draw_sky(cover);
    uint32_t t1 = tt_ms();

    /* Tux goes with the line just before him, or after all the ground if none of it hides him: on a steep
     * side the nearest cells would cut him */
    int32_t near_t = (int32_t)(-tux.pos.z * 256), dt = near_t >= camd ? near_t - 160 : near_t + 160;
    int clear = tux_in_view(), done = 0, tux_row = row_at(dt);
    int32_t skip0 = dt < camd ? dt : camd, skip1 = dt < camd ? camd : dt;       /* items nearer than Tux: after him */
#define TUX() do { uint32_t t_ = tt_ms(); draw_shadow(); draw_tux(); draw_spray(); tuxms = tt_ms() - t_; done = 1; } while(0)
#define ITEM(i) do { int32_t d_ = item_d(&etr_items[i]); if(!clear || d_ < skip0 || d_ > skip1) draw_item(i); } while(0)

    if(up > 0) {                                         /* what is up the slope, behind the camera */
        int item = first_item(row_d(back));
        for(int r = back, n; r < cam_row; r += n) {
            n = !(r & 3) && cut_from[r >> 2] > 2 ? 4 : 1;
            draw_line(n == 4 ? 3 : 1, r);
            int32_t d1 = row_d(r + n);
            if(r > tux_row - 6) draw_tracks(row_d(r), d1);
            if(!clear && !done && dt < camd && dt < d1) {
                for(; item < etr_nitems && item_d(&etr_items[item]) < dt; item++) draw_item(item);
                TUX();
            }
            for(; item < etr_nitems && item_d(&etr_items[item]) < d1 && item_d(&etr_items[item]) < camd; item++) ITEM(item);
        }
        first = cam_row;
    }
    int item = first_item(camd + FAR * 256) - 1;
    for(int r = last; r > first;) {
        int n = !(r & 3) && cut_from[(r >> 2) - 1] > 2 ? 4 : 1;
        r -= n;
        draw_line(n == 4 ? 3 : 1, r);
        int32_t d0 = row_d(r);
        if(r < tux_row + 6) draw_tracks(d0, row_d(r + n));
        if(!clear && !done && dt >= camd && r <= tux_row) {
            for(; item >= 0 && item_d(&etr_items[item]) > dt; item--) draw_item(item);
            TUX();
        }
        for(; item >= 0 && item_d(&etr_items[item]) >= d0 && item_d(&etr_items[item]) >= camd; item--) ITEM(item);
    }
    if(!done) TUX();
    if(clear) {
        int a = first_item(skip0), b = first_item(skip1 + 1);
        if(dt < camd) for(; a < b; a++) draw_item(a);
        else while(--b >= a) draw_item(b);
    }
    uint32_t t2 = tt_ms();
    prof[0] += t1 - t0; prof[1] += t2 - t1 - tuxms; prof[2] += tuxms;
}

/* -------------------------------------------------------------- text */

static uint32_t utf8(const char **ps)
{
    const uint8_t *s = (const uint8_t *)*ps;
    uint32_t c = *s++;
    if(c >= 0xE0) { c = (c & 15) << 12 | (s[0] & 63) << 6 | (s[1] & 63); s += 2; }
    else if(c >= 0xC0) { c = (c & 31) << 6 | (s[0] & 63); s++; }
    *ps = (const char *)s;
    return c;
}

static int text_w(const lv_font_t *f, const char *s)
{
    int w = 0;
    while(*s) { lv_font_glyph_dsc_t g; if(lv_font_get_glyph_dsc(f, &g, utf8(&s), 0)) w += g.adv_w; }
    return w;
}

static void text_1(const lv_font_t *f, int x, int y, const char *s, uint16_t col)      /* y = top of the line */
{
    const lv_font_fmt_txt_dsc_t *fd = f->dsc;
    while(*s) {
        lv_font_glyph_dsc_t g;
        if(!lv_font_get_glyph_dsc(f, &g, utf8(&s), 0)) continue;
        if(g.resolved_font == f) {
            const uint8_t *bm = fd->glyph_bitmap + fd->glyph_dsc[g.gid.index].bitmap_index;
            int x0 = x + g.ofs_x, y0 = y + f->line_height - f->base_line - g.box_h - g.ofs_y, n = 0;
            for(int j = 0; j < g.box_h; j++)
                for(int i = 0; i < g.box_w; i++, n++) {
                    int a = n & 1 ? bm[n >> 1] & 15 : bm[n >> 1] >> 4;
                    if(!a || (unsigned)(x0 + i) >= (unsigned)RW || (unsigned)(y0 + j) >= (unsigned)RH) continue;
                    uint16_t *d = rcv + (y0 + j) * RW + x0 + i;
                    if(a == 15) { *d = col; continue; }
                    uint32_t p = (*d | (uint32_t)*d << 16) & 0x07E0F81F, c = (col | (uint32_t)col << 16) & 0x07E0F81F;
                    p = (p + (((c - p) * (a * 2 + 2)) >> 5)) & 0x07E0F81F;
                    *d = (uint16_t)(p | p >> 16);
                }
        }
        x += g.adv_w;
    }
}

/* align: 0 left, 1 centre, 2 right */
static void text(const lv_font_t *f, int x, int y, int align, const char *s, uint16_t col)
{
    if(align) x -= align == 1 ? text_w(f, s) / 2 : text_w(f, s);
    text_1(f, x + 1, y + 1, s, c_black);
    text_1(f, x, y, s, col);
}

/* --------------------------------------------------- screens and touch */

enum { G_MENU, G_READY, G_RACE, G_PAUSE, G_END };
static int state, fps, frame_ms;
static int course, medal, record, has_pack, sound;       /* sound: 1 = ours to play and stop */

static void fmt_time(char *s, int n, float t)
{
    int c = (int)(t * 100);
    snprintf(s, n, TR("%d:%02d,%02d", "%d:%02d.%02d"), c / 6000, c / 100 % 60, c % 100);
}

static int herrings(void) { int n = 0; for(int i = 0; i < etr_nitems; i++) n += etr_items[i].kind == IT_HERRING; return n; }

#define BW (RW * 5 / 8)
#define BH 40
static int button_y(int i) { return RH / 2 - 20 + i * (BH + 8); }

static void button(int i, const char *s)
{
    r_rect((RW - BW) / 2, button_y(i), BW, BH, c_blue);
    text(&tt_font_20, RW / 2, button_y(i) + 7, 1, s, c_white);
}
static const char *stars(int n)                          /* medals: bronze, silver, gold */
{
    static const char *const t[] = { "\u2606\u2606\u2606", "\u2605\u2606\u2606", "\u2605\u2605\u2606", "\u2605\u2605\u2605" };
    return t[n & 3];
}

#define ROW_Y 40
#define ROW_H ((RH - ROW_Y - 20) / ETR_NCOURSES)
static void draw_menu(void)
{
    r_shade(0, 0, RW, RH);
    text(&tt_font_20, RW / 2, 8, 1, "Extreme Tux Racer", c_white);
    text(&tt_font_20, 14, 8, 0, settings.etr_sound ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE, has_pack ? c_white : c_dim);
    text(&tt_font_20, RW - 14, 8, 2, LV_SYMBOL_CLOSE, c_white);
    for(int i = 0; i < ETR_NCOURSES; i++) {
        int y = ROW_Y + i * ROW_H, ty = y + (ROW_H - 4 - 24) / 2, ok = has_pack || etr_courses[i].elev;
        char t[24];
        if(ok) r_rect(8, y, RW - 16, ROW_H - 4, c_blue);
        text(&tt_font_20, 18, ty, 0, etr_courses[i].name, ok ? c_white : c_dim);
        if(!settings.etr_best[i]) continue;
        fmt_time(t, sizeof(t), settings.etr_best[i] * 0.01f + 0.001f);
        text(&tt_font_14, RW - 16, ty + 4, 2, t, c_white);
        text(&tt_font_14, RW - 76, ty + 4, 2, stars(settings.etr_medal[i]), c_yellow);
    }
    text(&tt_font_12, RW / 2, RH - 18, 1, has_pack ? TR("D'après Extreme Tux Racer, licence GPL", "Based on Extreme Tux Racer, GPL licence") :
         TR("Autres pistes et son : copier tuxracer.dat", "Other courses and sound: copy tuxracer.dat"), has_pack ? c_dim : c_yellow);
}
static int menu_at(int x, int y)                         /* a course, or -2: sound, -3: quit, -1: nothing */
{
    if(y < ROW_Y - 2) return x < 60 ? -2 : x > RW - 60 ? -3 : -1;
    int i = (y - ROW_Y) / ROW_H;
    return y >= ROW_Y && i < ETR_NCOURSES && (has_pack || etr_courses[i].elev) ? i : -1;
}

static int button_at(int x, int y)
{
    if(x < (RW - BW) / 2 || x > (RW + BW) / 2) return -1;
    for(int i = 0; i < 2; i++) if(y >= button_y(i) - 4 && y < button_y(i) + BH + 4) return i;
    return -1;
}

static void draw_hud(void)
{
    char s[96], t[24];
    if(state == G_RACE || state == G_END) {
        fmt_time(t, sizeof(t), tux.time);
        if(state == G_RACE) text(&tt_font_20, RW / 2, 4, 1, t, c_white);
        snprintf(s, sizeof(s), "%d/%d", tux.herring, herrings());
        text(&tt_font_20, RW - 34, 4, 2, s, c_yellow);
        r_sprite(RW - 18, 30, 28, 28, etr_spr + IT_HERRING * TEX_BYTES + 4096, 32, srow[IT_HERRING] + 64, srun, spal[IT_HERRING][0]);
    }
    if(state == G_RACE) {
        snprintf(s, sizeof(s), "%d km/h", (int)(v_len(tux.vel) * 3.6f));
        text(&tt_font_20, RW - 8, RH - 30, 2, s, c_white);
        text(&tt_font_20, 12, 4, 0, LV_SYMBOL_PAUSE, c_white);
        if(tux.charging) {
            r_shade(RW / 2 - 52, 32, 104, 10);
            r_rect(RW / 2 - 50, 34, (int)(tux.jump_amt * 100), 6, c_yellow);
        }
        if(tux.time < 5) {                               /* where to put the finger */
            text(&tt_font_14, RW / 2, 48, 1, TR("haut : sauter", "top: jump"), c_white);
            text(&tt_font_14, 10, RH / 2, 0, LV_SYMBOL_LEFT, c_white);
            text(&tt_font_14, RW - 10, RH / 2, 2, LV_SYMBOL_RIGHT, c_white);
            text(&tt_font_14, RW / 2, RH - 24, 1, TR("bas : freiner", "bottom: brake"), c_white);
        }
    }
    if(state == G_MENU) draw_menu();
    if(state == G_READY) {
        r_shade(0, 0, RW, RH);
        text(&tt_font_32, RW / 2, RH / 2 - 106, 1, etr_course.name, c_white);
        snprintf(s, sizeof(s), TR("%s %d harengs en %d s   %s %d en %d s", "%s %d herring in %d s   %s %d in %d s"),
                 "\u2605", etr_course.goal_n[0], etr_course.goal_t[0], stars(3), etr_course.goal_n[2], etr_course.goal_t[2]);
        text(&tt_font_14, RW / 2, RH / 2 - 60, 1, s, c_yellow);
        text(&tt_font_14, RW / 2, RH / 2 - 24, 1, TR("Doigt à gauche ou à droite : tourner", "Finger left or right: steer"), c_white);
        text(&tt_font_14, RW / 2, RH / 2 - 4, 1, TR("En haut : charger un saut, puis relâcher", "Top: load a jump, release to jump"), c_white);
        text(&tt_font_14, RW / 2, RH / 2 + 16, 1, TR("En bas : freiner", "Bottom: brake"), c_white);
        text(&tt_font_20, RW / 2, RH / 2 + 48, 1, TR("Toucher pour partir", "Touch to start"), c_yellow);
        text(&tt_font_12, RW / 2, RH - 19, 1, "Jasmin F. Patry, The Extreme Tux Racer Team", c_dim);
    } else if(state == G_PAUSE) {
        r_shade(0, 0, RW, RH);
        text(&tt_font_32, RW / 2, RH / 2 - 76, 1, TR("Pause", "Paused"), c_white);
        button(0, TR("Continuer", "Resume"));
        button(1, TR("Autres pistes", "Other courses"));
        if(prof_n) {                                     /* where the time goes, since the game started */
#define MS(v) (int)(((v) + prof_n / 2) / prof_n)
            snprintf(s, sizeof(s), TR("ms : calcul %d, ciel %d, sol %d, Tux %d, copie %d", "ms: physics %d, sky %d, ground %d, Tux %d, copy %d"),
                     MS(prof_other), MS(prof[0]), MS(prof[1]), MS(prof[2]), MS(prof[3]));
            text(&tt_font_12, RW / 2, RH - 18, 1, s, c_dim);
        }
    } else if(state == G_END) {
        r_shade(0, 0, RW, RH);
        fmt_time(t, sizeof(t), tux.time);
        text(&tt_font_32, RW / 2, RH / 2 - 114, 1, t, record ? c_yellow : c_white);
        text(&tt_font_20, RW / 2, RH / 2 - 78, 1, stars(medal), c_yellow);
        char b[24];
        fmt_time(b, sizeof(b), settings.etr_best[course] * 0.01f + 0.001f);
        snprintf(s, sizeof(s), TR("Harengs : %d/%d   Meilleur temps : %s", "Herring: %d/%d   Best time: %s"), tux.herring, herrings(), b);
        text(&tt_font_14, RW / 2, RH / 2 - 48, 1, s, c_white);
        button(0, TR("Recommencer", "Play again"));
        button(1, TR("Autres pistes", "Other courses"));
    }
    if(state != G_RACE) return;
    snprintf(s, sizeof(s), TR("%d images/s, %d ms", "%d fps, %d ms"), fps, frame_ms);
    text(&tt_font_12, 6, RH - 18, 0, s, c_white);
}

static void finger(int down, int x, int y, control_t *c)
{
    static float turn;
    memset(c, 0, sizeof(*c));
    if(down && !(x < 48 && y < 40)) {
        float t = (x - RW / 2) / (RW * 0.36f);
        t = t > 1 ? 1 : t < -1 ? -1 : t;
        turn = fabsf(t) < 0.12f ? 0 : t;
        c->charge = y < RH * 26 / 100;
        c->brake = y > RH * 80 / 100;
    } else turn = 0;
    c->turn = turn;
    /* the original's Up key, held by everybody below 60 km/h */
    c->paddle = !c->brake && !c->charge && !tux.airborne && v_len(tux.vel) < 14;
}

/* ------------------------------------------------------------- sound */

static void sound_on(void)                               /* the user's own music goes on if it is playing */
{
    if(!audio || !has_pack || !settings.etr_sound || audio->state == AUD_PLAYING || audio->state == AUD_LOADING) return;
    memset((void *)&audio->game, 0, sizeof(audio->game));
    audio_cmd(ACMD_GAME, 0);
    sound = 1;
}
static void sound_off(void) { if(sound) audio_cmd(ACMD_STOP, 0); sound = 0; }
static void music(int k) { if(sound) { audio->game.music = k; audio->game.music_seq++; } }

static void sound_step(void)
{
    static int hits, herring;
    if(sound && state == G_RACE) {
        float v = v_len(tux.vel) * (1 / 22.0f), t = fabsf(tux.turn);
        int k = phys_terrain(tux.pos.x, tux.pos.z);
        if(k == TR_SNOW) v *= tux.braking ? 1 : 0.3f + 0.5f * t;
        if(tux.airborne) v = 0;
        audio->game.slide = k;
        audio->game.slide_vol = v > 1 ? 256 : (int)(v * 256);
        if(tux.hits > hits) audio->game.hit_seq++;
        if(tux.herring > herring) audio->game.pickup_seq++;
    } else if(sound) audio->game.slide_vol = 0;
    hits = tux.hits; herring = tux.herring;
    if(sound) audio->game.paused = state == G_PAUSE;
}

static void race_music(void) { music(course == 0 ? SND_CALM : course == 1 ? SND_SPUNKY : SND_RACE); }       /* courses/events.lst */

static void restart(void)
{
    phys_start();
    cam_reset();
    memset(track, 0, sizeof(track)); track_n = 0;
    memset(spray, 0, sizeof(spray));
    cam_update(0.01f);
}

static void advance(const control_t *c, float dt)
{
    phys_step(c, dt);
    cam_update(dt);
    track_add();
    spray_step(dt);
    if(tux.finished && v_len(tux.vel) < 3 && state == G_RACE) {
        state = G_END;
        int t = (int)(tux.time * 100);
        medal = record = 0;                              /* courses/events.lst: enough herring in little enough time */
        for(int i = 0; i < 3; i++) if(tux.herring >= etr_course.goal_n[i] && tux.time <= etr_course.goal_t[i]) medal = i + 1;
        if(!settings.etr_best[course] || t < settings.etr_best[course]) { settings.etr_best[course] = t; record = 1; }
        if(medal > settings.etr_medal[course]) settings.etr_medal[course] = medal;
    }
}

static void blit(uint8_t *fb, int stride, int bpp)
{
    for(int y = 0; y < RH; y++) {
        const uint16_t *s = rcv + y * RW;
        if(bpp == 16) { r_copy(fb + y * stride, s, RW * 2); continue; }
        uint32_t *d = (uint32_t *)(fb + y * stride);
        for(int x = 0; x < RW; x++) { uint32_t c = s[x]; d[x] = (c >> 11) << 19 | ((c >> 5) & 63) << 10 | (c & 31) << 3; }
    }
}

static void report(int frames, uint32_t other)          /* tenths of a millisecond: the clock counts milliseconds */
{
    char s[160];
    if(!frames) return;
#define T10(v) (unsigned)((v) * 10 / frames / 10), (unsigned)((v) * 10 / frames % 10)
    snprintf(s, sizeof(s), "etr: %d frames, ms per frame: physics+hud %u.%u, sky %u.%u, ground %u.%u, tux %u.%u, copy %u.%u\n", frames,
             T10(other), T10(prof[0]), T10(prof[1]), T10(prof[2]), T10(prof[3]));
    tt_puts(s);
}

int etr_run(void)
{
    uint8_t *fb;
    int w, h, stride, bpp, bgr, x, y;
    if(demo_fb(&fb, &w, &h, &stride, &bpp, &bgr) < 0 || (w & 15)) return -1;
    uint32_t t0 = tt_ms();
    int fd = pack_open();
    has_pack = fd >= 0;
    if(has_pack) tt_close(fd);
    course = 0;
    if(game_init(w, h, bgr) < 0 || load_course(0) < 0) { game_free(); tt_puts("etr: out of memory\n"); return -1; }
    char msg[64];
    snprintf(msg, sizeof(msg), "etr: ready in %u ms\n", (unsigned)(tt_ms() - t0));
    tt_puts(msg);
    restart();
    memset(prof, 0, sizeof(prof)); prof_other = prof_n = 0;
    state = G_MENU;
    sound_on();
    int was = demo_touch_xy(&x, &y), n = 0, busy = 0, redraw = 1, saved = 1;
    uint32_t last = tt_ms(), fps0 = last, poll = 0;
    for(int quit = 0; !quit;) {
        uint32_t now = tt_ms();
        float dt = (now - last) * 0.001f;
        last = now;
        if(dt > 0.1f) dt = 0.1f;                         /* slower than 10 pictures/s: slow motion */
        if(dt < 0.002f) dt = 0.002f;
        int down = demo_touch_xy(&x, &y), hit = down && !was;
        was = down;
        if(state == G_MENU && hit) {
            int m = menu_at(x, y);
            if(m == -3) quit = 1;
            else if(m == -2 && has_pack) {
                settings.etr_sound = !settings.etr_sound;
                if(settings.etr_sound) sound_on(); else sound_off();
                redraw = 1;
            } else if(m >= 0) {
                uint32_t a = tt_ms();
                if(load_course(m) < 0) {                 /* card taken out: back to the built-in one */
                    has_pack = 0; m = 0;
                    if(load_course(0) < 0) break;
                } else state = G_READY;
                course = m;
                restart();
                snprintf(msg, sizeof(msg), "etr: course %d in %u ms\n", m, (unsigned)(tt_ms() - a));
                tt_puts(msg);
                redraw = 1; last = tt_ms();
            }
        } else if(state == G_READY && hit) { state = G_RACE; race_music(); redraw = 1; now = last = tt_ms(); }
        else if(state == G_RACE) {
            if(hit && x < 48 && y < 40) { state = G_PAUSE; redraw = 1; }
            else {
                control_t c;
                finger(down, x, y, &c);
                advance(&c, dt);
                redraw = 1;
                if(state == G_END) { music(medal ? SND_WON : SND_LOST); saved = 0; }
            }
        } else if(hit && (state == G_PAUSE || state == G_END)) {
            int b = button_at(x, y);
            if(b == 1) { state = G_MENU; music(SND_NONE); redraw = 1; }
            else if(b == 0) {
                if(state == G_END) { restart(); race_music(); }
                state = G_RACE; redraw = 1;
            }
        }
        sound_step();
        if(redraw) {
            uint32_t a = tt_ms();
            prof_other += a - now;
            draw_world();
            uint32_t b = tt_ms();
            draw_hud();
            uint32_t c = tt_ms();
            blit(fb, stride, bpp);
            prof[3] += tt_ms() - c; prof_other += c - b;
            redraw = 0;
            if(!saved) { saved = 1; hw_settings_save(); last = tt_ms(); }       /* results are on screen */
            if(state == G_RACE) { n++; prof_n++; busy += tt_ms() - now; }
        }
        if(now - poll > 100) { gps_poll(); mc_poll(); lv_display_trigger_activity(NULL); poll = now; }
        if(now - fps0 >= 1000) { if(n) { fps = n * 1000 / (now - fps0); frame_ms = busy / n; } n = busy = 0; fps0 = now; }
        uint32_t spent = tt_ms() - now;
        if(state != G_RACE) tt_sleep_ms(20);
        else if(spent < 16) tt_sleep_ms(16 - spent);
    }
    report(prof_n, prof_other);
    sound_off();
    hw_settings_save();                                  /* the sound switch; nothing is written without a change */
    game_free();
    while(demo_touch_xy(&x, &y)) tt_sleep_ms(20);
    demo_touch_done();
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_display_trigger_activity(NULL);
    return 0;
}

/* ------------------------------------------------------------- tests */

/* steers to the lowest ground ahead, like the bottom of the valley where the course goes */
static void pilot(control_t *c)
{
    float z = tux.pos.z - 9, bx = tux.pos.x, by = 1e9f;
    for(float x = tux.pos.x - 14; x <= tux.pos.x + 14; x += 1) {
        float y = phys_y(x, z) + 0.02f * fabsf(x - tux.pos.x);
        if(x > 6 && x < etr_course.w - 6 && y < by) { by = y; bx = x; }
    }
    float want = atan2f(bx - tux.pos.x, 9), dir = atan2f(tux.vel.x, -tux.vel.z), t = (want - dir) * 2;
    memset(c, 0, sizeof(*c));
    c->turn = fabsf(t) < 0.08f ? 0 : t > 1 ? 1 : t < -1 ? -1 : t;
    c->paddle = !tux.airborne && v_len(tux.vel) < 14;
}

/* --etr-shot: the race at t ms with the automatic pilot; 0 = start screen, -1 = pause, -2 = results, -3 = menu */
int etr_shot(int t, int k)
{
    uint8_t *fb;
    int w, h, stride, bpp, bgr;
    if(demo_fb(&fb, &w, &h, &stride, &bpp, &bgr) < 0 || game_init(w, h, bgr) < 0) return 1;
    pack_test_path = "out/tuxracer.dat";
    int fd = pack_open();
    has_pack = fd >= 0;
    if(load_course(course = k) < 0) { tt_puts("etr: no such course\n"); return 1; }
    restart();
    state = t == -3 ? G_MENU : t ? G_RACE : G_READY;
    if(t == -3) { settings.etr_best[0] = 3123; settings.etr_medal[0] = 2; settings.etr_best[3] = 15000; settings.etr_medal[3] = 0; }
    int end = t == -1 ? 9000 : t == -2 ? 400000 : t;
    for(int ms = 0; ms < end && state != G_END; ms += 40) { control_t c; pilot(&c); advance(&c, 0.04f); }
    if(t == -1) state = G_PAUSE;
    fps = 25; frame_ms = 40;
    draw_world();
    draw_hud();
    blit(fb, stride, bpp);
    char s[128];
    snprintf(s, sizeof(s), "etr: %d ms, %d m, %d km/h, %d herring, %d trees hit, %d triangles\n", (int)(tux.time * 1000),
             (int)-tux.pos.z, (int)(v_len(tux.vel) * 3.6f), tux.herring, tux.hits, r_ntri);
    tt_puts(s);
    return 0;
}

/* --etr-bench [w h]: a whole race with the automatic pilot, 40 ms steps, into memory */
int etr_bench(int w, int h, int k)
{
    static uint8_t fbm[480 * 272 * 2];
    pack_test_path = "out/tuxracer.dat";
    if(w > 480 || h > 272 || (w & 15) || game_init(w, h, 0) < 0 || load_course(course = k) < 0) return 1;
    restart();
    state = G_RACE;
    memset(prof, 0, sizeof(prof));
    int n = 0;
    uint32_t t0 = tt_ms(), other = 0;
    for(; n < 6000 && state == G_RACE; n++) {
        control_t c;
        uint32_t a = tt_ms();
        pilot(&c);
        advance(&c, 0.04f);
        uint32_t b = tt_ms();
        draw_world();
        uint32_t d = tt_ms();
        draw_hud();
        uint32_t e = tt_ms();
        blit(fbm, w * 2, 16);
        prof[3] += tt_ms() - e; other += b - a + e - d;
    }
    uint32_t dt = tt_ms() - t0;
    report(n, other);
    char s[96];
    snprintf(s, sizeof(s), "etr: %u ms per frame, %u images/s, race of %d ms, %d trees hit\n", (unsigned)(dt / n), (unsigned)(n * 1000 / (dt ? dt : 1)), (int)(tux.time * 1000), tux.hits);
    tt_puts(s);
    game_free();
    return 0;
}
