/*
 * app_map.c - "Carte": vector map (TTMAP files made by tools/mkmap) with the GPS
 * position. Tiles are drawn by map/ttmap.c into a small cache (16 x 256x256
 * RGB565), one tile per timer tick so that the UI keeps responding; the view
 * itself only blits cached tiles.
 */
#include "ui_common.h"
#include "gps.h"
#include "hw.h"
#include "power.h"
#include "tt_sys.h"
#include "map/ttmap.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define NCACHE   16
#define VIEW_W   SCR_W
#define VIEW_H   CONTENT_H
#define PLACEHOLDER lv_color_hex(0xE8E6E1)

typedef struct {
    int z; int32_t x, y;
    uint32_t used;
    uint16_t *px;
    lv_image_dsc_t dsc;
} ctile_t;

static ctile_t cache[NCACHE];
static uint32_t use_ctr;
static ttmap_t *map;
static ttmap_info_t info;
static char map_path[200];
static int z = 15;
static int32_t cx, cy;                    /* view centre, world pixels at zoom z */
static int follow = 1, have_view;
static lv_obj_t *m_view, *m_zoom, *m_msg, *m_follow, *m_scale, *m_bench;

/* --------------------------------------------------------------- map file */

static int is_ttm(const char *n)
{
    int l = strlen(n);
    return l > 4 && !strcmp(n + l - 4, ".ttm");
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
    if(map) return;
    if(!find_in(APP_DIR "/maps") && !find_in("/mnt/sdcard")) return;
    map = ttmap_open(map_path);
    if(!map) return;
    ttmap_info(map, &info);
    for(int i = 0; i < NCACHE; i++) {
        if(!cache[i].px) cache[i].px = malloc(TM_TILE * TM_TILE * 2);
        cache[i].z = -1;
        lv_image_dsc_t *d = &cache[i].dsc;
        memset(d, 0, sizeof(*d));
        d->header.magic = LV_IMAGE_HEADER_MAGIC;
        d->header.cf = LV_COLOR_FORMAT_RGB565;
        d->header.w = TM_TILE; d->header.h = TM_TILE;
        d->header.stride = TM_TILE * 2;
        d->data_size = TM_TILE * TM_TILE * 2;
        d->data = (const uint8_t *)cache[i].px;
    }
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
    if(!gps.valid || !map) return 0;
    int32_t x, y; gps_px(info.zmax, &x, &y);
    return x >= info.bx0 && x <= info.bx1 && y >= info.by0 && y <= info.by1;
}

static void default_view(void)
{
    if(have_view || !map) return;
    if(gps_on_map()) { z = info.zmax - 1; gps_px(z, &cx, &cy); }
    else {
        z = info.zmax - 3;
        cx = zshift(info.bx0 / 2 + info.bx1 / 2, info.zmax, z);
        cy = zshift(info.by0 / 2 + info.by1 / 2, info.zmax, z);
        follow = 0;
    }
    have_view = 1;
}

static ctile_t *find_tile(int zz, int32_t x, int32_t y)
{
    for(int i = 0; i < NCACHE; i++)
        if(cache[i].z == zz && cache[i].x == x && cache[i].y == y) return &cache[i];
    return 0;
}

static void view_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(m_view, &a);
    lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
    r.bg_color = PLACEHOLDER;
    if(!map) { lv_draw_rect(layer, &r, &a); return; }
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

