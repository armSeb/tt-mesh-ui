/*
 * ui_common.h - shared look and navigation of the tt-mesh-ui system UI.
 *
 * Screen size comes from /dev/fb at start-up: 320x240 on the ONE, 480x272 on
 * the XL. Layouts are written for 320x240 and grow by DW/DH. Status bar (STATUS_H) on top, then a content area where
 * "views" are stacked: desktop -> app grid -> app -> sub-pages. Apps build
 * their page lazily, the first time they are opened (fast boot).
 */
#ifndef UI_COMMON_H
#define UI_COMMON_H
#include "lvgl.h"
#include "i18n.h"

LV_FONT_DECLARE(tt_font_12)
LV_FONT_DECLARE(tt_font_14)
LV_FONT_DECLARE(tt_font_20)
LV_FONT_DECLARE(tt_font_32)
LV_FONT_DECLARE(tt_font_clock)

/* palette (0.9.0): slate blue rather than near-black, softer and a bit lighter */
#define COL_BG      lv_color_hex(0x182231)
#define COL_BAR     lv_color_hex(0x101824)
#define COL_PANEL   lv_color_hex(0x223047)
#define COL_PANEL2  lv_color_hex(0x2e3f5a)
#define COL_TEXT    lv_color_hex(0xf1f5fb)
#define COL_DIM     lv_color_hex(0xa3b2c7)
#define COL_ACCENT  lv_color_hex(0x4c9bff)
#define COL_OK      lv_color_hex(0x4ade80)
#define COL_WARN    lv_color_hex(0xf5b942)
#define COL_BAD     lv_color_hex(0xff6b6b)
#define COL_MINE    lv_color_hex(0x3b82f6)   /* our message bubbles */
#define COL_FAILED  lv_color_hex(0x9b3f48)

extern int ui_scr_w, ui_scr_h;          /* set from the framebuffer before ui_init() */
#define SCR_W     ui_scr_w
#define SCR_H     ui_scr_h
#define DW        (SCR_W - 320)            /* extra width over the ONE's 320x240 */
#define DH        (SCR_H - 240)            /* extra height */
#define STATUS_H  (SCR_H >= 272 ? 32 : 26)   /* tall enough to touch */
#define CONTENT_H (SCR_H - STATUS_H)

/* Font Awesome 5 icons added by tools/mkfonts.sh (UTF-8) */
#define ICON_GRID      "\xEF\x80\x8A"   /* F00A */
#define ICON_CLOCK     "\xEF\x80\x97"   /* F017 */
#define ICON_CHART     "\xEF\x88\x81"   /* F201 */
#define ICON_INFO      "\xEF\x81\x9A"   /* F05A */
#define ICON_GLOBE     "\xEF\x82\xAC"   /* F0AC */
#define ICON_MOON      "\xEF\x86\x86"   /* F186 */
#define ICON_SUN       "\xEF\x86\x85"   /* F185 */
#define ICON_COMPASS   "\xEF\x85\x8E"   /* F14E */
#define ICON_GAUGE     "\xEF\x8F\xBD"   /* F3FD */
#define ICON_PLUG      "\xEF\x87\xA6"   /* F1E6 */
#define ICON_SLIDERS   "\xEF\x87\x9E"   /* F1DE */
#define ICON_CHIP      "\xEF\x8B\x9B"   /* F2DB */
#define ICON_NETWORK   "\xEF\x9B\xBF"   /* F6FF */
#define ICON_COMMENT   "\xEF\x81\xB5"   /* F075 */
#define ICON_PIN       "\xEF\x8F\x85"   /* F3C5 */
#define ICON_SATELLITE "\xEF\x9E\xBF"   /* F7BF */
#define ICON_LANGUAGE  "\xEF\x86\xAB"   /* F1AB */
#define ICON_HOURGLASS "\xEF\x89\x94"   /* F254 */
#define ICON_BELL      "\xEF\x83\xB3"   /* F0F3 */
#define ICON_SEND      "\xEF\x87\x98"   /* F1D8 paper plane */
#define ICON_USER      "\xEF\x80\x87"   /* F007 */
#define ICON_TOWER     "\xEF\x94\x99"   /* F519 broadcast tower */
#define ICON_HASH      "\xEF\x8A\x92"   /* F292 */
#define ICON_COMMENTS  "\xEF\x82\x86"   /* F086 */
#define ICON_CHECK2    "\xEF\x95\xA0"   /* F560 check double */
#define ICON_USERS     "\xEF\x83\x80"   /* F0C0 */
#define ICON_DOTS      "\xEF\x92\xAD"   /* F4AD comment dots */
#define ICON_SEARCH    "\xEF\x80\x82"   /* F002 */

typedef struct app {
    const char *icon;
    const char *name;                     /* French */
    const char *name_en;                  /* English */
    uint32_t color;                       /* tile colour */
    void (*build)(lv_obj_t *page);        /* page is CONTENT_H high, built on first open */
    void (*tick)(void);                   /* every 500 ms while the app is on screen */
    void (*show)(void);                   /* optional: brought on screen */
} app_t;

#define APP_NAME_OF(a) TR((a)->name, (a)->name_en)

extern const app_t app_gps, app_map, app_sat, app_music, app_energy, app_settings, app_mesh, app_stories, app_assistant;

/* navigation */
void ui_open(const app_t *a);
void ui_go_home(void);
lv_obj_t *ui_push_page(const char *title, void (*tick)(void));  /* temporary sub-page, deleted on back */
void ui_back(void);
int  ui_app_visible(const app_t *a);     /* app (or one of its sub-pages) on screen */
void ui_retitle(void);                   /* refresh the status bar title of the top page */
int  mesh_unread(void);                  /* unread MeshCore messages (status bar) */
int  mesh_syncing(void);                 /* messages of the radio's queue read so far, 0 = no sync */
void map_show_node(const uint8_t *key32); /* map centred on a MeshCore node */
void ui_power_menu(void);
void ui_save_soon(int ms);

/* widgets */
lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, const char *txt);
lv_obj_t *ui_plain(lv_obj_t *parent);
lv_obj_t *ui_card(lv_obj_t *parent, int w, int h);
lv_obj_t *ui_list(lv_obj_t *page);                          /* full page, vertical scroll */
lv_obj_t *ui_list_item(lv_obj_t *list, const char *icon, const char *txt, const char *value);
lv_obj_t *ui_list_switch(lv_obj_t *list, const char *icon, const char *txt, int on, lv_event_cb_t cb);
lv_obj_t *ui_list_slider(lv_obj_t *list, const char *icon, const char *txt, int min, int max, int v,
                         lv_event_cb_t cb, lv_obj_t **val_label);
lv_obj_t *ui_list_dropdown(lv_obj_t *list, const char *icon, const char *txt, const char *opts, int sel,
                           lv_event_cb_t cb);
lv_obj_t *ui_list_note(lv_obj_t *list, const char *txt);
lv_obj_t *ui_keyboard(lv_obj_t *page, lv_obj_t *ta);        /* the message keyboard (app_mesh.c): READY, CANCEL */
void ui_set_value(lv_obj_t *item, const char *fmt, ...);    /* right-hand text of a ui_list_item */

/* shared actions (quick panel and settings) */
void ui_set_backlight(int pct);
void ui_set_volume(int pct);
const char *ui_volume_icon(void);

/* music state used by the desktop */
const char *music_now_playing(void);     /* NULL when idle */
void music_poll(void);                   /* autoplay, called every 200 ms */
void music_sim_files(void);

/* energy sampler, runs from boot */
void energy_sample(void);

#endif
