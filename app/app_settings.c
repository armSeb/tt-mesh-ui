/*
 * app_settings.c - "Paramètres": display, sound, sleep, GPS, Bluetooth,
 * date & time zone, USB network, about. Every section is a sub-page.
 */
#include "ui_common.h"
#include "hw.h"
#include "gps.h"
#include "power.h"
#include "audio.h"
#include "tz.h"
#include "tt_sys.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifndef TT_VERSION
#define TT_VERSION "dev"
#endif
#ifndef TT_BUILD_DATE
#define TT_BUILD_DATE "?"
#endif

static lv_obj_t *it_disp, *it_sound, *it_sleep, *it_gps, *it_bt, *it_time, *it_usb;
static lv_obj_t *x1, *x2, *x3, *x4, *x5, *x6, *x7, *x8, *x9, *x10, *x11;   /* sub-page value items */

static const int scr_opts[] = { 15, 30, 60, 120, 300, 0 };
static const int deep_opts[] = { 2, 5, 10, 30, 0 };

static const char *onoff(int v) { return v ? "activé" : "désactivé"; }

/* ------------------------------------------------------------- display */

static void bl_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target(e));
    ui_set_backlight(v);
    lv_label_set_text_fmt(lv_event_get_user_data(e), "%d %%", v);
}

static void disp_tick(void)
{
    int lx = hw_lightsensor();
    if(lx >= 0) ui_set_value(x1, "%d", lx); else ui_set_value(x1, "absent");
}

extern void calib_start(void);
extern void calib_reset(void);
extern int  calib_custom(void);
static void calib_cb(lv_event_t *e) { (void)e; calib_start(); }
static void calib_reset_cb(lv_event_t *e)
{
    calib_reset();
    lv_obj_t *it = lv_event_get_target(e);
    lv_obj_add_state(it, LV_STATE_DISABLED);
    ui_set_value(it, "fait");
}

static void page_display(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Affichage", disp_tick));
    lv_obj_t *v;
    ui_list_slider(l, ICON_SUN, "Luminosité", 5, 100, settings.backlight, bl_cb, &v);
    lv_label_set_text_fmt(v, "%d %%", settings.backlight);
    x1 = ui_list_item(l, LV_SYMBOL_EYE_OPEN, "Capteur de lumière", "");
    lv_obj_t *c = ui_list_item(l, ICON_PIN, "Calibrer le tactile", calib_custom() ? "personnalisé" : "usine");
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, calib_cb, LV_EVENT_CLICKED, NULL);
    if(calib_custom()) {
        c = ui_list_item(l, LV_SYMBOL_REFRESH, "Revenir au réglage d'usine", "");
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, calib_reset_cb, LV_EVENT_CLICKED, NULL);
    }
    ui_list_note(l, "Le réglage de luminosité est aussi accessible en touchant les icônes de la barre d'état.");
    disp_tick();
}

/* --------------------------------------------------------------- sound */

static void vol_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target(e));
    ui_set_volume(v);
    lv_label_set_text_fmt(lv_event_get_user_data(e), v ? "%d %%" : "muet", v);
}
static void vol_rel(lv_event_t *e) { (void)e; audio_cmd(ACMD_BEEP, 0); }

static void page_sound(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Son", 0));
    lv_obj_t *v;
    lv_obj_t *s = ui_list_slider(l, LV_SYMBOL_VOLUME_MAX, "Volume", 0, 100, settings.volume, vol_cb, &v);
    lv_obj_add_event_cb(s, vol_rel, LV_EVENT_RELEASED, NULL);
    lv_label_set_text_fmt(v, settings.volume ? "%d %%" : "muet", settings.volume);
    ui_list_note(l, "Haut-parleur interne (codec WM8711). Un bip confirme le niveau.");
}

/* --------------------------------------------------------------- sleep */

static void scr_cb(lv_event_t *e)
{
    settings.screen_timeout = scr_opts[lv_dropdown_get_selected(lv_event_get_target(e))];
    ui_save_soon(500);
}

