/*
 * gps.c - GPS receiver on the TomTom ONE (SiRFstarIII on a S3C24xx UART)
 *
 * The UART is given by /proc/barcelona/gpsdev (ttySAC2 on most S3C2412 ONEs).
 * The receiver is powered by the kernel at boot. Depending on what the TomTom
 * firmware left it in, it talks NMEA at 4800 baud or SiRF binary at 57600.
 * We look for NMEA at the usual rates; if we only see SiRF binary frames we
 * send the documented SiRF "Switch To NMEA Protocol" message (MID 129, 4800 baud).
 */
#include "gps.h"
#include "i18n.h"
#include "hw.h"
#include "tz.h"
#include "tt_sys.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

gps_info_t gps;

#define TCGETS 0x5401
#define TCSETS 0x5402
#define TCFLSH 0x540B

struct tt_termios {           /* kernel struct termios (ARM) */
    uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
    uint8_t  c_line;
    uint8_t  c_cc[19];
};

#define B4800   0000014
#define B9600   0000015
#define B19200  0000016
#define B38400  0000017
#define B57600  0010001
#define B115200 0010002
#define CS8     0000060
#define CREAD   0000200
#define CLOCAL  0004000
#define VTIME   5
#define VMIN    6

static const struct { int baud; uint32_t flag; } rates[] = {
    { 4800, B4800 }, { 57600, B57600 }, { 9600, B9600 }, { 38400, B38400 }, { 115200, B115200 }, { 19200, B19200 },
};
#define NRATES (int)(sizeof(rates) / sizeof(rates[0]))

static int fd = -1;
static int gl_mode;            /* Global Locate chip: NMEA comes from gltt/glgps via a FIFO */
static const char *gl_name = "gltt";   /* glgps on BCM4750 "Barracuda" units (XL) */
static uint32_t gl_retry;
#define GL_PIPE "/var/run/gpspipe"
static int rate_idx;
static uint32_t rate_since;
static int sirf_sync;          /* 0xA0 0xA2 pairs seen at this rate */
static char line[128];
static int line_len;
static gps_sat_t sv_tmp[GPS_MAX_SATS];
static int sv_tmp_n;
static int used_prn[12];

static int set_baud(int idx)
{
    struct tt_termios t;
    if(tt_ioctl(fd, TCGETS, (long)&t) < 0) memset(&t, 0, sizeof(t));
    t.c_iflag = 0; t.c_oflag = 0; t.c_lflag = 0;
    t.c_cflag = rates[idx].flag | CS8 | CREAD | CLOCAL;
    t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
    int r = tt_ioctl(fd, TCSETS, (long)&t);
    tt_ioctl(fd, TCFLSH, 0);   /* TCIFLUSH */
    rate_idx = idx;
    rate_since = tt_ms();
    sirf_sync = 0;
    gps.baud = rates[idx].baud;
    return r;
}

int gps_fd(void) { return fd; }

void gps_init(void)
{
    char dev[32] = "ttySAC2", gl[8];
    tt_read_file("/proc/barcelona/gpsdev", dev, sizeof(dev));
    if(tt_read_file("/proc/barcelona/gldetected", gl, sizeof(gl)) > 0 && gl[0] == '1') {
        /* Global Locate: the chip is driven by TomTom's gltt daemon, or glgps on
         * Barracuda chips (gpstype 130), started by /etc/rc; NMEA comes through a
         * named pipe */
        char gt[8] = "";
        tt_read_file("/proc/barcelona/gpstype", gt, sizeof(gt));
        if(atoi(gt) == 130) gl_name = "glgps";
        gl_mode = 1;
        strcpy(gps.dev, "/dev/"); strcat(gps.dev, gl_name);
        /* O_RDWR on the FIFO: we never see EOF and gltt never gets SIGPIPE */
        fd = tt_open(GL_PIPE, TT_O_RDWR | TT_O_NONBLOCK);
        gps.port_open = fd >= 0;
        gl_retry = tt_ms();
        sprintf(gps.status, fd >= 0 ? TR(TR("Global Locate : attente de %s…", "Global Locate: waiting for %s…"), "Global Locate: waiting for %s…") : TR("Global Locate : %s absent", "Global Locate: no %s"), gl_name);
        return;
    }
    strcpy(gps.dev, "/dev/");
    strncat(gps.dev, dev[0] == '/' ? dev + 5 : dev, sizeof(gps.dev) - 6);
    fd = tt_open(gps.dev, TT_O_RDWR | TT_O_NOCTTY | TT_O_NONBLOCK);
    if(fd < 0) { strcpy(gps.status, TR("port GPS introuvable", "GPS port not found")); return; }
    gps.port_open = 1;
    set_baud(0);
    strcpy(gps.status, TR("recherche du flux NMEA…", "looking for the NMEA stream…"));
}

