/*
 * phys.c - sliding physics of Extreme Tux Racer, ported to C and single precision for a CPU without FPU.
 *
 * From physics.cpp, course.cpp, racing.cpp and tux.cpp of Extreme Tux Racer 0.8.4:
 * Copyright (C) 1999-2001 Jasmin F. Patry (Tuxracer), 2010-2024 Extreme Tux Racer Team
 * Ported for tt-mesh-ui in December 2026. This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * Same forces, constants and ODE23 solver as the original. Differences: the ground is sampled once per
 * force evaluation, the air drag comes from a table, trees are tested as double cones instead of
 * polyhedra against every sphere of Tux, no wind.
 */
#include "phys.h"
#include "etr_data.h"
#include <math.h>
#include <string.h>

#define GRAV 9.81f
#define MASS 20.0f
#define MIN_SPEED 1.4f
#define MIN_FRICT_SPEED 2.8f
#define MAX_SURF_PEN 0.2f
#define PADDLING_DURATION 0.40f
#define JUMP_FORCE_DURATION 0.20f
#define MIN_STEP 0.01f
#define MAX_STEP 0.10f
#define DEG (3.14159265f / 180)

#define MAX_ITEMS 1200
#define NX etr_course.nx
#define NY etr_course.ny

racer_t tux;
float item_y[MAX_ITEMS];
uint8_t item_taken[MAX_ITEMS];

static const float friction[TR_KINDS] = { 0.35f, 0.7f, 0.2f }, depth[TR_KINDS] = { 0.11f, 0.01f, 0.03f };
static float cell_x, cell_z, inv_x, inv_z, row_drop, elev_k;       /* set by phys_start */
static float drag_t[65];                                            /* air force / speed², by speed (m/s) */

static inline float clampf(float a, float v, float b) { return v < a ? a : v > b ? b : v; }
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }

float v_len(vec_t a) { return sqrtf(v_dot(a, a)); }
vec_t v_norm(vec_t a) { float l = v_len(a); return l > 1e-9f ? v_mul(a, 1 / l) : a; }

/* v turned around the unit vector u, sine and cosine given (Rodrigues) */
static vec_t turn_sc(vec_t v, vec_t u, float s, float c)
{
    return v_add(v_add(v_mul(v, c), v_mul(v_cross(u, v), s)), v_mul(u, v_dot(u, v) * (1 - c)));
}
static vec_t turn_about(vec_t v, vec_t u, float deg) { return turn_sc(v, u, sinf(deg * DEG), cosf(deg * DEG)); }
static vec_t flatten(vec_t n, vec_t v) { return v_sub(v, v_mul(n, v_dot(n, v))); }

/* ------------------------------------------------------------ ground */

typedef struct { int i[3]; float w[3]; } bary_t;

static void find_cell(float x, float z, bary_t *b)
{
    float fx = clampf(0, x * inv_x, NX - 1), fy = clampf(0, -z * inv_z, NY - 1);
    int x0 = (int)fx, y0 = (int)fy;
    if(x0 > NX - 2) x0 = NX - 2;
    if(y0 > NY - 2) y0 = NY - 2;
    float u = fx - x0, v = fy - y0;
    int a = y0 * NX + x0, c = a + NX;                  /* a a+1 / c c+1 */
    if(((x0 + y0) & 1) == 0) {
        b->i[2] = c + 1;
        if(v < u) { b->i[0] = a; b->i[1] = a + 1; b->w[0] = 1 - u; b->w[1] = u - v; b->w[2] = v; }
        else      { b->i[0] = a; b->i[1] = c;     b->w[0] = 1 - v; b->w[1] = v - u; b->w[2] = u; }
    } else if(u + v < 1) {
        b->i[0] = a; b->i[1] = a + 1; b->i[2] = c; b->w[0] = 1 - u - v; b->w[1] = u; b->w[2] = v;
    } else {
        b->i[0] = c + 1; b->i[1] = c; b->i[2] = a + 1; b->w[0] = u + v - 1; b->w[1] = 1 - u; b->w[2] = 1 - v;
    }
}

static inline float vert_y(int i) { return (etr_elev[i] - 127) * elev_k - (i / NX) * row_drop; }

