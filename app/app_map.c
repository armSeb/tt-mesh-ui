/*
 * app_map.c - "Carte": vector map (TTMAP files made by tools/mkmap) with the GPS
 * position. Tiles are drawn by map/ttmap.c in a separate process (map_proc.c)
 * into a shared cache of 32 tiles (256x256 RGB565), one at a time, nearest to
 * the centre first; the view itself only blits cached tiles, so the map keeps
 * following the finger while tiles come in. Until a tile is ready, it is shown
 * as a preview cut from the previous zoom (enlarged, or reduced from the four
 * tiles below it).
 */
#include "ui_common.h"
#include "gps.h"
#include "hw.h"
#include "power.h"
#include "tt_sys.h"
#include "map_proc.h"
#include "map/ttmap.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define NCACHE   MAPR_SLOTS
#define VIEW_W   SCR_W
#define VIEW_H   CONTENT_H
#define PLACEHOLDER lv_color_hex(0xE8E6E1)
#define PLACEHOLDER_565 0xE73C                  /* same colour, RGB565 */
#define PREVIEW_UP 4                            /* look for a preview up to 4 zooms above */

typedef struct {
    int z; int32_t x, y;                        /* z < 0: free */
    uint32_t used;
    uint8_t preview;                            /* scaled from another zoom, still to render */
    uint8_t pending;                            /* being rendered by the map process */
    lv_image_dsc_t dsc;
} ctile_t;

static ctile_t cache[NCACHE];
static uint32_t use_ctr;
static int have_map, inflight;
static ttmap_info_t info;
static char map_path[200];
static int z = 15;
static int32_t cx, cy;                    /* view centre, world pixels at zoom z */
static int follow = 1, have_view;
static lv_obj_t *m_view, *m_zoom, *m_msg, *m_follow, *m_scale, *m_bench;

/* benchmark (gauge button): re-render the visible tiles, one by one */
static struct { int n, done; int32_t x[8], y[8]; int bz; uint32_t total, worst, edges; } bench;

/* --------------------------------------------------------------- map file */

static int is_ttm(const char *n)
{
    int l = strlen(n);
    if(l <= 4 || strcmp(n + l - 4, ".ttm")) return 0;
    int i = l - 5;                  /* france.2.ttm: a further part of france.ttm, opened with it */
    while(i > 0 && n[i] >= '0' && n[i] <= '9') i--;
    return !(i > 0 && i < l - 5 && n[i] == '.');
}

static int find_in(const char *dir)
{
    int fd = tt_open(dir, TT_O_RDONLY | TT_O_DIRECTORY);
    if(fd < 0) return 0;
    static char dbuf[2048];
    int n, found = 0;
    while(!found && (n = tt_getdents(fd, dbuf, sizeof(dbuf))) > 0) {
        for(int off = 0; off < n;) {
            struct tt_dirent *d = (struct tt_dirent *)(dbuf + off);
            off += d->d_reclen;
            if(is_ttm(d->d_name)) {
                snprintf(map_path, sizeof(map_path), "%s/%s", dir, d->d_name);
                found = 1;
                break;
            }
        }
    }
    tt_close(fd);
    return found;
}

static void open_map(void)
{
    if(have_map) return;
    if(!find_in(APP_DIR "/maps") && !find_in("/mnt/sdcard")) return;
    ttmap_t *m = ttmap_open(map_path);  /* only for its info: the map process renders */
    if(!m) return;
    ttmap_info(m, &info);
    ttmap_close(m);
    for(int i = 0; i < NCACHE; i++) {
        uint16_t *px = mapr_pixels(i);
        if(!px) return;
        cache[i].z = -1;
        lv_image_dsc_t *d = &cache[i].dsc;
        memset(d, 0, sizeof(*d));
        d->header.magic = LV_IMAGE_HEADER_MAGIC;
        d->header.cf = LV_COLOR_FORMAT_RGB565;
        d->header.w = TM_TILE; d->header.h = TM_TILE;
        d->header.stride = TM_TILE * 2;
        d->data_size = TM_TILE * TM_TILE * 2;
        d->data = (const uint8_t *)px;
    }
    have_map = 1;
}

