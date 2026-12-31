/*
 * mc.c - MeshCore companion protocol over /dev/ttySAC0 (see mc.h).
 *
 * Protocol reference: MeshCore examples/companion_radio/MyMesh.cpp (v1.19,
 * protocol version 3+). All integers little-endian.
 *
 * One command is in flight at a time: the radio answers each command with
 * exactly one frame, except CMD_GET_CONTACTS (CONTACTS_START, CONTACT...,
 * END_OF_CONTACTS). Frames with code >= 0x80 are unsolicited pushes and can
 * arrive at any time. The radio also copies to us the answers it sends to a
 * phone connected over BLE at the same time: harmless, they only refresh the
 * same tables.
 */
#include "mc.h"
#include "i18n.h"
#include "hw.h"
#include "tz.h"
#include "tt_sys.h"
#include "gps.h"
#include "mc_crypto.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

mc_state_t mc;

/* ------------------------------------------------------------ protocol */

#define CMD_APP_START             1
#define CMD_SEND_TXT_MSG          2
#define CMD_SEND_CHANNEL_TXT_MSG  3
#define CMD_GET_CONTACTS          4
#define CMD_GET_DEVICE_TIME       5
#define CMD_SET_DEVICE_TIME       6
#define CMD_SEND_SELF_ADVERT      7
#define CMD_SYNC_NEXT_MESSAGE    10
#define CMD_GET_BATT_AND_STORAGE 20
#define CMD_DEVICE_QUERY         22
#define CMD_GET_CONTACT_BY_KEY   30
#define CMD_GET_CHANNEL          31
#define CMD_SET_ADVERT_NAME       8
#define CMD_SET_RADIO_TX_POWER   12
#define CMD_RESET_PATH           13
#define CMD_SET_ADVERT_LATLON    14
#define CMD_REMOVE_CONTACT       15
#define CMD_REBOOT               19
#define CMD_SET_DEVICE_PIN       37
#define CMD_SET_OTHER_PARAMS     38
#define CMD_SET_CHANNEL          32
#define CMD_SET_FLOOD_SCOPE_KEY  54
#define CMD_SEND_ANON_REQ        57
#define CMD_ADD_UPDATE_CONTACT    9
#define CMD_GET_ADVERT_PATH      42
#define CMD_SEND_CONTROL_DATA    55
#define PUSH_CONTROL_DATA      0x8E
#define CMD_SET_DEFAULT_FLOOD_SCOPE 63
#define CMD_GET_DEFAULT_FLOOD_SCOPE 64
#define CMD_SEND_LOGIN           26
#define CMD_SEND_STATUS_REQ      27
#define CMD_SEND_TELEMETRY_REQ   39
#define CMD_RUN_CLI_COMMAND      66      /* v14+ firmwares */

#define RESP_OK                   0
#define RESP_ERR                  1
#define RESP_CONTACTS_START       2
#define RESP_CONTACT              3
#define RESP_END_OF_CONTACTS      4
#define RESP_SELF_INFO            5
#define RESP_SENT                 6
#define RESP_CONTACT_MSG          7
#define RESP_CHANNEL_MSG          8
#define RESP_CURR_TIME            9
#define RESP_NO_MORE_MESSAGES    10
#define RESP_BATT_AND_STORAGE    12
#define RESP_DEVICE_INFO         13
#define RESP_DISABLED            15
#define RESP_CONTACT_MSG_V3      16
#define RESP_CHANNEL_MSG_V3      17
#define RESP_CHANNEL_INFO        18
#define RESP_DEFAULT_FLOOD_SCOPE 28
#define RESP_ADVERT_PATH         22
#define RESP_CLI_REPLY           29

#define PUSH_ADVERT            0x80
#define PUSH_PATH_UPDATED      0x81
#define PUSH_SEND_CONFIRMED    0x82
#define PUSH_MSG_WAITING       0x83
#define PUSH_LOGIN_SUCCESS     0x85
#define PUSH_LOGIN_FAIL        0x86
#define PUSH_STATUS_RESPONSE   0x87
#define PUSH_LOG_RX_DATA       0x88
#define PUSH_TELEMETRY_RESPONSE 0x8B
#define PUSH_NEW_ADVERT        0x8A
#define PUSH_BINARY_RESPONSE   0x8C
#define PUSH_CONTACT_DELETED   0x8F

#define APP_PROTO_VER 3
#define FRAME_MAX     176

/* ------------------------------------------------------------ serial port */

#define TCGETS 0x5401
#define TCSETS 0x5402
#define TCFLSH 0x540B
struct mc_termios { uint32_t c_iflag, c_oflag, c_cflag, c_lflag; uint8_t c_line; uint8_t c_cc[19]; };
#define B115200 0010002
#define CS8     0000060
#define CREAD   0000200
#define CLOCAL  0004000

static int fd = -1;
static int sim;
static uint32_t open_retry;
static char dev[64] = MC_DEV;

static void port_open(void)
{
    fd = tt_open(dev, TT_O_RDWR | TT_O_NOCTTY | TT_O_NONBLOCK);
    if(fd < 0) { snprintf(mc.status, sizeof(mc.status), TR("%s indisponible", "%s unavailable"), dev); return; }
    struct mc_termios t;
    if(tt_ioctl(fd, TCGETS, (long)&t) < 0) memset(&t, 0, sizeof(t));
    t.c_iflag = 0; t.c_oflag = 0; t.c_lflag = 0;
    t.c_cflag = B115200 | CS8 | CREAD | CLOCAL;
    t.c_cc[5] = 0; t.c_cc[6] = 0;            /* VTIME, VMIN: non-blocking reads */
    tt_ioctl(fd, TCSETS, (long)&t);
    tt_ioctl(fd, TCFLSH, 2);                  /* TCIOFLUSH */
    snprintf(mc.status, sizeof(mc.status), "%s", TR("recherche de la radio…", "looking for the radio…"));
}

/* ------------------------------------------------------------ messages */

static int utf8_fit(const char *s, int n);
static void unread_apply(mc_contact_t *c);
static int unread_dirty;

static mc_msg_t msgs[MC_MAX_MSGS];
static int mhead;                 /* next slot */
static uint32_t mseq;             /* number of messages ever added (id of the next one) */

const mc_msg_t *mc_msg_at(int i)
{
    if(i < 0 || i >= mc.nmsgs) return 0;
    return &msgs[(mhead - mc.nmsgs + i + MC_MAX_MSGS) % MC_MAX_MSGS];
}

static mc_msg_t *msg_by_seq(uint32_t seq)
{
    if(seq >= mseq || mseq - seq > (uint32_t)mc.nmsgs) return 0;
    return &msgs[(mhead - (int)(mseq - seq) + MC_MAX_MSGS) % MC_MAX_MSGS];
}

int mc_conv_eq(const mc_conv_t *a, const mc_conv_t *b)
{
    if(a->is_dm != b->is_dm) return 0;
    return a->is_dm ? !memcmp(a->key, b->key, 6) : a->chan == b->chan;
}

int mc_conv_last(const mc_conv_t *c)
{
    for(int i = mc.nmsgs - 1; i >= 0; i--) if(mc_conv_eq(&mc_msg_at(i)->conv, c)) return i;
    return -1;
}

mc_contact_t *mc_contact_by_prefix(const uint8_t *key6)
{
    for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, key6, 6)) return &mc.contacts[i];
    return 0;
}

const char *mc_conv_name(const mc_conv_t *c)
{
    static char buf[40];
    if(!c->is_dm) {
        if(c->chan < MC_MAX_CHANNELS && mc.channels[c->chan].used) return mc.channels[c->chan].name;
        snprintf(buf, sizeof(buf), TR("Canal %d", "Channel %d"), c->chan);
        return buf;
    }
    mc_contact_t *ct = mc_contact_by_prefix(c->key);
    if(ct) return ct->name;
    snprintf(buf, sizeof(buf), "%02x%02x%02x%02x", c->key[0], c->key[1], c->key[2], c->key[3]);
    return buf;
}

static uint16_t *conv_unread(const mc_conv_t *c)
{
    if(!c->is_dm) return c->chan < MC_MAX_CHANNELS ? &mc.channels[c->chan].unread : 0;
    mc_contact_t *ct = mc_contact_by_prefix(c->key);
    return ct ? &ct->unread : 0;
}

void mc_conv_read(const mc_conv_t *c)
{
    uint16_t *u = conv_unread(c);
    if(u && *u) { *u = 0; mc.gen++; unread_dirty = 1; }
}

int mc_conv_unread(const mc_conv_t *c)
{
    uint16_t *u = conv_unread(c);
    return u ? *u : 0;
}

/* history file: one message per line, tab separated, appended as they come.
 * It is on the SD card (internal memory on the XL), which the start-up script
 * mounts in the background after the UI is running: the radio is opened only
 * once the card is there (or after HIST_WAIT_MS without card), so the history
 * is loaded first and nothing is written to the RAM disk under the mount
 * point. Messages wait in the radio's offline queue meanwhile. */
#define HIST_WAIT_MS 20000
#define HIST_MAX_BYTES (3 * 1024 * 1024)    /* then cut back to what memory holds (MC_MAX_MSGS) */
static int hist_ready;
static int hist_late;             /* the radio was opened without the card: history merged when it comes */
#define HIST_DIR  APP_DIR "/meshcore"
#define HIST_FILE HIST_DIR "/messages.txt"

static void hist_clean(char *d, const char *s, int max)
{
    int n = 0;
    for(; *s && n < max - 1; s++) d[n++] = (*s == '\t' || *s == '\n' || *s == '\r') ? ' ' : *s;
    d[n] = 0;
}

static void hist_write(FILE *f, const mc_msg_t *m)
{
    char from[40], text[MC_TEXT_MAX + 2];
    hist_clean(from, m->from, sizeof(from));
    hist_clean(text, m->text, sizeof(text));
    if(m->conv.is_dm)
        fprintf(f, "%lu\td\t%02x%02x%02x%02x%02x%02x\t%d\t%s\t%s\n", (unsigned long)m->ts,
                m->conv.key[0], m->conv.key[1], m->conv.key[2], m->conv.key[3], m->conv.key[4], m->conv.key[5],
                m->out, from, text);
    else
        fprintf(f, "%lu\tc\t%d\t%d\t%s\t%s\t%s\n", (unsigned long)m->ts, m->conv.chan, m->out, from, text,
                m->region >= 2 && m->region != MC_REG_OTHER ? mc.regions[m->region - 2].name :
                m->region == MC_REG_NONE ? "-" : m->region == MC_REG_OTHER ? "?" : "");
}

/* kept open and flushed once a second (mc_poll): a sync brings many messages */
static FILE *hist_f;
static int hist_dirty;
static void hist_append(const mc_msg_t *m)
{
    if(sim || !hist_ready || hist_late || !hw_sd_mounted()) return;
    if(!hist_f) hist_f = fopen(HIST_FILE, "a");
    if(!hist_f) { tt_mkdir(APP_DIR, 0755); tt_mkdir(HIST_DIR, 0755); hist_f = fopen(HIST_FILE, "a"); }
    if(!hist_f) return;
    hist_write(hist_f, m);
    hist_dirty = 1;
}

static void hist_flush(void)
{
    if(hist_f && hist_dirty) { fflush(hist_f); hist_dirty = 0; }
}

static mc_msg_t *msg_add(const mc_conv_t *c, uint32_t ts, int out, const char *from, const char *text, int tlen)
{
    mc_msg_t *m = &msgs[mhead];
    memset(m, 0, sizeof(*m));
    m->conv = *c; m->seq = mseq; m->ts = ts; m->out = out; m->hops = 0xFF;
    snprintf(m->from, sizeof(m->from), "%s", from);
    if(tlen < 0) tlen = strlen(text);
    if(tlen > MC_TEXT_MAX) tlen = MC_TEXT_MAX;
    while(tlen > 0 && !text[tlen - 1]) tlen--;
    tlen = utf8_fit(text, tlen);
    memcpy(m->text, text, tlen);
    m->text[tlen] = 0;
    mhead = (mhead + 1) % MC_MAX_MSGS;
    if(mc.nmsgs < MC_MAX_MSGS) mc.nmsgs++;
    mseq++;
    mc.gen++;
    return m;
}

/* length <= n that does not cut a UTF-8 sequence (the radio truncates by bytes) */
static int utf8_fit(const char *s, int n)
{
    if(n <= 0) return 0;
    int i = n;
    while(i > 0 && ((uint8_t)s[i - 1] & 0xC0) == 0x80) i--;    /* back over continuation bytes */
    if(i > 0) {
        uint8_t c = s[i - 1];
        int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        if(i - 1 + need > n) n = i - 1;                       /* lead byte without all its bytes */
    }
    return n;
}

