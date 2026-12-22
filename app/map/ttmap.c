/*
 * ttmap.c - TTMAP vector tile renderer (see ttmap.h, tools/mkmap/mkmap.py).
 *
 * Integer only. Polygons and strokes go through one scanline rasterizer:
 *   - non-zero winding, so every feature of a class is filled in a single pass
 *     as a union (no double blending where roads or polygons overlap)
 *   - 4 sub-scanlines per pixel row, exact horizontal coverage (1/16 px):
 *     anti-aliased edges, full pixels written directly
 * Strokes are quads per segment + round joins/caps, dashes split on the fly.
 * Labels were placed on the PC: we only draw rotated glyphs (halo, then text).
 * Format 2 maps keep their tiles in xz (LZMA2) blocks of up to 64 tiles: a few
 * decompressed blocks are kept in memory (TM_KCACHE).
 */
#include "ttmap.h"
#include "ttmap_classes.h"
#include "xz.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#ifdef TTMAP_HOST
#include <stdio.h>
typedef FILE *mfile_t;
static mfile_t mf_open(const char *p) { return fopen(p, "rb"); }
static int mf_read(mfile_t f, uint32_t off, void *b, uint32_t n)
{ return fseek(f, off, SEEK_SET) == 0 && fread(b, 1, n, f) == n ? 0 : -1; }
static void mf_close(mfile_t f) { fclose(f); }
#define MF_BAD(f) (!(f))
#else
#include "../tt_sys.h"
typedef int mfile_t;
static mfile_t mf_open(const char *p) { return tt_open(p, TT_O_RDONLY); }
static int mf_read(mfile_t f, uint32_t off, void *b, uint32_t n)
{
    if(tt_lseek(f, off, 0) != (long)off) return -1;
    uint8_t *p = b;
    while(n) { long r = tt_read(f, p, n); if(r <= 0) return -1; p += r; n -= r; }
    return 0;
}
static void mf_close(mfile_t f) { tt_close(f); }
#define MF_BAD(f) ((f) < 0)
#endif

/* ------------------------------------------------------------------ file */

typedef struct { uint32_t x, y, off, len; } tindex_t;
typedef struct {
    uint8_t font, w, h; int8_t ox, oy; uint8_t hw, hh; int8_t hox, hoy; uint8_t pad; uint16_t pad2; uint32_t off;
} glyph_t;

/*
 * The tile index stays in the file (a country has millions of tiles): only one entry in TM_BLK
 * is kept in memory (z, y, x), and a lookup reads the one block of TM_BLK entries that can hold
 * the tile. Maps from mkmap 1.1 store these samples (header +48: offset, +52: block size);
 * for older maps they are read from the index at open. A map above 2 GiB comes in parts
 * (france.ttm, france.2.ttm...; header +44: number of parts) holding consecutive tiles.
 */
#define TM_BLK 128
#define TM_MAXPART 16
#define TM_BCACHE 4
#define TM_KCACHE 4                 /* decompressed blocks (format 2) */

typedef struct {
    mfile_t f;
    uint32_t ntiles, index_off, nblk;
    uint32_t (*ztab)[2];
    uint32_t *samp;                 /* z, y, x of entry i * TM_BLK */
    uint32_t first[3], last[3];     /* z, y, x of the first and last tile of the part */
} tpart_t;

struct ttmap {
    tpart_t part[TM_MAXPART];
    int nparts;
    int zmin, zmax, sea_bg;
    int gzmax;                      /* last zoom with geometry; above: label-only tiles */
    uint32_t ntiles, nglyphs;
    int32_t box[4];
    glyph_t *glyphs;
    uint8_t *gdata; uint32_t gbase;
    uint8_t *blob; uint32_t blob_cap;
    uint8_t *lblob; uint32_t lblob_cap;    /* label-only tile */
    int ver;                        /* 1, or 2: compressed blocks, compact labels */
    struct { int part; uint32_t off, age, cap, rawlen; uint8_t *raw; } kc[TM_KCACHE];
    uint8_t *cbuf; uint32_t ccap;   /* a compressed block as read */
    struct xz_dec *xz;
    struct { int part; uint32_t blk, n, age; tindex_t e[TM_BLK]; } bc[TM_BCACHE];   /* index blocks */
    uint32_t age;
};

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* zoom of index entry i of a part */
static uint32_t entry_z(const ttmap_t *m, const tpart_t *p, uint32_t i)
{
    for(int z = m->zmin; z <= m->zmax; z++) {
        uint32_t lo = p->ztab[z - m->zmin][0], n = p->ztab[z - m->zmin][1];
        if(n && i >= lo && i < lo + n) return (uint32_t)z;
    }
    return 0;
}

static int key_cmp(const uint32_t *a, uint32_t z, uint32_t y, uint32_t x)
{
    if(a[0] != z) return a[0] < z ? -1 : 1;
    if(a[1] != y) return a[1] < y ? -1 : 1;
    if(a[2] != x) return a[2] < x ? -1 : 1;
    return 0;
}

static int open_part(ttmap_t *m, tpart_t *p, mfile_t f, const uint8_t *h)
{
    int nz = m->zmax - m->zmin + 1;
    p->f = f;
    p->ntiles = rd32(h + 12);
    p->index_off = rd32(h + 16);
    p->nblk = (p->ntiles + TM_BLK - 1) / TM_BLK;
    p->ztab = malloc(nz * 8);
    p->samp = malloc(p->nblk * 12 + 1);
    if(!p->ztab || !p->samp || mf_read(f, 64, p->ztab, nz * 8)) return -1;
    uint32_t soff = rd32(h + 48), sblk = rd32(h + 52);
    if(soff && sblk == TM_BLK) {
        if(mf_read(f, soff, p->samp, p->nblk * 12)) return -1;
    } else {                        /* older map: take the samples from the index */
        static tindex_t chunk[512];
        for(uint32_t i = 0; i < p->ntiles; i += 512) {
            uint32_t n = p->ntiles - i < 512 ? p->ntiles - i : 512;
            if(mf_read(f, p->index_off + i * 16, chunk, n * 16)) return -1;
            for(uint32_t j = (i + TM_BLK - 1) / TM_BLK * TM_BLK; j < i + n; j += TM_BLK) {
                uint32_t *s = p->samp + j / TM_BLK * 3;
                s[0] = entry_z(m, p, j); s[1] = chunk[j - i].y; s[2] = chunk[j - i].x;
            }
        }
    }
    if(p->ntiles) {
        tindex_t e;
        memcpy(p->first, p->samp, 12);
        if(mf_read(f, p->index_off + (p->ntiles - 1) * 16, &e, 16)) return -1;
        p->last[0] = entry_z(m, p, p->ntiles - 1); p->last[1] = e.y; p->last[2] = e.x;
    }
    return 0;
}