float phys_y(float x, float z)
{
    bary_t b;
    find_cell(x, z, &b);
    return b.w[0] * vert_y(b.i[0]) + b.w[1] * vert_y(b.i[1]) + b.w[2] * vert_y(b.i[2]);
}

int phys_terrain(float x, float z)
{
    bary_t b;
    find_cell(x, z, &b);
    int k = b.w[0] > b.w[1] ? (b.w[0] > b.w[2] ? 0 : 2) : b.w[1] > b.w[2] ? 1 : 2;
    return etr_surf[b.i[k]] >> 5;
}

typedef struct { float y, frict, depth; vec_t n; } ground_t;

static void ground_at(float x, float z, ground_t *g)
{
    bary_t b;
    find_cell(x, z, &b);
    vec_t p[3], sn = { 0, 0, 0 };
    g->y = g->frict = g->depth = 0;
    for(int k = 0; k < 3; k++) {
        int i = b.i[k], t = etr_surf[i] >> 5, r = i / NX;
        float w = b.w[k];
        p[k] = v3((i - r * NX) * cell_x, vert_y(i), -r * cell_z);
        g->y += w * p[k].y;
        g->frict += w * friction[t];
        g->depth += w * depth[t];
        float nx = etr_nml[2 * i] * (1 / 127.0f), nz = etr_nml[2 * i + 1] * (1 / 127.0f);
        sn = v_add(sn, v_mul(v3(nx, sqrtf(maxf(0.01f, 1 - nx * nx - nz * nz)), nz), w));
    }
    vec_t tn = v_norm(v_cross(v_sub(p[1], p[0]), v_sub(p[2], p[0])));
    if(tn.y < 0) tn = v_mul(tn, -1);
    float f = minf(maxf(0, minf(b.w[0], minf(b.w[1], b.w[2]))) / 0.05f, 1);
    g->n = f >= 1 ? tn : v_norm(v_add(v_mul(tn, f), v_mul(sn, 1 - f)));
}

/* ------------------------------------------------------------- items */

static int first_item(float d)           /* first item at distance d or farther */
{
    int a = 0, b = etr_nitems, k = d <= 0 ? 0 : (int)(d * 100);
    while(a < b) { int m = (a + b) / 2; if(etr_items[m].d < k) a = m + 1; else b = m; }
    return a;
}

static int tree_hit(vec_t pos, vec_t *tree)
{
    for(int i = first_item(-pos.z - 4.0f); i < etr_nitems && etr_items[i].d * 0.01f < 4.0f - pos.z; i++) {
        const etr_item_t *it = &etr_items[i];
        if(it->kind > IT_SHRUB) continue;
        float dx = pos.x - it->x * 0.01f, dz = pos.z + it->d * 0.01f, h = it->h * 0.01f, r = it->diam * 0.005f;
        float d2 = dx * dx + dz * dz;
        if(d2 > (r + 0.6f) * (r + 0.6f)) continue;
        float y = pos.y - item_y[i];                    /* widest part of the tree at Tux's height */
        if(y > h) continue;
        float lo = maxf(0, y), hi = maxf(0, y + 0.7f), y1 = 0.15f * h, k;
        if(hi < y1) k = hi / y1; else if(lo > y1) k = (h - lo) / (h - y1); else k = 1;
        r = r * k * 0.8f + 0.3f;
        if(d2 < r * r) { *tree = v3(it->x * 0.01f, 0, -it->d * 0.01f); return 1; }
    }
    return 0;
}

static void collide(vec_t pos, vec_t *vel)
{
    static float quiet;
    vec_t tree;
    if(!tree_hit(pos, &tree)) return;
    if(tux.time - quiet > 0.5f || tux.time < quiet) tux.hits++;
    quiet = tux.time;
    vec_t n = v_norm(v3(pos.x - tree.x, 0, pos.z - tree.z));
    float speed = v_len(*vel) * 0.8f;
    *vel = v_norm(*vel);
    float c = v_dot(*vel, n);
    if(c < 0) *vel = v_norm(v_add(*vel, v_mul(n, -(tux.airborne ? 0.5f : 1.5f) * c)));
    *vel = v_mul(*vel, maxf(speed, tux.finished ? 0 : MIN_SPEED));
}