/* ------------------------------------------------------------------ view */

static void gps_px(int zz, int32_t *x, int32_t *y)
{
    ttmap_lonlat_to_px(gps.lon_e6, gps.lat_e6, zz, x, y);
}

static int32_t zshift(int32_t v, int from, int to)   /* world px between zooms */
{
    return to >= from ? v << (to - from) : v >> (from - to);
}

static int gps_on_map(void)
{
    if(!gps.valid || !have_map) return 0;
    int32_t x, y; gps_px(info.zmax, &x, &y);
    return x >= info.bx0 && x <= info.bx1 && y >= info.by0 && y <= info.by1;
}

static void default_view(void)
{
    if(have_view || !have_map) return;
    if(gps_on_map()) { z = info.zmax - 1; gps_px(z, &cx, &cy); }
    else {
        z = info.zmax - 3;
        cx = zshift(info.bx0 / 2 + info.bx1 / 2, info.zmax, z);
        cy = zshift(info.by0 / 2 + info.by1 / 2, info.zmax, z);
        follow = 0;
    }
    have_view = 1;
}

/* tile to show: rendered or preview (not one being rendered into) */
static ctile_t *find_tile(int zz, int32_t x, int32_t y)
{
    ctile_t *p = 0;
    for(int i = 0; i < NCACHE; i++) {
        ctile_t *c = &cache[i];
        if(c->z != zz || c->x != x || c->y != y || c->pending) continue;
        if(!c->preview) return c;
        p = c;
    }
    return p;
}

static ctile_t *find_real(int zz, int32_t x, int32_t y)
{
    ctile_t *c = find_tile(zz, x, y);
    return c && !c->preview ? c : 0;
}

static int is_pending(int zz, int32_t x, int32_t y)
{
    for(int i = 0; i < NCACHE; i++)
        if(cache[i].pending && cache[i].z == zz && cache[i].x == x && cache[i].y == y) return 1;
    return 0;
}

typedef struct { int32_t x0, y0, x1, y1; } trange_t;

static trange_t visible_tiles(int grow)
{
    int32_t ox = cx - VIEW_W / 2, oy = cy - VIEW_H / 2;
    trange_t r = { (ox >> 8) - grow, (oy >> 8) - grow,
                   ((ox + VIEW_W - 1) >> 8) + grow, ((oy + VIEW_H - 1) >> 8) + grow };
    return r;
}

static int on_screen(const ctile_t *c)
{
    trange_t v = visible_tiles(0);
    return c->z == z && c->x >= v.x0 && c->x <= v.x1 && c->y >= v.y0 && c->y <= v.y1;
}

/* least recently used slot that is neither on screen nor being rendered */
static ctile_t *free_slot(void)
{
    ctile_t *slot = 0;
    for(int i = 0; i < NCACHE; i++) {
        ctile_t *c = &cache[i];
        if(c->pending || (c->z >= 0 && on_screen(c))) continue;
        if(c->z < 0) return c;
        if(!slot || c->used < slot->used) slot = c;
    }
    return slot;
}

static uint16_t *slot_px(const ctile_t *c) { return (uint16_t *)c->dsc.data; }

/* preview of a missing tile: enlarged from a tile 1..4 zooms above, or reduced
 * from the four tiles of the zoom below (what was on screen before a zoom) */
