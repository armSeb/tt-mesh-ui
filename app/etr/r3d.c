/*
 * r3d.c - small RGB565 triangle and sprite renderer (see r3d.h). Integer only.
 */
#include "r3d.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

int RW, RH, r_bgr, r_ntri;
uint16_t *rcv;
int32_t r_cam[9];
static int16_t sin_t[4096];
static uint32_t rcp_t[513];
static uint16_t *zbuf;                   /* ZW x ZH, for Tux only */
#define ZW 256
#define ZH 200
static int32_t f16;                      /* projection scale, 1/16 px */

int r_init(int w, int h, int bgr)
{
    RW = w; RH = h; r_bgr = bgr;
    rcv = malloc(w * h * 2);
    zbuf = malloc(ZW * ZH * 2);
    if(!rcv || !zbuf) { r_free(); return -1; }
    for(int i = 0; i < 4096; i++) sin_t[i] = (int16_t)lrintf(16384.0f * sinf(6.28318531f * i / 4096));
    for(int i = 0; i <= 512; i++) rcp_t[i] = (uint32_t)(((uint64_t)1 << 40) / (512 + i));
    f16 = h * 13856 / 1000;                        /* 60 degrees high, like the original */
    return 0;
}

void r_free(void) { free(rcv); free(zbuf); rcv = 0; zbuf = 0; }
/* 1/a without a division (this CPU has none): 512 intervals, linear between them, 20 exact bits.
 * 1/a = recip(a) / 2^(62 - clz(a)) */
static inline uint32_t recip(uint32_t a, int *s)
{
    *s = __builtin_clz(a);
    a <<= *s;
    int i = (a >> 22) & 511;
    return rcp_t[i] - (((rcp_t[i] - rcp_t[i + 1]) >> 1) * ((a >> 12) & 1023) >> 9);
}
uint32_t r_recip(uint32_t a, int *s) { return recip(a, s); }
int  r_sin(int a) { return sin_t[a & 4095]; }

