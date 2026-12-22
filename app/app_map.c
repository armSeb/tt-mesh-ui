/*
 * app_map.c - "Carte": vector map (TTMAP files made by tools/mkmap) with the GPS
 * position. Tiles are drawn by map/ttmap.c in a separate process (map_proc.c)
 * into a shared cache of 32 tiles (256x256 RGB565), one at a time, nearest to
 * the centre first; the view itself only blits cached tiles, so the map keeps
 * following the finger while tiles come in. Until a tile is ready, it is shown
 * as a preview cut from the previous zoom (enlarged, or reduced from the four
 * tiles below it). On top: the MeshCore nodes that advertise a position.
 */
#include "ui_common.h"
#include "gps.h"
#include "hw.h"
#include "power.h"
#include "tt_sys.h"
#include "map_proc.h"
#include "map/ttmap.h"
#include "mc.h"
#include "emoji.h"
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
static int drag_x, drag_y, drag_on;       /* movement since the press; drag_on: more than a tap */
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

/* --------------------------------------------------------- MeshCore nodes
 * Repeaters, room servers, sensors and contacts whose adverts give a position.
 * Projections and names are cached per contact (double maths and font lookups,
 * slow here) at zoom MK_Z, then only shifted to the current zoom. The layout
 * (groups, which names fit) is in world pixels: it changes with the zoom or the
 * contacts, not while the map is dragged. */
#define MK_Z     22                             /* 256 << 22 = 2^30 fits an int32 */
#define MK_R     11                             /* half size of a marker */
#define MK_NEAR  20                             /* closer than this (px): one group */
#define MK_TOUCH 24
#define CARD_H   46                             /* card of the selected node */
#define CARD_Y   38                             /* above the scale */
#define MK_NAME  18                             /* characters of a name on the map */

enum { MK_ALL, MK_REPEATERS, MK_NONE, MK_MODES };

typedef struct {                                /* same index as mc.contacts */
    int32_t lat, lon, bx, by;                   /* bx, by: world pixels at MK_Z */
    char name[33];
    char txt[MK_NAME * 4 + 1];
    int16_t tw, th;
    uint8_t ok;                                 /* has a usable position */
    int16_t grp;                                /* marker it is drawn with, -1 none */
} mk_node_t;

typedef struct {
    int32_t x, y;                               /* world pixels at zoom z */
    int16_t c, n;                               /* first contact, number of contacts */
    uint8_t named, mixed;                       /* name shown; not only repeaters */
} mk_t;

static mk_node_t mk_node[MC_MAX_CONTACTS];
static mk_t mk[MC_MAX_CONTACTS];
static int mk_n;
static void set_zoom(int nz);
static uint32_t mk_gen = ~0u;
static uint8_t sel_key[32];                     /* node shown in the card */
static int sel_on, sel_i = -1;                  /* sel_i: its contact index, -1 gone */
static lv_obj_t *m_card, *m_card_av, *m_card_ic, *m_card_name, *m_card_sub, *m_layers, *m_hint;
static uint32_t hint_until;

static int is_relay(const mc_contact_t *c) { return c->type == MC_T_REPEATER || c->type == MC_T_ROOM; }