ttmap_t *ttmap_open(const char *path)
{
    uint8_t h[64];
    mfile_t f = mf_open(path);
    if(MF_BAD(f)) return 0;
    if(mf_read(f, 0, h, 64) || memcmp(h, "TTMAP", 5) || h[5] < 1 || h[5] > 2) { mf_close(f); return 0; }
    ttmap_t *m = calloc(1, sizeof(*m));
    m->ver = h[5];
    for(int i = 0; i < TM_KCACHE; i++) m->kc[i].part = -1;
    if(m->ver >= 2) {
        static int crc_ok;
        if(!crc_ok) { xz_crc32_init(); crc_ok = 1; }
        m->xz = xz_dec_init(XZ_SINGLE, 0);
        if(!m->xz) { free(m); mf_close(f); return 0; }
    }
    m->zmin = h[8]; m->zmax = h[9]; m->sea_bg = h[10] & 1;
    m->gzmax = h[11] && h[11] < m->zmax ? h[11] : m->zmax;
    uint32_t glyph_off = rd32(h + 20);
    m->nglyphs = rd32(h + 24);
    for(int i = 0; i < 4; i++) m->box[i] = (int32_t)rd32(h + 28 + 4 * i);
    for(int i = 0; i < TM_BCACHE; i++) m->bc[i].part = -1;
    int np = h[44] ? h[44] : 1;
    if(np > TM_MAXPART) np = TM_MAXPART;
    m->nparts = 1;
    if(open_part(m, &m->part[0], f, h)) { ttmap_close(m); return 0; }
    for(int i = 1; i < np; i++) {       /* france.ttm -> france.2.ttm, france.3.ttm... */
        char pp[256];
        int l = (int)strlen(path);
        if(l < 4 || l > 240) break;
        memcpy(pp, path, l - 4);
        char *q = pp + l - 4;
        *q++ = '.';
        if(i + 1 >= 10) *q++ = (char)('0' + (i + 1) / 10);
        *q++ = (char)('0' + (i + 1) % 10);
        memcpy(q, ".ttm", 5);
        uint8_t h2[64];
        mfile_t f2 = mf_open(pp);
        if(MF_BAD(f2)) break;
        if(mf_read(f2, 0, h2, 64) || memcmp(h2, "TTMAP", 5) || h2[5] != m->ver || open_part(m, &m->part[i], f2, h2)) {
            m->part[i].f = f2; m->nparts = i + 1; ttmap_close(m); return 0;
        }
        m->nparts = i + 1;
    }
    for(int i = 0; i < m->nparts; i++) m->ntiles += m->part[i].ntiles;
    m->glyphs = malloc(m->nglyphs * sizeof(glyph_t) + 1);
    if(mf_read(f, glyph_off, m->glyphs, m->nglyphs * 16)) { ttmap_close(m); return 0; }
    /* glyph bitmaps: from the first glyph bitmap to the first tile blob */
    m->gbase = glyph_off + m->nglyphs * 16;
    uint32_t gend = m->gbase;
    if(m->part[0].ntiles) {
        tindex_t e;
        if(mf_read(f, m->part[0].index_off, &e, 16)) { ttmap_close(m); return 0; }
        gend = e.off;
    }
    m->gdata = malloc(gend - m->gbase + 1);
    if(mf_read(f, m->gbase, m->gdata, gend - m->gbase)) { ttmap_close(m); return 0; }
    return m;
}

void ttmap_close(ttmap_t *m)
{
    if(!m) return;
    for(int i = 0; i < m->nparts; i++) {
        if(!MF_BAD(m->part[i].f)) mf_close(m->part[i].f);
        free(m->part[i].ztab); free(m->part[i].samp);
    }
    free(m->glyphs); free(m->gdata); free(m->blob); free(m->lblob);
    for(int i = 0; i < TM_KCACHE; i++) free(m->kc[i].raw);
    free(m->cbuf);
    if(m->xz) xz_dec_end(m->xz);
    free(m);
}

void ttmap_info(const ttmap_t *m, ttmap_info_t *i)
{
    i->tiles = m->ntiles; i->glyphs = m->nglyphs; i->zmin = m->zmin; i->zmax = m->zmax;
    i->bx0 = m->box[0]; i->by0 = m->box[1]; i->bx1 = m->box[2]; i->by1 = m->box[3];
}

void ttmap_lonlat_to_px(int32_t lon_e6, int32_t lat_e6, int z, int32_t *x, int32_t *y)
{
    double w = 256.0 * (double)(1u << z);
    double lat = lat_e6 * 1e-6 * M_PI / 180.0;
    *x = (int32_t)((lon_e6 * 1e-6 + 180.0) / 360.0 * w);
    *y = (int32_t)((1.0 - log(tan(lat) + 1.0 / cos(lat)) / M_PI) / 2.0 * w);
}