static void collect(vec_t p)
{
    for(int i = first_item(-p.z - 1.3f); i < etr_nitems && etr_items[i].d * 0.01f < 1.3f - p.z; i++) {
        if(etr_items[i].kind != IT_HERRING || item_taken[i]) continue;
        float r = etr_items[i].diam * 0.005f + 0.7f;
        vec_t d = v_sub(p, v3(etr_items[i].x * 0.01f, item_y[i], -etr_items[i].d * 0.01f));
        if(v_dot(d, d) <= r * r) { item_taken[i] = 1; tux.herring++; }
    }
}

/* ------------------------------------------------------------ forces */

static quat_t q_mul(quat_t q, quat_t r)
{
    quat_t o = { q.y * r.z - q.z * r.y + r.w * q.x + q.w * r.x, q.z * r.x - q.x * r.z + r.w * q.y + q.w * r.y,
                 q.x * r.y - q.y * r.x + r.w * q.z + q.w * r.z, q.w * r.w - q.x * r.x - q.y * r.y - q.z * r.z };
    return o;
}
static vec_t q_turn(quat_t q, vec_t v)
{
    quat_t p = { v.x, v.y, v.z, 0 }, c = { -q.x, -q.y, -q.z, q.w };
    p = q_mul(q, q_mul(p, c));
    return v3(p.x, p.y, p.z);
}

static vec_t net_force(vec_t pos, vec_t vel)
{
    racer_t *t = &tux;
    ground_t g;
    ground_at(pos.x, pos.z, &g);
    float speed = v_len(vel), minspeed = t->finished ? 0 : MIN_SPEED, minfrict = t->finished ? 0 : MIN_FRICT_SPEED;
    vec_t dir = speed > 1e-6f ? v_mul(vel, -1 / speed) : v3(0, 0, 0);
    float dist = (pos.y - g.y) * g.n.y;                /* to the plane of the ground */
    t->airborne = dist > 0;

    vec_t f = v3(0, t->finished ? -500 : -GRAV * MASS, 0);

    if(dist <= -g.depth) {                             /* the snow is a spring, along the rolled normal */
        float comp = -dist - g.depth, nf = 0;
        vec_t roll = g.n, along = v_norm(flatten(g.n, vel));
        float a = t->turn * (t->braking ? 55 : 30) * minf(1, maxf(0, g.frict) / 0.35f)
                  * minf(1, maxf(0, speed - minspeed) / (6.0f - minspeed));
        if(a != 0) roll = turn_about(g.n, along, a);
        float sv = v_dot(vel, roll);
        nf = minf(comp, 0.05f) * 1500 + clampf(0, comp - 0.05f, 0.12f) * 3000 + maxf(0, comp - 0.17f) * 10000;
        nf = clampf(0, nf - sv * (comp <= 0.05f ? 1500 : 500), 3000);
        f = v_add(f, v_mul(roll, nf));
        if(speed > minfrict || t->finished) {
            float ff = minf(800, nf * g.frict), s = sinf(t->turn * 45 * DEG);
            if(fabsf(ff * s) > 400) s = (s < 0 ? -400 : 400) / ff;
            f = v_add(f, v_mul(turn_sc(dir, g.n, s, sqrtf(1 - s * s)), 1.15f * ff));
        }
    }

    if(t->begin_jump) {
        t->begin_jump = 0;
        t->jumping = !t->airborne;
        if(t->jumping) t->jump_start = t->time;
    }
    if(t->jumping && t->time - t->jump_start < JUMP_FORCE_DURATION) f.y += 294 + t->jump_amt * 294;
    else t->jumping = 0;

    if(t->finished) f = v_add(f, v_mul(dir, t->finish_speed * (t->airborne ? 20 : etr_course.finish_brake)));
    else if(!t->airborne && t->braking && speed > minfrict) f = v_add(f, v_mul(dir, g.frict * 200));

    float sp = minf(speed, 63.9f);
    int si = (int)sp;
    f = v_add(f, v_mul(dir, (drag_t[si] + (drag_t[si + 1] - drag_t[si]) * (sp - si)) * speed * speed));

    if(t->paddling && t->time - t->paddle_time >= PADDLING_DURATION) t->paddling = 0;
    if(t->paddling) {
        if(t->airborne) f = v_add(f, q_turn(t->orient, v3(0, 0, -MASS * GRAV / 4)));
        else f = v_add(f, v_mul(dir, -minf(122.5f, 122.5f * (16.667f - speed) / 16.667f * minf(1, g.frict / 0.35f))));
    }
    return f;
}

