/*
 * pack.c - reads tuxracer.dat from the memory card (see pack.h).
 */
#include "pack.h"
#include "../tt_sys.h"
#include "../hw.h"
#include <stdlib.h>
#include <string.h>

const char *pack_test_path;

int pack_read(int fd, int32_t off, void *buf, int n)
{
    char *p = buf;
    if(tt_lseek(fd, off, 0) != off) return -1;
    while(n > 0) {
        long r = tt_read(fd, p, n);
        if(r <= 0) return -1;
        p += r; n -= r;
    }
    return 0;
}

int pack_open(void)
{
    const char *path[] = { pack_test_path, APP_DIR "/tuxracer.dat", "/mnt/sdcard/tuxracer.dat" };
    for(int i = 0; i < 3; i++) {
        char m[4];
        int fd = path[i] ? tt_open(path[i], TT_O_RDONLY) : -1;
        if(fd < 0) continue;
        if(pack_read(fd, 0, m, 4) == 0 && !memcmp(m, "ETR1", 4)) return fd;
        tt_close(fd);
    }
    return -1;
}

int pack_find(int fd, const char *name, int32_t *size)
{
    struct { char name[12]; int32_t off, size; } e;
    int32_t n = 0, end = tt_lseek(fd, 0, 2);
    if(pack_read(fd, 4, &n, 4) < 0) return -1;
    for(int i = 0; i < n && i < 64; i++) {
        if(pack_read(fd, 8 + i * 20, &e, 20) < 0) return -1;
        if(strncmp(e.name, name, 12)) continue;
        if(e.off < 0 || e.size <= 0 || e.size > end - e.off) return -1;      /* cut file */
        *size = e.size;
        return e.off;
    }
    return -1;
}

void *pack_load(int fd, const char *name, int32_t *size)
{
    int off = pack_find(fd, name, size);
    void *p = off < 0 || *size > 1 << 20 ? 0 : malloc(*size);
    if(p && pack_read(fd, off, p, *size) < 0) { free(p); p = 0; }
    return p;
}