static int make_preview(int32_t tx, int32_t ty)
{
    const ctile_t *src = 0; int k = 0;
    for(k = 1; k <= PREVIEW_UP && k <= z && !src; k++) src = find_real(z - k, tx >> k, ty >> k);
    k--;
    if(!src && z > 0) { k = 1; src = find_tile(z - 1, tx >> 1, ty >> 1); }   /* quick zooms: preview of a preview */
    const ctile_t *kid[4] = { 0 };
    int nkid = 0;
    if(!src)
        for(int i = 0; i < 4; i++)
            if((kid[i] = find_tile(z + 1, 2 * tx + (i & 1), 2 * ty + (i >> 1)))) nkid++;
    if(!src && !nkid) return 0;
    ctile_t *d = free_slot();
    if(!d) return 0;
    uint16_t *o = slot_px(d);
    if(src) {
        int n = TM_TILE >> k, m = (1 << k) - 1;
        const uint16_t *s = slot_px(src) + (ty & m) * n * TM_TILE + (tx & m) * n;
        for(int y = 0; y < TM_TILE; y++) {
            const uint16_t *sr = s + (y >> k) * TM_TILE;
            uint16_t *orow = o + y * TM_TILE;
            for(int x = 0; x < TM_TILE; x++) orow[x] = sr[x >> k];
        }
    } else {
        for(int i = 0; i < 4; i++) {
            uint16_t *q = o + (i >> 1) * 128 * TM_TILE + (i & 1) * 128;
            if(!kid[i]) {
                for(int y = 0; y < 128; y++)
                    for(int x = 0; x < 128; x++) q[y * TM_TILE + x] = PLACEHOLDER_565;
                continue;
            }
            const uint16_t *s = slot_px(kid[i]);
            for(int y = 0; y < 128; y++) {
                const uint16_t *a = s + 2 * y * TM_TILE, *b = a + TM_TILE;
                for(int x = 0; x < 128; x++) {   /* mean of 2x2 pixels, per 565 channel */
                    uint32_t p0 = a[2 * x], p1 = a[2 * x + 1], p2 = b[2 * x], p3 = b[2 * x + 1];
                    uint32_t rb = (p0 & 0xF81F) + (p1 & 0xF81F) + (p2 & 0xF81F) + (p3 & 0xF81F);
                    uint32_t g = (p0 & 0x07E0) + (p1 & 0x07E0) + (p2 & 0x07E0) + (p3 & 0x07E0);
                    q[y * TM_TILE + x] = ((rb >> 2) & 0xF81F) | ((g >> 2) & 0x07E0);
                }
            }
        }
    }
    d->z = z; d->x = tx; d->y = ty; d->preview = 1; d->pending = 0; d->used = ++use_ctr;
    return 1;
}

static void make_previews(void)
{
    if(!have_map) return;
    trange_t v = visible_tiles(0);
    int made = 0;
    for(int32_t ty = v.y0; ty <= v.y1; ty++)
        for(int32_t tx = v.x0; tx <= v.x1; tx++)
            if(tx >= 0 && ty >= 0 && !find_tile(z, tx, ty)) made |= make_preview(tx, ty);
    if(made) lv_obj_invalidate(m_view);
}

static void view_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(m_view, &a);
    lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
    r.bg_color = PLACEHOLDER;
    if(!have_map) { lv_draw_rect(layer, &r, &a); return; }
    int32_t ox = cx - VIEW_W / 2, oy = cy - VIEW_H / 2;
    for(int32_t ty = oy >> 8; ty <= (oy + VIEW_H - 1) >> 8; ty++)
        for(int32_t tx = ox >> 8; tx <= (ox + VIEW_W - 1) >> 8; tx++) {
            lv_area_t t = { a.x1 + tx * TM_TILE - ox, a.y1 + ty * TM_TILE - oy, 0, 0 };
            t.x2 = t.x1 + TM_TILE - 1; t.y2 = t.y1 + TM_TILE - 1;
            ctile_t *c = find_tile(z, tx, ty);
            if(c) {
                lv_draw_image_dsc_t d; lv_draw_image_dsc_init(&d);
                d.src = &c->dsc;
                lv_draw_image(layer, &d, &t);
                c->used = ++use_ctr;
            } else lv_draw_rect(layer, &r, &t);
        }
    /* GPS position: blue dot + heading arrow */
    if(gps.valid) {
        int32_t gx, gy; gps_px(z, &gx, &gy);
        int px = a.x1 + gx - ox, py = a.y1 + gy - oy;
        if(px > a.x1 - 20 && px < a.x2 + 20 && py > a.y1 - 20 && py < a.y2 + 20) {
            lv_draw_rect_dsc_t c; lv_draw_rect_dsc_init(&c);
            c.radius = LV_RADIUS_CIRCLE;
            c.bg_color = lv_color_white();
            lv_area_t o = { px - 9, py - 9, px + 9, py + 9 };
            lv_draw_rect(layer, &c, &o);
            c.bg_color = lv_color_hex(0x1f6feb);
            lv_area_t in = { px - 6, py - 6, px + 6, py + 6 };
            lv_draw_rect(layer, &c, &in);
            if(gps.speed_dkmh > 20) {                     /* moving: show the heading */
                double h = gps.course_d * M_PI / 1800.0, s = sin(h), k = cos(h);
                lv_draw_triangle_dsc_t tr; lv_draw_triangle_dsc_init(&tr);
                tr.bg_color = lv_color_hex(0x1f6feb);
                tr.p[0].x = px + 18 * s;      tr.p[0].y = py - 18 * k;
                tr.p[1].x = px + 7 * k;       tr.p[1].y = py + 7 * s;
                tr.p[2].x = px - 7 * k;       tr.p[2].y = py - 7 * s;
                lv_draw_triangle(layer, &tr);
            }
        }
    }
}

