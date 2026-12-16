/*
 * app_mesh.c - MeshCore messenger: discussions (channels and private
 * messages), contacts, repeaters, and a chat view with a French keyboard.
 *
 * The radio is a MeshCore companion on /dev/ttySAC0 (mc.c). The pages only
 * read mc.* and rebuild what changed when mc.gen moves.
 */
#include "ui_common.h"
#include "mc.h"
#include "tz.h"
#include "hw.h"
#include "tt_sys.h"
#include "audio.h"
#include "gps.h"
#include "emoji.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TABS_H   38
#define LIST_H   (CONTENT_H - TABS_H)
#define ROW_H    50
#define MAX_ROWS 80               /* longest list shown (each row is ~6 LVGL objects) */

enum { TAB_CHATS, TAB_CONTACTS, TAB_REPEATERS, TAB_RADIO, NTABS };

static lv_obj_t *m_tdot, *m_dot, *m_name, *m_sub, *m_tabo[NTABS], *m_tab_lbl[NTABS], *m_list;
static int m_tab;
static uint32_t m_gen = ~0u, m_built_at;

/* ---------------------------------------------------------------- helpers */

static const uint32_t avatar_cols[] = { 0x2f81f7, 0x3fb950, 0xd29922, 0xdb61a2, 0x8957e5, 0x0e7490, 0xd2691e, 0xbf3989 };

static uint32_t name_color(const char *s)
{
    uint32_t h = 5381;
    for(; *s; s++) h = h * 33 + (uint8_t)*s;
    return avatar_cols[h % (sizeof(avatar_cols) / sizeof(avatar_cols[0]))];
}

/* first UTF-8 character of a name, upper-cased when ASCII */
static void initial(char *d, const char *s)
{
    while(*s == ' ' || *s == '#' || *s == '@') s++;
    if(!*s) { strcpy(d, "?"); return; }
    int n = 1;
    if((uint8_t)*s >= 0xF0) n = 4; else if((uint8_t)*s >= 0xE0) n = 3; else if((uint8_t)*s >= 0xC0) n = 2;
    memcpy(d, s, n); d[n] = 0;
    if(n == 1 && d[0] >= 'a' && d[0] <= 'z') d[0] -= 32;
}

static void fmt_ago(char *d, int n, uint32_t t)
{
    if(!t || !tz_clock_valid()) { d[0] = 0; return; }
    int64_t s = tz_now_utc() - (int64_t)t;
    if(s < 60) snprintf(d, n, "à l'instant");
    else if(s < 3600) snprintf(d, n, "il y a %d min", (int)(s / 60));
    else if(s < 86400) snprintf(d, n, "il y a %d h", (int)(s / 3600));
    else snprintf(d, n, "il y a %d j", (int)(s / 86400));
}

static void fmt_time(char *d, int n, uint32_t t, int with_day)
{
    if(!t) { d[0] = 0; return; }
    tz_tm_t tm, now;
    tz_localtime(t, &tm);
    tz_localtime(tz_now_utc(), &now);
    if(!with_day || (tm.year == now.year && tm.mon == now.mon && tm.day == now.day))
        snprintf(d, n, "%02d:%02d", tm.hh, tm.mm);
    else snprintf(d, n, "%02d/%02d", tm.day, tm.mon);
}

/* MeshCore path length byte: bits 0-5 = number of hops, bits 6-7 = hash size - 1
   (1, 2 or 3 bytes per repeater). 0xFF = no path: flood for a contact,
   routed (direct) delivery for a received message. */
#define MC_PATH_NONE 0xFF
static int path_hops(int v) { return v & 63; }
static int path_hsz(int v)  { return (v >> 6) + 1; }

static const char *hops_txt_ex(int v, const char *none, int with_size)
{
    static char b[40];
    if(v < 0 || v == MC_PATH_NONE) return none;
    int h = path_hops(v);
    if(h == 0) return "direct";
    int n = snprintf(b, sizeof(b), "%d saut%s", h, h > 1 ? "s" : "");
    if(with_size && path_hsz(v) > 1) snprintf(b + n, sizeof(b) - n, " · hash %d o", path_hsz(v));
    return b;
}
static const char *hops_txt(int v)     { return hops_txt_ex(v, "flood", 0); }
static const char *msg_hops_txt(int v) { return hops_txt_ex(v, "routé", 0); }

static void toast(const char *txt)
{
    lv_obj_t *t = ui_label(lv_layer_top(), &tt_font_14, COL_TEXT, "");
    emoji_label_set_text(t, txt);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(t, SCR_W - 30, 0);
    lv_obj_set_style_max_height(t, 34, 0);
    lv_obj_set_style_bg_color(t, COL_PANEL2, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t, 16, 0);
    lv_obj_set_style_pad_hor(t, 14, 0);
    lv_obj_set_style_pad_ver(t, 7, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_delete_delayed(t, 2500);
}

static lv_obj_t *circle(lv_obj_t *p, int d, uint32_t col)
{
    lv_obj_t *c = ui_plain(p);
    lv_obj_set_size(c, d, d);
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(col), 0);
    return c;
}

