/*
 * scenes.c - the eleven scenes of "MAILLAGE", one per section of the song.
 *
 * demo_frame(t) draws the picture of time t (ms of music) into the 8-bit
 * canvas and returns the palette brightness and white flash for that frame.
 * Everything is a function of t, so the picture follows the music whatever
 * the frame rate.
 */
#include "demo.h"
#include "gfx.h"
#include "song.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

int demo_en;                    /* see demo.h */

static song_pos_t sp;
static int T, TL;                    /* global and section time, ms */
static int kick_env, snare_env;      /* 0..256, decaying after each hit */

static inline int ease(int x)        /* 0..256 -> 0..256, smoothstep */
{
    x = CLAMP(x, 0, 256);
    return (x * x * (768 - 2 * x)) >> 16;
}

/* ================================================================ data */

/* geodesic sphere (icosahedron subdivided twice): 162 nodes, 480 links */
#define ICO_MAXV 162
#define ICO_MAXE 480
static v3_t ico_v[ICO_MAXV];
static uint16_t ico_e[ICO_MAXE][2];
static int ico_nv, ico_ne, ico0_ne;
static uint16_t ico0_e[30][2];
static uint8_t ico_deg[ICO_MAXV];
static uint16_t ico_adj[ICO_MAXV][6];     /* neighbour nodes */

static int add_mid(float (*vf)[3], int *nv, int a, int b)
{
    float m[3] = { (vf[a][0] + vf[b][0]) / 2, (vf[a][1] + vf[b][1]) / 2, (vf[a][2] + vf[b][2]) / 2 };
    float l = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    for(int k = 0; k < 3; k++) m[k] /= l;
    for(int i = 0; i < *nv; i++)
        if(fabsf(vf[i][0] - m[0]) < 1e-4f && fabsf(vf[i][1] - m[1]) < 1e-4f && fabsf(vf[i][2] - m[2]) < 1e-4f) return i;
    memcpy(vf[*nv], m, sizeof(m));
    return (*nv)++;
}