static int hist_read_unread(void);
static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static void hist_load(void)
{
    FILE *f = fopen(HIST_FILE, "r");
    if(!f) return;
    static char line[MC_TEXT_MAX + 96];
    while(fgets(line, sizeof(line), f)) {
        char *fld[7]; int n = 0;
        char *p = line;
        line[strcspn(line, "\n")] = 0;
        while(n < 7) { fld[n++] = p; p = strchr(p, '\t'); if(!p) break; *p++ = 0; }
        if(n < 6) continue;
        mc_conv_t c; memset(&c, 0, sizeof(c));
        if(fld[1][0] == 'd') {
            c.is_dm = 1;
            for(int i = 0; i < 6; i++) {
                int h = hexval(fld[2][2 * i]), l = h < 0 ? -1 : hexval(fld[2][2 * i + 1]);
                if(l < 0) { h = -1; break; }
                c.key[i] = h << 4 | l;
            }
        } else c.chan = atoi(fld[2]);
        mc_msg_t *m = msg_add(&c, strtoul(fld[0], 0, 10), atoi(fld[3]), fld[4], fld[5], -1);
        if(m->out) m->status = MC_ST_SENT;
        m->hops = MC_HOPS_UNKNOWN;                 /* not kept in the file */
        if(n == 7 && fld[6][0]) {
            int r = fld[6][0] == '-' ? -2 : fld[6][0] == '?' ? -3 : mc_region_add(fld[6], 0);
            m->region = r == -2 ? MC_REG_NONE : r == -3 ? MC_REG_OTHER : r >= 0 ? 2 + r : 0;
        }
    }
    long size = ftell(f);
    fclose(f);
    if(size > HIST_MAX_BYTES) {                    /* keep only what the ring holds */
        f = fopen(HIST_FILE ".tmp", "w");
        if(!f) return;
        for(int i = 0; i < mc.nmsgs; i++) hist_write(f, mc_msg_at(i));
        int ok = fclose(f) == 0;
        if(ok) tt_rename(HIST_FILE ".tmp", HIST_FILE);
        else tt_unlink(HIST_FILE ".tmp");
    }
}

/* The history file came late (card mounted after the radio was opened), or
 * the conversations are empty though the file is there: read it in, before the
 * messages received meanwhile, which are then written to it. */
static void unread_apply(mc_contact_t *c);
static void unread_save(void);
void mc_hist_check(void)
{
    if(sim || !hist_ready) return;
    if(!hist_late && mc.nmsgs) return;
    if(!hw_sd_mounted()) return;
    if(!hist_late) {                               /* empty: only if there is something to read */
        static uint32_t tried;
        if(tried && tt_ms() - tried < 30000) return;
        tried = tt_ms() | 1;
        FILE *f = fopen(HIST_FILE, "r");
        if(!f) return;
        int c = fgetc(f);
        fclose(f);
        if(c == EOF) return;
    }
    int n = mc.nmsgs;
    mc_msg_t *keep = n ? malloc(sizeof(mc_msg_t) * n) : 0;
    if(n && !keep) return;
    for(int i = 0; i < n; i++) keep[i] = *mc_msg_at(i);
    uint16_t ch_unread[MC_MAX_CHANNELS];
    for(int i = 0; i < MC_MAX_CHANNELS; i++) ch_unread[i] = mc.channels[i].unread;
    mc.nmsgs = 0; mhead = 0;
    hist_late = 0;
    hist_load();
    hist_read_unread();
    for(int i = 0; i < MC_MAX_CHANNELS; i++) mc.channels[i].unread += ch_unread[i];
    for(int i = 0; i < mc.ncontacts; i++) unread_apply(&mc.contacts[i]);
    for(int i = 0; i < n; i++) {                   /* the newer ones, again, and into the file */
        mc_msg_t *m = msg_add(&keep[i].conv, keep[i].ts, keep[i].out, keep[i].from, keep[i].text, -1);
        uint32_t seq = m->seq;
        *m = keep[i];
        m->seq = seq;
        hist_append(m);
    }
    free(keep);
    if(n) unread_save();
    mc.reload++;
    mc.gen++;
}

/* ------------------------------------------------------------ command queue */

typedef struct {
    uint8_t  d[FRAME_MAX];
    uint16_t len;
    uint32_t msg_seq;     /* outgoing message this command sends, or ~0 */
} cmd_t;

#define NQ 48
static cmd_t q[NQ];
static int qhead, qlen;
static int busy;                  /* a command is waiting for its answer */
static cmd_t cur;
static uint32_t busy_since, last_rx, last_batt, last_query, time_push;
static int timeouts;
static int chan_iter;             /* next channel index to ask, -1 done */

static cmd_t *q_push(const uint8_t *d, int len)
{
    if(qlen >= NQ || len > FRAME_MAX) return 0;
    cmd_t *c = &q[(qhead + qlen++) % NQ];
    memcpy(c->d, d, len); c->len = len; c->msg_seq = ~0u;
    return c;
}

static int q_has(uint8_t code)
{
    if(busy && cur.d[0] == code) return 1;
    for(int i = 0; i < qlen; i++) if(q[(qhead + i) % NQ].d[0] == code) return 1;
    return 0;
}

static void q_cmd1(uint8_t code) { q_push(&code, 1); }

/* ahead of the queue (sent next) */
static void q_front(const uint8_t *d, int len)
{
    if(qlen >= NQ || len > FRAME_MAX) return;
    qhead = (qhead + NQ - 1) % NQ; qlen++;
    memcpy(q[qhead].d, d, len); q[qhead].len = len; q[qhead].msg_seq = ~0u;
}

/* a text command of the radio's CLI (CMD_RUN_CLI_COMMAND), answered by RESP_CLI_REPLY */
static void cli_cmd(const char *txt, int front)
{
    uint8_t b[64];
    int n = strlen(txt); if(n > 62) n = 62;
    b[0] = CMD_RUN_CLI_COMMAND; memcpy(b + 1, txt, n);
    if(front) q_front(b, n + 1); else q_push(b, n + 1);
}

/* next message of the radio's queue: ahead of the rest, a sync can be long */
static void q_sync_next(void)
{
    if(q_has(CMD_SYNC_NEXT_MESSAGE)) return;
    if(chan_iter >= 0 || qlen >= NQ) { q_cmd1(CMD_SYNC_NEXT_MESSAGE); return; }   /* the channels first */
    qhead = (qhead + NQ - 1) % NQ; qlen++;
    q[qhead].d[0] = CMD_SYNC_NEXT_MESSAGE; q[qhead].len = 1; q[qhead].msg_seq = ~0u;
}

static void tx_frame(const uint8_t *d, int len)
{
    mc.tx_frames++;
    if(sim || fd < 0) return;
    uint8_t b[FRAME_MAX + 3];
    b[0] = '<'; b[1] = len & 0xFF; b[2] = len >> 8;
    memcpy(b + 3, d, len);
    tt_write(fd, b, len + 3);
}

static void q_run(void)
{
    if(busy || !qlen) return;
    cur = q[qhead];
    qhead = (qhead + 1) % NQ; qlen--;
    busy = 1; busy_since = tt_ms();
    tx_frame(cur.d, cur.len);
}

static void q_clear(void)
{
    for(int i = 0; i < qlen; i++) {         /* pending sends fail */
        mc_msg_t *m = msg_by_seq(q[(qhead + i) % NQ].msg_seq);
        if(m) m->status = MC_ST_FAILED;
    }
    qlen = 0; busy = 0;
}

/* ------------------------------------------------------------ frames from the radio */

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void strz(char *d, const uint8_t *s, int n)      /* fixed field, maybe not NUL terminated */
{
    int i = 0;
    for(; i < n && s[i]; i++) d[i] = s[i];
    d[utf8_fit(d, i)] = 0;
}

static uint32_t now_utc(void) { return tz_clock_valid() ? (uint32_t)tz_now_utc() : 0; }

static mc_contact_t *contact_upsert(const uint8_t *f, int len)    /* f = frame after the code byte */
{
    if(len < 32 + 3 + 64 + 32 + 12) return 0;
    mc_contact_t *c = 0;
    for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, f, 32)) { c = &mc.contacts[i]; break; }
    if(!c) {
        if(mc.ncontacts >= MC_MAX_CONTACTS) return 0;
        c = &mc.contacts[mc.ncontacts++];
        memset(c, 0, sizeof(*c));
        memcpy(c->key, f, 32);
    }
    c->type = f[32]; c->flags = f[33]; c->path_len = f[34];
    memcpy(c->out_path, f + 35, 64);
    unread_apply(c);
    strz(c->name, f + 99, 32);
    c->last_advert = rd32(f + 131);
    c->lat = (int32_t)rd32(f + 135); c->lon = (int32_t)rd32(f + 139);
    mc.gen++;
    return c;
}

static void contact_heard(const uint8_t *key32)
{
    for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, key32, 32)) {
        mc.contacts[i].heard = now_utc();
        mc.gen++;
        return;
    }
}

/* ------------------------------------------------------------ regions
 * A flood sent with a region carries a transport code: the first 2 bytes of
 * HMAC-SHA256(region key, payload type || payload). Known regions are tried
 * on every such packet heard (PUSH_LOG_RX_DATA): that gives the region of the
 * channel messages we receive, and counts the regions in use around us. When
 * none matches, a list of likely names is tried now and then (discovery). */
#define REGIONS_FILE   "/mnt/flash/tt-mesh-ui.regions"
#define CHREGIONS_FILE "/mnt/flash/tt-mesh-ui.chregions"

static void regions_save(void)
{
    if(sim) return;
    int fd = tt_open(REGIONS_FILE, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd < 0) return;
    char b[64];
    for(int i = 0; i < mc.nregions; i++) {           /* name, where it comes from, repeaters, packets heard */
        const mc_region_t *r = &mc.regions[i];
        if(!(r->src & (MC_RG_USER | MC_RG_REPEATER | MC_RG_HEARD))) continue;
        int n = snprintf(b, sizeof(b), "%s\t%d\t%d\t%lu\n", r->name, r->src & ~MC_RG_RADIO, r->nrep, (unsigned long)r->heard);
        tt_write(fd, b, n);
    }
    tt_close(fd);
    tt_sync();
}

int mc_region_find(const char *name)
{
    while(name && *name == '#') name++;
    if(!name || !*name) return -1;
    for(int i = 0; i < mc.nregions; i++) if(!strcasecmp(mc.regions[i].name, name)) return i;
    return -1;
}

int mc_region_add(const char *name, int src)
{
    while(*name == '#') name++;
    if(!*name || *name == '*') return -1;
    int i = mc_region_find(name);
    if(i < 0) {
        if(mc.nregions >= MC_MAX_REGIONS) return -1;
        i = mc.nregions++;
        mc_region_t *r = &mc.regions[i];
        memset(r, 0, sizeof(*r));
        int n = strlen(name); if(n > 30) n = utf8_fit(name, 30);
        memcpy(r->name, name, n);
        char tag[34];
        snprintf(tag, sizeof(tag), "#%s", r->name);
        uint8_t h[32];
        mc_sha256(h, tag, strlen(tag));
        memcpy(r->key, h, 16);
    }
    int was = mc.regions[i].src;
    mc.regions[i].src |= src;
    if((src & ~MC_RG_RADIO) && !(was & (MC_RG_USER | MC_RG_REPEATER | MC_RG_HEARD))) regions_save();
    mc.gen++;
    return i;
}

static void regions_load(void)
{
    static char b[MC_MAX_REGIONS * 64];
    if(tt_read_file(REGIONS_FILE, b, sizeof(b)) <= 0) return;
    for(char *p = b; *p; ) {
        char *e = strchr(p, '\n'), *f[4] = { p, 0, 0, 0 };
        if(e) *e = 0;
        for(int k = 1; k < 4 && f[k - 1]; k++) if((f[k] = strchr(f[k - 1], '\t'))) *f[k]++ = 0;
        int i = *p ? mc_region_add(p, 0) : -1;
        if(i >= 0) {                                 /* older files: names only */
            mc_region_t *r = &mc.regions[i];
            r->src |= f[1] && atoi(f[1]) ? atoi(f[1]) & ~MC_RG_RADIO : MC_RG_USER;
            if(f[2]) r->nrep = atoi(f[2]);
            if(f[3]) r->heard = strtoul(f[3], 0, 10);
        }
        if(!e) break;
        p = e + 1;
    }
}

const char *mc_msg_region(const mc_msg_t *m)
{
    static char b[34];
    if(m->region >= 2 && m->region != MC_REG_OTHER && m->region - 2 < mc.nregions) {
        snprintf(b, sizeof(b), "#%s", mc.regions[m->region - 2].name);
        return b;
    }
    return m->region == MC_REG_OTHER ? TR("région inconnue", "unknown region") : "";
}

