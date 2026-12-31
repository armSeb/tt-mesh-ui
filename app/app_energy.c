/*
 * app_energy.c - battery and power: level, voltage, charge current, estimated
 * consumption, capacity, autonomy, one hour of history.
 *
 * What the hardware gives: battery voltage (ADC, /dev/battery), charger state,
 * and the charge current (LTC3455 PROG pin, only while charging). There is no
 * discharge current sensor on the TomTom ONE: on battery the consumption is
 * estimated from the slope of the charge level over the last 10 to 60 min.
 */
#include "ui_common.h"
#include "hw.h"
#include "power.h"
#include "audio.h"
#include <stdio.h>
#include <string.h>

#define NHIST 120                 /* one sample every 30 s: one hour */

typedef struct { int16_t mv, ma; uint8_t pct, charge; uint32_t t; } sample_t;
static sample_t hist[NHIST];
static int nhist, hhead;          /* hhead = next slot */

static lv_obj_t *e_arc, *e_pct, *e_state, *e_rows[5], *e_chart;
static lv_chart_series_t *ser_v, *ser_i;

static const sample_t *hist_at(int back)   /* 0 = newest */
{
    if(back >= nhist) return 0;
    return &hist[(hhead - 1 - back + NHIST) % NHIST];
}

void energy_sample(void)
{
    battery_t b;
    if(hw_battery(&b) < 0) return;
    sample_t *s = &hist[hhead];
    s->mv = b.mv; s->pct = b.pct; s->charge = b.charge; s->ma = b.chg_ma; s->t = lv_tick_get();
    hhead = (hhead + 1) % NHIST;
    if(nhist < NHIST) nhist++;
    if(e_chart && ui_app_visible(&app_energy)) {
        lv_chart_set_next_value(e_chart, ser_v, b.mv);
        lv_chart_set_next_value(e_chart, ser_i, b.chg_ma > 0 ? b.chg_ma : LV_CHART_POINT_NONE);
    }
}

/* average level of 4 samples around index 'back' (smooths the ADC noise) */
static int avg_pct_mv(int back, int *mv)
{
    int n = 0, p = 0, v = 0;
    for(int i = back; i < back + 4; i++) {
        const sample_t *s = hist_at(i);
        if(!s) break;
        p += s->pct * 100; v += s->mv; n++;
    }
    if(mv) *mv = n ? v / n : 0;
    return n ? p / n : -1;            /* hundredths of % */
}

/* estimated discharge current in mA, -1 when not enough data on battery */
static int est_discharge(int *minutes)
{
    int k = 0;
    for(; k < nhist; k++) if(hist_at(k)->charge) break;       /* battery-only window */
    if(k < 24) return -1;                                       /* < 12 min of data */
    int p_now = avg_pct_mv(0, 0), p_old = avg_pct_mv(k - 4, 0);
    uint32_t dt = hist_at(0)->t - hist_at(k - 4)->t;
    if(dt < 600000 || p_old < 0) return -1;
    *minutes = dt / 60000;
    int dp = p_old - p_now;                                     /* hundredths of % */
    if(dp < 0) dp = 0;
    return (int)((long long)dp * BAT_MAH * 360 / dt);           /* (dp/1e4)*mAh / (dt/3.6e6 h) */
}

static void row(lv_obj_t *p, int i, int y)
{
    e_rows[i] = ui_label(p, i == 0 ? &tt_font_14 : &tt_font_12, i == 0 ? COL_TEXT : COL_DIM, "");
    lv_obj_set_width(e_rows[i], 196 + DW);
    lv_label_set_long_mode(e_rows[i], LV_LABEL_LONG_DOT);
    lv_obj_align(e_rows[i], LV_ALIGN_TOP_LEFT, 116, y);
}