static void ico_build(void)
{
    static float vf[ICO_MAXV][3];
    static uint8_t f[320][3], g[320][3];
    const float p = 1.618034f;
    static const float iv[12][3] = { {-1,0,0},{1,0,0},{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,-1},{0,0,1},{0,0,1} };
    (void)iv;
    float base[12][3] = { {-1, p, 0}, {1, p, 0}, {-1, -p, 0}, {1, -p, 0}, {0, -1, p}, {0, 1, p},
                          {0, -1, -p}, {0, 1, -p}, {p, 0, -1}, {p, 0, 1}, {-p, 0, -1}, {-p, 0, 1} };
    static const uint8_t bf[20][3] = { {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
                                       {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1} };
    int nv = 12, nf = 20;
    for(int i = 0; i < 12; i++) {
        float l = sqrtf(base[i][0] * base[i][0] + base[i][1] * base[i][1] + base[i][2] * base[i][2]);
        for(int k = 0; k < 3; k++) vf[i][k] = base[i][k] / l;
    }
    memcpy(f, bf, sizeof(bf));
    /* level-0 links (for the inner icosahedron) */
    ico0_ne = 0;
    for(int i = 0; i < 20; i++)
        for(int k = 0; k < 3; k++) {
            int a = bf[i][k], b = bf[i][(k + 1) % 3], dup = 0;
            for(int e = 0; e < ico0_ne; e++) if((ico0_e[e][0] == a && ico0_e[e][1] == b) || (ico0_e[e][0] == b && ico0_e[e][1] == a)) dup = 1;
            if(!dup && ico0_ne < 30) { ico0_e[ico0_ne][0] = a; ico0_e[ico0_ne][1] = b; ico0_ne++; }
        }
    for(int lvl = 0; lvl < 2; lvl++) {
        int ng = 0;
        for(int i = 0; i < nf; i++) {
            int a = f[i][0], b = f[i][1], c = f[i][2];
            int ab = add_mid(vf, &nv, a, b), bc = add_mid(vf, &nv, b, c), ca = add_mid(vf, &nv, c, a);
            uint8_t t[4][3] = { {a, ab, ca}, {b, bc, ab}, {c, ca, bc}, {ab, bc, ca} };
            memcpy(g[ng], t, sizeof(t)); ng += 4;
        }
        memcpy(f, g, ng * 3); nf = ng;
    }
    ico_nv = nv;
    ico_ne = 0;
    memset(ico_deg, 0, sizeof(ico_deg));
    for(int i = 0; i < nf; i++)
        for(int k = 0; k < 3; k++) {
            int a = f[i][k], b = f[i][(k + 1) % 3], dup = 0;
            for(int e = 0; e < ico_ne; e++) if((ico_e[e][0] == a && ico_e[e][1] == b) || (ico_e[e][0] == b && ico_e[e][1] == a)) { dup = 1; break; }
            if(dup || ico_ne >= ICO_MAXE) continue;
            ico_e[ico_ne][0] = a; ico_e[ico_ne][1] = b; ico_ne++;
            if(ico_deg[a] < 6) ico_adj[a][ico_deg[a]++] = b;
            if(ico_deg[b] < 6) ico_adj[b][ico_deg[b]++] = a;
        }
    for(int i = 0; i < nv; i++) { ico_v[i].x = (int32_t)(vf[i][0] * 4096); ico_v[i].y = (int32_t)(vf[i][1] * 4096); ico_v[i].z = (int32_t)(vf[i][2] * 4096); }
}

/* stars */
#define NSTARS 360
static v3_t stars[NSTARS];

/* tunnel / waves look-up tables, (2W x 2H) around a centre that moves */
static uint32_t *tun;                /* bits 0-7 angle, 8-15 depth, 16-19 shade */
static uint8_t *dist8;               /* distance, 1/8 px wraps every 32 px */
static int LW, LH;
static uint8_t tex_a[65536], tex_b[65536], envmap[65536], shade_t[16][256];
static uint8_t hmap[65536], cmap[65536];

/* particles */
#define NP 2600
#define NFORM 5
static v3_t *form;                   /* NFORM * NP */

static int collect_n;
static void scenes_collect(int x0, int y0, int x1, int y1, void *ud);

static void build_tables(void)
{
    LW = 2 * W; LH = 2 * H;
    tun = malloc(LW * LH * 4);
    dist8 = malloc(LW * LH);
    int cx = W, cy = H;
    for(int y = 0; y < H + 1 && y < LH - cy; y++)
        for(int x = 0; x < W + 1 && x < LW - cx; x++) {
            int d16 = isqrt((uint32_t)((x * 2 + 1) * (x * 2 + 1) + (y * 2 + 1) * (y * 2 + 1)) * 64);   /* 1/8 px... */
            int d = d16 >> 1;                      /* distance in 1/8 px of the half-pixel centre */
            int depth = (98304 * W / 320) / (d + 4);       /* 32 * 256 / distance in px */
            int sh = d * 16 / (W * 8 / 2 + 1); if(sh > 15) sh = 15;
            int a = iatan2(y * 2 + 1, x * 2 + 1);   /* first quadrant, 0..1023 */
            /* mirror to the 4 quadrants */
            int qa[4] = { a, 2048 - a, 2048 + a, 4096 - a };
            int qx[4] = { cx + x, cx - 1 - x, cx - 1 - x, cx + x }, qy[4] = { cy + y, cy + y, cy - 1 - y, cy - 1 - y };
            for(int q = 0; q < 4; q++) {
                if(qx[q] < 0 || qx[q] >= LW || qy[q] < 0 || qy[q] >= LH) continue;
                int i = qy[q] * LW + qx[q];
                tun[i] = ((qa[q] >> 4) & 255) | ((depth & 255) << 8) | (sh << 16);
                dist8[i] = (uint8_t)d;
            }
        }
    /* fill the borders the mirroring missed (odd sizes) */
    for(int y = 0; y < LH; y++) for(int x = 0; x < LW; x++) {
        int i = y * LW + x;
        if(x >= 2 * W - 1 || y >= 2 * H - 1) { tun[i] = tun[(y < LH - 1 ? y : LH - 2) * LW + (x < LW - 1 ? x : LW - 2)]; }
    }

    /* tunnel textures: a circuit grid with nodes, and hexagon-ish cells */
    for(int v = 0; v < 256; v++)
        for(int u = 0; u < 256; u++) {
            int c = 18 + (((u * 7) ^ (v * 13)) & 15);
            if((u & 31) < 2 || (v & 31) < 2) c = 150;
            if((u & 31) < 1 || (v & 31) < 1) c = 210;
            int du = (u & 31) - 16, dv = (v & 31) - 16, r = du * du + dv * dv;
            if(r < 20) c = 255; else if(r < 36) c = 120;
            if(((u >> 5) + (v >> 5)) & 1) { if(((u + v) & 15) == 0) c = 180; }
            tex_a[v * 256 + u] = (uint8_t)c;
            int hx = (u + ((v >> 4) & 1) * 8) & 15, hy = v & 15;
            int e = abs(hx - 8) + abs(hy - 8) / 2;
            int d = e > 7 ? 230 : e > 6 ? 140 : 30 + ((u ^ v) & 31);
            tex_b[v * 256 + u] = (uint8_t)d;
        }
    for(int s = 0; s < 16; s++)
        for(int c = 0; c < 256; c++) shade_t[s][c] = (uint8_t)(c * (s + 1) * (s + 1) / 256);

    /* chrome environment map: sky, horizon line, ground, sun highlight */
    for(int v = 0; v < 256; v++)
        for(int u = 0; u < 256; u++) {
            int dx = u - 128, dy = v - 128, r2 = dx * dx + dy * dy;
            int c;
            if(r2 > 127 * 127) c = 120;
            else {
                int ny = dy;
                if(ny < -6) c = 150 + (-ny) * 80 / 128;          /* sky, brighter up */
                else if(ny < 2) c = 250;                           /* horizon */
                else c = 100 + (128 - ny) * 40 / 128;              /* ground */
                int hx = u - 90, hy = v - 80, h2 = hx * hx + hy * hy;
                if(h2 < 900) c += (900 - h2) * 100 / 900;
                c = c * (16384 - r2) / 16384 + 96 * r2 / 16384;
            }
            envmap[v * 256 + u] = (uint8_t)CLAMP(c, 96, 255);
        }

    /* voxel landscape: value noise octaves */
    static uint8_t lat[65536];
    for(int i = 0; i < 65536; i++) lat[i] = rnd() & 255;
    for(int y = 0; y < 256; y++)
        for(int x = 0; x < 256; x++) {
            int h = 0, amp = 128;
            for(int sc = 64; sc >= 8; sc >>= 1, amp >>= 1) {
                int x0 = x / sc, y0 = y / sc, fx = (x % sc) * 256 / sc, fy = (y % sc) * 256 / sc;
                fx = ease(fx); fy = ease(fy);
                int s = 256 / sc;
                int a = lat[((y0 % s) * 37 + (x0 % s) * 101 + sc) & 65535], b = lat[((y0 % s) * 37 + ((x0 + 1) % s) * 101 + sc) & 65535];
                int c = lat[(((y0 + 1) % s) * 37 + (x0 % s) * 101 + sc) & 65535], d = lat[(((y0 + 1) % s) * 37 + ((x0 + 1) % s) * 101 + sc) & 65535];
                int top = a + ((b - a) * fx >> 8), bot = c + ((d - c) * fx >> 8);
                h += (top + ((bot - top) * fy >> 8)) * amp >> 8;
            }
            /* a valley along x = 128 for the camera */
            int vd = abs(x - 128);
            h = h - 30;
            if(vd < 48) h = h * vd / 48;
            hmap[y * 256 + x] = (uint8_t)CLAMP(h, 0, 255);
        }
    for(int y = 0; y < 256; y++)
        for(int x = 0; x < 256; x++) {
            int h = hmap[y * 256 + x], hl = hmap[y * 256 + ((x + 1) & 255)];
            int s = CLAMP(32 + (h - hl) * 3 + h / 8, 4, 63);
            int c = 64 + s;                                   /* terrain ramp 64..127 */
            if((x & 15) == 0 || (y & 15) == 0) c = 128 + 40 + h / 12;   /* neon grid 128..191 */
            cmap[y * 256 + x] = (uint8_t)c;
        }

    /* particle formations */
    form = malloc(sizeof(v3_t) * NFORM * NP);
    for(int i = 0; i < NP; i++) {
        /* 0: Fibonacci sphere */
        int z = 4096 - (2 * i + 1) * 4096 / NP;
        int r = isqrt((uint32_t)(4096 * 4096 - z * z));
        int a = (i * 2577) & 4095;                       /* golden angle */
        form[i] = (v3_t){ r * ICOS(a) >> 14, z, r * ISIN(a) >> 14 };
        /* 1: double helix */
        int s = i * 4096 * 3 / NP, side = i & 1, h = (i >> 1) * 8192 * 2 / NP - 8192 / 1 + 0;
        (void)s;
        int ang = (i >> 1) * 4096 * 4 / (NP / 2) + side * 2048;
        int rad = 1800 + ((i % 7 == 0) ? -900 : 0);
        form[NP + i] = (v3_t){ rad * ICOS(ang) >> 14, h / 2, rad * ISIN(ang) >> 14 };
        if(i % 7 == 0) form[NP + i].x = form[NP + i].x * ((i / 7) % 9 - 4) / 4;   /* rungs */
        /* 2: galaxy */
        int arm = i % 3, t = (i / 3) * 4096 / (NP / 3);
        int gr = 300 + t * 3600 / 4096;
        int ga = arm * 1365 + t * 3 / 2 + (int)(rnd() % 200) - 100;
        form[2 * NP + i] = (v3_t){ gr * ICOS(ga) >> 14, (int)(rnd() % 300) - 150, gr * ISIN(ga) >> 14 };
        /* 3: cube lattice surface */
        int f = i % 6, u = (int)(rnd() % 4096) - 2048, w = (int)(rnd() % 4096) - 2048;
        u = (u / 512) * 512 + ((i / 6) % 2) * 0; (void)u;
        int uu = ((i / 6) % 13) * 4096 / 12 - 2048, ww = ((i / 78) % 13) * 4096 / 12 - 2048;
        if(i / 78 >= 13) { uu = (int)(rnd() % 4096) - 2048; ww = (w / 1024) * 1024; }
        v3_t c3 = f == 0 ? (v3_t){ uu, ww, 2048 } : f == 1 ? (v3_t){ uu, ww, -2048 } : f == 2 ? (v3_t){ 2048, uu, ww } :
                  f == 3 ? (v3_t){ -2048, uu, ww } : f == 4 ? (v3_t){ uu, 2048, ww } : (v3_t){ uu, -2048, ww };
        form[3 * NP + i] = c3;
    }
    /* 4: text, points along the strokes */
    {
        static int segs[200][4];
        collect_n = 0;
        text_segments("TOMTOM ONE", scenes_collect, segs);
        int ns = collect_n;
        int total = 0;
        for(int k = 0; k < ns; k++) total += isqrt((uint32_t)((segs[k][2] - segs[k][0]) * (segs[k][2] - segs[k][0]) + (segs[k][3] - segs[k][1]) * (segs[k][3] - segs[k][1])));
        int tw = text_width("TOMTOM ONE") * 16;
        for(int i = 0; i < NP; i++) {
            int pos = (int)((int64_t)i * total / NP), k = 0, len = 0;
            for(k = 0; k < ns; k++) {
                len = isqrt((uint32_t)((segs[k][2] - segs[k][0]) * (segs[k][2] - segs[k][0]) + (segs[k][3] - segs[k][1]) * (segs[k][3] - segs[k][1])));
                if(pos < len) break;
                pos -= len;
            }
            if(k >= ns) k = ns - 1;
            int x = len ? segs[k][0] + (segs[k][2] - segs[k][0]) * pos / len : segs[k][0];
            int y = len ? segs[k][1] + (segs[k][3] - segs[k][1]) * pos / len : segs[k][1];
            /* 1 unit of the font = 1/16; text width tw -> 4 world units */
            form[4 * NP + i] = (v3_t){ (x - tw / 2) * 6000 / tw, -(y - 48) * 6000 / tw, (int)(rnd() % 200) - 100 };
        }
    }
}

static void scenes_collect(int x0, int y0, int x1, int y1, void *ud)
{
    int (*s)[4] = ud;
    if(collect_n < 199) { s[collect_n][0] = x0; s[collect_n][1] = y0; s[collect_n][2] = x1; s[collect_n][3] = y1; collect_n++; s[collect_n][0] = s[collect_n][1] = s[collect_n][2] = s[collect_n][3] = 0; }
}

/* ============================================================= helpers */

static void draw_stars(int speed, int bright, mat_t *m)
{
    for(int i = 0; i < NSTARS; i++) {
        v3_t *s = &stars[i];
        s->z -= speed;
        while(s->z < 512) s->z += 16384;
        v3_t p = m ? xform(m, *s) : *s;
        int x, y;
        if(!project(p, &x, &y)) continue;
        int v = bright * (16384 - p.z) >> 14;
        if(v <= 0) continue;
        if(p.z < 4000) blob(x, y, 1, v); else plot_add(x >> 4, y >> 4, v);
    }
}

static void tunnel_draw(const uint8_t *tex, int cx, int cy, int uo, int vo, int shade_max)
{
    /* window of the LUT so that the tunnel centre lands on (cx, cy) */
    int ox = CLAMP(W - cx, 0, LW - W), oy = CLAMP(H - cy, 0, LH - H);
    uint32_t add = ((uint32_t)(vo & 255) << 8) | (uo & 255);
    for(int y = 0; y < H; y++) {
        const uint32_t *l = tun + (oy + y) * LW + ox;
        uint8_t *d = rows[y];
        for(int x = 0; x < W; x += 2) {
            uint32_t a = l[x], b = l[x + 1];
            uint32_t ia = (((a & 0xFF00) + (add & 0xFF00)) & 0xFF00) | ((a + add) & 0xFF);
            uint32_t ib = (((b & 0xFF00) + (add & 0xFF00)) & 0xFF00) | ((b + add) & 0xFF);
            int sa = a >> 16, sb = b >> 16;
            if(sa > shade_max) sa = shade_max;
            if(sb > shade_max) sb = shade_max;
            d[x] = shade_t[sa][tex[ia]];
            d[x + 1] = shade_t[sb][tex[ib]];
        }
    }
}

typedef struct { int x, y, size, v, thick, ax, ay, az, z; mat_t m; } t3d_t;
static void t3d_cb(int x0, int y0, int x1, int y1, void *ud)
{
    t3d_t *t = ud;
    v3_t a = { (x0 - t->x) * t->size >> 4, -(y0 - t->y) * t->size >> 4, 0 };
    v3_t b = { (x1 - t->x) * t->size >> 4, -(y1 - t->y) * t->size >> 4, 0 };
    a = xform(&t->m, a); b = xform(&t->m, b);
    a.z += t->z; b.z += t->z;
    int sx0, sy0, sx1, sy1;
    if(!project(a, &sx0, &sy0) || !project(b, &sx1, &sy1)) return;
    if(sx0 == sx1 && sy0 == sy1) sx1 += 8;
    if(t->thick) line_thick(sx0, sy0, sx1, sy1, t->v); else line_add(sx0, sy0, sx1, sy1, t->v);
}

/* text centred in 3D: width in world units (Q12), rotated, at depth z */
static void text3d(const char *s, int width, int ax, int ay, int az, int z, int v, int thick)
{
    t3d_t t;
    int tw = text_width(s) * 16;
    if(!tw) return;
    t.x = tw / 2; t.y = 48; t.size = width * 16 / tw; t.v = v; t.thick = thick; t.z = z;
    mat_rot(&t.m, ax, ay, az);
    text_segments(s, t3d_cb, &t);
}

/* ============================================================== scenes */

static int flash;                /* white added to the palette */
static int bright = 256;

/* ---- 0: intro --------------------------------------------------- */
static int intro_n;
static int16_t (*intro_pts)[2];

static void intro_build(void)
{
    static int segs[200][4];
    collect_n = 0;
    text_segments("MAILLAGE", scenes_collect, segs);
    int ns = collect_n, total = 0;
    for(int k = 0; k < ns; k++) total += isqrt((uint32_t)((segs[k][2] - segs[k][0]) * (segs[k][2] - segs[k][0]) + (segs[k][3] - segs[k][1]) * (segs[k][3] - segs[k][1])));
    intro_n = 1400;
    intro_pts = malloc(sizeof(*intro_pts) * intro_n);
    int tw = text_width("MAILLAGE") * 16;
    for(int i = 0; i < intro_n; i++) {
        int pos = (int)((int64_t)i * total / intro_n), k, len = 0;
        for(k = 0; k < ns; k++) {
            len = isqrt((uint32_t)((segs[k][2] - segs[k][0]) * (segs[k][2] - segs[k][0]) + (segs[k][3] - segs[k][1]) * (segs[k][3] - segs[k][1])));
            if(pos < len) break;
            pos -= len;
        }
        if(k >= ns) k = ns - 1;
        int x = len ? segs[k][0] + (segs[k][2] - segs[k][0]) * pos / len : segs[k][0];
        int y = len ? segs[k][1] + (segs[k][3] - segs[k][1]) * pos / len : segs[k][1];
        intro_pts[i][0] = (int16_t)((x - tw / 2) * 6000 / tw);          /* 0.85 of the screen at z = 7000 */
        intro_pts[i][1] = (int16_t)(-(y - 48) * 6000 / tw);
    }
}

static void sc_intro(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x28081a40, 0x700f50a0, 0xb020c0ff, 0xe0a0f0ff, 0xffffffff };
    pal_keys(pal, 6);
    int t = TL;
    if(t >= 26880) zoom_feedback(65536 - 1800 - (t - 26880) / 4, W / 2, H / 2, 2);
    else clear(0);
    bright = CLAMP(t * 256 / 3000, 0, 256);
    mat_t m; mat_rot(&m, 0, 0, t / 40);
    draw_stars(40 + t / 300, 120, &m);

    /* "TT-MESH-UI" then "PRÉSENTE" / "PRESENTS" */
    int a = 0;
    if(t > 1500 && t < 7500) a = t < 3000 ? (t - 1500) * 220 / 1500 : t > 6000 ? (7500 - t) * 220 / 1500 : 220;
    if(a > 0) text3d("TT-MESH-UI", 4200, 0, (t - 4500) / 30, 0, 6000, a, 1);
    a = 0;
    if(t > 8000 && t < 14500) a = t < 9500 ? (t - 8000) * 220 / 1500 : t > 13000 ? (14500 - t) * 220 / 1500 : 220;
    if(a > 0) text3d(demo_en ? "PRESENTS" : "PRÉSENTE", 3400, (t - 11000) / 40, 0, 0, 6000, a, 1);

    /* the title converges from a cloud of nodes */
    if(t > 15360) {
        int k = ease((t - 15360) * 256 / 7680);            /* 4 bars */
        int spin = (256 - k) * 6;
        mat_t r; mat_rot(&r, spin, spin * 2, 0);
        rnd_seed(1234);
        int z = 7000 - (t > 26880 ? (t - 26880) * 3 / 4 : 0);
        for(int i = 0; i < intro_n; i++) {
            int sx = (int)(rnd() % 16384) - 8192, sy = (int)(rnd() % 16384) - 8192, sz = (int)(rnd() % 16384) - 8192;
            v3_t p = { sx + ((intro_pts[i][0] - sx) * k >> 8), sy + ((intro_pts[i][1] - sy) * k >> 8), sz + ((0 - sz) * k >> 8) };
            p = xform(&r, p); p.z += z;
            int x, y;
            if(!project(p, &x, &y)) continue;
            int v = 60 + k * 120 / 256 + ((i * 37 + t / 20) % 64 == 0 ? 90 : 0);
            if(k > 250 && ((i * 13 + t / 60) & 31) == 0) blob(x, y, 2, 200); else blob(x, y, 1, v);
        }
    }
}