/* code of a packet for a region (MeshCore TransportKey::calcTransportCode) */
static uint16_t region_code(const uint8_t *key, int type, const uint8_t *pl, int n)
{
    static uint8_t buf[260];
    uint8_t h[32];
    if(n > 255) n = 255;
    buf[0] = type; memcpy(buf + 1, pl, n);
    mc_hmac_sha256(h, key, 16, buf, n + 1);
    uint16_t c = h[0] | h[1] << 8;
    return c == 0 ? 1 : c == 0xFFFF ? 0xFFFE : c;
}

/* names tried on scoped packets of unknown regions */
static const char *const region_guess[] = {
    "fr", "france", "eu", "europe", "be", "ch", "lu", "de", "uk", "gb", "es", "it", "nl", "pt", "us", "ca", "world",
    "idf", "paris", "bretagne", "normandie", "occitanie", "aquitaine", "nouvelle-aquitaine", "na", "paca", "sud",
    "auvergne", "rhone-alpes", "aura", "grand-est", "alsace", "lorraine", "hauts-de-france", "hdf", "nord", "centre",
    "bourgogne", "bfc", "pays-de-la-loire", "pdl", "corse", "landes", "gironde", "bordeaux", "toulouse", "lyon",
    "marseille", "nice", "lille", "nantes", "rennes", "strasbourg", "montpellier", "grenoble", "brest", "pau",
    "bayonne", "biarritz", "pays-basque", "bearn", "dax", "mont-de-marsan", "arcachon", "perigord", "dordogne",
    "lot-et-garonne", "pyrenees", "pyrenees-atlantiques", "gers", "charente", "vendee", "limousin", "savoie", "jura",
    "vosges", "ardennes", "picardie", "champagne", "poitou", "anjou", "touraine", "berry", "provence", "var",
    "herault", "gard", "aude", "tarn", "aveyron", "lozere", "cantal", "correze", "creuse", "allier", "loire",
    "finistere", "morbihan", "cotes-armor", "ille-et-vilaine", "manche", "calvados", "orne", "eure", "somme",
    "oise", "aisne", "marne", "moselle", "meuse", "doubs", "ain", "isere", "drome", "ardeche", "vaucluse", "test",
    "fr-sw", "fr-se", "fr-nw", "fr-ne", "sud-ouest", "sud-est", "nord-ouest", "nord-est", "ouest", "est", "local",
};
static uint32_t guess_at;

static void guess_region(int type, const uint8_t *pl, int n, uint16_t code)
{
    if(tt_ms() - guess_at < 3000) return;           /* ~100 HMAC: not on every packet */
    guess_at = tt_ms();
    char tag[34];
    for(unsigned g = 0; g < sizeof(region_guess) / sizeof(region_guess[0]); g++) {
        if(mc_region_find(region_guess[g]) >= 0) continue;
        snprintf(tag, sizeof(tag), "#%s", region_guess[g]);
        uint8_t h[32];
        mc_sha256(h, tag, strlen(tag));
        if(region_code(h, type, pl, n) != code) continue;
        int i = mc_region_add(region_guess[g], MC_RG_HEARD);
        if(i >= 0) mc.regions[i].heard++;
        return;
    }
}

/* the region of the channel messages heard lately, for on_msg() */
static struct { uint8_t chan; uint32_t ts; uint8_t region; } rx_reg[32];
static int rx_reg_n;

static void rx_region(const uint8_t *raw, int n)
{
    int route = raw[0] & 3, type = raw[0] >> 2 & 15, i = 1;
    uint16_t code = 0;
    if(route == 2 || route == 3) return;                /* direct: no region */
    if(route == 0) { if(n < 6) return; code = raw[1] | raw[2] << 8; i += 4; }
    if(i >= n) return;
    uint8_t pl = raw[i++];
    if((pl >> 6) == 3) return;
    i += (pl & 63) * ((pl >> 6) + 1);
    if(i >= n) return;
    const uint8_t *p = raw + i;
    int pn = n - i;
    int reg = MC_REG_NONE;
    if(route == 0 && code) {
        reg = MC_REG_OTHER;
        for(int k = 0; k < mc.nregions; k++) if(region_code(mc.regions[k].key, type, p, pn) == code) {
            reg = 2 + k; mc.regions[k].heard++;
            break;
        }
        if(reg == MC_REG_OTHER) {
            guess_region(type, p, pn, code);
            for(int k = 0; k < mc.nregions; k++) if(region_code(mc.regions[k].key, type, p, pn) == code) { reg = 2 + k; break; }
        }
    }
    if(type != 5 || pn < 3 + 16) return;                /* channel text: remember which message it was */
    for(int c = 0; c < MC_MAX_CHANNELS; c++) {
        mc_channel_t *ch = &mc.channels[c];
        if(!ch->used || ch->hash != p[0]) continue;
        uint8_t pt[16];
        mc_aes128_decrypt(ch->secret, pt, p + 3);
        if(pt[4] != 0 && pt[4] != 1) continue;           /* plain text (or signed) */
        int k = rx_reg_n++ % 32;
        rx_reg[k].chan = c; rx_reg[k].ts = rd32(pt); rx_reg[k].region = reg;
        break;
    }
}

static uint8_t msg_region_of(int chan, uint32_t ts)
{
    for(int k = 0; k < 32; k++) if(rx_reg[k].ts == ts && rx_reg[k].chan == chan && ts) return rx_reg[k].region;
    return MC_REG_UNKNOWN;
}

/* per-channel region (the firmware has one scope for all floods: we set it
 * around each channel send). Kept by channel name in the flash. */
static struct { char chan[33]; char region[31]; } chreg[MC_MAX_CHANNELS];
static int nchreg;

static void chreg_load(void)
{
    char b[MC_MAX_CHANNELS * 70];
    nchreg = 0;
    if(tt_read_file(CHREGIONS_FILE, b, sizeof(b)) <= 0) return;
    for(char *p = b; *p && nchreg < MC_MAX_CHANNELS; ) {
        char *e = strchr(p, '\n'), *t;
        if(e) *e = 0;
        if((t = strchr(p, '\t'))) {
            *t = 0;
            snprintf(chreg[nchreg].chan, 33, "%s", p);
            snprintf(chreg[nchreg].region, 31, "%s", t + 1);
            if(t[1] != '-') mc_region_add(t + 1, MC_RG_USER);
            nchreg++;
        }
        if(!e) break;
        p = e + 1;
    }
}

const char *mc_chan_region(int chan)
{
    if(chan < 0 || chan >= MC_MAX_CHANNELS || !mc.channels[chan].used) return "";
    for(int i = 0; i < nchreg; i++) if(!strcmp(chreg[i].chan, mc.channels[chan].name)) return chreg[i].region;
    return "";
}

void mc_set_chan_region(int chan, const char *r)
{
    if(chan < 0 || chan >= MC_MAX_CHANNELS || !mc.channels[chan].used) return;
    while(*r == '#') r++;
    int i;
    for(i = 0; i < nchreg; i++) if(!strcmp(chreg[i].chan, mc.channels[chan].name)) break;
    if(i == nchreg) {
        if(!*r || nchreg == MC_MAX_CHANNELS) return;
        snprintf(chreg[nchreg++].chan, 33, "%s", mc.channels[chan].name);
    }
    if(*r) snprintf(chreg[i].region, 31, "%s", r);
    else { chreg[i] = chreg[--nchreg]; }
    if(*r && *r != '-') mc_region_add(r, MC_RG_USER);
    mc.gen++;
    if(sim) return;
    int fd = tt_open(CHREGIONS_FILE, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd < 0) return;
    for(int k = 0; k < nchreg; k++) {
        tt_write(fd, chreg[k].chan, strlen(chreg[k].chan)); tt_write(fd, "\t", 1);
        tt_write(fd, chreg[k].region, strlen(chreg[k].region)); tt_write(fd, "\n", 1);
    }
    tt_close(fd);
    tt_sync();
}

/* ------------------------------------------------------------ unread counters
 * kept on the card (meshcore/unread.txt) so a reboot does not lose them; the
 * contacts arrive from the radio later: their counters wait in unread_dm[]. */
#define UNREAD_FILE HIST_DIR "/unread.txt"
static struct { uint8_t key[6]; uint16_t n; } unread_dm[64];
static int n_unread_dm;

static void unread_apply(mc_contact_t *c)
{
    for(int i = 0; i < n_unread_dm; i++) if(!memcmp(unread_dm[i].key, c->key, 6)) {
        if(!c->unread) c->unread = unread_dm[i].n;
        unread_dm[i] = unread_dm[--n_unread_dm];
        return;
    }
}

static void unread_save(void)
{
    if(sim || !hist_ready || hist_late || !hw_sd_mounted()) return;
    FILE *f = fopen(UNREAD_FILE, "w");
    if(!f) return;
    for(int i = 0; i < MC_MAX_CHANNELS; i++) if(mc.channels[i].used && mc.channels[i].unread)
        fprintf(f, "c\t%d\t%d\n", i, mc.channels[i].unread);
    for(int i = 0; i < mc.ncontacts; i++) if(mc.contacts[i].unread) {
        const uint8_t *k = mc.contacts[i].key;
        fprintf(f, "d\t%02x%02x%02x%02x%02x%02x\t%d\n", k[0], k[1], k[2], k[3], k[4], k[5], mc.contacts[i].unread);
    }
    for(int i = 0; i < n_unread_dm; i++) {         /* contacts not back from the radio yet */
        const uint8_t *k = unread_dm[i].key;
        fprintf(f, "d\t%02x%02x%02x%02x%02x%02x\t%d\n", k[0], k[1], k[2], k[3], k[4], k[5], unread_dm[i].n);
    }
    fclose(f);
}

static int hist_read_unread(void)
{
    char b[4096];
    if(tt_read_file(UNREAD_FILE, b, sizeof(b)) <= 0) return 0;
    for(char *p = b; *p; ) {
        char *e = strchr(p, '\n');
        if(e) *e = 0;
        if(p[0] == 'c' && p[1] == '\t') {
            int c = atoi(p + 2); char *t = strchr(p + 2, '\t');
            if(t && c >= 0 && c < MC_MAX_CHANNELS) mc.channels[c].unread = atoi(t + 1);
        } else if(p[0] == 'd' && p[1] == '\t' && strlen(p) > 15 && n_unread_dm < 64) {
            int ok = 1;
            for(int i = 0; i < 6; i++) {
                int h = hexval(p[2 + 2 * i]), l = hexval(p[3 + 2 * i]);
                if(h < 0 || l < 0) ok = 0; else unread_dm[n_unread_dm].key[i] = h << 4 | l;
            }
            if(ok) unread_dm[n_unread_dm++].n = atoi(p + 15);
        }
        if(!e) break;
        p = e + 1;
    }
    return 1;
}

/* ------------------------------------------------------------ repeats heard
 * The radio pushes every packet it hears (PUSH_LOG_RX_DATA). A repeater sending
 * one of our channel messages again is a group text (payload type 5) whose first
 * AES block, with the channel's secret, starts with our message's timestamp. */

static void on_rx_log(const uint8_t *raw, int n, int8_t snr4)
{
    if(n < 3) return;
    uint8_t hdr = raw[0];
    int route = hdr & 3, type = hdr >> 2 & 15, i = 1;
    rx_region(raw, n);
    if(type != 5 || route == 2 || route == 3) return;   /* group text, flood only */
    if(route == 0) i += 4;                              /* transport codes (region) */
    if(i >= n) return;
    uint8_t pl = raw[i++];
    int hops = pl & 63, hsz = (pl >> 6) + 1;
    if(hsz == 4) return;
    i += hops * hsz;
    if(n - i < 3 + 16) return;                          /* channel hash, MAC, one block */
    const uint8_t *ct = raw + i + 3;
    uint32_t now = now_utc();
    uint8_t pt[16];
    int done_chan = -1;
    for(int k = mc.nmsgs - 1, seen = 0; k >= 0 && seen < 40; k--, seen++) {
        mc_msg_t *m = (mc_msg_t *)mc_msg_at(k);
        if(!m->out || m->conv.is_dm || m->status == MC_ST_FAILED) continue;
        if(m->ts + 600 < now) break;                    /* only the last 10 minutes */
        if(m->conv.chan != done_chan) {
            mc_aes128_decrypt(mc.channels[m->conv.chan].secret, pt, ct);
            done_chan = m->conv.chan;
        }
        if(rd32(pt) != m->ts || pt[4] != 0) continue;
        if(m->repeats < 255) m->repeats++;
        if(m->repeats == 1 || hops < m->rep_hops) m->rep_hops = hops;
        if(m->repeats == 1 || snr4 > m->rep_snr4) m->rep_snr4 = snr4;
        mc.gen++;
        break;
    }
}

