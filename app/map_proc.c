/*
 * map_proc.c - map tile renderer process (see map_proc.h).
 *
 * Measured on the TomTom ONE: 25-270 ms per 256 px tile depending on the zoom.
 * Rendered in the UI loop, that froze the screen and the touch for as long; in
 * this process (lower priority than the UI) the map keeps moving under the
 * finger while tiles come in.
 */
#include "map_proc.h"
#include "tt_sys.h"
#include <string.h>
#include <stdlib.h>

#define TILE_BYTES (TM_TILE * TM_TILE * 2)

typedef struct {
    volatile uint32_t req_seq, done_seq;
    char path[200];
    int slot, z, x, y;
    mapr_result_t res;
} mapr_shm_t;

static mapr_shm_t *shm;                  /* shared with the renderer */
static uint16_t *pix[MAPR_SLOTS];
static int pid = -1, wake_fd = -1;
static mapr_result_t local_res;          /* no process: in-place result */
static int local_done;

/* -------------------------------------------------------------- renderer */

static ttmap_t *r_map;
static char r_path[200];

static void render(mapr_shm_t *q, mapr_result_t *r)
{
    r->slot = q->slot; r->z = q->z; r->x = q->x; r->y = q->y;
    memset(&r->st, 0, sizeof(r->st));
    if(strcmp(q->path, r_path)) {        /* another map file */
        ttmap_close(r_map);
        r_map = ttmap_open(q->path);
        strcpy(r_path, q->path);
    }
    if(!r_map || q->slot < 0 || q->slot >= MAPR_SLOTS) { r->err = -2; r->ms = 0; return; }
    uint32_t t0 = tt_ms();
    r->err = ttmap_render(r_map, q->z, q->x, q->y, pix[q->slot], TM_TILE, 0, &r->st);
    r->ms = tt_ms() - t0;
}

static void renderer_main(int rfd)
{
    tt_setpriority(0, 0, 5);             /* PRIO_PROCESS, self: below the UI (0), audio is -10 */
    for(;;) {
        char c;
        long n = tt_read(rfd, &c, 1);    /* sleeps until the UI asks */
        if(n == 0) tt_exit(0);           /* UI gone */
        if(n < 0) continue;              /* EINTR */
        uint32_t seq = shm->req_seq;
        __asm__ volatile("" ::: "memory");
        render(shm, &shm->res);
        __asm__ volatile("" ::: "memory");
        shm->done_seq = seq;
    }
}

/* -------------------------------------------------------------------- UI */

int mapr_start(void)
{
    if(pix[0]) return 0;
    size_t hdr = (sizeof(mapr_shm_t) + 4095) & ~4095;
    /* shared anonymous memory: pages cost RAM only once the Carte touches them */
    uint8_t *m = tt_mmap(0, hdr + (size_t)MAPR_SLOTS * TILE_BYTES, TT_PROT_READ | TT_PROT_WRITE,
                         TT_MAP_SHARED | TT_MAP_ANON, -1, 0);
    if(m == TT_MAP_FAILED) {             /* fall back: private cache, render in place */
        shm = calloc(1, sizeof(*shm));
        for(int i = 0; i < MAPR_SLOTS; i++) pix[i] = malloc(TILE_BYTES);
        return -1;
    }
    shm = (mapr_shm_t *)m;
    for(int i = 0; i < MAPR_SLOTS; i++) pix[i] = (uint16_t *)(m + hdr + (size_t)i * TILE_BYTES);
    int fd[2];
    if(tt_pipe(fd) < 0) return -1;
    tt_signal(TT_SIGPIPE, TT_SIG_IGN);   /* a dead renderer must not kill the UI */
    int p = tt_fork();
    if(p < 0) { tt_close(fd[0]); tt_close(fd[1]); return -1; }
    if(p == 0) {
        tt_close(fd[1]);
        renderer_main(fd[0]);
    }
    tt_close(fd[0]);
    pid = p; wake_fd = fd[1];
    return 0;
}

uint16_t *mapr_pixels(int slot)
{
    if(!pix[0]) mapr_start();
    return slot >= 0 && slot < MAPR_SLOTS ? pix[slot] : 0;
}

int mapr_busy(void)
{
    return shm && pid > 0 && shm->done_seq != shm->req_seq;
}

int mapr_request(const char *path, int slot, int z, int x, int y)
{
    if(!pix[0]) mapr_start();
    if(!shm || mapr_busy() || local_done) return -1;
    strncpy(shm->path, path, sizeof(shm->path) - 1);
    shm->slot = slot; shm->z = z; shm->x = x; shm->y = y;
    if(pid > 0) {
        __asm__ volatile("" ::: "memory");
        shm->req_seq++;
        char c = 1;
        if(tt_write(wake_fd, &c, 1) == 1) return 0;
        /* the renderer died: from now on render in place */
        shm->done_seq = shm->req_seq;
        int st; tt_wait4(pid, &st, TT_WNOHANG);
        pid = -1;
    }
    render(shm, &local_res);
    local_done = 1;
    return 0;
}

int mapr_poll(mapr_result_t *r)
{
    if(local_done) { *r = local_res; local_done = 0; return 1; }
    if(!shm || pid <= 0) return 0;
    static uint32_t seen;
    if(shm->done_seq != shm->req_seq) {
        int st;
        if(tt_wait4(pid, &st, TT_WNOHANG) == 0) return 0;     /* still working */
        /* the renderer died (or power.c already reaped it) on this request: report it failed, render in place from now on */
        pid = -1;
        shm->done_seq = seen = shm->req_seq;
        memset(r, 0, sizeof(*r));
        r->slot = shm->slot; r->z = shm->z; r->x = shm->x; r->y = shm->y; r->err = -1;
        return 1;
    }
    if(shm->done_seq == seen) return 0;
    __asm__ volatile("" ::: "memory");
    seen = shm->done_seq;
    *r = shm->res;
    return 1;
}

void mapr_shutdown(void)
{
    if(pid > 0) {
        tt_kill(pid, TT_SIGKILL);
        int st; tt_wait4(pid, &st, 0);
        pid = -1;
    }
}