/* ---- 1: the mesh sphere ----------------------------------------- */
#define NPKT 40
static struct { int a, b, p, sp; } pkt[NPKT];

static void pkt_init(void)
{
    for(int i = 0; i < NPKT; i++) {
        pkt[i].a = rnd() % ico_nv;
        pkt[i].b = ico_adj[pkt[i].a][rnd() % (ico_deg[pkt[i].a] ? ico_deg[pkt[i].a] : 1)];
        pkt[i].p = rnd() & 255; pkt[i].sp = 6 + rnd() % 10;
    }
}

static void pkt_step(int dt)
{
    for(int i = 0; i < NPKT; i++) {
        pkt[i].p += pkt[i].sp * dt / 16;
        while(pkt[i].p >= 256) {
            pkt[i].p -= 256;
            int n = pkt[i].b, prev = pkt[i].a;
            int d = ico_deg[n] ? ico_deg[n] : 1, nb = ico_adj[n][rnd() % d];
            if(nb == prev && d > 1) nb = ico_adj[n][(rnd() % (d - 1) + 1 + 0) % d];
            pkt[i].a = n; pkt[i].b = nb;
        }
    }
}

static void mesh_draw(int ax, int ay, int az, int radius, int zc, int ox, int oy, int warp, int lv, int with_pkt)
{
    static int sx[ICO_MAXV], sy[ICO_MAXV], sz[ICO_MAXV];
    mat_t m; mat_rot(&m, ax, ay, az);
    for(int i = 0; i < ico_nv; i++) {
        v3_t p = ico_v[i];
        int r = radius;
        if(warp) r += ((radius >> 4) * ((ISIN(p.y * 3 / 4 + T / 2) + ISIN(p.x * 3 / 4 - T / 3)) >> 4) * warp) >> 18;
        p.x = p.x * r >> 12; p.y = p.y * r >> 12; p.z = p.z * r >> 12;
        p = xform(&m, p);
        p.x += ox; p.y += oy; p.z += zc;
        sz[i] = p.z;
        if(!project(p, &sx[i], &sy[i])) sz[i] = -1;
    }
    for(int e = 0; e < ico_ne; e++) {
        int a = ico_e[e][0], b = ico_e[e][1];
        if(sz[a] < 0 || sz[b] < 0) continue;
        int depth = (sz[a] + sz[b]) / 2 - zc;          /* -radius..radius */
        int v = lv - (depth * lv / (2 * radius + 1)) - lv / 3;
        if(v > 4) line_add(sx[a], sy[a], sx[b], sy[b], v);
    }
    for(int i = 0; i < ico_nv; i++) {
        if(sz[i] < 0) continue;
        int front = sz[i] < zc;
        blob(sx[i], sy[i], front ? 2 : 1, front ? 110 + kick_env / 3 : 40);
    }
    if(with_pkt)
        for(int i = 0; i < NPKT; i++) {
            int a = pkt[i].a, b = pkt[i].b;
            if(sz[a] < 0 || sz[b] < 0) continue;
            int x = sx[a] + ((sx[b] - sx[a]) * pkt[i].p >> 8), y = sy[a] + ((sy[b] - sy[a]) * pkt[i].p >> 8);
            int front = sz[a] + sz[b] < 2 * zc;
            blob(x, y, front ? 4 : 2, front ? 255 : 90);
            line_add(sx[a], sy[a], x, y, front ? 90 : 30);
        }
}