static int sync_notable;
static void disc_sent(uint32_t tag);
static void nb_answer(const uint8_t *f, int len);
static void disc_answer(uint32_t tag, const uint8_t *d, int n);
static void disc_advert_path(const uint8_t *key, const uint8_t *f, int len);
static void scope_push(const char *r);
static uint32_t pos_at;
static void on_connected(void)
{
    pos_at = 0;
    time_push = 0;                            /* GPS time again for this radio */
    mc.ble_ctl = -1; mc.ble_on = -1;
    mc.connected = 1;
    timeouts = 0;
    snprintf(mc.status, sizeof(mc.status), "%s", TR("radio connectée", "radio connected"));
    uint8_t b[32];
    memset(b, 0, 8);
    b[0] = CMD_APP_START; b[1] = APP_PROTO_VER;
    memcpy(b + 8, "tt-mesh-ui", 10);
    q_push(b, 18);
    if(tz_clock_valid()) {                    /* our time for the radio's clock (refused if older) */
        b[0] = CMD_SET_DEVICE_TIME; wr32(b + 1, now_utc());
        q_push(b, 5);
    } else q_cmd1(CMD_GET_DEVICE_TIME);       /* no time here (no GPS fix, RTC lost): take the radio's */
    mc_refresh();
    q_cmd1(CMD_SYNC_NEXT_MESSAGE);
    q_cmd1(CMD_GET_BATT_AND_STORAGE);
    q_cmd1(CMD_GET_DEFAULT_FLOOD_SCOPE);       /* region (firmware with scopes, v1.10+) */
    cli_cmd("get ble", 0);                     /* Bluetooth switch (our firmware patch) */
    mc.gen++;
}

static void on_msg(const uint8_t *f, int len, int v3, int dm)
{
    int i = 1;
    int8_t snr4 = 0;
    if(v3) { snr4 = (int8_t)f[1]; i = 4; }
    mc_conv_t c; memset(&c, 0, sizeof(c));
    char from[33] = "";
    if(dm) {
        if(len < i + 12) return;
        c.is_dm = 1; memcpy(c.key, f + i, 6); i += 6;
        mc_contact_t *ct = mc_contact_by_prefix(c.key);
        snprintf(from, sizeof(from), "%s", ct ? ct->name : mc_conv_name(&c));
    } else {
        if(len < i + 7) return;
        c.chan = f[i++];
    }
    uint8_t hops = f[i++];
    uint8_t txt_type = f[i++];
    uint32_t ts = rd32(f + i); i += 4;
    if(txt_type == 2) i += 4;                 /* signed: 4-byte sender prefix first */
    if(i > len) return;
    const char *text = (const char *)f + i;
    int tlen = len - i;
    if(!dm) {                                 /* channel text is "sender: message" */
        for(int k = 0; k < tlen - 1 && k < 32; k++) if(text[k] == ':' && text[k + 1] == ' ') {   /* names are <= 32 bytes */
            memcpy(from, text, k); from[k] = 0;
            text += k + 2; tlen -= k + 2;
            break;
        }
    }
    mc_msg_t *m = msg_add(&c, ts ? ts : now_utc(), 0, from, text, tlen);
    m->snr4 = snr4; m->hops = hops;
    if(!dm) m->region = msg_region_of(c.chan, ts);
    if(!dm && mc.name[0]) {                   /* replies from the apps start with @[name] */
        char tag[40];
        snprintf(tag, sizeof(tag), "@[%s]", mc.name);
        m->mention = strstr(m->text, tag) != 0;
    }
    uint16_t *u = conv_unread(&c);
    if(u) { (*u)++; unread_dirty = 1; }
    hist_append(m);
    /* the radio's queue: the first message is notified, the rest in one go at the end */
    if(!mc.syncing) { mc.syncing = 1; mc.sync_n = 0; sync_notable = 0; mc.sync_since = tt_ms(); }
    if(++mc.sync_n == 1) { if(!sim) mesh_notify(m); }
    else if(m->conv.is_dm || m->mention) sync_notable++;
}

static void tele_sent(uint32_t est);
static void tele_fail(int st);
static void tele_login(const uint8_t *f, int len, int ok);
static void tele_status(const uint8_t *f, int len);
static void tele_lpp(const uint8_t *f, int len);
static void tele_tick(uint32_t now);
#define TIME_GPS_LEN 6                /* our GPS time is sent with a marker byte (ignored by the radio) */

/* RESP_CLI_REPLY to one of our CLI commands */
static void on_cli_reply(const char *cmd, const uint8_t *r, int n)
{
    char t[48];
    if(n > (int)sizeof(t) - 1) n = sizeof(t) - 1;
    memcpy(t, r, n); t[n] = 0;
    if(!strncmp(cmd, "get ble", 7) || !strncmp(cmd, "set ble ", 8)) {
        if(strstr(t, "> on")) { mc.ble_ctl = 1; mc.ble_on = 1; }
        else if(strstr(t, "> off")) {
            mc.ble_ctl = 1; mc.ble_on = 0;
            /* only we turn it off, for a deep sleep: awake, it goes back on (missed wake-up, restart) */
            if(!strncmp(cmd, "get", 3) && !mc.ble_slept) cli_cmd("set ble on", 0);
        } else mc.ble_ctl = 0;                       /* "Unknown command": stock firmware */
        mc.gen++;
    }
}

static void on_frame(const uint8_t *f, int len)
{
    if(len < 1) return;
    uint8_t code = f[0];
    mc.rx_frames++;
    last_rx = tt_ms();

    /* our command's answer? */
    int answers = 0;
    if(busy && code < 0x80) {
        if(cur.d[0] == CMD_GET_CONTACTS)
            answers = code == RESP_END_OF_CONTACTS || code == RESP_ERR;
        else answers = code != RESP_CONTACTS_START && code != RESP_CONTACT;
    }
    uint8_t cmd = answers ? cur.d[0] : 0;
    if(answers) { busy = 0; timeouts = 0; }

    switch(code) {
    case RESP_DEVICE_INFO:
        if(len >= 80) {
            mc.ble_pin = rd32(f + 4);
            strz(mc.model, f + 20, 40);
            strz(mc.fw, f + 60, 20);
        }
        if(!mc.connected) on_connected();
        break;
    case RESP_SELF_INFO:
        if(len >= 58) {
            mc.tx_power = f[2]; mc.max_tx = f[3];
            mc.multi_acks = f[44]; mc.loc_policy = f[45]; mc.telemetry = f[46]; mc.manual_add = f[47];
            memcpy(mc.self_key, f + 4, 32);
            mc.freq_khz = rd32(f + 48); mc.bw_hz = rd32(f + 52);
            mc.sf = f[56]; mc.cr = f[57];
            int n = len - 58; if(n > 32) n = 32;
            strz(mc.name, f + 58, n);
            mc.gen++;
        }
        break;
    case RESP_CONTACT:
    case PUSH_NEW_ADVERT: {
        mc_contact_t *c = contact_upsert(f + 1, len - 1);
        if(c && code == PUSH_NEW_ADVERT) c->heard = now_utc();
        break;
    }
    case RESP_END_OF_CONTACTS:
        snprintf(mc.status, sizeof(mc.status), "%d contacts", mc.ncontacts);
        mc.gen++;
        break;
    case RESP_CHANNEL_INFO:
        if(len >= 34 && f[1] < MC_MAX_CHANNELS) {
            mc_channel_t *ch = &mc.channels[f[1]];
            strz(ch->name, f + 2, 32);
            ch->used = ch->name[0] != 0;
            if(len >= 50) {
                memcpy(ch->secret, f + 34, 16);
                uint8_t h[32]; mc_sha256(h, ch->secret, 16); ch->hash = h[0];
            }
            if(!ch->used) ch->unread = 0;
            mc.gen++;
        }
        if(cmd == CMD_GET_CHANNEL && chan_iter >= 0) {
            if(++chan_iter < MC_MAX_CHANNELS) { uint8_t b[2] = { CMD_GET_CHANNEL, chan_iter }; q_push(b, 2); }
            else chan_iter = -1;
        }
        break;
    case RESP_CONTACT_MSG:    on_msg(f, len, 0, 1); q_sync_next(); break;
    case RESP_CONTACT_MSG_V3: on_msg(f, len, 1, 1); q_sync_next(); break;
    case RESP_CHANNEL_MSG:    on_msg(f, len, 0, 0); q_sync_next(); break;
    case RESP_CHANNEL_MSG_V3: on_msg(f, len, 1, 0); q_sync_next(); break;
    case RESP_CURR_TIME:
        if(len >= 5) {
            uint32_t t = rd32(f + 1);
            if(tz_clock_valid() && gps.valid) {      /* how far ahead a radio that refused our time is */
                int32_t d = (int32_t)(t - now_utc());
                mc.rtime_ahead = d > 2 ? d : 0;
                mc.gen++;
            }
            if(!tz_clock_valid() && !gps.valid && t > 1735689600u) {    /* radio's clock is plausible (> 2025) */
                struct tt_timeval tv = { (long)t, 0 };
                tt_settimeofday(&tv);
                snprintf(mc.status, sizeof(mc.status), "%s", TR("heure réglée par la radio", "time set by the radio"));
                mc.time_from_radio = 1;
                mc.gen++;
            }
        }
        break;
    case RESP_BATT_AND_STORAGE:
        if(len >= 3) { mc.batt_mv = f[1] | f[2] << 8; mc.gen++; }
        break;
    case RESP_SENT:
        if((cmd == CMD_SEND_LOGIN || cmd == CMD_SEND_STATUS_REQ || cmd == CMD_SEND_TELEMETRY_REQ) && len >= 10)
            tele_sent(rd32(f + 6));
        if(cmd == CMD_SEND_ANON_REQ && len >= 6 && mc.disc_active) disc_sent(rd32(f + 2));
        if(cmd == CMD_SEND_TXT_MSG && len >= 10) {
            mc_msg_t *m = msg_by_seq(cur.msg_seq);
            if(m) {
                uint32_t est = rd32(f + 6);
                m->status = MC_ST_SENT; m->ack = rd32(f + 2); m->flood = f[1];
                if(est < 2000) est = 2000;
                if(est > 60000) est = 60000;
                m->timeout_at = tt_ms() + est + est / 4;   /* the radio's estimate, plus a margin */
                mc.gen++;
            }
        }
        break;
    case RESP_OK:
        if(cmd == CMD_SET_ADVERT_NAME) {
            int n = cur.len - 1; if(n > 32) n = 32;
            strz(mc.name, cur.d + 1, n); mc.gen++;
        } else if(cmd == CMD_SET_RADIO_TX_POWER) { mc.tx_power = cur.d[1]; mc.gen++; }
        else if(cmd == CMD_SET_DEVICE_PIN) { mc.ble_pin = rd32(cur.d + 1); mc.gen++; }
        else if(cmd == CMD_SET_OTHER_PARAMS) { mc.loc_policy = cur.d[3]; mc.gen++; }
        else if(cmd == CMD_SET_DEVICE_TIME && cur.len == TIME_GPS_LEN) {
            mc.rtime_gps_at = now_utc(); mc.rtime_ahead = 0; mc.gen++;
        }
        else if(cmd == CMD_SET_CHANNEL && cur.d[1] < MC_MAX_CHANNELS) {
            mc_channel_t *ch = &mc.channels[cur.d[1]];
            strz(ch->name, cur.d + 2, 32);
            ch->used = ch->name[0] != 0;
            memcpy(ch->secret, cur.d + 34, 16);
            uint8_t h[32]; mc_sha256(h, ch->secret, 16); ch->hash = h[0];
            if(!ch->used) ch->unread = 0;
            mc.gen++;
        }
        else if(cmd == CMD_SET_DEFAULT_FLOOD_SCOPE) {
            if(cur.len >= 48) strz(mc.region, cur.d + 1, 31); else mc.region[0] = 0;
            if(mc.region[0]) mc_region_add(mc.region, MC_RG_RADIO);
            mc.region_ok = 1; mc.gen++;
        }
        else if(cmd == CMD_RESET_PATH) {
            for(int i = 0; i < mc.ncontacts; i++)
                if(!memcmp(mc.contacts[i].key, cur.d + 1, 32)) { mc.contacts[i].path_len = 0xFF; mc.gen++; }
        } else if(cmd == CMD_REMOVE_CONTACT) {
            for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, cur.d + 1, 32)) {
                memmove(&mc.contacts[i], &mc.contacts[i + 1], sizeof(mc.contacts[0]) * (mc.ncontacts - i - 1));
                mc.ncontacts--; mc.gen++;
                break;
            }
        }
        if(cmd == CMD_SEND_CHANNEL_TXT_MSG) {
            mc_msg_t *m = msg_by_seq(cur.msg_seq);
            if(m) { m->status = MC_ST_SENT; mc.gen++; }
        }
        break;
    case RESP_ERR:
        if(cmd == CMD_SEND_ANON_REQ && mc.disc_active) disc_sent(0xFFFFFFFFu);   /* not sent: keeps the tags in order */
        if(cmd == CMD_SET_DEVICE_TIME && cur.len == TIME_GPS_LEN)   /* a MeshCore clock never goes back: how far ahead is it? */
            q_cmd1(CMD_GET_DEVICE_TIME);
        if(cmd == CMD_RUN_CLI_COMMAND) { mc.ble_ctl = 0; mc.gen++; }   /* firmware older than v14 */
        if(cmd == CMD_SEND_LOGIN || cmd == CMD_SEND_STATUS_REQ || cmd == CMD_SEND_TELEMETRY_REQ) tele_fail(MC_TL_FAILED);
        if(cmd == CMD_SEND_CHANNEL_TXT_MSG || cmd == CMD_SEND_TXT_MSG) {
            mc_msg_t *m = msg_by_seq(cur.msg_seq);
            if(m) { m->status = MC_ST_FAILED; mc.gen++; }
        }
        if(cmd == CMD_GET_CHANNEL) chan_iter = -1;     /* past the last channel */
        break;
    case RESP_DEFAULT_FLOOD_SCOPE:
        if(len >= 32) strz(mc.region, f + 1, 31); else mc.region[0] = 0;
        if(mc.region[0]) mc_region_add(mc.region, MC_RG_RADIO);
        mc.region_ok = 1; mc.gen++;
        break;
    case RESP_CLI_REPLY:
        if(cmd == CMD_RUN_CLI_COMMAND) {
            char c[64]; int n = cur.len - 1; if(n > 63) n = 63;
            memcpy(c, cur.d + 1, n); c[n] = 0;
            on_cli_reply(c, f + 1, len - 1);
        }
        break;
    case PUSH_LOGIN_SUCCESS: tele_login(f, len, 1); break;
    case PUSH_LOGIN_FAIL:    tele_login(f, len, 0); break;
    case PUSH_STATUS_RESPONSE: tele_status(f, len); break;
    case PUSH_TELEMETRY_RESPONSE: tele_lpp(f, len); break;
    case PUSH_LOG_RX_DATA:
        if(len > 3) on_rx_log(f + 3, len - 3, (int8_t)f[1]);
        break;
    case RESP_NO_MORE_MESSAGES:
        if(mc.syncing) {
            if(mc.sync_n > 1 && !sim) mesh_sync_done(mc.sync_n - 1, sync_notable);
            mc.syncing = 0; mc.gen++;
        }
        break;
    case PUSH_CONTROL_DATA:
        if(len >= 4) nb_answer(f, len);
        break;
    case RESP_ADVERT_PATH:
        if(cmd == CMD_GET_ADVERT_PATH) disc_advert_path(cur.d + 2, f, len);
        break;
    case PUSH_BINARY_RESPONSE:
        if(len >= 10) disc_answer(rd32(f + 2), f + 6, len - 6);
        break;
    case PUSH_MSG_WAITING:
        if(!q_has(CMD_SYNC_NEXT_MESSAGE)) q_cmd1(CMD_SYNC_NEXT_MESSAGE);
        break;
    case PUSH_ADVERT:
        if(len >= 33) contact_heard(f + 1);
        break;
    case PUSH_PATH_UPDATED:
        if(len >= 33) { uint8_t b[33]; b[0] = CMD_GET_CONTACT_BY_KEY; memcpy(b + 1, f + 1, 32); q_push(b, 33); }
        break;
    case PUSH_SEND_CONFIRMED:
        if(len >= 5) {
            uint32_t ack = rd32(f + 1);
            for(int i = mc.nmsgs - 1; i >= 0; i--) {
                mc_msg_t *m = (mc_msg_t *)mc_msg_at(i);
                if(m->out && m->ack == ack && m->status == MC_ST_SENT) {
                    m->status = MC_ST_DELIVERED;
                    if(len >= 9) { uint32_t t = rd32(f + 5); m->rtt_ms = t > 65000 ? 65000 : t; }
                    mc.gen++;
                    break;
                }
            }
        }
        break;
    case PUSH_CONTACT_DELETED:
        if(!q_has(CMD_GET_CONTACTS)) mc_refresh();
        break;
    }
}

