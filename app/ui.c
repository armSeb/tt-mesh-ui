/*
 * ui.c - tt-mesh-ui shell: status bar, desktop (clock), app grid, view stack,
 * quick settings panel and power menu.
 */
#include "lvgl.h"
#include "ui.h"
#include "ui_common.h"
#include "gps.h"
#include "audio.h"
#include "hw.h"
#include "power.h"
#include "tz.h"
#include "tt_sys.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

/* ------------------------------------------------------------- helpers */

lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, txt);
    return l;
}

lv_obj_t *ui_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    /* not clickable: a press falls through to the clickable parent (tile, card...).
     * A clickable decoration would swallow the press (it did on the app tiles). */
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t *ui_card(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *c = ui_plain(parent);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 8, 0);
    lv_obj_set_style_pad_all(c, 8, 0);
    return c;
}

lv_obj_t *ui_list(lv_obj_t *page)
{
    lv_obj_t *l = ui_plain(page);
    lv_obj_set_size(l, SCR_W, CONTENT_H);
    lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    return l;
}

static lv_obj_t *row(lv_obj_t *list, int h)
{
    lv_obj_t *r = ui_plain(list);
    lv_obj_set_size(r, SCR_W, h);
    lv_obj_set_style_pad_hor(r, 12, 0);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, COL_PANEL2, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_EVENT_BUBBLE);
    return r;
}

static lv_obj_t *row_title(lv_obj_t *r, const char *icon, const char *txt, int y)
{
    lv_obj_t *l = ui_label(r, &tt_font_14, COL_TEXT, "");
    if(icon) lv_label_set_text_fmt(l, "%s  %s", icon, txt); else lv_label_set_text(l, txt);
    if(y < 0) lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    else lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, y);
    return l;
}

lv_obj_t *ui_list_item(lv_obj_t *list, const char *icon, const char *txt, const char *value)
{
    lv_obj_t *r = row(list, 40);
    lv_obj_t *t = row_title(r, icon, txt, -1);
    lv_obj_t *v = ui_label(r, &tt_font_14, COL_DIM, value ? value : "");
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, value ? 128 + DW / 2 : 290 + DW, 18);
    lv_obj_set_size(v, 166 + DW / 2, 18);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_user_data(r, v);
    lv_obj_set_style_bg_color(r, COL_PANEL, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    return r;
}

void ui_set_value(lv_obj_t *item, const char *fmt, ...)
{
    char buf[128];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    lv_obj_t *v = lv_obj_get_user_data(item);
    if(v && strcmp(lv_label_get_text(v), buf)) lv_label_set_text(v, buf);
}

lv_obj_t *ui_list_switch(lv_obj_t *list, const char *icon, const char *txt, int on, lv_event_cb_t cb)
{
    lv_obj_t *r = row(list, 44);
    row_title(r, icon, txt, -1);
    lv_obj_t *sw = lv_switch_create(r);
    lv_obj_set_size(sw, 50, 26);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if(on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    if(cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}

lv_obj_t *ui_list_slider(lv_obj_t *list, const char *icon, const char *txt, int min, int max, int v,
                         lv_event_cb_t cb, lv_obj_t **val_label)
{
    lv_obj_t *r = row(list, 60);
    row_title(r, icon, txt, 8);
    lv_obj_t *vl = ui_label(r, &tt_font_14, COL_DIM, "");
    lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, 0, 8);
    lv_obj_t *s = lv_slider_create(r);
    lv_obj_set_size(s, SCR_W - 44, 10);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 36);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, v, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(s, 12);
    if(cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, vl);
    if(val_label) *val_label = vl;
    return s;
}

lv_obj_t *ui_list_dropdown(lv_obj_t *list, const char *icon, const char *txt, const char *opts, int sel,
                           lv_event_cb_t cb)
{
    lv_obj_t *r = row(list, 46);
    row_title(r, icon, txt, -1);
    lv_obj_t *dd = lv_dropdown_create(r);
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, sel);
    lv_obj_set_width(dd, 110);
    lv_obj_set_style_text_font(dd, &tt_font_14, 0);
    lv_obj_align(dd, LV_ALIGN_RIGHT_MID, 0, 0);
    if(cb) lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}