static void mk_cache(int i)
{
    const mc_contact_t *c = &mc.contacts[i];
    mk_node_t *d = &mk_node[i];
    if(d->lat != c->lat || d->lon != c->lon) {
        d->lat = c->lat; d->lon = c->lon;
        d->ok = (c->lat || c->lon) && labs(c->lat) < 85000000 && labs(c->lon) <= 180000000;
        if(d->ok) ttmap_lonlat_to_px(c->lon, c->lat, MK_Z, &d->bx, &d->by);
    }
    if(!d->ok || !strcmp(d->name, c->name)) return;
    strcpy(d->name, c->name);
    char t[128];
    emoji_text(c->name, t, sizeof(t));
    int o = 0, n = 0;
    while(t[o] && n < MK_NAME) { o++; while((t[o] & 0xC0) == 0x80) o++; n++; }
    if(t[o]) { while((t[--o] & 0xC0) == 0x80) ; memcpy(d->txt, t, o); strcpy(d->txt + o, "…"); }
    else strcpy(d->txt, t);
    lv_point_t s;
    lv_text_get_size(&s, d->txt, &tt_font_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    d->tw = s.x + 6; d->th = s.y;
}

static int mk_shown(const mc_contact_t *c)
{
    return settings.map_mesh == MK_ALL || (settings.map_mesh == MK_REPEATERS && is_relay(c));
}

static void mk_add(int i)
{
    int32_t x = zshift(mk_node[i].bx, MK_Z, z), y = zshift(mk_node[i].by, MK_Z, z);
    int relay = is_relay(&mc.contacts[i]);
    if(i != sel_i)
        for(int k = 0; k < mk_n; k++) {
            if(mk[k].c == sel_i || labs(mk[k].x - x) >= MK_NEAR || labs(mk[k].y - y) >= MK_NEAR) continue;
            mk[k].n++;
            if(!relay) mk[k].mixed = 1;
            mk_node[i].grp = k;
            return;
        }
    mk[mk_n] = (mk_t){ x, y, i, 1, 0, !relay };
    mk_node[i].grp = mk_n++;
}

/* area of a marker's name, relative to the marker */
static lv_area_t mk_name_area(const mk_t *m)
{
    const mk_node_t *d = &mk_node[m->c];
    lv_area_t a = { -d->tw / 2, MK_R + 2, -d->tw / 2 + d->tw - 1, MK_R + 1 + d->th };
    return a;
}

/* would the name of marker k cover a marker or a name already kept? */
static int mk_name_hidden(int k)
{
    lv_area_t a = mk_name_area(&mk[k]);
    for(int j = 0; j < mk_n; j++) {
        if(j == k) continue;
        int32_t dx = mk[j].x - mk[k].x, dy = mk[j].y - mk[k].y;
        if(labs(dx) > 400 || labs(dy) > 60) continue;
        if(dx + MK_R >= a.x1 && dx - MK_R <= a.x2 && dy + MK_R >= a.y1 && dy - MK_R <= a.y2) return 1;
        if(!mk[j].named) continue;
        lv_area_t b = mk_name_area(&mk[j]);
        if(dx + b.x2 >= a.x1 && dx + b.x1 <= a.x2 && dy + b.y2 >= a.y1 && dy + b.y1 <= a.y2) return 1;
    }
    return 0;
}

static void mk_layout(void)
{
    mk_n = 0; sel_i = -1;
    mk_gen = mc.gen;
    for(int i = 0; i < mc.ncontacts; i++) {
        mk_cache(i);
        mk_node[i].grp = -1;
        if(sel_on && mk_node[i].ok && !memcmp(mc.contacts[i].key, sel_key, 32)) sel_i = i;
    }
    if(sel_i >= 0) mk_add(sel_i);               /* always alone, whatever the filter */
    for(int pass = 0; pass < 2; pass++)         /* relays first: groups and names favour them */
        for(int i = 0; i < mc.ncontacts; i++)
            if(i != sel_i && mk_node[i].ok && is_relay(&mc.contacts[i]) == !pass && mk_shown(&mc.contacts[i])) mk_add(i);
    for(int k = 0; k < mk_n; k++) mk[k].named = mk[k].n == 1 && !mk_name_hidden(k);
}

static void mk_draw(lv_layer_t *layer, const lv_area_t *a, int32_t ox, int32_t oy)
{
    lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
    lv_draw_label_dsc_t t; lv_draw_label_dsc_init(&t);
    t.font = &tt_font_12; t.align = LV_TEXT_ALIGN_CENTER;
    char num[8];
    for(int k = mk_n - 1; k >= 0; k--) {        /* the selected one (0) last, on top */
        const mk_t *m = &mk[k];
        int32_t px = a->x1 + m->x - ox, py = a->y1 + m->y - oy;
        if(px < a->x1 - 90 || px > a->x2 + 90 || py < a->y1 - 40 || py > a->y2 + 20) continue;
        const mc_contact_t *c = &mc.contacts[m->c];
        int sel = m->c == sel_i, radius = m->n > 1 || !is_relay(c) ? LV_RADIUS_CIRCLE : 6;
        if(m->named) {
            lv_area_t n = mk_name_area(m);
            n.x1 += px; n.x2 += px; n.y1 += py; n.y2 += py;
            r.radius = 4; r.bg_color = lv_color_white(); r.bg_opa = LV_OPA_80;
            lv_draw_rect(layer, &r, &n);
            t.color = lv_color_hex(0x1f2937); t.text = mk_node[m->c].txt; t.text_local = 0;
            lv_draw_label(layer, &t, &n);
        }
        int h = sel ? MK_R + 3 : MK_R;
        lv_area_t o = { px - h, py - h, px + h, py + h };
        r.radius = radius; r.bg_opa = LV_OPA_COVER;
        r.bg_color = sel ? COL_WARN : lv_color_white();
        lv_draw_rect(layer, &r, &o);
        lv_area_t in = { px - MK_R + 2, py - MK_R + 2, px + MK_R - 2, py + MK_R - 2 };
        r.radius = radius == 6 ? 4 : radius;
        r.bg_color = lv_color_hex(m->n == 1 ? mesh_node_color(c) : m->mixed ? 0x475569 : 0x0e7490);
        lv_draw_rect(layer, &r, &in);
        if(m->n > 1) { snprintf(num, sizeof(num), "%d", m->n); t.text = num; t.text_local = 1; }
        else { t.text = mesh_node_icon(c); t.text_local = 0; }
        t.color = lv_color_white();
        int lh = lv_font_get_line_height(&tt_font_12);
        lv_area_t ic = { px - 16, py - lh / 2, px + 16, py - lh / 2 + lh - 1 };
        lv_draw_label(layer, &t, &ic);
    }
}

static void card_update(void)
{
    if(sel_i < 0) { lv_obj_add_flag(m_card, LV_OBJ_FLAG_HIDDEN); return; }
    const mc_contact_t *c = &mc.contacts[sel_i];
    char b[96];
    lv_obj_set_style_bg_color(m_card_av, lv_color_hex(mesh_node_color(c)), 0);
    lv_label_set_text(m_card_ic, mesh_node_icon(c));
    emoji_label_set_text(m_card_name, c->name);
    mesh_node_sub(c, b, sizeof(b));
    lv_label_set_text(m_card_sub, b);
    lv_obj_remove_flag(m_card, LV_OBJ_FLAG_HIDDEN);
}

static void mk_refresh(void)
{
    mk_layout();
    card_update();
    lv_obj_invalidate(m_view);
}

static void mk_select(int i)                    /* -1: none */
{
    sel_on = i >= 0;
    if(sel_on) memcpy(sel_key, mc.contacts[i].key, 32);
    mk_layout();
    if(sel_i >= 0 && !follow) {                 /* not under the card */
        int32_t over = mk[0].y - cy + VIEW_H / 2 + MK_R + 20 - (VIEW_H - CARD_Y - CARD_H);
        if(over > 0) cy += over;
    }
    card_update();
    lv_obj_invalidate(m_view);
}

/* nodes at (nearly) the same place: a list to choose from */
static uint8_t grp_key[24][32];
static void grp_click(lv_event_t *e)
{
    const uint8_t *key = grp_key[(intptr_t)lv_event_get_user_data(e)];
    int i;
    for(i = 0; i < mc.ncontacts && memcmp(mc.contacts[i].key, key, 32); i++) ;
    ui_back();
    if(i < mc.ncontacts) mk_select(i);
}

static void group_list(int g)
{
    int n = 0, total = mk[g].n;
    const int max = sizeof(grp_key) / sizeof(grp_key[0]);
    lv_obj_t *l = ui_list(ui_push_page(TR("À cet endroit", "At this place"), 0));
    for(int i = 0; i < mc.ncontacts && n < max; i++) {
        if(mk_node[i].grp != g) continue;
        const mc_contact_t *c = &mc.contacts[i];
        memcpy(grp_key[n], c->key, 32);
        lv_obj_t *it = ui_list_item(l, mesh_node_icon(c), "", 0);
        char b[64];
        snprintf(b, sizeof(b), "%s  %s", mesh_node_icon(c), c->name);
        emoji_label_set_text(lv_obj_get_child(it, 0), b);
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, grp_click, LV_EVENT_CLICKED, (void *)(intptr_t)n++);
    }
    if(total > n) {
        char b[48]; snprintf(b, sizeof(b), TR("… et %d autres", "… and %d more"), total - n);
        ui_list_note(l, b);
    }
}