uint16_t r_rgb(int r, int g, int b)
{
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    if(r_bgr) { int t = r; r = b; b = t; }
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void r_camera(int yaw, int pitch, int roll)
{
    int32_t sy = r_sin(yaw), cy = r_cos(yaw), sp = r_sin(pitch), cp = r_cos(pitch), sr = r_sin(roll), cr = r_cos(roll);
    int32_t rx = cy, ry = 0, rz = -sy;                                   /* right */
    int32_t ux = (sp * sy) >> 14, uy = cp, uz = (sp * cy) >> 14;         /* up */
    r_cam[0] = (rx * cr + ux * sr) >> 14; r_cam[1] = (ry * cr + uy * sr) >> 14; r_cam[2] = (rz * cr + uz * sr) >> 14;
    r_cam[3] = (ux * cr - rx * sr) >> 14; r_cam[4] = (uy * cr - ry * sr) >> 14; r_cam[5] = (uz * cr - rz * sr) >> 14;
    r_cam[6] = (cp * sy) >> 14; r_cam[7] = -sp; r_cam[8] = (cp * cy) >> 14;
}

p3_t r_xform(int32_t x, int32_t y, int32_t z)
{
    const int32_t *m = r_cam;
    p3_t r = { (m[0] * x + m[1] * y + m[2] * z) >> 14, (m[3] * x + m[4] * y + m[5] * z) >> 14,
               (m[6] * x + m[7] * y + m[8] * z) >> 14 };
    return r;
}

#define LIM (1 << 17)
static inline int32_t lim(int32_t v) { return v < -LIM ? -LIM : v > LIM ? LIM : v; }

int r_project(const p3_t *p, p2_t *s)
{
    if(p->z < R_NEAR) return 0;
    int c;
    uint32_t q = recip(p->z, &c);
    int32_t k = (int32_t)(((uint64_t)q * (uint32_t)f16) >> (48 - c));
    s->x = lim((RW << 3) + (int32_t)(((int64_t)p->x * k) >> 14));
    s->y = lim((RH << 3) - (int32_t)(((int64_t)p->y * k) >> 14));
    return 1;
}

/* pixels [x0, x1) of one line */
static inline void span(uint16_t *d, int n, uint32_t c)
{
    if((uintptr_t)d & 2) { *d++ = (uint16_t)c; n--; }
    uint32_t *w = (uint32_t *)d;
    for(; n >= 8; n -= 8) { w[0] = c; w[1] = c; w[2] = c; w[3] = c; w += 4; }
    for(; n >= 2; n -= 2) *w++ = c;
    if(n) *(uint16_t *)w = (uint16_t)c;
}

void r_hline(int y, int x0, int x1, uint16_t col)
{
    if((unsigned)y >= (unsigned)RH) return;
    if(x0 < 0) x0 = 0;
    if(x1 > RW) x1 = RW;
    if(x1 > x0) span(rcv + y * RW + x0, x1 - x0, col | (uint32_t)col << 16);
}

void r_rect(int x, int y, int w, int h, uint16_t col)
{
    for(int j = 0; j < h; j++) r_hline(y + j, x, x + w, col);
}

void r_shade(int x, int y, int w, int h)
{
    for(int j = y < 0 ? 0 : y; j < y + h && j < RH; j++) {
        uint16_t *p = rcv + j * RW;
        for(int i = x < 0 ? 0 : x; i < x + w && i < RW; i++) p[i] = (p[i] >> 1) & 0x7BEF;
    }
}

/* ---------------------------------------------------------- triangles */

/* num / den * 2^shift for many numerators: one 32-bit division (16 significant bits) */
typedef struct { int32_t rec; int sh; } rec_t;
static inline rec_t rec_of(int32_t den)
{
    uint32_t a = den < 0 ? -(uint32_t)den : (uint32_t)den;
    int s;
    rec_t r;
    r.rec = (int32_t)(recip(a, &s) >> 15); r.sh = 47 - s;                /* 1/a = rec / 2^sh */
    if(den < 0) r.rec = -r.rec;
    return r;
}
static inline int32_t scale_rec(int64_t num, rec_t r, int up) { return (int32_t)((num * r.rec) >> (r.sh - up)); }

/* slope of an edge, pixels per line in Q16 (dy > 0) */
static inline int32_t slope(int32_t dx, int32_t dy)
{
    int s;
    uint32_t q = recip(dy, &s);
    return (int32_t)(((int64_t)dx * (int32_t)(q >> 1)) >> (45 - s));
}

/* the lines of a triangle: runs the last argument with y, i0, i1 */
#define SCAN(A, B, C, YMIN, YMAX, XMIN, XMAX, ...) do { \
    const p2_t *a_ = (A), *b_ = (B), *c_ = (C), *t_; \
    if(a_->y > b_->y) { t_ = a_; a_ = b_; b_ = t_; } \
    if(b_->y > c_->y) { t_ = b_; b_ = c_; c_ = t_; } \
    if(a_->y > b_->y) { t_ = a_; a_ = b_; b_ = t_; } \
    int j0 = (a_->y + 7) >> 4, j1 = (b_->y + 7) >> 4, j2 = (c_->y + 7) >> 4; \
    if(j2 <= (YMIN) || j0 >= (YMAX) || j0 == j2) return; \
    r_ntri++; \
    int32_t sl_ = slope(c_->x - a_->x, c_->y - a_->y); \
    int right_ = (int64_t)(b_->x - a_->x) * (c_->y - a_->y) > (int64_t)(c_->x - a_->x) * (b_->y - a_->y); \
    int ys_ = j0 < (YMIN) ? (YMIN) : j0; \
    int32_t xl_ = (a_->x << 12) + (int32_t)(((int64_t)sl_ * (ys_ * 16 + 8 - a_->y)) >> 4); \
    for(int seg_ = 0; seg_ < 2; seg_++) { \
        const p2_t *p_ = seg_ ? b_ : a_, *q_ = seg_ ? c_ : b_; \
        int y0_ = seg_ ? j1 : j0, y1_ = seg_ ? j2 : j1; \
        if(y0_ < (YMIN)) y0_ = (YMIN); \
        if(y1_ > (YMAX)) y1_ = (YMAX); \
        if(y1_ <= y0_) continue; \
        int32_t ss_ = slope(q_->x - p_->x, q_->y - p_->y); \
        int32_t xs_ = (p_->x << 12) + (int32_t)(((int64_t)ss_ * (y0_ * 16 + 8 - p_->y)) >> 4); \
        for(int y = y0_; y < y1_; y++, xl_ += sl_, xs_ += ss_) { \
            int i0 = ((right_ ? xl_ : xs_) + 32767) >> 16, i1 = ((right_ ? xs_ : xl_) + 32767) >> 16; \
            if(i0 < (XMIN)) i0 = (XMIN); \
            if(i1 > (XMAX)) i1 = (XMAX); \
            if(i1 > i0) { __VA_ARGS__ } \
        } \
    } } while(0)

