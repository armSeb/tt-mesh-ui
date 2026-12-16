/*
 * mc.h - MeshCore companion radio on a serial port (/dev/ttySAC0, 115200 8N1).
 *
 * Talks the MeshCore "companion" protocol (the one the phone apps use over BLE
 * or USB) to a radio running examples/companion_radio built with SERIAL_RX/TX
 * (see meshcore/ in this repository). Frames: '<' len16(LE) payload to the
 * radio, '>' len16(LE) payload from it.
 *
 * mc_poll() is called from the main loop; it reads the port, answers pushes,
 * sends the queued commands one at a time and keeps the tables below up to
 * date. The UI only reads them and watches mc.gen.
 */
#ifndef MC_H
#define MC_H
#include <stdint.h>

#define MC_DEV          "/dev/ttySAC0"
#define MC_MAX_CONTACTS 350
#define MC_MAX_CHANNELS 40
#define MC_MAX_MSGS     400
#define MC_TEXT_MAX     168
#define MC_DM_TRIES     3       /* sends of a private message before giving up (last one in flood) */

/* contact types (adv_type) */
#define MC_T_CHAT     1
#define MC_T_REPEATER 2
#define MC_T_ROOM     3
#define MC_T_SENSOR   4

#define MC_HOPS_UNKNOWN 0xFE   /* mc_msg_t.hops of a message read back from the history */

typedef struct {
    uint8_t  key[32];
    uint8_t  type;
    uint8_t  flags;
    uint8_t  path_len;        /* MeshCore encoding: bits 0-5 hops, 6-7 hash size-1; 0xFF = unknown (flood) */
    char     name[33];
    uint32_t last_advert;     /* sender's clock, seconds */
    int32_t  lat, lon;        /* 1e-6 degrees, 0 = none */
    uint32_t heard;           /* our clock (UTC) when last heard, 0 = never this session */
    uint16_t unread;
} mc_contact_t;

typedef struct {
    char     name[33];
    uint8_t  used;
    uint16_t unread;
} mc_channel_t;

/* a conversation: a channel (index) or a contact (6-byte key prefix) */
typedef struct {
    uint8_t is_dm;
    uint8_t chan;
    uint8_t key[6];
} mc_conv_t;

enum { MC_ST_NONE, MC_ST_SENDING, MC_ST_SENT, MC_ST_DELIVERED, MC_ST_FAILED };

typedef struct {
    mc_conv_t conv;
    uint32_t  seq;            /* unique, increasing */
    uint32_t  ts;             /* UTC seconds */
    uint8_t   out;            /* sent by us */
    uint8_t   status;         /* MC_ST_* for our messages */
    int8_t    snr4;           /* SNR x4, received messages */
    uint8_t   hops;           /* 0xFF = direct */
    uint8_t   mention;        /* received, names us (@[name]) */
    uint32_t  ack;            /* expected ACK tag (DM) */
    uint8_t   attempt;        /* DM: sends so far - 1 (0..MC_DM_TRIES-1) */
    uint8_t   flood;          /* DM: last send was flood (no known path) */
    uint16_t  rtt_ms;         /* DM: time to the ACK */
    uint8_t   repeats;        /* channel: copies heard from repeaters */
    uint8_t   rep_hops;       /* channel: fewest hops among them */
    int8_t    rep_snr4;       /* channel: best SNR x4 among them */
    uint32_t  timeout_at;     /* DM: tt_ms() after which we send again */
    char      from[33];
    char      text[MC_TEXT_MAX + 1];
} mc_msg_t;

typedef struct {
    int      connected;
    uint32_t gen;             /* bumped on every change the UI shows */
    char     name[33];        /* our node name */
    char     fw[24];          /* firmware version */
    char     model[41];
    uint32_t freq_khz, bw_hz;
    uint8_t  sf, cr, tx_power, max_tx;
    uint8_t  multi_acks, loc_policy, telemetry, manual_add;
    uint32_t ble_pin;
    int      batt_mv;         /* radio battery, -1 unknown */
    int      time_from_radio; /* our clock was set from the radio's */
    uint8_t  self_key[32];
    int      ncontacts;
    mc_contact_t contacts[MC_MAX_CONTACTS];
    mc_channel_t channels[MC_MAX_CHANNELS];
    int      nmsgs;           /* ring: oldest first via mc_msg_at() */
    char     status[64];      /* last event, for the UI */
    uint32_t rx_frames, tx_frames;
    char     region[32];      /* default flood scope, "" = none (whole mesh) */
    uint8_t  region_ok;       /* the radio answered (firmware knows regions) */
} mc_state_t;

extern mc_state_t mc;

void mc_init(void);
void mc_set_region(const char *name);           /* "" or NULL: no region */
void mc_poll(void);                              /* main loop, cheap when idle */
void mc_sim(void);                               /* simulator: canned radio */
int  mc_sim_dev(void);                           /* simulator: radio on the pty named in /tmp/mc-sim-dev */

const mc_msg_t *mc_msg_at(int i);                /* 0 = oldest */
int  mc_conv_eq(const mc_conv_t *a, const mc_conv_t *b);
void mc_conv_read(const mc_conv_t *c);           /* clear its unread counter */
int  mc_conv_last(const mc_conv_t *c);           /* index of its newest message, -1 none */
const char *mc_conv_name(const mc_conv_t *c);
mc_contact_t *mc_contact_by_prefix(const uint8_t *key6);

int  mc_text_room(const mc_conv_t *c);           /* bytes a message may hold */
int  mc_send_text(const mc_conv_t *c, const char *text);   /* 0 ok, -1 not connected / too long */
void mc_send_advert(int flood);
void mc_refresh(void);                           /* contacts + channels again */
void mc_set_name(const char *name);
void mc_set_tx_power(int dbm);
void mc_set_pin(uint32_t pin);                   /* 0 or 100000..999999, active after a reboot */
void mc_reboot(void);
void mc_share_location(int on);                  /* advert location policy + GPS position */
void mc_reset_path(const uint8_t *key32);
void mc_remove_contact(const uint8_t *key32);

/* called by mc.c for a new received message (app_mesh.c: sound) */
void mesh_notify(const mc_msg_t *m);

#endif
