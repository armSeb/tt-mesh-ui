/*
 * tz.c - time zones with summer time rules, computed locally (no zoneinfo).
 * The system clock is UTC: set by the GPS (gltt, or gps.c) and kept by the
 * S3C RTC across suspend.
 */
#include "tz.h"
#include "hw.h"
#include "i18n.h"
#include <stdio.h>
#include "tt_sys.h"
#include <string.h>

enum { R_NONE, R_EU, R_US, R_AU, R_NZ };

typedef struct { const char *name, *name_en; int16_t off; uint8_t rule; } zone_t;

static const zone_t zones[] = {
    { "UTC", "UTC", 0, R_NONE },
    { "Londres, Lisbonne, Dublin (UTC)", "London, Lisbon, Dublin (UTC)", 0, R_EU },
    { "Paris, Bruxelles, Berlin (UTC+1)", "Paris, Brussels, Berlin (UTC+1)", 60, R_EU },
    { "Athènes, Helsinki, Kiev (UTC+2)", "Athens, Helsinki, Kyiv (UTC+2)", 120, R_EU },
    { "Moscou, Istanbul (UTC+3)", "Moscow, Istanbul (UTC+3)", 180, R_NONE },
    { "Mayotte, Nairobi (UTC+3)", "Mayotte, Nairobi (UTC+3)", 180, R_NONE },
    { "La Réunion, Maurice, Dubaï (UTC+4)", "Réunion, Mauritius, Dubai (UTC+4)", 240, R_NONE },
    { "Inde (UTC+5:30)", "India (UTC+5:30)", 330, R_NONE },
    { "Pékin, Singapour (UTC+8)", "Beijing, Singapore (UTC+8)", 480, R_NONE },
    { "Tokyo, Séoul (UTC+9)", "Tokyo, Seoul (UTC+9)", 540, R_NONE },
    { "Sydney, Melbourne (UTC+10)", "Sydney, Melbourne (UTC+10)", 600, R_AU },
    { "Nouvelle-Calédonie (UTC+11)", "New Caledonia (UTC+11)", 660, R_NONE },
    { "Auckland, Wallis (UTC+12)", "Auckland, Wallis (UTC+12)", 720, R_NZ },
    { "Tahiti (UTC-10)", "Tahiti (UTC-10)", -600, R_NONE },
    { "Los Angeles, Vancouver (UTC-8)", "Los Angeles, Vancouver (UTC-8)", -480, R_US },
    { "Denver (UTC-7)", "Denver (UTC-7)", -420, R_US },
    { "Chicago, Mexico (UTC-6)", "Chicago, Mexico (UTC-6)", -360, R_US },
    { "New York, Montréal (UTC-5)", "New York, Montréal (UTC-5)", -300, R_US },
    { "Guadeloupe, Martinique (UTC-4)", "Guadeloupe, Martinique (UTC-4)", -240, R_NONE },
    { "Guyane, São Paulo (UTC-3)", "French Guiana, São Paulo (UTC-3)", -180, R_NONE },
    { "Saint-Pierre-et-Miquelon (UTC-3)", "Saint Pierre and Miquelon (UTC-3)", -180, R_US },
    { "Açores (UTC-1)", "Azores (UTC-1)", -60, R_EU },
};
#define NZONES (int)(sizeof(zones) / sizeof(zones[0]))

int tz_count(void) { return NZONES; }
const char *tz_name(int i) { return i >= 0 && i < NZONES ? TR(zones[i].name, zones[i].name_en) : "?"; }
int tz_has_dst(int i) { return i >= 0 && i < NZONES && zones[i].rule != R_NONE; }

const char *tz_options(void)
{
    static char buf[1024];
    if(!buf[0])
        for(int i = 0; i < NZONES; i++) {
            if(i) strcat(buf, "\n");
            strcat(buf, tz_name(i));
        }
    return buf;
}

/* ---- civil calendar (H. Hinnant's algorithms) ---- */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t tz_tm_to_utc(int y, int mon, int d, int hh, int mm, int ss)
{
    return days_from_civil(y, mon, d) * 86400 + hh * 3600 + mm * 60 + ss;
}

void tz_utc_to_tm(int64_t t, tz_tm_t *o)
{
    int64_t z = t >= 0 ? t / 86400 : (t - 86399) / 86400;
    int sod = (int)(t - z * 86400);
    o->wday = (int)((z + 4) % 7); if(o->wday < 0) o->wday += 7;
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097);
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    o->day = doy - (153 * mp + 2) / 5 + 1;
    o->mon = mp < 10 ? mp + 3 : mp - 9;
    o->year = (int)(yoe + era * 400) + (o->mon <= 2);
    o->hh = sod / 3600; o->mm = sod / 60 % 60; o->ss = sod % 60;
    o->dst = 0; o->off_min = 0;
}

