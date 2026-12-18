/*
 * calib.c - touchscreen calibration (Paramètres > Affichage).
 *
 * The TomTom driver (drivers/barcelona/ts) maps raw ADC values linearly with
 * four bounds only:
 *     x = C_x - (15 + (raw_x - xMin) * (C_x - 30) / (xMax - xMin))   (x is mirrored)
 *     y =        15 + (raw_y - yMin) * (C_y - 30) / (yMax - yMin)
 * with C = screen size - 1. Four targets near the corners are touched in raw
 * mode, the bounds are solved from them, applied at once and tested; "Enregistrer"
 * writes /mnt/flash/tt-mesh-ui.cal, read at start-up (the SD card is mounted
 * later), and a copy in /mnt/sdcard/calib.txt ("xMax xMin yMax yMin", the
 * format of TomTom's ttcalib). Without a choice within 20 s the previous
 * calibration comes back, so a bad calibration can never lock the screen.
 */
#include "ui_common.h"
#include "audio.h"
#include "tt_sys.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern void (*ts_raw_hook)(int pressed, int x, int y);
extern int  ts_raw_mode(int on);
extern int  ts_get_bounds(int *b);
extern int  ts_set_bounds(const int *b);
extern void ts_reload_calibration(void);
extern int  ts_present(void);

#define CALIB_FILE  "/mnt/flash/tt-mesh-ui.cal"   /* read at start-up (flash is mounted first) */
#define CALIB_SD    "/mnt/sdcard/calib.txt"       /* copy, TomTom ttcalib format */
#define MARGIN      30           /* target distance from the screen edges */
#define TEST_MS     20000

static lv_obj_t *ov, *target, *msg, *dot, *bar;
static lv_timer_t *timer;
static int step, n, old[4], have_old;
static long acc_x, acc_y;
static int rx[4], ry[4];
static uint32_t test_t0;

static void target_pos(int i, int *x, int *y)
{
    *x = (i == 1 || i == 2) ? SCR_W - 1 - MARGIN : MARGIN;
    *y = (i >= 2) ? SCR_H - 1 - MARGIN : MARGIN;
}

static void show_target(void)
{
    int x, y; target_pos(step, &x, &y);
    lv_obj_set_pos(target, x - 20, y - 20);
    lv_label_set_text_fmt(msg, TR("Touchez le centre de la cible (%d/4)\navec un stylet ou un ongle", "Touch the centre of the target (%d/4)\nwith a stylus or a fingernail"), step + 1);
}

static void calib_close(void)
{
    ts_raw_hook = 0;
    ts_raw_mode(0);
    if(timer) { lv_timer_delete(timer); timer = 0; }
    if(ov) { lv_obj_delete_async(ov); ov = 0; }
}

static void restore_old(void)
{
    if(have_old) ts_set_bounds(old);
}

static void raw_cb(int pressed, int x, int y);