static inline int offscreen(const p2_t *a, const p2_t *b, const p2_t *c)
{
    int w = RW << 4, h = RH << 4;
    return (a->x < 0 && b->x < 0 && c->x < 0) || (a->x >= w && b->x >= w && c->x >= w) ||
           (a->y < 0 && b->y < 0 && c->y < 0) || (a->y >= h && b->y >= h && c->y >= h);
}

#define LMAX ((31 << 16) + 0xFFFF)

/* attribute plane: steps per pixel (Q16) and value at the centre of pixel (0, 0), from Q8 values */
typedef struct { int32_t dx, dy, v0; } plane_t;
static inline plane_t plane(const p2_t *a, int32_t y10, int32_t y20, int32_t x10, int32_t x20, int32_t v, int32_t v1, int32_t v2, rec_t r)
{
    plane_t p;
    v1 -= v; v2 -= v;
    p.dx = scale_rec((int64_t)v1 * y20 - (int64_t)v2 * y10, r, 12);
    p.dy = scale_rec((int64_t)v2 * x10 - (int64_t)v1 * x20, r, 12);
    p.v0 = (int32_t)(((int64_t)v << 8) + (((int64_t)p.dx * (8 - a->x) + (int64_t)p.dy * (8 - a->y)) >> 4));
    return p;
}

/* A textured line. p packs both coordinates: v in the high half, u in the low one, each with `bits`
 * whole bits and the rest of 16 for the fraction. The light changes every 4 pixels, and pixels go to
 * memory eight at a time (this cache does not load lines for writes: a burst costs little more than a store). */
static inline void tex_span(uint16_t *d, int n, uint32_t p, uint32_t dp, int32_t lv, int32_t ls, const uint8_t *tex, const uint16_t *lut, const int bits)
{
    const uint32_t um = (1u << bits) - 1, vm = um << bits;
    const uint16_t *l;
#define TEXEL(x) l[tex[(((x) >> (32 - 2 * bits)) & vm) | (((x) >> (16 - bits)) & um)]]
#define LIGHT() (l = (const uint16_t *)((const uint8_t *)lut + ((lv >> 11) & 0x3E0)))
    LIGHT();
    if((uintptr_t)d & 2) { *d++ = TEXEL(p); p += dp; n--; }
    ls <<= 2;
    for(; n >= 8; n -= 8) {
        LIGHT();
        uint32_t a = TEXEL(p); p += dp;
        a |= (uint32_t)TEXEL(p) << 16; p += dp;
        uint32_t b = TEXEL(p); p += dp;
        b |= (uint32_t)TEXEL(p) << 16; p += dp;
        lv += ls;
        LIGHT();
        uint32_t c = TEXEL(p); p += dp;
        c |= (uint32_t)TEXEL(p) << 16; p += dp;
        uint32_t e = TEXEL(p); p += dp;
        e |= (uint32_t)TEXEL(p) << 16; p += dp;
        lv += ls;
        d = r_put8(d, a, b, c, e);
    }
    if(n >= 4) {
        LIGHT();
        uint32_t a = TEXEL(p); p += dp;
        a |= (uint32_t)TEXEL(p) << 16; p += dp;
        uint32_t b = TEXEL(p); p += dp;
        b |= (uint32_t)TEXEL(p) << 16; p += dp;
        ((uint32_t *)d)[0] = a; ((uint32_t *)d)[1] = b;
        d += 4; lv += ls; n -= 4;
    }
    if(n > 0) {
        LIGHT();
        do { *d++ = TEXEL(p); p += dp; } while(--n > 0);
    }
}

/* a line of one colour whose light changes: 4 pixels at a time */
static void light_span(uint16_t *d, int n, int32_t lv, int32_t ls, const uint16_t *lut)
{
#define SHADE() lut[((lv < 0 ? 0 : lv > LMAX ? LMAX : lv) >> 12) & 0x1F0]
    if((uintptr_t)d & 2) { *d++ = SHADE(); n--; }
    ls <<= 2;
    for(; n >= 4; n -= 4, d += 4, lv += ls) { uint32_t k = SHADE(); k |= k << 16; ((uint32_t *)d)[0] = k; ((uint32_t *)d)[1] = k; }
    for(uint32_t k = SHADE(); n > 0; n--) *d++ = (uint16_t)k;
}

