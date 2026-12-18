/*
 * app_music.c - module player (XM/MOD/S3M/IT from the SD card): spectrum,
 * channel VU meters, tracker view, folder browser (sub-page).
 */
#include "ui_common.h"
#include "audio.h"
#include "hw.h"
#include "tt_sys.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define label ui_label
#define plain ui_plain

static lv_obj_t *m_title, *m_sub, *m_time, *m_total, *m_prog, *m_vis, *m_play_lbl, *m_list;
static int vis_mode;                          /* 0 spectrum + VU, 1 tracker */
static int16_t sp_val[VIS_BANDS], sp_peak[VIS_BANDS], sp_hold[VIS_BANDS];
static int16_t vu_val[VIS_CH], vu_flash[VIS_CH];
static int cur_file = -1, files_scanned;
static int autoplay, built, sd_was_mounted;

static void fmt_mmss(char *out, int ms)
{
    int s = ms / 1000;
    sprintf(out, "%d:%02d", s / 60, s % 60);
}


static int is_module(const char *n)
{
    const char *d = strrchr(n, '.');
    if(!d) return 0;
    char e[5] = {0};
    for(int i = 0; i < 4 && d[1 + i]; i++) e[i] = d[1 + i] | 0x20;
    return !strcmp(e, "xm") || !strcmp(e, "mod") || !strcmp(e, "s3m") || !strcmp(e, "it");
}

/* ---- folder browser ---- */
#define SD_ROOT "/mnt/sdcard"
typedef struct { char *name; int is_dir; } entry_t;
static entry_t *ents; static int nents;
static char cur_dir[192] = SD_ROOT;
static lv_obj_t *m_path;
/* playlist = modules of the folder the current track was started from */
static char **playlist; static int nplay;

static int cmp_ent(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    if(x->is_dir != y->is_dir) return y->is_dir - x->is_dir;   /* folders first */
    return strcasecmp(x->name, y->name);
}

static void read_dir(const char *dir)
{
    for(int i = 0; i < nents; i++) free(ents[i].name);
    free(ents); ents = 0; nents = 0;
    int fd = tt_open(dir, TT_O_RDONLY | TT_O_DIRECTORY);
    if(fd < 0) return;
    static char dbuf[4096];
    int n;
    while((n = tt_getdents(fd, dbuf, sizeof(dbuf))) > 0) {
        for(int off = 0; off < n;) {
            struct tt_dirent *d = (struct tt_dirent *)(dbuf + off);
            off += d->d_reclen;
            const char *nm = d->d_name;
            if(nm[0] == '.') continue;
            uint8_t type = *((uint8_t *)d + d->d_reclen - 1);
            if(type != 4 && type != 8) {
                char path[256]; struct tt_kstat st;
                snprintf(path, sizeof(path), "%s/%s", dir, nm);
                type = tt_stat(path, &st) == 0 && (st.st_mode & 0170000) == 0040000 ? 4 : 8;
            }
            if(type == 8 && !is_module(nm)) continue;
            if(nents >= 1000) break;
            if(nents % 64 == 0) ents = realloc(ents, (nents + 64) * sizeof(entry_t));
            ents[nents].name = strdup(nm);
            ents[nents].is_dir = type == 4;
            nents++;
        }
    }
    tt_close(fd);
    if(nents) qsort(ents, nents, sizeof(entry_t), cmp_ent);
}

static void play_index(int i);
static void browse(const char *dir);

static void ent_click_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    char path[256];
    if(i < 0) {                                      /* ".." */
        strcpy(path, cur_dir);
        char *sl = strrchr(path, '/');
        if(sl && sl - path >= (int)strlen(SD_ROOT)) *sl = 0;
        browse(path);
        return;
    }
    if(i >= nents) return;
    snprintf(path, sizeof(path), "%s/%s", cur_dir, ents[i].name);
    if(ents[i].is_dir) { browse(path); return; }
    /* playlist = the modules of this folder */
    for(int k = 0; k < nplay; k++) free(playlist[k]);
    free(playlist); playlist = 0; nplay = 0;
    int start = 0;
    for(int k = 0; k < nents; k++) {
        if(ents[k].is_dir) continue;
        playlist = realloc(playlist, (nplay + 1) * sizeof(char *));
        char p2[256]; snprintf(p2, sizeof(p2), "%s/%s", cur_dir, ents[k].name);
        if(k == i) start = nplay;
        playlist[nplay++] = strdup(p2);
    }
    m_list = 0; m_path = 0;
    ui_back();                                      /* close the browser */
    play_index(start);
}