static void start_targets(void)
{
    step = 0; n = 0; acc_x = acc_y = 0;
    lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(target, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    show_target();
    ts_raw_mode(1);
    ts_raw_hook = raw_cb;
}

/* bounds from the 4 raw samples; 0 if the points make no sense */
static int solve(int *b)
{
    long cx = SCR_W - 1, cy = SCR_H - 1;
    /* x, in the driver's mirrored coordinate v = C_x - x */
    long vL = cx - MARGIN, vR = MARGIN;
    long rL = (rx[0] + rx[3]) / 2, rR = (rx[1] + rx[2]) / 2;
    long sT = MARGIN, sB = cy - MARGIN;
    long rT = (ry[0] + ry[1]) / 2, rB = (ry[2] + ry[3]) / 2;
    if(labs(rL - rR) < 100 || labs(rB - rT) < 100) return 0;
    /* raw units per pixel, x1000 */
    long kx = (rL - rR) * 1000 / (vL - vR);
    long ky = (rB - rT) * 1000 / (sB - sT);
    b[0] = (int)(rR - (vR - 15) * kx / 1000);            /* xMin */
    b[1] = (int)(b[0] + (cx - 30) * kx / 1000);           /* xMax */
    b[2] = (int)(rT - (sT - 15) * ky / 1000);            /* yMin */
    b[3] = (int)(b[2] + (cy - 30) * ky / 1000);           /* yMax */
    return b[0] != b[1] && b[2] != b[3];
}

static void start_test(void)
{
    lv_obj_add_flag(target, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
    lv_label_set_text(msg, TR("Touchez l'écran : le point doit suivre le doigt.\n"
                              "Sans choix, l'ancien réglage revient dans 20 s.",
                              "Touch the screen: the dot must follow your finger.\n"
                              "Without a choice, the old setting comes back in 20 s."));
    test_t0 = lv_tick_get();
}

static void raw_cb(int pressed, int x, int y)
{
    lv_display_trigger_activity(NULL);
    if(pressed) {
        if(x <= 0 || y <= 0) return;
        acc_x += x; acc_y += y; n++;
        return;
    }
    if(n < 3) { n = 0; acc_x = acc_y = 0; return; }   /* too short: ignore */
    rx[step] = (int)(acc_x / n); ry[step] = (int)(acc_y / n);
    n = 0; acc_x = acc_y = 0;
    audio_cmd(ACMD_BEEP, 0);
    if(++step < 4) { show_target(); return; }

    ts_raw_hook = 0;
    ts_raw_mode(0);
    int b[4];
    if(!solve(b)) {
        lv_label_set_text(msg, TR("Points incohérents, on recommence.", "Inconsistent points, starting again."));
        start_targets();
        return;
    }
    ts_set_bounds(b);
    start_test();
}

static void ov_press(lv_event_t *e)
{
    (void)e;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(dot, p.x - 6, p.y - 6);
    test_t0 = lv_tick_get();
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if(!lv_obj_has_flag(bar, LV_OBJ_FLAG_HIDDEN) && lv_tick_elaps(test_t0) > TEST_MS) {
        restore_old();
        calib_close();
    }
}

static void btn_save(lv_event_t *e)
{
    (void)e;
    int b[4];
    if(ts_get_bounds(b) == 0) {
        char buf[64];
        int len = snprintf(buf, sizeof(buf), "%d %d %d %d\n", b[1], b[0], b[3], b[2]);
        int fd = tt_open(CALIB_FILE, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
        if(fd >= 0) { tt_write(fd, buf, len); tt_close(fd); }
        fd = tt_open(CALIB_SD, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
        if(fd >= 0) { tt_write(fd, buf, len); tt_close(fd); }
        tt_sync();
    }
    calib_close();
}
static void btn_retry(lv_event_t *e) { (void)e; restore_old(); start_targets(); }
static void btn_cancel(lv_event_t *e) { (void)e; restore_old(); calib_close(); }

static lv_obj_t *button(lv_obj_t *p, const char *txt, lv_color_t c, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, (SCR_W - 40) / 3, 40);
    lv_obj_set_style_bg_color(b, c, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_label(b, &tt_font_14, COL_TEXT, txt));
    return b;
}

void calib_start(void)
{
    if(ov) return;
    have_old = ts_get_bounds(old) == 0;

    ov = ui_plain(lv_layer_sys());
    lv_obj_set_size(ov, SCR_W, SCR_H);
    lv_obj_set_style_bg_color(ov, COL_BG, 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(ov, ov_press, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(ov, ov_press, LV_EVENT_PRESSED, NULL);

    msg = ui_label(ov, &tt_font_14, COL_TEXT, "");
    lv_obj_set_width(msg, SCR_W - 2 * MARGIN - 50);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(msg, LV_ALIGN_CENTER, 0, -20);

    /* target: a ring with a cross, 40x40, centred on the point */
    target = ui_plain(ov);
    lv_obj_set_size(target, 40, 40);
    lv_obj_set_style_radius(target, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(target, 2, 0);
    lv_obj_set_style_border_color(target, COL_ACCENT, 0);
    lv_obj_t *h = ui_plain(target);
    lv_obj_set_size(h, 40, 2); lv_obj_center(h);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(h, COL_TEXT, 0);
    lv_obj_t *v = ui_plain(target);
    lv_obj_set_size(v, 2, 40); lv_obj_center(v);
    lv_obj_set_style_bg_opa(v, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(v, COL_TEXT, 0);

    dot = ui_plain(ov);
    lv_obj_set_size(dot, 12, 12);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, COL_OK, 0);

    bar = ui_plain(ov);
    lv_obj_set_size(bar, SCR_W - 16, 44);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    button(bar, TR("Annuler", "Cancel"), COL_PANEL2, btn_cancel);
    button(bar, TR("Recommencer", "Retry"), COL_PANEL2, btn_retry);
    button(bar, TR(LV_SYMBOL_OK " Enregistrer", LV_SYMBOL_OK " Save"), COL_ACCENT, btn_save);

    timer = lv_timer_create(tick, 500, NULL);
    if(!ts_present()) {                     /* simulator / no touchscreen: show the first target */
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
        step = 0; show_target();
        return;
    }
    start_targets();
}

/* back to the factory calibration (/mnt/flash/sysfile/cal) */
void calib_reset(void)
{
    tt_unlink(CALIB_FILE);
    tt_unlink(CALIB_SD);
    tt_sync();
    ts_reload_calibration();
}

int calib_custom(void) { return tt_file_exists(CALIB_FILE) || tt_file_exists(CALIB_SD); }
