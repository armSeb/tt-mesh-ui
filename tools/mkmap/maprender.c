/*
 * maprender - PC front end of the ttmap renderer (same C code as on the TomTom).
 *   maprender map.ttm view z lon lat width height out.ppm   reference render
 *   maprender map.ttm bench z [max_tiles]                   time every tile of zoom z
 * Build: cc -O2 -DTTMAP_HOST -I app/map tools/mkmap/maprender.c app/map/ttmap.c -lm
 */
#include "ttmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv)
{
    if(argc < 4) { fprintf(stderr, "usage: see source\n"); return 1; }
    ttmap_t *m = ttmap_open(argv[1]);
    if(!m) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    ttmap_info_t in; ttmap_info(m, &in);
    extern int ttmap_dbg_cls; if(getenv("CLS")) ttmap_dbg_cls = atoi(getenv("CLS"));
    static uint16_t tile[256 * 256];
    if(!strcmp(argv[2], "view") && argc >= 9) {
        int z = atoi(argv[3]), W = atoi(argv[6]), H = atoi(argv[7]);
        int32_t cx, cy;
        ttmap_lonlat_to_px((int32_t)(atof(argv[4]) * 1e6), (int32_t)(atof(argv[5]) * 1e6), z, &cx, &cy);
        int32_t x0 = cx - W / 2, y0 = cy - H / 2;
        uint16_t *img = calloc((size_t)W * H, 2);
        for(int ty = y0 >> 8; ty <= (y0 + H - 1) >> 8; ty++)
            for(int tx = x0 >> 8; tx <= (x0 + W - 1) >> 8; tx++) {
                ttmap_render(m, z, tx, ty, tile, 256, 0, 0);
                for(int y = 0; y < 256; y++) for(int x = 0; x < 256; x++) {
                    int X = tx * 256 + x - x0, Y = ty * 256 + y - y0;
                    if(X >= 0 && Y >= 0 && X < W && Y < H) img[Y * W + X] = tile[y * 256 + x];
                }
            }
        FILE *f = fopen(argv[8], "wb");
        fprintf(f, "P6 %d %d 255\n", W, H);
        for(int i = 0; i < W * H; i++) {
            uint16_t c = img[i];
            unsigned char p[3] = { (unsigned char)((c >> 11) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63),
                                   (unsigned char)((c & 31) * 255 / 31) };
            fwrite(p, 1, 3, f);
        }
        fclose(f);
        return 0;
    }
    if(!strcmp(argv[2], "tile") && argc >= 7) {      /* raw RGB565 tile, to compare with the ARM build */
        ttmap_render(m, atoi(argv[3]), atoi(argv[4]), atoi(argv[5]), tile, 256, 0, 0);
        FILE *f = fopen(argv[6], "wb"); fwrite(tile, 2, 256 * 256, f); fclose(f);
        return 0;
    }
    if(!strcmp(argv[2], "bench")) {
        int z = atoi(argv[3]), max = argc > 4 ? atoi(argv[4]) : 1 << 30;
        int sh = in.zmax - z;
        int32_t tx0 = (sh >= 0 ? in.bx0 >> sh : in.bx0 << -sh) >> 8, tx1 = (sh >= 0 ? in.bx1 >> sh : in.bx1 << -sh) >> 8;
        int32_t ty0 = (sh >= 0 ? in.by0 >> sh : in.by0 << -sh) >> 8, ty1 = (sh >= 0 ? in.by1 >> sh : in.by1 << -sh) >> 8;
        double worst = 0, tot = 0; int n = 0; ttmap_stats_t st, wst = {0};
        for(int ty = ty0; ty <= ty1 && n < max; ty++)
            for(int tx = tx0; tx <= tx1 && n < max; tx++) {
                double t0 = now();
                extern int ttmap_dbg_unbal; int ub = ttmap_dbg_unbal;
                ttmap_render(m, z, tx, ty, tile, 256, 0, &st);
                if(ttmap_dbg_unbal != ub && getenv("UNBAL")) printf("unbalanced %d/%d/%d: %d rows\n", z, tx, ty, ttmap_dbg_unbal - ub);
                double dt = now() - t0;
                tot += dt; n++;
                if(dt > worst) { worst = dt; wst = st; }
            }
        printf("z%d: %d tiles, mean %.3f ms, worst %.3f ms (%u bytes, %u rings, %u lines, %u edges, %u glyphs)\n",
               z, n, tot / n * 1e3, worst * 1e3, wst.bytes, wst.rings, wst.lines, wst.edges, wst.glyphs);
        return 0;
    }
    return 1;
}