static void browse(const char *dir)
{
    if(!m_list) { read_dir(dir); files_scanned = 1; return; }
    if(!hw_sd_mounted()) {
        lv_obj_clean(m_list);
        lv_label_set_text(m_path, SD_ROOT);
        lv_list_add_text(m_list, TR("Carte SD non montée", "SD card not mounted"));
        files_scanned = 0;
        return;
    }
    if(strncmp(dir, SD_ROOT, strlen(SD_ROOT)) || !tt_file_exists(dir)) dir = SD_ROOT;
    strncpy(cur_dir, dir, sizeof(cur_dir) - 1);
    read_dir(cur_dir);
    files_scanned = 1;
    if(strcmp(settings.music_dir, cur_dir)) {
        strcpy(settings.music_dir, cur_dir);
        hw_settings_save();
    }
    lv_label_set_text(m_path, strcmp(cur_dir, SD_ROOT) ? cur_dir + strlen(SD_ROOT) : TR("/ (carte SD)", "/ (SD card)"));
    lv_obj_clean(m_list);
    if(strcmp(cur_dir, SD_ROOT)) {
        lv_obj_t *b = lv_list_add_button(m_list, LV_SYMBOL_UP, "..");
        lv_obj_add_event_cb(b, ent_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    }
    int nmod = 0;
    for(int i = 0; i < nents; i++) {
        lv_obj_t *b = lv_list_add_button(m_list, ents[i].is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_AUDIO, ents[i].name);
        if(ents[i].is_dir) lv_obj_set_style_text_color(b, COL_ACCENT, 0);
        else nmod++;
        lv_obj_add_event_cb(b, ent_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if(!nents) lv_list_add_text(m_list, TR("Dossier vide (modules : .xm .mod .s3m .it)", "Empty folder (modules: .xm .mod .s3m .it)"));
    lv_obj_scroll_to_y(m_list, 0, LV_ANIM_OFF);
}


static void play_index(int i)
{
    if(i < 0 || i >= nplay) return;
    cur_file = i;
    autoplay = 1;
    audio_cmd(ACMD_PLAY, playlist[i]);
    memset(sp_val, 0, sizeof(sp_val));
}

static void btn_rescan(lv_event_t *e) { (void)e; browse(cur_dir); }

static void browser_closed(lv_event_t *e) { (void)e; m_list = 0; m_path = 0; }

static void btn_list(lv_event_t *e)
{
    (void)e;
    lv_obj_t *p = ui_push_page(TR("Fichiers", "Files"), 0);
    lv_obj_add_event_cb(p, browser_closed, LV_EVENT_DELETE, NULL);
    m_path = label(p, &tt_font_12, COL_DIM, TR("/ (carte SD)", "/ (SD card)"));
    lv_obj_set_width(m_path, 250 + DW);
    lv_label_set_long_mode(m_path, LV_LABEL_LONG_DOT);
    lv_obj_align(m_path, LV_ALIGN_TOP_LEFT, 10, 10);
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, 44, 30); lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -4, 2);
    lv_obj_set_style_bg_color(b, COL_PANEL2, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, btn_rescan, LV_EVENT_CLICKED, NULL);
    lv_obj_center(label(b, &tt_font_14, COL_TEXT, LV_SYMBOL_REFRESH));
    m_list = lv_list_create(p);
    lv_obj_set_size(m_list, SCR_W, CONTENT_H - 36);
    lv_obj_align(m_list, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(m_list, COL_BG, 0);
    lv_obj_set_style_border_width(m_list, 0, 0);
    lv_obj_set_style_radius(m_list, 0, 0);
    lv_obj_set_style_pad_all(m_list, 0, 0);
    browse(files_scanned ? cur_dir : settings.music_dir);
}

static void btn_prev(lv_event_t *e) { (void)e; audio_cmd(ACMD_PREVPOS, 0); }
static void btn_stop(lv_event_t *e) { (void)e; autoplay = 0; audio_cmd(ACMD_STOP, 0); }
static void btn_next(lv_event_t *e)
{
    (void)e;
    if(nplay) play_index((cur_file + 1) % nplay);
    else btn_list(e);
}
static void btn_play(lv_event_t *e)
{
    (void)e;
    if(audio && (audio->state == AUD_PLAYING || audio->state == AUD_PAUSED)) audio_cmd(ACMD_PAUSE, 0);
    else {
        if(nplay) play_index(cur_file < 0 ? 0 : cur_file);
        else btn_list(e);
    }
}
static void vis_click(lv_event_t *e) { (void)e; vis_mode ^= 1; lv_obj_invalidate(m_vis); }

static lv_color_t heat(int v)   /* 0..100 -> green .. yellow .. red */
{
    if(v < 55) return lv_color_mix(lv_color_hex(0xffd33d), lv_color_hex(0x2ea043), v * 255 / 55);
    return lv_color_mix(lv_color_hex(0xf85149), lv_color_hex(0xffd33d), (v - 55) * 255 / 45);
}

static const char *note_name(uint8_t n, char *buf)
{
    static const char *nm[] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    if(n == 0) return "···";
    if(n == 0x81) return "===";
    if(n == 0x82) return "^^^";
    if(n >= 0x80) return "~~~";
    n--;                                   /* libxmp: C-5 = FT2 C-4 */
    sprintf(buf, "%s%d", nm[n % 12], n / 12 > 0 ? n / 12 - 1 : 0);
    return buf;
}

static void vis_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a; lv_obj_get_coords(o, &a);
    int H = lv_area_get_height(&a);
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    int nch = audio ? audio->nch : 0;
    if(nch > VIS_CH) nch = VIS_CH;

    if(vis_mode == 0) {
        /* spectrum: 32 bars + falling peaks */
        int sw = 214 + DW, bw = sw / VIS_BANDS;
        for(int b = 0; b < VIS_BANDS; b++) {
            int x = a.x1 + 4 + b * bw;
            int h = sp_val[b] * (H - 6) / 100;
            if(h > 0) {
                d.bg_color = heat(sp_val[b]);
                d.bg_grad.dir = LV_GRAD_DIR_VER;
                d.bg_grad.stops_count = 2;
                d.bg_grad.stops[0].color = heat(sp_val[b]); d.bg_grad.stops[0].frac = 0;
                d.bg_grad.stops[1].color = lv_color_hex(0x2ea043); d.bg_grad.stops[1].frac = 255;
                d.bg_grad.stops[0].opa = d.bg_grad.stops[1].opa = LV_OPA_COVER;
                lv_area_t r = { x, a.y2 - h, x + bw - 2, a.y2 };
                lv_draw_rect(layer, &d, &r);
            }
            d.bg_grad.dir = LV_GRAD_DIR_NONE;
            int py = a.y2 - sp_peak[b] * (H - 6) / 100 - 2;
            d.bg_color = lv_color_hex(0xc9d1d9);
            lv_area_t pk = { x, py, x + bw - 2, py + 1 };
            lv_draw_rect(layer, &d, &pk);
        }
        /* channel VU meters */
        if(nch) {
            int x0 = a.x1 + 4 + sw + 8, vw = (a.x2 - 4 - x0) / nch;
            if(vw > 12) vw = 12;
            for(int c = 0; c < nch; c++) {
                int x = x0 + c * vw;
                d.bg_color = COL_PANEL2;
                lv_area_t bg = { x, a.y1 + 2, x + vw - 2, a.y2 };
                lv_draw_rect(layer, &d, &bg);
                int h = vu_val[c] * (H - 4) / 100;
                if(h > 0) {
                    d.bg_color = vu_flash[c] > 0 ? lv_color_mix(lv_color_white(), COL_ACCENT, vu_flash[c] * 255 / 100) : COL_ACCENT;
                    lv_area_t r = { x, a.y2 - h, x + vw - 2, a.y2 };
                    lv_draw_rect(layer, &d, &r);
                }
            }
        }
    } else {
        /* tracker view: 7 rows around the current one, notes per channel */
        const vis_frame_t *f = audio_vis_now();
        if(!f || !audio) return;
        const pat_snap_t *p = &audio->pat[f->pos & 1];
        if(p->pos != f->pos) return;
        int rows = 7, rh = H / rows, mid = rows / 2;
        int cw = (lv_area_get_width(&a) - 26) / (p->nch ? p->nch : 1);
        d.bg_color = lv_color_hex(0x1f3a5f);
        lv_area_t hl = { a.x1, a.y1 + mid * rh, a.x2, a.y1 + mid * rh + rh - 1 };
        lv_draw_rect(layer, &d, &hl);
        /* VU columns behind the notes */
        for(int c = 0; c < p->nch && c < VIS_CH; c++) {
            int h = vu_val[c] * H / 100;
            if(h <= 0) continue;
            d.bg_color = COL_ACCENT; d.bg_opa = 60;
            lv_area_t r = { a.x1 + 26 + c * cw, a.y2 - h, a.x1 + 26 + (c + 1) * cw - 3, a.y2 };
            lv_draw_rect(layer, &d, &r);
        }
        d.bg_opa = LV_OPA_COVER;
        lv_draw_label_dsc_t lt; lv_draw_label_dsc_init(&lt);
        lt.font = &tt_font_12; lt.text_local = 1;
        for(int i = 0; i < rows; i++) {
            int r = f->row - mid + i;
            if(r < 0 || r >= p->rows) continue;
            int y = a.y1 + i * rh;
            char t[8]; sprintf(t, "%02X", r);
            lt.color = i == mid ? COL_TEXT : COL_DIM; lt.text = t;
            lv_area_t ra = { a.x1 + 2, y, a.x1 + 24, y + rh };
            lv_draw_label(layer, &lt, &ra);
            for(int c = 0; c < p->nch; c++) {
                char nb[8];
                lt.text = note_name(p->note[r][c], nb);
                lt.color = i == mid ? COL_TEXT : p->note[r][c] ? lv_color_hex(0xa5b4c4) : lv_color_hex(0x5b6b82);
                lv_area_t ca = { a.x1 + 26 + c * cw, y, a.x1 + 26 + (c + 1) * cw, y + rh };
                lv_draw_label(layer, &lt, &ca);
            }
        }
    }
}

static void vis_tick(lv_timer_t *t)
{
    (void)t;
    if(!built || !ui_app_visible(&app_music) || !audio) return;
    const vis_frame_t *f = (audio->state == AUD_PLAYING) ? audio_vis_now() : 0;
    int moving = 0;
    for(int b = 0; b < VIS_BANDS; b++) {
        int v = f ? f->fft[b] : 0;
        if(v > sp_val[b]) sp_val[b] = v; else sp_val[b] -= (sp_val[b] - v + 3) / 4;   /* fast attack, smooth decay */
        if(sp_val[b] < 0) sp_val[b] = 0;
        if(sp_val[b] >= sp_peak[b]) { sp_peak[b] = sp_val[b]; sp_hold[b] = 12; }
        else if(sp_hold[b] > 0) sp_hold[b]--;
        else if(sp_peak[b] > 0) sp_peak[b] -= 2;
        if(sp_peak[b] < 0) sp_peak[b] = 0;
        moving |= sp_val[b] | sp_peak[b];
    }
    for(int c = 0; c < VIS_CH; c++) {
        int v = f ? f->ch[c] : 0;
        if(f && f->hit[c]) vu_flash[c] = 100;
        if(v > vu_val[c]) vu_val[c] = v; else vu_val[c] -= (vu_val[c] - v + 5) / 6;
        if(vu_val[c] < 0) vu_val[c] = 0;
        if(vu_flash[c] > 0) vu_flash[c] -= 20;
        moving |= vu_val[c] | (vu_flash[c] > 0);
    }
    if(moving || f) lv_obj_invalidate(m_vis);
}

static lv_obj_t *ctl_button(lv_obj_t *p, const char *sym, lv_event_cb_t cb, int x, lv_obj_t **lbl)
{
    lv_obj_t *b = lv_button_create(p);
    int i = (x - 4) / 63;                     /* layout made for 320 px: 5 buttons, 63 px apart */
    lv_obj_set_size(b, 56 + DW / 5, 38);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 4 + i * (63 + DW / 5), -6);
    lv_obj_set_style_bg_color(b, COL_PANEL, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, &tt_font_20, COL_TEXT, sym);
    lv_obj_center(l);
    if(lbl) *lbl = l;
    return b;
}

