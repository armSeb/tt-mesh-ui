/*
 * app_stories.c - two language models running on the TomTom itself.
 *
 * "Stories": 15 million weights, trained on TinyStories, makes up children's
 * stories (stories.dat, tools/llm/mkstories.py). "Assistant": 65 million
 * weights, answers questions, slowly and often wrongly (assistant.dat,
 * tools/llm/mkchat.py).
 *
 * The model runs in a process of its own, below the UI, started for one text and
 * killed when the page closes; the text comes back through shared memory. The
 * file is mapped, not copied: its pages are given back when memory runs short.
 */
#include "ui_common.h"
#include "emoji.h"
#include "llm/llm.h"
#include "tt_sys.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define TEXT_MAX 4096
#define TEMP_Q8  230                     /* temperature 0.9 */
#define TOPP_Q8  230                     /* top-p 0.9 */
#define NR_getppid 64
#define ANSWER_MAX 128                   /* tokens: about three minutes */
#define PENALTY_N  48                    /* the assistant repeats itself: its last tokens become less likely */

enum { ST_LOAD, ST_WAIT, ST_READ, ST_WRITE, ST_DONE, ST_NOFILE, ST_BAD };

typedef struct {
    volatile int state, load_pct;
    volatile int len;                    /* bytes of text ready */
    volatile int tokens, ms;             /* written so far, time spent (reading the opening not counted) */
    volatile int full;                   /* stopped by the length limit, not by the end of the story */
    volatile int go;                     /* assistant: the question is there */
    volatile int nread, toread;          /* its tokens read so far, their number */
    char question[256];
    char text[TEXT_MAX];
} shm_t;

static shm_t *shm;
static int pid = -1;
static int chat;                         /* the page on screen: 1 = assistant, 0 = stories */
static int pid_chat;                     /* what the process runs */

/* ----------------------------------------------------------- the process */

static const uint8_t *map_model(const char *name, int32_t *size)
{
    static const char *const dir[] = { APP_DIR "/", "/mnt/sdcard/" };
    for(int i = 0; i < 2; i++) {
        char path[64];
        strcat(strcpy(path, dir[i]), name);
        int fd = tt_open(path, TT_O_RDONLY);
        if(fd < 0) continue;
        *size = tt_lseek(fd, 0, 2);
        const uint8_t *m = *size > 0 ? tt_mmap(0, *size, TT_PROT_READ, TT_MAP_SHARED, fd, 0) : TT_MAP_FAILED;
        tt_close(fd);
        if(m != TT_MAP_FAILED) return m;
    }
    return 0;
}

static void add_text(shm_t *s, const char *p, int l)
{
    if(s->len + l >= TEXT_MAX) return;
    memcpy(s->text + s->len, p, l);
    __asm__ volatile("" ::: "memory");
    s->len += l;
}

static int load_model(shm_t *s, const char *name)
{
    int32_t size = 0;
    const uint8_t *m = map_model(name, &size);
    if(!m) { s->state = ST_NOFILE; return -1; }
    for(int32_t i = 0; i < size; i += 4096) {                /* read it now, to show the progress */
        (void)*(const volatile uint8_t *)(m + i);
        s->load_pct = (int)((int64_t)i * 100 / size);
    }
    if(llm_init(m, size)) { s->state = ST_BAD; return -1; }
    return 0;
}

static void check_parent(int parent)
{
    if(parent && TT_SYSCALL0(NR_getppid) != parent) tt_exit(0);       /* UI gone */
}