static void deep_cb(lv_event_t *e)
{
    settings.deep_sleep = deep_opts[lv_dropdown_get_selected(lv_event_get_target(e))];
    ui_save_soon(500);
}

static int idx_of(const int *t, int n, int v) { for(int i = 0; i < n; i++) if(t[i] == v) return i; return n - 1; }

static void page_sleep(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Veille", 0));
    ui_list_dropdown(l, ICON_MOON, "Extinction écran", "15 s\n30 s\n1 min\n2 min\n5 min\njamais",
                     idx_of(scr_opts, 6, settings.screen_timeout), scr_cb);
    ui_list_dropdown(l, LV_SYMBOL_POWER, "Veille profonde", "2 min\n5 min\n10 min\n30 min\njamais",
                     idx_of(deep_opts, 5, settings.deep_sleep), deep_cb);
    ui_list_note(l, pm_has_long_press()
        ? "Bouton On/Off : appui court = écran éteint / allumé, appui long = menu Alimentation. "
          "Toucher l'écran le rallume aussi.\nVeille profonde : écran éteint depuis le délai choisi, "
          "sans musique ni USB. Réveil par On/Off."
        : "Bouton On/Off : écran éteint / allumé (appui long non disponible avec ce noyau). "
          "Toucher l'écran le rallume aussi.\nVeille profonde : écran éteint depuis le délai choisi, "
          "sans musique ni USB. Réveil par On/Off.");
}

/* ----------------------------------------------------------------- GPS */

static void gps_sw(lv_event_t *e)
{
    settings.gps_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hw_gps_enable(settings.gps_on);
    ui_save_soon(300);
}

static void gps_page_tick(void)
{
    ui_set_value(x1, "%s", settings.gps_on ? gps.status : "arrêté");
    if(gps.valid) ui_set_value(x2, "%s · %d sat.", gps.fix_mode == 3 ? "3D" : "2D", gps.sats_used);
    else ui_set_value(x2, "aucun");
    ui_set_value(x3, "%u", (unsigned)gps.sentences);
}

static void page_gps(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("GPS", gps_page_tick));
    ui_list_switch(l, LV_SYMBOL_GPS, "GPS activé", settings.gps_on, gps_sw);
    x1 = ui_list_item(l, ICON_INFO, "État", "");
    x2 = ui_list_item(l, ICON_PIN, "Position", "");
    x3 = ui_list_item(l, ICON_CHART, "Trames NMEA", "");
    char gl[4] = "", gt[8] = "";
    tt_read_file("/proc/barcelona/gldetected", gl, sizeof(gl));
    tt_read_file("/proc/barcelona/gpstype", gt, sizeof(gt));
    ui_list_item(l, ICON_CHIP, "Puce", gl[0] != '1' ? "SiRF / NMEA" :
                 atoi(gt) == 130 ? "Broadcom BCM4750 (glgps)" : "Global Locate (gltt)");
    ui_list_note(l, "Désactivé, le récepteur est arrêté (économie d'énergie). L'heure système est "
                    "réglée par le GPS dès le premier fix.");
    gps_page_tick();
}

/* ----------------------------------------------------------- Bluetooth */

static void bt_sw(lv_event_t *e)
{
    settings.bt_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hw_bt_enable(settings.bt_on);
    ui_save_soon(300);
}

static void page_bt(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Bluetooth", 0));
    int ok = hw_bt_present();
    lv_obj_t *sw = ui_list_switch(l, LV_SYMBOL_BLUETOOTH, "Bluetooth activé", settings.bt_on && ok, bt_sw);
    if(!ok) lv_obj_add_state(sw, LV_STATE_DISABLED);
    char dev[24] = "?", spd[16] = "?";
    tt_read_file("/proc/barcelona/btdev", dev, sizeof(dev));
    tt_read_file("/proc/barcelona/btspeed", spd, sizeof(spd));
    char *n; if((n = strchr(dev, '\n'))) *n = 0;
    if((n = strchr(spd, '\n'))) *n = 0;
    char buf[64]; snprintf(buf, sizeof(buf), "%s · %s bauds", dev, spd);
    ui_list_item(l, ICON_CHIP, "Puce", ok ? "CSR BlueCore3" : "absente");
    if(ok) ui_list_item(l, LV_SYMBOL_SETTINGS, "Liaison", buf);
    ui_list_note(l, "Pilote libre en cours d'écriture (BCSP + initialisation CSR, sans le firmware TomTom). "
                    "Le choix est mémorisé, le scan des appareils arrivera avec lui. Bluetooth classique "
                    "uniquement : la BlueCore3 ne fait pas de BLE.");
}

