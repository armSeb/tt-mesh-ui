/*
 * map_proc.h - map tile renderer process.
 *
 * The UI forks one small renderer process at start-up (like the audio
 * process). Tile pixels live in shared memory, so the renderer draws straight
 * into the UI's tile cache while the UI keeps redrawing and reading the touch
 * screen. One request is in flight at a time: the UI writes the request in the
 * shared block, wakes the renderer through a pipe, then polls for the answer.
 * Without the process (fork failed), requests are rendered in place at once.
 */
#ifndef MAP_PROC_H
#define MAP_PROC_H
#include <stdint.h>
#include "map/ttmap.h"

#define MAPR_SLOTS 32                    /* tile cache: 32 x 128 KiB = 4 MiB */

typedef struct {
    int slot, z, x, y;
    int err;                             /* ttmap_render() result, -2: no map */
    uint32_t ms;                         /* render time, measured by the renderer */
    ttmap_stats_t st;
} mapr_result_t;

int       mapr_start(void);              /* allocate the cache and fork (once, early) */
uint16_t *mapr_pixels(int slot);         /* TM_TILE x TM_TILE RGB565, or 0 */
int       mapr_busy(void);               /* a request is in flight */
/* render tile (z, x, y) of map file 'path' into 'slot'; 0 if sent, -1 if busy */
int       mapr_request(const char *path, int slot, int z, int x, int y);
int       mapr_poll(mapr_result_t *r);   /* 1 once the request is done (r filled) */
void      mapr_shutdown(void);

#endif