/* a list row: avatar, title, subtitle, time on the right, unread badge */
static lv_obj_t *row(lv_obj_t *list, const char *av_txt, const lv_font_t *av_font, uint32_t av_col,
                     const char *title, const char *sub, const char *right, int badge)
{
    lv_obj_t *r = ui_plain(list);
    lv_obj_set_size(r, SCR_W, ROW_H);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, COL_PANEL, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, COL_PANEL, 0);

    lv_obj_t *av = circle(r, 36, av_col);
    lv_obj_align(av, LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_center(ui_label(av, av_font, lv_color_white(), av_txt));

    int tw = SCR_W - 56 - 66;
    lv_obj_t *t = ui_label(r, &tt_font_14, COL_TEXT, "");
    emoji_label_set_text(t, title);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, tw, 18);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 56, 7);
    lv_obj_t *s = ui_label(r, &tt_font_12, badge ? COL_TEXT : COL_DIM, "");
    emoji_label_set_text(s, sub);
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_set_size(s, tw + (badge ? 30 : 56), 16);
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, 56, 27);
    if(right && *right) {
        lv_obj_t *rt = ui_label(r, &tt_font_12, badge ? COL_ACCENT : COL_DIM, right);
        lv_obj_align(rt, LV_ALIGN_TOP_RIGHT, -10, 8);
    }
    if(badge) {
        char b[8]; snprintf(b, sizeof(b), badge > 99 ? "99+" : "%d", badge);
        lv_obj_t *bd = ui_label(r, &tt_font_12, lv_color_white(), b);
        lv_obj_set_style_bg_color(bd, COL_ACCENT, 0);
        lv_obj_set_style_bg_opa(bd, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(bd, 9, 0);
        lv_obj_set_style_pad_hor(bd, 6, 0);
        lv_obj_set_style_pad_ver(bd, 1, 0);
        lv_obj_set_style_min_width(bd, 18, 0);
        lv_obj_set_style_text_align(bd, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(bd, LV_ALIGN_BOTTOM_RIGHT, -10, -7);
    }
    return r;
}

static void empty_note(lv_obj_t *list, const char *icon, const char *l1, const char *l2)
{
    lv_obj_t *c = ui_plain(list);
    lv_obj_set_size(c, SCR_W, LIST_H);
    lv_obj_t *i = ui_label(c, &tt_font_20, COL_PANEL2, icon);
    lv_obj_align(i, LV_ALIGN_CENTER, 0, -30);
    lv_obj_t *a = ui_label(c, &tt_font_14, COL_TEXT, l1);
    lv_obj_align(a, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t *b = ui_label(c, &tt_font_12, COL_DIM, l2);
    lv_obj_set_width(b, SCR_W - 40);
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(b, LV_ALIGN_CENTER, 0, 26);
}

/* ---------------------------------------------------------------- chat view */

#define CH_MAX 40                 /* bubbles kept on screen */

static mc_conv_t ch_conv;
static lv_obj_t *ch_page, *ch_msgs, *ch_bar, *ch_ta, *ch_send, *ch_kb, *ch_left;
static uint32_t ch_next_seq, ch_gen;
static int ch_last_day;
static struct { uint32_t seq; lv_obj_t *meta; uint32_t sig; } ch_out[CH_MAX];
static int ch_nout;

/* AZERTY, 10 keys a row: the accents come with a long press (é è ê ë on e, ...),
 * which leaves room for bigger keys. Backspace repeats while held. */
#define KB_UP   LV_SYMBOL_UP
#define KB_BS   LV_SYMBOL_BACKSPACE
static const char *kb_lower[] = {
    "a", "z", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "q", "s", "d", "f", "g", "h", "j", "k", "l", "m", "\n",
    KB_UP, "w", "x", "c", "v", "b", "n", "'", KB_BS, "\n",
    LV_SYMBOL_DOWN, "123", "😀", ICON_COMMENTS, ",", " ", ".", LV_SYMBOL_OK, ""
};
static const char *kb_upper[] = {
    "A", "Z", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "Q", "S", "D", "F", "G", "H", "J", "K", "L", "M", "\n",
    KB_UP, "W", "X", "C", "V", "B", "N", "'", KB_BS, "\n",
    LV_SYMBOL_DOWN, "123", "😀", ICON_COMMENTS, ",", " ", ".", LV_SYMBOL_OK, ""
};
static const char *kb_num[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "-", "/", ":", ";", "(", ")", "€", "&", "@", "\"", "\n",
    "_", "?", "!", "%", "+", "=", "*", "#", KB_BS, "\n",
    LV_SYMBOL_DOWN, "abc", "😀", ICON_COMMENTS, ",", " ", ".", LV_SYMBOL_OK, ""
};
/* emoji layer: six pages, the category keys at the bottom (Twemoji, app/emoji.c) */
static const char *kb_emo_smile[] = {
    "😀", "😃", "😄", "😁", "😆", "😅", "😂", "🤣", "😊", "😇", "\n",
    "🙂", "😉", "😌", "😍", "🥰", "😘", "😋", "😛", "😜", "🤪", "\n",
    "😎", "🤩", "🥳", "😏", "😒", "😞", "😢", "😭", "😡", "🤯", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char *kb_emo_hand[] = {
    "👍", "👎", "👌", "✌", "🤞", "🤙", "👋", "🙏", "👏", "🙌", "\n",
    "💪", "🤝", "👀", "🤷", "🙈", "🙉", "🙊", "🤦", "🫡", "🤔", "\n",
    "😴", "🥱", "🤗", "🤫", "🤭", "😬", "😱", "🥶", "🥵", "🤮", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char *kb_emo_heart[] = {
    "❤", "🧡", "💛", "💚", "💙", "💜", "🖤", "🤍", "💔", "💯", "\n",
    "✅", "❌", "⚠", "❗", "❓", "💤", "🔥", "⭐", "✨", "⚡", "\n",
    "💥", "🎉", "🎂", "🎁", "🏆", "🔔", "📢", "💡", "🔋", "🏁", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char *kb_emo_travel[] = {
    "🚗", "🚙", "🚲", "🏍", "🚌", "🚆", "✈", "🚀", "⛵", "🏠", "\n",
    "🏔", "⛰", "🏕", "🌲", "🌊", "☀", "🌤", "⛅", "🌧", "⛈", "\n",
    "❄", "🌙", "🌍", "📍", "🗺", "🧭", "⛽", "🅿", "🚧", "🚨", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char *kb_emo_things[] = {
    "📡", "📻", "📱", "💻", "🔦", "🔧", "🔨", "🎧", "📷", "⌚", "\n",
    "☕", "🍺", "🍷", "🍕", "🍔", "🥐", "🧀", "🍎", "🍫", "🍰", "\n",
    "🐶", "🐱", "🐴", "🐮", "🐔", "🦆", "🐟", "🦊", "🐝", "🌻", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char *kb_emo_flags[] = {
    "🇫🇷", "🇧🇪", "🇨🇭", "🇱🇺", "🇨🇦", "🇩🇪", "🇬🇧", "🇮🇪", "🇪🇸", "🇵🇹", "\n",
    "🇮🇹", "🇳🇱", "🇦🇹", "🇵🇱", "🇨🇿", "🇸🇪", "🇳🇴", "🇩🇰", "🇫🇮", "🇬🇷", "\n",
    "🇺🇦", "🇺🇸", "🇯🇵", "🇦🇺", "🇧🇷", "🇲🇦", "🇩🇿", "🇹🇳", "🇸🇳", "🇪🇺", "\n",
    LV_SYMBOL_DOWN, "abc", "😀", "👍", "❤", "🚗", "🍺", "🇫🇷", KB_BS, LV_SYMBOL_OK, ""
};
static const char **kb_emo_pages[] = { kb_emo_smile, kb_emo_hand, kb_emo_heart, kb_emo_travel, kb_emo_things, kb_emo_flags };
#define KB_EMO_PAGES 6
static int kb_emo_page;
#define K_FN  (LV_KEYBOARD_CTRL_BUTTON_FLAGS)                        /* dark, on release, no repeat */
#define K_L   (LV_BUTTONMATRIX_CTRL_NO_REPEAT | 2)                    /* letter: long press = accents */
#define K_BS  (LV_BUTTONMATRIX_CTRL_CHECKED | 3)                      /* backspace: on press, repeats */
static const lv_buttonmatrix_ctrl_t kb_ctrl_txt[] = {
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_FN | 3, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_BS,
    K_FN | 3, K_FN | 3, K_FN | 3, K_FN | 3, K_L, LV_BUTTONMATRIX_CTRL_NO_REPEAT | 7, K_L, K_FN | 4,
};
static const lv_buttonmatrix_ctrl_t kb_ctrl_num[] = {
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, LV_BUTTONMATRIX_CTRL_CHECKED | 4,
    K_FN | 3, K_FN | 3, K_FN | 3, K_FN | 3, K_L, LV_BUTTONMATRIX_CTRL_NO_REPEAT | 7, K_L, K_FN | 4,
};
static const lv_buttonmatrix_ctrl_t kb_ctrl_emoji[] = {
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L, K_L,
    K_FN | 3, K_FN | 3, K_FN | 2, K_FN | 2, K_FN | 2, K_FN | 2, K_FN | 2, K_FN | 2, K_BS, K_FN | 3,
};

/* long press: the variants of the key just typed */
static const char *const kb_vars[][6] = {
    { "e", "é", "è", "ê", "ë" }, { "a", "à", "â", "æ", "ä" }, { "u", "ù", "û", "ü" }, { "i", "î", "ï" },
    { "o", "ô", "ö", "œ" }, { "c", "ç" }, { "y", "ÿ" }, { "n", "ñ" },
    { "E", "É", "È", "Ê", "Ë" }, { "A", "À", "Â", "Æ", "Ä" }, { "U", "Ù", "Û", "Ü" }, { "I", "Î", "Ï" },
    { "O", "Ô", "Ö", "Œ" }, { "C", "Ç" }, { "Y", "Ÿ" }, { "N", "Ñ" },
    { "'", "’", "\"", "«", "»" }, { ".", "…", "!", "?" }, { ",", ";", ":" }, { "-", "–", "—" },
    { "?", "¿" }, { "!", "¡" }, { "0", "°" }, { "€", "$", "£" },
};

static char kb_last[8];                /* text of the key typed last (its variants) */
static int kb_caps;                    /* 1 = next letter only (shift), 2 = caps lock */
static uint32_t kb_shift_at;
static lv_obj_t *kp_pop, *kp_kb, *kp_cell[5];
static const char *const *kp_list;
static int kp_n, kp_sel, kp_x0, kp_cw;

static void kp_close(void)
{
    if(kp_pop) lv_obj_delete(kp_pop);
    kp_pop = 0;
}

static void kp_select(int i)
{
    if(i < 0) i = 0;
    if(i >= kp_n) i = kp_n - 1;
    for(int k = 0; k < kp_n; k++) {
        lv_obj_set_style_bg_color(kp_cell[k], k == i ? COL_ACCENT : COL_PANEL2, 0);
        lv_obj_set_style_bg_opa(kp_cell[k], k == i ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    kp_sel = i;
}

static void kp_open(lv_obj_t *kb, const lv_point_t *p)
{
    kp_close();
    for(unsigned v = 0; v < sizeof(kb_vars) / sizeof(kb_vars[0]); v++) {
        if(strcmp(kb_vars[v][0], kb_last)) continue;
        kp_list = kb_vars[v] + 1;
        for(kp_n = 0; kp_n < 5 && kp_list[kp_n]; kp_n++) ;
        break;
    }
    if(!kp_list || !kp_n) return;
    kp_kb = kb;
    kp_cw = SCR_W >= 480 ? 42 : 32;
    int w = kp_n * kp_cw + 8, h = SCR_W >= 480 ? 46 : 40;
    kp_pop = ui_plain(lv_layer_top());
    lv_obj_set_size(kp_pop, w, h);
    lv_obj_set_style_bg_color(kp_pop, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(kp_pop, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(kp_pop, 10, 0);
    lv_obj_set_style_border_width(kp_pop, 1, 0);
    lv_obj_set_style_border_color(kp_pop, COL_PANEL2, 0);
    lv_obj_set_style_shadow_width(kp_pop, 12, 0);
    lv_obj_set_style_shadow_opa(kp_pop, LV_OPA_50, 0);
    int x = p->x - kp_cw / 2 - 4, y = p->y - h - 26;
    if(x + w > SCR_W - 2) x = SCR_W - 2 - w;
    if(x < 2) x = 2;
    if(y < 2) y = 2;
    lv_obj_set_pos(kp_pop, x, y);
    kp_x0 = x + 4;
    for(int k = 0; k < kp_n; k++) {
        kp_cell[k] = ui_plain(kp_pop);
        lv_obj_set_size(kp_cell[k], kp_cw - 2, h - 8);
        lv_obj_set_pos(kp_cell[k], 4 + k * kp_cw, 4);
        lv_obj_set_style_radius(kp_cell[k], 7, 0);
        lv_obj_center(ui_label(kp_cell[k], &tt_font_20, COL_TEXT, kp_list[k]));
    }
    kp_select(0);
}

static void kb_press_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_obj_t *kb = lv_event_get_target(e);
    lv_point_t p;
    lv_indev_t *in = lv_indev_active();
    if(in) lv_indev_get_point(in, &p);
    if(c == LV_EVENT_LONG_PRESSED) {
        if(in && kb_last[0] && lv_buttonmatrix_get_selected_button(kb) != LV_BUTTONMATRIX_BUTTON_NONE) {
            kp_list = 0;
            kp_open(kb, &p);
        }
    } else if(c == LV_EVENT_PRESSING) {
        if(kp_pop && in) kp_select((p.x - kp_x0) / kp_cw);
    } else if(c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if(kp_pop && kp_sel >= 0) {
            lv_obj_t *ta = lv_keyboard_get_textarea(kp_kb);
            if(ta) { lv_textarea_delete_char(ta); lv_textarea_add_text(ta, kp_list[kp_sel]); }
        }
        kp_close();
    }
}

/* quick messages (as on the T-Watch Ultra): the 💬 key */
static const char *const kb_quick[] = {
    "OK 👍", "Oui", "Non", "Bien reçu ✅", "J'arrive", "Je suis en route 🚗",
    "J'arrive dans 10 min", "Je te rappelle", "Où es-tu ?", "Tout va bien 🙂", "Merci 🙏", "Besoin d'aide !",
};
static lv_obj_t *qk_pop, *qk_ta;

static void qk_close(void) { if(qk_pop) lv_obj_delete(qk_pop); qk_pop = 0; }
static void qk_pick(lv_event_t *e)
{
    const char *t = kb_quick[(intptr_t)lv_event_get_user_data(e)];
    if(qk_ta) {
        const char *cur = lv_textarea_get_text(qk_ta);
        if(cur[0] && cur[strlen(cur) - 1] != ' ') lv_textarea_add_text(qk_ta, " ");
        lv_textarea_add_text(qk_ta, t);
    }
    qk_close();
}
static void qk_bg(lv_event_t *e) { if(lv_event_get_target(e) == qk_pop) qk_close(); }

static void qk_open(lv_obj_t *ta)
{
    qk_close();
    qk_ta = ta;
    qk_pop = ui_plain(lv_layer_top());
    lv_obj_set_size(qk_pop, SCR_W, SCR_H);
    lv_obj_set_style_bg_color(qk_pop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(qk_pop, LV_OPA_50, 0);
    lv_obj_add_flag(qk_pop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(qk_pop, qk_bg, LV_EVENT_CLICKED, 0);
    lv_obj_t *c = ui_plain(qk_pop);
    int w = SCR_W >= 480 ? 380 : 280;
    lv_obj_set_size(c, w, SCR_H - 40);
    lv_obj_center(c);
    lv_obj_set_style_bg_color(c, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 6, 0);
    lv_obj_set_style_pad_row(c, 4, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(c, LV_DIR_VER);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW_WRAP);
    for(unsigned i = 0; i < sizeof(kb_quick) / sizeof(kb_quick[0]); i++) {
        lv_obj_t *b = ui_plain(c);
        lv_obj_set_size(b, (w - 12 - 6) / 2, 38);
        lv_obj_set_style_bg_color(b, COL_PANEL2, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, COL_ACCENT, LV_STATE_PRESSED);
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, qk_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = ui_label(b, SCR_W >= 480 ? &tt_font_14 : &tt_font_12, COL_TEXT, "");
        emoji_label_set_text(l, kb_quick[i]);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, (w - 12 - 6) / 2 - 12);
        lv_obj_center(l);
    }
}

/* our own key handler: shift, layers, emoji key, then LVGL's default behaviour */
static lv_keyboard_mode_t kb_prev_mode = LV_KEYBOARD_MODE_TEXT_LOWER;
static void kb_key_cb(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(kb);
    if(id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *t = lv_buttonmatrix_get_button_text(kb, id);
    if(!t) return;
    kb_last[0] = 0;
    lv_keyboard_mode_t mode = lv_keyboard_get_mode(kb);
    if(!strcmp(t, LV_SYMBOL_DOWN)) { lv_obj_send_event(kb, LV_EVENT_CANCEL, 0); return; }
    if(!strcmp(t, KB_UP)) {                           /* tap: one capital, double tap: caps lock */
        uint32_t now = tt_ms();
        if(mode == LV_KEYBOARD_MODE_TEXT_LOWER) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER); kb_caps = 1; }
        else if(kb_caps == 1 && now - kb_shift_at < 450) kb_caps = 2;
        else { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER); kb_caps = 0; }
        kb_shift_at = now;
        return;
    }
    if(!strcmp(t, "123")) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_SPECIAL); return; }
    if(!strcmp(t, ICON_COMMENTS)) { qk_open(lv_keyboard_get_textarea(kb)); return; }
    if(mode == LV_KEYBOARD_MODE_USER_1) {             /* a category key: its page */
        for(int i = 0; i < KB_EMO_PAGES; i++) if(!strcmp(t, kb_emo_pages[0][35 + i])) {   /* 30 emoji + 3 "\n", DOWN, abc, then the categories */
            kb_emo_page = i;
            lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[i], kb_ctrl_emoji);
            return;
        }
    }
    if(!strcmp(t, "😀")) {
        kb_prev_mode = mode;
        lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[kb_emo_page], kb_ctrl_emoji);
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
        return;
    }
    if(!strcmp(t, "abc")) {
        lv_keyboard_set_mode(kb, mode == LV_KEYBOARD_MODE_USER_1 && kb_prev_mode == LV_KEYBOARD_MODE_TEXT_UPPER ?
                             LV_KEYBOARD_MODE_TEXT_UPPER : LV_KEYBOARD_MODE_TEXT_LOWER);
        return;
    }
    lv_keyboard_def_event_cb(e);
    if(!strcmp(t, KB_BS)) {                          /* half a flag left: remove the other half */
        lv_obj_t *ta = lv_keyboard_get_textarea(kb);
        const char *x = ta ? lv_textarea_get_text(ta) : 0;
        int cur = ta ? (int)lv_textarea_get_cursor_pos(ta) : 0, nri = 0;
        if(x) {
            uint32_t cps[64]; int n = 0, k = 0;
            for(const uint8_t *q = (const uint8_t *)x; *q && k < cur; k++) {   /* code points before the cursor */
                uint32_t c = *q++;
                int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
                c &= more == 3 ? 0x07 : more == 2 ? 0x0F : more == 1 ? 0x1F : 0x7F;
                while(more-- && (*q & 0xC0) == 0x80) c = c << 6 | (*q++ & 0x3F);
                cps[n++ % 64] = c;
            }
            for(int j = n - 1; j >= 0 && n - j <= 64 && cps[j % 64] >= 0x1F1E6 && cps[j % 64] <= 0x1F1FF; j--) nri++;
            if(nri % 2) lv_textarea_delete_char(ta);
        }
    }
    if(strlen(t) < sizeof(kb_last) && strcmp(t, KB_BS) && strcmp(t, LV_SYMBOL_OK)) strcpy(kb_last, t);
    if(mode == LV_KEYBOARD_MODE_TEXT_UPPER && kb_caps == 1 && t[0] >= 'A' && t[0] <= 'Z') {
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);   /* one capital only */
        kb_caps = 0;
    }
}

static lv_obj_t *make_keyboard(lv_obj_t *page, lv_obj_t *ta)
{
    lv_obj_t *kb = lv_keyboard_create(page);
    lv_obj_set_size(kb, SCR_W, CONTENT_H * 54 / 100);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(kb, &tt_font_14, 0);
    lv_obj_set_style_text_font(kb, SCR_W >= 480 ? &tt_font_20 : &tt_font_14, LV_PART_ITEMS);
    lv_obj_set_style_pad_all(kb, 3, 0);
    lv_obj_set_style_pad_gap(kb, 4, 0);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, kb_lower, kb_ctrl_txt);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, kb_upper, kb_ctrl_txt);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, kb_num, kb_ctrl_num);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[kb_emo_page], kb_ctrl_emoji);
    lv_obj_remove_event_cb(kb, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(kb, kb_key_cb, LV_EVENT_VALUE_CHANGED, 0);
    lv_obj_add_event_cb(kb, kb_press_cb, LV_EVENT_LONG_PRESSED, 0);
    lv_obj_add_event_cb(kb, kb_press_cb, LV_EVENT_PRESSING, 0);
    lv_obj_add_event_cb(kb, kb_press_cb, LV_EVENT_RELEASED, 0);
    lv_obj_add_event_cb(kb, kb_press_cb, LV_EVENT_PRESS_LOST, 0);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    kb_caps = 0;
    lv_keyboard_set_textarea(kb, ta);
    return kb;
}

static void ch_layout(void)
{
    int kb_h = ch_kb && !lv_obj_has_flag(ch_kb, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_height(ch_kb) : 0;
    lv_obj_set_height(ch_msgs, CONTENT_H - 44 - kb_h);
    lv_obj_align(ch_bar, LV_ALIGN_BOTTOM_MID, 0, -kb_h);
    lv_obj_update_layout(ch_msgs);
    lv_obj_scroll_to_y(ch_msgs, LV_COORD_MAX, LV_ANIM_OFF);
}

static void kb_show(int on)
{
    if(!ch_kb) return;
    if(on) lv_obj_remove_flag(ch_kb, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(ch_kb, LV_OBJ_FLAG_HIDDEN);
    ch_layout();
}

static void ch_do_send(void)
{
    const char *t = lv_textarea_get_text(ch_ta);
    while(*t == ' ') t++;
    if(!*t) return;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    if(mc_send_text(&ch_conv, t) < 0) { toast("Message trop long"); return; }
    lv_obj_add_flag(ch_left, LV_OBJ_FLAG_HIDDEN);
    lv_textarea_set_text(ch_ta, "");
}

static void send_cb(lv_event_t *e) { (void)e; ch_do_send(); }
static void msgs_click(lv_event_t *e) { (void)e; kb_show(0); }

static void free_ud(lv_event_t *e) { free(lv_obj_get_user_data(lv_event_get_current_target(e))); }

/* touch a received channel message: answer its author (@[name], like the phone apps) */
static void reply_cb(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_current_target(e);
    const char *from = lv_obj_get_user_data(b);       /* the name as sent (not the label's display form) */
    char t[48];
    snprintf(t, sizeof(t), "@[%s] ", from ? from : "");
    lv_textarea_set_text(ch_ta, t);
    kb_show(1);
}

static void kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_READY) ch_do_send();
    else if(c == LV_EVENT_CANCEL) kb_show(0);
}

static void ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_CLICKED || c == LV_EVENT_FOCUSED) kb_show(1);
    else if(c == LV_EVENT_VALUE_CHANGED) {             /* send button only when there is text that fits */
        const char *t = lv_textarea_get_text(ch_ta);
        int left = mc_text_room(&ch_conv) - (int)strlen(t);
        lv_obj_set_style_bg_color(ch_send, t[0] && left >= 0 ? COL_ACCENT : COL_PANEL2, 0);
        if(left < 20) {                                  /* bytes left: emojis and accents count more */
            lv_label_set_text_fmt(ch_left, "%d", left);
            lv_obj_set_style_text_color(ch_left, left < 0 ? COL_BAD : COL_WARN, 0);
            lv_obj_remove_flag(ch_left, LV_OBJ_FLAG_HIDDEN);
        } else lv_obj_add_flag(ch_left, LV_OBJ_FLAG_HIDDEN);
    }
}