static void group_open(int g)                   /* zoom until it splits, else list it */
{
    const mk_node_t *f = &mk_node[mk[g].c];
    int32_t far = 0;
    for(int i = 0; i < mc.ncontacts; i++) {
        if(mk_node[i].grp != g) continue;
        int32_t dx = labs(mk_node[i].bx - f->bx), dy = labs(mk_node[i].by - f->by);
        if(dx > far) far = dx;
        if(dy > far) far = dy;
    }
    int nz = z + 1;
    while(nz <= info.zmax + 2 && zshift(far, MK_Z, nz) < 2 * MK_NEAR) nz++;
    if(nz > info.zmax + 2) {
        if(zshift(far, MK_Z, info.zmax + 2) < MK_NEAR || z == info.zmax + 2) { group_list(g); return; }
        nz = info.zmax + 2;
    }
    cx = mk[g].x; cy = mk[g].y;
    follow = 0;
    set_zoom(nz);
}

static void view_click(lv_event_t *e)
{
    if(!have_map || drag_on) return;
    lv_point_t p; lv_area_t a;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(m_view, &a);
    int32_t wx = p.x - a.x1 + cx - VIEW_W / 2, wy = p.y - a.y1 + cy - VIEW_H / 2;
    int best = -1; int32_t bd = MK_TOUCH * MK_TOUCH;
    for(int k = 0; k < mk_n; k++) {
        int32_t dx = labs(mk[k].x - wx), dy = labs(mk[k].y - wy);
        if(dx > MK_TOUCH || dy > MK_TOUCH) continue;
        if(dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; best = k; }
    }
    if(best < 0) { if(sel_on) mk_select(-1); }
    else if(mk[best].n > 1) group_open(best);
    else mk_select(mk[best].c);
    (void)e;
}