/* ------------------------------------------------------------ solver */

static float fit_step(float h, float speed) { return minf(clampf(MIN_STEP, h, 0.20f / maxf(speed, 0.1f)), MAX_STEP); }

static float cube_root(float v) { return v <= 0 ? 0 : expf(logf(v) / 3); }

/* Bogacki-Shampine 2(3) with a variable step, like the original's ode23 */
static void solve(float dt)
{
    racer_t *t = &tux;
    float h = t->ode_h > 0 ? t->ode_h : fit_step(dt, v_len(t->vel)), at = 0;
    vec_t p = t->pos, v = t->vel, f = t->force;
    for(int done = 0; !done;) {
        if(1.1f * h > dt - at) { h = dt - at; done = 1; }
        vec_t p1, v1;
        float err, tol;
        int failed = 0;
        for(;;) {
            float hm = h / MASS;
            vec_t kp0 = v_mul(v, h), kv0 = v_mul(f, hm);
            vec_t vt = v_add(v, v_mul(kv0, 0.5f));
            vec_t kp1 = v_mul(vt, h), kv1 = v_mul(net_force(v_add(p, v_mul(kp0, 0.5f)), vt), hm);
            vt = v_add(v, v_mul(kv1, 0.75f));
            vec_t kp2 = v_mul(vt, h), kv2 = v_mul(net_force(v_add(p, v_mul(kp1, 0.75f)), vt), hm);
#define SUM3(k0, k1, k2, a, b, c) v_add(v_add(v_mul(k0, a), v_mul(k1, b)), v_mul(k2, c))
            p1 = v_add(p, SUM3(kp0, kp1, kp2, 2 / 9.f, 1 / 3.f, 4 / 9.f));
            v1 = v_add(v, SUM3(kv0, kv1, kv2, 2 / 9.f, 1 / 3.f, 4 / 9.f));
            vec_t kp3 = v_mul(v1, h), f3 = net_force(p1, v1), kv3 = v_mul(f3, hm);
            float ep = v_len(v_sub(SUM3(kp0, kp1, kp2, -5 / 72.f, 1 / 12.f, 1 / 9.f), v_mul(kp3, 0.125f))) / 0.005f;
            float ev = v_len(v_sub(SUM3(kv0, kv1, kv2, -5 / 72.f, 1 / 12.f, 1 / 9.f), v_mul(kv3, 0.125f))) / 0.05f;
            err = maxf(ep, ev); tol = 1;
            if(err > tol && h > MIN_STEP + 1e-5f) {
                done = 0;
                h *= failed ? 0.5f : maxf(0.5f, 0.8f * cube_root(tol / err));
                failed = 1;
                h = fit_step(h, v_len(v));
            } else { f = f3; break; }               /* the last force is the next step's first */
        }
        at += h;
        p = p1; v = v1;
        if(!failed) { float k = 1.25f * cube_root(err / tol); h = k > 0.2f ? h / k : 5 * h; }
        h = fit_step(h, v_len(v));
        collide(p, &v);
        collect(p);
        if(at >= dt - 1e-5f) done = 1;
    }
    t->ode_h = h;
    t->force = f;
    t->way += v_len(v_sub(p, t->pos));
    t->pos = p; t->vel = v;
}

/* ------------------------------------------------------- orientation */

static quat_t q_from_axes(vec_t x, vec_t y, vec_t z)
{
    float m[3][3] = { { x.x, x.y, x.z }, { y.x, y.y, y.z }, { z.x, z.y, z.z } }, tr = m[0][0] + m[1][1] + m[2][2], q[4];
    if(tr > 0) {
        float s = sqrtf(tr + 1), k = 0.5f / s;
        q[3] = 0.5f * s; q[0] = (m[1][2] - m[2][1]) * k; q[1] = (m[2][0] - m[0][2]) * k; q[2] = (m[0][1] - m[1][0]) * k;
    } else {
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if(m[2][2] > m[i][i]) i = 2;
        int j = (i + 1) % 3, k = (j + 1) % 3;
        float s = sqrtf(m[i][i] - m[j][j] - m[k][k] + 1), r = s != 0 ? 0.5f / s : 0;
        q[i] = s * 0.5f; q[3] = (m[j][k] - m[k][j]) * r; q[j] = (m[i][j] + m[j][i]) * r; q[k] = (m[i][k] + m[k][i]) * r;
    }
    quat_t o = { q[0], q[1], q[2], q[3] };
    return o;
}