/* receive state machine: '>' len_lo len_hi payload */
static uint8_t rx_buf[FRAME_MAX + 8];
static int rx_state, rx_len, rx_pos;

static void rx_bytes(const uint8_t *b, int n)
{
    for(int i = 0; i < n; i++) {
        uint8_t c = b[i];
        switch(rx_state) {
        case 0: if(c == '>') rx_state = 1; break;
        case 1: rx_len = c; rx_state = 2; break;
        case 2:
            rx_len |= c << 8; rx_pos = 0;
            rx_state = rx_len > 0 && rx_len <= FRAME_MAX + 8 ? 3 : 0;
            break;
        default:
            rx_buf[rx_pos++] = c;
            if(rx_pos >= rx_len) { rx_state = 0; on_frame(rx_buf, rx_len); }
        }
    }
}

/* ------------------------------------------------------------ public */

/* Back from deep sleep (or a wall-clock jump that means we were asleep).
 * The radio kept running and queued the messages heard meanwhile, but its
 * PUSH_MSG_WAITING was sent to a suspended UART and lost: drain its queue now,
 * give it our time, and drop any half-read frame. */
static uint32_t resume_at;
void mc_resume(void)
{
    if(fd < 0) return;
    rx_state = 0;
    resume_at = tt_ms() | 1;           /* again in a few seconds: the UART can take a moment */
    if(!mc.connected) return;          /* the DEVICE_QUERY loop reconnects and syncs */
    if(tz_clock_valid()) {
        uint8_t b[5]; b[0] = CMD_SET_DEVICE_TIME; wr32(b + 1, now_utc());
        q_push(b, 5);
    }
    if(!mc.syncing) { mc.syncing = 1; mc.sync_n = 0; sync_notable = 0; mc.sync_since = tt_ms(); last_rx = tt_ms(); mc.gen++; }
    q_sync_next();
    if(!q_has(CMD_GET_BATT_AND_STORAGE)) q_cmd1(CMD_GET_BATT_AND_STORAGE);
    if(mc.ble_slept) { mc.ble_slept = 0; cli_cmd("set ble on", 1); }   /* Bluetooth back first */
}

/* Going to deep sleep: turn the radio's Bluetooth off if the setting asks for it
 * (the phone then sees the radio go away and it saves the radio's battery).
 * The command is sent and answered before the UART is suspended. */
void mc_suspend(void)
{
    if(fd < 0 || !mc.connected || !settings.mesh_ble_sleep || mc.ble_ctl != 1 || mc.ble_on == 0) return;
    cli_cmd("set ble off", 1);
    mc.ble_slept = 1;
    for(uint32_t t0 = tt_ms(); tt_ms() - t0 < 1500; ) {
        mc_poll();
        if(!q_has(CMD_RUN_CLI_COMMAND)) break;
        tt_sleep_ms(10);
    }
}

void mc_refresh(void)
{
    if(!q_has(CMD_GET_CONTACTS)) q_cmd1(CMD_GET_CONTACTS);
    if(chan_iter < 0 || !q_has(CMD_GET_CHANNEL)) {
        chan_iter = 0;
        uint8_t b[2] = { CMD_GET_CHANNEL, 0 };
        q_push(b, 2);
    }
}

static cmd_t *dm_push(mc_msg_t *m)
{
    uint8_t b[FRAME_MAX];
    int tlen = strlen(m->text);
    b[0] = CMD_SEND_TXT_MSG; b[1] = 0; b[2] = m->attempt;
    wr32(b + 3, m->ts); memcpy(b + 7, m->conv.key, 6);   /* same timestamp: same ACK, no duplicate at the other end */
    memcpy(b + 13, m->text, tlen);
    cmd_t *c = q_push(b, 13 + tlen);
    if(c) c->msg_seq = m->seq;
    return c;
}

/* private messages without ACK in time are sent again; the last try goes in flood */
static void dm_retries(void)
{
    uint32_t now = tt_ms();
    for(int i = mc.nmsgs - 1, k = 0; i >= 0 && k < 16; i--, k++) {
        mc_msg_t *m = (mc_msg_t *)mc_msg_at(i);
        if(!m->out || !m->conv.is_dm || m->status != MC_ST_SENT || !m->timeout_at) continue;
        if((int32_t)(now - m->timeout_at) < 0) continue;
        m->timeout_at = 0;
        if(m->attempt + 1 >= MC_DM_TRIES) { m->status = MC_ST_FAILED; mc.gen++; continue; }
        m->attempt++;
        if(m->attempt == MC_DM_TRIES - 1) {               /* path probably broken: flood the last one */
            mc_contact_t *ct = mc_contact_by_prefix(m->conv.key);
            if(ct && ct->path_len != 0xFF) mc_reset_path(ct->key);
        }
        m->status = MC_ST_SENDING;
        if(!dm_push(m)) m->status = MC_ST_FAILED;
        mc.gen++;
    }
}

int mc_text_room(const mc_conv_t *c)
{
    /* MeshCore MAX_TEXT_LEN = 160 bytes; channel texts carry "name: " in front */
    return c->is_dm ? 160 : 160 - (int)strlen(mc.name[0] ? mc.name : "") - 2;
}

int mc_send_text(const mc_conv_t *c, const char *text)
{
    int tlen = strlen(text);
    if(!tlen || tlen > mc_text_room(c)) return -1;
    uint8_t b[FRAME_MAX];
    uint32_t ts = now_utc();
    int n;
    if(c->is_dm) {
        n = 0;
    } else {
        b[0] = CMD_SEND_CHANNEL_TXT_MSG; b[1] = 0; b[2] = c->chan;
        wr32(b + 3, ts);
        memcpy(b + 7, text, tlen); n = 7 + tlen;
    }
    mc_msg_t *m = msg_add(c, ts, 1, mc.name[0] ? mc.name : TR("moi", "me"), text, tlen);
    m->status = MC_ST_SENDING;
    if(!mc.connected) { m->status = MC_ST_FAILED; return -1; }
    const char *cr = c->is_dm ? "" : mc_chan_region(c->chan);
    if(*cr) scope_push(cr);                        /* this channel's region, then back to the default */
    cmd_t *cm = c->is_dm ? dm_push(m) : q_push(b, n);
    if(*cr) scope_push("");
    if(!cm) { m->status = MC_ST_FAILED; return -1; }
    cm->msg_seq = mseq - 1;
    hist_append(m);
    if(sim) m->status = MC_ST_SENT;
    return 0;
}

/* flood scope for the next sends: "" = radio's default, "-" = no region, else a name */
static void scope_push(const char *r)
{
    uint8_t b[18];
    b[0] = CMD_SET_FLOOD_SCOPE_KEY; b[1] = 0;
    if(!*r) { q_push(b, 2); return; }
    if(*r == '-') { b[1] = 1; q_push(b, 2); return; }
    int i = mc_region_add(r, MC_RG_USER);
    if(i < 0) return;
    memcpy(b + 2, mc.regions[i].key, 16);
    q_push(b, 18);
}

/* ------------------------------------------------------------ channels */
int mc_join_channel(const char *name)
{
    int idx = -1;
    if(!name || name[0] != '#' || strlen(name) < 2 || strlen(name) > 31) return -1;
    for(int i = 0; i < MC_MAX_CHANNELS; i++) {
        if(mc.channels[i].used && !strcasecmp(mc.channels[i].name, name)) return i;
        if(!mc.channels[i].used && idx < 0) idx = i;
    }
    if(idx < 0) return -1;
    uint8_t b[50], h[32];
    memset(b, 0, sizeof(b));
    b[0] = CMD_SET_CHANNEL; b[1] = idx;
    memcpy(b + 2, name, strlen(name));
    mc_sha256(h, name, strlen(name));               /* hashtag channels: key = SHA-256("#name")[0..15] */
    memcpy(b + 34, h, 16);
    q_push(b, 50);
    return idx;
}

void mc_leave_channel(int chan)
{
    if(chan < 0 || chan >= MC_MAX_CHANNELS) return;
    uint8_t b[50];
    memset(b, 0, sizeof(b));
    b[0] = CMD_SET_CHANNEL; b[1] = chan;
    q_push(b, 50);
}

/* ------------------------------------------------------------ region discovery
 * Repeaters answer an anonymous "regions" request (ANON_REQ_TYPE_REGIONS)
 * sent along a direct path: we ask those whose path we know, one at a time. */
/* A repeater answers the regions request only when it comes along a direct
 * route, and replies along the path we give. As on the T-Watch Ultra, only the
 * repeaters reachable that way are asked, nothing is flooded:
 *   - the contact's path (learnt by an exchange): reply path = it, reversed;
 *   - else the path of its last advert heard by the radio (CMD_GET_ADVERT_PATH,
 *     origin -> us): reply path = it, route there = it reversed (written to the
 *     radio's contact, which had none: the request follows the stored path);
 *   - else not asked (a 0-hop request only reaches the neighbours).
 * At most DISC_MAX, the shortest first, one every DISC_GAP_MS; the answers are
 * awaited DISC_WAIT_MS after the last. */