static void send_sirf_to_nmea(void)
{
    /* MID 129: debug off, GGA 1s, GLL off, GSA 1s, GSV 1s (every 5s would be 5), RMC 1s, VTG off, ... 4800 baud */
    static const uint8_t payload[] = {
        0x81, 0x02, 0x01, 0x01, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x12, 0xC0
    };
    uint8_t msg[sizeof(payload) + 8];
    unsigned sum = 0, n = sizeof(payload);
    msg[0] = 0xA0; msg[1] = 0xA2; msg[2] = n >> 8; msg[3] = n & 0xFF;
    for(unsigned i = 0; i < n; i++) { msg[4 + i] = payload[i]; sum += payload[i]; }
    sum &= 0x7FFF;
    msg[4 + n] = sum >> 8; msg[5 + n] = sum & 0xFF; msg[6 + n] = 0xB0; msg[7 + n] = 0xB3;
    tt_write(fd, msg, sizeof(msg));
}

/* ---------------------------------------------------------------- NMEA */

static int split(char *s, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    while(*s && n < max) {
        if(*s == ',') { *s = 0; f[n++] = s + 1; }
        s++;
    }
    return n;
}

static long to_int(const char *s) { long v = 0; int neg = 0; if(*s == '-') { neg = 1; s++; } while(*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return neg ? -v : v; }

/* "123.456" -> value * 10^dec */
static long to_fixed(const char *s, int dec)
{
    int neg = 0; long v = 0;
    if(*s == '-') { neg = 1; s++; }
    while(*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    if(*s == '.') s++;
    for(int i = 0; i < dec; i++) v = v * 10 + ((*s >= '0' && *s <= '9') ? (*s++ - '0') : 0);
    return neg ? -v : v;
}

/* ddmm.mmmm / dddmm.mmmm -> micro-degrees */
static long to_coord(const char *s, const char *hemi)
{
    if(!*s) return 0;
    const char *dot = strchr(s, '.');
    int intlen = dot ? (int)(dot - s) : (int)strlen(s);
    long deg = 0;
    for(int i = 0; i < intlen - 2; i++) deg = deg * 10 + (s[i] - '0');
    long min_e6 = to_fixed(s + intlen - 2, 6);
    long v = deg * 1000000L + min_e6 / 60;
    if(*hemi == 'S' || *hemi == 'W') v = -v;
    return v;
}

/*
 * GPS week number rollover: old receivers count weeks on 10 bits and fall back
 * 1024 weeks (19.6 years) once past their epoch. The XL's Broadcom BCM4750
 * ("Barracuda", 2008) reports a 2007 date in 2026, so the clock was never set
 * (year < 2020). Move such dates forward by 1024 weeks until they are recent.
 */
#define GPS_EPOCH_MIN  1577836800LL            /* 2020-01-01 00:00:00 UTC */
#define GPS_ROLLOVER   (1024LL * 7 * 86400)
static void fix_week_rollover(void)
{
    if(!gps.time_valid || gps.year >= 2020) return;
    int64_t t = tz_tm_to_utc(gps.year, gps.mon, gps.day, gps.hh, gps.mm, gps.ss);
    int k = 0;
    while(t < GPS_EPOCH_MIN && k++ < 4) t += GPS_ROLLOVER;
    tz_tm_t tm; tz_utc_to_tm(t, &tm);
    gps.year = tm.year; gps.mon = tm.mon; gps.day = tm.day;
    gps.week_rollover = k;
}

static void parse_sentence(char *s)
{
    char *f[24];
    int n = split(s, f, 24);
    const char *id = f[0] + 2;   /* skip talker "GP" */

    if(!strcmp(id, "RMC") && n >= 10) {
        if(strlen(f[1]) >= 6) {
            gps.hh = (f[1][0] - '0') * 10 + f[1][1] - '0';
            gps.mm = (f[1][2] - '0') * 10 + f[1][3] - '0';
            gps.ss = (f[1][4] - '0') * 10 + f[1][5] - '0';
            gps.time_valid = 1;
        }
        gps.valid = f[2][0] == 'A';
        if(gps.valid) {
            gps.lat_e6 = to_coord(f[3], f[4]);
            gps.lon_e6 = to_coord(f[5], f[6]);
            gps.speed_dkmh = (int)(to_fixed(f[7], 2) * 1852 / 10000);   /* knots*100 -> 0.1 km/h */
            gps.course_d = (int)to_fixed(f[8], 1);
        }
        if(strlen(f[9]) >= 6) {
            gps.day = (f[9][0] - '0') * 10 + f[9][1] - '0';
            gps.mon = (f[9][2] - '0') * 10 + f[9][3] - '0';
            gps.year = 2000 + (f[9][4] - '0') * 10 + f[9][5] - '0';
            gps.date_valid = 1;
            fix_week_rollover();
        }
    } else if(!strcmp(id, "GGA") && n >= 10) {
        gps.fix_quality = to_int(f[6]);
        gps.sats_used = to_int(f[7]);
        gps.hdop_x10 = to_fixed(f[8], 1);
        gps.alt_dm = to_fixed(f[9], 1);
    } else if(!strcmp(id, "GSA") && n >= 18) {
        gps.fix_mode = to_int(f[2]);
        for(int i = 0; i < 12; i++) used_prn[i] = to_int(f[3 + i]);
        gps.pdop_x10 = to_fixed(f[15], 1);
        gps.hdop_x10 = to_fixed(f[16], 1);
        gps.vdop_x10 = to_fixed(f[17], 1);
        for(int i = 0; i < GPS_MAX_SATS; i++) {
            gps.sats[i].used = 0;
            for(int j = 0; j < 12 && gps.sats[i].prn; j++) if(used_prn[j] == gps.sats[i].prn) gps.sats[i].used = 1;
        }
    } else if(!strcmp(id, "GSV") && n >= 4) {
        int total = to_int(f[1]), num = to_int(f[2]);
        if(num == 1) sv_tmp_n = 0;
        gps.sats_view = to_int(f[3]);
        for(int k = 4; k < n; k += 4) {
            if(!f[k][0] || sv_tmp_n >= GPS_MAX_SATS) continue;
            gps_sat_t *sv = &sv_tmp[sv_tmp_n++];
            sv->prn  = to_int(f[k]);
            sv->elev = k + 1 < n ? to_int(f[k + 1]) : 0;
            sv->azim = k + 2 < n ? to_int(f[k + 2]) : 0;
            sv->snr  = k + 3 < n ? to_int(f[k + 3]) : 0;
            sv->used = 0;
            for(int j = 0; j < 12; j++) if(used_prn[j] && used_prn[j] == sv->prn) sv->used = 1;
        }
        if(num == total) {
            memset(gps.sats, 0, sizeof(gps.sats));
            memcpy(gps.sats, sv_tmp, sv_tmp_n * sizeof(gps_sat_t));
        }
    }
}

static void handle_line(char *l, int len)
{
    if(len < 7 || l[0] != '$') return;
    char *star = strrchr(l, '*');
    if(!star || star - l > len - 3) return;
    unsigned sum = 0;
    for(char *p = l + 1; p < star; p++) sum ^= (uint8_t)*p;
    unsigned want = 0;
    for(int i = 1; i <= 2; i++) {
        char c = star[i];
        want = want * 16 + (c >= 'A' ? (c & 0xDF) - 'A' + 10 : c - '0');
    }
    if(sum != want) return;
    *star = 0;
    gps.nmea_ok = 1;
    gps.sirf_binary = 0;
    gps.sentences++;
    gps.last_sentence_ms = tt_ms();
    parse_sentence(l + 1);
}

void gps_feed(const char *data, int len)
{
    static uint8_t prev;
    for(int i = 0; i < len; i++) {
        uint8_t c = data[i];
        if(prev == 0xA0 && c == 0xA2) sirf_sync++;
        prev = c;
        if(c == '$') line_len = 0;
        if(c == '\r' || c == '\n') {
            if(line_len) { line[line_len] = 0; handle_line(line, line_len); }
            line_len = 0;
        } else if(line_len < (int)sizeof(line) - 1) {
            line[line_len++] = c;
        } else {
            line_len = 0;
        }
    }
}

static void gl_poll(void)
{
    uint32_t now = tt_ms();
    if(fd < 0) {
        if(now - gl_retry < 2000) return;
        gl_retry = now;
        fd = tt_open(GL_PIPE, TT_O_RDWR | TT_O_NONBLOCK);
        gps.port_open = fd >= 0;
        return;
    }
    char buf[512];
    long r;
    while((r = tt_read(fd, buf, sizeof(buf))) > 0) gps_feed(buf, r);
    if(gps.nmea_ok && now - gps.last_sentence_ms > 5000) gps.nmea_ok = 0;
    if(gps.nmea_ok) {
        if(gps.valid) strcpy(gps.status, gps.fix_mode == 3 ? TR("position 3D (GL)", "3D position (GL)") : TR("position 2D (GL)", "2D position (GL)"));
        else strcpy(gps.status, TR("GL : recherche des satellites…", "GL: searching for satellites…"));
    } else {
        /* NMEA stopped after it had flowed: the daemon died (rc restarts it,
         * see /tmp/gl.restarts) or it paused; else show the last line of the
         * boot-time log written by /etc/rc */
        static uint32_t last_log;
        if(gps.sentences) {
            sprintf(gps.status, TR("GL : plus de trames depuis %u s (%s)", "GL: no sentence for %u s (%s)"),
                    (unsigned)((now - gps.last_sentence_ms) / 1000), gl_name);
        } else if(now - last_log > 2000) {
            char buf[512];
            last_log = now;
            if(tt_read_file(APP_DIR "/gl.log", buf, sizeof(buf)) > 0) {
                char *l = strrchr(buf, '\n');
                snprintf(gps.status, sizeof(gps.status), TR("GL : %s", "GL: %s"), l ? l + 1 : buf);
            } else sprintf(gps.status, TR("Global Locate : attente de %s…", "Global Locate: waiting for %s…"), gl_name);
        }
    }
}

uint32_t gps_clock_ms;

/* keep the system clock (UTC) on GPS time (the kernel copies it to the RTC) */
static void sync_clock(void)
{
    static uint32_t last;
    static int rtc_done;
    if(!gps.valid || !gps.date_valid || !gps.time_valid || gps.year < 2020) return;
    uint32_t now = tt_ms();
    if(last && now - last < 60000) return;
    last = now;
    int64_t t = tz_tm_to_utc(gps.year, gps.mon, gps.day, gps.hh, gps.mm, gps.ss);
    int64_t d = t - tz_now_utc();
    if(d > 2 || d < -2) {
        struct tt_timeval tv = { (long)t, 0 };
        tt_settimeofday(&tv);
    }
    gps_clock_ms = now | 1;
    (void)rtc_done;                      /* the S3C RTC follows settimeofday (S3C2410_RTC_SETTIMEOFDAY) */
}

static int enabled = 1;

void gps_set_enabled(int on)
{
    if(on == enabled) return;
    enabled = on;
    if(!on) {
        if(!gl_mode && fd >= 0) { tt_close(fd); fd = -1; }
        gps.port_open = 0;
        gps.valid = gps.nmea_ok = 0;
        gps.sats_used = gps.sats_view = 0;
        memset(gps.sats, 0, sizeof(gps.sats));
        strcpy(gps.status, TR("GPS désactivé", "GPS off"));
    } else {
        if(!gl_mode) { fd = -1; gps_init(); }
        else sprintf(gps.status, TR("Global Locate : démarrage de %s…", "Global Locate: starting %s…"), gl_name);
    }
}

int gps_enabled(void) { return enabled; }

void gps_poll(void)
{
    if(!enabled) return;
    sync_clock();
    if(gl_mode) { gl_poll(); return; }
    if(fd < 0) return;
    char buf[512];
    long r;
    while((r = tt_read(fd, buf, sizeof(buf))) > 0) gps_feed(buf, r);

    uint32_t now = tt_ms();
    if(gps.nmea_ok && now - gps.last_sentence_ms > 5000) gps.nmea_ok = 0;

    if(gps.nmea_ok) {
        if(gps.valid) strcpy(gps.status, gps.fix_mode == 3 ? TR("position 3D", "3D position") : TR("position 2D", "2D position"));
        else strcpy(gps.status, TR("recherche des satellites…", "searching for satellites…"));
        return;
    }
    if(now - rate_since < 2500) return;

    if(sirf_sync >= 2) {               /* SiRF binary at this rate: ask for NMEA 4800 */
        gps.sirf_binary = 1;
        send_sirf_to_nmea();
        tt_sleep_ms(100);
        set_baud(0);
        strcpy(gps.status, TR("SiRF binaire → passage en NMEA", "SiRF binary → switching to NMEA"));
        return;
    }
    set_baud((rate_idx + 1) % NRATES);   /* try the next rate */
}
