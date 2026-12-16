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
#include "hw.h"
#include "tz.h"
#include "tt_sys.h"
#include "gps.h"
#include "mc_crypto.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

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
#define CMD_SET_DEFAULT_FLOOD_SCOPE 63
#define CMD_GET_DEFAULT_FLOOD_SCOPE 64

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

#define PUSH_ADVERT            0x80
#define PUSH_PATH_UPDATED      0x81
#define PUSH_SEND_CONFIRMED    0x82
#define PUSH_MSG_WAITING       0x83
#define PUSH_LOG_RX_DATA       0x88
#define PUSH_NEW_ADVERT        0x8A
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
    if(fd < 0) { snprintf(mc.status, sizeof(mc.status), "%s indisponible", dev); return; }
    struct mc_termios t;
    if(tt_ioctl(fd, TCGETS, (long)&t) < 0) memset(&t, 0, sizeof(t));
    t.c_iflag = 0; t.c_oflag = 0; t.c_lflag = 0;
    t.c_cflag = B115200 | CS8 | CREAD | CLOCAL;
    t.c_cc[5] = 0; t.c_cc[6] = 0;            /* VTIME, VMIN: non-blocking reads */
    tt_ioctl(fd, TCSETS, (long)&t);
    tt_ioctl(fd, TCFLSH, 2);                  /* TCIOFLUSH */
    snprintf(mc.status, sizeof(mc.status), "recherche de la radio…");
}

/* ------------------------------------------------------------ messages */

static int utf8_fit(const char *s, int n);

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
        snprintf(buf, sizeof(buf), "Canal %d", c->chan);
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
    if(u && *u) { *u = 0; mc.gen++; }
}

/* history file: one message per line, tab separated, appended as they come.
 * It is on the SD card (internal memory on the XL), which the start-up script
 * mounts in the background after the UI is running: the radio is opened only
 * once the card is there (or after HIST_WAIT_MS without card), so the history
 * is loaded first and nothing is written to the RAM disk under the mount
 * point. Messages wait in the radio's offline queue meanwhile. */
#define HIST_WAIT_MS 25000
#define HIST_MAX_BYTES (200 * 1024)
static int hist_ready;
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
        fprintf(f, "%lu\tc\t%d\t%d\t%s\t%s\n", (unsigned long)m->ts, m->conv.chan, m->out, from, text);
}

