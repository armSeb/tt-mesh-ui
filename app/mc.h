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
#define MC_MAX_MSGS     6000    /* in memory (~1,5 Mo); the history file keeps them across reboots */
#define MC_MAX_REGIONS  48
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
    uint8_t  out_path[64];    /* repeater hashes towards it (path_len says how many, and their size) */
    uint16_t unread;
    int8_t   nb_snr4;         /* neighbour discovery: SNR x4 of its answer */
    uint32_t nb_at;           /* our clock (UTC) of that answer, 0 = not found as a neighbour */
} mc_contact_t;

typedef struct {
    char     name[33];
    uint8_t  used;
    uint16_t unread;
    uint8_t  secret[16];
    uint8_t  hash;            /* first byte of SHA-256(secret): the channel's tag in packets */
} mc_channel_t;

/* a region (MeshCore flood scope): key = SHA-256("#name")[0..15] */
enum { MC_RG_USER = 1, MC_RG_RADIO = 2, MC_RG_REPEATER = 4, MC_RG_HEARD = 8 };
typedef struct {
    char     name[31];
    uint8_t  key[16];
    uint8_t  src;             /* MC_RG_* bits: where we know it from */
    uint16_t nrep;            /* repeaters that announced it */
    uint32_t heard;           /* packets heard with it */
} mc_region_t;

/* mc_msg_t.region */
#define MC_REG_UNKNOWN 0       /* not known (old message, synced from the radio's queue) */
#define MC_REG_NONE    1       /* sent without region */
#define MC_REG_OTHER   0xFF    /* with a region we do not know */
                               /* 2 + i: mc.regions[i] */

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
    uint8_t   region;         /* received channel message: MC_REG_* or 2 + region index */
    uint32_t  timeout_at;     /* DM: tt_ms() after which we send again */
    char      from[33];
    char      text[MC_TEXT_MAX + 1];
} mc_msg_t;

/* telemetry / status of a repeater, room server or sensor (one at a time) */
enum { MC_TL_IDLE, MC_TL_LOGIN, MC_TL_STATUS, MC_TL_TELEM, MC_TL_DONE, MC_TL_FAILED, MC_TL_DENIED };
typedef struct {
    uint16_t batt_mv, tx_queue;
    int16_t  noise_floor, last_rssi, last_snr4;
    uint32_t recv, sent, air_tx_s, uptime_s;
    uint32_t sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t err_events, dup_direct, dup_flood;
    uint32_t air_rx_s, recv_errors;
    uint8_t  n;               /* bytes received: older firmwares send fewer fields */
} mc_status_t;
typedef struct {
    uint8_t  key[32];
    uint8_t  state;           /* MC_TL_* */
    uint8_t  is_admin, login_tried;
    uint8_t  have_status, have_lpp;
    mc_status_t st;
    uint8_t  lpp[160];        /* Cayenne LPP: channel, type, value (big-endian) */
    int      lpp_len;
    uint32_t at;              /* tt_ms() of the last answer */
    uint32_t deadline;        /* tt_ms() after which the step has failed */
    uint32_t gen;
} mc_tele_t;

typedef struct {
    int      connected;
    uint32_t gen;             /* bumped on every change the UI shows */
    uint32_t reload;          /* bumped when the messages are read again (their seq change) */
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
    int      nregions;
    mc_region_t regions[MC_MAX_REGIONS];
    /* message sync (the radio's offline queue) */
    uint8_t  syncing;         /* SYNC_NEXT_MESSAGE loop running */
    int      sync_n;          /* messages received in this loop */
    uint32_t sync_since;      /* tt_ms() of its first message */
    /* region discovery: repeaters asked one after the other */
    uint8_t  disc_active;
    int      disc_done, disc_total, disc_answers;   /* asked so far, to ask (reachable directly), answers */
    int      disc_reps;       /* repeaters known */
    uint8_t  nb_active;       /* neighbour discovery: answers awaited */
    int      nb_found, nb_new;
    uint8_t  disc_phase;      /* 0: reading the advert paths from the radio, 1: asking */
    /* the radio's Bluetooth (CLI "get ble" / "set ble on|off", our firmware patch) */
    int8_t   ble_ctl;         /* -1 not asked yet, 0 not supported by the firmware, 1 supported */
    int8_t   ble_on;          /* -1 unknown */
    uint8_t  ble_slept;       /* we turned it off for the deep sleep */
    /* the radio's clock */
    uint32_t rtime_gps_at;    /* our UTC when the radio took our GPS time, 0 never */
    int32_t  rtime_ahead;     /* the radio's clock ahead of ours, seconds (refused: cannot go back) */
    mc_tele_t tele;
} mc_state_t;

extern mc_state_t mc;

void mc_init(void);
void mc_set_region(const char *name);           /* "" or NULL: no region */
int  mc_region_add(const char *name, int src);    /* index in mc.regions, -1 full */
int  mc_region_find(const char *name);
const char *mc_msg_region(const mc_msg_t *m);     /* "#name", "" none/unknown */
const char *mc_chan_region(int chan);            /* "" radio's default, "-" no region, else a name */
void mc_set_chan_region(int chan, const char *r);
void mc_discover_regions(void);
void mc_discover_neighbours(void);              /* 0-hop request: repeaters in range answer (60 s) */                  /* ask the repeaters with a known path */
int  mc_join_channel(const char *name);          /* "#name" channel (key from the name); index or -1 */
void mc_leave_channel(int chan);
int  mc_conv_unread(const mc_conv_t *c);
void mc_hist_check(void);                        /* history not read yet (card late, empty view): read it */
void mc_resume(void);                            /* back from deep sleep: fetch the waiting messages */
void mc_suspend(void);                           /* going to deep sleep: radio Bluetooth off if asked */
void mc_tele_request(const uint8_t *key32, const char *password);   /* NULL: saved one, or blank */
void mc_tele_cancel(void);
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
void mesh_sync_done(int n, int notable);         /* end of a sync of n more messages */

/* nodes, as shown by app_mesh.c and on the map */
const char *mesh_node_icon(const mc_contact_t *c);
uint32_t    mesh_node_color(const mc_contact_t *c);
void        mesh_node_sub(const mc_contact_t *c, char *d, int n);   /* "distance · last heard · type" */
void        mesh_open_node(mc_contact_t *c);     /* details page */

#endif