static void bench_done(void)
{
    int n = bench.n;
    lv_label_set_text_fmt(m_bench, TR("z%d : %d tuiles en %u ms\nmoyenne %u ms, pire %u ms\n%u arêtes", "z%d: %d tiles in %u ms\nmean %u ms, worst %u ms\n%u edges"),
                          bench.bz, n, (unsigned)bench.total, (unsigned)(n ? bench.total / n : 0),
                          (unsigned)bench.worst, (unsigned)bench.edges);
    lv_obj_remove_flag(m_bench, LV_OBJ_FLAG_HIDDEN);
    bench.n = bench.done = 0;
}

static void tile_done(const mapr_result_t *r)
{
    inflight = 0;
    ctile_t *c = &cache[r->slot];
    c->pending = 0;
    if(r->err == -2) { c->z = -1; return; }       /* no map in the process */
    c->z = r->z; c->x = r->x; c->y = r->y; c->preview = 0; c->used = ++use_ctr;
    for(int i = 0; i < NCACHE; i++) {              /* its preview is no longer needed */
        ctile_t *p = &cache[i];
        if(p != c && p->z == r->z && p->x == r->x && p->y == r->y) p->z = -1;
    }
    if(bench.n && r->z == bench.bz) {
        bench.total += r->ms; bench.edges += r->st.edges;
        if(r->ms > bench.worst) bench.worst = r->ms;
        if(++bench.done == bench.n) bench_done();
    }
    if(r->z == z) lv_obj_invalidate(m_view);
}

static void tile_send(ctile_t *slot, int zz, int32_t x, int32_t y)
{
    slot->pending = 1;
    slot->z = zz; slot->x = x; slot->y = y; slot->preview = 0; slot->used = ++use_ctr;
    if(mapr_request(map_path, slot - cache, zz, x, y) == 0) inflight = 1;
    else slot->pending = 0, slot->z = -1;
}

/* every 20 ms: collect a finished tile, make previews, ask for the next tile:
 * visible ones nearest to the centre first, then the ring around the view */
static void render_step(lv_timer_t *t)
{
    (void)t;
    mapr_result_t r;
    if(inflight && mapr_poll(&r)) tile_done(&r);
    if(!have_map || pm_screen_off() || !ui_app_visible(&app_map)) return;
    make_previews();
    if(inflight) return;
    if(bench.n && bench.done < bench.n) {          /* re-render in place: same pixels */
        if(bench.bz != z) { bench.n = bench.done = 0; return; }
        int i = bench.done;
        ctile_t *c = find_real(z, bench.x[i], bench.y[i]);
        if(c) {                                    /* on screen: never picked by free_slot() */
            if(mapr_request(map_path, c - cache, z, bench.x[i], bench.y[i]) == 0) inflight = 1;
        } else if((c = free_slot())) tile_send(c, z, bench.x[i], bench.y[i]);
        return;
    }
    int32_t best_x = 0, best_y = 0, best_d = 1 << 30;
    for(int ring = 0; ring < 2 && best_d == 1 << 30; ring++) {
        trange_t v = visible_tiles(ring);
        for(int32_t ty = v.y0; ty <= v.y1; ty++)
            for(int32_t tx = v.x0; tx <= v.x1; tx++) {
                if(tx < 0 || ty < 0 || find_real(z, tx, ty) || is_pending(z, tx, ty)) continue;
                int32_t dx = tx * TM_TILE + 128 - cx, dy = ty * TM_TILE + 128 - cy;
                int32_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
                if(d < best_d) { best_d = d; best_x = tx; best_y = ty; }
            }
    }
    if(best_d == 1 << 30) return;
    ctile_t *slot = free_slot();
    if(slot) tile_send(slot, z, best_x, best_y);
}