/* the model is loaded and its fixed first tokens read while the question is being typed */
static void run_chat(shm_t *s, uint32_t seed, int parent)
{
    static uint16_t t[512];
    if(load_model(s, "assistant.dat")) return;
    int npre, npost, n = 0, pos = 0;
    const int32_t *tpl = llm_template(&npre, &npost);
    if(!tpl) { s->state = ST_BAD; return; }
    llm_seed(seed);
    for(int i = 0; i < npre; i++) llm_forward(t[n++] = tpl[i], pos++, 0, 0);
    if(!s->go) s->state = ST_WAIT;
    while(!s->go) { check_parent(parent); tt_sleep_ms(50); }
    __asm__ volatile("" ::: "memory");
    int max = llm_ctx() - npre - npost - ANSWER_MAX;                   /* the end of a long question is cut */
    n += llm_encode(s->question, t + n, max);
    for(int i = 0; i < npost; i++) t[n++] = tpl[npre + i];
    s->toread = n - npre;
    s->state = ST_READ;
    for(; pos < n; pos++) {
        check_parent(parent);
        llm_forward(t[pos], pos, pos == n - 1, 0);
        s->nread = pos + 1 - npre;
    }
    s->state = ST_WRITE;
    uint32_t t0 = tt_ms();
    for(int k = 0; ; k++) {
        if(k) llm_penalty(t + n + (k > PENALTY_N ? k - PENALTY_N : 0), k > PENALTY_N ? PENALTY_N : k, 36);
        int tok = llm_sample(102, TOPP_Q8);                          /* temperature 0.4 */
        if(tok == llm_eos()) break;
        int l;
        const char *p = llm_piece(tok, &l);
        add_text(s, p, l);
        if(k) { s->tokens = k; s->ms = tt_ms() - t0; }
        if(k == ANSWER_MAX - 1 || pos >= llm_ctx()) { s->full = 1; break; }
        check_parent(parent);
        t[n + k] = tok;
        llm_forward(tok, pos++, 1, 0);
    }
    s->state = ST_DONE;
}

static void run_story(shm_t *s, const char *opening, uint32_t seed, int parent)
{
    if(load_model(s, "stories.dat")) return;
    uint16_t pr[64];
    int np = llm_encode(opening, pr, 64), tok = LLM_BOS, pos = 0;
    llm_seed(seed);
    s->state = ST_WRITE;
    uint32_t t0 = tt_ms();
    for(; pos < llm_ctx(); pos++) {
        check_parent(parent);
        llm_forward(tok, pos, pos >= np, 0);
        if(pos == np) t0 = tt_ms();                          /* the opening is read: the clock starts */
        tok = pos < np ? pr[pos] : llm_sample(TEMP_Q8, TOPP_Q8);
        if(tok <= LLM_EOS) break;
        int l;
        const char *p = llm_piece(tok, &l);
        add_text(s, p, l);
        if(pos > np) { s->tokens = pos - np; s->ms = tt_ms() - t0; }
    }
    s->full = pos >= llm_ctx();
    s->state = ST_DONE;
}

void stories_shutdown(void)              /* also before an umount: the model file is mapped */
{
    if(pid > 0) {
        tt_kill(pid, TT_SIGKILL);
        int st; tt_wait4(pid, &st, 0);
        pid = -1;
    }
}

/* opening = 0: the assistant, whose question comes later (chat_ask) */
static int story_start(const char *opening)
{
    stories_shutdown();
    if(!shm) {
        shm = tt_mmap(0, sizeof(shm_t), TT_PROT_READ | TT_PROT_WRITE, TT_MAP_SHARED | TT_MAP_ANON, -1, 0);
        if(shm == TT_MAP_FAILED) { shm = 0; return -1; }
    }
    memset(shm, 0, sizeof(*shm));
    uint32_t seed = tt_ms() * 2654435761u;
    extern int sim_mode;
    if(sim_mode) seed = 7;
    int me = tt_getpid(), p = tt_fork();
    if(p < 0) return -1;
    if(p == 0) {
        tt_setpriority(0, 0, 5);         /* below the UI, like the map renderer */
        if(opening) run_story(shm, opening, seed, me); else run_chat(shm, seed, me);
        tt_exit(0);
    }
    pid = p;
    pid_chat = !opening;
    return 0;
}

static int chat_ask(const char *question)
{
    int ready = pid > 0 && pid_chat && shm && !shm->go && tt_kill(pid, 0) == 0;   /* started while typing */
    if(!ready && story_start(0) < 0) return -1;
    snprintf(shm->question, sizeof(shm->question), "%s", question);
    __asm__ volatile("" ::: "memory");
    shm->go = 1;
    return 0;
}