static void music_build(lv_obj_t *p)
{
    m_title = label(p, &tt_font_14, COL_TEXT, TR("Aucun module", "No module"));
    lv_obj_set_width(m_title, 236 + DW);
    lv_label_set_long_mode(m_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(m_title, LV_ALIGN_TOP_LEFT, 8, 6);
    m_sub = label(p, &tt_font_12, COL_DIM, TR("touchez " LV_SYMBOL_LIST " pour choisir", "touch " LV_SYMBOL_LIST " to choose"));
    lv_obj_set_width(m_sub, 236 + DW);
    lv_label_set_long_mode(m_sub, LV_LABEL_LONG_DOT);
    lv_obj_align(m_sub, LV_ALIGN_TOP_LEFT, 8, 26);
    m_time = label(p, &tt_font_20, COL_TEXT, "0:00");
    lv_obj_align(m_time, LV_ALIGN_TOP_RIGHT, -8, 4);
    m_total = label(p, &tt_font_12, COL_DIM, "");
    lv_obj_align(m_total, LV_ALIGN_TOP_RIGHT, -8, 27);

    m_vis = plain(p);
    lv_obj_set_size(m_vis, SCR_W, 104 + DH);
    lv_obj_align(m_vis, LV_ALIGN_TOP_LEFT, 0, 46);
    lv_obj_add_flag(m_vis, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(m_vis, vis_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(m_vis, vis_click, LV_EVENT_CLICKED, NULL);

    m_prog = lv_bar_create(p);
    lv_obj_set_size(m_prog, 304 + DW, 4);
    lv_obj_align(m_prog, LV_ALIGN_TOP_MID, 0, 156 + DH);
    lv_bar_set_range(m_prog, 0, 1000);

    ctl_button(p, LV_SYMBOL_LIST, btn_list, 4, 0);
    ctl_button(p, LV_SYMBOL_PREV, btn_prev, 67, 0);
    ctl_button(p, LV_SYMBOL_PLAY, btn_play, 130, &m_play_lbl);
    ctl_button(p, LV_SYMBOL_STOP, btn_stop, 193, 0);
    ctl_button(p, LV_SYMBOL_NEXT, btn_next, 256, 0);

    lv_timer_create(vis_tick, 30, NULL);
    built = 1;
}

/* the audio process is forked before the settings are read: it reports in
 * English, translated here */
static const char *audio_err_text(const char *e)
{
    static const char *const t[][2] = {
        { "cannot open /dev/dsp", "impossible d'ouvrir /dev/dsp" },
        { "unknown format", "format non reconnu" },
        { "cannot read the file", "lecture du fichier impossible" },
        { "/dev/dsp write error", "erreur d'écriture /dev/dsp" },
    };
    if(LANG_IS_FR)
        for(unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) if(!strcmp(e, t[i][0])) return t[i][1];
    return e;
}

static void update_music(void)
{
    int st = audio->state;
    char a[16], b[16];
    lv_label_set_text(m_play_lbl, st == AUD_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    if(st == AUD_PLAYING || st == AUD_PAUSED) {
        const char *fn = cur_file >= 0 && cur_file < nplay ? strrchr(playlist[cur_file], '/') + 1 : "";
        if(strcmp(lv_label_get_text(m_title), audio->title[0] ? audio->title : fn))
            lv_label_set_text(m_title, audio->title[0] ? audio->title : fn);
        lv_label_set_text_fmt(m_sub, TR("%s · %d voies · %d BPM · pos %d/%d", "%s · %d channels · %d BPM · pos %d/%d"), audio->type, audio->nch,
                              audio->bpm, audio->pos + 1, audio->len);
        fmt_mmss(a, audio->time_ms); fmt_mmss(b, audio->total_ms);
        lv_label_set_text(m_time, a);
        lv_label_set_text_fmt(m_total, "/ %s", b);
        lv_bar_set_value(m_prog, audio->total_ms ? (int)((long long)audio->time_ms * 1000 / audio->total_ms) : 0, LV_ANIM_OFF);
    } else if(st == AUD_ERROR) {
        lv_label_set_text(m_title, TR("Erreur de lecture", "Playback error"));
        lv_label_set_text(m_sub, audio_err_text(audio->err));
    } else if(st == AUD_LOADING) {
        lv_label_set_text(m_sub, TR("chargement…", "loading…"));
    } else if(st == AUD_IDLE && cur_file < 0) {
        lv_bar_set_value(m_prog, 0, LV_ANIM_OFF);
    }
}

void music_poll(void)
{
    if(!audio) return;
    if(audio->state == AUD_ENDED && autoplay && nplay) { play_index((cur_file + 1) % nplay); return; }
    int sd = hw_sd_mounted();
    if(sd != sd_was_mounted) { files_scanned = 0; if(m_list) browse(settings.music_dir); }
    sd_was_mounted = sd;
    if(built && ui_app_visible(&app_music)) update_music();
}

const char *music_now_playing(void)
{
    if(!audio || (audio->state != AUD_PLAYING && audio->state != AUD_PAUSED)) return 0;
    if(audio->title[0]) return audio->title;
    return cur_file >= 0 && cur_file < nplay ? strrchr(playlist[cur_file], '/') + 1 : "module";
}

static void music_show(void) { lv_obj_invalidate(m_vis); }

void music_sim_files(void) { btn_list(NULL); }
void ui_set_vis_mode(int m) { vis_mode = m; }

const app_t app_music = { LV_SYMBOL_AUDIO, "Musique", "Music", 0xd2691e, music_build, 0, music_show };