static void tri_lit(const vtx_t *a, const vtx_t *b, const vtx_t *c, const uint8_t *tex, int bits, const uint16_t *lut)
{
    int32_t x10 = b->s.x - a->s.x, y10 = b->s.y - a->s.y, x20 = c->s.x - a->s.x, y20 = c->s.y - a->s.y;
    int64_t den64 = (int64_t)x10 * y20 - (int64_t)x20 * y10;
    if(den64 >= 0) return;                                /* seen from below: behind the ridge that hides it */
    int h1 = y10 < 0 ? -y10 : y10, h2 = y20 < 0 ? -y20 : y20;
    if(!tex && h1 < 160 && h2 < 160) {                    /* small and far: one light level */
        uint32_t k = lut[((a->l + b->l + c->l) / 3 >> 4) & 0x1F0];
        k |= k << 16;
        SCAN(&a->s, &b->s, &c->s, 0, RH, 0, RW, span(rcv + y * RW + i0, i1 - i0, k););
        return;
    }
    int pre = 0;
    while(den64 < -0x3FFFFFFF) { den64 >>= 1; pre++; }
    rec_t r = rec_of((int32_t)den64);
    r.sh += pre;
    int d1 = b->l - a->l, d2 = c->l - a->l;
    plane_t l;
    if(d1 < 192 && d1 > -192 && d2 < 192 && d2 > -192) { l.dx = l.dy = 0; l.v0 = (a->l * 3 + d1 + d2) * 85; }        /* one light level: mean, Q16 */
    else l = plane(&a->s, y10, y20, x10, x20, a->l, b->l, c->l, r);
    if(tex) {
        int sm = 6 - bits;                                /* smaller texture: smaller coordinates */
        plane_t u = plane(&a->s, y10, y20, x10, x20, a->u >> sm, b->u >> sm, c->u >> sm, r),
                v = plane(&a->s, y10, y20, x10, x20, a->v >> sm, b->v >> sm, c->v >> sm, r);
        int up = 16 - bits;
        uint32_t dp = (((uint32_t)v.dx << up) & 0xFFFF0000) + (uint32_t)((int32_t)((uint32_t)u.dx << up) >> 16);
        SCAN(&a->s, &b->s, &c->s, 0, RH, 0, RW, {
            int n = i1 - i0;
            uint16_t *d = rcv + y * RW + i0;
            int32_t lv = (int32_t)((uint32_t)l.v0 + (uint32_t)l.dx * i0 + (uint32_t)l.dy * y), le = lv + l.dx * (n - 1), ls = l.dx;
            if((uint32_t)lv > LMAX || (uint32_t)le > LMAX) {
                lv = lv < 0 ? 0 : lv > LMAX ? LMAX : lv; le = le < 0 ? 0 : le > LMAX ? LMAX : le;
                ls = n > 1 ? (le - lv) / (n - 1) : 0;
            }
            uint32_t uu = (uint32_t)u.v0 + (uint32_t)u.dx * i0 + (uint32_t)u.dy * y, vv = (uint32_t)v.v0 + (uint32_t)v.dx * i0 + (uint32_t)v.dy * y;
            uint32_t p = ((vv << up) & 0xFFFF0000) | (uu << up) >> 16;
            if(bits == 6) tex_span(d, n, p, dp, lv, ls, tex, lut, 6);
            else if(bits == 5) tex_span(d, n, p, dp, lv, ls, tex, lut, 5);
            else tex_span(d, n, p, dp, lv, ls, tex, lut, 4);
        });
    } else {
        SCAN(&a->s, &b->s, &c->s, 0, RH, 0, RW, {
            int n = i1 - i0;
            uint16_t *d = rcv + y * RW + i0;
            int32_t lv = (int32_t)((uint32_t)l.v0 + (uint32_t)l.dx * i0 + (uint32_t)l.dy * y), le = lv + l.dx * (n - 1);
            if((uint32_t)lv > LMAX) lv = lv < 0 ? 0 : LMAX;
            if((uint32_t)le > LMAX) le = le < 0 ? 0 : LMAX;
            if(((lv ^ le) >> 16) == 0) { uint32_t k = lut[(lv >> 12) & 0x1F0]; span(d, n, k | k << 16); }
            else { light_span(d, n, lv, l.dx, lut); }
        });
    }
}