static void hist_append(const mc_msg_t *m)
{
    if(sim || !hist_ready || !hw_sd_mounted()) return;
    FILE *f = fopen(HIST_FILE, "a");
    if(!f) { tt_mkdir(APP_DIR, 0755); tt_mkdir(HIST_DIR, 0755); f = fopen(HIST_FILE, "a"); }
    if(!f) return;
    hist_write(f, m);
    fclose(f);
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

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static void hist_load(void)
{
    FILE *f = fopen(HIST_FILE, "r");
    if(!f) return;
    static char line[MC_TEXT_MAX + 96];
    while(fgets(line, sizeof(line), f)) {
        char *fld[6]; int n = 0;
        char *p = line;
        line[strcspn(line, "\n")] = 0;
        while(n < 6) { fld[n++] = p; p = strchr(p, '\t'); if(!p) break; *p++ = 0; }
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

/* ------------------------------------------------------------ repeats heard
 * The radio pushes every packet it hears (PUSH_LOG_RX_DATA). A repeater sending
 * one of our channel messages again is a group text (payload type 5) whose first
 * AES block, with the channel's secret, starts with our message's timestamp. */
static uint8_t ch_secret[MC_MAX_CHANNELS][16];

static void on_rx_log(const uint8_t *raw, int n, int8_t snr4)
{
    if(n < 3) return;
    uint8_t hdr = raw[0];
    int route = hdr & 3, type = hdr >> 2 & 15, i = 1;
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
            mc_aes128_decrypt(ch_secret[m->conv.chan], pt, ct);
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

static uint32_t pos_at;
static void on_connected(void)
{
    pos_at = 0;
    mc.connected = 1;
    timeouts = 0;
    snprintf(mc.status, sizeof(mc.status), "radio connectée");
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
    if(!dm && mc.name[0]) {                   /* replies from the apps start with @[name] */
        char tag[40];
        snprintf(tag, sizeof(tag), "@[%s]", mc.name);
        m->mention = strstr(m->text, tag) != 0;
    }
    uint16_t *u = conv_unread(&c);
    if(u) (*u)++;
    hist_append(m);
    if(!sim) mesh_notify(m);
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
            if(len >= 50) memcpy(ch_secret[f[1]], f + 34, 16);
            mc.gen++;
        }
        if(cmd == CMD_GET_CHANNEL && chan_iter >= 0) {
            if(++chan_iter < MC_MAX_CHANNELS) { uint8_t b[2] = { CMD_GET_CHANNEL, chan_iter }; q_push(b, 2); }
            else chan_iter = -1;
        }
        break;
    case RESP_CONTACT_MSG:    on_msg(f, len, 0, 1); q_cmd1(CMD_SYNC_NEXT_MESSAGE); break;
    case RESP_CONTACT_MSG_V3: on_msg(f, len, 1, 1); q_cmd1(CMD_SYNC_NEXT_MESSAGE); break;
    case RESP_CHANNEL_MSG:    on_msg(f, len, 0, 0); q_cmd1(CMD_SYNC_NEXT_MESSAGE); break;
    case RESP_CHANNEL_MSG_V3: on_msg(f, len, 1, 0); q_cmd1(CMD_SYNC_NEXT_MESSAGE); break;
    case RESP_CURR_TIME:
        if(len >= 5) {
            uint32_t t = rd32(f + 1);
            if(!tz_clock_valid() && !gps.valid && t > 1735689600u) {    /* radio's clock is plausible (> 2025) */
                struct tt_timeval tv = { (long)t, 0 };
                tt_settimeofday(&tv);
                snprintf(mc.status, sizeof(mc.status), "heure réglée par la radio");
                mc.time_from_radio = 1;
                mc.gen++;
            }
        }
        break;
    case RESP_BATT_AND_STORAGE:
        if(len >= 3) { mc.batt_mv = f[1] | f[2] << 8; mc.gen++; }
        break;
    case RESP_SENT:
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
        else if(cmd == CMD_SET_DEFAULT_FLOOD_SCOPE) {
            if(cur.len >= 48) strz(mc.region, cur.d + 1, 31); else mc.region[0] = 0;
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
        if(cmd == CMD_SEND_CHANNEL_TXT_MSG || cmd == CMD_SEND_TXT_MSG) {
            mc_msg_t *m = msg_by_seq(cur.msg_seq);
            if(m) { m->status = MC_ST_FAILED; mc.gen++; }
        }
        if(cmd == CMD_GET_CHANNEL) chan_iter = -1;     /* past the last channel */
        break;
    case RESP_DEFAULT_FLOOD_SCOPE:
        if(len >= 32) strz(mc.region, f + 1, 31); else mc.region[0] = 0;
        mc.region_ok = 1; mc.gen++;
        break;
    case PUSH_LOG_RX_DATA:
        if(len > 3) on_rx_log(f + 3, len - 3, (int8_t)f[1]);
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
    mc_msg_t *m = msg_add(c, ts, 1, mc.name[0] ? mc.name : "moi", text, tlen);
    m->status = MC_ST_SENDING;
    if(!mc.connected) { m->status = MC_ST_FAILED; return -1; }
    cmd_t *cm = c->is_dm ? dm_push(m) : q_push(b, n);
    if(!cm) { m->status = MC_ST_FAILED; return -1; }
    cm->msg_seq = mseq - 1;
    hist_append(m);
    if(sim) m->status = MC_ST_SENT;
    return 0;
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
    snprintf(mc.status, sizeof(mc.status), "redémarrage de la radio…");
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
    snprintf(mc.status, sizeof(mc.status), "attente de la mémoire…");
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
        if(sd) hist_load();
        mc.gen++;
        port_open();
        open_retry = now;
        return;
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
    if(busy && now - busy_since > 3000) {          /* no answer */
        busy = 0;
        mc_msg_t *m = msg_by_seq(cur.msg_seq);
        if(m) { m->status = MC_ST_FAILED; mc.gen++; }
        if(cur.d[0] == CMD_GET_CHANNEL) chan_iter = -1;
        if(++timeouts >= 3 && mc.connected) {
            mc.connected = 0;
            q_clear();
            snprintf(mc.status, sizeof(mc.status), "radio perdue");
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
        }
        if(gps.valid && tz_clock_valid() && now - time_push > 1800000) {   /* GPS time to the radio, every 30 min */
            time_push = now;
            uint8_t b[5]; b[0] = CMD_SET_DEVICE_TIME; wr32(b + 1, now_utc());
            q_push(b, 5);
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
    sim_contact("Relais Mont-de-Marsan", MC_T_REPEATER, 0, 0x10, 43890000, -500000, t - 600);
    sim_contact("Répéteur Dax", MC_T_REPEATER, 0x42, 0x20, 43710000, -1050000, t - 7200);
    sim_contact("Alice", MC_T_CHAT, 1, 0x30, 0, 0, t - 300);
    sim_contact("Bob 📡", MC_T_CHAT, -1, 0x40, 44000000, -600000, t - 90000);
    sim_contact("Salon Landes", MC_T_ROOM, 0x43, 0x50, 0, 0, t - 3600);
    f[0] = RESP_END_OF_CONTACTS; on_frame(f, 5);
    sim_chan(0, "Public");
    sim_chan(1, "#landes");
    sim_chan(2, "#test");
    sim_cmsg(0, t - 3000, 0x43, "Alice: Bonjour à tous, quelqu'un reçoit depuis Dax ?");
    sim_cmsg(0, t - 2900, 0x42, "Bob 📡: Oui, 2 sauts via le relais, signal correct");
    sim_cmsg(0, t - 1200, 0xFF, "Carole: Test depuis la côte, à plus tard");
    sim_cmsg(1, t - 600, 2, "Alice: Rendez-vous samedi au marché ?");
    sim_cmsg(0, t - 500, 0x41, "Bob 📡: En famille 👨‍👩‍👧 à la fête 🏳️‍🌈 du village 🇫🇷, table 4️⃣ 👍🏽");
    mc_conv_t c = { 0, 0, { 0 } };
    mc_send_text(&c, "Reçu fort et clair depuis le TomTom 👍");
    { mc_msg_t *m = &msgs[(mhead + MC_MAX_MSGS - 1) % MC_MAX_MSGS]; m->repeats = 3; m->rep_hops = 1; m->rep_snr4 = 24; }
    mc.region_ok = 1; strcpy(mc.region, "landes");
    mc.channels[1].unread = 1;
    mc.contacts[2].heard = t - 120;
    mc.batt_mv = 4012;
    sim_cmsg(0, t - 30, 1, "Alice: Super, ça marche aussi en UART !");
    mc.channels[0].unread = 0;
}
