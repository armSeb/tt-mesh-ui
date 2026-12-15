/*
 * ttmap - vector map renderer for TTMAP files (tools/mkmap).
 * Integer only (ARM9 without FPU), anti-aliased, renders 256x256 RGB565 tiles.
 * The same code builds for the PC (reference renders, -DTTMAP_HOST) and the TomTom.
 */
#ifndef TTMAP_H
#define TTMAP_H
#include <stdint.h>

#define TM_TILE 256

typedef struct ttmap ttmap_t;

typedef struct {
    uint32_t tiles, glyphs;
    int zmin, zmax;
    int32_t bx0, by0, bx1, by1;      /* data box, world pixels at zmax */
} ttmap_info_t;

typedef struct {                     /* per-tile statistics (bench) */
    uint32_t bytes, rings, lines, edges, glyphs;
} ttmap_stats_t;

ttmap_t *ttmap_open(const char *path);
void     ttmap_close(ttmap_t *m);
void     ttmap_info(const ttmap_t *m, ttmap_info_t *i);
/* render tile (z, x, y) into dst (stride in pixels). Zooms above zmax are drawn
 * from the zmax data, scaled. Returns 0, or -1 on read error. */
int      ttmap_render(ttmap_t *m, int z, int x, int y, uint16_t *dst, int stride, int night, ttmap_stats_t *st);

/* lon/lat (1e-6 degree) <-> world pixels at zoom z */
void     ttmap_lonlat_to_px(int32_t lon_e6, int32_t lat_e6, int z, int32_t *x, int32_t *y);

#endif