static void tri_dark(const vtx_t *a, const vtx_t *b, const vtx_t *c, int strong)
{
    SCAN(&a->s, &b->s, &c->s, 0, RH, 0, RW, {
        uint16_t *d = rcv + y * RW + i0;
        int n = i1 - i0;
        if(strong) do { uint32_t k = *d; *d++ = (uint16_t)(k - ((k >> 2) & 0x39E7) - ((k >> 3) & 0x18E3)); } while(--n);
        else       do { uint32_t k = *d; *d++ = (uint16_t)(k - ((k >> 3) & 0x18E3)); } while(--n);
    });
}

/* distance to the planes a triangle is cut by: the near one, then 16 times the depth on each side (much more
 * than the picture, but small enough numbers for the edges) */
static inline int32_t side_of(const p3_t *p, int k)
{
    return k == 0 ? p->z - R_NEAR : k == 1 ? 16 * p->z - p->x : k == 2 ? 16 * p->z + p->x : k == 3 ? 16 * p->z - p->y : 16 * p->z + p->y;
}

/* 0 or 3 to 8 vertices in out, projected */
static int clip(const vtx_t *a, const vtx_t *b, const vtx_t *c, vtx_t *out)
{
    vtx_t tmp[9];
    int n = 3;
    out[0] = *a; out[1] = *b; out[2] = *c;
    for(int k = 0; k < 5 && n; k++) {
        int m = 0, cut = 0;
        for(int i = 0; i < n; i++) cut |= side_of(&out[i].p, k) < 0;
        if(!cut) continue;
        memcpy(tmp, out, n * sizeof(*tmp));
        for(int i = 0; i < n; i++) {
            const vtx_t *p = &tmp[i], *q = &tmp[i + 1 < n ? i + 1 : 0];
            int32_t dp = side_of(&p->p, k), dq = side_of(&q->p, k);
            if(dp >= 0) out[m++] = *p;
            if((dp >= 0) != (dq >= 0)) {
                if(dp > dq) { const vtx_t *t = p; p = q; q = t; int32_t d = dp; dp = dq; dq = d; }      /* same cut from both sides of an edge */
                int32_t f = (int32_t)(((int64_t)-dp << 14) / (dq - dp));
                vtx_t *o = &out[m++];
#define MIX(m) o->m = p->m + (int32_t)(((int64_t)(q->m - p->m) * f) >> 14)
                MIX(p.x); MIX(p.y); MIX(p.z); MIX(u); MIX(v); MIX(l);
                if(o->p.z < R_NEAR) o->p.z = R_NEAR;
            }
        }
        n = m;
    }
    for(int i = 0; i < n; i++) r_project(&out[i].p, &out[i].s);
    return n;
}

static inline int far_out(const p2_t *s) { return s->x <= -LIM || s->x >= LIM || s->y <= -LIM || s->y >= LIM; }

void r_tri_lit(const vtx_t *a, const vtx_t *b, const vtx_t *c, const uint8_t *tex, int bits, const uint16_t *lut)
{
    if(a->p.z >= R_NEAR && b->p.z >= R_NEAR && c->p.z >= R_NEAR && !far_out(&a->s) && !far_out(&b->s) && !far_out(&c->s)) {
        if(!offscreen(&a->s, &b->s, &c->s)) tri_lit(a, b, c, tex, bits, lut);
        return;
    }
    vtx_t o[9];
    int n = clip(a, b, c, o);
    for(int i = 2; i < n; i++) if(!offscreen(&o[0].s, &o[i - 1].s, &o[i].s)) tri_lit(&o[0], &o[i - 1], &o[i], tex, bits, lut);
}

void r_tri_dark(const vtx_t *a, const vtx_t *b, const vtx_t *c, int strong)
{
    vtx_t o[9];
    int n = clip(a, b, c, o);
    for(int i = 2; i < n; i++) if(!offscreen(&o[0].s, &o[i - 1].s, &o[i].s)) tri_dark(&o[0], &o[i - 1], &o[i], strong);
}

/* ------------------------------------------------------------ sprites */