/* tile (z, x, y) -> its index entry and part; 0 if the map has no such tile */
static int find_tile(ttmap_t *m, int z, uint32_t x, uint32_t y, tindex_t *out, int *part)
{
    if(z < m->zmin || z > m->zmax) return 0;
    for(int pi = 0; pi < m->nparts; pi++) {
        tpart_t *p = &m->part[pi];
        if(!p->ntiles || key_cmp(p->first, z, y, x) > 0 || key_cmp(p->last, z, y, x) < 0) continue;
        /* last block whose first entry is <= the tile */
        uint32_t lo = 0, hi = p->nblk;
        while(hi - lo > 1) {
            uint32_t mid = (lo + hi) / 2;
            if(key_cmp(p->samp + mid * 3, z, y, x) <= 0) lo = mid; else hi = mid;
        }
        int c = -1, old = 0;
        for(int i = 0; i < TM_BCACHE; i++) {
            if(m->bc[i].part == pi && m->bc[i].blk == lo) { c = i; break; }
            if(m->bc[i].age < m->bc[old].age) old = i;
        }
        if(c < 0) {
            c = old;
            uint32_t n = p->ntiles - lo * TM_BLK < TM_BLK ? p->ntiles - lo * TM_BLK : TM_BLK;
            m->bc[c].part = -1;
            if(mf_read(p->f, p->index_off + lo * TM_BLK * 16, m->bc[c].e, n * 16)) return 0;
            m->bc[c].part = pi; m->bc[c].blk = lo; m->bc[c].n = n;
        }
        m->bc[c].age = ++m->age;
        /* the entries of zoom z inside the block, sorted by (y, x) */
        uint32_t zl = p->ztab[z - m->zmin][0], zn = p->ztab[z - m->zmin][1];
        uint32_t b0 = lo * TM_BLK;
        if(!zn || zl + zn <= b0) return 0;
        uint32_t a = zl > b0 ? zl - b0 : 0, e = zl + zn - b0;
        if(e > m->bc[c].n) e = m->bc[c].n;
        while(a < e) {
            uint32_t mid = (a + e) / 2;
            const tindex_t *t = &m->bc[c].e[mid];
            if(t->y < y || (t->y == y && t->x < x)) a = mid + 1; else e = mid;
        }
        if(b0 + a < zl + zn && a < m->bc[c].n && m->bc[c].e[a].x == x && m->bc[c].e[a].y == y) {
            *out = m->bc[c].e[a]; *part = pi;
            return 1;
        }
        return 0;
    }
    return 0;
}

/* the bytes of a tile and their number; slot (format 1): 0 geometry tile, 1 label-only tile */
static const uint8_t *tile_bytes(ttmap_t *m, const tindex_t *t, int part, int slot, uint32_t *len)
{
    if(m->ver < 2) {
        uint8_t **b = slot ? &m->lblob : &m->blob;
        uint32_t *cap = slot ? &m->lblob_cap : &m->blob_cap;
        if(t->len > *cap) { free(*b); *cap = t->len + 4096; *b = malloc(*cap); if(!*b) *cap = 0; }
        if(!*b || mf_read(m->part[part].f, t->off, *b, t->len)) return 0;
        *len = t->len;
        return *b;
    }
    int c = -1, old = 0;
    for(int i = 0; i < TM_KCACHE; i++) {
        if(m->kc[i].part == part && m->kc[i].off == t->off) { c = i; break; }
        if(m->kc[i].age < m->kc[old].age) old = i;
    }
    if(c < 0) {                     /* read and decompress the block */
        uint8_t hd[8];
        c = old;
        m->kc[c].part = -1;
        if(mf_read(m->part[part].f, t->off, hd, 8)) return 0;
        uint32_t clen = rd32(hd), rawlen = rd32(hd + 4);
        if(clen > (64u << 20) || rawlen > (64u << 20)) return 0;
        if(clen > m->ccap) { free(m->cbuf); m->ccap = clen + 4096; m->cbuf = malloc(m->ccap); if(!m->cbuf) { m->ccap = 0; return 0; } }
        if(rawlen > m->kc[c].cap) {
            free(m->kc[c].raw); m->kc[c].cap = rawlen + 4096; m->kc[c].raw = malloc(m->kc[c].cap);
            if(!m->kc[c].raw) { m->kc[c].cap = 0; return 0; }
        }
        if(mf_read(m->part[part].f, t->off + 8, m->cbuf, clen)) return 0;
        struct xz_buf xb = { m->cbuf, 0, clen, m->kc[c].raw, 0, rawlen };
        if(xz_dec_run(m->xz, &xb) != XZ_STREAM_END || xb.out_pos != rawlen) return 0;
        m->kc[c].part = part; m->kc[c].off = t->off; m->kc[c].rawlen = rawlen;
    }
    m->kc[c].age = ++m->age;
    uint32_t k = t->len >> 24, n = t->len & 0xFFFFFF;
    if(4 * k + 4 > m->kc[c].rawlen) return 0;
    uint32_t o = rd32(m->kc[c].raw + 4 * k);
    if(o > m->kc[c].rawlen || n > m->kc[c].rawlen - o) return 0;
    *len = n;
    return m->kc[c].raw + o;
}

/* ----------------------------------------------------------------- style */

#define RGB(h) (uint16_t)((((h) >> 19) & 0x1f) << 11 | (((h) >> 10) & 0x3f) << 5 | (((h) >> 3) & 0x1f))
#define LAND RGB(0xF2F0E8)          /* tuned for RGB565 (0xF2EFE9 turns pink) */