#define DISC_MAX     12
#define DISC_GAP_MS  1500
#define DISC_WAIT_MS 15000

typedef struct { uint8_t key[32]; uint8_t len; uint8_t path[64]; uint8_t from_advert; uint32_t tag; } disc_t;
static disc_t disc[DISC_MAX];
static int disc_n, disc_next_i;
static uint8_t disc_pend[64][32];             /* repeaters whose advert path is asked to the radio */
static int disc_npend, disc_ipend;
static uint32_t disc_at;

static mc_contact_t *contact_by_key(const uint8_t *key)
{
    for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, key, 32)) return &mc.contacts[i];
    return 0;
}

static int path_ok(uint8_t pl) { return pl != 0xFF && (pl >> 6) != 3 && (pl & 63) * ((pl >> 6) + 1) <= 64; }

static void path_reverse(uint8_t *dst, const uint8_t *src, uint8_t pl)
{
    int sz = (pl >> 6) + 1, hops = pl & 63;
    for(int h = 0; h < hops; h++) memcpy(dst + h * sz, src + (hops - 1 - h) * sz, sz);
}

/* a candidate: kept if there is room, or if shorter than the longest kept */
static void disc_cand(const uint8_t *key, uint8_t pl, const uint8_t *out, int from_advert)
{
    int k = disc_n;
    if(disc_n == DISC_MAX) {
        int w = 0;
        for(int i = 1; i < disc_n; i++) if((disc[i].len & 63) > (disc[w].len & 63)) w = i;
        if((disc[w].len & 63) <= (pl & 63)) return;
        k = w;
    } else disc_n++;
    disc_t *d = &disc[k];
    memset(d, 0, sizeof(*d));
    memcpy(d->key, key, 32); d->len = pl; d->from_advert = from_advert;
    memcpy(d->path, out, (pl & 63) * ((pl >> 6) + 1));
}

/* RESP_ADVERT_PATH: [22, their timestamp 4, path_len, path (origin -> us)] */
static void disc_advert_path(const uint8_t *key, const uint8_t *f, int len)
{
    if(!mc.disc_active || mc.disc_phase || len < 6 || !path_ok(f[5])) return;
    uint8_t pl = f[5], out[64];
    if(6 + (pl & 63) * ((pl >> 6) + 1) > len) return;
    path_reverse(out, f + 6, pl);
    disc_cand(key, pl, out, 1);
}

static int disc_cmp(const void *a, const void *b)
{
    const disc_t *x = a, *y = b;
    if(x->from_advert != y->from_advert) return x->from_advert - y->from_advert;   /* learnt paths first */
    return (x->len & 63) - (y->len & 63);
}

static void disc_end(void)
{
    mc.disc_active = 0;
    regions_save();
    mc.gen++;
}

static void disc_send(disc_t *d)
{
    mc_contact_t *ct = contact_by_key(d->key);
    if(!ct) return;
    if(d->from_advert && ct->path_len == 0xFF) {    /* the radio's contact gets the route */
        ct->path_len = d->len;
        memset(ct->out_path, 0, sizeof(ct->out_path));
        memcpy(ct->out_path, d->path, (d->len & 63) * ((d->len >> 6) + 1));
        uint8_t b[1 + 32 + 3 + 64 + 32 + 12];
        int n = 0;
        b[n++] = CMD_ADD_UPDATE_CONTACT;
        memcpy(b + n, ct->key, 32); n += 32;
        b[n++] = ct->type; b[n++] = ct->flags; b[n++] = ct->path_len;
        memcpy(b + n, ct->out_path, 64); n += 64;
        memset(b + n, 0, 32); memcpy(b + n, ct->name, strlen(ct->name) < 32 ? strlen(ct->name) : 32); n += 32;
        wr32(b + n, ct->last_advert); n += 4;
        wr32(b + n, (uint32_t)ct->lat); n += 4;
        wr32(b + n, (uint32_t)ct->lon); n += 4;
        q_push(b, n);
    }
    uint8_t b[1 + 32 + 2 + 64];
    int hops = d->len & 63, hsz = (d->len >> 6) + 1, n = 0;
    b[n++] = CMD_SEND_ANON_REQ;
    memcpy(b + n, d->key, 32); n += 32;
    b[n++] = 0x01;                               /* ANON_REQ_TYPE_REGIONS */
    b[n++] = d->len;                             /* reply path: the route there, reversed */
    for(int h = hops - 1; h >= 0; h--) { memcpy(b + n, d->path + h * hsz, hsz); n += hsz; }
    q_push(b, n);
}

/* RESP_SENT of a regions request: its tag, to match the answer (the radio
 * passes on the answers of earlier requests too, same layout) */
static void disc_sent(uint32_t tag)
{
    for(int i = 0; i < disc_next_i; i++) if(!disc[i].tag) { disc[i].tag = tag; return; }
}

static void disc_tick(uint32_t now)
{
    if(mc.disc_phase == 0) {                     /* advert paths, one question at a time (no radio traffic) */
        if(q_has(CMD_GET_ADVERT_PATH)) return;
        if(disc_ipend < disc_npend) {
            uint8_t b[2 + 32] = { CMD_GET_ADVERT_PATH, 0 };
            memcpy(b + 2, disc_pend[disc_ipend++], 32);
            q_push(b, sizeof(b));
            return;
        }
        qsort(disc, disc_n, sizeof(disc[0]), disc_cmp);
        mc.disc_phase = 1; mc.disc_total = disc_n; disc_next_i = 0; disc_at = now;
        mc.gen++;
        if(!disc_n) disc_end();
        return;
    }
    if((int32_t)(now - disc_at) < 0) return;
    if(disc_next_i < disc_n) {
        disc_send(&disc[disc_next_i++]);
        mc.disc_done = disc_next_i;
        disc_at = now + (disc_next_i < disc_n ? DISC_GAP_MS : DISC_WAIT_MS);
        mc.gen++;
    } else disc_end();                           /* the wait after the last one is over */
}

static void disc_answer(uint32_t tag, const uint8_t *d, int n)     /* d: their clock (4), then "name,name," */
{
    char names[200];
    int k;
    if(!mc.disc_active || !tag || n < 4) return;
    for(k = 0; k < disc_n; k++) if(disc[k].tag == tag) break;
    if(k == disc_n) return;
    disc[k].tag = 0;                                 /* once */
    n -= 4; if(n > (int)sizeof(names) - 1) n = sizeof(names) - 1;
    memcpy(names, d + 4, n); names[n] = 0;
    for(char *p = names; *p; ) {
        char *e = strchr(p, ',');
        if(e) *e = 0;
        int i = mc_region_add(p, MC_RG_REPEATER);
        if(i >= 0) mc.regions[i].nrep++;
        if(!e) break;
        p = e + 1;
    }
    mc.disc_answers++;
    mc.gen++;
    if(mc.disc_answers == disc_n && disc_next_i == disc_n) disc_end();   /* all in: no need to wait */
}

void mc_discover_regions(void)
{
    if(!mc.connected || mc.disc_active) return;
    disc_n = 0; disc_npend = 0; disc_ipend = 0; disc_next_i = 0;
    mc.disc_reps = 0;
    for(int i = 0; i < mc.ncontacts; i++) {
        mc_contact_t *c = &mc.contacts[i];
        if(c->type != MC_T_REPEATER) continue;
        mc.disc_reps++;
        if(path_ok(c->path_len)) disc_cand(c->key, c->path_len, c->out_path, 0);
        else if(disc_npend < 64) memcpy(disc_pend[disc_npend++], c->key, 32);
    }
    for(int i = 0; i < mc.nregions; i++) mc.regions[i].nrep = 0;
    mc.disc_active = 1; mc.disc_phase = 0; mc.disc_done = 0; mc.disc_total = 0; mc.disc_answers = 0;
    mc.gen++;
}

/* ------------------------------------------------------------ neighbours
 * Node discovery (as the phone apps): a zero-hop control packet
 * [0x80 | prefix_only, type filter, tag 4, since 4]; repeaters in range answer
 * after a random delay with [0x90 | type, their SNR, tag 4, public key 32],
 * pushed by the radio as PUSH_CONTROL_DATA [0x8E, snr, rssi, path_len, data].
 * Nothing is flooded. A repeater not in the contacts yet is added to the
 * radio (direct path, temporary name until its advert). */
static uint32_t nb_tag, nb_until;

void mc_discover_neighbours(void)
{
    if(!mc.connected) return;
    uint8_t b[1 + 10];
    nb_tag = (tt_ms() * 2654435761u) ^ now_utc();
    if(!nb_tag) nb_tag = 1;
    b[0] = CMD_SEND_CONTROL_DATA;
    b[1] = 0x80;                                     /* NODE_DISCOVER_REQ, whole keys */
    b[2] = 1 << MC_T_REPEATER;
    wr32(b + 3, nb_tag);
    wr32(b + 7, 0);                                  /* since: all */
    q_push(b, sizeof(b));
    nb_until = tt_ms() + 30000;
    mc.nb_active = 1; mc.nb_found = 0; mc.nb_new = 0;
    mc.gen++;
}

static void nb_answer(const uint8_t *f, int len)
{
    const uint8_t *d = f + 4;
    int n = len - 4;
    if(!mc.nb_active || n < 6 + 32 || (d[0] & 0xF0) != 0x90 || rd32(d + 2) != nb_tag) return;
    const uint8_t *key = d + 6;
    if(!memcmp(key, mc.self_key, 32)) return;
    mc_contact_t *ct = 0;
    for(int i = 0; i < mc.ncontacts; i++) if(!memcmp(mc.contacts[i].key, key, 32)) ct = &mc.contacts[i];
    if(ct && ct->nb_at && ct->nb_at == now_utc()) return;
    int add = !ct, set_path = ct && ct->path_len == 0xFF;
    if(add) {
        if(mc.ncontacts >= MC_MAX_CONTACTS) return;
        ct = &mc.contacts[mc.ncontacts++];
        memset(ct, 0, sizeof(*ct));
        memcpy(ct->key, key, 32);
        ct->type = d[0] & 0x0F ? d[0] & 0x0F : MC_T_REPEATER;
        snprintf(ct->name, sizeof(ct->name), TR("Relais %02x%02x%02x%02x", "Repeater %02x%02x%02x%02x"), key[0], key[1], key[2], key[3]);
        mc.nb_new++;
    }
    if(add || set_path) {                            /* in range: a direct route */
        ct->path_len = 0;
        memset(ct->out_path, 0, sizeof(ct->out_path));
        uint8_t b[1 + 32 + 3 + 64 + 32 + 12];
        int k = 0;
        b[k++] = CMD_ADD_UPDATE_CONTACT;
        memcpy(b + k, ct->key, 32); k += 32;
        b[k++] = ct->type; b[k++] = ct->flags; b[k++] = 0;
        memset(b + k, 0, 64); k += 64;
        memset(b + k, 0, 32); memcpy(b + k, ct->name, strlen(ct->name) < 32 ? strlen(ct->name) : 32); k += 32;
        wr32(b + k, ct->last_advert); k += 4;
        wr32(b + k, (uint32_t)ct->lat); k += 4;
        wr32(b + k, (uint32_t)ct->lon); k += 4;
        q_push(b, k);
    }
    ct->nb_snr4 = (int8_t)f[1];
    ct->nb_at = now_utc() ? now_utc() : 1;
    ct->heard = now_utc();
    mc.nb_found++;
    mc.gen++;
}

void mc_set_name(const char *name)
{
    uint8_t b[34];
    int n = strlen(name); if(n > 31) n = utf8_fit(name, 31);
    if(!n) return;
    b[0] = CMD_SET_ADVERT_NAME; memcpy(b + 1, name, n);
    q_push(b, 1 + n);
}

void mc_set_tx_power(int dbm) { uint8_t b[2] = { CMD_SET_RADIO_TX_POWER, (uint8_t)dbm }; q_push(b, 2); }

void mc_set_pin(uint32_t pin) { uint8_t b[5]; b[0] = CMD_SET_DEVICE_PIN; wr32(b + 1, pin); q_push(b, 5); }

void mc_reboot(void)
{
    uint8_t b[7] = { CMD_REBOOT, 'r', 'e', 'b', 'o', 'o', 't' };
    q_push(b, 7);
    mc.connected = 0;                          /* it comes back by itself: DEVICE_QUERY every 5 s */
    snprintf(mc.status, sizeof(mc.status), "%s", TR("redémarrage de la radio…", "restarting the radio…"));
    mc.gen++;
}

