#ifndef GPS_H
#define GPS_H
#include <stdint.h>

#define GPS_MAX_SATS 16

typedef struct {
    int prn, elev, azim, snr, used;
} gps_sat_t;

typedef struct {
    int  port_open;          /* serial port found and configured */
    int  baud;               /* current baud rate */
    int  nmea_ok;            /* valid NMEA seen recently */
    int  sirf_binary;        /* receiver detected in SiRF binary mode */
    char dev[32];
    char status[48];

    int  valid;              /* RMC status A */
    int  fix_mode;           /* 1 none, 2 = 2D, 3 = 3D (GSA) */
    int  fix_quality;        /* GGA */
    int  sats_used, sats_view;
    long lat_e6, lon_e6;     /* micro-degrees */
    int  alt_dm;             /* altitude, decimetres */
    int  speed_dkmh;         /* speed, 0.1 km/h */
    int  course_d;           /* course, 0.1 degree */
    int  hdop_x10, pdop_x10, vdop_x10;
    int  hh, mm, ss, day, mon, year;
    int  time_valid, date_valid;
    int  week_rollover;          /* 1024-week rollovers corrected in the date (old receivers) */
    uint32_t last_sentence_ms;
    uint32_t sentences;
    gps_sat_t sats[GPS_MAX_SATS];
} gps_info_t;

extern gps_info_t gps;
extern uint32_t gps_clock_ms;   /* tt_ms() when the system clock was last checked against a GPS fix, 0 never */

void gps_init(void);
int  gps_fd(void);
void gps_poll(void);
void gps_set_enabled(int on);
int  gps_enabled(void);
void gps_feed(const char *data, int len);   /* also used by the simulator */

#endif
