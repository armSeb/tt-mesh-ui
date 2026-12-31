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
    if(s < 60) snprintf(d, n, "%s", TR("à l'instant", "just now"));
    else if(s < 3600) snprintf(d, n, TR("il y a %d min", "%d min ago"), (int)(s / 60));
    else if(s < 86400) snprintf(d, n, TR("il y a %d h", "%d h ago"), (int)(s / 3600));
    else snprintf(d, n, TR("il y a %d j", "%d d ago"), (int)(s / 86400));
}

static void fmt_time(char *d, int n, uint32_t t, int with_day)
{
    if(!t) { d[0] = 0; return; }
    tz_tm_t tm, now;
    tz_localtime(t, &tm);
    tz_localtime(tz_now_utc(), &now);
    if(!with_day || (tm.year == now.year && tm.mon == now.mon && tm.day == now.day))
        snprintf(d, n, "%02d:%02d", tm.hh, tm.mm);
    else if(LANG_IS_FR) snprintf(d, n, "%02d/%02d", tm.day, tm.mon);
    else snprintf(d, n, "%02d-%02d", tm.mon, tm.day);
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
    if(h == 0) return TR("direct", "direct");
    int n = snprintf(b, sizeof(b), TR("%d saut%s", "%d hop%s"), h, h > 1 ? "s" : "");
    if(with_size && path_hsz(v) > 1) snprintf(b + n, sizeof(b) - n, TR(" · hash %d o", " · hash %d B"), path_hsz(v));
    return b;
}
static const char *hops_txt(int v)     { return hops_txt_ex(v, "flood", 0); }
static const char *msg_hops_txt(int v) { return hops_txt_ex(v, TR("routé", "routed"), 0); }

static void toast(const char *txt)
{
    lv_obj_t *t = ui_label(lv_layer_top(), &tt_font_14, COL_TEXT, "");
    emoji_label_set_text(t, txt);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);    /* LONG_DOT with a content width showed only "..." */
    lv_obj_set_style_max_width(t, SCR_W - 30, 0);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(t, COL_PANEL2, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(t, 16, 0);
    lv_obj_set_style_pad_hor(t, 14, 0);
    lv_obj_set_style_pad_ver(t, 7, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_delete_delayed(t, 3000);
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

/* The whole history in memory (MC_MAX_MSGS) can be read: a conversation opens
 * on its last messages (all the unread ones, from a "new messages" line), and
 * older ones are added when the top is reached. */
#define CH_FIRST 40               /* messages shown when a conversation opens (more if unread) */
#define CH_PAGE  30               /* added each time the top is reached */
#define CH_NOUT  128              /* our messages whose status is followed */
#define CH_HEAD  28               /* strip at the top: region of the channel, path of the contact */

static mc_conv_t ch_conv;
static lv_obj_t *ch_page, *ch_msgs, *ch_bar, *ch_ta, *ch_send, *ch_kb, *ch_left, *ch_head, *ch_head_l, *ch_top, *ch_down;
static uint32_t ch_next_seq, ch_first_seq, ch_gen, ch_unread_seq, ch_head_gen;
static int ch_last_day, ch_more, ch_load_req, ch_unread_n, ch_new_below;
static lv_obj_t *ch_unread_sep;
static struct { uint32_t seq; lv_obj_t *meta; uint32_t sig; } ch_out[CH_NOUT];
static int ch_nout;

/* AZERTY in French (QWERTY in English), 10 keys a row: the accents come with a long press (é è ê ë on e, ...),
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
/* QWERTY for English: same shape */
static const char *kb_lower_en[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "'", "\n",
    KB_UP, "z", "x", "c", "v", "b", "n", "m", KB_BS, "\n",
    LV_SYMBOL_DOWN, "123", "😀", ICON_COMMENTS, ",", " ", ".", LV_SYMBOL_OK, ""
};
static const char *kb_upper_en[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "'", "\n",
    KB_UP, "Z", "X", "C", "V", "B", "N", "M", KB_BS, "\n",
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
#define KB_EMO_CAT   32           /* button id of the first category key: 30 emoji, DOWN, abc */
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
static const char *const kb_quick_fr[] = {
    "OK 👍", "Oui", "Non", "Bien reçu ✅", "J'arrive", "Je suis en route 🚗",
    "J'arrive dans 10 min", "Je te rappelle", "Où es-tu ?", "Tout va bien 🙂", "Merci 🙏", "Besoin d'aide !",
};
static const char *const kb_quick_en[] = {
    "OK 👍", "Yes", "No", "Copy that ✅", "On my way", "Driving 🚗",
    "There in 10 min", "I'll call you back", "Where are you?", "All good 🙂", "Thanks 🙏", "Need help!",
};
#define kb_quick TR(kb_quick_fr, kb_quick_en)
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
    for(unsigned i = 0; i < sizeof(kb_quick_fr) / sizeof(kb_quick_fr[0]); i++) {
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

/* Automatic capital (chat messages only, not names, passwords or #channels): at the start of the
 * message, after a reply's "@[name] " (as on the T-Watch Ultra) and after ". ", "! " or "? ".
 * Caps lock is left alone; shift still turns it off for one letter. */
static int kb_sentence_start(lv_obj_t *ta)
{
    const char *t = lv_textarea_get_text(ta);
    int cur = lv_textarea_get_cursor_pos(ta), b = 0, s = 0;
    for(int k = 0; t[b] && k < cur; k++) { b++; while((t[b] & 0xC0) == 0x80) b++; }   /* cursor: characters -> bytes */
    if(t[0] == '@' && t[1] == '[') {                   /* reply: the text starts after "@[name]" */
        const char *e = strchr(t, ']');
        if(e && e - t < b) s = e - t + 1;
    }
    int i = b;
    while(i > s && t[i - 1] == ' ') i--;
    if(i == s) return 1;
    return i < b && (t[i - 1] == '.' || t[i - 1] == '!' || t[i - 1] == '?');
}

static void kb_auto(lv_obj_t *kb)
{
    if(!kb || kb_caps == 2) return;
    lv_obj_t *ta = lv_keyboard_get_textarea(kb);
    if(!ta || ta != ch_ta) return;
    lv_keyboard_mode_t m = lv_keyboard_get_mode(kb);
    if(m != LV_KEYBOARD_MODE_TEXT_LOWER && m != LV_KEYBOARD_MODE_TEXT_UPPER) return;
    int up = kb_sentence_start(ta);
    if(up && m == LV_KEYBOARD_MODE_TEXT_LOWER) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER); kb_caps = 1; }
    else if(!up && m == LV_KEYBOARD_MODE_TEXT_UPPER && kb_caps == 1) { lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER); kb_caps = 0; }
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
    if(mode == LV_KEYBOARD_MODE_USER_1) {             /* a category key (by position: the same emoji is also a key of its page) */
        if(id >= KB_EMO_CAT && id < KB_EMO_CAT + KB_EMO_PAGES) {
            kb_emo_page = id - KB_EMO_CAT;
            lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[kb_emo_page], kb_ctrl_emoji);
            return;
        }
    } else if(!strcmp(t, "😀")) {
        kb_prev_mode = mode;
        lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[kb_emo_page], kb_ctrl_emoji);
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
        return;
    }
    if(!strcmp(t, "abc")) {
        lv_keyboard_set_mode(kb, mode == LV_KEYBOARD_MODE_USER_1 && kb_prev_mode == LV_KEYBOARD_MODE_TEXT_UPPER ?
                             LV_KEYBOARD_MODE_TEXT_UPPER : LV_KEYBOARD_MODE_TEXT_LOWER);
        kb_auto(kb);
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
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, TR(kb_lower, kb_lower_en), kb_ctrl_txt);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, TR(kb_upper, kb_upper_en), kb_ctrl_txt);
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

lv_obj_t *ui_keyboard(lv_obj_t *page, lv_obj_t *ta) { return make_keyboard(page, ta); }   /* for the other apps */