static const char *status_txt(const mc_msg_t *m)
{
    switch(m->status) {
    case MC_ST_SENDING:   return "  " ICON_HOURGLASS;
    case MC_ST_SENT:      return "  " LV_SYMBOL_OK;
    case MC_ST_DELIVERED: return "  " ICON_CHECK2;
    case MC_ST_FAILED:    return m->conv.is_dm ? "  " LV_SYMBOL_WARNING " non reçu" : "  " LV_SYMBOL_WARNING " échec";
    }
    return "";
}

/* a channel message nobody repeated after this long gets "non répété" */
#define REPEAT_WAIT 25

static int msg_late(const mc_msg_t *m)
{
    return m->out && !m->conv.is_dm && m->status == MC_ST_SENT && !m->repeats && tz_now_utc() - m->ts > REPEAT_WAIT;
}

/* what the meta line shows; it is redrawn when this changes */
static uint32_t msg_sig(const mc_msg_t *m)
{
    return m->status | m->repeats << 8 | m->attempt << 16 | m->flood << 20 | msg_late(m) << 21;
}

static void meta_txt(char *b, int n, const mc_msg_t *m)
{
    char t[16];
    fmt_time(t, sizeof(t), m->ts, 0);
    if(m->out && m->conv.is_dm) {                      /* private: received or not, tries, flood, ACK time */
        char x[48] = "";
        switch(m->status) {
        case MC_ST_SENDING:   snprintf(x, sizeof(x), "  " ICON_HOURGLASS " envoi"); break;
        case MC_ST_SENT:      snprintf(x, sizeof(x), "  " LV_SYMBOL_OK " envoyé · en attente"); break;
        case MC_ST_DELIVERED: snprintf(x, sizeof(x), "  " ICON_CHECK2 " reçu"); break;
        case MC_ST_FAILED:    snprintf(x, sizeof(x), "  " LV_SYMBOL_WARNING " non reçu"); break;
        }
        int k = strlen(x);
        if(m->status == MC_ST_DELIVERED && m->rtt_ms)
            snprintf(x + k, sizeof(x) - k, " · %d,%d s", m->rtt_ms / 1000, m->rtt_ms % 1000 / 100);
        else if(m->status == MC_ST_FAILED && m->attempt) snprintf(x + k, sizeof(x) - k, " · %d essais", m->attempt + 1);
        else if(m->attempt) snprintf(x + k, sizeof(x) - k, " · essai %d/%d", m->attempt + 1, MC_DM_TRIES);
        if(m->flood && m->status != MC_ST_FAILED) strncat(x, " · flood", sizeof(x) - strlen(x) - 1);
        snprintf(b, n, "%s%s", t, x);
    } else if(m->out) {                                /* channel: repeats heard */
        if(m->status == MC_ST_SENT && m->repeats)
            snprintf(b, n, "%s  " ICON_TOWER " répété %d×%s%s", t, m->repeats,
                     m->rep_hops ? " · " : "", m->rep_hops ? hops_txt(m->rep_hops) : "");
        else if(msg_late(m)) snprintf(b, n, "%s  " LV_SYMBOL_OK " envoyé · pas de répétition", t);
        else if(m->status == MC_ST_SENT) snprintf(b, n, "%s  " LV_SYMBOL_OK " envoyé", t);
        else snprintf(b, n, "%s%s", t, status_txt(m));
    }
    else if(m->hops == MC_HOPS_UNKNOWN) snprintf(b, n, "%s", t);
    else if(m->snr4) snprintf(b, n, "%s · %s · SNR %d", t, msg_hops_txt(m->hops), m->snr4 / 4);
    else snprintf(b, n, "%s · %s", t, msg_hops_txt(m->hops));
}