static void card_cb(lv_event_t *e) { (void)e; if(sel_i >= 0) mesh_open_node(&mc.contacts[sel_i]); }

static void layers_update(void)
{
    int on = settings.map_mesh != MK_NONE;
    lv_obj_set_style_bg_color(m_layers, on ? COL_ACCENT : lv_color_white(), 0);
    lv_obj_t *l = lv_obj_get_child(m_layers, 0);
    lv_label_set_text(l, settings.map_mesh == MK_ALL ? ICON_USERS : ICON_TOWER);
    lv_obj_set_style_text_color(l, on ? lv_color_white() : lv_color_hex(0x333333), 0);
}

static void layers_cb(lv_event_t *e)            /* all -> repeaters -> none */
{
    (void)e;
    settings.map_mesh = (settings.map_mesh + 1) % MK_MODES;
    ui_save_soon(1500);
    layers_update();
    sel_on = 0;
    mk_refresh();
    int n = 0;
    for(int k = 0; k < mk_n; k++) n += mk[k].n;
    if(settings.map_mesh == MK_ALL) lv_label_set_text_fmt(m_hint, TR("Relais et contacts : %d", "Repeaters and contacts: %d"), n);
    else if(settings.map_mesh == MK_REPEATERS) lv_label_set_text_fmt(m_hint, TR("Relais seuls : %d", "Repeaters only: %d"), n);
    else lv_label_set_text(m_hint, TR("MeshCore masqué", "MeshCore hidden"));
    lv_obj_remove_flag(m_hint, LV_OBJ_FLAG_HIDDEN);
    hint_until = tt_ms() + 2500;
}