static void sc_mesh(int dt)
{
    static const uint32_t pal[] = { 0x00000000, 0x28001a2a, 0x6e0090b0, 0xaa40f0d0, 0xd8ff60c0, 0xffffffff };
    pal_keys(pal, 6);
    int t = TL;
    zoom_feedback(65536 - 1400 - kick_env * 5, W / 2, H / 2, 2);
    pkt_step(dt);
    int R = 4096 + (kick_env * 400 >> 8);
    int warp = sp.bar >= 8 ? CLAMP((t - 8 * SONG_BAR_MS) / 20, 0, 256) : 0;
    int zc = 15000 - ease(t * 256 / 15360) * 3500 / 256;
    mesh_draw(t / 9, t / 6, t / 23, R, zc, 0, 0, warp, 150, 1);
    if(sp.bar >= 8) {
        /* inner icosahedron, counter-rotating */
        mat_t m; mat_rot(&m, -t / 5, -t / 7, t / 11);
        int r2 = 1700 + (kick_env * 300 >> 8);
        int px[12], py[12];
        for(int i = 0; i < 12; i++) {
            v3_t p = { ico_v[i].x * r2 >> 12, ico_v[i].y * r2 >> 12, ico_v[i].z * r2 >> 12 };
            p = xform(&m, p); p.z += zc;
            project(p, &px[i], &py[i]);
        }
        for(int e = 0; e < ico0_ne; e++) line_thick(px[ico0_e[e][0]], py[ico0_e[e][0]], px[ico0_e[e][1]], py[ico0_e[e][1]], 160);
    }
}

/* ---- 2: tunnel --------------------------------------------------- */
static void sc_tunnel(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x30200040, 0x6e8000a0, 0xaaff3080, 0xdcffa040, 0xffffffd0 };
    pal_keys(pal, 6);
    int t = TL;
    int second = sp.bar >= 8;
    int speed = second ? 3 : 2;
    int cx = W / 2 + (ISIN(t / 5) * (W / 5) >> 14), cy = H / 2 + (ICOS(t / 7) * (H / 5) >> 14);
    int uo = (t / 25) + (ISIN(t / 9) >> 9);
    int vo = t * speed / 12;
    tunnel_draw(second ? tex_b : tex_a, cx, cy, uo, vo, 15);
    /* light at the end of the tunnel */
    blob(cx * 16, cy * 16, 12, 160 + kick_env / 4);
    blob(cx * 16, cy * 16, 6, 255);
    if(sp.snare) flash = flash > snare_env / 5 ? flash : snare_env / 5;
}

/* ---- 3: chrome knots --------------------------------------------- */
#define KU 80
#define KV 10
static v3_t kpos[KU * KV];
static v3_t knrm[KU * KV];

static v3_t knot_pt(int s, int p, int q, int torus)   /* s: 0..4095 one loop; Q12 */
{
    if(torus) return (v3_t){ ICOS(s) * 4900 >> 14, ISIN(s) * 4900 >> 14, 0 };
    int r = (ICOS(q * s) >> 2) + 8192;                  /* cos(q s) + 2, Q12 */
    return (v3_t){ (r * ICOS(p * s) >> 14) * 3 / 8, (r * ISIN(p * s) >> 14) * 3 / 8, (-ISIN(q * s) >> 2) * 3 / 8 };
}

static v3_t knot_mix(int s, int sh0, int sh1, int k)
{
    static const int8_t P[4] = { 2, 2, 3, 1 }, Q[4] = { 3, 5, 4, 0 };
    v3_t a = knot_pt(s, P[sh0], Q[sh0], sh0 == 3), b = knot_pt(s, P[sh1], Q[sh1], sh1 == 3);
    return (v3_t){ a.x + ((b.x - a.x) * k >> 8), a.y + ((b.y - a.y) * k >> 8), a.z + ((b.z - a.z) * k >> 8) };
}

static void normalize(v3_t *v, int len)
{
    int64_t l2 = (int64_t)v->x * v->x + (int64_t)v->y * v->y + (int64_t)v->z * v->z;
    int sh = 0;
    while(l2 >= (1LL << 32)) { l2 >>= 2; sh++; }
    int l = isqrt((uint32_t)l2) << sh;
    if(!l) { v->x = len; v->y = v->z = 0; return; }
    int32_t k = (int32_t)(((int64_t)len << 16) / l);      /* one division, then multiplies */
    v->x = (int32_t)(((int64_t)v->x * k) >> 16); v->y = (int32_t)(((int64_t)v->y * k) >> 16); v->z = (int32_t)(((int64_t)v->z * k) >> 16);
}

