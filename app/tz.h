#ifndef TZ_H
#define TZ_H
#include <stdint.h>

typedef struct {
    int year, mon, day;          /* mon 1..12 */
    int hh, mm, ss;
    int wday;                    /* 0 = Sunday */
    int dst;                     /* summer time in effect */
    int off_min;                 /* offset from UTC, minutes */
} tz_tm_t;

int  tz_count(void);
const char *tz_name(int i);      /* "Paris, Brussels, Berlin (UTC+1)" */
const char *tz_options(void);    /* names joined by '\n', for a dropdown */
int  tz_has_dst(int i);

int64_t tz_now_utc(void);        /* system clock, seconds since 1970 */
int  tz_clock_valid(void);       /* clock set (by the GPS or the RTC) */
void tz_localtime(int64_t utc, tz_tm_t *t);   /* uses settings.tz / tz_auto_dst */
void tz_utc_to_tm(int64_t t, tz_tm_t *o);
int64_t tz_tm_to_utc(int y, int mon, int d, int hh, int mm, int ss);

const char *tz_wday(int w);      /* in the UI language */
const char *tz_month(int m);     /* 1..12 */
char *tz_date_long(char *b, int wday, int day, int mon);   /* "Thursday 18 December" */
char *tz_date_short(char *b, int day, int mon, int year);  /* "2026-12-18" / "18/12/2026" */

#endif