/* rows[] = place in runs[] of every line's opaque runs: first and last + 1 column, ended by 255 */
void r_sprite(int x, int y, int w, int h, const uint8_t *px, int size, const uint16_t *rows, const uint8_t *runs, const uint16_t *pal)
{
    if(w < 1 || h < 1 || w > 4096 || h > 4096) return;
    int x0 = x - w / 2, y0 = y - h, sh = 31 - __builtin_clz(size);
    if(x0 >= RW || x0 + w <= 0 || y0 >= RH || y <= 0) return;
    uint32_t du = ((uint32_t)size << 16) / w, dv = ((uint32_t)size << 16) / h;
    int ys = y0 < 0 ? 0 : y0, ye = y > RH ? RH : y;
    for(int j = ys; j < ye; j++) {
        int sy = ((j - y0) * dv + (dv >> 1)) >> 16;
        if(sy >= size) sy = size - 1;
        const uint8_t *s = px + sy * size;
        for(const uint8_t *r = runs + rows[sy]; *r != 255; r += 2) {
            int i0 = (r[0] * w + size / 2) >> sh, i1 = (r[1] * w + size / 2) >> sh;
            if(i0 < -x0) i0 = -x0;
            if(i1 > RW - x0) i1 = RW - x0;
            int n = i1 - i0;
            if(n <= 0) continue;
            uint32_t u = i0 * du + (du >> 1), lo = (uint32_t)r[0] << 16;
            if(u < lo) u = lo;                              /* rounding: stay inside the run */
            if((u + (n - 1) * du) >> 16 >= r[1] && --n == 0) continue;
            uint16_t *d = rcv + j * RW + x0 + i0;
#define SPIX() pal[s[u >> 16]]
            if((uintptr_t)d & 2) { *d++ = SPIX(); u += du; n--; }
            for(; n >= 2; n -= 2, d += 2) {
                uint32_t c = SPIX(); u += du;
                c |= (uint32_t)SPIX() << 16; u += du;
                *(uint32_t *)d = c;
            }
            if(n > 0) *d = SPIX();
        }
    }
}

/* --------------------------------------------------------- depth buffer */

static int zx0, zy0, zx1, zy1;

int r_zbegin(int x0, int y0, int x1, int y1)
{
    zx0 = x0 < 0 ? 0 : x0; zy0 = y0 < 0 ? 0 : y0; zx1 = x1 > RW ? RW : x1; zy1 = y1 > RH ? RH : y1;
    if(zx1 > zx0 + ZW) zx1 = zx0 + ZW;
    if(zy1 > zy0 + ZH) zy1 = zy0 + ZH;
    if(zx1 <= zx0 || zy1 <= zy0) return 0;
    for(int y = 0; y < zy1 - zy0; y++) memset(zbuf + y * ZW, 0xFF, (zx1 - zx0) * 2);
    return 1;
}

void r_ztri(const p3_t *a, const p3_t *b, const p3_t *c, int la, int lb, int lc, const uint16_t *lut)
{
    p2_t pa = { a->x, a->y }, pb = { b->x, b->y }, pc = { c->x, c->y };
    int32_t x10 = pb.x - pa.x, y10 = pb.y - pa.y, x20 = pc.x - pa.x, y20 = pc.y - pa.y, den = x10 * y20 - x20 * y10;
    if(den >= 0) return;                                        /* seen from behind */
    rec_t r = rec_of(den);
    plane_t z = plane(&pa, y10, y20, x10, x20, a->z, b->z, c->z, r), l = plane(&pa, y10, y20, x10, x20, la, lb, lc, r);
    SCAN(&pa, &pb, &pc, zy0, zy1, zx0, zx1, {
        uint16_t *d = rcv + y * RW + i0;
        uint16_t *zb = zbuf + (y - zy0) * ZW + i0 - zx0;
        int32_t zv = z.v0 + z.dx * i0 + z.dy * y, lv = l.v0 + l.dx * i0 + l.dy * y;
        for(int n = i1 - i0; n > 0; n--, d++, zb++, zv += z.dx, lv += l.dx) {
            int k = zv >> 12;
            if(k < *zb) { *zb = (uint16_t)k; k = lv >> 16; *d = lut[k < 0 ? 0 : k > 31 ? 31 : k]; }
        }
    });
}

/* n bytes, a multiple of 32, both aligned on 4: eight registers at a time (newlib's memcpy moves one) */
void r_copy(void *d, const void *s, int n)
{
#ifdef __arm__
    __asm__ volatile("1: ldmia %1!, {r3-r9, r12}\n   subs %2, %2, #32\n   stmia %0!, {r3-r9, r12}\n   bgt 1b"
                     : "+r"(d), "+r"(s), "+r"(n) : : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r12", "cc", "memory");
#else
    memcpy(d, s, n);
#endif
}