lv_obj_t *ui_list_note(lv_obj_t *list, const char *txt)
{
    lv_obj_t *l = ui_label(list, &tt_font_12, COL_DIM, txt);
    lv_obj_set_width(l, SCR_W);
    lv_obj_set_style_pad_hor(l, 12, 0);
    lv_obj_set_style_pad_ver(l, 8, 0);
    return l;
}

/* ------------------------------------------------------------ settings io */

static uint32_t save_due;
void ui_save_soon(int ms) { save_due = lv_tick_get() + ms; if(!save_due) save_due = 1; }

void ui_set_backlight(int pct)
{
    settings.backlight = pct;
    hw_backlight_set(pct);
    ui_save_soon(1500);
}

void ui_set_volume(int pct)
{
    settings.volume = pct;
    audio_set_volume(pct);
    ui_save_soon(1500);
}

const char *ui_volume_icon(void)
{
    return settings.volume == 0 ? LV_SYMBOL_MUTE : settings.volume < 50 ? LV_SYMBOL_VOLUME_MID : LV_SYMBOL_VOLUME_MAX;
}

/* ---------------------------------------------------------------- views */

typedef struct {
    lv_obj_t *obj;
    const char *title;
    const app_t *app;
    void (*tick)(void);
    int temp;
} view_t;

static view_t vs[8];
static int nvs;
static lv_obj_t *content, *desk, *grid;

int ui_scr_w = 320, ui_scr_h = 240;

static lv_obj_t *st_back, *st_title, *st_time, *st_right, *st_vol, *st_bt, *st_gps, *st_bat, *st_mesh;

static const app_t *apps[] = { &app_mesh, &app_map, &app_gps, &app_sat, &app_music, &app_stories, &app_assistant, &app_energy, &app_settings };
#define NAPPS (int)(sizeof(apps) / sizeof(apps[0]))
static lv_obj_t *app_pages[NAPPS];

static void update_status(void);
static void update_desktop(void);