/* day of month of the n-th (n >= 1) or last (n = 0) Sunday */
static int sunday(int y, int m, int n)
{
    static const int mdays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int len = mdays[m - 1] + (m == 2 && (y % 4 == 0 && (y % 100 || y % 400 == 0)));
    int w1 = (int)((days_from_civil(y, m, 1) + 4) % 7);   /* weekday of the 1st */
    if(w1 < 0) w1 += 7;
    int first = 1 + (7 - w1) % 7;
    if(n) return first + 7 * (n - 1);
    int d = first; while(d + 7 <= len) d += 7;
    return d;
}

/* is summer time in effect at this UTC instant? */
static int in_dst(const zone_t *z, int64_t utc)
{
    tz_tm_t t; tz_utc_to_tm(utc + z->off * 60, &t);       /* local standard time */
    int y = t.year;
    int64_t a, b, std = z->off * 60;
    switch(z->rule) {
    case R_EU:   /* last Sunday of March 01:00 UTC -> last Sunday of October 01:00 UTC */
        a = tz_tm_to_utc(y, 3, sunday(y, 3, 0), 1, 0, 0);
        b = tz_tm_to_utc(y, 10, sunday(y, 10, 0), 1, 0, 0);
        return utc >= a && utc < b;
    case R_US:   /* 2nd Sunday of March 02:00 std -> 1st Sunday of November 02:00 dst */
        a = tz_tm_to_utc(y, 3, sunday(y, 3, 2), 2, 0, 0) - std;
        b = tz_tm_to_utc(y, 11, sunday(y, 11, 1), 1, 0, 0) - std;
        return utc >= a && utc < b;
    case R_AU:   /* southern: 1st Sunday of October 02:00 std -> 1st Sunday of April 03:00 dst */
        a = tz_tm_to_utc(y, 10, sunday(y, 10, 1), 2, 0, 0) - std;
        b = tz_tm_to_utc(y, 4, sunday(y, 4, 1), 2, 0, 0) - std;
        return utc >= a || utc < b;
    case R_NZ:   /* last Sunday of September 02:00 std -> 1st Sunday of April 03:00 dst */
        a = tz_tm_to_utc(y, 9, sunday(y, 9, 0), 2, 0, 0) - std;
        b = tz_tm_to_utc(y, 4, sunday(y, 4, 1), 2, 0, 0) - std;
        return utc >= a || utc < b;
    }
    return 0;
}

int64_t tz_sim_time;            /* simulator: fixed clock */

int64_t tz_now_utc(void)
{
    if(tz_sim_time) return tz_sim_time;
    struct tt_timeval tv;
    tt_gettimeofday(&tv);
    return tv.tv_sec;
}

int tz_clock_valid(void) { return tz_now_utc() > 1700000000; }   /* after 2023 */

void tz_localtime(int64_t utc, tz_tm_t *t)
{
    const zone_t *z = &zones[settings.tz >= 0 && settings.tz < NZONES ? settings.tz : 0];
    int dst = settings.tz_auto_dst && in_dst(z, utc);
    int off = z->off + (dst ? 60 : 0);
    tz_utc_to_tm(utc + off * 60, t);
    t->dst = dst;
    t->off_min = off;
}

const char *tz_wday(int w)
{
    static const char *fr[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *en[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    return TR(fr, en)[w % 7];
}

const char *tz_month(int m)
{
    static const char *fr[] = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                                "août", "septembre", "octobre", "novembre", "décembre" };
    static const char *en[] = { "January", "February", "March", "April", "May", "June", "July",
                                "August", "September", "October", "November", "December" };
    return TR(fr, en)[(m - 1) % 12];
}

/* "jeudi 18 décembre" / "Thursday 18 December" */
char *tz_date_long(char *b, int wday, int day, int mon)
{
    sprintf(b, "%s %d %s", tz_wday(wday), day, tz_month(mon));
    return b;
}

/* "18/12/2026" / "2026-12-18" */
char *tz_date_short(char *b, int day, int mon, int year)
{
    if(LANG_IS_FR) sprintf(b, "%02d/%02d/%04d", day, mon, year);
    else sprintf(b, "%04d-%02d-%02d", year, mon, day);
    return b;
}