static void mem_info(void)
{
    char b[400];
    int n = tt_read_file("/proc/meminfo", b, sizeof(b)), lines = 0;
    for(int i = 0; i < n; i++) if(b[i] == '\n' && ++lines == 5) b[i] = 0;
    if(n > 0) { tt_puts(b); tt_puts("\n"); }
}

/* --llm-bench ["opening" [seed]], --chat-bench ["question" [seed]]: a text on stderr and its speed, over telnet */
int stories_bench(int is_chat, const char *opening, int seed)
{
    static shm_t s;
    uint32_t t0 = tt_ms();
    mem_info();
    if(is_chat) {
        snprintf(s.question, sizeof(s.question), "%s", opening);
        s.go = 1;
        run_chat(&s, seed, 0);
    } else run_story(&s, opening, seed, 0);
    if(s.state != ST_DONE) { tt_puts("llm: no usable model file\n"); return 1; }
    tt_puts(s.text);
    char b[96];
    snprintf(b, sizeof(b), "\nllm: %d tokens in %d ms, %d ms per token, %u ms in all\n", s.tokens, s.ms,
             s.tokens ? s.ms / s.tokens : 0, (unsigned)(tt_ms() - t0));
    tt_puts(b);
    mem_info();
    return 0;
}

/* -------------------------------------------------------------- story page */

typedef struct { const char *icon, *fr, *en, *open; } theme_t;
static const theme_t themes[] = {
    { "\xF0\x9F\x90\x89", "Dragon", "Dragon", "Once upon a time, there was a little dragon named" },
    { "\xF0\x9F\x90\xB1", "Chat", "Cat", "Once upon a time, there was a small cat who" },
    { "\xF0\x9F\x90\xBB", "Ours", "Bear", "Once upon a time, a big bear lived in the forest." },
    { "\xF0\x9F\xA4\x96", "Robot", "Robot", "Tim had a toy robot. One day, the robot" },
    { "\xF0\x9F\x91\xB8", "Princesse", "Princess", "Once upon a time, there was a princess who lived in a castle." },
    { "\xF0\x9F\x9A\x97", "Voiture", "Car", "Once upon a time, there was a little red car. The car" },
    { "\xF0\x9F\x8E\xB2", "Surprise", "Surprise", "" },
    { "\xE2\x9C\x8F\xEF\xB8\x8F", "À vous !", "Your own", 0 },        /* typed on the keyboard */
};
#define NTHEMES (int)(sizeof(themes) / sizeof(themes[0]))

static lv_obj_t *s_page, *s_box, *s_line, *s_info, *s_stop_l;
static lv_timer_t *s_timer;
static char s_open[256];                 /* the opening, chosen or typed */
static int s_shown, s_state, s_stopped, s_dead;
static int s_star, s_skip;
static char s_buf[256];                  /* text of the current line */

/* One label per line of text: a new token redraws one line, not the whole story,
 * and the processor's time goes to the model. */
static void new_line(void)
{
    s_line = ui_label(s_box, &tt_font_14, COL_TEXT, "");
    s_buf[0] = 0;
}

static void put_char(char c, int width)
{
    int n = strlen(s_buf);
    if(chat) {                                               /* no bold marks, no emoji */
        if(c == '*' ) { s_star++; return; }
        if(s_star == 1 && n < (int)sizeof(s_buf) - 1) { s_buf[n++] = '*'; s_buf[n] = 0; }
        s_star = 0;
        if((c & 0xF8) == 0xF0) { s_skip = 3; return; }
        if(s_skip && (c & 0xC0) == 0x80) { s_skip--; return; }
        s_skip = 0;
    }
    if(c == '\n') {
        if(!n) return;                                       /* no empty lines */
        lv_label_set_text(s_line, s_buf);
        new_line();
        return;
    }
    if(!n && c == ' ') return;
    if(n >= (int)sizeof(s_buf) - 1) return;
    s_buf[n] = c; s_buf[n + 1] = 0;
    if(c == ' ' || (c & 0xC0) == 0x80 || lv_text_get_width(s_buf, n + 1, &tt_font_14, 0) <= width) return;
    char *sp = strrchr(s_buf, ' '), rest[sizeof(s_buf)];     /* too long: the last word goes to a new line */
    if(sp) { strcpy(rest, sp + 1); *sp = 0; }
    else { rest[0] = c; rest[1] = 0; s_buf[n] = 0; }         /* a word longer than the line: cut */
    lv_label_set_text(s_line, s_buf);
    new_line();
    strcpy(s_buf, rest);
}