static void show_top(int run_tick)
{
    for(int i = 0; i < nvs; i++) {
        if(i == nvs - 1) lv_obj_remove_flag(vs[i].obj, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(vs[i].obj, LV_OBJ_FLAG_HIDDEN);
    }
    view_t *v = &vs[nvs - 1];
    if(nvs > 1) {
        lv_label_set_text_fmt(st_title, LV_SYMBOL_LEFT "  %s", v->title);
        lv_obj_remove_flag(st_time, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(st_right);
        int w = lv_obj_get_x(st_right) + lv_obj_get_x(st_time) - 2;
        lv_obj_set_width(st_back, w);
        lv_obj_set_width(st_title, w - 8);
        lv_obj_remove_flag(st_back, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(st_back, LV_OBJ_FLAG_HIDDEN);
    if(v->obj == desk) lv_obj_add_flag(st_time, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(st_time, LV_OBJ_FLAG_HIDDEN);
    if(v->app && v->app->show && !v->temp) v->app->show();
    update_status();
    if(v->obj == desk) update_desktop();
    if(!run_tick) return;                 /* new sub-page: not built yet */
    if(v->tick) v->tick();
    else if(v->app && v->app->tick) v->app->tick();
}

static void push(lv_obj_t *obj, const char *title, const app_t *app, void (*tick)(void), int temp)
{
    if(nvs >= (int)(sizeof(vs) / sizeof(vs[0]))) return;
    vs[nvs].obj = obj; vs[nvs].title = title; vs[nvs].app = app; vs[nvs].tick = tick; vs[nvs].temp = temp;
    nvs++;
    show_top(!temp);
}

void ui_back(void)
{
    if(nvs <= 1) return;
    view_t *v = &vs[--nvs];
    if(v->temp) lv_obj_delete_async(v->obj);
    else lv_obj_add_flag(v->obj, LV_OBJ_FLAG_HIDDEN);
    show_top(1);
}

void ui_go_home(void) { while(nvs > 1) ui_back(); }

static lv_obj_t *new_page(void)
{
    lv_obj_t *p = ui_plain(content);
    lv_obj_set_size(p, SCR_W, CONTENT_H);
    lv_obj_set_style_bg_color(p, COL_BG, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

void ui_open(const app_t *a)
{
    int i;
    for(i = 0; i < NAPPS && apps[i] != a; i++) ;
    if(i == NAPPS) return;
    for(int k = 0; k < nvs; k++) if(vs[k].app == a && !vs[k].temp) {   /* already open: go back to it */
        while(nvs > k + 1) ui_back();
        return;
    }
    if(!app_pages[i]) { app_pages[i] = new_page(); a->build(app_pages[i]); }
    push(app_pages[i], APP_NAME_OF(a), a, 0, 0);
}

lv_obj_t *ui_push_page(const char *title, void (*tick)(void))
{
    lv_obj_t *p = new_page();
    push(p, title, nvs ? vs[nvs - 1].app : 0, tick, 1);
    return p;
}

int ui_app_visible(const app_t *a) { return nvs && vs[nvs - 1].app == a; }

void ui_retitle(void)                    /* the top page's title text changed */
{
    if(nvs > 1) lv_label_set_text_fmt(st_title, LV_SYMBOL_LEFT "  %s", vs[nvs - 1].title);
}

/* ----------------------------------------------------------- status bar */

static void quick_open(lv_event_t *e);
static void back_cb(lv_event_t *e) { (void)e; ui_back(); }
static void home_cb(lv_event_t *e) { (void)e; ui_go_home(); }
static void power_cb(lv_event_t *e) { (void)e; ui_power_menu(); }

static void build_status(lv_obj_t *scr)
{
    lv_obj_t *bar = ui_plain(scr);
    lv_obj_set_size(bar, SCR_W, STATUS_H);
    lv_obj_set_style_bg_color(bar, COL_BAR, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    st_back = ui_plain(bar);
    lv_obj_set_size(st_back, SCR_W >= 480 ? 170 : 128, STATUS_H);
    lv_obj_add_flag(st_back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(st_back, 8);
    lv_obj_add_event_cb(st_back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(st_back, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(st_back, LV_OPA_COVER, LV_STATE_PRESSED);
    st_title = ui_label(st_back, &tt_font_14, COL_TEXT, "");
    lv_obj_set_width(st_title, SCR_W >= 480 ? 160 : 122);
    lv_label_set_long_mode(st_title, LV_LABEL_LONG_DOT);
    lv_obj_align(st_title, LV_ALIGN_LEFT_MID, 6, 0);

    lv_obj_t *pw = ui_plain(bar);
    lv_obj_set_size(pw, SCR_W >= 480 ? 40 : 30, STATUS_H);
    lv_obj_align(pw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_flag(pw, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(pw, 8);
    lv_obj_add_event_cb(pw, power_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(pw, COL_BAD, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(pw, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_center(ui_label(pw, &tt_font_14, COL_DIM, LV_SYMBOL_POWER));

    /* right cluster: tap -> quick settings */
    st_right = ui_plain(bar);
    lv_obj_set_size(st_right, 200, STATUS_H);
    lv_obj_align(st_right, LV_ALIGN_RIGHT_MID, SCR_W >= 480 ? -42 : -31, 0);
    lv_obj_set_flex_flow(st_right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st_right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(st_right, 7, 0);
    lv_obj_set_style_pad_hor(st_right, 4, 0);
    lv_obj_add_flag(st_right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(st_right, 8);
    lv_obj_add_event_cb(st_right, quick_open, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(st_right, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(st_right, LV_OPA_COVER, LV_STATE_PRESSED);
    st_time = ui_label(st_right, &tt_font_14, COL_TEXT, "--:--");
    lv_obj_add_flag(st_time, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(st_time, home_cb, LV_EVENT_CLICKED, NULL);   /* the time = home */
    st_mesh = ui_label(st_right, &tt_font_14, COL_ACCENT, "");      /* unread MeshCore messages */
    lv_obj_add_flag(st_mesh, LV_OBJ_FLAG_HIDDEN);
    st_vol = ui_label(st_right, &tt_font_14, COL_DIM, "");
    st_bt = ui_label(st_right, &tt_font_14, COL_ACCENT, LV_SYMBOL_BLUETOOTH);
    st_gps = ui_label(st_right, &tt_font_14, COL_DIM, LV_SYMBOL_GPS);
    st_bat = ui_label(st_right, &tt_font_14, COL_TEXT, LV_SYMBOL_BATTERY_EMPTY);
}

static void fmt_time(char *out)
{
    if(!tz_clock_valid()) { strcpy(out, "--:--"); return; }
    tz_tm_t t; tz_localtime(tz_now_utc(), &t);
    sprintf(out, "%02d:%02d", t.hh, t.mm);
}

static void set_text(lv_obj_t *l, const char *s) { if(strcmp(lv_label_get_text(l), s)) lv_label_set_text(l, s); }

static void update_status(void)
{
    char b[48];
    fmt_time(b); set_text(st_time, b);
    set_text(st_vol, ui_volume_icon());

    int unread = mesh_unread(), sync = mesh_syncing();
    if(sync || unread) {
        if(sync) sprintf(b, LV_SYMBOL_REFRESH " %d", sync);
        else sprintf(b, ICON_COMMENT " %d", unread);
        set_text(st_mesh, b);
        lv_obj_remove_flag(st_mesh, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(st_mesh, LV_OBJ_FLAG_HIDDEN);

    if(settings.bt_on && hw_bt_present()) lv_obj_remove_flag(st_bt, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(st_bt, LV_OBJ_FLAG_HIDDEN);

    if(!settings.gps_on) lv_obj_add_flag(st_gps, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_obj_remove_flag(st_gps, LV_OBJ_FLAG_HIDDEN);
        sprintf(b, LV_SYMBOL_GPS " %d", gps.valid ? gps.sats_used : gps.sats_view);
        set_text(st_gps, b);
        lv_obj_set_style_text_color(st_gps, gps.valid ? COL_OK : gps.nmea_ok ? COL_WARN : COL_DIM, 0);
    }

    battery_t bt;
    if(hw_battery(&bt) == 0) {
        const char *ic = bt.pct > 85 ? LV_SYMBOL_BATTERY_FULL : bt.pct > 60 ? LV_SYMBOL_BATTERY_3 :
                         bt.pct > 35 ? LV_SYMBOL_BATTERY_2 : bt.pct > 12 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
        if(bt.charge == 2) sprintf(b, LV_SYMBOL_CHARGE "%s %d%%", ic, bt.pct);
        else sprintf(b, "%s %d%%", ic, bt.pct);
        set_text(st_bat, b);
        lv_obj_set_style_text_color(st_bat, bt.charge ? COL_OK : bt.pct < 15 ? COL_BAD : COL_TEXT, 0);
    } else set_text(st_bat, LV_SYMBOL_BATTERY_EMPTY " ?");
}

/* -------------------------------------------------------------- desktop */

static lv_obj_t *d_clock, *d_date, *d_music_t, *d_music_s, *d_gps_t, *d_gps_s, *d_music_ic;

static void grid_open(lv_event_t *e) { (void)e; push(grid, TR("Applications", "Apps"), 0, 0, 0); }
static void desk_music(lv_event_t *e) { (void)e; ui_open(&app_music); }
static void desk_gps(lv_event_t *e) { (void)e; ui_open(&app_gps); }

static void desk_gesture(lv_event_t *e)
{
    (void)e;
    if(lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) grid_open(NULL);
}

static lv_obj_t *desk_card(lv_obj_t *p, int x, const char *icon, lv_color_t c, lv_obj_t **t, lv_obj_t **s,
                           lv_event_cb_t cb, lv_obj_t **ic)
{
    int w = 148 + DW / 2;
    lv_obj_t *k = ui_card(p, w, 52);
    lv_obj_align(k, LV_ALIGN_TOP_LEFT, x, 112 + DH / 2);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(k, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_style_bg_color(k, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_add_event_cb(k, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *i = ui_label(k, &tt_font_20, c, icon);
    lv_obj_align(i, LV_ALIGN_LEFT_MID, 0, 0);
    if(ic) *ic = i;
    *t = ui_label(k, &tt_font_14, COL_TEXT, "");
    lv_obj_set_width(*t, w - 44);
    lv_label_set_long_mode(*t, LV_LABEL_LONG_DOT);
    lv_obj_align(*t, LV_ALIGN_TOP_LEFT, 30, -2);
    *s = ui_label(k, &tt_font_12, COL_DIM, "");
    lv_obj_set_width(*s, w - 44);
    lv_label_set_long_mode(*s, LV_LABEL_LONG_DOT);
    lv_obj_align(*s, LV_ALIGN_BOTTOM_LEFT, 30, 2);
    return k;
}

static void build_desktop(void)
{
    desk = new_page();
    lv_obj_add_event_cb(desk, desk_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_flag(desk, LV_OBJ_FLAG_CLICKABLE);

    d_clock = ui_label(desk, &tt_font_clock, COL_TEXT, "--:--");
    lv_obj_align(d_clock, LV_ALIGN_TOP_MID, 0, 6 + DH / 4);
    d_date = ui_label(desk, &tt_font_20, COL_DIM, "");
    lv_obj_align(d_date, LV_ALIGN_TOP_MID, 0, 76 + DH / 4);

    desk_card(desk, 8, LV_SYMBOL_AUDIO, COL_ACCENT, &d_music_t, &d_music_s, desk_music, &d_music_ic);
    desk_card(desk, 164 + DW / 2, LV_SYMBOL_GPS, COL_OK, &d_gps_t, &d_gps_s, desk_gps, 0);

    lv_obj_t *b = lv_button_create(desk);
    lv_obj_set_size(b, 168, 38);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_radius(b, 19, 0);
    lv_obj_set_style_bg_color(b, COL_PANEL2, 0);
    lv_obj_set_style_bg_color(b, COL_ACCENT, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(b, grid_open, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_label(b, &tt_font_14, COL_TEXT, TR(ICON_GRID "   Applications", ICON_GRID "   Apps")));
}

static void update_desktop(void)
{
    char b[64];
    fmt_time(b); set_text(d_clock, b);
    if(tz_clock_valid()) {
        tz_tm_t t; tz_localtime(tz_now_utc(), &t);
        tz_date_long(b, t.wday, t.day, t.mon);
        if(b[0] >= 'a' && b[0] <= 'z') b[0] -= 32;    /* capital letter (ASCII day names) */
    } else strcpy(b, settings.gps_on ? TR("En attente de l'heure GPS", "Waiting for GPS time") : TR("Heure non réglée", "Time not set"));
    set_text(d_date, b);

    const char *np = music_now_playing();
    if(np) {
        set_text(d_music_t, np);
        set_text(d_music_s, audio->state == AUD_PAUSED ? TR("en pause", "paused") : TR("lecture en cours", "playing"));
        set_text(d_music_ic, audio->state == AUD_PAUSED ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    } else {
        set_text(d_music_t, TR("Musique", "Music"));
        set_text(d_music_s, TR("aucune lecture", "nothing playing"));
        set_text(d_music_ic, LV_SYMBOL_AUDIO);
    }

    if(!settings.gps_on) { set_text(d_gps_t, "GPS"); set_text(d_gps_s, TR("désactivé", "off")); }
    else if(gps.valid) {
        sprintf(b, "%d km/h", (gps.speed_dkmh + 5) / 10); set_text(d_gps_t, b);
        sprintf(b, TR("fix %dD · %d sat.", "%dD fix · %d sats"), gps.fix_mode == 3 ? 3 : 2, gps.sats_used); set_text(d_gps_s, b);
    } else {
        set_text(d_gps_t, "GPS");
        sprintf(b, gps.nmea_ok ? TR("recherche · %d sat.", "searching · %d sats") : TR("démarrage…", "starting…"), gps.sats_view); set_text(d_gps_s, b);
    }
}

/* ------------------------------------------------------------ app grid */

static void tile_cb(lv_event_t *e) { ui_open(lv_event_get_user_data(e)); }

static void nav_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *ov = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_border_width(ov, 0, 0);
    lv_obj_center(ui_label(ov, &tt_font_20, COL_TEXT, TR("Lancement de TomTom…", "Starting TomTom…")));
    lv_refr_now(NULL);
    hw_launch_ttn();
    lv_obj_delete(ov);            /* exec failed */
}

static void demo_cb(lv_event_t *e)
{
    (void)e;
    extern int demo_run(void);
    demo_run();
}

static void etr_cb(lv_event_t *e)
{
    (void)e;
    extern int etr_run(void);
    etr_run();
}

static void tile(lv_obj_t *g, const char *icon, const char *name, uint32_t color, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *t = ui_plain(g);
    lv_obj_set_size(t, 96, 92);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
    lv_obj_set_style_radius(t, 14, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, COL_PANEL, 0);
    lv_obj_set_style_bg_color(t, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_t *ic = ui_plain(t);
    lv_obj_set_size(ic, 50, 50);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 9);
    lv_obj_set_style_radius(ic, 12, 0);
    lv_obj_set_style_bg_opa(ic, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ic, lv_color_hex(color), 0);
    lv_obj_center(ui_label(ic, &tt_font_20, lv_color_white(), icon));
    lv_obj_t *l = ui_label(t, &tt_font_12, COL_TEXT, name);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -8);
}

static void build_grid(void)
{
    grid = new_page();
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(grid, 8, 0);
    lv_obj_set_style_pad_gap(grid, 8, 0);
    for(int i = 0; i < NAPPS; i++)
        tile(grid, apps[i]->icon, APP_NAME_OF(apps[i]), apps[i]->color, tile_cb, (void *)apps[i]);
    tile(grid, LV_SYMBOL_VIDEO, TR("Démo", "Demo"), 0x9d3ad8, demo_cb, 0);
    tile(grid, "\xF0\x9F\x90\xA7", "Tux Racer", 0x2b8fd6, etr_cb, 0);
    if(hw_have_ttn()) tile(grid, ICON_PIN, "TomTom", 0x238636, nav_cb, 0);
}

/* ------------------------------------------------------- quick settings */

static lv_obj_t *qp_scrim, *qp;

static void qp_close(lv_event_t *e)
{
    (void)e;
    if(qp_scrim) { lv_obj_delete_async(qp_scrim); qp_scrim = qp = 0; }
}

static void qp_bl(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target(e));
    ui_set_backlight(v);
    lv_label_set_text_fmt(lv_event_get_user_data(e), "%d %%", v);
}

static void qp_vol(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target(e));
    ui_set_volume(v);
    lv_label_set_text_fmt(lv_event_get_user_data(e), v ? "%d %%" : TR("muet", "muted"), v);
    update_status();
}

static void qp_beep(lv_event_t *e) { (void)e; audio_cmd(ACMD_BEEP, 0); }

static void qp_toggle(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target(e);
    int on = lv_obj_has_state(b, LV_STATE_CHECKED);
    switch((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0: settings.gps_on = on; hw_gps_enable(on); break;
    case 1: settings.bt_on = on; hw_bt_enable(on); break;
    case 2: settings.usb_debug = on; hw_usb_debug(on); break;
    }
    ui_save_soon(500);
    update_status();
}

static void qp_sleep(lv_event_t *e) { qp_close(e); pm_sleep_screen(); }

static void anim_y(void *o, int32_t v) { lv_obj_set_y(o, v); }

static lv_obj_t *qp_slider(lv_obj_t *p, int y, const char *icon, int min, int v, lv_event_cb_t cb, const char *fmt)
{
    lv_obj_t *i = ui_label(p, &tt_font_20, COL_TEXT, icon);
    lv_obj_align(i, LV_ALIGN_TOP_LEFT, 4, y - 2);
    lv_obj_t *vl = ui_label(p, &tt_font_14, COL_DIM, "");
    lv_label_set_text_fmt(vl, fmt, v);
    lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, 0, y);
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, 206 + DW, 10);
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, 40, y + 5);
    lv_slider_set_range(s, min, 100);
    lv_slider_set_value(s, v, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(s, 14);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, vl);
    return s;
}

static void qp_button(lv_obj_t *p, int x, const char *icon, const char *txt, int on, int enabled, int id)
{
    lv_obj_t *b = lv_button_create(p);
    int w = 66 + DW / 4;
    lv_obj_set_size(b, w, 46);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x * (w + 9) / 75, 82);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, COL_PANEL2, 0);
    lv_obj_set_style_bg_color(b, COL_ACCENT, LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(b, 2, 0);
    if(on) lv_obj_add_state(b, LV_STATE_CHECKED);
    if(!enabled) lv_obj_add_state(b, LV_STATE_DISABLED);
    if(id >= 0) lv_obj_add_event_cb(b, qp_toggle, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
    else { lv_obj_remove_flag(b, LV_OBJ_FLAG_CHECKABLE); lv_obj_add_event_cb(b, qp_sleep, LV_EVENT_CLICKED, NULL); }
    lv_obj_t *l = ui_label(b, &tt_font_12, COL_TEXT, "");
    lv_label_set_text_fmt(l, "%s\n%s", icon, txt);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
}

static void quick_open(lv_event_t *e)
{
    (void)e;
    if(qp_scrim) return;
    qp_scrim = ui_plain(lv_layer_top());
    lv_obj_set_size(qp_scrim, SCR_W, SCR_H);
    lv_obj_add_flag(qp_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(qp_scrim, qp_close, LV_EVENT_CLICKED, NULL);

    qp = ui_plain(qp_scrim);
    lv_obj_set_size(qp, SCR_W, 140);
    lv_obj_add_flag(qp, LV_OBJ_FLAG_CLICKABLE);              /* taps inside do not close */
    lv_obj_set_style_bg_color(qp, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(qp, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(qp, 10, 0);
    lv_obj_set_style_border_side(qp, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(qp, 2, 0);
    lv_obj_set_style_border_color(qp, COL_ACCENT, 0);

    qp_slider(qp, 6, ICON_SUN, 5, settings.backlight, qp_bl, "%d %%");
    lv_obj_t *s = qp_slider(qp, 44, ui_volume_icon(), 0, settings.volume, qp_vol, settings.volume ? "%d %%" : TR("muet", "muted"));
    lv_obj_add_event_cb(s, qp_beep, LV_EVENT_RELEASED, NULL);
    qp_button(qp, 0, LV_SYMBOL_GPS, "GPS", settings.gps_on, 1, 0);
    qp_button(qp, 75, LV_SYMBOL_BLUETOOTH, "Bluetooth", settings.bt_on, hw_bt_present(), 1);
    qp_button(qp, 150, LV_SYMBOL_USB, "USB", settings.usb_debug, hw_usb_available(), 2);
    qp_button(qp, 225, ICON_MOON, TR("Veille", "Sleep"), 0, 1, -1);

    lv_anim_t a; lv_anim_init(&a);
    lv_anim_set_var(&a, qp);
    lv_anim_set_exec_cb(&a, anim_y);
    lv_anim_set_values(&a, -140, STATUS_H);
    lv_anim_set_duration(&a, 160);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

/* ----------------------------------------------------------- power menu */

static lv_obj_t *pm_scrim;

static void pm_close(void) { if(pm_scrim) { lv_obj_delete_async(pm_scrim); pm_scrim = 0; } }
static void pm_cancel(lv_event_t *e) { (void)e; pm_close(); }

static void pm_action(lv_event_t *e)
{
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    pm_close();
    if(a == 0) { pm_sleep_screen(); return; }
    lv_obj_t *ov = lv_obj_create(lv_layer_sys());
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_border_width(ov, 0, 0);
    lv_obj_center(ui_label(ov, &tt_font_20, COL_TEXT, a == 2 ? TR("Redémarrage…", "Restarting…") : TR("Mise en veille…", "Going to sleep…")));
    lv_refr_now(NULL);
    hw_power(a == 2);             /* deep sleep = suspend to RAM, returns on wake-up */
    lv_obj_delete(ov);
    lv_obj_invalidate(lv_screen_active());
}

static void pm_button(lv_obj_t *p, int x, const char *icon, const char *txt, lv_color_t c, int action)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, 82, 84);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, 30);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_bg_color(b, c, 0);
    lv_obj_add_event_cb(b, pm_action, LV_EVENT_CLICKED, (void *)(intptr_t)action);
    lv_obj_t *i = ui_label(b, &tt_font_32, COL_TEXT, icon);
    lv_obj_align(i, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *l = ui_label(b, &tt_font_12, COL_TEXT, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);    /* "Veille profonde" on two lines */
    lv_obj_set_width(l, 78);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(l, -2, 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
}

void ui_power_menu(void)
{
    if(pm_scrim) return;
    qp_close(NULL);
    pm_scrim = ui_plain(lv_layer_top());
    lv_obj_set_size(pm_scrim, SCR_W, SCR_H);
    lv_obj_set_style_bg_color(pm_scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pm_scrim, LV_OPA_60, 0);
    lv_obj_add_flag(pm_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(pm_scrim, pm_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t *c = ui_card(pm_scrim, 290, 178);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(c);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, COL_PANEL2, 0);
    lv_obj_t *t = ui_label(c, &tt_font_14, COL_TEXT, TR(LV_SYMBOL_POWER "  Alimentation", LV_SYMBOL_POWER "  Power"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 2, 0);
    pm_button(c, 0, ICON_MOON, TR("Veille écran", "Screen sleep"), COL_PANEL2, 0);
    pm_button(c, 96, LV_SYMBOL_POWER, TR("Veille profonde", "Deep sleep"), lv_color_hex(0x5b3fb0), 1);
    pm_button(c, 192, LV_SYMBOL_REFRESH, TR("Redémarrer", "Restart"), lv_color_hex(0x1f6feb), 2);
    lv_obj_t *n = ui_label(c, &tt_font_12, COL_DIM, TR("Veille profonde : la radio reçoit toujours, réveil par On/Off",
                                                         "Deep sleep: the radio keeps receiving, wake up with On/Off"));
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(n, 270);
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(n, LV_ALIGN_BOTTOM_MID, 0, 4);
}

/* ------------------------------------------------------------------ main */

static void slow_timer(lv_timer_t *t)
{
    (void)t;
    if(pm_screen_off()) return;
    if(save_due && (int32_t)(lv_tick_get() - save_due) >= 0) { save_due = 0; hw_settings_save(); }
    update_status();
    view_t *v = &vs[nvs - 1];
    if(v->obj == desk) update_desktop();
    else if(v->tick) v->tick();
    else if(v->app && v->app->tick) v->app->tick();
}

static void fast_timer(lv_timer_t *t) { (void)t; music_poll(); }
static void energy_timer(lv_timer_t *t) { (void)t; energy_sample(); }

void ui_build(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_set_style_text_color(scr, COL_TEXT, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    content = ui_plain(scr);
    lv_obj_set_size(content, SCR_W, CONTENT_H);
    lv_obj_set_pos(content, 0, STATUS_H);
    build_status(scr);
    build_desktop();
    build_grid();
    push(desk, "", 0, 0, 0);

    pm_set_long_press_cb(ui_power_menu);
    lv_timer_create(slow_timer, 500, NULL);
    lv_timer_create(fast_timer, 200, NULL);
    lv_timer_create(energy_timer, 30000, NULL);
    energy_sample();
}

/* simulator: show one view (see main.c --sim) */
void ui_sim(int view)
{
    extern void settings_sim(int page);
    switch(view) {
    case 1: grid_open(NULL); break;
    case 2: ui_open(&app_gps); break;
    case 3: ui_open(&app_sat); break;
    case 4: ui_open(&app_music); break;
    case 5: { extern void energy_sim(void); ui_open(&app_energy); energy_sim(); break; }
    case 6: ui_open(&app_settings); break;
    case 7: case 11: case 12: case 13: ui_open(&app_settings); settings_sim(view); break;
    case 64: ui_open(&app_settings); settings_sim(view); break;   /* sleep */
    case 41: ui_open(&app_settings); settings_sim(16); break;   /* language */
    case 8: quick_open(NULL); break;
    case 9: ui_power_menu(); break;
    case 10: ui_open(&app_music); music_sim_files(); break;
    case 14: ui_open(&app_map); break;
    case 51: case 52: case 53: case 54: case 55: case 56: { extern void map_sim(int); ui_open(&app_map); map_sim(view); break; }
    case 57: ui_open(&app_stories); break;
    case 60: ui_open(&app_assistant); break;
    case 61: case 62: case 63: { extern void stories_sim(int); ui_open(&app_assistant); stories_sim(view); break; }
    case 58: case 59: { extern void stories_sim(int); ui_open(&app_stories); stories_sim(view); break; }
    case 15: { extern void calib_start(void); calib_start(); break; }
    case 16: case 17: case 18: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 40: case 42: case 43: case 44: case 45: case 46: case 47: case 48: case 49: case 50: { extern void mesh_sim(int); ui_open(&app_mesh); mesh_sim(view); break; }
    }
}