static const uint16_t area_col[TM_NCLASS] = {
    [TM_SEA] = RGB(0xAAD3DF), [TM_WOOD] = RGB(0xADD19E), [TM_SCRUB] = RGB(0xC8D7AB), [TM_GRASS] = RGB(0xCDEBB0),
    [TM_FARMLAND] = RGB(0xEEF0D5), [TM_RESIDENTIAL] = RGB(0xE0DFDF), [TM_INDUSTRIAL] = RGB(0xEBDBE8),
    [TM_CEMETERY] = RGB(0xAACBAF), [TM_PARK] = RGB(0xC8FACC), [TM_SCHOOL] = RGB(0xFFFFE5),
    [TM_WETLAND] = RGB(0xD6E8D0), [TM_MANGROVE] = RGB(0xB5D6A8), [TM_BEACH] = RGB(0xFFF1BA),
    [TM_ROCK] = RGB(0xE4DCD3), [TM_REEF] = RGB(0x9CC6D4), [TM_WATER] = RGB(0xAAD3DF),
    [TM_AERODROME] = RGB(0xE9E7E2), [TM_PARKING] = RGB(0xEEEEEE), [TM_BUILDING] = RGB(0xD9D0C9),
};
static const uint16_t line_col[TM_NCLASS] = {
    [TM_STREAM] = RGB(0xAAD3DF), [TM_RIVER] = RGB(0xAAD3DF), [TM_RUNWAY] = RGB(0xBBBBCC),
    [TM_TAXIWAY] = RGB(0xBBBBCC), [TM_RAIL] = RGB(0x707070), [TM_CLIFF] = RGB(0x9A8E80),
    [TM_PATH] = RGB(0xFA8072), [TM_TRACK] = RGB(0x996600), [TM_SERVICE] = RGB(0xFFFFFF),
    [TM_PEDESTRIAN] = RGB(0xDDDDE8), [TM_MINOR] = RGB(0xFFFFFF), [TM_TERTIARY] = RGB(0xFFFFFF),
    [TM_SECONDARY] = RGB(0xF7FABF), [TM_PRIMARY] = RGB(0xFCD6A4), [TM_TRUNK] = RGB(0xF9B29C),
    [TM_MOTORWAY] = RGB(0xE892A2),
};
static const uint16_t case_col[TM_NCLASS] = {
    [TM_SERVICE] = RGB(0xBBBBBB), [TM_PEDESTRIAN] = RGB(0x999999), [TM_MINOR] = RGB(0xBBBBBB),
    [TM_TERTIARY] = RGB(0x8F8F8F), [TM_SECONDARY] = RGB(0x707D05), [TM_PRIMARY] = RGB(0xA06B00),
    [TM_TRUNK] = RGB(0xC84E2F), [TM_MOTORWAY] = RGB(0xDC2A67),
};
/* full width of the line (without casing), 1/4 px, zoom 8..19 */
static const uint8_t line_w[TM_NCLASS][12] = {
    [TM_MOTORWAY]   = {  6,  8, 10, 12, 14, 20, 28, 36, 48, 64, 96, 128 },
    [TM_TRUNK]      = {  6,  8, 10, 12, 14, 20, 28, 36, 48, 64, 96, 128 },
    [TM_PRIMARY]    = {  4,  6,  8, 10, 12, 18, 26, 34, 44, 60, 88, 120 },
    [TM_SECONDARY]  = {  0,  0,  0,  8, 10, 16, 24, 32, 42, 56, 80, 112 },
    [TM_TERTIARY]   = {  0,  0,  0,  0,  8, 12, 20, 28, 38, 52, 76, 104 },
    [TM_MINOR]      = {  0,  0,  0,  0,  0,  6, 10, 18, 28, 40, 60, 88 },
    [TM_PEDESTRIAN] = {  0,  0,  0,  0,  0,  0,  0, 12, 20, 32, 48, 72 },
    [TM_SERVICE]    = {  0,  0,  0,  0,  0,  0,  0,  8, 12, 20, 32, 48 },
    [TM_TRACK]      = {  0,  0,  0,  0,  0,  0,  4,  6,  8, 10, 12, 16 },
    [TM_PATH]       = {  0,  0,  0,  0,  0,  0,  0,  4,  5,  6,  8, 10 },
    [TM_STREAM]     = {  0,  0,  0,  0,  0,  3,  4,  5,  8, 12, 16, 20 },
    [TM_RIVER]      = {  0,  0,  4,  6,  8, 12, 16, 24, 32, 48, 64, 80 },
    [TM_RUNWAY]     = {  0,  0,  0,  8, 12, 20, 40, 72, 128, 255, 255, 255 },
    [TM_TAXIWAY]    = {  0,  0,  0,  0,  0,  0,  8, 16, 24, 40, 64, 96 },
    [TM_RAIL]       = {  0,  0,  0,  4,  4,  6,  8, 10, 12, 14, 16, 20 },
    [TM_CLIFF]      = {  0,  0,  0,  0,  0,  0,  4,  6,  8, 10, 12, 14 },
};

static int line_width16(int cls, int z)       /* full width in 1/16 px */
{
    if(z < 8) return 0;
    if(z <= 19) return line_w[cls][z - 8] * 4;
    return line_w[cls][11] * 4 << (z - 19 > 3 ? 3 : z - 19);
}

static int casing16(int cls, int z)           /* extra width per side, 1/16 px */
{
    if(!case_col[cls]) return 0;
    int major = cls >= TM_SECONDARY;
    if(z < (major ? 10 : cls == TM_TERTIARY ? 12 : 14)) return 0;
    return z < 13 ? 6 : z < 15 ? 10 : 16;
}

/* ------------------------------------------------------------- rasterizer */

#define SS        4                    /* sub-scanlines per pixel row */
#define MAXEDGE   32768
#define XSH       14                   /* edge x: 1/16 px << XSH */

typedef struct { int32_t x, dx; int16_t k1; int8_t dir; int8_t pad; int32_t next; } edge_t;

static edge_t   edges[MAXEDGE];
static int      nedge;
static int32_t  bucket[TM_TILE * SS + 1];
static int      kmin = 1 << 30, kmax = -1;
static int16_t  cov[TM_TILE + 2], dif[TM_TILE + 2];
static uint32_t stat_edges;

static uint16_t *R_px; static int R_stride;

static void rs_reset(void)
{
    nedge = 0;
    if(kmax >= 0) for(int k = kmin; k <= kmax; k++) bucket[k] = -1;
    kmin = 1 << 30; kmax = -1;
}

static void rs_flush(uint16_t color);

static uint16_t cur_color;

/* make room for a whole shape: flushing in the middle of one would break its winding */
static void rs_room(int n)
{
    if(nedge + n > MAXEDGE) rs_flush(cur_color);
}

