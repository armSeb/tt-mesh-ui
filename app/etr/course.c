/*
 * course.c - prepares a course of Extreme Tux Racer: normals and light of every vertex.
 *
 * The first course is built in, the others come from tuxracer.dat (pack.h). Same normals as CCourse::CalcNormals (mean of the unit normals of the triangles around), in integers.
 * Copyright (C) 1999-2001 Jasmin F. Patry (Tuxracer), 2010-2024 Extreme Tux Racer Team; ported for
 * tt-mesh-ui in December 2026. GPL-2.0-or-later.
 */
#include "etr_data.h"
#include "pack.h"
#include "../tt_sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int isqrt(uint32_t v);

const etr_course_t *etr_cur = &etr_courses[0];
uint8_t *etr_surf;
int8_t *etr_nml;
static etr_course_t loaded;                         /* a course from the pack, and its data */
static uint8_t *blob;

typedef struct { int32_t x, y, z; } sum_t;

void course_free(void) { free(etr_surf); free(etr_nml); free(blob); etr_surf = 0; etr_nml = 0; blob = 0; etr_cur = &etr_courses[0]; }

static inline int32_t slope(int32_t v) { return v > 40960 ? 40960 : v < -40960 ? -40960 : v; }

/* normal of a triangle from its slopes (Q12), added to its three vertices */
static void add(sum_t *a, sum_t *b, sum_t *c, int32_t sx, int32_t sz)
{
    int32_t k = (1 << 26) / isqrt((uint32_t)(sx * sx) + (uint32_t)(sz * sz) + (1u << 24));
    int32_t x = (sx * k) >> 14, y = (4096 * k) >> 14, z = (sz * k) >> 14;
    a->x += x; a->y += y; a->z += z;
    b->x += x; b->y += y; b->z += z;
    c->x += x; c->y += y; c->z += z;
}

static void finish_row(const sum_t *s, int row)
{
    int nx = etr_cur->nx, i = row * nx;
    for(int c = 0; c < nx; c++, i++, s++) {
        int l = isqrt((uint32_t)(s->x * s->x) + (uint32_t)(s->y * s->y) + (uint32_t)(s->z * s->z));
        int x = s->x * 4096 / l, y = s->y * 4096 / l, z = s->z * 4096 / l;
        etr_nml[2 * i] = (int8_t)((x * 127 + 2048) >> 12);
        etr_nml[2 * i + 1] = (int8_t)((z * 127 + 2048) >> 12);
        /* env/tuxracer/sunny: sun (1 1 0), fill light (-1 1 2) */
        int l0 = ((x + y) * 2896) >> 12, l1 = ((-x + y + 2 * z) * 1672) >> 12;
        int v = ((l0 > 0 ? l0 : 0) * 10 + (l1 > 0 ? l1 : 0) * 3) * 31 / 13;
        v = (v + 2048) >> 12;
        etr_surf[i] = (v > 31 ? 31 : v) | ((etr_cur->terr[i >> 2] >> (i & 3) * 2) & 3) << 5;
    }
}

/* sizes, items, heights and terrain, checked against the built-in table */
static const etr_course_t *from_pack(int n)
{
    char name[12];
    int32_t size, *h, fd = pack_open();
    if(fd < 0) return 0;
    snprintf(name, sizeof(name), "course%d", n);
    blob = pack_load(fd, name, &size);
    tt_close(fd);
    if(!blob) return 0;
    loaded = etr_courses[n];
    h = (int32_t *)blob;
    int nv = loaded.nx * loaded.ny, ni = loaded.nitems * (int)sizeof(etr_item_t);
    if(size < 12 + ni + nv + (nv + 3) / 4 || h[0] != loaded.nx || h[1] != loaded.ny || h[2] != loaded.nitems) return 0;
    loaded.items = (const etr_item_t *)(h + 3);
    loaded.elev = blob + 12 + ni;
    loaded.terr = loaded.elev + nv;
    return &loaded;
}

int course_load(int n)
{
    course_free();
    const etr_course_t *c = etr_courses[n].elev ? &etr_courses[n] : from_pack(n);
    if(!c) { course_free(); return -1; }
    int nx = c->nx, ny = c->ny;
    etr_cur = c;
    etr_surf = malloc(nx * ny);
    etr_nml = malloc(nx * ny * 2);
    sum_t *s = calloc(2 * nx, sizeof(*s));
    if(!etr_surf || !etr_nml || !s) { free(s); course_free(); return -1; }

    float cx = c->w / (nx - 1), cz = c->l / (ny - 1), k = c->scale / 255 * 4096;
    int32_t kx = (int32_t)(k / cx * 256), kz = (int32_t)(k / cz * 256);
    int32_t drop = (int32_t)(c->l / ny * tanf(c->angle * 3.14159265f / 180) / cz * 4096);
    const uint8_t *e = c->elev;
    sum_t *s0 = s, *s1 = s + nx;
    for(int y = 0; y < ny - 1; y++, e += nx) {
        const uint8_t *f = e + nx;
        for(int x = 0; x < nx - 1; x++) {               /* a b on this line, c d on the next */
            int32_t ab = slope(((e[x] - e[x + 1]) * kx) >> 8), cd = slope(((f[x] - f[x + 1]) * kx) >> 8);
            int32_t ac = slope((((f[x] - e[x]) * kz) >> 8) - drop), bd = slope((((f[x + 1] - e[x + 1]) * kz) >> 8) - drop);
            sum_t *A = &s0[x], *B = A + 1, *C = &s1[x], *D = C + 1;
            if(((x + y) & 1) == 0) { add(A, B, D, ab, bd); add(D, C, A, cd, ac); }
            else                   { add(A, B, C, ab, ac); add(D, C, B, cd, bd); }
        }
        finish_row(s0, y);
        sum_t *t = s0; s0 = s1; s1 = t;
        memset(s1, 0, nx * sizeof(*s1));
    }
    finish_row(s0, ny - 1);
    free(s);
    return 0;
}