/* ------------------------------------------------------- date and time */

static void tz_pick(lv_event_t *e)
{
    settings.tz = (int)(intptr_t)lv_event_get_user_data(e);
    ui_save_soon(300);
    ui_back();
}

static void page_tz(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Fuseau horaire", 0));
    lv_obj_t *cur = 0;
    for(int i = 0; i < tz_count(); i++) {
        lv_obj_t *it = ui_list_item(l, i == settings.tz ? LV_SYMBOL_OK : "   ", tz_name(i), tz_has_dst(i) ? ICON_SUN : "");
        lv_obj_set_width(lv_obj_get_child(it, 0), 262 + DW);
        lv_obj_set_width(lv_obj_get_child(it, 1), 24);
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, tz_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if(i == settings.tz) { cur = it; lv_obj_set_style_text_color(it, COL_ACCENT, 0); }
    }
    if(cur) lv_obj_scroll_to_view(cur, LV_ANIM_OFF);
}

static void dst_sw(lv_event_t *e)
{
    settings.tz_auto_dst = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    ui_save_soon(300);
}

static void time_tick(void)
{
    if(tz_clock_valid()) {
        tz_tm_t t; tz_localtime(tz_now_utc(), &t);
        ui_set_value(x1, "%02d:%02d:%02d", t.hh, t.mm, t.ss);
        ui_set_value(x2, "%02d/%02d/%04d", t.day, t.mon, t.year);
        int o = t.off_min < 0 ? -t.off_min : t.off_min;
        if(o % 60) ui_set_value(x3, "UTC%c%d:%02d%s", t.off_min < 0 ? '-' : '+', o / 60, o % 60, t.dst ? " (été)" : "");
        else ui_set_value(x3, "UTC%c%d%s", t.off_min < 0 ? '-' : '+', o / 60, t.dst ? " (heure d'été)" : tz_has_dst(settings.tz) && settings.tz_auto_dst ? " (heure d'hiver)" : "");
    } else {
        ui_set_value(x1, "non réglée");
        ui_set_value(x2, "--");
        ui_set_value(x3, "--");
    }
    ui_set_value(x4, "%s", tz_name(settings.tz));
    ui_set_value(x5, "%s", gps.valid && gps.date_valid ? "GPS" : tz_clock_valid() ? "horloge interne" : "aucune");
}

static void page_time(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Date et heure", time_tick));
    x1 = ui_list_item(l, ICON_CLOCK, "Heure locale", "");
    x2 = ui_list_item(l, ICON_CHART, "Date", "");
    x3 = ui_list_item(l, ICON_GLOBE, "Décalage", "");
    x4 = ui_list_item(l, ICON_PIN, "Fuseau", "");
    lv_obj_add_flag(x4, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(x4, page_tz, LV_EVENT_CLICKED, NULL);
    ui_list_switch(l, ICON_SUN, "Heure d'été automatique", settings.tz_auto_dst, dst_sw);
    x5 = ui_list_item(l, LV_SYMBOL_GPS, "Source", "");
    ui_list_note(l, "L'horloge est réglée en UTC par le GPS puis conservée par l'horloge temps réel. "
                    "Le passage heure d'été / heure d'hiver est calculé selon la règle du fuseau.");
    time_tick();
}

/* --------------------------------------------------------- USB network */

static void usb_sw(lv_event_t *e)
{
    settings.usb_debug = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    hw_usb_debug(settings.usb_debug);
    ui_save_soon(300);
}

static void page_usb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("Réseau USB", 0));
    lv_obj_t *sw = ui_list_switch(l, LV_SYMBOL_USB, "Ethernet USB + telnet", settings.usb_debug, usb_sw);
    if(!hw_usb_available()) lv_obj_add_state(sw, LV_STATE_DISABLED);
    ui_list_item(l, ICON_NETWORK, "Adresse du TomTom", USB_IP);
    ui_list_item(l, LV_SYMBOL_HOME, "PC (DHCP)", USB_DHCP " – .102");
    ui_list_item(l, ICON_COMMENT, "Connexion", "telnet " USB_IP);
    ui_list_note(l, hw_usb_available()
        ? "Le TomTom apparaît comme une carte réseau USB (RNDIS/CDC Ethernet). Sous-réseau "
          "192.168.2.0/24 pour ne pas entrer en conflit avec une box en 192.168.1.x."
        : "Gadget USB absent de ce noyau.");
}