static void sc_objects(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x30101030, 0x5f281850, 0x60200c00, 0x90703008, 0xc0e09020, 0xe8fff0a0, 0xffffffff };
    pal_keys(pal, 8);
    int t = TL;
    /* background: slow rays from the LUT, dim */
    {
        int ox = W / 2, oy = H / 2;
        int rot = t / 12;
        for(int y = 0; y < H; y++) {
            const uint32_t *l = tun + (oy + y) * LW + ox;
            uint8_t *d = rows[y];
            for(int x = 0; x < W; x++) {
                uint32_t a = l[x];
                int ang = (a + rot) & 255, sh = a >> 16;
                d[x] = (uint8_t)(((ang & 16) ? 14 : 8) + sh * 3 / 2);
            }
        }
    }
    /* shape morph: trefoil -> (2,5) -> (3,4) -> torus */
    int seg = sp.bar / 4, k = ease((sp.bar_ms + (sp.bar % 4) * SONG_BAR_MS - 2 * SONG_BAR_MS) * 256 / (2 * SONG_BAR_MS));
    int sh0 = seg, sh1 = seg < 3 ? seg + 1 : 3;
    if(sp.bar % 4 < 2) k = 0;
    int tube = 620 + (sh0 == 3 ? 500 * k / 256 : 0) + (kick_env * 120 >> 8);
    for(int i = 0; i < KU; i++) {
        int s = i * 4096 / KU;
        v3_t c = knot_mix(s, sh0, sh1, k);
        v3_t c1 = knot_mix(s + 16, sh0, sh1, k), c0 = knot_mix(s - 16, sh0, sh1, k);
        v3_t tg = { c1.x - c0.x, c1.y - c0.y, c1.z - c0.z };
        v3_t up = c; if(!up.x && !up.y && !up.z) up.z = 4096;
        /* n = normalize(tg x up), b = tg x n */
        v3_t n = { (int32_t)(((int64_t)tg.y * up.z - (int64_t)tg.z * up.y) >> 12), (int32_t)(((int64_t)tg.z * up.x - (int64_t)tg.x * up.z) >> 12),
                   (int32_t)(((int64_t)tg.x * up.y - (int64_t)tg.y * up.x) >> 12) };
        normalize(&n, 4096); normalize(&tg, 4096);
        v3_t b = { (tg.y * n.z - tg.z * n.y) >> 12, (tg.z * n.x - tg.x * n.z) >> 12, (tg.x * n.y - tg.y * n.x) >> 12 };
        for(int j = 0; j < KV; j++) {
            int a = j * 4096 / KV + (sh0 == 3 ? s * 2 : 0);
            int ca = ICOS(a), sa = ISIN(a);
            v3_t nn = { (n.x * ca + b.x * sa) >> 14, (n.y * ca + b.y * sa) >> 14, (n.z * ca + b.z * sa) >> 14 };
            int idx = i * KV + j;
            kpos[idx] = (v3_t){ c.x + (nn.x * tube >> 12), c.y + (nn.y * tube >> 12), c.z + (nn.z * tube >> 12) };
            knrm[idx] = nn;
        }
    }
    mat_t m; mat_rot(&m, t / 7, t / 11, t / 17);
    static vtx_t vt[KU * KV];
    static int vz[KU * KV];
    int zc = 13500 - (kick_env * 500 >> 8);
    for(int i = 0; i < KU * KV; i++) {
        v3_t p = xform(&m, kpos[i]);
        p.z += zc;
        vz[i] = p.z;
        if(!project(p, &vt[i].x, &vt[i].y)) vz[i] = -1;
    }
    for(int i = 0; i < KU * KV; i++) {
        v3_t nn = xform(&m, knrm[i]);              /* unit normal, rotated -> environment map */
        vt[i].u = (128 + (nn.x * 120 >> 12)) << 16;
        vt[i].v = (128 - (nn.y * 120 >> 12)) << 16;
    }
    /* painter's sort of the quads, back to front */
    static uint16_t order[KU * KV], cnt[256 + 1];
    static uint8_t key[KU * KV];
    int zmin = zc - 6000, zr = 12000;
    memset(cnt, 0, sizeof(cnt));
    for(int i = 0; i < KU; i++)
        for(int j = 0; j < KV; j++) {
            int a = i * KV + j, b = ((i + 1) % KU) * KV + j, c = ((i + 1) % KU) * KV + (j + 1) % KV, d = i * KV + (j + 1) % KV;
            int z = (vz[a] + vz[b] + vz[c] + vz[d]) / 4;
            int kz = 255 - CLAMP((z - zmin) * 256 / zr, 0, 255);
            key[a] = (uint8_t)kz; cnt[kz + 1]++;
        }
    for(int i = 1; i <= 256; i++) cnt[i] += cnt[i - 1];
    for(int q = 0; q < KU * KV; q++) order[cnt[key[q]]++] = (uint16_t)q;
    for(int o = 0; o < KU * KV; o++) {
        int q = order[o], i = q / KV, j = q % KV;
        int a = q, b = ((i + 1) % KU) * KV + j, c = ((i + 1) % KU) * KV + (j + 1) % KV, d = i * KV + (j + 1) % KV;
        if(vz[a] < 0 || vz[b] < 0 || vz[c] < 0 || vz[d] < 0) continue;
        int64_t cr = (int64_t)(vt[b].x - vt[a].x) * (vt[d].y - vt[a].y) - (int64_t)(vt[d].x - vt[a].x) * (vt[b].y - vt[a].y);
        int64_t cr2 = (int64_t)(vt[c].x - vt[b].x) * (vt[d].y - vt[b].y) - (int64_t)(vt[d].x - vt[b].x) * (vt[c].y - vt[b].y);
        if(cr > 0 && cr2 > 0) continue;            /* back face */
        tri(&vt[a], &vt[b], &vt[c], TRI_TEX, 0, envmap);
        tri(&vt[a], &vt[c], &vt[d], TRI_TEX, 0, envmap);
    }
    if(sp.snare) flash = snare_env / 8;
}

/* ---- 4: radio waves (breakdown) ---------------------------------- */
static const char *scroll_fr =
    "BIENVENUE DANS MAILLAGE ...   UNE DEMO POUR TOMTOM ONE, EN C ET SANS FPU ...   "
    "TOUT EST CALCULE EN DIRECT, MEME LA MUSIQUE ...   BONNE ECOUTE !";
static const char *scroll_en =
    "WELCOME TO MAILLAGE ...   A DEMO FOR THE TOMTOM ONE, IN C AND WITHOUT FPU ...   "
    "EVERYTHING IS COMPUTED LIVE, EVEN THE MUSIC ...   ENJOY !";
#define scroll_txt (demo_en ? scroll_en : scroll_fr)

static void sc_waves(void)
{
    int t = TL;
    /* slowly cycling pastel palette */
    uint32_t pal[6];
    int hue = t / 60;
    for(int i = 0; i < 5; i++) {
        int a = hue + i * 700;
        int r = 90 + (ISIN(a) * 80 >> 14), g = 90 + (ISIN(a + 1365) * 80 >> 14), b = 140 + (ISIN(a + 2730) * 100 >> 14);
        int lvl = i * 50;
        r = r * lvl / 200; g = g * lvl / 200; b = b * lvl / 200;
        pal[i] = ((uint32_t)(i * 48) << 24) | (CLAMP(r, 0, 255) << 16) | (CLAMP(g, 0, 255) << 8) | CLAMP(b, 0, 255);
    }
    pal[5] = 0xffffffff;
    pal_keys(pal, 6);
    bright = CLAMP(t * 256 / 1500, 0, 256);
    static uint8_t wv[256];
    static int wv_ok;
    if(!wv_ok) { for(int i = 0; i < 256; i++) wv[i] = (uint8_t)(36 + (ISIN(i * 16) * 36 >> 14)); wv_ok = 1; }
    int ex[3], ey[3];
    for(int k = 0; k < 3; k++) {
        ex[k] = W / 2 + (ISIN(t / (13 + k * 5) + k * 1365) * (W * 2 / 5) >> 14);
        ey[k] = H / 2 + (ICOS(t / (17 + k * 3) + k * 900) * (H * 2 / 5) >> 14);
    }
    const uint8_t *l[3];
    int ph = t / 6;
    for(int y = 0; y < H; y++) {
        for(int k = 0; k < 3; k++) l[k] = dist8 + (CLAMP(H - ey[k], 0, H) + y) * LW + CLAMP(W - ex[k], 0, W);
        uint8_t *d = rows[y];
        for(int x = 0; x < W; x++)
            d[x] = (uint8_t)(wv[(l[0][x] - ph) & 255] + wv[(l[1][x] - ph) & 255] + wv[(l[2][x] - ph) & 255]);
    }
    for(int k = 0; k < 3; k++) { blob(ex[k] * 16, ey[k] * 16, 8, 120); blob(ex[k] * 16, ey[k] * 16, 3, 255); }
    /* scroller */
    int size = H * 16 / 70;                                  /* 1/16 px per font unit */
    int cw = 6 * size;                                       /* char width, 1/16 px */
    int len = text_width(scroll_txt) * size;
    int x0 = W * 16 - (int)((int64_t)t * (len + W * 16) / (SONG_SECT_MS - 1000));   /* the whole text in the section */
    /* draw char by char with a wave */
    const char *s = scroll_txt;
    char one[4];
    int i = 0;
    while(*s) {
        const char *st = s;
        int n = 1;
        if((unsigned char)*s >= 0x80) while(((unsigned char)s[n] & 0xC0) == 0x80) n++;
        memcpy(one, st, n); one[n] = 0; s += n;
        int x = x0 + i * cw;
        i++;
        if(x < -cw || x > W * 16) continue;
        int y = (H - H / 6) * 16 + (ISIN(x / 3 + t / 2) * (H / 14) >> 10) - 3 * size;
        text_draw(one, x, y, size, 230, 1);
    }
}