static void show_text(void)
{
    int len = shm->len;
    if(len == s_shown) return;
    int follow = lv_obj_get_scroll_bottom(s_box) < 24;       /* not when the reader has scrolled up */
    int width = lv_obj_get_content_width(s_box);
    while(s_shown < len) put_char(shm->text[s_shown++], width);
    lv_label_set_text(s_line, s_buf);
    if(follow) {
        lv_obj_update_layout(s_box);
        lv_obj_scroll_to_y(s_box, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

#define MODEL_FILE (chat ? "assistant.dat" : "stories.dat")

static void show_info(void)
{
    char b[96];
    int n = shm->tokens, ms = shm->ms, tps = n && ms ? (int)((int64_t)n * 100000 / ms) : 0;   /* hundredths */
    if(s_dead) strcpy(b, TR("Mémoire insuffisante", "Out of memory"));
    else switch(shm->state) {
    case ST_LOAD: snprintf(b, sizeof(b), TR("Lecture du modèle… %d %%", "Loading the model… %d %%"), shm->load_pct); break;
    case ST_WAIT: strcpy(b, "…"); break;
    case ST_READ: snprintf(b, sizeof(b), TR("Lecture de la question… %d/%d", "Reading the question… %d/%d"), shm->nread, shm->toread); break;
    case ST_NOFILE: snprintf(b, sizeof(b), TR("%s absent", "No %s"), MODEL_FILE); break;
    case ST_BAD: snprintf(b, sizeof(b), TR("%s illisible", "Bad %s"), MODEL_FILE); break;
    default:
        if(!tps) strcpy(b, "…");
        else if(tps < 200) snprintf(b, sizeof(b), TR("%d,%02d token/s · %d tokens", "%d.%02d tokens/s · %d tokens"), tps / 100, tps % 100, n);
        else snprintf(b, sizeof(b), TR("%d,%d tokens/s · %d tokens", "%d.%d tokens/s · %d tokens"), tps / 100, tps / 10 % 10, n);
    }
    lv_label_set_text(s_info, b);
}

static void begin(void)
{
    lv_obj_clean(s_box);
    if(chat) {
        lv_obj_t *q = ui_label(s_box, &tt_font_14, COL_ACCENT, s_open);
        lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(q, lv_pct(100));
    }
    s_star = s_skip = 0;
    s_shown = 0; s_stopped = 0; s_dead = 0; s_state = ST_LOAD;
    new_line();
    lv_label_set_text(s_stop_l, LV_SYMBOL_STOP);
    s_dead = (chat ? chat_ask(s_open) : story_start(s_open)) < 0;
}

static void story_timer(lv_timer_t *t)
{
    (void)t;
    if(!shm || s_stopped) return;
    int st = shm->state;
    __asm__ volatile("" ::: "memory");
    if(st < ST_DONE && !s_dead) {
        if(pid > 0 && tt_kill(pid, 0) < 0 && shm->state < ST_DONE) { s_dead = 1; pid = -1; }   /* killed, reaped by power.c */
        lv_display_trigger_activity(NULL);                   /* the screen stays on while it writes */
    }
    show_text();
    show_info();
    if(st >= ST_DONE || s_dead) {
        s_stopped = 1;
        lv_label_set_text(s_stop_l, LV_SYMBOL_REFRESH);
        if(st == ST_NOFILE || st == ST_BAD)
            lv_label_set_text_fmt(s_line, TR("Copiez %s dans le dossier\ntt-mesh-ui de la carte mémoire.",
                                             "Copy %s to the tt-mesh-ui\nfolder of the memory card."), MODEL_FILE);
        else if(st == ST_DONE && shm->full) lv_label_set_text_fmt(s_line, "%s…", s_buf);
    }
}

static void stop_cb(lv_event_t *e)       /* stop, then another story from the same opening */
{
    (void)e;
    if(s_stopped) { begin(); return; }
    show_text();
    stories_shutdown();
    s_stopped = 1;
    lv_label_set_text(s_stop_l, LV_SYMBOL_REFRESH);
}

static int w_warm;                       /* the assistant's keyboard page is open */

static void page_deleted(lv_event_t *e)
{
    (void)e;
    stories_shutdown();
    if(s_timer) { lv_timer_delete(s_timer); s_timer = 0; }
    s_page = 0;
    if(w_warm) story_start(0);                               /* back to the keyboard: ready for the next question */
}

static void open_story(const char *opening)
{
    if(s_page) return;
    snprintf(s_open, sizeof(s_open), "%s", opening);
    s_page = ui_push_page(chat ? TR("Réponse", "Answer") : TR("Histoire", "Story"), 0);
    lv_obj_add_event_cb(s_page, page_deleted, LV_EVENT_DELETE, NULL);
    s_box = ui_plain(s_page);
    lv_obj_set_size(s_box, SCR_W, CONTENT_H - 44);
    lv_obj_add_flag(s_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_box, LV_DIR_VER);
    lv_obj_set_flex_flow(s_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_box, 12, 0);
    lv_obj_set_style_pad_ver(s_box, 8, 0);
    lv_obj_set_style_pad_row(s_box, 3, 0);

    lv_obj_t *bar = ui_plain(s_page);
    lv_obj_set_size(bar, SCR_W, 44);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, COL_PANEL, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    s_info = ui_label(bar, &tt_font_14, COL_DIM, "");
    lv_obj_align(s_info, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_size(b, 64, 34);
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, COL_ACCENT, 0);
    lv_obj_add_event_cb(b, stop_cb, LV_EVENT_CLICKED, NULL);
    s_stop_l = ui_label(b, &tt_font_14, COL_TEXT, "");
    lv_obj_center(s_stop_l);

    begin();
    s_timer = lv_timer_create(story_timer, 100, NULL);
}

/* ------------------------------------------------------------- first pages */

static lv_obj_t *w_ta;
static char w_text[2][256];              /* typed last: stories, assistant */

static void write_ok(lv_event_t *e)
{
    (void)e;
    snprintf(w_text[chat], sizeof(w_text[0]), "%s", lv_textarea_get_text(w_ta));
    if(w_text[chat][strspn(w_text[chat], " ")]) open_story(w_text[chat]);   /* back from the text: it can be changed */
}

static void write_cancel(lv_event_t *e) { (void)e; ui_back(); }

static void writer_deleted(lv_event_t *e)
{
    (void)e;
    w_warm = 0;
    stories_shutdown();
}

static void open_writer(void)
{
    lv_obj_t *p = ui_push_page(chat ? "Question" : TR("Début", "Opening"), 0);
    lv_obj_add_event_cb(p, writer_deleted, LV_EVENT_DELETE, NULL);
    int kb_h = CONTENT_H * 54 / 100;
    lv_obj_align(ui_label(p, &tt_font_12, COL_DIM, chat ? TR("En anglais, une question courte.", "A short question works best.")
                          : TR("En anglais, mots simples. L'IA écrit la suite.", "With simple words. The AI writes the rest.")),
                 LV_ALIGN_TOP_LEFT, 10, 6);
    w_ta = lv_textarea_create(p);
    lv_obj_set_size(w_ta, SCR_W - 16, CONTENT_H - kb_h - 32);
    lv_obj_set_pos(w_ta, 8, 25);
    lv_obj_set_style_pad_all(w_ta, 5, 0);
    lv_obj_set_style_bg_color(w_ta, COL_PANEL, 0);
    lv_textarea_set_max_length(w_ta, 200);
    lv_textarea_set_text(w_ta, w_text[chat][0] ? w_text[chat] : chat ? "What is " : "Once upon a time, ");
    lv_obj_add_state(w_ta, LV_STATE_FOCUSED);                /* shows the cursor */
    lv_obj_t *kb = ui_keyboard(p, w_ta);
    lv_obj_add_event_cb(kb, write_ok, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, write_cancel, LV_EVENT_CANCEL, NULL);
    if(chat) { w_warm = 1; story_start(0); }                 /* loads the model while the question is typed */
}

static lv_obj_t *tile(lv_obj_t *p, int x, int y, int w, int h, lv_event_cb_t cb, int i)
{
    lv_obj_t *c = ui_plain(p);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, COL_PANEL, 0);
    lv_obj_set_style_bg_color(c, COL_PANEL2, LV_STATE_PRESSED);
    return c;
}

static void theme_cb(lv_event_t *e)
{
    const theme_t *t = &themes[(intptr_t)lv_event_get_user_data(e)];
    chat = 0;
    if(t->open) open_story(t->open); else open_writer();
}

static void stories_build(lv_obj_t *p)
{
    lv_obj_t *t = ui_label(p, &tt_font_12, COL_DIM,
                           TR("Une petite IA invente une histoire, en anglais,\nsur le TomTom même. Choisissez un héros :",
                              "A tiny AI makes up a story,\nright on the TomTom. Choose a hero:"));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 8);
    int w = (SCR_W - 5 * 8) / 4, h = (CONTENT_H - 46 - 2 * 8) / 2;
    for(int i = 0; i < NTHEMES; i++) {
        lv_obj_t *c = tile(p, 8 + i % 4 * (w + 8), 46 + i / 4 * (h + 8), w, h, theme_cb, i);
        lv_obj_t *ic = ui_label(c, &tt_font_20, COL_TEXT, "");
        emoji_label_set_text(ic, themes[i].icon);
        lv_obj_align(ic, LV_ALIGN_CENTER, 0, -10);
        lv_obj_align(ui_label(c, &tt_font_12, COL_TEXT, TR(themes[i].fr, themes[i].en)), LV_ALIGN_BOTTOM_MID, 0, -8);
    }
}

/* the assistant's first page: a few questions, or one's own */
static const char *const asks[] = {
    "What is the capital of France?", "Tell me a joke.", "Who was Napoleon?", "Hello, who are you?", "Why is the sky blue?",
};
#define NASKS (int)(sizeof(asks) / sizeof(asks[0]))

static void ask_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    chat = 1;
    if(i < NASKS) open_story(asks[i]); else open_writer();
}