static void ch_day_sep(uint32_t ts)
{
    tz_tm_t tm;
    tz_localtime(ts, &tm);
    int day = tm.year * 400 + tm.mon * 32 + tm.day;
    if(day == ch_last_day) return;
    ch_last_day = day;
    char b[48];
    tz_tm_t now; tz_localtime(tz_now_utc(), &now);
    if(tm.year == now.year && tm.mon == now.mon && tm.day == now.day) strcpy(b, "Aujourd'hui");
    else snprintf(b, sizeof(b), "%s %d %s", tz_wday_fr(tm.wday), tm.day, tz_month_fr(tm.mon));
    lv_obj_t *l = ui_label(ch_msgs, &tt_font_12, COL_DIM, b);
    lv_obj_set_style_bg_color(l, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 9, 0);
    lv_obj_set_style_pad_hor(l, 10, 0);
    lv_obj_set_style_pad_ver(l, 2, 0);
    lv_obj_set_style_align(l, LV_ALIGN_TOP_MID, 0);
}

static void ch_bubble(const mc_msg_t *m)
{
    if(m->ts && tz_clock_valid()) ch_day_sep(m->ts);
    while(lv_obj_get_child_count(ch_msgs) > CH_MAX + 8)       /* keep the view light */
        lv_obj_delete(lv_obj_get_child(ch_msgs, 0));

    lv_obj_t *w = ui_plain(ch_msgs);                 /* full-width line, the bubble sits left or right */
    lv_obj_set_size(w, LV_PCT(100), LV_SIZE_CONTENT);
    int maxw = SCR_W * 3 / 4;
    lv_obj_t *b = ui_plain(w);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(b, maxw, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, m->out ? COL_MINE : COL_PANEL2, 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_set_style_pad_ver(b, 6, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 1, 0);
    lv_obj_align(b, m->out ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, 0, 0);

    if(m->mention) {                                 /* someone answers us */
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, COL_ACCENT, 0);
    }
    if(!m->out && !m->conv.is_dm && m->from[0]) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(b, COL_PANEL, LV_STATE_PRESSED);
        lv_obj_add_event_cb(b, reply_cb, LV_EVENT_CLICKED, 0);
        lv_obj_set_user_data(b, strdup(m->from));
        lv_obj_add_event_cb(b, free_ud, LV_EVENT_DELETE, 0);
        lv_obj_t *n = ui_label(b, &tt_font_12, lv_color_hex(name_color(m->from)), "");
        emoji_label_set_text(n, m->from);
        lv_label_set_long_mode(n, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_max_width(n, maxw - 20, 0);
    }
    lv_obj_t *t = ui_label(b, &tt_font_14, COL_TEXT, "");
    emoji_label_set_text(t, m->text);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_max_width(t, maxw - 20, 0);
    char meta[64];
    meta_txt(meta, sizeof(meta), m);
    lv_obj_t *mt = ui_label(b, &tt_font_12, m->out ? lv_color_hex(0xc9dcff) : COL_DIM, meta);
    lv_obj_set_style_align(mt, LV_ALIGN_TOP_RIGHT, 0);
    lv_obj_set_style_max_width(mt, maxw - 20, 0);
    if(m->out) {
        if(m->status == MC_ST_FAILED) lv_obj_set_style_bg_color(b, COL_FAILED, 0);
        if(ch_nout == CH_MAX) { memmove(ch_out, ch_out + 1, sizeof(ch_out[0]) * (CH_MAX - 1)); ch_nout--; }
        ch_out[ch_nout].seq = m->seq; ch_out[ch_nout].meta = mt; ch_out[ch_nout].sig = msg_sig(m);
        ch_nout++;
    }
}

static void ch_update(int force)
{
    if(!ch_page || (!force && ch_gen == mc.gen)) return;
    ch_gen = mc.gen;
    int added = 0;
    for(int i = 0; i < mc.nmsgs; i++) {
        const mc_msg_t *m = mc_msg_at(i);
        if(m->seq < ch_next_seq || !mc_conv_eq(&m->conv, &ch_conv)) continue;
        ch_bubble(m);
        ch_next_seq = m->seq + 1;
        added = 1;
    }
    /* status of our messages (sending -> sent -> delivered) */
    for(int k = 0; k < ch_nout; k++) {
        for(int i = mc.nmsgs - 1; i >= 0; i--) {
            const mc_msg_t *m = mc_msg_at(i);
            if(m->seq < ch_out[k].seq) break;
            if(m->seq != ch_out[k].seq) continue;
            if(msg_sig(m) != ch_out[k].sig && lv_obj_is_valid(ch_out[k].meta)) {
                char meta[64];
                meta_txt(meta, sizeof(meta), m);
                lv_label_set_text(ch_out[k].meta, meta);
                if(m->status == MC_ST_FAILED)
                    lv_obj_set_style_bg_color(lv_obj_get_parent(ch_out[k].meta), COL_FAILED, 0);
                ch_out[k].sig = msg_sig(m);
            }
            break;
        }
    }
    mc_conv_read(&ch_conv);
    ch_gen = mc.gen;
    if(added) {
        lv_obj_update_layout(ch_msgs);
        lv_obj_scroll_to_y(ch_msgs, LV_COORD_MAX, force ? LV_ANIM_OFF : LV_ANIM_ON);
    }
}

static char ch_title[40];
static void ch_tick(void)
{
    static uint32_t last;
    if(tt_ms() - last > 2000) { last = tt_ms(); ch_gen = ~0u; }   /* time-based states ("aucune répétition") */
    ch_update(0);
    const char *n = mc_conv_name(&ch_conv);     /* names may arrive after the page opened */
    if(strcmp(n, ch_title)) { snprintf(ch_title, sizeof(ch_title), "%s", n); ui_retitle(); }
}

void mesh_notify(const mc_msg_t *m)
{
    if(!m->conv.is_dm && !m->mention) return;
    if(ch_page && mc_conv_eq(&ch_conv, &m->conv) && ui_app_visible(&app_mesh)) return;   /* already reading it */
    if(settings.mesh_sound) audio_cmd(ACMD_CHIME, 0);
    char b[96];
    snprintf(b, sizeof(b), ICON_COMMENT "  %s : %.40s%s", m->conv.is_dm ? mc_conv_name(&m->conv) : m->from,
             m->text, strlen(m->text) > 40 ? "…" : "");
    toast(b);
}