static void ch_layout(void)
{
    int kb_h = ch_kb && !lv_obj_has_flag(ch_kb, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_height(ch_kb) : 0;
    int head_h = ch_head && !kb_h ? CH_HEAD : 0;  /* the strip gives its room to the keyboard */
    if(ch_head) { if(head_h) lv_obj_remove_flag(ch_head, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(ch_head, LV_OBJ_FLAG_HIDDEN); }
    lv_obj_set_y(ch_msgs, head_h);
    lv_obj_set_height(ch_msgs, CONTENT_H - 44 - kb_h - head_h);
    lv_obj_align(ch_bar, LV_ALIGN_BOTTOM_MID, 0, -kb_h);
    lv_obj_align(ch_down, LV_ALIGN_BOTTOM_RIGHT, -10, -44 - kb_h - 8);
    lv_obj_update_layout(ch_msgs);
    lv_obj_scroll_to_y(ch_msgs, LV_COORD_MAX, LV_ANIM_OFF);
}

static void kb_show(int on)
{
    if(!ch_kb) return;
    if(on) lv_obj_remove_flag(ch_kb, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(ch_kb, LV_OBJ_FLAG_HIDDEN);
    if(on) kb_auto(ch_kb);
    ch_layout();
}

static void ch_do_send(void)
{
    const char *t = lv_textarea_get_text(ch_ta);
    while(*t == ' ') t++;
    if(!*t) return;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    if(mc_send_text(&ch_conv, t) < 0) { toast(TR("Message trop long", "Message too long")); return; }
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
        kb_auto(ch_kb);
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
    case MC_ST_FAILED:    return m->conv.is_dm ? TR("  " LV_SYMBOL_WARNING " non reçu", "  " LV_SYMBOL_WARNING " not received") : TR("  " LV_SYMBOL_WARNING " échec", "  " LV_SYMBOL_WARNING " failed");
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
        case MC_ST_SENDING:   snprintf(x, sizeof(x), "%s", TR("  " ICON_HOURGLASS " envoi", "  " ICON_HOURGLASS " sending")); break;
        case MC_ST_SENT:      snprintf(x, sizeof(x), "%s", TR("  " LV_SYMBOL_OK " envoyé · en attente", "  " LV_SYMBOL_OK " sent · waiting")); break;
        case MC_ST_DELIVERED: snprintf(x, sizeof(x), "%s", TR("  " ICON_CHECK2 " reçu", "  " ICON_CHECK2 " delivered")); break;
        case MC_ST_FAILED:    snprintf(x, sizeof(x), "%s", TR("  " LV_SYMBOL_WARNING " non reçu", "  " LV_SYMBOL_WARNING " not received")); break;
        }
        int k = strlen(x);
        if(m->status == MC_ST_DELIVERED && m->rtt_ms)
            snprintf(x + k, sizeof(x) - k, TR(" · %d,%d s", " · %d.%d s"), m->rtt_ms / 1000, m->rtt_ms % 1000 / 100);
        else if(m->status == MC_ST_FAILED && m->attempt) snprintf(x + k, sizeof(x) - k, TR(" · %d essais", " · %d tries"), m->attempt + 1);
        else if(m->attempt) snprintf(x + k, sizeof(x) - k, TR(" · essai %d/%d", " · try %d/%d"), m->attempt + 1, MC_DM_TRIES);
        if(m->flood && m->status != MC_ST_FAILED) strncat(x, " · flood", sizeof(x) - strlen(x) - 1);
        snprintf(b, n, "%s%s", t, x);
    } else if(m->out) {                                /* channel: repeats heard */
        if(m->status == MC_ST_SENT && m->repeats)
            snprintf(b, n, TR("%s  " ICON_TOWER " répété %d×%s%s", "%s  " ICON_TOWER " repeated %d×%s%s"), t, m->repeats,
                     m->rep_hops ? " · " : "", m->rep_hops ? hops_txt(m->rep_hops) : "");
        else if(msg_late(m)) snprintf(b, n, TR("%s  " LV_SYMBOL_OK " envoyé · pas de répétition", "%s  " LV_SYMBOL_OK " sent · no repeat"), t);
        else if(m->status == MC_ST_SENT) snprintf(b, n, TR("%s  " LV_SYMBOL_OK " envoyé", "%s  " LV_SYMBOL_OK " sent"), t);
        else snprintf(b, n, "%s%s", t, status_txt(m));
    }
    else {
        char x[48] = "";
        if(m->hops == MC_HOPS_UNKNOWN) ;
        else if(m->snr4) snprintf(x, sizeof(x), " · %s · SNR %d", msg_hops_txt(m->hops), m->snr4 / 4);
        else snprintf(x, sizeof(x), " · %s", msg_hops_txt(m->hops));
        const char *rg = m->conv.is_dm ? "" : mc_msg_region(m);
        snprintf(b, n, "%s%s%s%s", t, x, *rg ? " · " : "", rg);
    }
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
    if(tm.year == now.year && tm.mon == now.mon && tm.day == now.day) strcpy(b, TR("Aujourd'hui", "Today"));
    else tz_date_long(b, tm.wday, tm.day, tm.mon);
    lv_obj_t *l = ui_label(ch_msgs, &tt_font_12, COL_DIM, b);
    lv_obj_set_style_bg_color(l, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 9, 0);
    lv_obj_set_style_pad_hor(l, 10, 0);
    lv_obj_set_style_pad_ver(l, 2, 0);
    lv_obj_set_style_align(l, LV_ALIGN_TOP_MID, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_USER_1);
    lv_obj_set_user_data(l, (void *)(intptr_t)(day + 1));
}

/* "N new messages": where the reading starts */
static void ch_unread_line(void)
{
    char b[48];
    snprintf(b, sizeof(b), ch_unread_n > 1 ? TR("%d nouveaux messages", "%d new messages") : TR("1 nouveau message", "1 new message"), ch_unread_n);
    ch_unread_sep = ui_plain(ch_msgs);
    lv_obj_set_size(ch_unread_sep, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_t *ln = ui_plain(ch_unread_sep);
    lv_obj_set_size(ln, LV_PCT(100), 2);
    lv_obj_set_style_bg_color(ln, COL_ACCENT, 0);
    lv_obj_set_style_bg_opa(ln, LV_OPA_60, 0);
    lv_obj_align(ln, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t *l = ui_label(ch_unread_sep, &tt_font_12, lv_color_white(), b);
    lv_obj_set_style_bg_color(l, COL_ACCENT, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 9, 0);
    lv_obj_set_style_pad_hor(l, 10, 0);
    lv_obj_set_style_pad_ver(l, 2, 0);
    lv_obj_center(l);
}

static void ch_bubble(const mc_msg_t *m)
{
    if(m->ts && tz_clock_valid()) ch_day_sep(m->ts);
    if(m->seq == ch_unread_seq && !ch_unread_sep) ch_unread_line();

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
        if(ch_nout == CH_NOUT) { memmove(ch_out, ch_out + 1, sizeof(ch_out[0]) * (CH_NOUT - 1)); ch_nout--; }
        ch_out[ch_nout].seq = m->seq; ch_out[ch_nout].meta = mt; ch_out[ch_nout].sig = msg_sig(m);
        ch_nout++;
    }
}

/* message of a sequence number, if still in memory */
static const mc_msg_t *msg_of_seq(uint32_t seq)
{
    if(!mc.nmsgs) return 0;
    uint32_t first = mc_msg_at(0)->seq;
    if(seq < first || seq - first >= (uint32_t)mc.nmsgs) return 0;
    return mc_msg_at(seq - first);
}

static int ch_on_screen(void) { return ch_page && !lv_obj_has_flag(ch_page, LV_OBJ_FLAG_HIDDEN); }   /* also opened from the map */
static int ch_at_bottom(void) { return lv_obj_get_scroll_bottom(ch_msgs) < 40; }

static void ch_down_update(void)
{
    if(ch_at_bottom()) { ch_new_below = 0; lv_obj_add_flag(ch_down, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_t *l = lv_obj_get_child(ch_down, 0);
    if(ch_new_below) lv_label_set_text_fmt(l, LV_SYMBOL_DOWN " %d", ch_new_below);
    else lv_label_set_text(l, LV_SYMBOL_DOWN);
    lv_obj_remove_flag(ch_down, LV_OBJ_FLAG_HIDDEN);
}

static void ch_top_update(void)
{
    lv_label_set_text(ch_top, ch_more ? TR(LV_SYMBOL_UP "  messages plus anciens", LV_SYMBOL_UP "  older messages") : TR("Début de la conversation", "Start of the conversation"));
}

static void ch_update(int force)
{
    if(!ch_page || (!force && ch_gen == mc.gen)) return;
    ch_gen = mc.gen;
    int bottom = ch_at_bottom(), added = 0;
    int i = mc.nmsgs;
    while(i > 0 && mc_msg_at(i - 1)->seq >= ch_next_seq) i--;      /* only the new ones */
    for(; i < mc.nmsgs; i++) {
        const mc_msg_t *m = mc_msg_at(i);
        ch_next_seq = m->seq + 1;
        if(!mc_conv_eq(&m->conv, &ch_conv)) continue;
        if(ch_first_seq == ~0u) ch_first_seq = m->seq;
        ch_bubble(m);
        added++;
    }
    /* status of our messages (sending -> sent -> delivered) */
    for(int k = 0; k < ch_nout; k++) {
        const mc_msg_t *m = msg_of_seq(ch_out[k].seq);
        if(!m || msg_sig(m) == ch_out[k].sig || !lv_obj_is_valid(ch_out[k].meta)) continue;
        char meta[64];
        meta_txt(meta, sizeof(meta), m);
        lv_label_set_text(ch_out[k].meta, meta);
        if(m->status == MC_ST_FAILED) lv_obj_set_style_bg_color(lv_obj_get_parent(ch_out[k].meta), COL_FAILED, 0);
        ch_out[k].sig = msg_sig(m);
    }
    if(ch_on_screen()) mc_conv_read(&ch_conv);
    ch_gen = mc.gen;
    if(added && !force) {
        lv_obj_update_layout(ch_msgs);
        if(bottom) lv_obj_scroll_to_y(ch_msgs, LV_COORD_MAX, LV_ANIM_ON);   /* not while reading older ones */
        else ch_new_below += added;
        ch_down_update();
    }
}

/* the page of messages before the first one shown, at the top, the view kept still */
static void ch_load_older(void)
{
    if(!ch_more || !mc.nmsgs) return;
    uint32_t s0 = mc_msg_at(0)->seq;
    int end = ch_first_seq == ~0u ? mc.nmsgs : ch_first_seq < s0 ? 0 : (int)(ch_first_seq - s0);
    if(end > mc.nmsgs) end = mc.nmsgs;
    int start = end, n = 0;
    while(start > 0 && n < CH_PAGE) if(mc_conv_eq(&mc_msg_at(--start)->conv, &ch_conv)) n++;
    ch_more = 0;
    for(int k = start - 1; k >= 0; k--) if(mc_conv_eq(&mc_msg_at(k)->conv, &ch_conv)) { ch_more = 1; break; }
    ch_top_update();
    if(!n) return;
    int c0 = lv_obj_get_child_count(ch_msgs);
    lv_obj_t *ref = lv_obj_get_child(ch_msgs, c0 - 1), *old1 = c0 > 1 ? lv_obj_get_child(ch_msgs, 1) : 0;
    lv_obj_update_layout(ch_msgs);
    int32_t ref_y = lv_obj_get_y(ref), sy = lv_obj_get_scroll_y(ch_msgs);
    int day = ch_last_day;
    ch_last_day = -1;
    for(int k = start; k < end; k++) {
        const mc_msg_t *m = mc_msg_at(k);
        if(!mc_conv_eq(&m->conv, &ch_conv)) continue;
        if(ch_first_seq == ~0u || m->seq < ch_first_seq) ch_first_seq = m->seq;
        ch_bubble(m);
    }
    int batch_day = ch_last_day;
    ch_last_day = day;
    int added = lv_obj_get_child_count(ch_msgs) - c0;
    for(int k = 0; k < added; k++) lv_obj_move_to_index(lv_obj_get_child(ch_msgs, c0 + k), 1 + k);
    if(old1 && lv_obj_has_flag(old1, LV_OBJ_FLAG_USER_1) && (intptr_t)lv_obj_get_user_data(old1) == batch_day + 1)
        lv_obj_delete(old1);                                   /* same day: one separator */
    lv_obj_update_layout(ch_msgs);
    lv_obj_scroll_to_y(ch_msgs, sy + lv_obj_get_y(ref) - ref_y, LV_ANIM_OFF);
}

static void ch_scroll_cb(lv_event_t *e)
{
    (void)e;
    if(ch_more && lv_obj_get_scroll_y(ch_msgs) < 60) ch_load_req = 1;
    if(ch_at_bottom() != lv_obj_has_flag(ch_down, LV_OBJ_FLAG_HIDDEN)) ch_down_update();
}

static void ch_down_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_scroll_to_y(ch_msgs, LV_COORD_MAX, LV_ANIM_ON);
    ch_new_below = 0;
    lv_obj_add_flag(ch_down, LV_OBJ_FLAG_HIDDEN);
}

/* the strip at the top: region of a channel, path of a contact */
static void open_chan_page(int chan);
static void open_details(mc_contact_t *ct);
static void open_tele(mc_contact_t *ct);
static void ch_head_update(void)
{
    if(!ch_head || ch_head_gen == mc.gen) return;
    ch_head_gen = mc.gen;
    char b[96];
    if(!ch_conv.is_dm) {
        const char *r = mc_chan_region(ch_conv.chan);
        if(!*r) {
            if(mc.region[0]) snprintf(b, sizeof(b), TR(ICON_PIN "  Région #%s  (celle de la radio)", ICON_PIN "  Region #%s  (the radio's)"), mc.region);
            else snprintf(b, sizeof(b), "%s", TR(ICON_GLOBE "  Sans région : tout le réseau", ICON_GLOBE "  No region: whole network"));
        } else if(*r == '-') snprintf(b, sizeof(b), "%s", TR(ICON_GLOBE "  Sans région : tout le réseau", ICON_GLOBE "  No region: whole network"));
        else snprintf(b, sizeof(b), TR(ICON_PIN "  Région #%s", ICON_PIN "  Region #%s"), r);
    } else {
        mc_contact_t *ct = mc_contact_by_prefix(ch_conv.key);
        if(!ct) snprintf(b, sizeof(b), "%s", TR(ICON_USER "  Contact inconnu de la radio", ICON_USER "  Contact unknown to the radio"));
        else {
            char ago[32];
            fmt_ago(ago, sizeof(ago), ct->heard > ct->last_advert ? ct->heard : ct->last_advert);
            snprintf(b, sizeof(b), ICON_TOWER "  %s%s%s", ct->path_len == MC_PATH_NONE ? TR("chemin inconnu (flood)", "unknown path (flood)") :
                     hops_txt_ex(ct->path_len, "flood", 0), ago[0] ? " · " : "", ago);
        }
    }
    lv_label_set_text(ch_head_l, b);
}

static void ch_head_cb(lv_event_t *e)
{
    (void)e;
    if(!ch_conv.is_dm) { open_chan_page(ch_conv.chan); return; }
    mc_contact_t *ct = mc_contact_by_prefix(ch_conv.key);
    if(ct) open_details(ct);
}

static char ch_title[40];
static uint32_t ch_reload;
static void open_chat(const mc_conv_t *c);
static void ch_tick(void)
{
    if(ch_reload != mc.reload) {                  /* history read again: the page is rebuilt */
        mc_conv_t c = ch_conv;
        ui_back();
        open_chat(&c);
        return;
    }
    static uint32_t last;
    if(tt_ms() - last > 2000) { last = tt_ms(); ch_gen = ~0u; ch_head_gen = ~0u; }   /* time-based states ("aucune répétition") */
    if(ch_load_req) { ch_load_req = 0; ch_load_older(); }
    ch_update(0);
    ch_head_update();
    const char *n = mc_conv_name(&ch_conv);     /* names may arrive after the page opened */
    if(strcmp(n, ch_title)) { snprintf(ch_title, sizeof(ch_title), "%s", n); ui_retitle(); }
}

void mesh_notify(const mc_msg_t *m)
{
    if(!m->conv.is_dm && !m->mention) return;
    if(mc_conv_eq(&ch_conv, &m->conv) && ch_on_screen()) return;   /* already reading it */
    if(settings.mesh_sound) audio_cmd(ACMD_CHIME, 0);
    char b[96];
    snprintf(b, sizeof(b), TR(ICON_COMMENT "  %s : %.40s%s", ICON_COMMENT "  %s: %.40s%s"), m->conv.is_dm ? mc_conv_name(&m->conv) : m->from,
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

static void ch_deleted(lv_event_t *e) { (void)e; ch_page = 0; ch_kb = 0; ch_head = 0; }

static void open_chat(const mc_conv_t *c)
{
    ch_conv = *c;
    if(!mc.nmsgs) mc_hist_check();
    ch_reload = mc.reload;
    snprintf(ch_title, sizeof(ch_title), "%s", mc_conv_name(c));
    ch_page = ui_push_page(ch_title, ch_tick);
    lv_obj_add_event_cb(ch_page, ch_deleted, LV_EVENT_DELETE, 0);

    ch_unread_n = mc_conv_unread(c);               /* before the page marks them read */
    ch_head = ui_plain(ch_page);
    lv_obj_set_size(ch_head, SCR_W, CH_HEAD);
    lv_obj_set_style_bg_color(ch_head, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(ch_head, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ch_head, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_add_flag(ch_head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ch_head, ch_head_cb, LV_EVENT_CLICKED, 0);
    ch_head_l = ui_label(ch_head, &tt_font_12, COL_DIM, "");
    lv_label_set_long_mode(ch_head_l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(ch_head_l, SCR_W - 40);
    lv_obj_align(ch_head_l, LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_t *chev = ui_label(ch_head, &tt_font_12, COL_DIM, c->is_dm ? ICON_INFO : LV_SYMBOL_SETTINGS);
    lv_obj_align(chev, LV_ALIGN_RIGHT_MID, -10, 0);
    ch_head_gen = ~0u;

    ch_msgs = ui_plain(ch_page);
    lv_obj_set_size(ch_msgs, SCR_W, CONTENT_H - 44 - CH_HEAD);
    lv_obj_set_y(ch_msgs, CH_HEAD);
    lv_obj_add_flag(ch_msgs, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(ch_msgs, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(ch_msgs, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_flex_flow(ch_msgs, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(ch_msgs, 8, 0);
    lv_obj_set_style_pad_row(ch_msgs, 6, 0);
    lv_obj_add_event_cb(ch_msgs, msgs_click, LV_EVENT_CLICKED, 0);   /* tap on the messages: keyboard away */
    lv_obj_add_event_cb(ch_msgs, ch_scroll_cb, LV_EVENT_SCROLL, 0);
    lv_obj_set_flex_align(ch_msgs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);   /* day lines centred */
    ch_top = ui_label(ch_msgs, &tt_font_12, COL_DIM, "");
    lv_obj_set_style_align(ch_top, LV_ALIGN_TOP_MID, 0);

    ch_bar = ui_plain(ch_page);
    lv_obj_set_size(ch_bar, SCR_W, 44);
    lv_obj_set_style_bg_color(ch_bar, COL_BAR, 0);
    lv_obj_set_style_bg_opa(ch_bar, LV_OPA_COVER, 0);
    lv_obj_align(ch_bar, LV_ALIGN_BOTTOM_MID, 0, 0);

    ch_ta = lv_textarea_create(ch_bar);
    lv_textarea_set_one_line(ch_ta, 1);
    lv_textarea_set_placeholder_text(ch_ta, c->is_dm ? TR("Message privé…", "Private message…") : TR("Message au canal…", "Message to the channel…"));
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

    ch_down = circle(ch_page, 38, 0);
    lv_obj_set_style_bg_color(ch_down, COL_PANEL2, 0);
    lv_obj_set_style_bg_opa(ch_down, LV_OPA_90, 0);
    lv_obj_set_style_border_color(ch_down, COL_ACCENT, 0);
    lv_obj_set_style_border_width(ch_down, 1, 0);
    lv_obj_set_width(ch_down, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(ch_down, 38, 0);
    lv_obj_set_style_pad_hor(ch_down, 10, 0);
    lv_obj_add_flag(ch_down, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(ui_label(ch_down, &tt_font_14, lv_color_white(), LV_SYMBOL_DOWN));
    lv_obj_add_event_cb(ch_down, ch_down_cb, LV_EVENT_CLICKED, 0);

    ch_next_seq = 0; ch_first_seq = ~0u; ch_nout = 0; ch_last_day = -1; ch_gen = ~0u;
    ch_unread_seq = ~0u; ch_unread_sep = 0; ch_load_req = 0; ch_new_below = 0; ch_more = 0;
    /* start with the last messages of this conversation, all the unread ones at least */
    int want = ch_unread_n + 6 > CH_FIRST ? ch_unread_n + 6 : CH_FIRST, n = 0, nu = 0, i;
    for(i = mc.nmsgs - 1; i >= 0; i--) {
        const mc_msg_t *m = mc_msg_at(i);
        if(!mc_conv_eq(&m->conv, c)) continue;
        if(!m->out && nu < ch_unread_n && ++nu == ch_unread_n) ch_unread_seq = m->seq;
        ch_next_seq = m->seq;
        if(++n == want) break;
    }
    for(i--; i >= 0; i--) if(mc_conv_eq(&mc_msg_at(i)->conv, c)) { ch_more = 1; break; }
    ch_top_update();
    ch_update(1);
    ch_layout();                                    /* ends at the bottom */
    if(ch_unread_sep) {                             /* unless the unread ones need more than a screen */
        int32_t bot = lv_obj_get_scroll_y(ch_msgs), y = lv_obj_get_y(ch_unread_sep) - 6;
        if(y < bot) lv_obj_scroll_to_y(ch_msgs, y, LV_ANIM_OFF);
    }
    ch_head_update();
    ch_down_update();
}

/* ---------------------------------------------------------------- details of a node */

static const char *type_name(int t)
{
    switch(t) {
    case MC_T_CHAT: return TR("Compagnon", "Companion");
    case MC_T_REPEATER: return TR("Répéteur", "Repeater");
    case MC_T_ROOM: return TR("Salon (room server)", "Room server");
    case MC_T_SENSOR: return TR("Capteur", "Sensor");
    }
    return TR("Inconnu", "Unknown");
}

const char *mesh_node_icon(const mc_contact_t *c)
{
    return c->type == MC_T_REPEATER ? ICON_TOWER : c->type == MC_T_ROOM ? ICON_USERS : c->type == MC_T_SENSOR ? ICON_CHIP : ICON_USER;
}

uint32_t mesh_node_color(const mc_contact_t *c)
{
    return c->type == MC_T_REPEATER ? 0x0e7490 : c->type == MC_T_ROOM ? 0x8957e5 : c->type == MC_T_SENSOR ? 0xb45309 : name_color(c->name);
}

/* distance and direction from us; 0 if one of the positions is unknown */
static int fmt_dist(char *b, int n, const mc_contact_t *ct)
{
    b[0] = 0;
    if(!(ct->lat || ct->lon) || !gps.valid) return 0;
    double la1 = gps.lat_e6 / 1e6 * M_PI / 180, la2 = ct->lat / 1e6 * M_PI / 180;
    double dl = (ct->lon - gps.lon_e6) / 1e6 * M_PI / 180;
    double d = 6371.0 * acos(fmin(1.0, sin(la1) * sin(la2) + cos(la1) * cos(la2) * cos(dl)));
    double brg = atan2(sin(dl) * cos(la2), cos(la1) * sin(la2) - sin(la1) * cos(la2) * cos(dl)) * 180 / M_PI;
    static const char *dirs_fr[] = { "N", "NE", "E", "SE", "S", "SO", "O", "NO" };
    static const char *dirs_en[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    const char **dirs = TR(dirs_fr, dirs_en);
    if(brg < 0) brg += 360;
    int hm = (int)(d * 10 + 0.5);                 /* hundreds of metres */
    if(hm < 100) snprintf(b, n, TR("%d,%d km %s", "%d.%d km %s"), hm / 10, hm % 10, dirs[(int)((brg + 22.5) / 45) % 8]);
    else snprintf(b, n, "%d km %s", (int)(d + 0.5), dirs[(int)((brg + 22.5) / 45) % 8]);
    return 1;
}

void mesh_node_sub(const mc_contact_t *c, char *d, int n)
{
    char dist[32], ago[32];
    fmt_dist(dist, sizeof(dist), c);
    fmt_ago(ago, sizeof(ago), c->heard > c->last_advert ? c->heard : c->last_advert);
    snprintf(d, n, "%s%s%s%s%s", dist, dist[0] ? " · " : "", ago, ago[0] ? " · " : "",
             c->type == MC_T_ROOM ? TR("Salon", "Room") : type_name(c->type));
}

static mc_contact_t *det_c;
static void det_map_cb(lv_event_t *e) { (void)e; map_show_node(det_c->key); }
static void det_msg_cb(lv_event_t *e)
{
    (void)e;
    mc_conv_t c; memset(&c, 0, sizeof(c));
    c.is_dm = 1; memcpy(c.key, det_c->key, 6);
    mc_hist_check();                              /* from the map: the MeshCore app may never have been opened */
    open_chat(&c);
}

static void det_tele_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    open_tele(det_c);
}

static void det_reset_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    mc_reset_path(det_c->key);
    toast(TR("Chemin réinitialisé", "Path reset"));
}

static void det_del_cb(lv_event_t *e)                 /* second touch confirms */
{
    lv_obj_t *it = lv_event_get_current_target(e);
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    if(!lv_obj_has_state(it, LV_STATE_CHECKED)) {
        lv_obj_add_state(it, LV_STATE_CHECKED);
        ui_set_value(it, TR("toucher encore pour confirmer", "touch again to confirm"));
        lv_obj_set_style_text_color(lv_obj_get_user_data(it), COL_BAD, 0);
        return;
    }
    mc_remove_contact(det_c->key);
    toast(TR("Contact supprimé", "Contact deleted"));
    ui_back();
}

static void open_details(mc_contact_t *ct)
{
    det_c = ct;
    lv_obj_t *l = ui_list(ui_push_page(ct->name, 0));
    char b[64];
    ui_list_item(l, ct->type == MC_T_REPEATER ? ICON_TOWER : ct->type == MC_T_ROOM ? ICON_USERS : ICON_USER,
                 TR("Type", "Type"), type_name(ct->type));
    fmt_ago(b, sizeof(b), ct->heard > ct->last_advert ? ct->heard : ct->last_advert);
    ui_list_item(l, ICON_CLOCK, TR("Dernière annonce", "Last advert"), b[0] ? b : "—");
    ui_list_item(l, ICON_NETWORK, TR("Chemin", "Path"), hops_txt_ex(ct->path_len, TR("inconnu (flood)", "unknown (flood)"), 1));
    if(ct->lat || ct->lon) {
        snprintf(b, sizeof(b), "%.5f, %.5f", ct->lat / 1e6, ct->lon / 1e6);
        ui_list_item(l, ICON_PIN, TR("Position", "Position"), b);
    }
    snprintf(b, sizeof(b), "%02x%02x%02x%02x%02x%02x…", ct->key[0], ct->key[1], ct->key[2], ct->key[3], ct->key[4], ct->key[5]);
    ui_list_item(l, LV_SYMBOL_EYE_OPEN, TR("Clé publique", "Public key"), b);
    if(fmt_dist(b, sizeof(b), ct)) ui_list_item(l, ICON_COMPASS, TR("Distance", "Distance"), b);
    if(ct->lat || ct->lon) {
        lv_obj_t *it = ui_list_item(l, ICON_GLOBE, TR("Voir sur la carte", "Show on the map"), "");
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, det_map_cb, LV_EVENT_CLICKED, 0);
    }
    if(ct->type == MC_T_CHAT) {
        lv_obj_t *it = ui_list_item(l, ICON_COMMENT, TR("Envoyer un message", "Send a message"), "");
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(it, det_msg_cb, LV_EVENT_CLICKED, 0);
    }
    lv_obj_t *it = ui_list_item(l, ICON_GAUGE, ct->type == MC_T_REPEATER || ct->type == MC_T_ROOM ? TR("État et télémétrie", "Status and telemetry")
                                : TR("Télémétrie", "Telemetry"), "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, det_tele_cb, LV_EVENT_CLICKED, 0);
    it = ui_list_item(l, LV_SYMBOL_REFRESH, TR("Réinitialiser le chemin", "Reset the path"), "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, det_reset_cb, LV_EVENT_CLICKED, 0);
    it = ui_list_item(l, LV_SYMBOL_TRASH, TR("Supprimer de la radio", "Delete from the radio"), "");
    lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(it, det_del_cb, LV_EVENT_CLICKED, 0);
    ui_list_note(l, TR("Le chemin est réappris à la prochaine annonce ou au prochain message (envoyé en flood).", "The path is learnt again from the next advert or message (sent as flood)."));
}


void mesh_open_node(mc_contact_t *c) { open_details(c); }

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

static lv_obj_t *r_name, *r_pin, *r_bat, *r_stat, *r_conn, *r_freq, *r_mod, *r_model, *r_fw, *r_region, *r_ble, *r_clock;
static int r_was_connected = -1;

static void r_tick(void)
{
    if(!r_name) return;
    ui_set_value(r_conn, "%s", mc.connected ? TR("connectée", "connected") : TR("absente", "absent"));
    ui_set_value(r_name, "%s", mc.name);
    if(mc.ble_pin) ui_set_value(r_pin, "%06lu", (unsigned long)mc.ble_pin);
    else ui_set_value(r_pin, "%s", TR("aléatoire / désactivé", "random / off"));
    if(mc.batt_mv > 0) ui_set_value(r_bat, TR("%d,%02d V", "%d.%02d V"), mc.batt_mv / 1000, mc.batt_mv % 1000 / 10);
    ui_set_value(r_stat, TR("%lu reçues · %lu envoyées", "%lu received · %lu sent"), (unsigned long)mc.rx_frames, (unsigned long)mc.tx_frames);
    int bw = mc.bw_hz / 100;
    ui_set_value(r_freq, TR("%lu,%03lu MHz", "%lu.%03lu MHz"), (unsigned long)(mc.freq_khz / 1000), (unsigned long)(mc.freq_khz % 1000));
    ui_set_value(r_mod, TR("BW %d,%d kHz · SF%d · CR 4/%d", "BW %d.%d kHz · SF%d · CR 4/%d"), bw / 10, bw % 10, mc.sf, mc.cr);
    ui_set_value(r_model, "%s", mc.model[0] ? mc.model : "—");
    ui_set_value(r_fw, "%s", mc.fw[0] ? mc.fw : "—");
    if(mc.ble_ctl == 0) ui_set_value(r_ble, "%s", TR("non pilotable (firmware)", "not controllable (firmware)"));
    else if(mc.ble_on < 0 || !mc.connected) ui_set_value(r_ble, "—");
    else ui_set_value(r_ble, "%s", mc.ble_on ? TR("allumé", "on") : TR("éteint", "off"));
    lv_obj_set_style_text_color(lv_obj_get_user_data(r_clock), mc.rtime_ahead > 0 ? COL_WARN : COL_DIM, 0);
    if(mc.rtime_ahead > 0) {
        int a = mc.rtime_ahead;
        if(a < 120) ui_set_value(r_clock, TR("en avance de %d s", "%d s ahead"), a);
        else if(a < 7200) ui_set_value(r_clock, TR("en avance de %d min", "%d min ahead"), a / 60);
        else ui_set_value(r_clock, TR("en avance de %d h", "%d h ahead"), a / 3600);
    } else if(mc.rtime_gps_at) {
        char b[32];
        fmt_time(b, sizeof(b), mc.rtime_gps_at, 0);
        ui_set_value(r_clock, TR("GPS, %s", "GPS, %s"), b);
    } else ui_set_value(r_clock, "%s", gps.valid ? TR("envoi…", "sending…") : TR("attente d'un fix GPS", "waiting for a GPS fix"));
    if(!mc.region_ok) ui_set_value(r_region, "%s", mc.connected ? TR("non gérée par la radio", "not supported by the radio") : "—");
    else if(mc.region[0]) ui_set_value(r_region, "#%s", mc.region);
    else ui_set_value(r_region, "%s", TR("aucune (tout le réseau)", "none (whole network)"));
}

static void name_done(const char *t) { mc_set_name(t); toast(TR("Nom envoyé à la radio", "Name sent to the radio")); }
static void r_name_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    edit_text(TR("Nom du nœud", "Node name"), mc.name, 31, TR("Ce nom apparaît chez les autres (annonces et messages de canal).",
              "Others see this name (adverts and channel messages)."), name_done);
}

static void r_pow_cb(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    lv_label_set_text_fmt(lv_event_get_user_data(e), "%d dBm", (int)lv_slider_get_value(sl));
}
static void r_pow_rel(lv_event_t *e)
{
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    mc_set_tx_power(lv_slider_get_value(lv_event_get_target(e)));
    toast(TR("Puissance réglée", "Power set"));
}

static void r_pin_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    uint32_t pin = 100000 + (tt_ms() * 2654435761u >> 8) % 900000;
    mc_set_pin(pin);
    toast(TR("Nouveau code PIN : actif au redémarrage de la radio", "New PIN: active when the radio restarts"));
}

static void r_adv_cb(lv_event_t *e)
{
    int flood = (intptr_t)lv_event_get_user_data(e);
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    mc_send_advert(flood);
    toast(flood ? TR(ICON_TOWER "  Annonce envoyée sur tout le réseau", ICON_TOWER "  Advert sent to the whole network")
                : TR(ICON_TOWER "  Annonce envoyée aux voisins", ICON_TOWER "  Advert sent to neighbours"));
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
    if(settings.mesh_gps && !gps.valid) toast(TR("Position envoyée dès que le GPS aura un fix", "Position sent as soon as the GPS has a fix"));
}

static void r_ble_sleep_cb(lv_event_t *e)
{
    settings.mesh_ble_sleep = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    ui_save_soon(500);
    if(settings.mesh_ble_sleep && mc.ble_ctl == 0)
        toast(TR("Firmware de la radio sans cette commande (voir meshcore/)", "The radio's firmware lacks this command (see meshcore/)"));
}

static void r_sync_cb(lv_event_t *e) { (void)e; if(mc.connected) { mc_refresh(); toast(TR("Synchronisation…", "Syncing…")); } }

static void r_reboot_cb(lv_event_t *e)
{
    lv_obj_t *it = lv_event_get_current_target(e);
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    if(!lv_obj_has_state(it, LV_STATE_CHECKED)) {
        lv_obj_add_state(it, LV_STATE_CHECKED);
        ui_set_value(it, TR("toucher encore pour confirmer", "touch again to confirm"));
        return;
    }
    lv_obj_remove_state(it, LV_STATE_CHECKED);
    ui_set_value(it, "");
    mc_reboot();
    toast(TR("Redémarrage de la radio…", "Restarting the radio…"));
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
 * repeat floods tagged with it, so a message stays in its area. One page picks
 * the radio's default region (rp_chan < 0) or a channel's own region; the
 * regions come from mc.regions: typed, announced by the repeaters (discovery),
 * or recognised in packets heard. */
static lv_obj_t *rp_list;
static int rp_chan;
static uint32_t rp_gen, rp_at;
static int rp_leave_armed;

static void rp_pick(const char *r)                 /* "" default / none, "-" none (channel), else a name */
{
    while(*r == '#') r++;
    char b[64];
    if(rp_chan < 0) {
        if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
        if(*r) mc_region_add(r, MC_RG_USER);
        mc_set_region(r);
        if(*r) snprintf(b, sizeof(b), TR(ICON_PIN "  Région de la radio : #%s", ICON_PIN "  Radio region: #%s"), r);
        else snprintf(b, sizeof(b), "%s", TR(ICON_GLOBE "  Plus de région : tout le réseau", ICON_GLOBE "  No more region: whole network"));
    } else {
        mc_set_chan_region(rp_chan, r);
        if(!*r) snprintf(b, sizeof(b), "%s", TR(ICON_PIN "  Ce canal suit la région de la radio", ICON_PIN "  This channel follows the radio's region"));
        else if(*r == '-') snprintf(b, sizeof(b), "%s", TR(ICON_GLOBE "  Ce canal sans région : tout le réseau", ICON_GLOBE "  This channel has no region: whole network"));
        else snprintf(b, sizeof(b), TR(ICON_PIN "  Canal envoyé dans #%s", ICON_PIN "  Channel sent in #%s"), r);
    }
    toast(b);
    rp_gen = ~0u; rp_at = 0;
}

static void rp_click(lv_event_t *e)
{
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    rp_pick(i == -1 ? "" : i == -2 ? "-" : i < mc.nregions ? mc.regions[i].name : "");
}
static void rp_new_done(const char *t) { rp_pick(t); }
static void rp_new(lv_event_t *e)
{
    (void)e;
    edit_text(TR("Nouvelle région", "New region"), "", 30,
              TR("Le nom de la région, sans # (par exemple « fr » ou « landes »). "
                 "Il doit être celui configuré sur les répéteurs.",
                 "The region name, without # (for example \"uk\" or \"london\"). "
                 "It must be the one set on the repeaters."), rp_new_done);
}

static void rp_discover(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    if(mc.disc_active) { toast(TR("Découverte déjà en cours…", "Discovery already running…")); return; }
    int n = 0;
    for(int i = 0; i < mc.ncontacts; i++) if(mc.contacts[i].type == MC_T_REPEATER) n++;
    if(!n) { toast(TR("Aucun relais connu : attendez leurs annonces", "No known repeater: wait for their adverts")); return; }
    mc_discover_regions();
    toast(TR(ICON_COMPASS "  Recherche des relais joignables en direct…", ICON_COMPASS "  Looking for repeaters reachable directly…"));
}

static void rp_leave(lv_event_t *e)                 /* second touch confirms */
{
    lv_obj_t *it = lv_event_get_current_target(e);
    if(!rp_leave_armed) { rp_leave_armed = 1; ui_set_value(it, TR("toucher encore", "touch again")); return; }
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    mc_leave_channel(rp_chan);
    toast(TR("Canal quitté", "Left the channel"));
    rp_list = 0;
    ui_back();                                       /* this page, */
    if(ch_page) ui_back();                           /* and the chat under it */
}

static void rp_build(void)
{
    int32_t y = lv_obj_get_scroll_y(rp_list);
    lv_obj_clean(rp_list);
    rp_gen = mc.gen; rp_at = tt_ms(); rp_leave_armed = 0;
    const char *cur = rp_chan < 0 ? mc.region : mc_chan_region(rp_chan);
    char v[64];
    lv_obj_t *it;
    if(rp_chan >= 0) {
        ui_list_note(rp_list, TR("Région de ce canal", "Region of this channel"));
        snprintf(v, sizeof(v), "%s%s%s", !*cur ? LV_SYMBOL_OK "  " : "", mc.region[0] ? "#" : TR("aucune", "none"), mc.region);
        it = click_item(rp_list, ICON_TOWER, TR("Comme la radio", "Same as the radio"), v, rp_click, (void *)(intptr_t)-1);
        click_item(rp_list, ICON_GLOBE, TR("Aucune : tout le réseau", "None: whole network"), *cur == '-' ? LV_SYMBOL_OK : "", rp_click, (void *)(intptr_t)-2);
    } else
        click_item(rp_list, ICON_GLOBE, TR("Aucune : tout le réseau", "None: whole network"), !*cur ? LV_SYMBOL_OK : "", rp_click, (void *)(intptr_t)-1);
    for(int i = 0; i < mc.nregions; i++) {
        mc_region_t *r = &mc.regions[i];
        char n[40], info[48] = "";
        snprintf(n, sizeof(n), "#%s", r->name);
        if(r->nrep) snprintf(info, sizeof(info), TR("%d relais", "%d repeater%s"), r->nrep, r->nrep > 1 ? "s" : "");
        if(r->heard && SCR_W < 480 && r->nrep) ;           /* small screen: the short form */
        else if(r->heard) snprintf(info + strlen(info), sizeof(info) - strlen(info), TR("%sentendue %lu×", "%sheard %lu×"), info[0] ? " · " : "", (unsigned long)r->heard);
        if(!info[0] && (r->src & MC_RG_RADIO)) strcpy(info, "radio");
        snprintf(v, sizeof(v), "%s%s", strcasecmp(r->name, cur) ? "" : LV_SYMBOL_OK "  ", info);
        click_item(rp_list, r->src & MC_RG_REPEATER ? ICON_TOWER : ICON_PIN, n, v, rp_click, (void *)(intptr_t)i);
    }
    click_item(rp_list, LV_SYMBOL_PLUS, TR("Nouvelle région…", "New region…"), "", rp_new, 0);
    if(mc.disc_active && !mc.disc_phase) snprintf(v, sizeof(v), "%s", TR("recherche…", "searching…"));
    else if(mc.disc_active) snprintf(v, sizeof(v), TR("en cours %d/%d", "running %d/%d"), mc.disc_done, mc.disc_total);
    else if(mc.disc_total) snprintf(v, sizeof(v), TR("%d réponse%s", "%d answer%s"), mc.disc_answers, mc.disc_answers > 1 ? "s" : "");
    else v[0] = 0;
    click_item(rp_list, ICON_COMPASS, TR("Découvrir les régions", "Discover regions"), v, rp_discover, 0);
    if(rp_chan >= 0) {
        ui_list_note(rp_list, TR("Canal", "Channel"));
        int nm = 0;
        mc_conv_t c = { 0, (uint8_t)rp_chan, { 0 } };
        for(int i = 0; i < mc.nmsgs; i++) if(mc_conv_eq(&mc_msg_at(i)->conv, &c)) nm++;
        snprintf(v, sizeof(v), "%d", nm);
        ui_list_item(rp_list, ICON_COMMENTS, TR("Messages gardés", "Messages kept"), v);
        if(rp_chan > 0) click_item(rp_list, LV_SYMBOL_TRASH, TR("Quitter ce canal", "Leave this channel"), "", rp_leave, 0);
        ui_list_note(rp_list, TR("Vos messages dans ce canal partent avec cette région : seuls les répéteurs qui la "
                                 "connaissent les relaient. Les messages reçus affichent la leur (« région inconnue » "
                                 "si elle n'est pas dans la liste).",
                                 "Your messages in this channel go out with this region: only the repeaters that "
                                 "know it pass them on. Received messages show theirs (\"unknown region\" "
                                 "when it is not in the list)."));
    } else
        ui_list_note(rp_list, TR("Avec une région, vos messages en flood (canaux, annonces, privés sans chemin) ne sont "
                                 "répétés que par les répéteurs de cette région. Réglage enregistré dans la radio. "
                                 "« Découvrir » demande leurs régions aux relais joignables en direct (chemin connu ou "
                                 "annonce récente, 12 au plus) ; la liste est gardée dans la mémoire du TomTom.",
                                 "With a region, your flood messages (channels, adverts, private messages without a path) "
                                 "are only repeated by the repeaters of that region. Saved in the radio. "
                                 "\"Discover\" asks the repeaters reachable directly (known path or recent advert, "
                                 "12 at most) for their regions; the list is kept in the TomTom's memory."));
    lv_obj_update_layout(rp_list);
    lv_obj_scroll_to_y(rp_list, y, LV_ANIM_OFF);
}

/* end of a discovery: what it found */
static void disc_watch(void)
{
    static int was;
    if(mc.disc_active) { was = 1; return; }
    if(!was) return;
    was = 0;
    int nr = 0;
    for(int i = 0; i < mc.nregions; i++) if(mc.regions[i].nrep) nr++;
    char b[96];
    if(!mc.disc_total) snprintf(b, sizeof(b), TR(ICON_COMPASS "  Aucun des %d relais n'est joignable en direct (chemin ou annonce récente)",
                                         ICON_COMPASS "  None of the %d repeaters can be reached directly (path or recent advert)"), mc.disc_reps);
    else if(mc.disc_answers) snprintf(b, sizeof(b), TR(ICON_COMPASS "  %d relais sur %d ont répondu : %d région%s",
                                                                 ICON_COMPASS "  %d of %d repeaters answered: %d region%s"),
                                      mc.disc_answers, mc.disc_total, nr, nr > 1 ? "s" : "");
    else snprintf(b, sizeof(b), TR(ICON_COMPASS "  Aucune réponse des %d relais interrogés (hors de portée, ou firmware trop ancien)",
                                    ICON_COMPASS "  No answer from the %d repeaters asked (out of range, or firmware too old)"), mc.disc_total);
    toast(b);
}

static void rp_tick(void)
{
    disc_watch();
    if(rp_list && rp_gen != mc.gen && tt_ms() - rp_at > 700 && !lv_obj_is_scrolling(rp_list) && !rp_leave_armed) rp_build();
}
static void rp_deleted(lv_event_t *e) { (void)e; rp_list = 0; }

static char rp_title[48];
static void open_region_page(int chan)
{
    rp_chan = chan;
    if(chan < 0) snprintf(rp_title, sizeof(rp_title), "%s", TR("Région de la radio", "Radio region"));
    else snprintf(rp_title, sizeof(rp_title), "%s", mc.channels[chan].name);
    lv_obj_t *p = ui_push_page(rp_title, rp_tick);
    lv_obj_add_event_cb(p, rp_deleted, LV_EVENT_DELETE, 0);
    rp_list = ui_list(p);
    lv_obj_set_user_data(rp_list, 0);
    rp_build();
}

static void open_chan_page(int chan) { if(chan >= 0 && chan < MC_MAX_CHANNELS && mc.channels[chan].used) open_region_page(chan); }

static void open_regions(lv_event_t *e)
{
    (void)e;
    if(!mc.region_ok) { toast(mc.connected ? TR("Firmware de la radio sans régions", "The radio firmware has no regions") : TR(TR("Radio non connectée", "Radio not connected"), "Radio not connected")); return; }
    open_region_page(-1);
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
    r_name = click_item(l, ICON_USER, TR("Nom", "Name"), "", r_name_cb, 0);
    ui_list_note(l, TR("Annonces et portée", "Adverts and range"));
    click_item(l, ICON_TOWER, TR("Annonce à tout le réseau", "Advert to the whole network"), "", r_adv_cb, (void *)1);
    click_item(l, LV_SYMBOL_WIFI, TR("Annonce aux voisins (0 saut)", "Advert to neighbours (0 hop)"), "", r_adv_cb, (void *)0);
    r_region = click_item(l, ICON_PIN, TR("Région", "Region"), "", open_regions, 0);
    ui_list_switch(l, ICON_PIN, TR("Position GPS dans les annonces", "GPS position in adverts"), settings.mesh_gps, r_gps_cb);
    ui_list_note(l, "Radio");
    lv_obj_t *v;
    lv_obj_t *sl = ui_list_slider(l, LV_SYMBOL_CHARGE, TR("Puissance d'émission", "Transmit power"), -9, mc.max_tx ? mc.max_tx : 22,
                                  mc.tx_power, r_pow_cb, &v);
    lv_label_set_text_fmt(v, "%d dBm", mc.tx_power);
    lv_obj_add_event_cb(sl, r_pow_rel, LV_EVENT_RELEASED, 0);
    r_freq = ui_list_item(l, ICON_NETWORK, TR("Fréquence", "Frequency"), "");
    r_mod = ui_list_item(l, ICON_SLIDERS, TR("Modulation", "Modulation"), "");
    ui_list_note(l, TR("Bluetooth de la radio", "Radio Bluetooth"));
    r_pin = ui_list_item(l, LV_SYMBOL_BLUETOOTH, TR("Code PIN", "PIN code"), "");
    click_item(l, LV_SYMBOL_REFRESH, TR("Nouveau code PIN", "New PIN code"), "", r_pin_cb, 0);
    r_ble = ui_list_item(l, LV_SYMBOL_BLUETOOTH, TR("État", "State"), "—");
    ui_list_switch(l, ICON_MOON, TR("Coupé en veille profonde", "Off in deep sleep"), settings.mesh_ble_sleep, r_ble_sleep_cb);
    ui_list_note(l, TR("Messages", "Messages"));
    ui_list_switch(l, LV_SYMBOL_BELL, TR("Son : privés et réponses", "Sound: private messages and replies"), settings.mesh_sound, r_sound_cb);
    click_item(l, LV_SYMBOL_LOOP, TR("Resynchroniser contacts et canaux", "Resync contacts and channels"), "", r_sync_cb, 0);
    ui_list_note(l, TR("Appareil", "Device"));
    r_model = ui_list_item(l, ICON_CHIP, TR("Modèle", "Model"), "");
    r_fw = ui_list_item(l, ICON_INFO, TR("Firmware", "Firmware"), "");
    r_bat = ui_list_item(l, LV_SYMBOL_BATTERY_FULL, TR("Batterie radio", "Radio battery"), "—");
    r_clock = ui_list_item(l, ICON_CLOCK, TR("Horloge radio", "Radio clock"), "—");
    r_stat = ui_list_item(l, ICON_CHART, TR("Trames", "Frames"), "");
    click_item(l, LV_SYMBOL_POWER, TR("Redémarrer la radio", "Restart the radio"), "", r_reboot_cb, 0);
    ui_list_note(l, TR("Compagnon MeshCore sur " MC_DEV " (115200 bauds). Le Bluetooth de la radio peut rester actif, "
                       "mais un seul appareil doit relever les messages.",
                       "MeshCore companion on " MC_DEV " (115200 baud). The radio's Bluetooth can stay on, "
                       "but only one device should fetch the messages."));
    r_tick();
}


/* ---------------------------------------------------------------- telemetry page */

/* Cayenne LPP types sent by MeshCore (CayenneLPP library): size, divisor, signed */
typedef struct { uint8_t type, size; uint16_t div; uint8_t sign; const char *fr, *en, *unit; } lpp_type_t;
static const lpp_type_t lpp_types[] = {
    {   0, 1,    1, 0, "Entrée numérique",  "Digital input",  "" },
    {   1, 1,    1, 0, "Sortie numérique",  "Digital output", "" },
    {   2, 2,  100, 1, "Entrée analogique", "Analog input",   "" },
    {   3, 2,  100, 1, "Sortie analogique", "Analog output",  "" },
    { 100, 4,    1, 0, "Capteur",           "Sensor",         "" },
    { 101, 2,    1, 0, "Luminosité",        "Illuminance",    " lx" },
    { 102, 1,    1, 0, "Présence",          "Presence",       "" },
    { 103, 2,   10, 1, "Température",       "Temperature",    " °C" },
    { 104, 1,    2, 0, "Humidité",          "Humidity",       " %" },
    { 113, 6, 1000, 1, "Accéléromètre",     "Accelerometer",  " g" },
    { 115, 2,   10, 0, "Pression",          "Pressure",       " hPa" },
    { 116, 2,  100, 0, "Tension",           "Voltage",        " V" },
    { 117, 2, 1000, 0, "Courant",           "Current",        " A" },
    { 118, 4,    1, 0, "Fréquence",         "Frequency",      " Hz" },
    { 120, 1,    1, 0, "Pourcentage",       "Percentage",     " %" },
    { 121, 2,    1, 1, "Altitude",          "Altitude",       " m" },
    { 125, 2,    1, 0, "Concentration",     "Concentration",  " ppm" },
    { 128, 2,    1, 0, "Puissance",         "Power",          " W" },
    { 130, 4, 1000, 0, "Distance",          "Distance",       " m" },
    { 131, 4, 1000, 0, "Énergie",           "Energy",         " kWh" },
    { 132, 2,    1, 0, "Direction",         "Direction",      "°" },
    { 133, 4,    1, 0, "Horloge",           "Clock",          "" },
    { 134, 6,  100, 1, "Gyroscope",         "Gyroscope",      " °/s" },
    { 135, 3,    1, 0, "Couleur",           "Colour",         "" },
    { 136, 9,    1, 1, "Position",          "Position",       "" },
    { 142, 1,    1, 0, "Interrupteur",      "Switch",         "" },
};

static long lpp_int(const uint8_t *p, int n, int sign)
{
    unsigned long v = 0;
    for(int i = 0; i < n; i++) v = v << 8 | p[i];
    if(sign && n < 4 && (v & (1ul << (n * 8 - 1)))) v |= ~0ul << (n * 8);
    return (long)v;
}

/* v / div with the decimals of div, decimal comma in French */
static int fmt_fixed(char *d, int n, long v, int div)
{
    int dec = div >= 1000 ? 3 : div >= 100 ? 2 : div >= 10 ? 1 : 0;
    if(div == 2) { v *= 5; div = 10; dec = 1; }           /* humidity: 0.5 % steps */
    if(!dec) return snprintf(d, n, "%ld", v);
    long a = v < 0 ? -v : v;
    return snprintf(d, n, "%s%ld%s%0*ld", v < 0 ? "-" : "", a / div, LANG_IS_FR ? "," : ".", dec, a % div);
}

static void fmt_duration(char *d, int n, uint32_t s)
{
    if(s >= 86400) snprintf(d, n, TR("%lu j %lu h", "%lu d %lu h"), (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
    else if(s >= 3600) snprintf(d, n, "%lu h %02lu min", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
    else snprintf(d, n, "%lu min %02lu s", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static lv_obj_t *tl_list;
static uint32_t tl_gen;
static char tl_title[48];
static uint8_t tl_key[32];

static void tl_refresh_cb(lv_event_t *e) { (void)e; mc_tele_request(tl_key, 0); }
static void tl_pw_done(const char *t) { mc_tele_request(tl_key, t); }
static void tl_pw_cb(lv_event_t *e)
{
    (void)e;
    edit_text(TR("Mot de passe", "Password"), "", 15, TR("Mot de passe invité ou administrateur de l'appareil. Gardé dans la mémoire du TomTom.",
              "The device's guest or admin password. Kept in the TomTom's memory."), tl_pw_done);
}

static void tl_lpp_rows(lv_obj_t *l, const uint8_t *p, int n)
{
    char b[64], name[48];
    int i = 0, rows = 0;
    while(i + 2 <= n) {
        uint8_t ch = p[i], ty = p[i + 1];
        const lpp_type_t *t = 0;
        for(unsigned k = 0; k < sizeof(lpp_types) / sizeof(lpp_types[0]); k++) if(lpp_types[k].type == ty) t = &lpp_types[k];
        if(!t || i + 2 + t->size > n) break;               /* unknown type: the rest cannot be read */
        const uint8_t *v = p + i + 2;
        if(ty == 136) {                                    /* lat, lon 1e-4 degree, alt 0.01 m (3 bytes each) */
            long la = lpp_int(v, 3, 1), lo = lpp_int(v + 3, 3, 1);
            long a1 = la < 0 ? -la : la, a2 = lo < 0 ? -lo : lo;
            snprintf(b, sizeof(b), "%s%ld%s%04ld, %s%ld%s%04ld", la < 0 ? "-" : "", a1 / 10000, LANG_IS_FR ? "," : ".", a1 % 10000,
                     lo < 0 ? "-" : "", a2 / 10000, LANG_IS_FR ? "," : ".", a2 % 10000);
        } else if(ty == 113 || ty == 134) {                /* three axes */
            int k = 0;
            for(int a = 0; a < 3; a++) {
                if(a) k += snprintf(b + k, sizeof(b) - k, " · ");
                k += fmt_fixed(b + k, sizeof(b) - k, lpp_int(v + 2 * a, 2, 1), t->div);
            }
            snprintf(b + k, sizeof(b) - k, "%s", t->unit);
        } else if(ty == 133) {
            fmt_time(b, sizeof(b), (uint32_t)lpp_int(v, 4, 0), 1);
        } else if(ty == 135) {
            snprintf(b, sizeof(b), "#%02x%02x%02x", v[0], v[1], v[2]);
        } else if(ty == 0 || ty == 1 || ty == 102 || ty == 142) {
            snprintf(b, sizeof(b), "%s", v[0] ? TR("oui", "on") : TR("non", "off"));
        } else {
            int k = fmt_fixed(b, sizeof(b), lpp_int(v, t->size, t->sign), t->div);
            snprintf(b + k, sizeof(b) - k, "%s", t->unit);
        }
        if(ch > 1) snprintf(name, sizeof(name), "%s (%d)", LANG_IS_FR ? t->fr : t->en, ch);   /* channel 1 = the device itself */
        else snprintf(name, sizeof(name), "%s", LANG_IS_FR ? t->fr : t->en);
        ui_list_item(l, ty == 103 ? ICON_SUN : ty == 116 || ty == 117 ? LV_SYMBOL_BATTERY_FULL : ty == 136 ? ICON_PIN : ICON_GAUGE, name, b);
        rows++;
        i += 2 + t->size;
    }
    if(!rows) ui_list_item(l, ICON_INFO, TR("Aucune mesure", "No reading"), "");
}

static void tl_build(void)
{
    const mc_tele_t *t = &mc.tele;
    lv_obj_t *l = tl_list;
    char b[48];
    lv_obj_clean(l);
    tl_gen = t->gen;
    const char *st = "";
    switch(t->state) {
    case MC_TL_LOGIN:  st = TR(ICON_HOURGLASS "  Connexion…", ICON_HOURGLASS "  Logging in…"); break;
    case MC_TL_STATUS: st = TR(ICON_HOURGLASS "  Demande de l'état…", ICON_HOURGLASS "  Asking for the status…"); break;
    case MC_TL_TELEM:  st = TR(ICON_HOURGLASS "  Demande des mesures…", ICON_HOURGLASS "  Asking for the readings…"); break;
    case MC_TL_FAILED: st = mc.connected ? TR("Pas de réponse", "No answer") : TR("Radio non connectée", "Radio not connected"); break;
    case MC_TL_DENIED: st = TR("Accès refusé", "Access denied"); break;
    case MC_TL_DONE: {
        char hm[16];
        fmt_time(hm, sizeof(hm), (uint32_t)tz_now_utc() - (tt_ms() - t->at) / 1000, 0);
        snprintf(b, sizeof(b), TR("reçue à %s", "received at %s"), hm);
        st = b; break;
    }
    }
    lv_obj_t *it = click_item(l, LV_SYMBOL_REFRESH, t->state == MC_TL_DONE ? TR("Actualiser", "Refresh") : TR("Interroger", "Query"),
                              st, tl_refresh_cb, 0);
    if(t->state == MC_TL_FAILED || t->state == MC_TL_DENIED)
        lv_obj_set_style_text_color(lv_obj_get_user_data(it), COL_BAD, 0);
    if(t->state == MC_TL_DENIED || t->state == MC_TL_FAILED)
        click_item(l, ICON_USER, TR("Mot de passe", "Password"), TR("saisir", "enter"), tl_pw_cb, 0);
    if(t->have_status) {
        const mc_status_t *s = &t->st;
        ui_list_note(l, TR("État", "Status"));
        fmt_fixed(b, sizeof(b), s->batt_mv / 10, 100);
        strcat(b, " V");
        ui_list_item(l, LV_SYMBOL_BATTERY_FULL, TR("Batterie", "Battery"), b);
        if(s->n >= 24) { fmt_duration(b, sizeof(b), s->uptime_s); ui_list_item(l, ICON_CLOCK, TR("Allumé depuis", "Uptime"), b); }
        if(s->n >= 6) { snprintf(b, sizeof(b), "%d dBm", s->noise_floor); ui_list_item(l, LV_SYMBOL_WIFI, TR("Bruit de fond", "Noise floor"), b); }
        if(s->n >= 44) {
            int k = snprintf(b, sizeof(b), "%d dBm · SNR ", s->last_rssi);
            k += fmt_fixed(b + k, sizeof(b) - k, s->last_snr4 * 10 / 4, 10);
            snprintf(b + k, sizeof(b) - k, " dB");
            ui_list_item(l, LV_SYMBOL_WIFI, TR("Signal", "Signal"), b);
        } else if(s->n >= 8) { snprintf(b, sizeof(b), "%d dBm", s->last_rssi); ui_list_item(l, LV_SYMBOL_WIFI, TR("Signal", "Signal"), b); }
        if(s->n >= 16) {
            snprintf(b, sizeof(b), "%lu", (unsigned long)s->recv);
            ui_list_item(l, ICON_CHART, TR("Paquets reçus", "Packets in"), b);
            snprintf(b, sizeof(b), "%lu", (unsigned long)s->sent);
            ui_list_item(l, ICON_CHART, TR("Paquets émis", "Packets out"), b);
        }
        if(s->n >= 40) {
            snprintf(b, sizeof(b), TR("%lu reçus · %lu émis", "%lu in · %lu out"), (unsigned long)s->recv_flood, (unsigned long)s->sent_flood);
            ui_list_item(l, ICON_NETWORK, "Flood", b);
            snprintf(b, sizeof(b), TR("%lu reçus · %lu émis", "%lu in · %lu out"), (unsigned long)s->recv_direct, (unsigned long)s->sent_direct);
            ui_list_item(l, ICON_NETWORK, "Direct", b);
        }
        if(s->n >= 20) { fmt_duration(b, sizeof(b), s->air_tx_s); ui_list_item(l, ICON_TOWER, TR("Émission", "TX airtime"), b); }
        if(s->n >= 52) { fmt_duration(b, sizeof(b), s->air_rx_s); ui_list_item(l, ICON_TOWER, TR("Réception", "RX airtime"), b); }
        if(s->n >= 48) {
            snprintf(b, sizeof(b), TR("%u flood · %u direct", "%u flood · %u direct"), s->dup_flood, s->dup_direct);
            ui_list_item(l, LV_SYMBOL_COPY, TR("Doublons", "Duplicates"), b);
        }
        if(s->n >= 4) { snprintf(b, sizeof(b), "%u", s->tx_queue); ui_list_item(l, ICON_HOURGLASS, TR("File d'émission", "TX queue"), b); }
        if(s->n >= 56 && (s->recv_errors || s->err_events)) {
            snprintf(b, sizeof(b), "%lu · 0x%04x", (unsigned long)s->recv_errors, s->err_events);
            ui_list_item(l, LV_SYMBOL_WARNING, TR("Erreurs de réception", "Receive errors"), b);
        }
    }
    if(t->have_lpp) {
        ui_list_note(l, TR("Mesures", "Readings"));
        tl_lpp_rows(l, t->lpp, t->lpp_len);
    }
    if(t->state == MC_TL_DONE || t->state == MC_TL_FAILED || t->state == MC_TL_DENIED)
        ui_list_note(l, TR("Un répéteur répond en invité sans mot de passe (mesures de base : batterie, température). "
                           "Un capteur demande son mot de passe. Les requêtes suivent le chemin connu, sinon en flood.",
                           "A repeater answers a guest without a password (basic readings: battery, temperature). "
                           "A sensor asks for its password. Requests follow the known path, else flood."));
}

static void tl_tick(void) { if(tl_list && mc.tele.gen != tl_gen) tl_build(); }
static void tl_deleted(lv_event_t *e) { (void)e; tl_list = 0; mc_tele_cancel(); }

static void open_tele(mc_contact_t *ct)
{
    memcpy(tl_key, ct->key, 32);
    snprintf(tl_title, sizeof(tl_title), "%s", ct->name);
    lv_obj_t *p = ui_push_page(tl_title, tl_tick);
    lv_obj_add_event_cb(p, tl_deleted, LV_EVENT_DELETE, 0);
    tl_list = ui_list(p);
    if(memcmp(mc.tele.key, ct->key, 32) || mc.tele.state == MC_TL_IDLE) mc_tele_request(ct->key, 0);
    tl_build();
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


static uint32_t seen(const mc_contact_t *c) { return c->heard > c->last_advert ? c->heard : c->last_advert; }
static uint8_t has_msgs[MC_MAX_CONTACTS];           /* contacts: a private conversation exists */
static int direct(const mc_contact_t *c) { return c->path_len != 0xFF && (c->path_len & 63) == 0; }
static int contact_cmp(const void *a, const void *b)
{
    const mc_contact_t *p = *(mc_contact_t **)a, *q = *(mc_contact_t **)b;
    if(p->type == MC_T_CHAT) {                     /* with messages first */
        int hp = has_msgs[p - mc.contacts], hq = has_msgs[q - mc.contacts];
        if(hp != hq) return hq - hp;
    } else if(direct(p) != direct(q)) return direct(q) - direct(p);   /* repeaters: direct ones first */
    uint32_t x = seen(p), y = seen(q);
    return x < y ? 1 : x > y ? -1 : 0;
}

static void join_done(const char *t)
{
    char n[34];
    while(*t == ' ' || *t == '#') t++;
    snprintf(n, sizeof(n), "#%s", t);
    for(char *q = n; *q; q++) if(*q >= 'A' && *q <= 'Z') *q += 32;   /* hashtag channels are lower case */
    if(strlen(n) < 2) return;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    int i = mc_join_channel(n);
    char b[64];
    if(i < 0) snprintf(b, sizeof(b), "%s", TR("Plus de place pour un canal", "No room for another channel"));
    else snprintf(b, sizeof(b), TR(ICON_HASH "  Canal %s ajouté", ICON_HASH "  Channel %s added"), n);
    toast(b);
}

static void join_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    edit_text(TR(TR("Rejoindre un canal", "Join a channel"), "Join a channel"), "#", 31,
              TR("Canal public par mot-clé : #landes, #test… La clé vient du nom, "
                 "comme dans l'appli MeshCore. Les canaux privés s'ajoutent depuis le téléphone.",
                 "Public hashtag channel: #london, #test… The key comes from the name, "
                 "as in the MeshCore app. Private channels are added from the phone."), join_done);
}

/* ---------------------------------------------------------------- quick search */
static char m_query[40];
static lv_obj_t *m_sbar, *m_sta, *m_skb;
static void list_rebuild(void);
static void m_layout(void);

/* lower case, accents off (é -> e, ç -> c...): "deb" finds "Débora" */
static void fold(char *d, int n, const char *s)
{
    static const char lat[] = "aaaaaaaceeeeiiiidnooooo/ouuuuyty";   /* U+00E0..U+00FF */
    int k = 0;
    for(const uint8_t *p = (const uint8_t *)s; *p && k < n - 1; p++) {
        uint8_t c = *p;
        if(c == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {   /* Latin-1 letters, both cases */
            int v = (p[1] & 0x3F) | 0x40;              /* 0xC0..0xFF -> 0x40..0x7F */
            v = (v & 0x1F);                            /* index in the lower-case block */
            d[k++] = lat[v];
            p++;
        } else d[k++] = c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    d[k] = 0;
}

static int name_match(const char *name)
{
    if(!m_query[0]) return 1;
    const char *q = m_query;
    while(*q == '#' || *q == ' ') q++;
    if(!*q) return 1;
    char fn[80], fq[48];
    fold(fn, sizeof(fn), name);
    fold(fq, sizeof(fq), q);
    return strstr(fn, fq) != 0;
}

static void s_kb_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_add_flag(m_skb, LV_OBJ_FLAG_HIDDEN);   /* the filter stays */
    m_layout();
}

static void s_ta_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if(c == LV_EVENT_CLICKED || c == LV_EVENT_FOCUSED) { lv_obj_remove_flag(m_skb, LV_OBJ_FLAG_HIDDEN); m_layout(); }
    else if(c == LV_EVENT_VALUE_CHANGED) {
        const char *t = lv_textarea_get_text(m_sta);
        if(strcmp(t, m_query)) {
            snprintf(m_query, sizeof(m_query), "%s", t);
            lv_obj_scroll_to_y(m_list, 0, LV_ANIM_OFF);
            list_rebuild();
        }
    }
}

static void search_close(lv_event_t *e)
{
    (void)e;
    m_query[0] = 0;
    lv_textarea_set_text(m_sta, "");
    lv_obj_add_flag(m_sbar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(m_skb, LV_OBJ_FLAG_HIDDEN);
    m_layout();
    list_rebuild();
}

static void search_open(lv_event_t *e)
{
    (void)e;
    lv_obj_remove_flag(m_sbar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(m_skb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_state(m_sta, LV_STATE_FOCUSED);
    m_layout();
}

/* first row of a list: the search entry, or what is searched */
static void search_row(void)
{
    if(!lv_obj_has_flag(m_sbar, LV_OBJ_FLAG_HIDDEN)) return;
    lv_obj_t *r = ui_plain(m_list);
    lv_obj_set_size(r, LV_PCT(100), 40);
    lv_obj_t *p = ui_plain(r);
    lv_obj_set_size(p, SCR_W - 20, 30);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(p, COL_PANEL2, LV_STATE_PRESSED);
    lv_obj_set_style_radius(p, 15, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p, search_open, LV_EVENT_CLICKED, 0);
    lv_obj_t *l = ui_label(p, &tt_font_14, COL_DIM, TR(ICON_SEARCH "  Rechercher", ICON_SEARCH "  Search"));
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
}

static void no_match(void)
{
    char b[64];
    snprintf(b, sizeof(b), TR("Rien pour « %s »", "Nothing for \"%s\""), m_query);
    ui_list_note(m_list, b);
}

/* ---------------------------------------------------------------- order of the lists */
static const char *sort_name(const char *n) { while(*n == '#') n++; return n; }

static int conv_group(const conv_row_t *r)   /* Public, unread, not empty, empty */
{
    if(!r->c.is_dm && r->c.chan == 0) return 0;
    if(r->unread) return 1;
    return r->last >= 0 ? 2 : 3;
}

static int conv_sort(const void *a, const void *b)
{
    const conv_row_t *x = a, *y = b;
    int gx = conv_group(x), gy = conv_group(y);
    if(gx != gy) return gx - gy;
    return strcasecmp(sort_name(mc_conv_name(&x->c)), sort_name(mc_conv_name(&y->c)));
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
        mc_contact_t *ct = convs[i].c.is_dm ? mc_contact_by_prefix(convs[i].c.key) : 0;
        convs[i].unread = convs[i].c.is_dm ? (ct ? ct->unread : 0) : mc.channels[convs[i].c.chan].unread;
    }
    qsort(convs, n, sizeof(convs[0]), conv_sort);
    if(n) search_row();
    if(!n) {
        if(mc.connected) {
            empty_note(m_list, ICON_COMMENTS, TR("Aucun canal", "No channel"), TR("Rejoignez un canal #mot-clé ci-dessous, ou depuis l'appli du téléphone.",
                                                                       "Join a #hashtag channel below, or from the phone app."));
            click_item(m_list, LV_SYMBOL_PLUS, TR("Rejoindre un canal", "Join a channel"), "", join_cb, 0);
        }
        else empty_note(m_list, ICON_TOWER, TR("Radio MeshCore non détectée", "No MeshCore radio found"),
                        TR("Compagnon attendu sur " MC_DEV " à 115200 bauds (firmware companion_radio_serial).",
                           "Companion expected on " MC_DEV " at 115200 baud (companion_radio_serial firmware)."));
        return;
    }
    int shown = 0;
    for(int i = 0; i < n && shown < MAX_ROWS; i++) {
        conv_row_t *r = &convs[i];
        if(!name_match(mc_conv_name(&r->c))) continue;
        shown++;
        const mc_msg_t *m = r->last >= 0 ? mc_msg_at(r->last) : 0;
        char sub[MC_TEXT_MAX + 40], tm[16] = "";
        if(m) {
            if(m->out) snprintf(sub, sizeof(sub), TR("Vous : %s", "You: %s"), m->text);
            else if(!m->conv.is_dm && m->from[0]) snprintf(sub, sizeof(sub), TR("%s : %s", "%s: %s"), m->from, m->text);
            else snprintf(sub, sizeof(sub), "%s", m->text);
            fmt_time(tm, sizeof(tm), m->ts, 1);
        } else strcpy(sub, TR("Aucun message", "No message"));
        const char *name = mc_conv_name(&r->c);
        uint16_t unread = r->unread;
        lv_obj_t *rw;
        if(r->c.is_dm) {
            char ini[8]; initial(ini, name);
            rw = row(m_list, ini, &tt_font_14, name_color(name), name, sub, tm, unread);
        } else
            rw = row(m_list, r->c.chan == 0 ? ICON_GLOBE : ICON_HASH, &tt_font_14,
                     r->c.chan == 0 ? 0x238636 : name_color(name), name, sub, tm, unread);
        lv_obj_add_event_cb(rw, conv_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if(!shown) no_match();
    if(mc.connected && !m_query[0]) click_item(m_list, LV_SYMBOL_PLUS, TR("Rejoindre un canal #…", "Join a #channel…"), "", join_cb, 0);
}

static void nb_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    if(mc.nb_active) { toast(TR("Écoute des relais en cours…", "Already listening for repeaters…")); return; }
    mc_discover_neighbours();
    toast(TR(LV_SYMBOL_WIFI "  Appel aux relais à portée (sans flood)…", LV_SYMBOL_WIFI "  Calling repeaters in range (no flood)…"));
}

static void build_contacts(int repeaters)
{
    int n = 0, total = 0;
    memset(has_msgs, 0, sizeof(has_msgs));
    if(!repeaters)
        for(int i = 0; i < mc.nmsgs; i++) {
            const mc_msg_t *m = mc_msg_at(i);
            if(!m->conv.is_dm) continue;
            mc_contact_t *c = mc_contact_by_prefix(m->conv.key);
            if(c) has_msgs[c - mc.contacts] = 1;
        }
    for(int i = 0; i < mc.ncontacts; i++) {
        int t = mc.contacts[i].type;
        if(repeaters ? t == MC_T_CHAT : t != MC_T_CHAT) continue;
        total++;
        if(name_match(mc.contacts[i].name)) sorted[n++] = &mc.contacts[i];
    }
    qsort(sorted, n, sizeof(sorted[0]), contact_cmp);
    if(total) search_row();
    if(repeaters && !m_query[0]) {
        char v[32] = "";
        if(mc.nb_active) snprintf(v, sizeof(v), TR("écoute… %d", "listening… %d"), mc.nb_found);
        else if(mc.nb_found) snprintf(v, sizeof(v), TR("%d trouvé%s%s", "%d found%s%s"), mc.nb_found, LANG_IS_FR && mc.nb_found > 1 ? "s" : "",
                                      mc.nb_new ? TR(" (nouveaux ajoutés)", " (new ones added)") : "");
        else v[0] = 0;
        click_item(m_list, LV_SYMBOL_WIFI, TR("Relais à portée", "Repeaters in range"), v, nb_cb, 0);
    }
    if(total && !n) { no_match(); return; }
    if(!n) {
        empty_note(m_list, repeaters ? ICON_TOWER : ICON_USERS,
                   repeaters ? TR("Aucun répéteur connu", "No known repeater") : TR("Aucun contact", "No contact"),
                   mc.connected ? TR("Ils apparaissent quand leurs annonces sont reçues.", "They show up when their adverts are received.")
                                : TR("Radio non connectée.", "Radio not connected."));
        return;
    }
    for(int i = 0; i < n && i < MAX_ROWS; i++) {
        mc_contact_t *c = sorted[i];
        char sub[80], ago[32];
        fmt_ago(ago, sizeof(ago), seen(c));
        char nb[24] = "";
        if(c->nb_at && tz_now_utc() - c->nb_at < 3600) snprintf(nb, sizeof(nb), TR("à portée, SNR %d · ", "in range, SNR %d · "), c->nb_snr4 / 4);
        snprintf(sub, sizeof(sub), "%s%s%s%s%s", nb, repeaters && !nb[0] ? type_name(c->type) : "", repeaters && !nb[0] ? " · " : "",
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
        char b[48]; snprintf(b, sizeof(b), TR("… et %d autres", "… and %d more"), n - MAX_ROWS);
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
    if(unread) snprintf(b, sizeof(b), ICON_COMMENTS "  %s%d", big ? TR("Discussions ", "Chats ") : "", unread);
    else snprintf(b, sizeof(b), ICON_COMMENTS "%s", big ? TR("  Discussions", "  Chats") : "");
    lv_label_set_text(m_tab_lbl[0], b);
    snprintf(b, sizeof(b), ICON_USER "  %s%d", big ? "Contacts " : "", nct);
    lv_label_set_text(m_tab_lbl[1], b);
    snprintf(b, sizeof(b), ICON_TOWER "  %s%d", big ? TR("Relais ", "Relays ") : "", nrp);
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
    lv_label_set_text(m_name, mc.connected ? (mc.name[0] ? mc.name : TR("Radio MeshCore", "MeshCore radio")) : TR(TR("Radio non connectée", "Radio not connected"), "Radio not connected"));
    char b[96];
    if(mc.connected && mc.freq_khz) {
        int bw = mc.bw_hz / 100;              /* tenths of kHz */
        snprintf(b, sizeof(b), TR("%lu,%03lu MHz · SF%d · %d,%d kHz", "%lu.%03lu MHz · SF%d · %d.%d kHz"), (unsigned long)(mc.freq_khz / 1000),
                 (unsigned long)(mc.freq_khz % 1000), mc.sf, bw / 10, bw % 10);
        if(mc.batt_mv > 0) {
            char v[24]; snprintf(v, sizeof(v), TR(" · %d,%02d V", " · %d.%02d V"), mc.batt_mv / 1000, mc.batt_mv % 1000 / 10);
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
    if(t == TAB_RADIO && !lv_obj_has_flag(m_sbar, LV_OBJ_FLAG_HIDDEN)) search_close(0);
    lv_obj_scroll_to_y(m_list, 0, LV_ANIM_OFF);
    tabs_update();
    list_rebuild();
}

static void advert_cb(lv_event_t *e)
{
    (void)e;
    if(!mc.connected) { toast(TR("Radio non connectée", "Radio not connected")); return; }
    mc_send_advert(1);
    toast(TR(ICON_TOWER "  Annonce envoyée", ICON_TOWER "  Advert sent"));
}

/* the radio's queue being read: a pill at the bottom of the page, the count in the status bar */
static lv_obj_t *m_sync;
int mesh_syncing(void)
{
    if(!mc.syncing) return 0;
    if(mc.sync_n < 2 && tt_ms() - mc.sync_since < 1500) return 0;   /* a single message: no flicker */
    return mc.sync_n ? mc.sync_n : 1;
}

void mesh_sync_done(int n, int notable)
{
    char b[96];
    if(notable) snprintf(b, sizeof(b), TR(LV_SYMBOL_REFRESH "  %d messages reçus, dont %d pour vous", LV_SYMBOL_REFRESH "  %d messages received, %d for you"), n + 1, notable);
    else snprintf(b, sizeof(b), TR(LV_SYMBOL_REFRESH "  %d messages reçus pendant l'absence", LV_SYMBOL_REFRESH "  %d messages received while away"), n + 1);
    toast(b);
    if(notable && settings.mesh_sound) audio_cmd(ACMD_CHIME, 0);
}

static void sync_update(void)
{
    if(!m_sync) return;
    int n = mesh_syncing();
    if(!n) { lv_obj_add_flag(m_sync, LV_OBJ_FLAG_HIDDEN); return; }
    char b[64];
    snprintf(b, sizeof(b), SCR_W >= 480 ? TR(LV_SYMBOL_REFRESH "  Synchronisation des messages… %d", LV_SYMBOL_REFRESH "  Syncing messages… %d")
                                     : TR(LV_SYMBOL_REFRESH "  Synchro… %d", LV_SYMBOL_REFRESH "  Sync… %d"), n);
    lv_label_set_text(lv_obj_get_child(m_sync, 0), b);
    lv_obj_remove_flag(m_sync, LV_OBJ_FLAG_HIDDEN);
}

static void m_layout(void)
{
    int sb = !lv_obj_has_flag(m_sbar, LV_OBJ_FLAG_HIDDEN) ? 42 : 0;
    int kb = !lv_obj_has_flag(m_skb, LV_OBJ_FLAG_HIDDEN) ? lv_obj_get_height(m_skb) : 0;
    lv_obj_set_pos(m_list, 0, TABS_H + sb);
    lv_obj_set_height(m_list, LIST_H - sb - kb);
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

    /* quick search: a bar under the tabs, its keyboard at the bottom */
    m_sbar = ui_plain(page);
    lv_obj_set_size(m_sbar, SCR_W, 42);
    lv_obj_set_pos(m_sbar, 0, TABS_H);
    lv_obj_set_style_bg_color(m_sbar, COL_BAR, 0);
    lv_obj_set_style_bg_opa(m_sbar, LV_OPA_COVER, 0);
    m_sta = lv_textarea_create(m_sbar);
    lv_textarea_set_one_line(m_sta, 1);
    lv_textarea_set_max_length(m_sta, sizeof(m_query) - 1);
    lv_textarea_set_placeholder_text(m_sta, TR("Nom à chercher…", "Name to search…"));
    lv_obj_set_size(m_sta, SCR_W - 60, 32);
    lv_obj_align(m_sta, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_text_font(m_sta, &tt_font_14, 0);
    lv_obj_set_style_radius(m_sta, 16, 0);
    lv_obj_set_style_bg_color(m_sta, COL_PANEL, 0);
    lv_obj_set_style_border_width(m_sta, 0, 0);
    lv_obj_set_style_pad_ver(m_sta, 6, 0);
    lv_obj_set_style_pad_hor(m_sta, 14, 0);
    lv_obj_add_event_cb(m_sta, s_ta_cb, LV_EVENT_ALL, 0);
    lv_obj_t *x = circle(m_sbar, 32, 0);
    lv_obj_set_style_bg_color(x, COL_PANEL2, 0);
    lv_obj_add_flag(x, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(x, 6);
    lv_obj_align(x, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_center(ui_label(x, &tt_font_14, lv_color_white(), LV_SYMBOL_CLOSE));
    lv_obj_add_event_cb(x, search_close, LV_EVENT_CLICKED, 0);
    lv_obj_add_flag(m_sbar, LV_OBJ_FLAG_HIDDEN);
    m_skb = make_keyboard(page, m_sta);
    lv_obj_add_event_cb(m_skb, s_kb_cb, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(m_skb, s_kb_cb, LV_EVENT_CANCEL, 0);
    lv_obj_add_flag(m_skb, LV_OBJ_FLAG_HIDDEN);

    m_sync = ui_plain(page);
    lv_obj_set_size(m_sync, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_bg_color(m_sync, COL_ACCENT, 0);
    lv_obj_set_style_bg_opa(m_sync, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(m_sync, 15, 0);
    lv_obj_set_style_pad_hor(m_sync, 14, 0);
    lv_obj_set_style_shadow_width(m_sync, 12, 0);
    lv_obj_set_style_shadow_opa(m_sync, LV_OPA_50, 0);
    lv_obj_center(ui_label(m_sync, &tt_font_14, lv_color_white(), ""));
    lv_obj_align(m_sync, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_add_flag(m_sync, LV_OBJ_FLAG_HIDDEN);
}

static void mesh_tick(void)
{
    disc_watch();
    head_update();
    sync_update();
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
    if(mc.syncing && tt_ms() - m_built_at < 1500) return;          /* a sync changes it all the time */
    if(lv_obj_is_scrolling(m_list)) return;
    list_rebuild();
}

static void mesh_show(void) { mc_hist_check(); m_gen = ~0u; mesh_tick(); }

const app_t app_mesh = { ICON_COMMENTS, "MeshCore", "MeshCore", 0x7c3aed, mesh_build, mesh_tick, mesh_show };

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

static void sim_live_timer(lv_timer_t *t)          /* with tools/fake_radio.py: once connected */
{
    int v = (intptr_t)lv_timer_get_user_data(t);
    if(!mc.connected || !mc.channels[0].used || !mc.region_ok) return;
    lv_timer_delete(t);
    if(v == 36) { open_regions(0); rp_discover(0); }
    if(v == 40) { m_tab = TAB_REPEATERS; tabs_update(); list_rebuild(); nb_cb(0); }
    if(v >= 47 && v <= 49) {                           /* telemetry: repeater (guest), sensor (refused), sensor + password */
        for(int i = 0; i < mc.ncontacts; i++) {
            mc_contact_t *c = &mc.contacts[i];
            if(c->type != (v == 47 ? MC_T_REPEATER : MC_T_SENSOR)) continue;
            if(v == 49) mc_tele_request(c->key, "jardin");
            open_tele(c);
            break;
        }
    }
    if(v == 50) {                                      /* deep sleep and wake-up with the Bluetooth setting */
        settings.mesh_ble_sleep = 1;
        mc_suspend();
        mc_resume();
        m_tab = TAB_RADIO; tabs_update(); list_rebuild();
    }
    if(v == 37) {
        join_done("Rando");
        mc_set_chan_region(1, "landes");
        mc_conv_t c = { 0, 1, { 0 } };
        open_chat(&c);
        lv_textarea_set_text(ch_ta, "Message dans la région #landes"); ch_do_send();
    }
}

/* simulator views: 16 discussions, 17 contacts, 18 repeaters, 19 chat, 20 chat + keyboard, 21 chat + send,
 * 22 emoji keyboard, 23 radio tab, 24 node, 25 private + retries, 26 regions, 27 accents (long press), 28 digits,
 * 29 quick messages, 30 channel with region, 31 channel page, 32 unread line, 33 sync, 34 older messages loaded */
void mesh_sim(int view)
{
    if(view == 42) {                                   /* reply: automatic capital after "@[name] " */
        mc_conv_t c = { 0, 0, { 0 } };
        open_chat(&c);
        lv_textarea_set_text(ch_ta, "@[Alice] ");
        kb_show(1);
        return;
    }
    if(view == 43 || view == 44) {                     /* telemetry of a repeater (44: scrolled down) */
        extern void mc_sim_tele(void);
        mc_sim_tele(); det_c = &mc.contacts[0]; open_tele(&mc.contacts[0]);
        if(view == 44) { lv_obj_update_layout(tl_list); lv_obj_scroll_to_y(tl_list, SCR_H - 40, LV_ANIM_OFF); }
        return;
    }
    if(view == 17 || view == 18) { m_tab = view - 16; tabs_update(); list_rebuild(); }
    if(view == 26) { open_regions(0); return; }
    if(view == 30) { mc_conv_t c = { 0, 1, { 0 } }; open_chat(&c); return; }        /* #landes: its region, received ones */
    if(view == 31) { open_chan_page(1); return; }
    if(view == 32) { mc_conv_t c = { 0, 2, { 0 } }; open_chat(&c); return; }        /* unread line */
    if(view == 33) { mc.syncing = 1; mc.sync_n = 37; mc.sync_since = 0; m_gen = ~0u; mesh_tick(); return; }
    if(view == 38) { search_open(0); lv_textarea_set_text(m_sta, "es"); return; }
    if(view == 39) {
        mc.contacts[1].nb_at = tz_now_utc() - 60; mc.contacts[1].nb_snr4 = 30; mc.contacts[1].path_len = 0;
        mc.nb_found = 1;
        m_tab = TAB_REPEATERS; tabs_update(); list_rebuild(); return;
    }
    if(view == 36 || view == 37 || view == 40 || (view >= 47 && view <= 50)) { lv_timer_create(sim_live_timer, 100, (void *)(intptr_t)view); return; }
    if(view == 35) {                                   /* first emoji of a page (was taken for its category key) */
        mc_conv_t c = { 0, 0, { 0 } };
        open_chat(&c); kb_show(1);
        kb_emo_page = 1; lv_keyboard_set_map(ch_kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[1], kb_ctrl_emoji);
        lv_keyboard_set_mode(ch_kb, LV_KEYBOARD_MODE_USER_1);
        for(int k = 0; k < 3; k++) { lv_buttonmatrix_set_selected_button(ch_kb, 0); lv_obj_send_event(ch_kb, LV_EVENT_VALUE_CHANGED, 0); }
        return;
    }
    if(view == 34) { mc_conv_t c = { 0, 2, { 0 } }; open_chat(&c); ch_load_older(); ch_load_older(); lv_obj_scroll_to_y(ch_msgs, 0, LV_ANIM_OFF); return; }
    if(view == 21) { lv_timer_create(sim_send_timer, 100, 0); return; }
    if(view == 23 || view == 45 || view == 46) {       /* radio tab; 45: its Bluetooth part, 46: its clock */
        m_tab = TAB_RADIO; tabs_update(); list_rebuild();
        if(view > 23) { lv_obj_update_layout(m_list); lv_obj_scroll_to_y(m_list, lv_obj_get_y(view == 45 ? r_ble : r_clock) - 80, LV_ANIM_OFF); }
        if(view == 46) { mc.rtime_ahead = 260; r_tick(); }
        return;
    }
    if(view == 25) { lv_timer_create(sim_dm_timer, 100, 0); return; }
    if(view == 24) { open_details(&mc.contacts[0]); return; }
    if(view >= 19) {
        mc_conv_t c = { 0, 0, { 0 } };
        open_chat(&c);
        if(view == 20) { lv_textarea_set_text(ch_ta, TR("On se retrouve à 18 h", "See you at 6 pm")); kb_show(1); }
        if(view == 22) { lv_textarea_set_text(ch_ta, TR("Allez les Bleus 🇫🇷🎉👏", "Come on England 🇬🇧🎉👏")); kb_show(1); kb_emo_page = 5; lv_keyboard_set_map(ch_kb, LV_KEYBOARD_MODE_USER_1, kb_emo_pages[5], kb_ctrl_emoji); lv_keyboard_set_mode(ch_kb, LV_KEYBOARD_MODE_USER_1); }
        if(view == 27) {                               /* long press on e: the accents */
            lv_textarea_set_text(ch_ta, TR("On se retrouve à la fête", "See you at the caf"));
            kb_show(1);
            strcpy(kb_last, "e");
            lv_point_t p = { SCR_W * 25 / 100, lv_obj_get_y(ch_kb) + 30 };
            kp_open(ch_kb, &p);
            kp_select(1);
        }
        if(view == 29) { kb_show(1); qk_open(ch_ta); }
        if(view == 28) { lv_textarea_set_text(ch_ta, TR("Rendez-vous à 18 h", "Meet at 6 pm")); kb_show(1); lv_keyboard_set_mode(ch_kb, LV_KEYBOARD_MODE_SPECIAL); }
    }
}