static void key_cmd(uint8_t code, const uint8_t *key32) { uint8_t b[33]; b[0] = code; memcpy(b + 1, key32, 32); q_push(b, 33); }
void mc_reset_path(const uint8_t *key32) { key_cmd(CMD_RESET_PATH, key32); }
void mc_remove_contact(const uint8_t *key32) { key_cmd(CMD_REMOVE_CONTACT, key32); }

static int32_t sent_lat, sent_lon;

static void send_position(void)
{
    uint8_t b[9];
    b[0] = CMD_SET_ADVERT_LATLON; wr32(b + 1, (uint32_t)gps.lat_e6); wr32(b + 5, (uint32_t)gps.lon_e6);
    q_push(b, 9);
    sent_lat = gps.lat_e6; sent_lon = gps.lon_e6; pos_at = tt_ms();
}

void mc_share_location(int on)
{
    uint8_t b[5] = { CMD_SET_OTHER_PARAMS, mc.manual_add, mc.telemetry, on ? 1 : 0, mc.multi_acks };
    q_push(b, 5);
    if(on && gps.valid) send_position();
}

/* region = flood scope: repeaters configured for a region only forward floods
 * carrying its transport code. Key = SHA-256("#name")[0..15], as MeshCore. */
void mc_set_region(const char *name)
{
    uint8_t b[1 + 31 + 16];
    char tag[34];
    while(name && *name == '#') name++;
    memset(b, 0, sizeof(b));
    b[0] = CMD_SET_DEFAULT_FLOOD_SCOPE;
    if(!name || !*name) { q_push(b, 1); return; }
    int n = strlen(name); if(n > 30) n = utf8_fit(name, 30);
    memcpy(b + 1, name, n);
    snprintf(tag, sizeof(tag), "#%.*s", n, name);
    uint8_t h[32];
    mc_sha256(h, tag, strlen(tag));
    memcpy(b + 32, h, 16);
    q_push(b, sizeof(b));
}

void mc_send_advert(int flood)
{
    uint8_t b[2] = { CMD_SEND_SELF_ADVERT, flood ? 1 : 0 };
    q_push(b, 2);
}

void mc_init(void)
{
    memset(&mc, 0, sizeof(mc));
    mc.batt_mv = -1;
    chan_iter = -1;
    hist_ready = 0;
    regions_load();
    chreg_load();
    snprintf(mc.status, sizeof(mc.status), "%s", TR("attente de la mémoire…", "waiting for memory…"));
}

void mc_poll(void)
{
    if(sim) return;
    uint32_t now = tt_ms();
    if(!hist_ready) {                              /* wait for the SD card, see HIST_WAIT_MS */
        static uint32_t t0, last;
        if(!t0) t0 = now | 1;
        if(now - last < 500) return;
        last = now;
        int sd = hw_sd_mounted();
        if(!sd && now - t0 < HIST_WAIT_MS) return;
        hist_ready = 1;
        if(sd) { hist_load(); hist_read_unread(); }
        else hist_late = 1;                        /* later, in mc_hist_check() */
        mc.gen++;
        port_open();
        open_retry = now;
        return;
    }
    {
        static uint32_t last_hc;
        if(now - last_hc > 1000) { last_hc = now; mc_hist_check(); }
    }
    if(fd < 0) {
        if(now - open_retry > 10000) { open_retry = now; port_open(); }
        return;
    }
    uint8_t b[256];
    for(int k = 0; k < 8; k++) {
        long n = tt_read(fd, b, sizeof(b));
        if(n <= 0) break;
        rx_bytes(b, n);
    }
    if(mc.syncing && (int32_t)(now - last_rx) > 10000) { mc.syncing = 0; mc.gen++; }   /* the end of the sync was lost */
    {   /* asleep without pm_deep_sleep() noticing: the wall clock jumped ahead of the monotonic one */
        static int64_t w0; static uint32_t m0;
        int64_t w = tz_now_utc();
        if(m0 && w0 > 1700000000 && w - w0 - (int64_t)((now - m0) / 1000) > 30) mc_resume();
        w0 = w; m0 = now | 1;
    }
    if(resume_at && now - resume_at > 4000) {      /* second try after waking, in case the first was lost */
        resume_at = 0;
        if(mc.connected) q_sync_next();
    }
    if(mc.disc_active) disc_tick(now);
    tele_tick(now);
    if(mc.nb_active && (int32_t)(now - nb_until) > 0) { mc.nb_active = 0; mc.gen++; }
    {
        static uint32_t last_flush, last_unread;
        if(now - last_flush > 1000) { last_flush = now; hist_flush(); }
        if(unread_dirty && now - last_unread > 5000) { last_unread = now; unread_dirty = 0; unread_save(); }
        static uint32_t last_rg, rg_heard;
        uint32_t h = 0;
        for(int i = 0; i < mc.nregions; i++) h += mc.regions[i].heard;
        if(h != rg_heard && now - last_rg > 600000) { last_rg = now; rg_heard = h; regions_save(); }   /* counters, every 10 min at most */
    }
    if(busy && now - busy_since > 3000) {          /* no answer */
        busy = 0;
        mc_msg_t *m = msg_by_seq(cur.msg_seq);
        if(m) { m->status = MC_ST_FAILED; mc.gen++; }
        if(cur.d[0] == CMD_GET_CHANNEL) chan_iter = -1;
        if(++timeouts >= 3 && mc.connected) {
            mc.connected = 0;
            q_clear();
            snprintf(mc.status, sizeof(mc.status), "%s", TR("radio perdue", "radio lost"));
            mc.gen++;
        }
    }
    if(!mc.connected) {
        if(!busy && !qlen && now - last_query > 5000) {
            last_query = now;
            uint8_t q2[2] = { CMD_DEVICE_QUERY, APP_PROTO_VER };
            q_push(q2, 2);
        }
    } else {
        if(now - last_batt > 30000) {              /* keep-alive, and the radio's battery */
            last_batt = now;
            if(!q_has(CMD_GET_BATT_AND_STORAGE)) q_cmd1(CMD_GET_BATT_AND_STORAGE);
            if(!tz_clock_valid()) q_cmd1(CMD_GET_DEVICE_TIME);     /* the radio may have learnt it since */
            static int beat;
            if(++beat >= 4 && !mc.syncing) { beat = 0; q_sync_next(); }  /* every 2 min: a lost MSG_WAITING push */
        }
        /* GPS time to the radio: as soon as our clock is on a GPS fix, then every 30 min */
        if(gps.valid && gps_clock_ms && tz_clock_valid() && (!time_push || now - time_push > 1800000)) {
            time_push = now | 1;
            uint8_t b[TIME_GPS_LEN] = { CMD_SET_DEVICE_TIME, 0, 0, 0, 0, 'G' };
            wr32(b + 1, now_utc());
            q_push(b, TIME_GPS_LEN);
        }
        /* our GPS position for the adverts: every 5 min if we moved more than ~100 m */
        if(settings.mesh_gps && gps.valid && (!pos_at || now - pos_at > 300000)) {
            long d = labs(gps.lat_e6 - sent_lat) + labs(gps.lon_e6 - sent_lon);
            if(!pos_at || d > 1000) send_position(); else pos_at = now;
        }
    }
    if(mc.connected) dm_retries();
    q_run();
}


/* ------------------------------------------------------------ telemetry
 * Repeaters, room servers and sensors answer requests only from a client in
 * their access list: log in first (blank password = guest on a repeater, or a
 * client already known), then the status (repeaters and rooms: counters,
 * noise floor...) and the telemetry (Cayenne LPP: battery, temperature, sensors).
 * One step at a time: each new request clears the radio's pending one. */
#define LOGINS_FILE "/mnt/flash/tt-mesh-ui.logins"

static mc_contact_t *contact_by_key(const uint8_t *key);

static int login_get(const uint8_t *key, char *pw, int n)
{
    char buf[2048], hex[13];
    pw[0] = 0;
    int len = tt_read_file(LOGINS_FILE, buf, sizeof(buf) - 1);
    if(len <= 0) return 0;
    buf[len] = 0;
    snprintf(hex, sizeof(hex), "%02x%02x%02x%02x%02x%02x", key[0], key[1], key[2], key[3], key[4], key[5]);
    for(char *p = buf; p && *p; ) {
        char *e = strchr(p, '\n'); if(e) *e = 0;
        if(!strncmp(p, hex, 12) && p[12] == ' ') { snprintf(pw, n, "%s", p + 13); return 1; }
        p = e ? e + 1 : 0;
    }
    return 0;
}

static void login_put(const uint8_t *key, const char *pw)
{
    char buf[2048], out[2048 + 64], hex[13];
    int len = tt_read_file(LOGINS_FILE, buf, sizeof(buf) - 1), o = 0;
    buf[len > 0 ? len : 0] = 0;
    snprintf(hex, sizeof(hex), "%02x%02x%02x%02x%02x%02x", key[0], key[1], key[2], key[3], key[4], key[5]);
    for(char *p = buf; p && *p; ) {
        char *e = strchr(p, '\n'); if(e) *e = 0;
        if(strncmp(p, hex, 12) && *p) o += snprintf(out + o, sizeof(out) - o, "%s\n", p);
        p = e ? e + 1 : 0;
        if(o > (int)sizeof(buf) - 80) break;     /* keep the newest that fit */
    }
    if(pw && *pw) o += snprintf(out + o, sizeof(out) - o, "%s %s\n", hex, pw);
    int fd2 = tt_open(LOGINS_FILE, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd2 >= 0) { tt_write(fd2, out, o); tt_close(fd2); tt_sync(); }
}

static char tele_pw[16];

static void tele_step(int st)
{
    mc_tele_t *t = &mc.tele;
    uint8_t b[1 + 32 + 16];
    t->state = st; t->gen++; mc.gen++;
    t->deadline = tt_ms() + 8000;                  /* until RESP_SENT gives the radio's estimate */
    if(st == MC_TL_LOGIN) {
        int n = strlen(tele_pw);
        b[0] = CMD_SEND_LOGIN; memcpy(b + 1, t->key, 32); memcpy(b + 33, tele_pw, n);
        q_push(b, 33 + n);
    } else if(st == MC_TL_STATUS) {
        b[0] = CMD_SEND_STATUS_REQ; memcpy(b + 1, t->key, 32);
        q_push(b, 33);
    } else if(st == MC_TL_TELEM) {
        b[0] = CMD_SEND_TELEMETRY_REQ; b[1] = b[2] = b[3] = 0; memcpy(b + 4, t->key, 32);
        q_push(b, 36);
    }
}

static int tele_wants_status(void)
{
    mc_contact_t *c = contact_by_key(mc.tele.key);
    return c && (c->type == MC_T_REPEATER || c->type == MC_T_ROOM);
}

void mc_tele_request(const uint8_t *key32, const char *password)
{
    mc_tele_t *t = &mc.tele;
    uint32_t g = t->gen;
    memset(t, 0, sizeof(*t));
    t->gen = g + 1;
    memcpy(t->key, key32, 32);
    if(!mc.connected) { t->state = MC_TL_FAILED; mc.gen++; return; }
    if(password) snprintf(tele_pw, sizeof(tele_pw), "%s", password);
    else login_get(key32, tele_pw, sizeof(tele_pw));
    mc_contact_t *c = contact_by_key(key32);
    if(c && c->type == MC_T_CHAT) tele_step(MC_TL_TELEM);   /* a companion: no login */
    else tele_step(MC_TL_LOGIN);
}

void mc_tele_cancel(void) { if(mc.tele.state < MC_TL_DONE) { mc.tele.state = MC_TL_IDLE; mc.tele.gen++; } }

static void tele_sent(uint32_t est)
{
    mc_tele_t *t = &mc.tele;
    if(t->state < MC_TL_LOGIN || t->state > MC_TL_TELEM) return;
    if(est < 3000) est = 3000;
    if(est > 40000) est = 40000;
    t->deadline = tt_ms() + est + est / 2 + 2000;
}

static void tele_fail(int st)
{
    mc_tele_t *t = &mc.tele;
    if(t->state < MC_TL_LOGIN || t->state > MC_TL_TELEM) return;
    /* a step lost after some answers: keep what came */
    if(st == MC_TL_FAILED && t->state == MC_TL_STATUS) { tele_step(MC_TL_TELEM); return; }
    if(st == MC_TL_FAILED && t->state == MC_TL_TELEM && t->have_status) st = MC_TL_DONE;
    t->state = st; t->gen++; mc.gen++;
}

static int tele_mine(const uint8_t *f, int len) { return len >= 8 && !memcmp(f + 2, mc.tele.key, 6); }

static void tele_login(const uint8_t *f, int len, int ok)
{
    mc_tele_t *t = &mc.tele;
    if(t->state != MC_TL_LOGIN || !tele_mine(f, len)) return;
    t->at = tt_ms();
    if(!ok) { tele_fail(MC_TL_DENIED); return; }
    t->is_admin = f[1] & 1;
    if(tele_pw[0]) login_put(t->key, tele_pw);      /* it worked: next time without asking */
    tele_step(tele_wants_status() ? MC_TL_STATUS : MC_TL_TELEM);
}