static void orient(float dt, float dist, vec_t n)
{
    racer_t *t = &tux;
    vec_t y, z;
    if(dist > 0) { y = v_norm(t->vel); z = v_norm(flatten(y, v3(0, -1, 0))); }
    else { z = v_mul(n, -1); y = v_norm(flatten(n, t->vel)); }
    z = turn_about(z, v_norm(flatten(z, t->vel)), t->turn * (t->braking ? 55 : 30));
    quat_t q = q_from_axes(v_cross(y, z), y, z), *o = &t->orient;
    if(!t->orient_ok) { t->orient_ok = 1; *o = q; }
    float k = minf(dt / (dist > 0 ? 0.5f : 0.14f), 1);
    if(o->x * q.x + o->y * q.y + o->z * q.z + o->w * q.w < 0) { q.x = -q.x; q.y = -q.y; q.z = -q.z; q.w = -q.w; }
    q.x = o->x + (q.x - o->x) * k; q.y = o->y + (q.y - o->y) * k; q.z = o->z + (q.z - o->z) * k; q.w = o->w + (q.w - o->w) * k;
    float l = 1 / sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    o->x = q.x * l; o->y = q.y * l; o->z = q.z * l; o->w = q.w * l;
}

/* -------------------------------------------------------------- race */

void phys_start(void)
{
    racer_t *t = &tux;
    memset(t, 0, sizeof(*t));
    memset(item_taken, 0, sizeof(item_taken));
    cell_x = etr_course.w / (NX - 1); cell_z = etr_course.l / (NY - 1);
    inv_x = 1 / cell_x; inv_z = 1 / cell_z;
    row_drop = etr_course.l / NY * tanf(etr_course.angle * DEG);
    elev_k = etr_course.scale / 255;
    for(int i = 0; i < etr_nitems && i < MAX_ITEMS; i++) item_y[i] = phys_y(etr_items[i].x * 0.01f, -etr_items[i].d * 0.01f);

    /* 0.104 * drag coefficient(Reynolds number) * speed: 10^(piecewise linear in log10 Re) */
    static const float lg[] = { -1, 0, 1, 2, 3, 4, 5, 6 }, dr[] = { 2.25f, 1.35f, 0.6f, 0, -0.35f, -0.45f, -0.33f, -0.9f };
    for(int s = 0; s <= 64; s++) {
        float l = log10f(34600 * maxf(s, 0.5f));
        int i = l >= 6 ? 6 : (int)l + 1;
        drag_t[s] = 0.104f * powf(10, dr[i] + (dr[i + 1] - dr[i]) * (l - lg[i]));
    }

    t->pos = v3(etr_course.startx, 0, -etr_course.starty);
    ground_t g;
    ground_at(t->pos.x, t->pos.z, &g);
    t->pos.y = g.y;
    t->vel = v_mul(v3(g.n.x, g.n.z, -g.n.y), 3.0f);  /* the normal turned by -90 degrees around x */
    t->ode_h = -1;
    orient(0.01f, 0, g.n);
}

static void controls(const control_t *c, float dt)
{
    racer_t *t = &tux;
    t->turn = c->turn;
    if(c->turn != 0) t->turn_anim = clampf(-1, t->turn_anim + c->turn * 2 * dt, 1);
    else t->turn_anim *= dt < 0.2f ? 1 - dt / 0.2f : 0;
    t->braking = c->brake;
    if(c->paddle && !t->paddling) { t->paddling = 1; t->paddle_time = t->time; }
    if(t->charging) t->jump_amt = minf(1, t->time - t->charge_start);
    else if(!t->jumping) t->jump_amt = 0;
    if(c->charge && !t->charging && !t->jumping) { t->charging = 1; t->charge_start = t->time; }
    if(!c->charge && t->charging) { t->charging = 0; t->begin_jump = 1; }
}