static void energy_build(lv_obj_t *p)
{
    e_arc = lv_arc_create(p);
    lv_obj_set_size(e_arc, 96, 96);
    lv_obj_align(e_arc, LV_ALIGN_TOP_LEFT, 8, 4);
    lv_arc_set_bg_angles(e_arc, 135, 45);
    lv_arc_set_range(e_arc, 0, 100);
    lv_obj_remove_flag(e_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_style(e_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(e_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(e_arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(e_arc, COL_PANEL2, LV_PART_MAIN);
    e_pct = ui_label(p, &tt_font_20, COL_TEXT, "--");
    lv_obj_align_to(e_pct, e_arc, LV_ALIGN_CENTER, 0, -4);
    e_state = ui_label(p, &tt_font_12, COL_DIM, "");
    lv_obj_set_width(e_state, 96);
    lv_obj_set_style_text_align(e_state, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(e_state, e_arc, LV_ALIGN_BOTTOM_MID, 0, 2);

    row(p, 0, 6); row(p, 1, 30); row(p, 2, 48); row(p, 3, 66); row(p, 4, 84);

    e_chart = lv_chart_create(p);
    lv_obj_set_size(e_chart, 304 + DW, 92 + DH);
    lv_obj_align(e_chart, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_chart_set_type(e_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(e_chart, NHIST);
    lv_chart_set_update_mode(e_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_range(e_chart, LV_CHART_AXIS_PRIMARY_Y, 3400, 4250);
    lv_chart_set_range(e_chart, LV_CHART_AXIS_SECONDARY_Y, 0, 600);
    lv_chart_set_div_line_count(e_chart, 4, 0);
    lv_obj_set_style_bg_color(e_chart, COL_PANEL, 0);
    lv_obj_set_style_border_width(e_chart, 0, 0);
    lv_obj_set_style_radius(e_chart, 8, 0);
    lv_obj_set_style_pad_all(e_chart, 6, 0);
    lv_obj_set_style_line_color(e_chart, COL_PANEL2, LV_PART_MAIN);
    lv_obj_set_style_size(e_chart, 0, 0, LV_PART_INDICATOR);           /* no point markers */
    lv_obj_set_style_line_width(e_chart, 2, LV_PART_ITEMS);
    ser_v = lv_chart_add_series(e_chart, COL_OK, LV_CHART_AXIS_PRIMARY_Y);
    ser_i = lv_chart_add_series(e_chart, COL_WARN, LV_CHART_AXIS_SECONDARY_Y);
    lv_chart_set_all_value(e_chart, ser_v, LV_CHART_POINT_NONE);
    lv_chart_set_all_value(e_chart, ser_i, LV_CHART_POINT_NONE);
    lv_obj_t *lg = ui_label(p, &tt_font_12, COL_OK, TR("— tension 3,4…4,25 V", "— voltage 3.4…4.25 V"));
    lv_obj_align(lg, LV_ALIGN_TOP_LEFT, 12, 102);
    lg = ui_label(p, &tt_font_12, COL_WARN, TR("— charge (mA)", "— charge (mA)"));
    lv_obj_align(lg, LV_ALIGN_TOP_LEFT, 150 + DW / 2, 102);
    lg = ui_label(p, &tt_font_12, COL_DIM, TR("1 heure", "1 hour"));
    lv_obj_align(lg, LV_ALIGN_TOP_RIGHT, -12, 102);
}

static void energy_show(void)
{
    /* replay the history into the chart (it is only fed while visible) */
    lv_chart_set_all_value(e_chart, ser_v, LV_CHART_POINT_NONE);
    lv_chart_set_all_value(e_chart, ser_i, LV_CHART_POINT_NONE);
    for(int i = nhist - 1; i >= 0; i--) {
        const sample_t *s = hist_at(i);
        lv_chart_set_next_value(e_chart, ser_v, s->mv);
        lv_chart_set_next_value(e_chart, ser_i, s->ma > 0 ? s->ma : LV_CHART_POINT_NONE);
    }
    lv_chart_refresh(e_chart);
}

static void energy_tick(void)
{
    battery_t b;
    if(hw_battery(&b) < 0) { lv_label_set_text(e_rows[0], TR("Batterie : pilote absent", "Battery: no driver")); return; }
    lv_arc_set_value(e_arc, b.pct);
    lv_color_t c = b.charge ? COL_OK : b.pct < 15 ? COL_BAD : b.pct < 30 ? COL_WARN : COL_ACCENT;
    lv_obj_set_style_arc_color(e_arc, c, LV_PART_INDICATOR);
    lv_label_set_text_fmt(e_pct, "%d %%", b.pct);
    lv_obj_align_to(e_pct, e_arc, LV_ALIGN_CENTER, 0, -4);
    lv_label_set_text(e_state, b.charge == 2 ? TR(LV_SYMBOL_CHARGE " en charge", LV_SYMBOL_CHARGE " charging") : b.charge == 1 ? TR(ICON_PLUG " chargée", ICON_PLUG " charged") : TR("sur batterie", "on battery"));

    lv_label_set_text_fmt(e_rows[0], TR("%d,%02d V · %s", "%d.%02d V · %s"), b.mv / 1000, b.mv % 1000 / 10,
                          b.charge == 2 ? TR("en charge", "charging") : b.charge == 1 ? TR("secteur / USB", "mains / USB") : TR("sur batterie", "on battery"));
    int rem = b.pct * BAT_MAH / 100, mins = 0;
    if(b.charge == 2) {
        if(b.chg_ma >= 0) lv_label_set_text_fmt(e_rows[1], TR("Courant de charge : %d mA", "Charge current: %d mA"), b.chg_ma);
        else lv_label_set_text(e_rows[1], TR("Courant de charge : inconnu", "Charge current: unknown"));
        if(b.chg_ma > 20)
            lv_label_set_text_fmt(e_rows[3], TR("Pleine dans ≈ %d h %02d", "Full in ≈ %d h %02d"), (BAT_MAH - rem) * 60 / b.chg_ma / 60,
                                  (BAT_MAH - rem) * 60 / b.chg_ma % 60);
        else lv_label_set_text(e_rows[3], TR("Charge en cours", "Charging"));
    } else if(b.charge == 1) {
        lv_label_set_text(e_rows[1], TR("Charge terminée, alimentation externe", "Charged, external power"));
        lv_label_set_text(e_rows[3], "");
    } else {
        int ma = est_discharge(&mins);
        if(ma >= 0) {
            lv_label_set_text_fmt(e_rows[1], TR("Consommation ≈ %d mA (sur %d min)", "Draw ≈ %d mA (over %d min)"), ma, mins);
            if(ma > 5) lv_label_set_text_fmt(e_rows[3], TR("Autonomie ≈ %d h %02d", "Runtime ≈ %d h %02d"), rem * 60 / ma / 60, rem * 60 / ma % 60);
            else lv_label_set_text(e_rows[3], TR("Autonomie : plusieurs jours", "Runtime: several days"));
        } else {
            lv_label_set_text(e_rows[1], TR("Consommation : estimation après 12 min", "Draw: estimated after 12 min"));
            lv_label_set_text(e_rows[3], TR("Autonomie : en cours d'estimation", "Runtime: estimating"));
        }
    }
    lv_label_set_text_fmt(e_rows[2], TR("Capacité ≈ %d / %d mAh", "Capacity ≈ %d / %d mAh"), rem, BAT_MAH);
    int mhz = pm_cpu_mhz();
    char cpu[32];
    if(mhz > 0) snprintf(cpu, sizeof(cpu), "%d MHz (%s)", mhz, pm_governor());
    else strcpy(cpu, TR("fréquence fixe", "fixed frequency"));
    lv_label_set_text_fmt(e_rows[4], TR("CPU %s · écran %d %%%s", "CPU %s · screen %d %%%s"), cpu, settings.backlight,
                          audio && audio->state == AUD_PLAYING ? " · audio" : "");
}

/* simulator: an hour of history, charging then on battery */
void energy_sim(void)
{
    nhist = NHIST; hhead = 0;
    for(int i = 0; i < NHIST; i++) {
        sample_t *s = &hist[i];
        int c = i < 70, k = i - 70, noise = i * 7 % 5 - 2;
        s->charge = c ? 2 : 0;
        s->mv = (c ? 3790 + i * 3 : 3972 - k) + noise;
        s->ma = c ? 470 - i * 2 + noise : -1;
        s->pct = c ? 40 + i * 4 / 7 : 80 - k / 10;
        s->t = lv_tick_get() - (uint32_t)(NHIST - 1 - i) * 30000;
    }
    energy_show();
    energy_tick();
}

const app_t app_energy = { LV_SYMBOL_CHARGE, "Énergie", "Energy", 0xbf8700, energy_build, energy_tick, energy_show };
