/*
 * app_gps.c - "GPS" (speed, position, fix) and "Satellites" (sky plot + SNR) apps.
 */
#include "ui_common.h"
#include "tz.h"
#include "gps.h"
#include "hw.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static lv_obj_t *g_speed, *g_unit, *g_head, *g_lat, *g_lon, *g_alt, *g_fix, *g_dop, *g_date, *g_stat, *g_off;

static void fmt_coord(char *out, long v_e6, char pos, char neg)
{
    char h = v_e6 < 0 ? neg : pos;
    if(v_e6 < 0) v_e6 = -v_e6;
    sprintf(out, "%ld.%05ld° %c", v_e6 / 1000000, (v_e6 % 1000000) / 10, h);
}

static const char *cardinal(int deg)
{
    static const char *fr[] = { "N", "NE", "E", "SE", "S", "SO", "O", "NO" };
    static const char *en[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    return TR(fr, en)[((deg + 22) / 45) % 8];
}

static void gps_build(lv_obj_t *p)
{
    g_speed = ui_label(p, &tt_font_clock, COL_TEXT, "--");
    lv_obj_align(g_speed, LV_ALIGN_TOP_LEFT, 10, 0);
    g_unit = ui_label(p, &tt_font_14, COL_DIM, "km/h");
    g_head = ui_label(p, &tt_font_20, COL_ACCENT, "");
    lv_obj_align(g_head, LV_ALIGN_TOP_LEFT, 12, 70);

    g_fix = ui_label(p, &tt_font_14, COL_DIM, "");
    lv_obj_align(g_fix, LV_ALIGN_TOP_RIGHT, -10, 10);
    g_dop = ui_label(p, &tt_font_12, COL_DIM, "");
    lv_obj_align(g_dop, LV_ALIGN_TOP_RIGHT, -10, 34);
    g_date = ui_label(p, &tt_font_12, COL_DIM, "");
    lv_obj_align(g_date, LV_ALIGN_TOP_RIGHT, -10, 52);

    lv_obj_t *box = ui_card(p, 304 + DW, 96);
    lv_obj_align(box, LV_ALIGN_BOTTOM_MID, 0, -8);
    g_lat = ui_label(box, &tt_font_20, COL_TEXT, "");
    lv_obj_align(g_lat, LV_ALIGN_TOP_LEFT, 0, 0);
    g_lon = ui_label(box, &tt_font_20, COL_TEXT, "");
    lv_obj_align(g_lon, LV_ALIGN_TOP_LEFT, 0, 28);
    g_alt = ui_label(box, &tt_font_14, COL_DIM, "");
    lv_obj_align(g_alt, LV_ALIGN_TOP_RIGHT, 0, 4);
    g_stat = ui_label(box, &tt_font_12, COL_DIM, "");
    lv_obj_set_width(g_stat, 288 + DW);
    lv_label_set_long_mode(g_stat, LV_LABEL_LONG_DOT);
    lv_obj_align(g_stat, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    g_off = ui_label(p, &tt_font_14, COL_WARN, TR(LV_SYMBOL_WARNING "  GPS désactivé (Paramètres › GPS)", LV_SYMBOL_WARNING "  GPS off (Settings › GPS)"));
    lv_obj_align(g_off, LV_ALIGN_TOP_RIGHT, -10, 76);
}

static void gps_tick(void)
{
    char a[40], b[40];
    if(gps.valid) {
        lv_label_set_text_fmt(g_speed, "%d", (gps.speed_dkmh + 5) / 10);
        lv_label_set_text_fmt(g_head, LV_SYMBOL_UP " %s  %d°", cardinal(gps.course_d / 10), gps.course_d / 10);
        fmt_coord(a, gps.lat_e6, 'N', 'S'); fmt_coord(b, gps.lon_e6, 'E', LANG_IS_FR ? 'O' : 'W');
        lv_label_set_text(g_lat, a); lv_label_set_text(g_lon, b);
        lv_label_set_text_fmt(g_alt, "alt. %d m", gps.alt_dm / 10);
    } else {
        lv_label_set_text(g_speed, "--");
        lv_label_set_text(g_head, "");
        lv_label_set_text(g_lat, "--.-----°");
        lv_label_set_text(g_lon, "--.-----°");
        lv_label_set_text(g_alt, "");
    }
    lv_obj_align_to(g_unit, g_speed, LV_ALIGN_OUT_RIGHT_BOTTOM, 6, -12);
    if(settings.gps_on) lv_obj_add_flag(g_off, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(g_off, LV_OBJ_FLAG_HIDDEN);

    const char *fix = gps.valid ? (gps.fix_mode == 3 ? TR("Fix 3D", "3D fix") : TR("Fix 2D", "2D fix")) : TR("Pas de fix", "No fix");
    lv_label_set_text_fmt(g_fix, TR("%s · %d/%d sat.", "%s · %d/%d sats"), fix, gps.sats_used, gps.sats_view);
    lv_obj_set_style_text_color(g_fix, gps.valid ? COL_OK : COL_WARN, 0);
    if(gps.hdop_x10) lv_label_set_text_fmt(g_dop, "HDOP %d.%d  PDOP %d.%d", gps.hdop_x10 / 10, gps.hdop_x10 % 10,
                                           gps.pdop_x10 / 10, gps.pdop_x10 % 10);
    else lv_label_set_text(g_dop, "");
    if(gps.date_valid && gps.time_valid)
        { char d[16]; lv_label_set_text_fmt(g_date, "%s %02d:%02d:%02d UTC", tz_date_short(d, gps.day, gps.mon, gps.year), gps.hh, gps.mm, gps.ss); }
    else lv_label_set_text(g_date, "");
    if(gps.port_open && gps.baud) lv_label_set_text_fmt(g_stat, TR("%s · %s %d bauds", "%s · %s %d baud"), gps.status, gps.dev + 5, gps.baud);
    else lv_label_set_text(g_stat, gps.status);
}

const app_t app_gps = { LV_SYMBOL_GPS, "GPS", "GPS", 0x238636, gps_build, gps_tick, 0 };

/* ------------------------------------------------------------ satellites */

static lv_obj_t *s_sky, *s_bars, *s_info;
static int16_t sin_deg[360];

static void sky_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2, R = (lv_area_get_height(&a) - 8) / 2;

    lv_draw_arc_dsc_t arc; lv_draw_arc_dsc_init(&arc);
    arc.color = lv_color_hex(0x3a4b66); arc.width = 1;
    arc.center.x = cx; arc.center.y = cy; arc.start_angle = 0; arc.end_angle = 360;
    for(int k = 1; k <= 3; k++) { arc.radius = R * k / 3; lv_draw_arc(layer, &arc); }

    lv_draw_line_dsc_t ln; lv_draw_line_dsc_init(&ln);
    ln.color = lv_color_hex(0x3a4b66); ln.width = 1;
    ln.p1.x = cx - R; ln.p1.y = cy; ln.p2.x = cx + R; ln.p2.y = cy; lv_draw_line(layer, &ln);
    ln.p1.x = cx; ln.p1.y = cy - R; ln.p2.x = cx; ln.p2.y = cy + R; lv_draw_line(layer, &ln);

    lv_draw_label_dsc_t lt; lv_draw_label_dsc_init(&lt);
    lt.font = &tt_font_12; lt.color = COL_DIM;
    lv_area_t la = { cx - 4, a.y1 - 2, cx + 8, a.y1 + 12 };
    lt.text = "N"; lv_draw_label(layer, &lt, &la);

    for(int i = 0; i < GPS_MAX_SATS; i++) {
        const gps_sat_t *s = &gps.sats[i];
        if(!s->prn) continue;
        int r = R * (90 - s->elev) / 90;
        int az = ((s->azim % 360) + 360) % 360;
        int x = cx + r * sin_deg[az] / 32767;
        int y = cy - r * sin_deg[(az + 90) % 360] / 32767;
        lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
        d.radius = LV_RADIUS_CIRCLE;
        d.bg_color = s->used ? COL_OK : s->snr ? COL_WARN : lv_color_hex(0x5b6b82);
        lv_area_t c = { x - 5, y - 5, x + 5, y + 5 };
        lv_draw_rect(layer, &d, &c);
        char t[4]; sprintf(t, "%d", s->prn);
        lt.color = COL_TEXT; lt.text = t; lt.text_local = 1;
        lv_area_t tl = { x + 6, y - 7, x + 30, y + 7 };
        if(x > cx + R / 2) { tl.x1 = x - 26; tl.x2 = x - 7; lt.align = LV_TEXT_ALIGN_RIGHT; }
        else lt.align = LV_TEXT_ALIGN_LEFT;
        lv_draw_label(layer, &lt, &tl);
    }
}

static void bars_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    int n = 0;
    for(int i = 0; i < GPS_MAX_SATS; i++) if(gps.sats[i].prn) n++;
    if(!n) return;
    if(n < 8) n = 8;
    int w = lv_area_get_width(&a) / n, h = lv_area_get_height(&a) - 16;
    lv_draw_label_dsc_t lt; lv_draw_label_dsc_init(&lt);
    lt.font = &tt_font_12; lt.color = COL_DIM; lt.align = LV_TEXT_ALIGN_CENTER; lt.text_local = 1;
    int k = 0;
    for(int i = 0; i < GPS_MAX_SATS; i++) {
        const gps_sat_t *s = &gps.sats[i];
        if(!s->prn) continue;
        int x = a.x1 + k * w;
        int bh = s->snr * h / 50; if(bh > h) bh = h;
        lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
        d.bg_color = s->used ? COL_OK : s->snr > 25 ? COL_WARN : lv_color_hex(0x5b6b82);
        d.radius = 2;
        lv_area_t r = { x + 2, a.y1 + h - bh, x + w - 3, a.y1 + h };
        if(bh > 0) lv_draw_rect(layer, &d, &r);
        char t[4]; sprintf(t, "%d", s->prn);
        lt.text = t;
        lv_area_t tl = { x, a.y1 + h + 2, x + w - 1, a.y2 };
        lv_draw_label(layer, &lt, &tl);
        k++;
    }
}

static void sat_build(lv_obj_t *p)
{
    for(int i = 0; i < 360; i++) sin_deg[i] = (int16_t)(32767.0 * sin(i * M_PI / 180.0));
    s_sky = ui_plain(p);
    lv_obj_set_size(s_sky, 180 + DH, 180 + DH);
    lv_obj_align(s_sky, LV_ALIGN_LEFT_MID, 4, 6);
    lv_obj_add_flag(s_sky, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_add_event_cb(s_sky, sky_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_bars = ui_plain(p);
    lv_obj_set_size(s_bars, 128 + DW - DH, 150 + DH);
    lv_obj_align(s_bars, LV_ALIGN_TOP_RIGHT, -6, 10);
    lv_obj_add_event_cb(s_bars, bars_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_info = ui_label(p, &tt_font_12, COL_DIM, "");
    lv_obj_align(s_info, LV_ALIGN_BOTTOM_RIGHT, -8, -8);
}

static void sat_tick(void)
{
    lv_label_set_text_fmt(s_info, TR("%d utilisés / %d visibles", "%d used / %d in view"), gps.sats_used, gps.sats_view);
    lv_obj_invalidate(s_sky);
    lv_obj_invalidate(s_bars);
}

const app_t app_sat = { ICON_SATELLITE, "Satellites", "Satellites", 0x8957e5, sat_build, sat_tick, 0 };