/* ---- 5: voxel landscape ------------------------------------------ */
static void sc_voxel(void)
{
    static const uint32_t pal[] = { 0x00080018, 0x28200840, 0x3fff3080,           /* sky 0..63 */
                                    0x40080410, 0x60401060, 0x7fd050d0,           /* terrain 64..127 */
                                    0x80100830, 0x9a2060a0, 0xbf40ffff,           /* grid 128..191 */
                                    0xc0ff2060, 0xe0ff8040, 0xffffff80 };          /* sun 192..255 */
    pal_keys(pal, 12);
    int t = TL;
    int horizon = H * 2 / 5 - (ISIN(t / 9) * H / 30 >> 14);
    /* sky */
    gradient_rows(0, horizon, 2, 63);
    gradient_rows(horizon, H, 63, 20);
    /* sun with stripes */
    int sr = H / 4, scx = W / 2, scy = horizon - sr / 3;
    for(int y = scy - sr; y < horizon && y < H; y++) {
        if(y < 0) continue;
        int dy = y - scy, hw = isqrt((uint32_t)CLAMP(sr * sr - dy * dy, 0, 1 << 30));
        if(dy > 0 && ((dy + t / 40) % 8) < 1 + dy * 4 / sr) continue;
        int c = 192 + CLAMP((sr - dy) * 63 / (2 * sr), 0, 63);
        int x0 = CLAMP(scx - hw, 0, W), x1 = CLAMP(scx + hw, 0, W);
        if(x1 > x0) memset(rows[y] + x0, c, x1 - x0);
    }
    /* terrain */
    int speed = 20 + t * 40 / SONG_SECT_MS;                   /* map px per second, accelerating */
    uint32_t camz = (uint32_t)((int64_t)t * speed * 65536 / 1000) + (uint32_t)(sp.sect * 7777) * 65536u;
    int32_t camx = (128 << 16) + ISIN(t / 7) * 24 * 4;
    int ch = hmap[((camz >> 16) & 255) * 256 + ((camx >> 16) & 255)];
    int camh = 90 + ch / 2 + (ISIN(t / 5) >> 9);
    int yaw = ISIN(t / 6) >> 6;                              /* small turns */
    static int ybuf[480];
    for(int x = 0; x < W; x++) ybuf[x] = H;
    int zmax = 220;
    int z = 3, dz = 1;
    int scale = H / 3;
    while(z < zmax) {
        int fog = 63 - z * 63 / zmax;                          /* terrain brightness */
        int a = yaw - 512, b = yaw + 512;                       /* +-45 degrees */
        uint32_t lx = camx + ICOS(a + 1024) * z * 4, lz = camz + ISIN(a + 1024) * z * 4;
        uint32_t rx = camx + ICOS(b + 1024) * z * 4, rz = camz + ISIN(b + 1024) * z * 4;
        int32_t dx = (int32_t)(rx - lx) / W, dzz = (int32_t)(rz - lz) / W;
        int inv = (scale << 8) / z;
        uint32_t mx = lx, mz = lz;
        for(int x = 0; x < W; x++, mx += dx, mz += dzz) {
            int idx = ((mz >> 8) & 0xFF00) | ((mx >> 16) & 255);
            int h = hmap[idx];
            int sy = horizon + (((camh - h) * inv) >> 8);
            if(sy < ybuf[x]) {
                int c = cmap[idx];
                if(c < 128) c = 64 + ((c - 64) * fog >> 6);
                else c = 128 + ((c - 128) * (fog + 40) / 103);
                for(int y = CLAMP(sy, 0, H); y < ybuf[x]; y++) rows[y][x] = (uint8_t)c;
                ybuf[x] = sy < 0 ? 0 : sy;
            }
        }
        z += dz;
        if(z > 30) dz = 2;
        if(z > 90) dz = 3;
        if(z > 150) dz = 4;
    }
    if((song[sp.sect].flags & F_ROLL) && sp.bar >= 12) flash = snare_env / 6;
}

/* ---- 6: cube city ------------------------------------------------ */
#define CN 10
static void cube_face(v3_t *p, int a, int b, int c, int d, int col, mat_t *m, int zc, int edge)
{
    int x[4], y[4];
    int idx[4] = { a, b, c, d };
    for(int k = 0; k < 4; k++) {
        v3_t q = xform(m, p[idx[k]]); q.z += zc;
        if(!project(q, &x[k], &y[k])) return;
    }
    int64_t cr = (int64_t)(x[1] - x[0]) * (y[2] - y[0]) - (int64_t)(x[2] - x[0]) * (y[1] - y[0]);
    if(cr >= 0) return;
    vtx_t v[4];
    for(int k = 0; k < 4; k++) { v[k].x = x[k]; v[k].y = y[k]; }
    tri(&v[0], &v[1], &v[2], TRI_FLAT, col, 0);
    tri(&v[0], &v[2], &v[3], TRI_FLAT, col, 0);
    if(edge) for(int k = 0; k < 4; k++) line_add(x[k], y[k], x[(k + 1) & 3], y[(k + 1) & 3], edge);
}

static void sc_cubes(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x1f100828, 0x20001018, 0x5f00c0e0, 0x60180010, 0x9fff2090,
                                    0xa0180800, 0xdfffa020, 0xe0a0ffff, 0xffffffff };
    pal_keys(pal, 10);
    int t = TL;
    gradient_rows(0, H, 1, 31);
    int second = sp.bar >= 8;
    int orbit = t / 8, elev = second ? 300 + (ISIN(t / 10) >> 6) : 430 + (ISIN(t / 13) >> 6);
    mat_t m; mat_cam(&m, -elev, orbit);
    int zc = 19500 + (ISIN(t / 9) >> 3);
    /* cubes sorted back to front: distance of the centre after rotation */
    static int order[CN * CN], dz[CN * CN];
    int S = 1300;
    for(int i = 0; i < CN * CN; i++) {
        v3_t c = { (i % CN) * S - (CN - 1) * S / 2, 0, (i / CN) * S - (CN - 1) * S / 2 };
        dz[i] = xform(&m, c).z;
        order[i] = i;
    }
    for(int i = 1; i < CN * CN; i++) {            /* insertion sort, far first */
        int o = order[i], k = i - 1;
        while(k >= 0 && dz[order[k]] < dz[o]) { order[k + 1] = order[k]; k--; }
        order[k + 1] = o;
    }
    {                                             /* neon floor grid */
        int e = CN * S / 2 + S / 2;
        for(int g = 0; g <= CN + 1; g++) {
            int c = -e + g * (2 * e) / (CN + 1);
            v3_t a = { c, 0, -e }, b = { c, 0, e }, a2 = { -e, 0, c }, b2 = { e, 0, c };
            int x0, y0, x1, y1;
            a = xform(&m, a); b = xform(&m, b); a.z += zc; b.z += zc;
            if(project(a, &x0, &y0) && project(b, &x1, &y1)) line_add(x0, y0, x1, y1, 140);
            a2 = xform(&m, a2); b2 = xform(&m, b2); a2.z += zc; b2.z += zc;
            if(project(a2, &x0, &y0) && project(b2, &x1, &y1)) line_add(x0, y0, x1, y1, 140);
        }
    }
    int kick_r = sp.beat_ms * 12;                 /* ripple radius from the centre after each kick */
    for(int n = 0; n < CN * CN; n++) {
        int i = order[n], gx = i % CN, gz = i / CN;
        int cx = gx * S - (CN - 1) * S / 2, cz = gz * S - (CN - 1) * S / 2;
        int d = isqrt((uint32_t)(cx * cx + cz * cz));
        int h = 1300 + (ISIN(gx * 400 + t / 3) + ISIN(gz * 500 + t / 4)) / 10;
        if(second) h += ISIN(d / 2 - t) / 6;
        if(sp.kick) { int rd = abs(d - kick_r); if(rd < 1200) h += (1200 - rd) * 2 * (256 - kick_env / 2) >> 8; }
        if(h < 150) h = 150;
        int w = S * 4 / 10;
        v3_t p[8] = { {cx - w, 0, cz - w}, {cx + w, 0, cz - w}, {cx + w, 0, cz + w}, {cx - w, 0, cz + w},
                      {cx - w, h, cz - w}, {cx + w, h, cz - w}, {cx + w, h, cz + w}, {cx - w, h, cz + w} };
        int grp = ((gx + gz) % 3);                         /* cyan, magenta, orange */
        int base = 32 + grp * 64;
        int lum = CLAMP(h * 30 / 2500, 0, 30);
        cube_face(p, 4, 5, 6, 7, base + 33 + lum, &m, zc, 110);   /* top */
        cube_face(p, 0, 1, 5, 4, base + 14 + lum / 2, &m, zc, 0);  /* -z */
        cube_face(p, 1, 2, 6, 5, base + 22 + lum / 2, &m, zc, 0);  /* +x */
        cube_face(p, 2, 3, 7, 6, base + 10 + lum / 2, &m, zc, 0);  /* +z */
        cube_face(p, 3, 0, 4, 7, base + 18 + lum / 2, &m, zc, 0);  /* -x */
    }
    if(sp.snare) flash = snare_env / 10;
}