/* edge from (x0,y0) to (x1,y1), 1/16 px */
static void rs_edge(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    int dir = 1;
    if(y0 == y1) return;
    if(y0 > y1) { int32_t t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
    if(y1 <= 0 || y0 >= TM_TILE * 16) return;
    if(x0 > TM_TILE * 16 && x1 > TM_TILE * 16) x0 = x1 = TM_TILE * 16 + 16;   /* right of the tile: keep its winding, vertical is cheaper */
    int k0 = (y0 - 2 + 3) >> 2, k1 = (y1 - 2 + 3) >> 2;     /* samples at y = 4k + 2 */
    if(k0 < 0) k0 = 0;
    if(k1 > TM_TILE * SS) k1 = TM_TILE * SS;
    if(k0 >= k1) return;
    if(nedge >= MAXEDGE) return;                            /* callers make room first */
    int32_t dx = x1 - x0, dy = y1 - y0, X, D;
    int32_t ys = k0 * 4 + 2 - y0;
    if(dx > -32768 && dx < 32768 && ys < 32768) {
        D = (dx << (XSH + 2)) / dy;                          /* per sub-scanline (4/16 px) */
        X = (x0 << XSH) + (int32_t)(((int64_t)ys * dx << XSH) / dy);
    } else {
        D = (int32_t)(((int64_t)dx << (XSH + 2)) / dy);
        X = (int32_t)(((int64_t)x0 << XSH) + ((int64_t)ys * dx << XSH) / dy);
    }
    edge_t *e = &edges[nedge];
    e->x = X; e->dx = D; e->k1 = k1; e->dir = dir;
    e->next = bucket[k0];
    bucket[k0] = nedge++;
    if(k0 < kmin) kmin = k0;
    if(k1 > kmax) kmax = k1;
    stat_edges++;
}

static inline uint16_t blend565(uint16_t bg, uint16_t fg, uint32_t a)   /* a 0..32 */
{
    uint32_t b = (bg | (uint32_t)bg << 16) & 0x07E0F81F;
    uint32_t f = (fg | (uint32_t)fg << 16) & 0x07E0F81F;
    uint32_t r = ((f * a + b * (32 - a)) >> 5) & 0x07E0F81F;
    return (uint16_t)(r | r >> 16);
}

static void span(int32_t a, int32_t b)
{
    if(a < 0) a = 0;
    if(b > TM_TILE * 16) b = TM_TILE * 16;
    if(a >= b) return;
    int ia = a >> 4, ib = b >> 4;
    if(ia == ib) { cov[ia] += b - a; return; }
    cov[ia] += 16 - (a & 15);
    dif[ia + 1] += 16;
    dif[ib] -= 16;
    cov[ib] += b & 15;
}

static int32_t act[MAXEDGE];

/* fill the union of all edges added since rs_reset with 'color' */
static void rs_flush(uint16_t color)
{
    if(kmax < 0) { nedge = 0; return; }
    int nact = 0;
    static int32_t xs[4096]; static int8_t ds[4096];
    int row_lo = TM_TILE, row_hi = -1;
    for(int k = kmin; k < kmax; k++) {
        /* activate new edges */
        for(int32_t i = bucket[k]; i >= 0; i = edges[i].next) act[nact++] = i;
        bucket[k] = -1;
        /* crossings, insertion sorted */
        int n = 0;
        for(int j = 0; j < nact; ) {
            edge_t *e = &edges[act[j]];
            if(e->k1 <= k) { act[j] = act[--nact]; continue; }
            int32_t x = e->x >> XSH;
            e->x += e->dx;
            if(n < 4096) {
                int p = n++;
                while(p > 0 && xs[p - 1] > x) { xs[p] = xs[p - 1]; ds[p] = ds[p - 1]; p--; }
                xs[p] = x; ds[p] = e->dir;
            }
            j++;
        }
        /* non-zero spans */
        int w = 0; int32_t start = 0;
        for(int i = 0; i < n; i++) {
            int pw = w;
            w += ds[i];
            if(pw == 0 && w != 0) start = xs[i];
            else if(pw != 0 && w == 0) {
                span(start, xs[i]);
                int a = start >> 4, b = (xs[i] >> 4) + 1;
                if(a < row_lo) row_lo = a < 0 ? 0 : a;
                if(b > row_hi) row_hi = b > TM_TILE ? TM_TILE : b;
            }
        }
#ifdef TTMAP_HOST
        if(w != 0) { extern int ttmap_dbg_unbal; ttmap_dbg_unbal++; }
#endif
        /* end of a pixel row: composite */
        if((k & (SS - 1)) == SS - 1 || k == kmax - 1) {
            if(row_hi > row_lo) {
                uint16_t *d = R_px + (k >> 2) * R_stride;
                int run = 0;
                for(int x = row_lo; x < row_hi && x < TM_TILE; x++) {
                    run += dif[x];
                    int c = run + cov[x];
                    if(c >= 64) d[x] = color;
                    else if(c > 0) d[x] = blend565(d[x], color, (uint32_t)c >> 1);
                    cov[x] = 0; dif[x] = 0;
                }
                cov[row_hi] = 0; dif[row_hi] = 0;
                if(row_hi < TM_TILE) { cov[row_hi + 1] = 0; dif[row_hi + 1] = 0; }
            }
            row_lo = TM_TILE; row_hi = -1;
        }
    }
    nedge = 0;
    kmin = 1 << 30; kmax = -1;
}

/* ---------------------------------------------------------------- strokes */

static const int16_t sin256[256] = {
     0,    402,    804,   1205,   1606,   2006,   2404,   2801,   3196,   3590,   3981,   4370,   4756,   5139,   5520,   5897,
  6270,   6639,   7005,   7366,   7723,   8076,   8423,   8765,   9102,   9434,   9760,  10080,  10394,  10702,  11003,  11297,
 11585,  11866,  12140,  12406,  12665,  12916,  13160,  13395,  13623,  13842,  14053,  14256,  14449,  14635,  14811,  14978,
 15137,  15286,  15426,  15557,  15679,  15791,  15893,  15986,  16069,  16143,  16207,  16261,  16305,  16340,  16364,  16379,
 16384,  16379,  16364,  16340,  16305,  16261,  16207,  16143,  16069,  15986,  15893,  15791,  15679,  15557,  15426,  15286,
 15137,  14978,  14811,  14635,  14449,  14256,  14053,  13842,  13623,  13395,  13160,  12916,  12665,  12406,  12140,  11866,
 11585,  11297,  11003,  10702,  10394,  10080,   9760,   9434,   9102,   8765,   8423,   8076,   7723,   7366,   7005,   6639,
  6270,   5897,   5520,   5139,   4756,   4370,   3981,   3590,   3196,   2801,   2404,   2006,   1606,   1205,    804,    402,
     0,   -402,   -804,  -1205,  -1606,  -2006,  -2404,  -2801,  -3196,  -3590,  -3981,  -4370,  -4756,  -5139,  -5520,  -5897,
 -6270,  -6639,  -7005,  -7366,  -7723,  -8076,  -8423,  -8765,  -9102,  -9434,  -9760, -10080, -10394, -10702, -11003, -11297,
-11585, -11866, -12140, -12406, -12665, -12916, -13160, -13395, -13623, -13842, -14053, -14256, -14449, -14635, -14811, -14978,
-15137, -15286, -15426, -15557, -15679, -15791, -15893, -15986, -16069, -16143, -16207, -16261, -16305, -16340, -16364, -16379,
-16384, -16379, -16364, -16340, -16305, -16261, -16207, -16143, -16069, -15986, -15893, -15791, -15679, -15557, -15426, -15286,
-15137, -14978, -14811, -14635, -14449, -14256, -14053, -13842, -13623, -13395, -13160, -12916, -12665, -12406, -12140, -11866,
-11585, -11297, -11003, -10702, -10394, -10080,  -9760,  -9434,  -9102,  -8765,  -8423,  -8076,  -7723,  -7366,  -7005,  -6639,
 -6270,  -5897,  -5520,  -5139,  -4756,  -4370,  -3981,  -3590,  -3196,  -2801,  -2404,  -2006,  -1606,  -1205,   -804,   -402

};
#define SIN(a) sin256[(a) & 255]
#define COS(a) sin256[((a) + 64) & 255]

static uint32_t isqrt(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while(b > v) b >>= 2;
    while(b) {
        if(v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return r;
}

static void disc(int32_t cx, int32_t cy, int32_t r)
{
    int n = r < 24 ? 8 : r < 64 ? 16 : 32, step = 256 / n;     /* n divides 256 */
    int32_t sx = cx + r, sy = cy, px = sx, py = sy;
    for(int i = 1; i < n; i++) {                 /* clockwise, like the quads */
        int a = -i * step;
        int32_t x = cx + (r * COS(a) >> 14), y = cy + (r * SIN(a) >> 14);
        rs_edge(px, py, x, y);
        px = x; py = y;
    }
    rs_edge(px, py, sx, sy);                     /* always closed */
}

/* one polyline, half width hw (1/16 px), round joins; caps: round if 'caps' */
static void stroke(const int32_t *p, int n, int32_t hw, int caps)
{
    if(hw < 2) hw = 2;
    int32_t pdx = 0, pdy = 0;
    for(int i = 0; i + 1 < n; i++) {
        int32_t x0 = p[2 * i], y0 = p[2 * i + 1], x1 = p[2 * i + 2], y1 = p[2 * i + 3];
        int32_t dx = x1 - x0, dy = y1 - y0;
        if(!dx && !dy) continue;
        /* cull segments far from the tile */
        int32_t m = hw + 16;
        if((x0 < -m && x1 < -m) || (y0 < -m && y1 < -m) ||
           (x0 > TM_TILE * 16 + m && x1 > TM_TILE * 16 + m) || (y0 > TM_TILE * 16 + m && y1 > TM_TILE * 16 + m)) {
            pdx = dx; pdy = dy; continue;
        }
        uint32_t L;
        if(dx > -16384 && dx < 16384 && dy > -16384 && dy < 16384) L = isqrt((uint32_t)(dx * dx + dy * dy));
        else L = (uint32_t)sqrt((double)dx * dx + (double)dy * dy);
        if(!L) continue;
        int32_t nx = -dy * hw / (int32_t)L, ny = dx * hw / (int32_t)L;
        rs_room(4 + 2 * 32);
        rs_edge(x0 + nx, y0 + ny, x1 + nx, y1 + ny);
        rs_edge(x1 + nx, y1 + ny, x1 - nx, y1 - ny);
        rs_edge(x1 - nx, y1 - ny, x0 - nx, y0 - ny);
        rs_edge(x0 - nx, y0 - ny, x0 + nx, y0 + ny);
        /* join with the previous segment, unless almost straight */
        if(i > 0 && (pdx || pdy)) {
            int64_t cr = (int64_t)pdx * dy - (int64_t)pdy * dx, dt = (int64_t)pdx * dx + (int64_t)pdy * dy;
            if(cr < 0) cr = -cr;
            if(dt <= 0 || cr * 6 > dt || hw > 48) disc(x0, y0, hw);
        } else if(i == 0 && caps) disc(x0, y0, hw);
        pdx = dx; pdy = dy;
    }
    if(caps && n >= 2) { rs_room(32); disc(p[2 * n - 2], p[2 * n - 1], hw); }
}

/* dashed polyline: on/off lengths in 1/16 px */
static void stroke_dashed(const int32_t *p, int n, int32_t hw, int32_t on, int32_t off)
{
    static int32_t q[2 * 512];
    int nq = 0, drawing = 1;
    int32_t left = on;
    q[nq++] = p[0]; q[nq++] = p[1];
    for(int i = 0; i + 1 < n; i++) {
        int32_t x0 = p[2 * i], y0 = p[2 * i + 1], x1 = p[2 * i + 2], y1 = p[2 * i + 3];
        int32_t dx = x1 - x0, dy = y1 - y0;
        int32_t L = (dx > -16384 && dx < 16384 && dy > -16384 && dy < 16384) ? (int32_t)isqrt((uint32_t)(dx * dx + dy * dy)) : 16384;
        int32_t pos = 0;
        while(L - pos >= left) {
            pos += left;
            int32_t x = x0 + dx * pos / (L ? L : 1), y = y0 + dy * pos / (L ? L : 1);
            if(drawing) { q[nq++] = x; q[nq++] = y; stroke(q, nq / 2, hw, 0); nq = 0; }
            else { nq = 0; q[nq++] = x; q[nq++] = y; }
            drawing = !drawing;
            left = drawing ? on : off;
        }
        left -= L - pos;
        if(drawing && nq < 2 * 511) { q[nq++] = x1; q[nq++] = y1; }
    }
    if(drawing && nq >= 4) stroke(q, nq / 2, hw, 0);
}

/* ----------------------------------------------------------------- glyphs */

static void draw_glyph(ttmap_t *m, int gid, int32_t px, int32_t py, int ang, uint16_t color, int halo)
{
    if(gid < 0 || (uint32_t)gid >= m->nglyphs) return;
    const glyph_t *g = &m->glyphs[gid];
    int w = halo ? g->hw : g->w, h = halo ? g->hh : g->h;
    int ox = halo ? g->hox : g->ox, oy = halo ? g->hoy : g->oy;
    if(!w || !h) return;
    const uint8_t *bm = m->gdata + (g->off - m->gbase) + (halo ? g->w * g->h : 0);
    if(ang == 0) {                                   /* horizontal: plain blit */
        int x0 = ((px + 8) >> 4) + ox, y0 = ((py + 8) >> 4) + oy;
        for(int v = 0; v < h; v++) {
            int y = y0 + v;
            if(y < 0 || y >= TM_TILE) continue;
            uint16_t *d = R_px + y * R_stride;
            for(int u = 0; u < w; u++) {
                int x = x0 + u;
                if(x < 0 || x >= TM_TILE) continue;
                int a = bm[v * w + u];
                if(a > 248) d[x] = color; else if(a > 7) d[x] = blend565(d[x], color, (uint32_t)a >> 3);
            }
        }
        return;
    }
    int32_t c = COS(ang), s = SIN(ang);                 /* Q14 */
    /* bounding box of the rotated bitmap, pixels */
    int32_t cx[4], cy[4], bx0 = 1 << 30, by0 = 1 << 30, bx1 = -(1 << 30), by1 = -(1 << 30);
    int32_t U[4] = { ox, ox + w, ox + w, ox }, V[4] = { oy, oy, oy + h, oy + h };
    for(int i = 0; i < 4; i++) {
        cx[i] = px + ((U[i] * c - V[i] * s) >> 10);      /* 1/16 px */
        cy[i] = py + ((U[i] * s + V[i] * c) >> 10);
        if(cx[i] < bx0) { bx0 = cx[i]; }
        if(cx[i] > bx1) { bx1 = cx[i]; }
        if(cy[i] < by0) { by0 = cy[i]; }
        if(cy[i] > by1) { by1 = cy[i]; }
    }
    int X0 = bx0 >> 4, X1 = (bx1 >> 4) + 1, Y0 = by0 >> 4, Y1 = (by1 >> 4) + 1;
    if(X0 < 0) { X0 = 0; }
    if(Y0 < 0) { Y0 = 0; }
    if(X1 > TM_TILE) { X1 = TM_TILE; }
    if(Y1 > TM_TILE) { Y1 = TM_TILE; }
    for(int y = Y0; y < Y1; y++) {
        uint16_t *d = R_px + y * R_stride;
        int32_t ry = y * 16 + 8 - py;
        for(int x = X0; x < X1; x++) {
            int32_t rx = x * 16 + 8 - px;
            /* inverse rotation -> bitmap coordinates, 1/256 px */
            int32_t u = ((rx * c + ry * s) >> 10) - ox * 256 - 128;
            int32_t v = ((-rx * s + ry * c) >> 10) - oy * 256 - 128;
            if(u < -255 || v < -255 || u >= w * 256 || v >= h * 256) continue;
            int iu = u >> 8, iv = v >> 8, fu = u & 255, fv = v & 255;
            int a00 = (iu >= 0 && iv >= 0) ? bm[iv * w + iu] : 0;
            int a10 = (iu + 1 < w && iv >= 0) ? bm[iv * w + iu + 1] : 0;
            int a01 = (iu >= 0 && iv + 1 < h) ? bm[(iv + 1) * w + iu] : 0;
            int a11 = (iu + 1 < w && iv + 1 < h) ? bm[(iv + 1) * w + iu + 1] : 0;
            int a = ((a00 * (256 - fu) + a10 * fu) * (256 - fv) + (a01 * (256 - fu) + a11 * fu) * fv) >> 16;
            if(a > 248) d[x] = color; else if(a > 7) d[x] = blend565(d[x], color, (uint32_t)a >> 3);
        }
    }
}

/* ----------------------------------------------------------------- render */

static const uint8_t *vp;
static uint32_t varint(void)
{
    uint32_t v = 0; int s = 0;
    while(*vp & 0x80) { v |= (uint32_t)(*vp++ & 0x7f) << s; s += 7; }
    return v | (uint32_t)*vp++ << s;
}
static int32_t unzz(uint32_t v) { return (int32_t)(v >> 1) ^ -(int32_t)(v & 1); }

static int32_t sc_shift, sc_ox, sc_oy;          /* zoom above zmax: p * 2^shift - o */
static int32_t pts[2 * 8192];

static int read_points(int max)
{
    int n = (int)varint();
    int32_t x = 0, y = 0;
    for(int i = 0; i < n; i++) {
        x += unzz(varint()); y += unzz(varint());
        if(i < max) { pts[2 * i] = (x << sc_shift) - sc_ox; pts[2 * i + 1] = (y << sc_shift) - sc_oy; }
    }
    return n < max ? n : max;
}

static void fill_rect(uint16_t color)
{
    uint32_t c2 = color | (uint32_t)color << 16;
    for(int y = 0; y < TM_TILE; y++) {
        uint32_t *d = (uint32_t *)(R_px + y * R_stride);
        for(int x = 0; x < TM_TILE / 2; x++) d[x] = c2;
    }
}

int ttmap_dbg_cls = -1, ttmap_dbg_unbal;
int ttmap_render(ttmap_t *m, int z, int tx, int ty, uint16_t *dst, int stride, int night, ttmap_stats_t *st)
{
    (void)night;
    static int inited;
    if(!inited) { for(int k = 0; k <= TM_TILE * SS; k++) bucket[k] = -1; inited = 1; }
    R_px = dst; R_stride = stride;
    stat_edges = 0;
    if(st) memset(st, 0, sizeof(*st));
    int dz = z > m->gzmax ? z - m->gzmax : 0;
    if(dz > 6) dz = 6;
    tindex_t tt; int tp = 0;
    int found = find_tile(m, z - dz, (uint32_t)tx >> dz, (uint32_t)ty >> dz, &tt, &tp);
    /* a missing tile is drawn from its nearest ancestor: mkmap leaves out open sea that way */
    while(!found && dz < 6 && z - dz - 1 >= m->zmin) {
        dz++;
        found = find_tile(m, z - dz, (uint32_t)tx >> dz, (uint32_t)ty >> dz, &tt, &tp);
    }
    const tindex_t *t = found ? &tt : 0;
    sc_shift = dz;
    sc_ox = (tx & ((1 << dz) - 1)) * TM_TILE * 16;
    sc_oy = (ty & ((1 << dz) - 1)) * TM_TILE * 16;
    fill_rect(LAND);
    if(m->sea_bg) {
        /* island maps: sea outside the data box (the sea polygon stops at it) */
        int s = m->zmax - z;
        int32_t X0 = tx * TM_TILE, Y0 = ty * TM_TILE, bx[4];
        for(int i = 0; i < 4; i++) bx[i] = s >= 0 ? m->box[i] >> s : m->box[i] << -s;
        for(int y = 0; y < TM_TILE; y++) {
            uint16_t *d = R_px + y * R_stride;
            int Y = Y0 + y, outy = Y < bx[1] || Y > bx[3];
            for(int x = 0; x < TM_TILE; x++) {
                int X = X0 + x;
                if(outy || X < bx[0] || X > bx[2]) d[x] = area_col[TM_SEA];
            }
        }
    }
    if(!t) return 0;
    uint32_t tlen;
    const uint8_t *b = tile_bytes(m, t, tp, 0, &tlen);
    if(!b) return -1;
    int nlayers = b[0] | b[1] << 8, nruns = b[2] | b[3] << 8;
    const uint8_t *lp = b + 4;
    const uint8_t *layer_at[64]; int layer_cls[64], nl = 0;
    for(int i = 0; i < nlayers && i < 64; i++) {
        layer_cls[nl] = lp[0];
        layer_at[nl++] = lp;
        lp += 8 + rd32(lp + 4);
    }
    const uint8_t *labels = lp;
    /* labels: from the tile itself, or from a label-only tile above the geometry zooms */
    int lshift = dz;
    int32_t lox = sc_ox, loy = sc_oy;
    if(dz && z - dz < m->zmax) {
        int lz = z < m->zmax ? z : m->zmax, ldz = z - lz;
        if(ldz > 6) ldz = 6, lz = z - 6;
        tindex_t ltt; int lp = 0;
        const tindex_t *lt = find_tile(m, lz, (uint32_t)tx >> ldz, (uint32_t)ty >> ldz, &ltt, &lp) ? &ltt : 0;
        nruns = 0;
        if(lt) {
            uint32_t llen;
            const uint8_t *q = tile_bytes(m, lt, lp, 1, &llen);
            if(q) {
                int nl2 = q[0] | q[1] << 8;
                nruns = q[2] | q[3] << 8;
                q += 4;
                for(int i = 0; i < nl2; i++) q += 8 + rd32(q + 4);
                labels = q;
                lshift = ldz;
                lox = (tx & ((1 << ldz) - 1)) * TM_TILE * 16;
                loy = (ty & ((1 << ldz) - 1)) * TM_TILE * 16;
            }
        }
    }
    rs_reset();
    /* 1. areas, in class order */
    for(int i = 0; i < nl; i++) {
        int cls = layer_cls[i];
        if(layer_at[i][1] != 1) continue;
        if(ttmap_dbg_cls >= 0 && cls != ttmap_dbg_cls) continue;
        int nf = layer_at[i][2] | layer_at[i][3] << 8;
        vp = layer_at[i] + 8;
        cur_color = area_col[cls];
        for(int f = 0; f < nf; f++) {
            int n = read_points(8192);
            if(n < 3) continue;
            rs_room(n);
            for(int k = 0; k < n; k++) {
                int j = k + 1 == n ? 0 : k + 1;
                rs_edge(pts[2 * k], pts[2 * k + 1], pts[2 * j], pts[2 * j + 1]);
            }
            if(st) st->rings++;
        }
        rs_flush(cur_color);
    }
    /* 2. line casings, then 3. line fills */
    for(int pass = 0; pass < 2; pass++) {
        for(int i = 0; i < nl; i++) {
            int cls = layer_cls[i];
            if(layer_at[i][1] != 2) continue;
            if(ttmap_dbg_cls >= 0 && cls != ttmap_dbg_cls) continue;
            int w = line_width16(cls, z);
            if(!w) continue;
            int cw = pass == 0 ? casing16(cls, z) : 0;
            if(pass == 0 && !cw) continue;
            int nf = layer_at[i][2] | layer_at[i][3] << 8;
            vp = layer_at[i] + 8;
            cur_color = pass == 0 ? case_col[cls] : line_col[cls];
            int32_t hw = w / 2 + cw;
            for(int f = 0; f < nf; f++) {
                int n = read_points(8192);
                if(n < 2) continue;
                if(pass == 1 && cls == TM_PATH) stroke_dashed(pts, n, hw, 2 * 16 + (z > 16 ? 16 : 0), 2 * 16);
                else if(pass == 1 && cls == TM_TRACK) stroke_dashed(pts, n, hw, 6 * 16, 3 * 16);
                else stroke(pts, n, hw, 1);
                if(st && pass == 1) st->lines++;
            }
            rs_flush(cur_color);
        }
    }
    /* 4. labels: halo, then text (runs were placed on the PC) */
    static uint16_t rg[256]; static int32_t rx[256], ry[256]; static uint8_t ra[256];
    for(int pass = 0; pass < 2; pass++) {
        const uint8_t *q = labels;
        for(int r = 0; r < nruns; r++) {
            uint16_t color = q[0] | q[1] << 8, halo = q[2] | q[3] << 8;
            int ng = q[5];
            q += 6;
            if(m->ver < 2) {
                for(int g = 0; g < ng; g++, q += 7) {
                    rg[g] = q[0] | q[1] << 8;
                    rx[g] = (int16_t)(q[2] | q[3] << 8); ry[g] = (int16_t)(q[4] | q[5] << 8);
                    ra[g] = q[6];
                }
            } else {                /* deltas from the previous glyph */
                int32_t x = 0, y = 0; uint8_t a = 0;
                vp = q;
                for(int g = 0; g < ng; g++) {
                    rg[g] = (uint16_t)varint();
                    x += unzz(varint()); y += unzz(varint());
                    a += *vp++;
                    rx[g] = x; ry[g] = y; ra[g] = a;
                }
                q = vp;
            }
            /* above zmax the label moves with the map but keeps its own size */
            int32_t mx = 0, my = 0;
            if(lshift && ng) {
                for(int g = 0; g < ng; g++) { mx += rx[g]; my += ry[g]; }
                mx /= ng; my /= ng;
            }
            for(int g = 0; g < ng; g++) {
                int32_t x = (mx << lshift) + (rx[g] - mx) - lox, y = (my << lshift) + (ry[g] - my) - loy;
                if(x < -40 * 16 || y < -40 * 16 || x > (TM_TILE + 40) * 16 || y > (TM_TILE + 40) * 16) continue;
                draw_glyph(m, rg[g], x, y, ra[g], pass ? color : halo, !pass);
                if(st && pass) st->glyphs++;
            }
        }
    }
    if(st) { st->bytes = tlen; st->edges = stat_edges; }
    return 0;
}