/* --------------------------------------------------------------- about */

static void about_tick(void)
{
    char mi[512] = ""; tt_read_file("/proc/meminfo", mi, sizeof(mi));
    long mt = 0, mf = 0; char *q;
    if((q = strstr(mi, "MemTotal:"))) mt = atol(q + 9);
    if((q = strstr(mi, "MemFree:"))) mf = atol(q + 8);
    ui_set_value(x5, "%ld / %ld Mo", mf / 1024, mt / 1024);
    struct tt_statfs fs;
    if(hw_sd_mounted() && tt_statfs("/mnt/sdcard", &fs) == 0)
        ui_set_value(x6, "%ld / %ld Mo", (long)((long long)fs.f_bavail * fs.f_bsize >> 20),
                     (long)((long long)fs.f_blocks * fs.f_bsize >> 20));
    else ui_set_value(x6, "non montée");
    if(tt_statfs("/mnt/flash", &fs) == 0)
        ui_set_value(x7, "%ld / %ld Ko", (long)((long long)fs.f_bavail * fs.f_bsize >> 10),
                     (long)((long long)fs.f_blocks * fs.f_bsize >> 10));
    int mhz = pm_cpu_mhz();
    if(mhz > 0) ui_set_value(x8, "%d MHz · %s", mhz, pm_governor()); else ui_set_value(x8, "fréquence fixe");
    char up[64] = ""; tt_read_file("/proc/uptime", up, sizeof(up));
    long s = atol(up);
    ui_set_value(x9, "%ld j %02ld:%02ld:%02ld", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
    char la[64] = ""; tt_read_file("/proc/loadavg", la, sizeof(la));
    if((q = strchr(la, ' ')) && (q = strchr(q + 1, ' ')) && (q = strchr(q + 1, ' '))) *q = 0;
    ui_set_value(x10, "%s", la);
    ui_set_value(x11, "%u trames · %s", (unsigned)gps.sentences, settings.gps_on ? "actif" : "arrêté");
}

static void page_about(lv_event_t *e)
{
    (void)e;
    lv_obj_t *l = ui_list(ui_push_page("À propos", about_tick));
    static char model[48], cpu[16], ver[64], bootdev[8];
    if(!model[0]) {
        tt_read_file("/proc/barcelona/modelname", model, sizeof(model));
        tt_read_file("/proc/barcelona/cputype", cpu, sizeof(cpu));
        char v[256] = ""; tt_read_file("/proc/version", v, sizeof(v));
        sscanf(v, "Linux version %63s", ver);
        char *n; if((n = strchr(model, '\n'))) *n = 0;
        if((n = strchr(cpu, '\n'))) *n = 0;
        if(!model[0]) strcpy(model, "?");
        tt_read_file("/proc/barcelona/bootdevice", bootdev, sizeof(bootdev));
    }
    lv_obj_t *h = ui_label(l, &tt_font_20, COL_TEXT, APP_NAME);
    lv_obj_set_style_pad_left(h, 12, 0);
    lv_obj_set_style_pad_top(h, 8, 0);
    lv_obj_t *v = ui_label(l, &tt_font_12, COL_DIM, "version " TT_VERSION " · compilé le " TT_BUILD_DATE);
    lv_obj_set_style_pad_left(v, 12, 0);
    lv_obj_set_style_pad_bottom(v, 6, 0);
    ui_list_item(l, ICON_PIN, "Modèle", model);
    char c[48]; snprintf(c, sizeof(c), "%s · ARM926EJ-S", cpu[0] ? cpu : "S3C2412");
    ui_list_item(l, ICON_CHIP, "Processeur", c);
    x8 = ui_list_item(l, ICON_GAUGE, "Fréquence", "");
    ui_list_item(l, ICON_SLIDERS, "Noyau", ver);
    x5 = ui_list_item(l, ICON_CHART, "Mémoire libre", "");
    x6 = ui_list_item(l, LV_SYMBOL_SD_CARD, "SD libre", "");
    x7 = ui_list_item(l, LV_SYMBOL_DRIVE, "Flash libre", "");
    x9 = ui_list_item(l, ICON_HOURGLASS, "Allumé depuis", "");
    x10 = ui_list_item(l, ICON_GAUGE, "Charge système", "");
    x11 = ui_list_item(l, LV_SYMBOL_GPS, "GPS", "");
    ui_list_note(l, "Logiciel libre, compilé entièrement depuis les sources (noyau GPL TomTom, BusyBox, "
                    "LVGL, libxmp). Aucun binaire TomTom n'est distribué.\ngithub.com/…/tt-mesh-ui");
    about_tick();
}

/* ---------------------------------------------------------------- main */

static void settings_tick(void)
{
    ui_set_value(it_disp, "%d %%", settings.backlight);
    ui_set_value(it_sound, settings.volume ? "%d %%" : "muet", settings.volume);
    if(settings.screen_timeout) ui_set_value(it_sleep, "écran %d %s", settings.screen_timeout >= 60 ? settings.screen_timeout / 60 : settings.screen_timeout,
                                             settings.screen_timeout >= 60 ? "min" : "s");
    else ui_set_value(it_sleep, "écran jamais");
    ui_set_value(it_gps, "%s", onoff(settings.gps_on));
    ui_set_value(it_bt, "%s", hw_bt_present() ? onoff(settings.bt_on) : "absent");
    ui_set_value(it_usb, "%s", onoff(settings.usb_debug));
    if(tz_clock_valid()) {
        tz_tm_t t; tz_localtime(tz_now_utc(), &t);
        ui_set_value(it_time, "%02d:%02d · UTC%+d", t.hh, t.mm, t.off_min / 60);
    } else ui_set_value(it_time, "non réglée");
}

static lv_obj_t *entry(lv_obj_t *l, const char *icon, const char *txt, lv_event_cb_t cb)
{
    lv_obj_t *it = ui_list_item(l, icon, txt, "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *chev = ui_label(it, &tt_font_12, COL_DIM, LV_SYMBOL_RIGHT);
    lv_obj_align(chev, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *v = lv_obj_get_user_data(it);
    lv_obj_set_width(v, 148 + DW / 2);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, -18, 0);
    return it;
}

static void settings_build(lv_obj_t *p)
{
    lv_obj_t *l = ui_list(p);
    it_disp = entry(l, ICON_SUN, "Affichage", page_display);
    it_sound = entry(l, LV_SYMBOL_VOLUME_MAX, "Son", page_sound);
    it_sleep = entry(l, ICON_MOON, "Veille", page_sleep);
    it_gps = entry(l, LV_SYMBOL_GPS, "GPS", page_gps);
    it_bt = entry(l, LV_SYMBOL_BLUETOOTH, "Bluetooth", page_bt);
    it_time = entry(l, ICON_CLOCK, "Date et heure", page_time);
    it_usb = entry(l, LV_SYMBOL_USB, "Réseau USB", page_usb);
    entry(l, ICON_INFO, "À propos", page_about);
    settings_tick();
}

void settings_sim(int view)
{
    switch(view) {
    case 7: page_about(NULL); break;
    case 11: page_time(NULL); page_tz(NULL); break;
    case 12: page_display(NULL); break;
    case 13: page_time(NULL); break;
    }
}

const app_t app_settings = { LV_SYMBOL_SETTINGS, "Paramètres", 0x57606a, settings_build, settings_tick, 0 };