/* ---- 7: particles ------------------------------------------------ */
static void sc_particles(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x28100030, 0x645020c0, 0xa0c040ff, 0xd2ff90e0, 0xffffffff };
    pal_keys(pal, 6);
    int t = TL;
    zoom_feedback(65536 - 900, W / 2, H / 2, 2);
    int f0 = sp.bar / 4, f1 = f0;
    static const uint8_t seq[5] = { 0, 1, 2, 4, 3 };
    int k = 256;
    if(sp.bar % 4 == 0) { f0 = f0 ? f0 - 1 : 3; k = sp.bar_ms * 256 / SONG_BAR_MS; }
    int A = seq[f0 < 4 ? f0 : 3], B = seq[f1 < 4 ? f1 : 3];
    if(sp.sect_ms < SONG_BAR_MS) A = 3;
    int tk = (B == 4) ? (A == 4 ? 256 : ease(k)) : (A == 4 ? 256 - ease(k) : 0);   /* text: face the camera */
    mat_t m; mat_rot(&m, (t / 13) * (256 - tk) >> 8, ((t / 7) * (256 - tk) >> 8) + (ISIN(t / 3) * tk >> 16), (t / 29) * (256 - tk) >> 8);
    int zc = 12000 - (tk * 4500 >> 8);
    int pulse = 4096 + (kick_env * 600 >> 8);
    const v3_t *pa = form + A * NP, *pb = form + B * NP;
    for(int i = 0; i < NP; i++) {
        int kk = CLAMP(k * 2 - (i & 255), 0, 256);
        kk = ease(kk);
        v3_t p = { pa[i].x + ((pb[i].x - pa[i].x) * kk >> 8), pa[i].y + ((pb[i].y - pa[i].y) * kk >> 8), pa[i].z + ((pb[i].z - pa[i].z) * kk >> 8) };
        p.x = p.x * pulse >> 12; p.y = p.y * pulse >> 12; p.z = p.z * pulse >> 12;
        p = xform(&m, p); p.z += zc;
        int x, y;
        if(!project(p, &x, &y)) continue;
        int v = CLAMP(200 - (p.z - zc) * 110 / 4096, 30, 255);
        x >>= 4; y >>= 4;
        plot_add(x, y, v); plot_add(x + 1, y, v >> 1); plot_add(x, y + 1, v >> 1);
    }
}

/* ---- 8: kaleidoscope --------------------------------------------- */
static void sc_kaleido(void)
{
    int t = TL;
    /* acid palette rotating */
    uint32_t pal[7];
    for(int i = 0; i < 6; i++) {
        int a = t / 3 + i * 682;
        int r = 128 + (ISIN(a) >> 7), g = 128 + (ISIN(a + 1365) >> 7), b = 128 + (ISIN(a + 2730) >> 7);
        int lvl = 60 + i * 40;
        pal[i] = ((uint32_t)(i * 42) << 24) | (CLAMP(r * lvl / 256, 0, 255) << 16) | (CLAMP(g * lvl / 256, 0, 255) << 8) | CLAMP(b * lvl / 256, 0, 255);
    }
    pal[0] &= 0xff000000; pal[6] = 0xffffffff;
    pal_keys(pal, 7);
    int ang = t / 4 + (ISIN(t / 11) >> 4);
    int zoom = 40000 + (ISIN(t / 7) * 3 >> 1) - kick_env * 40;
    int du = ICOS(ang) * zoom >> 14, dv = ISIN(ang) * zoom >> 14;   /* Q16 texels per pixel */
    int u0 = (t * 20) << 8, v0 = (t * 9) << 8;
    const uint8_t *tex = (sp.bar & 4) ? tex_b : tex_a;
    for(int y = 0; y < H; y++) {
        int yy = y - H / 2;
        uint32_t u = u0 - (W / 2) * du - yy * dv, v = v0 - (W / 2) * dv + yy * du;
        uint8_t *d = rows[y];
        for(int x = 0; x < W; x++) {
            uint32_t uu = u >> 16, vv = v >> 16;
            if(uu & 256) uu = ~uu;
            if(vv & 256) vv = ~vv;
            d[x] = tex[((vv & 255) << 8) | (uu & 255)] >> 1;
            u += du; v += dv;
        }
    }
    /* glowing icosahedron */
    mat_t m; mat_rot(&m, t / 5, t / 8, t / 13);
    int r = 2600 + (kick_env * 500 >> 8);
    int px[12], py[12];
    for(int i = 0; i < 12; i++) {
        v3_t p = { ico_v[i].x * r >> 12, ico_v[i].y * r >> 12, ico_v[i].z * r >> 12 };
        p = xform(&m, p); p.z += 9000;
        project(p, &px[i], &py[i]);
    }
    for(int e = 0; e < ico0_ne; e++) line_thick(px[ico0_e[e][0]], py[ico0_e[e][0]], px[ico0_e[e][1]], py[ico0_e[e][1]], 255);
    for(int i = 0; i < 12; i++) blob(px[i], py[i], 4, 255);
    /* break: the picture dissolves */
    if(sp.bar == 15) {
        int k = sp.bar_ms * 256 / SONG_BAR_MS;
        bright = 256 - k;
        for(int y = 0; y < H; y++) { uint8_t *d = rows[y]; for(int x = 0; x < W; x++) if((int)(rnd() & 255) < k) d[x] = rnd() & 127; }
    }
}

/* ---- 9: finale --------------------------------------------------- */
#define NNODE 64
static v3_t nodes[NNODE];
static uint8_t links[NNODE][3];
static void finale_build(void)
{
    for(int i = 0; i < NNODE; i++) {
        int z = 4096 - (2 * i + 1) * 4096 / NNODE, r = isqrt((uint32_t)(4096 * 4096 - z * z)), a = (i * 2577) & 4095;
        nodes[i] = (v3_t){ r * ICOS(a) >> 14, z, r * ISIN(a) >> 14 };
    }
    for(int i = 0; i < NNODE; i++) {               /* 3 nearest neighbours */
        int best[3] = { -1, -1, -1 }; int64_t bd[3] = { 1LL << 60, 1LL << 60, 1LL << 60 };
        for(int j = 0; j < NNODE; j++) {
            if(j == i) continue;
            int64_t dx = nodes[i].x - nodes[j].x, dy = nodes[i].y - nodes[j].y, dz = nodes[i].z - nodes[j].z, d = dx * dx + dy * dy + dz * dz;
            for(int k = 0; k < 3; k++) if(d < bd[k]) { for(int l = 2; l > k; l--) { bd[l] = bd[l - 1]; best[l] = best[l - 1]; } bd[k] = d; best[k] = j; break; }
        }
        for(int k = 0; k < 3; k++) links[i][k] = (uint8_t)best[k];
    }
}