/* centre the map on a node and select it (from its details page) */
void map_show_node(const uint8_t *key32)
{
    open_map();
    int i;
    for(i = 0; i < mc.ncontacts && memcmp(mc.contacts[i].key, key32, 32); i++) ;
    if(i == mc.ncontacts) return;
    if(have_map) {
        if(!have_view || z < 12) z = info.zmax < 14 ? info.zmax : 14;
        ttmap_lonlat_to_px(mc.contacts[i].lon, mc.contacts[i].lat, z, &cx, &cy);
        cy += 24;                               /* room for the card below it */
        have_view = 1; follow = 0;
        sel_on = 1; memcpy(sel_key, key32, 32);
    }
    ui_open(&app_map);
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
    mk_draw(layer, &a, ox, oy);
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
    mk_layout();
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

static void view_press(lv_event_t *e) { (void)e; drag_x = drag_y = drag_on = 0; }

static void view_input(lv_event_t *e)
{
    lv_point_t v;
    lv_indev_get_vect(lv_indev_active(), &v);
    if(!v.x && !v.y) return;
    if(!drag_on) {                                /* a finger that trembles is still a tap */
        drag_x += v.x; drag_y += v.y;
        if(abs(drag_x) < 8 && abs(drag_y) < 8) return;
        drag_on = 1;
        v.x = drag_x; v.y = drag_y;
    }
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
    lv_obj_add_event_cb(m_view, view_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(m_view, view_input, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(m_view, view_click, LV_EVENT_CLICKED, NULL);

    map_button(p, LV_SYMBOL_PLUS, LV_ALIGN_TOP_RIGHT, -6, 6, zoom_in);
    map_button(p, LV_SYMBOL_MINUS, LV_ALIGN_TOP_RIGHT, -6, 56, zoom_out);
    m_follow = map_button(p, LV_SYMBOL_GPS, LV_ALIGN_BOTTOM_RIGHT, -6, -6, follow_cb);
    map_button(p, ICON_GAUGE, LV_ALIGN_TOP_LEFT, 6, 6, bench_cb);
    m_layers = map_button(p, ICON_USERS, LV_ALIGN_TOP_LEFT, 6, 56, layers_cb);
    layers_update();
    m_hint = ui_label(p, &tt_font_14, COL_TEXT, "");
    lv_obj_set_style_bg_color(m_hint, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(m_hint, LV_OPA_90, 0);
    lv_obj_set_style_pad_all(m_hint, 6, 0);
    lv_obj_set_style_radius(m_hint, 8, 0);
    lv_obj_align(m_hint, LV_ALIGN_TOP_LEFT, 56, 63);
    lv_obj_add_flag(m_hint, LV_OBJ_FLAG_HIDDEN);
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

    int cw = SCR_W - 62;                          /* selected node: left of the GPS button, above the scale */
    m_card = ui_plain(p);
    lv_obj_set_size(m_card, cw, CARD_H);
    lv_obj_align(m_card, LV_ALIGN_BOTTOM_LEFT, 6, -CARD_Y);
    lv_obj_set_style_bg_color(m_card, COL_PANEL, 0);
    lv_obj_set_style_bg_color(m_card, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(m_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(m_card, 10, 0);
    lv_obj_add_flag(m_card, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(m_card, card_cb, LV_EVENT_CLICKED, NULL);
    m_card_av = ui_plain(m_card);
    lv_obj_set_size(m_card_av, 32, 32);
    lv_obj_set_style_radius(m_card_av, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(m_card_av, LV_OPA_COVER, 0);
    lv_obj_align(m_card_av, LV_ALIGN_LEFT_MID, 7, 0);
    m_card_ic = ui_label(m_card_av, &tt_font_14, lv_color_white(), "");
    lv_obj_center(m_card_ic);
    m_card_name = ui_label(m_card, &tt_font_14, COL_TEXT, "");
    lv_label_set_long_mode(m_card_name, LV_LABEL_LONG_DOT);
    lv_obj_set_size(m_card_name, cw - 70, 18);
    lv_obj_align(m_card_name, LV_ALIGN_TOP_LEFT, 47, 5);
    m_card_sub = ui_label(m_card, &tt_font_12, COL_DIM, "");
    lv_label_set_long_mode(m_card_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_size(m_card_sub, cw - 70, 16);
    lv_obj_align(m_card_sub, LV_ALIGN_TOP_LEFT, 47, 25);
    lv_obj_align(ui_label(m_card, &tt_font_14, COL_DIM, LV_SYMBOL_RIGHT), LV_ALIGN_RIGHT_MID, -8, 0);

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
    mk_refresh();
}

static void map_tick(void)
{
    if(!have_map) { map_show(); return; }
    if(hint_until && (int32_t)(tt_ms() - hint_until) > 0) { hint_until = 0; lv_obj_add_flag(m_hint, LV_OBJ_FLAG_HIDDEN); }
    if(mk_gen != mc.gen) mk_refresh();
    if(follow && gps_on_map()) {
        int32_t x, y; gps_px(z, &x, &y);
        if(x != cx || y != cy) { cx = x; cy = y; }
    }
    if(gps.valid) lv_obj_invalidate(m_view);      /* position marker */
}

const app_t app_map = { ICON_GLOBE, "Carte", "Map", 0x0e7490, map_build, map_tick, map_show };

/* simulator (with tools/fake_radio.py --map LAT,LON, a map in /mnt/sdcard and no GPS there):
 * 51 nodes, 52 one selected, 53 nodes at the same place, 54 "Show on the map" from the details,
 * 55 repeaters only, 56 a group opened */
static void sim_timer(lv_timer_t *t)
{
    int v = (intptr_t)lv_timer_get_user_data(t);
    if(!mc.connected || !mc.channels[0].used) return;
    lv_timer_delete(t);
    if(v == 54) { mesh_open_node(&mc.contacts[0]); map_show_node(mc.contacts[0].key); return; }
    set_zoom(11);
    mk_refresh();
    if(v == 52) mk_select(0);
    if(v == 55) layers_cb(0);
    if(v == 53 || v == 56) {
        int g = -1;
        for(int k = 0; k < mk_n; k++) if(mk[k].n > 1 && (g < 0 || mk[k].n > mk[g].n)) g = k;
        if(g >= 0) { if(v == 53) group_list(g); else group_open(g); }
    }
}
void map_sim(int view) { lv_timer_create(sim_timer, 100, (void *)(intptr_t)view); }