int mesh_unread(void)
{
    int n = 0;
    for(int i = 0; i < MC_MAX_CHANNELS; i++) n += mc.channels[i].unread;
    for(int i = 0; i < mc.ncontacts; i++) n += mc.contacts[i].unread;
    return n;
}

static void ch_deleted(lv_event_t *e) { (void)e; ch_page = 0; ch_kb = 0; }

static void open_chat(const mc_conv_t *c)
{
    ch_conv = *c;
    snprintf(ch_title, sizeof(ch_title), "%s", mc_conv_name(c));
    ch_page = ui_push_page(ch_title, ch_tick);
    lv_obj_add_event_cb(ch_page, ch_deleted, LV_EVENT_DELETE, 0);

    ch_msgs = ui_plain(ch_page);
    lv_obj_set_size(ch_msgs, SCR_W, CONTENT_H - 44);
    lv_obj_add_flag(ch_msgs, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(ch_msgs, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(ch_msgs, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(ch_msgs, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(ch_msgs, 8, 0);
    lv_obj_set_style_pad_row(ch_msgs, 6, 0);
    lv_obj_add_event_cb(ch_msgs, msgs_click, LV_EVENT_CLICKED, 0);   /* tap on the messages: keyboard away */

    ch_bar = ui_plain(ch_page);
    lv_obj_set_size(ch_bar, SCR_W, 44);
    lv_obj_set_style_bg_color(ch_bar, COL_BAR, 0);
    lv_obj_set_style_bg_opa(ch_bar, LV_OPA_COVER, 0);
    lv_obj_align(ch_bar, LV_ALIGN_BOTTOM_MID, 0, 0);

    ch_ta = lv_textarea_create(ch_bar);
    lv_textarea_set_one_line(ch_ta, 1);
    lv_textarea_set_placeholder_text(ch_ta, c->is_dm ? "Message privé…" : "Message au canal…");
    lv_textarea_set_max_length(ch_ta, 160);
    lv_obj_set_size(ch_ta, SCR_W - 62, 34);
    lv_obj_align(ch_ta, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_text_font(ch_ta, &tt_font_14, 0);
    lv_obj_set_style_radius(ch_ta, 17, 0);
    lv_obj_set_style_bg_color(ch_ta, COL_PANEL, 0);
    lv_obj_set_style_border_width(ch_ta, 0, 0);
    lv_obj_set_style_pad_ver(ch_ta, 7, 0);
    lv_obj_set_style_pad_hor(ch_ta, 14, 0);
    lv_obj_add_event_cb(ch_ta, ta_cb, LV_EVENT_ALL, 0);

    ch_send = circle(ch_bar, 36, 0);
    lv_obj_set_style_bg_color(ch_send, COL_PANEL2, 0);
    lv_obj_add_flag(ch_send, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(ch_send, 6);
    lv_obj_set_style_bg_color(ch_send, COL_PANEL, LV_STATE_PRESSED);
    lv_obj_align(ch_send, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_center(ui_label(ch_send, &tt_font_14, lv_color_white(), ICON_SEND));
    lv_obj_add_event_cb(ch_send, send_cb, LV_EVENT_CLICKED, 0);
    ch_left = ui_label(ch_bar, &tt_font_12, COL_WARN, "");
    lv_obj_align(ch_left, LV_ALIGN_RIGHT_MID, -56, 0);
    lv_obj_add_flag(ch_left, LV_OBJ_FLAG_HIDDEN);

    ch_kb = make_keyboard(ch_page, ch_ta);
    lv_obj_add_event_cb(ch_kb, kb_cb, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(ch_kb, kb_cb, LV_EVENT_CANCEL, 0);
    lv_obj_add_flag(ch_kb, LV_OBJ_FLAG_HIDDEN);

    ch_next_seq = 0; ch_nout = 0; ch_last_day = -1; ch_gen = ~0u;
    /* start with the last CH_MAX messages of this conversation */
    int n = 0;
    for(int i = mc.nmsgs - 1; i >= 0; i--) {
        const mc_msg_t *m = mc_msg_at(i);
        if(mc_conv_eq(&m->conv, c) && ++n == CH_MAX) { ch_next_seq = m->seq; break; }
    }
    ch_update(1);
    ch_layout();
}

/* ---------------------------------------------------------------- details of a node */

static const char *type_name(int t)
{
    switch(t) {
    case MC_T_CHAT: return "Compagnon";
    case MC_T_REPEATER: return "Répéteur";
    case MC_T_ROOM: return "Salon (room server)";
    case MC_T_SENSOR: return "Capteur";
    }
    return "Inconnu";
}

static mc_contact_t *det_c;
static void det_msg_cb(lv_event_t *e)
{
    (void)e;
    mc_conv_t c; memset(&c, 0, sizeof(c));
    c.is_dm = 1; memcpy(c.key, det_c->key, 6);
    open_chat(&c);
}

static void det_reset_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    mc_reset_path(det_c->key);
    toast("Chemin réinitialisé");
}

static void det_del_cb(lv_event_t *e)                 /* second touch confirms */
{
    lv_obj_t *it = lv_event_get_current_target(e);
    if(!mc.connected) { toast("Radio non connectée"); return; }
    if(!lv_obj_has_state(it, LV_STATE_CHECKED)) {
        lv_obj_add_state(it, LV_STATE_CHECKED);
        ui_set_value(it, "toucher encore pour confirmer");
        lv_obj_set_style_text_color(lv_obj_get_user_data(it), COL_BAD, 0);
        return;
    }
    mc_remove_contact(det_c->key);
    toast("Contact supprimé");
    ui_back();
}

static void open_details(mc_contact_t *ct)
{
    det_c = ct;
    lv_obj_t *l = ui_list(ui_push_page(ct->name, 0));
    char b[64];
    ui_list_item(l, ct->type == MC_T_REPEATER ? ICON_TOWER : ct->type == MC_T_ROOM ? ICON_USERS : ICON_USER,
                 "Type", type_name(ct->type));
    fmt_ago(b, sizeof(b), ct->heard > ct->last_advert ? ct->heard : ct->last_advert);
    ui_list_item(l, ICON_CLOCK, "Dernière annonce", b[0] ? b : "—");
    ui_list_item(l, ICON_NETWORK, "Chemin", hops_txt_ex(ct->path_len, "inconnu (flood)", 1));
    if(ct->lat || ct->lon) {
        snprintf(b, sizeof(b), "%.5f, %.5f", ct->lat / 1e6, ct->lon / 1e6);
        ui_list_item(l, ICON_PIN, "Position", b);
    }
    snprintf(b, sizeof(b), "%02x%02x%02x%02x%02x%02x…", ct->key[0], ct->key[1], ct->key[2], ct->key[3], ct->key[4], ct->key[5]);
    ui_list_item(l, LV_SYMBOL_EYE_OPEN, "Clé publique", b);
    if((ct->lat || ct->lon) && gps.valid) {
        double la1 = gps.lat_e6 / 1e6 * M_PI / 180, la2 = ct->lat / 1e6 * M_PI / 180;
        double dl = (ct->lon - gps.lon_e6) / 1e6 * M_PI / 180;
        double d = 6371.0 * acos(fmin(1.0, sin(la1) * sin(la2) + cos(la1) * cos(la2) * cos(dl)));
        double brg = atan2(sin(dl) * cos(la2), cos(la1) * sin(la2) - sin(la1) * cos(la2) * cos(dl)) * 180 / M_PI;
        static const char *dirs[] = { "N", "NE", "E", "SE", "S", "SO", "O", "NO" };
        if(brg < 0) brg += 360;
        if(d < 10) snprintf(b, sizeof(b), "%.1f km %s", d, dirs[(int)((brg + 22.5) / 45) % 8]);
        else snprintf(b, sizeof(b), "%.0f km %s", d, dirs[(int)((brg + 22.5) / 45) % 8]);
        ui_list_item(l, ICON_COMPASS, "Distance", b);
    }
    if(ct->type == MC_T_CHAT) {
        lv_obj_t *it = ui_list_item(l, ICON_COMMENT, "Envoyer un message", "");
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, det_msg_cb, LV_EVENT_CLICKED, 0);
    }
    lv_obj_t *it = ui_list_item(l, LV_SYMBOL_REFRESH, "Réinitialiser le chemin", "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, det_reset_cb, LV_EVENT_CLICKED, 0);
    it = ui_list_item(l, LV_SYMBOL_TRASH, "Supprimer de la radio", "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, det_del_cb, LV_EVENT_CLICKED, 0);
    ui_list_note(l, "Le chemin est réappris à la prochaine annonce ou au prochain message (envoyé en flood).");
}


/* ---------------------------------------------------------------- text editor page */

static lv_obj_t *ed_ta;
static void (*ed_done)(const char *);

static void ed_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_READY) {
        const char *t = lv_textarea_get_text(ed_ta);
        if(t[0] && ed_done) ed_done(t);
        ui_back();
    } else if(c == LV_EVENT_CANCEL) ui_back();
}

static void edit_text(const char *title, const char *init, int max, const char *note, void (*done)(const char *))
{
    lv_obj_t *p = ui_push_page(title, 0);
    ed_done = done;
    ed_ta = lv_textarea_create(p);
    lv_textarea_set_one_line(ed_ta, 1);
    lv_textarea_set_max_length(ed_ta, max);
    lv_textarea_set_text(ed_ta, init);
    lv_obj_set_size(ed_ta, SCR_W - 24, 36);
    lv_obj_align(ed_ta, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_text_font(ed_ta, &tt_font_14, 0);
    lv_obj_set_style_radius(ed_ta, 18, 0);
    lv_obj_set_style_bg_color(ed_ta, COL_PANEL, 0);
    lv_obj_set_style_border_width(ed_ta, 0, 0);
    lv_obj_set_style_pad_hor(ed_ta, 14, 0);
    lv_obj_add_state(ed_ta, LV_STATE_FOCUSED);
    if(note) {
        lv_obj_t *n = ui_label(p, &tt_font_12, COL_DIM, note);
        lv_obj_set_width(n, SCR_W - 24);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 52);
    }
    lv_obj_t *kb = make_keyboard(p, ed_ta);
    lv_obj_add_event_cb(kb, ed_cb, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(kb, ed_cb, LV_EVENT_CANCEL, 0);
}

/* ---------------------------------------------------------------- radio page */

static lv_obj_t *r_name, *r_pin, *r_bat, *r_stat, *r_conn, *r_freq, *r_mod, *r_model, *r_fw, *r_region;
static int r_was_connected = -1;

static void r_tick(void)
{
    if(!r_name) return;
    ui_set_value(r_conn, "%s", mc.connected ? "connectée" : "absente");
    ui_set_value(r_name, "%s", mc.name);
    if(mc.ble_pin) ui_set_value(r_pin, "%06lu", (unsigned long)mc.ble_pin);
    else ui_set_value(r_pin, "aléatoire / désactivé");
    if(mc.batt_mv > 0) ui_set_value(r_bat, "%d,%02d V", mc.batt_mv / 1000, mc.batt_mv % 1000 / 10);
    ui_set_value(r_stat, "%lu reçues · %lu envoyées", (unsigned long)mc.rx_frames, (unsigned long)mc.tx_frames);
    int bw = mc.bw_hz / 100;
    ui_set_value(r_freq, "%lu,%03lu MHz", (unsigned long)(mc.freq_khz / 1000), (unsigned long)(mc.freq_khz % 1000));
    ui_set_value(r_mod, "BW %d,%d kHz · SF%d · CR 4/%d", bw / 10, bw % 10, mc.sf, mc.cr);
    ui_set_value(r_model, "%s", mc.model[0] ? mc.model : "—");
    ui_set_value(r_fw, "%s", mc.fw[0] ? mc.fw : "—");
    if(!mc.region_ok) ui_set_value(r_region, "%s", mc.connected ? "non gérée par la radio" : "—");
    else if(mc.region[0]) ui_set_value(r_region, "#%s", mc.region);
    else ui_set_value(r_region, "aucune (tout le réseau)");
}

static void name_done(const char *t) { mc_set_name(t); toast("Nom envoyé à la radio"); }
static void r_name_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    edit_text("Nom du nœud", mc.name, 31, "Ce nom apparaît chez les autres (annonces et messages de canal).", name_done);
}

static void r_pow_cb(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    lv_label_set_text_fmt(lv_event_get_user_data(e), "%d dBm", (int)lv_slider_get_value(sl));
}
static void r_pow_rel(lv_event_t *e)
{
    if(!mc.connected) { toast("Radio non connectée"); return; }
    mc_set_tx_power(lv_slider_get_value(lv_event_get_target(e)));
    toast("Puissance réglée");
}

static void r_pin_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    uint32_t pin = 100000 + (tt_ms() * 2654435761u >> 8) % 900000;
    mc_set_pin(pin);
    toast("Nouveau code PIN : actif au redémarrage de la radio");
}

static void r_adv_cb(lv_event_t *e)
{
    int flood = (intptr_t)lv_event_get_user_data(e);
    if(!mc.connected) { toast("Radio non connectée"); return; }
    mc_send_advert(flood);
    toast(flood ? ICON_TOWER "  Annonce envoyée sur tout le réseau" : ICON_TOWER "  Annonce envoyée aux voisins");
}

static void r_sound_cb(lv_event_t *e)
{
    settings.mesh_sound = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    ui_save_soon(500);
    if(settings.mesh_sound) audio_cmd(ACMD_CHIME, 0);
}

static void r_gps_cb(lv_event_t *e)
{
    settings.mesh_gps = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    ui_save_soon(500);
    if(mc.connected) mc_share_location(settings.mesh_gps);
    if(settings.mesh_gps && !gps.valid) toast("Position envoyée dès que le GPS aura un fix");
}

static void r_sync_cb(lv_event_t *e) { (void)e; if(mc.connected) { mc_refresh(); toast("Synchronisation…"); } }

static void r_reboot_cb(lv_event_t *e)
{
    lv_obj_t *it = lv_event_get_current_target(e);
    if(!mc.connected) { toast("Radio non connectée"); return; }
    if(!lv_obj_has_state(it, LV_STATE_CHECKED)) {
        lv_obj_add_state(it, LV_STATE_CHECKED);
        ui_set_value(it, "toucher encore pour confirmer");
        return;
    }
    lv_obj_remove_state(it, LV_STATE_CHECKED);
    ui_set_value(it, "");
    mc_reboot();
    toast("Redémarrage de la radio…");
}

static lv_obj_t *click_item(lv_obj_t *l, const char *icon, const char *txt, const char *val, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *it = ui_list_item(l, icon, txt, val);
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, cb, LV_EVENT_CLICKED, ud);
    return it;
}

/* ---------------------------------------------------------------- regions */
/* Region = flood scope (MeshCore 1.10+): repeaters set up for a region only
 * repeat floods tagged with it, so a message stays in its area. The names
 * used before are kept in the flash to pick them again. */
#define REGIONS_FILE "/mnt/flash/tt-mesh-ui.regions"
#define MAX_REGIONS  10
static char regions[MAX_REGIONS][32];
static int nregions;
static lv_obj_t *rg_list;
static char rg_shown[32] = "\1";

static void regions_load(void)
{
    char b[MAX_REGIONS * 32];
    nregions = 0;
    if(tt_read_file(REGIONS_FILE, b, sizeof(b)) <= 0) return;
    for(char *p = b; *p && nregions < MAX_REGIONS; ) {
        char *e = strchr(p, '\n');
        if(e) *e = 0;
        if(*p) snprintf(regions[nregions++], 32, "%s", p);
        if(!e) break;
        p = e + 1;
    }
}

static void regions_add(const char *r)
{
    for(int i = 0; i < nregions; i++) if(!strcmp(regions[i], r)) return;
    if(nregions == MAX_REGIONS) { memmove(regions[0], regions[1], 32 * (MAX_REGIONS - 1)); nregions--; }
    snprintf(regions[nregions++], 32, "%s", r);
    int fd = tt_open(REGIONS_FILE, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd < 0) return;
    for(int i = 0; i < nregions; i++) { tt_write(fd, regions[i], strlen(regions[i])); tt_write(fd, "\n", 1); }
    tt_close(fd);
    tt_sync();
}

static void region_pick(const char *r)
{
    if(!mc.connected) { toast("Radio non connectée"); return; }
    while(*r == '#') r++;
    if(*r) regions_add(r);
    mc_set_region(r);
    char b[48];
    if(*r) snprintf(b, sizeof(b), ICON_PIN "  Région #%s", r); else snprintf(b, sizeof(b), "Plus de région : tout le réseau");
    toast(b);
}

static void rg_click(lv_event_t *e)
{
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    region_pick(i < 0 ? "" : regions[i]);
}
static void rg_new_done(const char *t) { region_pick(t); }
static void rg_new(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    edit_text("Nouvelle région", "", 30, "Le nom de la région, sans # (par exemple « fr » ou « landes »). "
              "Il doit être celui configuré sur les répéteurs.", rg_new_done);
}

static void rg_build(void)
{
    lv_obj_clean(rg_list);
    snprintf(rg_shown, sizeof(rg_shown), "%s", mc.region);
    lv_obj_t *it = ui_list_item(rg_list, ICON_NETWORK, "Aucune : tout le réseau", mc.region[0] ? "" : LV_SYMBOL_OK);
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, rg_click, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    if(mc.region[0]) regions_add(mc.region);
    for(int i = nregions - 1; i >= 0; i--) {
        char n[36];
        snprintf(n, sizeof(n), "#%s", regions[i]);
        it = ui_list_item(rg_list, ICON_PIN, n, strcmp(regions[i], mc.region) ? "" : LV_SYMBOL_OK);
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, rg_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    it = ui_list_item(rg_list, LV_SYMBOL_PLUS, "Nouvelle région…", "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, rg_new, LV_EVENT_CLICKED, 0);
    ui_list_note(rg_list, "Avec une région, vos messages en flood (canaux, annonces, privés sans chemin) ne sont "
                          "répétés que par les répéteurs de cette région. Réglage enregistré dans la radio.");
}

static void rg_tick(void) { if(rg_list && strcmp(rg_shown, mc.region)) rg_build(); }
static void rg_deleted(lv_event_t *e) { (void)e; rg_list = 0; }

static void open_regions(lv_event_t *e)
{
    (void)e;
    if(!mc.region_ok) { toast(mc.connected ? "Firmware de la radio sans régions" : "Radio non connectée"); return; }
    regions_load();
    lv_obj_t *p = ui_push_page("Région", rg_tick);
    lv_obj_add_event_cb(p, rg_deleted, LV_EVENT_DELETE, 0);
    rg_list = ui_list(p);
    rg_build();
}

/* ---------------------------------------------------------------- radio tab */

static void advert_cb(lv_event_t *e);

/* status card at the top of the Radio tab */
static void radio_card(lv_obj_t *l)
{
    lv_obj_t *h = ui_plain(l);
    lv_obj_set_size(h, SCR_W, 54);
    lv_obj_set_style_bg_color(h, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
    m_dot = circle(h, 10, 0x8b98a8);
    lv_obj_align(m_dot, LV_ALIGN_LEFT_MID, 14, -8);
    m_name = ui_label(h, &tt_font_14, COL_TEXT, "");
    lv_obj_align(m_name, LV_ALIGN_TOP_LEFT, 32, 8);
    m_sub = ui_label(h, &tt_font_12, COL_DIM, "");
    lv_label_set_long_mode(m_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(m_sub, SCR_W - 32 - 56);
    lv_obj_align(m_sub, LV_ALIGN_TOP_LEFT, 32, 29);
    lv_obj_t *adv = circle(h, 36, 0x0e7490);
    lv_obj_add_flag(adv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(adv, 6);
    lv_obj_set_style_bg_color(adv, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_align(adv, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_center(ui_label(adv, &tt_font_14, lv_color_white(), ICON_TOWER));
    lv_obj_add_event_cb(adv, advert_cb, LV_EVENT_CLICKED, 0);
}

static void radio_fill(lv_obj_t *l)
{
    radio_card(l);
    r_was_connected = mc.connected;
    r_conn = ui_list_item(l, ICON_TOWER, "Radio", "");
    r_name = click_item(l, ICON_USER, "Nom", "", r_name_cb, 0);
    ui_list_note(l, "Annonces et portée");
    click_item(l, ICON_TOWER, "Annonce à tout le réseau", "", r_adv_cb, (void *)1);
    click_item(l, LV_SYMBOL_WIFI, "Annonce aux voisins (0 saut)", "", r_adv_cb, (void *)0);
    r_region = click_item(l, ICON_PIN, "Région", "", open_regions, 0);
    ui_list_switch(l, ICON_PIN, "Position GPS dans les annonces", settings.mesh_gps, r_gps_cb);
    ui_list_note(l, "Radio");
    lv_obj_t *v;
    lv_obj_t *sl = ui_list_slider(l, LV_SYMBOL_CHARGE, "Puissance d'émission", -9, mc.max_tx ? mc.max_tx : 22,
                                  mc.tx_power, r_pow_cb, &v);
    lv_label_set_text_fmt(v, "%d dBm", mc.tx_power);
    lv_obj_add_event_cb(sl, r_pow_rel, LV_EVENT_RELEASED, 0);
    r_freq = ui_list_item(l, ICON_NETWORK, "Fréquence", "");
    r_mod = ui_list_item(l, ICON_SLIDERS, "Modulation", "");
    ui_list_note(l, "Bluetooth de la radio");
    r_pin = ui_list_item(l, LV_SYMBOL_BLUETOOTH, "Code PIN", "");
    click_item(l, LV_SYMBOL_REFRESH, "Nouveau code PIN", "", r_pin_cb, 0);
    ui_list_note(l, "Messages");
    ui_list_switch(l, LV_SYMBOL_BELL, "Son : privés et réponses", settings.mesh_sound, r_sound_cb);
    click_item(l, LV_SYMBOL_LOOP, "Resynchroniser contacts et canaux", "", r_sync_cb, 0);
    ui_list_note(l, "Appareil");
    r_model = ui_list_item(l, ICON_CHIP, "Modèle", "");
    r_fw = ui_list_item(l, ICON_INFO, "Firmware", "");
    r_bat = ui_list_item(l, LV_SYMBOL_BATTERY_FULL, "Batterie radio", "—");
    r_stat = ui_list_item(l, ICON_CHART, "Trames", "");
    click_item(l, LV_SYMBOL_POWER, "Redémarrer la radio", "", r_reboot_cb, 0);
    ui_list_note(l, "Compagnon MeshCore sur " MC_DEV " (115200 bauds). Le Bluetooth de la radio peut rester actif, "
                    "mais un seul appareil doit relever les messages.");
    r_tick();
}

/* ---------------------------------------------------------------- main page */

typedef struct { mc_conv_t c; int last; uint32_t ts; int unread; } conv_row_t;
static conv_row_t convs[MC_MAX_CHANNELS + 64];
static mc_contact_t *sorted[MC_MAX_CONTACTS];

static void conv_click(lv_event_t *e) { open_chat(&convs[(intptr_t)lv_event_get_user_data(e)].c); }
static void contact_click(lv_event_t *e)
{
    mc_contact_t *ct = lv_event_get_user_data(e);
    det_c = ct;
    if(ct->type == MC_T_CHAT) det_msg_cb(e);
    else open_details(ct);
}
static void contact_long(lv_event_t *e) { open_details(lv_event_get_user_data(e)); }

static int conv_cmp(const void *a, const void *b)
{
    const conv_row_t *x = a, *y = b;
    if(x->ts != y->ts) return x->ts < y->ts ? 1 : -1;
    return x->c.chan - y->c.chan;
}

static uint32_t seen(const mc_contact_t *c) { return c->heard > c->last_advert ? c->heard : c->last_advert; }
static int contact_cmp(const void *a, const void *b)
{
    uint32_t x = seen(*(mc_contact_t **)a), y = seen(*(mc_contact_t **)b);
    return x < y ? 1 : x > y ? -1 : 0;
}

static void build_chats(void)
{
    int n = 0;
    for(int i = 0; i < MC_MAX_CHANNELS; i++) if(mc.channels[i].used) {
        conv_row_t *r = &convs[n++];
        memset(r, 0, sizeof(*r));
        r->c.chan = i;
    }
    for(int i = mc.nmsgs - 1; i >= 0 && n < (int)(sizeof(convs) / sizeof(convs[0])); i--) {   /* private conversations */
        const mc_msg_t *m = mc_msg_at(i);
        if(!m->conv.is_dm) continue;
        int k = 0;
        for(; k < n; k++) if(mc_conv_eq(&convs[k].c, &m->conv)) break;
        if(k == n) { memset(&convs[n], 0, sizeof(convs[0])); convs[n++].c = m->conv; }
    }
    for(int i = 0; i < n; i++) {
        convs[i].last = mc_conv_last(&convs[i].c);
        convs[i].ts = convs[i].last >= 0 ? mc_msg_at(convs[i].last)->ts : 0;
    }
    qsort(convs, n, sizeof(convs[0]), conv_cmp);
    if(!n) {
        if(mc.connected) empty_note(m_list, ICON_COMMENTS, "Aucun canal", "Ajoutez des canaux depuis l'appli MeshCore du téléphone.");
        else empty_note(m_list, ICON_TOWER, "Radio MeshCore non détectée",
                        "Compagnon attendu sur " MC_DEV " à 115200 bauds (firmware companion_radio_serial).");
        return;
    }
    for(int i = 0; i < n && i < MAX_ROWS; i++) {
        conv_row_t *r = &convs[i];
        const mc_msg_t *m = r->last >= 0 ? mc_msg_at(r->last) : 0;
        char sub[MC_TEXT_MAX + 40], tm[16] = "";
        if(m) {
            if(m->out) snprintf(sub, sizeof(sub), "Vous : %s", m->text);
            else if(!m->conv.is_dm && m->from[0]) snprintf(sub, sizeof(sub), "%s : %s", m->from, m->text);
            else snprintf(sub, sizeof(sub), "%s", m->text);
            fmt_time(tm, sizeof(tm), m->ts, 1);
        } else strcpy(sub, "Aucun message");
        const char *name = mc_conv_name(&r->c);
        uint16_t unread = r->c.is_dm ? (mc_contact_by_prefix(r->c.key) ? mc_contact_by_prefix(r->c.key)->unread : 0)
                                     : mc.channels[r->c.chan].unread;
        lv_obj_t *rw;
        if(r->c.is_dm) {
            char ini[8]; initial(ini, name);
            rw = row(m_list, ini, &tt_font_14, name_color(name), name, sub, tm, unread);
        } else
            rw = row(m_list, r->c.chan == 0 ? ICON_GLOBE : ICON_HASH, &tt_font_14,
                     r->c.chan == 0 ? 0x238636 : name_color(name), name, sub, tm, unread);
        lv_obj_add_event_cb(rw, conv_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}

static void build_contacts(int repeaters)
{
    int n = 0;
    for(int i = 0; i < mc.ncontacts; i++) {
        int t = mc.contacts[i].type;
        if(repeaters ? t != MC_T_CHAT : t == MC_T_CHAT) sorted[n++] = &mc.contacts[i];
    }
    qsort(sorted, n, sizeof(sorted[0]), contact_cmp);
    if(!n) {
        empty_note(m_list, repeaters ? ICON_TOWER : ICON_USERS,
                   repeaters ? "Aucun répéteur connu" : "Aucun contact",
                   mc.connected ? "Ils apparaissent quand leurs annonces sont reçues." : "Radio non connectée.");
        return;
    }
    for(int i = 0; i < n && i < MAX_ROWS; i++) {
        mc_contact_t *c = sorted[i];
        char sub[80], ago[32];
        fmt_ago(ago, sizeof(ago), seen(c));
        snprintf(sub, sizeof(sub), "%s%s%s%s", repeaters ? type_name(c->type) : "", repeaters ? " · " : "",
                 hops_txt(c->path_len), ago[0] ? " · " : "");
        strncat(sub, ago, sizeof(sub) - strlen(sub) - 1);
        lv_obj_t *rw;
        if(c->type == MC_T_CHAT) {
            char ini[8]; initial(ini, c->name);
            rw = row(m_list, ini, &tt_font_14, name_color(c->name), c->name, sub, "", c->unread);
        } else
            rw = row(m_list, c->type == MC_T_ROOM ? ICON_USERS : ICON_TOWER, &tt_font_14,
                     c->type == MC_T_ROOM ? 0x8957e5 : 0x0e7490, c->name, sub, "", 0);
        lv_obj_add_event_cb(rw, contact_click, LV_EVENT_CLICKED, c);
        lv_obj_add_event_cb(rw, contact_long, LV_EVENT_LONG_PRESSED, c);
    }
    if(n > MAX_ROWS) {
        char b[48]; snprintf(b, sizeof(b), "… et %d autres", n - MAX_ROWS);
        ui_list_note(m_list, b);
    }
}

static void tabs_update(void)
{
    int nch = 0, nct = 0, nrp = 0, unread = 0;
    for(int i = 0; i < MC_MAX_CHANNELS; i++) if(mc.channels[i].used) { nch++; unread += mc.channels[i].unread; }
    for(int i = 0; i < mc.ncontacts; i++) {
        if(mc.contacts[i].type == MC_T_CHAT) { nct++; unread += mc.contacts[i].unread; } else nrp++;
    }
    char b[48];
    int big = SCR_W >= 480;
    if(unread) snprintf(b, sizeof(b), ICON_COMMENTS "  %s%d", big ? "Discussions " : "", unread);
    else snprintf(b, sizeof(b), ICON_COMMENTS "%s", big ? "  Discussions" : "");
    lv_label_set_text(m_tab_lbl[0], b);
    snprintf(b, sizeof(b), ICON_USER "  %s%d", big ? "Contacts " : "", nct);
    lv_label_set_text(m_tab_lbl[1], b);
    snprintf(b, sizeof(b), ICON_TOWER "  %s%d", big ? "Relais " : "", nrp);
    lv_label_set_text(m_tab_lbl[2], b);
    /* Radio tab: its dot says connected or not */
    lv_obj_set_style_bg_color(m_tdot, mc.connected ? COL_OK : COL_BAD, 0);
    for(int i = 0; i < NTABS; i++) {
        lv_obj_set_style_text_color(m_tab_lbl[i], i == m_tab ? COL_TEXT : COL_DIM, 0);
        lv_obj_set_style_border_color(m_tabo[i], i == m_tab ? COL_ACCENT : COL_BAR, 0);
    }
}

static void head_update(void)
{
    if(!m_dot) return;
    lv_obj_set_style_bg_color(m_dot, mc.connected ? COL_OK : COL_BAD, 0);
    lv_label_set_text(m_name, mc.connected ? (mc.name[0] ? mc.name : "Radio MeshCore") : "Radio non connectée");
    char b[96];
    if(mc.connected && mc.freq_khz) {
        int bw = mc.bw_hz / 100;              /* tenths of kHz */
        snprintf(b, sizeof(b), "%lu,%03lu MHz · SF%d · %d,%d kHz", (unsigned long)(mc.freq_khz / 1000),
                 (unsigned long)(mc.freq_khz % 1000), mc.sf, bw / 10, bw % 10);
        if(mc.batt_mv > 0) {
            char v[24]; snprintf(v, sizeof(v), " · %d,%02d V", mc.batt_mv / 1000, mc.batt_mv % 1000 / 10);
            strncat(b, v, sizeof(b) - strlen(b) - 1);
        }
    } else snprintf(b, sizeof(b), "%s", mc.status[0] ? mc.status : "…");
    lv_label_set_text(m_sub, b);
}

static void list_rebuild(void)
{
    int32_t y = lv_obj_get_scroll_y(m_list);
    m_dot = 0; r_name = 0;
    lv_obj_clean(m_list);
    if(m_tab == TAB_CHATS) build_chats();
    else if(m_tab == TAB_RADIO) radio_fill(m_list);
    else build_contacts(m_tab == TAB_REPEATERS);
    lv_obj_update_layout(m_list);
    lv_obj_scroll_to_y(m_list, y, LV_ANIM_OFF);
    m_gen = mc.gen;
    m_built_at = tt_ms();
}

static void tab_cb(lv_event_t *e)
{
    int t = (intptr_t)lv_event_get_user_data(e);
    if(t == m_tab) { lv_obj_scroll_to_y(m_list, 0, LV_ANIM_ON); return; }
    m_tab = t;
    lv_obj_scroll_to_y(m_list, 0, LV_ANIM_OFF);
    tabs_update();
    list_rebuild();
}

static void advert_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast("Radio non connectée"); return; }
    mc_send_advert(1);
    toast(ICON_TOWER "  Annonce envoyée");
}

static void mesh_build(lv_obj_t *page)
{
    lv_obj_t *tabs = ui_plain(page);
    lv_obj_set_size(tabs, SCR_W, TABS_H);
    lv_obj_set_pos(tabs, 0, 0);
    lv_obj_set_style_bg_color(tabs, COL_BAR, 0);
    lv_obj_set_style_bg_opa(tabs, LV_OPA_COVER, 0);
    int tw[NTABS] = { SCR_W * 32 / 100, SCR_W * 24 / 100, SCR_W * 22 / 100, 0 };
    tw[3] = SCR_W - tw[0] - tw[1] - tw[2];
    for(int i = 0, x = 0; i < NTABS; x += tw[i], i++) {
        m_tabo[i] = ui_plain(tabs);
        lv_obj_set_size(m_tabo[i], tw[i], TABS_H);
        lv_obj_set_pos(m_tabo[i], x, 0);
        lv_obj_add_flag(m_tabo[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_side(m_tabo[i], LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(m_tabo[i], 3, 0);
        lv_obj_set_style_bg_color(m_tabo[i], COL_PANEL, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(m_tabo[i], LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(m_tabo[i], tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        m_tab_lbl[i] = ui_label(m_tabo[i], SCR_W >= 480 ? &tt_font_14 : &tt_font_12, COL_DIM, "");

        lv_obj_center(m_tab_lbl[i]);
    }

    lv_label_set_text(m_tab_lbl[3], "Radio");
    lv_obj_align(m_tab_lbl[3], LV_ALIGN_CENTER, 7, 0);
    m_tdot = circle(m_tabo[3], 8, 0x8b98a8);
    lv_obj_align_to(m_tdot, m_tab_lbl[3], LV_ALIGN_OUT_LEFT_MID, -6, 0);

    m_list = ui_plain(page);
    lv_obj_set_size(m_list, SCR_W, LIST_H);
    lv_obj_set_pos(m_list, 0, TABS_H);
    lv_obj_add_flag(m_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(m_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(m_list, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(m_list, LV_FLEX_FLOW_COLUMN);
    m_gen = ~0u;
}

static void mesh_tick(void)
{
    head_update();
    if(m_tab == TAB_RADIO) {                       /* live values; rebuilt only when the radio comes or goes */
        r_tick();
        if(m_gen == mc.gen) return;
        tabs_update();
        m_gen = mc.gen;
        if(r_was_connected != mc.connected && !lv_obj_is_scrolling(m_list)) list_rebuild();
        return;
    }
    if(m_gen == mc.gen) return;
    tabs_update();
    /* contacts move a lot (adverts): rebuild at most every 3 s, and not under the finger */
    if(m_tab != TAB_CHATS && tt_ms() - m_built_at < 3000) return;
    if(lv_obj_is_scrolling(m_list)) return;
    list_rebuild();
}

static void mesh_show(void) { m_gen = ~0u; mesh_tick(); }

const app_t app_mesh = { ICON_COMMENTS, "MeshCore", 0x7c3aed, mesh_build, mesh_tick, mesh_show };

static void sim_dm_timer(lv_timer_t *t)
{
    if(!mc.connected || !mc.ncontacts || !mc.channels[0].used) return;
    lv_timer_delete(t);
    mc_conv_t c; memset(&c, 0, sizeof(c));
    c.is_dm = 1; memcpy(c.key, mc.contacts[0].key, 6);
    open_chat(&c);
    lv_textarea_set_text(ch_ta, "Tu me reçois en privé ? 😀"); ch_do_send();
    lv_textarea_set_text(ch_ta, "Celui-ci sera perdu"); ch_do_send();
}

static void sim_send_timer(lv_timer_t *t)
{
    if(!mc.connected || !mc.channels[0].used) return;
    lv_timer_delete(t);
    mc_conv_t c = { 0, 0, { 0 } };
    open_chat(&c);
    lv_textarea_set_text(ch_ta, "Test depuis le TomTom");
    ch_do_send();
}

/* simulator views: 16 discussions, 17 contacts, 18 repeaters, 19 chat, 20 chat + keyboard, 21 chat + send,
 * 22 emoji keyboard, 23 radio tab, 24 node, 25 private + retries, 26 regions, 27 accents (long press), 28 digits */
void mesh_sim(int view)
{
    if(view == 17 || view == 18) { m_tab = view - 16; tabs_update(); list_rebuild(); }
    if(view == 26) { regions_load(); open_regions(0); return; }
    if(view == 21) { lv_timer_create(sim_send_timer, 100, 0); return; }
    if(view == 23) { m_tab = TAB_RADIO; tabs_update(); list_rebuild(); return; }
    if(view == 25) { lv_timer_create(sim_dm_timer, 100, 0); return; }
    if(view == 24) { open_details(&mc.contacts[0]); return; }
    if(view >= 19) {
        mc_conv_t c = { 0, 0, { 0 } };
        open_chat(&c);
        if(view == 20) { lv_textarea_set_text(ch_ta, "On se retrouve à 18 h"); kb_show(1); }
        if(view == 22) { lv_textarea_set_text(ch_ta, "Allez les Bleus 🇫🇷🎉👏"); kb_show(1); kb_emo_page = 5; lv_keyboard_set_map(ch_kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[5], kb_ctrl_emoji); lv_keyboard_set_mode(ch_kb, LV_KEYBOARD_MODE_USER_1); }
        if(view == 27) {                               /* long press on e: the accents */
            lv_textarea_set_text(ch_ta, "On se retrouve à la fête");
            kb_show(1);
            strcpy(kb_last, "e");
            lv_point_t p = { SCR_W * 25 / 100, lv_obj_get_y(ch_kb) + 30 };
            kp_open(ch_kb, &p);
            kp_select(1);
        }
        if(view == 29) { kb_show(1); qk_open(ch_ta); }
        if(view == 28) { lv_textarea_set_text(ch_ta, "Rendez-vous à 18 h"); kb_show(1); lv_keyboard_set_mode(ch_kb, LV_KEYBOARD_MODE_SPECIAL); }
    }
}