void phys_step(const control_t *c, float dt)
{
    racer_t *t = &tux;
    static const control_t none;
    controls(t->finished ? &none : c, dt);
    solve(dt);

    ground_t g;
    ground_at(t->pos.x, t->pos.z, &g);
    float dist = (t->pos.y - g.y) * g.n.y, speed = v_len(t->vel);
    if(!t->finished && speed < MIN_SPEED) t->vel = v_mul(v_norm(t->vel), MIN_SPEED);
    if(dist < -MAX_SURF_PEN) t->pos = v_add(t->pos, v_mul(g.n, -MAX_SURF_PEN - dist));
    float edge = (etr_course.w - etr_course.play_w) / 2;
    t->pos.x = clampf(edge, t->pos.x, etr_course.w - edge);
    if(t->pos.z > 0) t->pos.z = 0;
    if(!t->finished && -t->pos.z >= etr_course.play_l) { t->finished = 1; t->finish_speed = speed; }
    orient(dt, dist, g.n);
    if(!t->finished) t->time += dt;
}

/* ------------------------------------------------------------ joints */

static void m_mul(float *o, const float *a, const float *b)
{
    for(int r = 0; r < 3; r++)
        for(int c = 0; c < 4; c++)
            o[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0);
}

static void m_rot(float *m, int axis, float deg)       /* m = m * rotation around y (1) or z (2) */
{
    float s = sinf(deg * DEG), c = cosf(deg * DEG);
    int i = axis == 1 ? 2 : 0, j = axis == 1 ? 0 : 1;
    for(int r = 0; r < 12; r += 4) {
        float a = m[r + i], b = m[r + j];
        m[r + i] = a * c + b * s; m[r + j] = b * c - a * s;
    }
}

void phys_bones(float out[][12])
{
    racer_t *t = &tux;
    float speed = v_len(t->vel), ta = t->turn_anim, pad = 0, flap = 0;
    if(t->paddling) { float k = (t->time - t->paddle_time) / PADDLING_DURATION; if(t->airborne) flap = k; else pad = k; }
    if(t->jumping) flap = (t->time - t->jump_start) / JUMP_FORCE_DURATION;
    quat_t inv = { -t->orient.x, -t->orient.y, -t->orient.z, t->orient.w };
    float force = clampf(-20, -q_turn(inv, t->force).z / 300, 20), sp = sinf(pad * 3.14159265f);
    float arm = (t->braking ? 30 : 0) + 35 * sp, ext = 30 * sp, kick = 20 * sinf(pad * 6.2831853f), leg = ta * 10;
    float fl = 30 * (0.5f + 0.5f * sinf(3.14159265f * flap * 6 - 1.5707963f));

    float rz[ETR_NBONES] = { 0 }, ry[ETR_NBONES] = { 0 };
    rz[B_LSHLDR] = minf(arm + maxf(-ta, 0) * 30, 30) + fl; ry[B_LSHLDR] = -ext;
    rz[B_RSHLDR] = minf(arm + maxf(ta, 0) * 30, 30) + fl;  ry[B_RSHLDR] = ext;
    rz[B_LHIP] = -20 + leg + force; rz[B_RHIP] = -20 - leg + force;
    rz[B_LKNEE] = -10 + leg - minf(35, speed) + kick + force;
    rz[B_RKNEE] = -10 - leg - minf(35, speed) - kick + force;
    rz[B_LANKLE] = rz[B_RANKLE] = -20 + minf(50, speed);
    rz[B_TAIL] = ta * 20; rz[B_NECK] = -50; rz[B_HEAD] = -30; ry[B_HEAD] = -ta * 70;

    vec_t x = q_turn(t->orient, v3(1, 0, 0)), y = q_turn(t->orient, v3(0, 1, 0)), z = q_turn(t->orient, v3(0, 0, 1));
    float root[12] = { x.x, y.x, z.x, 0, x.y, y.y, z.y, 0.36f, x.z, y.z, z.z, 0 };
    memcpy(out[0], root, sizeof(root));
    for(int i = 1; i < ETR_NBONES; i++) {
        m_mul(out[i], out[etr_bones[i].parent], etr_bones[i].m);
        if(rz[i] != 0) m_rot(out[i], 2, rz[i]);
        if(ry[i] != 0) m_rot(out[i], 1, ry[i]);
    }
}