static void update_labels(void)
{
    lv_label_set_text_fmt(m_zoom, "z%d", z);
    /* scale bar text: a round distance about 70 px long */
    double lat = gps.valid ? gps.lat_e6 * 1e-6 : 0;
    if(!gps.valid && have_map) {
        double n = M_PI - 2.0 * M_PI * (double)(info.by0 / 2 + info.by1 / 2) / (256.0 * (1 << info.zmax));
        lat = atan(sinh(n)) * 180.0 / M_PI;
    }
    double mpp = 156543.034 * cos(lat * M_PI / 180.0) / (double)(1u << z);
    static const int steps[] = { 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000 };
    int d = steps[0];
    for(unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) if(steps[i] / mpp <= 80) d = steps[i];
    int w = (int)(d / mpp);
    lv_obj_set_width(m_scale, w < 10 ? 10 : w);
    if(d >= 1000) lv_label_set_text_fmt(lv_obj_get_child(m_scale, 0), "%d km", d / 1000);
    else lv_label_set_text_fmt(lv_obj_get_child(m_scale, 0), "%d m", d);
    lv_obj_set_style_bg_color(m_follow, follow ? COL_ACCENT : lv_color_white(), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(m_follow, 0), follow ? lv_color_white() : lv_color_hex(0x333333), 0);
}

static void set_zoom(int nz)
{
    int lo = info.zmin, hi = info.zmax + 2;
    if(nz < lo) nz = lo;
    if(nz > hi) nz = hi;
    if(nz == z) return;
    cx = zshift(cx, z, nz); cy = zshift(cy, z, nz);
    z = nz;
    update_labels();
    make_previews();
    lv_obj_invalidate(m_view);
}

/* benchmark: re-render every tile of the current view, in the map process,
 * and show the render times (measured there) */
static void bench_cb(lv_event_t *e)
{
    (void)e;
    if(!have_map || bench.n) return;
    trange_t v = visible_tiles(0);
    memset(&bench, 0, sizeof(bench));
    bench.bz = z;
    for(int32_t ty = v.y0; ty <= v.y1; ty++)
        for(int32_t tx = v.x0; tx <= v.x1; tx++)
            if(tx >= 0 && ty >= 0 && bench.n < 8) { bench.x[bench.n] = tx; bench.y[bench.n] = ty; bench.n++; }
    lv_label_set_text(m_bench, TR("mesure…", "measuring…"));
    lv_obj_remove_flag(m_bench, LV_OBJ_FLAG_HIDDEN);
}

static void bench_hide(lv_event_t *e) { (void)e; lv_obj_add_flag(m_bench, LV_OBJ_FLAG_HIDDEN); }

static void zoom_in(lv_event_t *e) { (void)e; set_zoom(z + 1); }
static void zoom_out(lv_event_t *e) { (void)e; set_zoom(z - 1); }

static void follow_cb(lv_event_t *e)
{
    (void)e;
    follow = 1;
    if(gps_on_map()) { gps_px(z, &cx, &cy); lv_obj_invalidate(m_view); }
    update_labels();
}

static void view_input(lv_event_t *e)
{
    lv_point_t v;
    lv_indev_get_vect(lv_indev_active(), &v);
    if(!v.x && !v.y) return;
    cx -= v.x; cy -= v.y;
    if(follow) { follow = 0; update_labels(); }
    lv_obj_invalidate(m_view);
    (void)e;
}