/* render one missing visible tile (nearest to the centre first), then the ring around */
static void render_step(lv_timer_t *t)
{
    (void)t;
    if(!map || pm_screen_off() || !ui_app_visible(&app_map)) return;
    int32_t ox = cx - VIEW_W / 2, oy = cy - VIEW_H / 2;
    int32_t best_x = 0, best_y = 0, best_d = 1 << 30;
    for(int ring = 0; ring < 2 && best_d == 1 << 30; ring++) {
        int32_t x0 = (ox >> 8) - ring, x1 = ((ox + VIEW_W - 1) >> 8) + ring;
        int32_t y0 = (oy >> 8) - ring, y1 = ((oy + VIEW_H - 1) >> 8) + ring;
        for(int32_t ty = y0; ty <= y1; ty++)
            for(int32_t tx = x0; tx <= x1; tx++) {
                if(tx < 0 || ty < 0 || find_tile(z, tx, ty)) continue;
                int32_t dx = tx * TM_TILE + 128 - cx, dy = ty * TM_TILE + 128 - cy;
                int32_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
                if(d < best_d) { best_d = d; best_x = tx; best_y = ty; }
            }
    }
    if(best_d == 1 << 30) return;
    /* least recently used slot that is not on screen */
    ctile_t *slot = 0;
    for(int i = 0; i < NCACHE; i++) {
        ctile_t *c = &cache[i];
        int vis = c->z == z && c->x >= (ox >> 8) && c->x <= ((ox + VIEW_W - 1) >> 8) &&
                  c->y >= (oy >> 8) && c->y <= ((oy + VIEW_H - 1) >> 8);
        if(vis) continue;
        if(!slot || c->z < 0 || (slot->z >= 0 && c->used < slot->used)) slot = c;
        if(c->z < 0) break;
    }
    if(!slot || !slot->px) return;
    ttmap_render(map, z, best_x, best_y, slot->px, TM_TILE, 0, 0);
    slot->z = z; slot->x = best_x; slot->y = best_y; slot->used = ++use_ctr;
    lv_obj_invalidate(m_view);
}

static void update_labels(void)
{
    lv_label_set_text_fmt(m_zoom, "z%d", z);
    /* scale bar text: a round distance about 70 px long */
    double lat = gps.valid ? gps.lat_e6 * 1e-6 : 0;
    if(!gps.valid && map) {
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
    lv_obj_invalidate(m_view);
}

/* benchmark: redraw every tile of the current view and show the times */
static void bench_cb(lv_event_t *e)
{
    (void)e;
    if(!map) return;
    int32_t ox = cx - VIEW_W / 2, oy = cy - VIEW_H / 2;
    uint32_t total = 0, worst = 0, edges = 0; int n = 0;
    for(int32_t ty = oy >> 8; ty <= (oy + VIEW_H - 1) >> 8; ty++)
        for(int32_t tx = ox >> 8; tx <= (ox + VIEW_W - 1) >> 8; tx++) {
            ctile_t *c = find_tile(z, tx, ty);
            if(!c) {                                     /* take the least recently used slot */
                c = &cache[0];
                for(int i = 1; i < NCACHE; i++) if(cache[i].used < c->used) c = &cache[i];
            }
            ttmap_stats_t st;
            uint32_t t0 = tt_ms();
            ttmap_render(map, z, tx, ty, c->px, TM_TILE, 0, &st);
            uint32_t dt = tt_ms() - t0;
            c->z = z; c->x = tx; c->y = ty; c->used = ++use_ctr;
            total += dt; n++; edges += st.edges;
            if(dt > worst) worst = dt;
        }
    lv_label_set_text_fmt(m_bench, "z%d : %d tuiles en %u ms\nmoyenne %u ms, pire %u ms\n%u arêtes",
                          z, n, (unsigned)total, (unsigned)(n ? total / n : 0), (unsigned)worst, (unsigned)edges);
    lv_obj_remove_flag(m_bench, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(m_view);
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
    lv_obj_t *attr = ui_label(p, &tt_font_12, lv_color_hex(0x333333), "© contributeurs OpenStreetMap");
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
    if(!map) {
        lv_label_set_text(m_msg, LV_SYMBOL_WARNING "  Aucune carte\n\nCopiez un fichier .ttm (fait avec "
                                 "tools/mkmap) dans tt-mesh-ui/maps ou à la racine de la carte SD.");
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
    if(!map) { map_show(); return; }
    if(follow && gps_on_map()) {
        int32_t x, y; gps_px(z, &x, &y);
        if(x != cx || y != cy) { cx = x; cy = y; }
    }
    if(gps.valid) lv_obj_invalidate(m_view);      /* position marker */
}

const app_t app_map = { ICON_GLOBE, "Carte", 0x0e7490, map_build, map_tick, map_show };