static void assistant_build(lv_obj_t *p)
{
    lv_obj_t *t = ui_label(p, &tt_font_12, COL_DIM,
                           TR("Une petite IA qui tourne sur le TomTom même.\nEn anglais, très lente, et elle se trompe souvent !",
                              "A small AI, right on the TomTom.\nVery slow, and often wrong!"));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 8);
    int w = (SCR_W - 3 * 8) / 2, h = (CONTENT_H - 46 - 3 * 8) / 3;
    for(int i = 0; i <= NASKS; i++) {
        lv_obj_t *c = tile(p, 8 + i % 2 * (w + 8), 46 + i / 2 * (h + 8), w, h, ask_cb, i);
        lv_obj_t *l = ui_label(c, i == NASKS ? &tt_font_14 : &tt_font_12, i == NASKS ? lv_color_white() : COL_TEXT,
                               i < NASKS ? asks[i] : TR("Votre question…", "Your question…"));
        if(i == NASKS) lv_obj_set_style_bg_color(c, COL_ACCENT, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, w - 16);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
    }
}

const app_t app_assistant = { ICON_CHIP, "Assistant", "Assistant", 0x3a7d5c, assistant_build, 0, 0 };

void stories_sim(int view)               /* 58, 59 stories; 61 an answer, 62 a question, 63 a question asked after typing */
{
    chat = view > 60;
    if(view == 59 || view >= 62) open_writer();
    if(view == 58) open_story(themes[0].open);
    if(view == 61) open_story(asks[0]);
    if(view == 63) { lv_textarea_set_text(w_ta, "Hello, who are you?"); write_ok(0); }
}

const app_t app_stories = { "\xF0\x9F\x93\x96", "Histoires", "Stories", 0xc2487a, stories_build, 0, 0 };