static void sc_finale(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x30000c30, 0x601030a0, 0xa020a0ff, 0xd0a0ffe0, 0xffffffff };
    pal_keys(pal, 6);
    int t = TL;
    /* dim tunnel behind */
    int cx = W / 2 + (ISIN(t / 6) * (W / 8) >> 14), cy = H / 2 + (ICOS(t / 8) * (H / 8) >> 14);
    tunnel_draw(tex_a, cx, cy, t / 30, t / 4, 9);
    /* globe of nodes and arcs */
    int R = 4096 + (kick_env * 500 >> 8);
    mat_t m; mat_rot(&m, 300 + (ISIN(t / 10) >> 5), t / 6, 0);
    int zc = 16000 - ease(t * 256 / 7680) * 3000 / 256;
    int sx[NNODE], sy[NNODE], sz[NNODE];
    for(int i = 0; i < NNODE; i++) {
        v3_t p = { nodes[i].x * R >> 12, nodes[i].y * R >> 12, nodes[i].z * R >> 12 };
        p = xform(&m, p); p.z += zc;
        sz[i] = p.z;
        if(!project(p, &sx[i], &sy[i])) sz[i] = -1;
    }
    for(int i = 0; i < NNODE; i++)
        for(int k = 0; k < 3; k++) {
            int j = links[i][k];
            if(j < i && links[j][0] != i && links[j][1] != i && links[j][2] != i) {} else if(j < i) continue;
            /* great-circle arc, raised above the surface */
            int px = 0, py = 0, ok = 0;
            for(int s = 0; s <= 8; s++) {
                v3_t a = nodes[i], b = nodes[j];
                v3_t p = { a.x + (b.x - a.x) * s / 8, a.y + (b.y - a.y) * s / 8, a.z + (b.z - a.z) * s / 8 };
                normalize(&p, R + (ISIN(s * 256) * R >> 19));
                p = xform(&m, p); p.z += zc;
                int x, y;
                if(!project(p, &x, &y)) { ok = 0; continue; }
                int v = p.z < zc ? 190 : 50;
                if(ok) { if(p.z < zc) line_thick(px, py, x, y, v); else line_add(px, py, x, y, v); }
                px = x; py = y; ok = 1;
            }
        }
    for(int i = 0; i < NNODE; i++) {
        if(sz[i] < 0) continue;
        int front = sz[i] < zc;
        blob(sx[i], sy[i], front ? 3 : 2, front ? 200 : 60);
    }
    for(int i = 0; i < NP; i += 4) {             /* the globe's surface, faint dots */
        v3_t p = { form[i].x * R >> 12, form[i].y * R >> 12, form[i].z * R >> 12 };
        p = xform(&m, p); p.z += zc;
        int x, y;
        if(p.z < zc && project(p, &x, &y)) plot_add(x >> 4, y >> 4, 50 + ((zc - p.z) * 60 >> 12));
    }
    /* packets hopping from node to node */
    for(int p = 0; p < 24; p++) {
        int hop = (t / 300 + p * 7) , i = (p * 17 + hop * 5) % NNODE, j = links[i][hop % 3];
        int f = (t % 300) * 256 / 300;
        v3_t a = nodes[i], b = nodes[j];
        v3_t q = { a.x + ((b.x - a.x) * f >> 8), a.y + ((b.y - a.y) * f >> 8), a.z + ((b.z - a.z) * f >> 8) };
        normalize(&q, R + (ISIN(f * 8) * R >> 17));
        q = xform(&m, q); q.z += zc;
        int x, y;
        if(project(q, &x, &y)) blob(x, y, q.z < zc ? 5 : 2, q.z < zc ? 255 : 80);
    }
    /* the title flies in at the end */
    if(sp.bar >= 12) {
        int k = ease((sp.sect_ms - 12 * SONG_BAR_MS) * 256 / (2 * SONG_BAR_MS));
        text3d("MAILLAGE", 3400, 0, (256 - k) * 4, 0, 4000 + (256 - k) * 40, 255, 1);
    }
    flash = flash > kick_env / 10 ? flash : kick_env / 10;
}

/* ---- 10: outro --------------------------------------------------- */
static const char *const greets_fr[8] = {
    "MAILLAGE", "UNE PETITE DEMO", "CODE ET MUSIQUE MAISON", "TOUT EST CALCULÉ EN DIRECT",
    "SANS FPU NI GPU", "MERCI D'AVOIR REGARDÉ", "À BIENTÔT SUR LE MAILLAGE", "TT-MESH-UI  2026",
};
static const char *const greets_en[8] = {
    "MAILLAGE", "A LITTLE DEMO", "HOME-MADE CODE AND MUSIC", "EVERYTHING COMPUTED LIVE",
    "NO FPU, NO GPU", "THANKS FOR WATCHING", "SEE YOU ON THE MESH", "TT-MESH-UI  2026",
};
#define greets (demo_en ? greets_en : greets_fr)

static void sc_outro(void)
{
    static const uint32_t pal[] = { 0x00000000, 0x30081830, 0x701860a0, 0xb060c0ff, 0xe0c0f0ff, 0xffffffff };
    pal_keys(pal, 6);
    int t = TL;
    fade(1);
    draw_stars(60, 150, 0);
    int line = sp.bar / 2;
    if(line > 7) line = 7;
    int lt = sp.sect_ms - line * 2 * SONG_BAR_MS;            /* 0..3840 */
    int a_in = ease(lt * 256 / 700), a_out = line < 7 ? ease((lt - 3000) * 256 / 840) : 0;
    int rot = (256 - a_in) * 4 - a_out * 4;
    int v = 255 * (256 - a_out) >> 8;
    int width = text_width(greets[line]) * 130;
    if(width > 5600) width = 5600;
    text3d(greets[line], width, 0, rot, 0, 6500, v, 1);
    /* fade to black at the end */
    if(T > SONG_END_MS - 2 * SONG_BAR_MS) bright = CLAMP((SONG_TOTAL_MS - T) * 256 / (SONG_TOTAL_MS - SONG_END_MS + 2 * SONG_BAR_MS), 0, 256);
    (void)t;
}

/* =============================================================== API */

static int last_t = -1;

int demo_init(int w, int h)
{
    if(gfx_init(w, h) < 0) return -1;
    rnd_seed(42);
    ico_build();
    for(int i = 0; i < NSTARS; i++) stars[i] = (v3_t){ (int)(rnd() % 16384) - 8192, (int)(rnd() % 12288) - 6144, 512 + (int)(rnd() % 16384) };
    build_tables();
    if(!tun || !dist8 || !form) return -1;
    intro_build();
    finale_build();
    pkt_init();
    last_t = -1;
    return 0;
}

void demo_free(void)
{
    free(tun); free(dist8); free(form); free(intro_pts);
    tun = 0; dist8 = 0; form = 0; intro_pts = 0;
    gfx_free();
}

void demo_frame(int t, int *out_bright, int *out_flash)
{
    int dt = last_t < 0 ? 0 : CLAMP(t - last_t, 0, 100);
    last_t = t;
    T = t;
    song_where(t, &sp);
    TL = sp.sect_ms;
    if(t >= SONG_END_MS) { sp.sect = SC_OUTRO; sp.bar = 15; TL = t - (SONG_NSECT - 1) * SONG_SECT_MS; sp.sect_ms = TL; }
    kick_env = sp.kick ? CLAMP(256 - sp.beat_ms * 256 / 350, 0, 256) : 0;
    int sn = sp.bar_ms % (8 * SONG_STEP_MS) - 4 * SONG_STEP_MS;
    snare_env = sp.snare && sn >= 0 ? CLAMP(256 - sn * 256 / 300, 0, 256) : 0;
    flash = 0; bright = 256;

    switch(sp.sect) {
    case SC_INTRO: sc_intro(); break;
    case SC_MESH: sc_mesh(dt); break;
    case SC_TUNNEL: sc_tunnel(); break;
    case SC_OBJECTS: sc_objects(); break;
    case SC_WAVES: sc_waves(); break;
    case SC_VOXEL: sc_voxel(); break;
    case SC_CUBES: sc_cubes(); break;
    case SC_PARTICLES: sc_particles(); break;
    case SC_KALEIDO: sc_kaleido(); break;
    case SC_FINALE: sc_finale(); break;
    default: sc_outro(); break;
    }
    /* white flash at each crash, fade from black after the break */
    if((song[sp.sect].flags & F_CRASH) && sp.sect_ms < 600 && t < SONG_END_MS) flash = CLAMP((600 - sp.sect_ms) * 255 / 600, flash, 255);
    *out_bright = bright;
    *out_flash = flash;
}