static lv_obj_t *map_button(lv_obj_t *p, const char *sym, lv_align_t al, int x, int y, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, 44, 44);
    lv_obj_align(b, al, x, y);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_bg_color(b, lv_color_white(), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xdddddd), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(b, 6, 0);
    lv_obj_set_style_shadow_opa(b, LV_OPA_30, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_t *l = ui_label(b, &tt_font_20, lv_color_hex(0x333333), sym);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void map_build(lv_obj_t *p)
{
    m_view = ui_plain(p);
    lv_obj_set_size(m_view, VIEW_W, VIEW_H);
    lv_obj_add_flag(m_view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m_view, view_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(m_view, view_input, LV_EVENT_PRESSING, NULL);

    map_button(p, LV_SYMBOL_PLUS, LV_ALIGN_TOP_RIGHT, -6, 6, zoom_in);
    map_button(p, LV_SYMBOL_MINUS, LV_ALIGN_TOP_RIGHT, -6, 56, zoom_out);
    m_follow = map_button(p, LV_SYMBOL_GPS, LV_ALIGN_BOTTOM_RIGHT, -6, -6, follow_cb);
    map_button(p, ICON_GAUGE, LV_ALIGN_TOP_LEFT, 6, 6, bench_cb);
    m_bench = ui_label(p, &tt_font_14, COL_TEXT, "");
    lv_obj_set_style_bg_color(m_bench, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(m_bench, LV_OPA_90, 0);
    lv_obj_set_style_pad_all(m_bench, 8, 0);
    lv_obj_set_style_radius(m_bench, 8, 0);
    lv_obj_align(m_bench, LV_ALIGN_TOP_LEFT, 56, 6);
    lv_obj_add_flag(m_bench, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m_bench, bench_hide, LV_EVENT_CLICKED, NULL);

    m_zoom = ui_label(p, &tt_font_12, lv_color_hex(0x333333), "");
    lv_obj_align(m_zoom, LV_ALIGN_BOTTOM_LEFT, 6, -22);
    lv_obj_t *attr = ui_label(p, &tt_font_12, lv_color_hex(0x333333), TR("© contributeurs OpenStreetMap", "© OpenStreetMap contributors"));
    lv_obj_set_style_bg_color(attr, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(attr, LV_OPA_70, 0);
    lv_obj_set_style_pad_hor(attr, 3, 0);
    lv_obj_align(attr, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    m_scale = ui_plain(p);
    lv_obj_set_height(m_scale, 14);
    lv_obj_set_style_border_width(m_scale, 2, 0);
    lv_obj_set_style_border_side(m_scale, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(m_scale, lv_color_hex(0x333333), 0);
    lv_obj_add_flag(m_scale, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_align(m_scale, LV_ALIGN_BOTTOM_LEFT, 34, -20);
    lv_obj_t *sl = ui_label(m_scale, &tt_font_12, lv_color_hex(0x333333), "");
    lv_obj_align(sl, LV_ALIGN_TOP_MID, 0, -2);

    m_msg = ui_label(p, &tt_font_14, COL_TEXT, "");
    lv_obj_set_width(m_msg, 280);
    lv_obj_set_style_text_align(m_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(m_msg, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(m_msg, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(m_msg, 10, 0);
    lv_obj_set_style_radius(m_msg, 8, 0);
    lv_obj_center(m_msg);

    lv_timer_create(render_step, 20, NULL);
}

static void map_show(void)
{
    open_map();
    if(!have_map) {
        lv_label_set_text(m_msg, TR(LV_SYMBOL_WARNING "  Aucune carte\n\nCopiez un fichier .ttm (fait avec "
                                    "tools/mkmap) dans tt-mesh-ui/maps ou à la racine de la carte SD.",
                                    LV_SYMBOL_WARNING "  No map\n\nCopy a .ttm file (made with "
                                    "tools/mkmap) to tt-mesh-ui/maps or to the root of the SD card."));
        lv_obj_remove_flag(m_msg, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(m_msg, LV_OBJ_FLAG_HIDDEN);
    default_view();
    update_labels();
    lv_obj_invalidate(m_view);
}

static void map_tick(void)
{
    if(!have_map) { map_show(); return; }
    if(follow && gps_on_map()) {
        int32_t x, y; gps_px(z, &x, &y);
        if(x != cx || y != cy) { cx = x; cy = y; }
    }
    if(gps.valid) lv_obj_invalidate(m_view);      /* position marker */
}

const app_t app_map = { ICON_GLOBE, "Carte", "Map", 0x0e7490, map_build, map_tick, map_show };