static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* PUSH_STATUS_RESPONSE: [0x87, 0, prefix 6, RepeaterStats (little-endian, older firmwares shorter)] */
static void tele_status(const uint8_t *f, int len)
{
    mc_tele_t *t = &mc.tele;
    if(t->state != MC_TL_STATUS || !tele_mine(f, len)) return;
    const uint8_t *d = f + 8;
    int n = len - 8;
    mc_status_t *s = &t->st;
    memset(s, 0, sizeof(*s));
    s->n = n > 255 ? 255 : n;
    if(n >= 2)  s->batt_mv = rd16(d);
    if(n >= 4)  s->tx_queue = rd16(d + 2);
    if(n >= 6)  s->noise_floor = (int16_t)rd16(d + 4);
    if(n >= 8)  s->last_rssi = (int16_t)rd16(d + 6);
    if(n >= 12) s->recv = rd32(d + 8);
    if(n >= 16) s->sent = rd32(d + 12);
    if(n >= 20) s->air_tx_s = rd32(d + 16);
    if(n >= 24) s->uptime_s = rd32(d + 20);
    if(n >= 40) { s->sent_flood = rd32(d + 24); s->sent_direct = rd32(d + 28); s->recv_flood = rd32(d + 32); s->recv_direct = rd32(d + 36); }
    if(n >= 42) s->err_events = rd16(d + 40);
    if(n >= 44) s->last_snr4 = (int16_t)rd16(d + 42);
    if(n >= 48) { s->dup_direct = rd16(d + 44); s->dup_flood = rd16(d + 46); }
    if(n >= 52) s->air_rx_s = rd32(d + 48);
    if(n >= 56) s->recv_errors = rd32(d + 52);
    t->have_status = 1; t->at = tt_ms();
    tele_step(MC_TL_TELEM);
}

/* PUSH_TELEMETRY_RESPONSE: [0x8B, 0, prefix 6, Cayenne LPP] */
static void tele_lpp(const uint8_t *f, int len)
{
    mc_tele_t *t = &mc.tele;
    if(t->state != MC_TL_TELEM || !tele_mine(f, len)) return;
    int n = len - 8;
    if(n > (int)sizeof(t->lpp)) n = sizeof(t->lpp);
    memcpy(t->lpp, f + 8, n); t->lpp_len = n;
    t->have_lpp = 1; t->at = tt_ms();
    t->state = MC_TL_DONE; t->gen++; mc.gen++;
}

static void tele_tick(uint32_t now)
{
    mc_tele_t *t = &mc.tele;
    if(t->state >= MC_TL_LOGIN && t->state <= MC_TL_TELEM && (int32_t)(now - t->deadline) > 0) tele_fail(MC_TL_FAILED);
}

/* ------------------------------------------------------------ simulator */

int mc_sim_dev(void)
{
    if(tt_read_file("/tmp/mc-sim-dev", dev, sizeof(dev)) <= 0) { strcpy(dev, MC_DEV); return 0; }
    if(fd >= 0) tt_close(fd);
    hist_ready = 1;
    if(hw_sd_mounted()) hist_load();
    port_open();
    return fd >= 0;
}

static void sim_contact(const char *name, int type, int path, uint8_t k0, int32_t lat, int32_t lon, uint32_t adv)
{
    uint8_t f[148];
    memset(f, 0, sizeof(f));
    f[0] = RESP_CONTACT;
    for(int i = 0; i < 32; i++) f[1 + i] = k0 + i;
    f[33] = type; f[35] = (uint8_t)path;
    strncpy((char *)f + 100, name, 32);
    wr32(f + 132, adv); wr32(f + 136, lat); wr32(f + 140, lon);
    on_frame(f, sizeof(f));
}

static void sim_chan(int idx, const char *name)
{
    uint8_t f[50];
    memset(f, 0, sizeof(f));
    f[0] = RESP_CHANNEL_INFO; f[1] = idx;
    strncpy((char *)f + 2, name, 32);
    on_frame(f, sizeof(f));
}

static void sim_cmsg(int chan, uint32_t ts, int hops, const char *text)
{
    uint8_t f[FRAME_MAX];
    int n = strlen(text);
    f[0] = RESP_CHANNEL_MSG_V3; f[1] = 22; f[2] = f[3] = 0;
    f[4] = chan; f[5] = hops; f[6] = 0; wr32(f + 7, ts);
    memcpy(f + 11, text, n);
    on_frame(f, 11 + n);
}

void mc_sim(void)
{
    sim = 1;
    if(fd >= 0) { tt_close(fd); fd = -1; }
    memset(&mc, 0, sizeof(mc));
    mc.nmsgs = 0; mhead = 0; mseq = 0;
    uint8_t f[80];
    memset(f, 0, sizeof(f));
    f[0] = RESP_DEVICE_INFO; f[1] = 9;
    wr32(f + 4, 123456);
    strcpy((char *)f + 20, "ProMicro nRF52840");
    strcpy((char *)f + 60, "v1.19.0");
    on_frame(f, 80);
    qlen = 0; busy = 0;
    uint8_t s[70];
    memset(s, 0, sizeof(s));
    s[0] = RESP_SELF_INFO; s[1] = 1; s[2] = 22; s[3] = 22;
    wr32(s + 48, 869618); wr32(s + 52, 62500); s[56] = 8; s[57] = 8;
    memcpy(s + 58, "TomTom XL", 9);
    on_frame(s, 67);
    uint32_t t = 1797327312u;
    sim_contact(TR("Relais Mont-de-Marsan", "Oak Hill repeater"), MC_T_REPEATER, 0, 0x10, 43890000, -500000, t - 600);
    sim_contact(TR("Répéteur Dax", "Harbour repeater"), MC_T_REPEATER, 0x42, 0x20, 43710000, -1050000, t - 7200);
    sim_contact("Alice", MC_T_CHAT, 1, 0x30, 0, 0, t - 300);
    sim_contact("Bob 📡", MC_T_CHAT, -1, 0x40, 44000000, -600000, t - 90000);
    sim_contact(TR("Salon Landes", "Valley room"), MC_T_ROOM, 0x43, 0x50, 0, 0, t - 3600);
    f[0] = RESP_END_OF_CONTACTS; on_frame(f, 5);
    sim_chan(0, "Public");
    sim_chan(1, TR("#landes", "#valley"));
    sim_chan(2, "#test");
    sim_cmsg(0, t - 3000, 0x43, TR("Alice: Bonjour à tous, quelqu'un reçoit depuis Dax ?", "Alice: Hello all, does anyone copy from the harbour?"));
    sim_cmsg(0, t - 2900, 0x42, TR("Bob 📡: Oui, 2 sauts via le relais, signal correct", "Bob 📡: Yes, 2 hops through the repeater, good signal"));
    sim_cmsg(0, t - 1200, 0xFF, TR("Carole: Test depuis la côte, à plus tard", "Carole: Test from the coast, see you later"));
    sim_cmsg(1, t - 600, 2, TR("Alice: Rendez-vous samedi au marché ?", "Alice: Meet at the market on Saturday?"));
    sim_cmsg(0, t - 500, 0x41, TR("Bob 📡: En famille 👨‍👩‍👧 à la fête 🏳️‍🌈 du village 🇫🇷, table 4️⃣ 👍🏽",
                             "Bob 📡: With the family 👨‍👩‍👧 at the village fair 🏳️‍🌈 🇬🇧, table 4️⃣ 👍🏽"));
    mc_conv_t c = { 0, 0, { 0 } };
    mc_send_text(&c, TR("Reçu fort et clair depuis le TomTom 👍", "Loud and clear on the TomTom 👍"));
    { mc_msg_t *m = &msgs[(mhead + MC_MAX_MSGS - 1) % MC_MAX_MSGS]; m->repeats = 3; m->rep_hops = 1; m->rep_snr4 = 24; }
    mc.region_ok = 1; strcpy(mc.region, TR("landes", "valley"));
    mc.channels[1].unread = 1;
    mc.contacts[2].heard = t - 120;
    mc.batt_mv = 4012;
    sim_cmsg(0, t - 30, 1, TR("Alice: Super, ça marche aussi en UART !", "Alice: Great, it works over UART too!"));
    mc.channels[0].unread = 0;
    /* regions: the radio's, announced by repeaters, heard */
    int r;
    r = mc_region_add(TR("landes", "valley"), MC_RG_RADIO | MC_RG_REPEATER); mc.regions[r].nrep = 3; mc.regions[r].heard = 12;
    r = mc_region_add(TR("fr", "uk"), MC_RG_REPEATER); mc.regions[r].nrep = 5; mc.regions[r].heard = 41;
    r = mc_region_add(TR("bearn", "coast"), MC_RG_HEARD); mc.regions[r].heard = 2;
    mc.disc_total = 2; mc.disc_done = 2; mc.disc_answers = 2;
    mc_set_chan_region(1, TR("landes", "valley"));
    for(int i = 0; i < mc.nmsgs; i++) {
        mc_msg_t *m = &msgs[(mhead + MC_MAX_MSGS - mc.nmsgs + i) % MC_MAX_MSGS];
        if(!m->out && !m->conv.is_dm) m->region = m->conv.chan == 1 ? 2 : m->hops == 0x42 ? MC_REG_OTHER : 3;
    }
    /* a long conversation, partly unread */
    static const char *const who[] = { "Alice", "Bob 📡", "Carole", "David" };
    static const char *const say_en[] = { "Does anyone hear the harbour repeater?", "Yes, 2 hops, good SNR 👍",
        "Range test from the beach 🌊", "Got it, thanks!", "Putting up a solar repeater this weekend ☀",
        "Which antenna?", "A 868 MHz 5 dBi, on the roof", "Received fine from Oak Hill" };
    static const char *const say[] = { "Quelqu'un capte le relais de Dax ?", "Oui, 2 sauts, SNR correct 👍",
        "Test de portée depuis la plage 🌊", "Reçu, merci !", "Je monte un répéteur solaire ce week-end ☀",
        "Quelle antenne ?", "Une 868 MHz 5 dBi, sur le toit", "Bien reçu depuis Mont-de-Marsan" };
    for(int i = 0; i < 90; i++) {
        char b[160];
        snprintf(b, sizeof(b), "%s: %s (%d)", who[i % 4], TR(say, say_en)[i % 8], i + 1);
        sim_cmsg(2, t - 200000 + i * 2100, i % 3, b);
        mc_msg_t *m = &msgs[(mhead + MC_MAX_MSGS - 1) % MC_MAX_MSGS];
        m->region = i % 5 == 0 ? MC_REG_OTHER : 3;
    }
    mc.channels[2].unread = 25;
    mc.syncing = 0;
    mc.ble_ctl = 1; mc.ble_on = 1;
    mc.rtime_gps_at = t - 900;
}

/* simulator: the answers of the first repeater to a telemetry request */
void mc_sim_tele(void)
{
    mc_tele_t *t = &mc.tele;
    memset(t, 0, sizeof(*t));
    memcpy(t->key, mc.contacts[0].key, 32);
    t->state = MC_TL_STATUS;
    uint8_t f[8 + 56];
    memset(f, 0, sizeof(f));
    f[0] = PUSH_STATUS_RESPONSE; memcpy(f + 2, t->key, 6);
    uint8_t *d = f + 8;
    d[0] = 4087 & 0xFF; d[1] = 4087 >> 8;                 /* 4,087 V */
    d[2] = 0;
    d[4] = (uint8_t)-112; d[5] = 0xFF;                     /* noise floor -112 dBm */
    d[6] = (uint8_t)-87; d[7] = 0xFF;                      /* RSSI -87 dBm */
    wr32(d + 8, 18342); wr32(d + 12, 9411); wr32(d + 16, 2730); wr32(d + 20, 5 * 86400 + 7 * 3600 + 1200);
    wr32(d + 24, 6120); wr32(d + 28, 3291); wr32(d + 32, 13980); wr32(d + 36, 4362);
    d[42] = 30;                                            /* SNR 7,5 dB */
    d[44] = 12; d[46] = 0x88; d[47] = 0x01;
    wr32(d + 48, 9140);
    on_frame(f, sizeof(f));
    static const uint8_t lpp[] = { 1, 116, 0x01, 0x9C, 1, 103, 0x00, 0xB9, 2, 104, 122, 2, 115, 0x27, 0x94 };
    uint8_t g[8 + sizeof(lpp)];
    memset(g, 0, 8);
    g[0] = PUSH_TELEMETRY_RESPONSE; memcpy(g + 2, t->key, 6);
    memcpy(g + 8, lpp, sizeof(lpp));
    on_frame(g, sizeof(g));
    qlen = 0; busy = 0;
}
