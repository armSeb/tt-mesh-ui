/*
 * hw.c - TomTom "barcelona" drivers: backlight (/dev/pwm), battery
 * (/dev/battery), light sensor, settings, power off / reboot.
 *
 * ioctl codes come from the TomTom GPL 2.6.13 headers (include/barcelona),
 * with struct sizes as the OABI gcc-3.3 kernel sees them.
 */
#include "hw.h"
#include "i18n.h"
#include "audio.h"
#include "map_proc.h"

void stories_shutdown(void);           /* app_stories.c: same reason as mapr_shutdown() */
#include "gps.h"
#include "tt_sys.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* /dev/pwm, PWM_DRIVER_MAGIC 'T' */
#define IOW_BACKLIGHT_UPDATE    0x40045409   /* _IOW('T', 9, unsigned), value 0..100 */
#define IOR_BACKLIGHT_CURRENT   0x8004540B   /* returns level */
#define IOR_LIGHTSENSOR_CURRENT 0x8004540C   /* returns sensor value */
/* /dev/battery, BATTERY_DRIVER_MAGIC 'B', BATTERY_STATUS {u16 mV, u16 mA, u8 state} */
#define IOR_BATTERY_STATUS_8    0x80084203   /* sizeof = 8 (OABI padding) */
#define IOR_BATTERY_STATUS_6    0x80064203   /* sizeof = 6 (just in case) */

/* settings live in the internal flash (available instantly at boot, so the
 * backlight/volume are right from the first frame) with a copy on the SD card */
#define CFG_FLASH "/mnt/flash/tt-mesh-ui.cfg"
#define CFG_SD    APP_DIR "/tt-mesh-ui.cfg"
#define CFG_OLD_FLASH "/mnt/flash/ttui.cfg"            /* before the rename */
#define CFG_OLD_SD    "/mnt/sdcard/opentom/ttui.cfg"

/* tz 2 = Europe/Paris, see tz.c */
settings_t settings = { 70, 70, 1, "/mnt/sdcard", 60, 10, 1, 0, 2, 1, 1, 0, .etr_sound = 1, .touch_wake = 1 };
static int pwm_fd = -1, bat_fd = -1, adc_fd = -1;
static unsigned long bat_ioctl = IOR_BATTERY_STATUS_8;

void hw_init(void)
{
    pwm_fd = tt_open("/dev/pwm", TT_O_RDWR);
    if(pwm_fd < 0) pwm_fd = tt_open("/dev/pwm", TT_O_RDONLY);
    bat_fd = tt_open("/dev/battery", TT_O_RDONLY);
    adc_fd = tt_open("/dev/adc", TT_O_RDONLY);
}

/*
 * Charge current: the LTC3455 PROG pin voltage is proportional to the battery
 * charge current, IBAT = 1000 * VPROG / RPROG with RPROG = 2.49 kOhm on CORK,
 * 2.26 kOhm on the XL IQ Routes (Livorno, modelid 35; kernel chargerresistor).
 * It is wired to the ADC channel exported as ADC_CHRG (index 1 of /dev/adc,
 * 10 bits, 3.3 V reference). Only meaningful on external power: on battery the
 * LTC3455 ties PROG to VBAT. The battery driver's own "current" field is a
 * constant (200 mA while charging), so it is not used.
 */
static int charge_current(void)
{
    int16_t buf[16];
    if(adc_fd < 0 || tt_read(adc_fd, buf, sizeof(buf)) != (long)sizeof(buf)) return -1;
    int raw = buf[1] & 0x3ff;
    int mv = raw * 3300 / 1024;
    static int rprog;
    if(!rprog) {
        char id[8] = "";
        tt_read_file("/proc/barcelona/modelid", id, sizeof(id));
        rprog = atoi(id) == 35 ? 2260 : 2490;
    }
    int ma = mv * 1000 / rprog;
    return ma > 600 ? -1 : ma;                 /* > max programmed current: not PROG */
}

/*
 * Backlight. ONE (CORK): legacy /dev/pwm driver, PWM on timer 0. XL IQ Routes
 * (Livorno, modelid 35): PWM on timer 1, inverted, with a brightness table,
 * which only the backlight class driver knows: /sys/class/backlight/s3c
 * (brightness 0-100; power 0 = on, 4 = off). /dev/pwm there drives the wrong
 * timer, hence "the brightness slider does nothing".
 */
#define BL_SYS "/sys/class/backlight/s3c/"
static int bl_sysfs = -1;

static int bl_use_sysfs(void)
{
    if(bl_sysfs < 0) {
        char id[8] = "";
        tt_read_file("/proc/barcelona/modelid", id, sizeof(id));
        bl_sysfs = atoi(id) == 35 && tt_file_exists(BL_SYS "brightness");
    }
    return bl_sysfs;
}

static int bl_write(const char *attr, int v)
{
    char path[64], b[12];
    snprintf(path, sizeof(path), BL_SYS "%s", attr);
    int n = snprintf(b, sizeof(b), "%d\n", v);
    int fd = tt_open(path, TT_O_WRONLY);
    if(fd < 0) return -1;
    long w = tt_write(fd, b, n);
    tt_close(fd);
    return w == n ? 0 : -1;
}

int hw_backlight_set(int pct)
{
    if(pct < 5) pct = 5;
    if(pct > 100) pct = 100;
    return hw_backlight_raw(pct);
}

int hw_backlight_raw(int level)
{
    if(bl_use_sysfs()) {
        if(level <= 0) return bl_write("power", 4);          /* FB_BLANK_POWERDOWN */
        bl_write("power", 0);                                /* FB_BLANK_UNBLANK */
        return bl_write("brightness", level);
    }
    if(pwm_fd < 0) return -1;
    return tt_ioctl(pwm_fd, IOW_BACKLIGHT_UPDATE, level);
}

int hw_lightsensor(void)
{
    if(pwm_fd < 0) return -1;
    return tt_ioctl(pwm_fd, IOR_LIGHTSENSOR_CURRENT, 0);
}

int hw_battery(battery_t *b)
{
    uint8_t st[8];
    extern int sim_mode;
    memset(b, 0, sizeof(*b));
    if(bat_fd < 0 && !sim_mode) return -1;
    memset(st, 0, sizeof(st));
    if(sim_mode) { st[0] = 3921 & 0xFF; st[1] = 3921 >> 8; }      /* simulator: on battery, 3.92 V */
    else if(tt_ioctl(bat_fd, bat_ioctl, (long)st) < 0) {
        bat_ioctl = bat_ioctl == IOR_BATTERY_STATUS_8 ? IOR_BATTERY_STATUS_6 : IOR_BATTERY_STATUS_8;
        if(tt_ioctl(bat_fd, bat_ioctl, (long)st) < 0) return -1;
    }
    b->ok = 1;
    b->mv = st[0] | st[1] << 8;
    b->charge = st[4];
    b->chg_ma = b->charge == 2 ? charge_current() : b->charge == 1 ? 0 : -1;
    /* Li-ion discharge curve, rough */
    static const int tab[][2] = { {3450, 0}, {3600, 8}, {3680, 20}, {3740, 35}, {3800, 50},
                                  {3870, 65}, {3950, 78}, {4030, 90}, {4120, 100} };
    int mv = b->mv, n = sizeof(tab) / sizeof(tab[0]);
    if(mv <= tab[0][0]) b->pct = 0;
    else if(mv >= tab[n - 1][0]) b->pct = 100;
    else for(int i = 1; i < n; i++) if(mv < tab[i][0]) {
        b->pct = tab[i - 1][1] + (mv - tab[i - 1][0]) * (tab[i][1] - tab[i - 1][1]) / (tab[i][0] - tab[i - 1][0]);
        break;
    }
    return 0;
}

int hw_sim_sd;
int hw_sd_mounted(void)
{
    if(hw_sim_sd) return 1;
    static uint32_t at;
    static int last = -1;
    uint32_t now = tt_ms();
    if(last == 1 && now - at < 2000) return 1;      /* asked for every message written: cached */
    static char buf[8192];                         /* /proc/mounts can be long (the 2 Ko buffer missed it) */
    tt_read_file("/proc/mounts", buf, sizeof(buf));
    last = strstr(buf, " /mnt/sdcard ") != 0;
    at = now;
    return last;
}

static int lang_seen;

static int parse_cfg(const char *path)
{
    char buf[800];
    if(tt_read_file(path, buf, sizeof(buf)) <= 0) return -1;
    char *p = buf;
    while(*p) {
        char *e = strchr(p, '\n'); if(e) *e = 0;
        if(!strncmp(p, "backlight=", 10)) settings.backlight = atoi(p + 10);
        else if(!strncmp(p, "volume=", 7)) settings.volume = atoi(p + 7);
        /* "usb_net" since 0.6.3, on by default; the older "usb_debug" (off) is ignored */
        else if(!strncmp(p, "usb_net=", 8)) settings.usb_debug = atoi(p + 8);
        else if(!strncmp(p, "screen_timeout=", 15)) settings.screen_timeout = atoi(p + 15);
        else if(!strncmp(p, "deep_sleep=", 11)) settings.deep_sleep = atoi(p + 11);
        else if(!strncmp(p, "gps=", 4)) settings.gps_on = atoi(p + 4);
        else if(!strncmp(p, "bluetooth=", 10)) settings.bt_on = atoi(p + 10);
        else if(!strncmp(p, "tz=", 3)) settings.tz = atoi(p + 3);
        else if(!strncmp(p, "tz_dst=", 7)) settings.tz_auto_dst = atoi(p + 7);
        else if(!strncmp(p, "mesh_sound=", 11)) settings.mesh_sound = atoi(p + 11);
        else if(!strncmp(p, "mesh_gps=", 9)) settings.mesh_gps = atoi(p + 9);
        else if(!strncmp(p, "touch_wake=", 11)) settings.touch_wake = atoi(p + 11);
        else if(!strncmp(p, "mesh_ble_sleep=", 15)) settings.mesh_ble_sleep = atoi(p + 15);
        else if(!strncmp(p, "map_mesh=", 9)) settings.map_mesh = atoi(p + 9);
        else if(!strncmp(p, "etr_sound=", 10)) settings.etr_sound = atoi(p + 10);
        else if(!strncmp(p, "etr_best=", 9)) {           /* Tux Racer, for each course: hundredths of a second, medal */
            char *q = p + 8;
            for(int i = 0; i < 5 && q; i++) {
                settings.etr_best[i] = atoi(q + 1);
                q = strchr(q + 1, ':');
                if(q) { settings.etr_medal[i] = atoi(q + 1) & 3; q = strchr(q, ','); }
            }
        }
        else if(!strncmp(p, "lang=", 5)) { settings.lang = !strncmp(p + 5, "fr", 2) ? LANG_FR : LANG_EN; lang_seen = 1; }
        else if(!strncmp(p, "music_dir=", 10) && !strncmp(p + 10, "/mnt/sdcard", 11)) {
            strncpy(settings.music_dir, p + 10, sizeof(settings.music_dir) - 1);
            settings.music_dir[sizeof(settings.music_dir) - 1] = 0;
        }
        if(!e) break;
        p = e + 1;
    }
    if(settings.backlight < 5 || settings.backlight > 100) settings.backlight = 70;
    if(settings.map_mesh < 0 || settings.map_mesh > 2) settings.map_mesh = 0;
    if(settings.volume < 0 || settings.volume > 100) settings.volume = 70;
    return 0;
}

/* returns 0 if settings were found */
int hw_settings_load(void)
{
    extern int tz_count(void);
    int r = parse_cfg(CFG_FLASH) == 0 ? 0 : parse_cfg(CFG_OLD_FLASH) == 0 ? 0 :
            hw_sd_mounted() && (parse_cfg(CFG_SD) == 0 || parse_cfg(CFG_OLD_SD) == 0) ? 0 : -1;
    if(settings.tz < 0 || settings.tz >= tz_count()) settings.tz = 2;
    /* no "lang=": a new install starts in English, an older (French only) one stays in French */
    if(!lang_seen) settings.lang = r == 0 ? LANG_FR : LANG_EN;
    return r;
}

/* write through a temporary file + rename; if the file system refuses the
 * rename (ngffs), write the file in place. Returns 0 on success. */
static int write_cfg(const char *path, const char *buf, int n)
{
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = tt_open(tmp, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd >= 0) {
        int ok = tt_write(fd, buf, n) == n;
        tt_close(fd);
        if(ok && tt_rename(tmp, path) == 0) return 0;
        tt_unlink(tmp);
    }
    fd = tt_open(path, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd < 0) { tt_puts("tt-mesh-ui: cannot write "); tt_puts(path); tt_puts("\n"); return -1; }
    int ok = tt_write(fd, buf, n) == n;
    tt_close(fd);
    return ok ? 0 : -1;
}

void hw_settings_save(void)
{
    static char last[800];
    char buf[800];
    int n = snprintf(buf, sizeof(buf), "backlight=%d\nvolume=%d\nusb_net=%d\nscreen_timeout=%d\ndeep_sleep=%d\n"
                     "gps=%d\nbluetooth=%d\ntz=%d\ntz_dst=%d\nmesh_sound=%d\nmesh_gps=%d\nmesh_ble_sleep=%d\nmap_mesh=%d\n"
                     "touch_wake=%d\netr_sound=%d\netr_best=%d:%d,%d:%d,%d:%d,%d:%d,%d:%d\nlang=%s\nmusic_dir=%s\n",
                     settings.backlight, settings.volume, settings.usb_debug,
                     settings.screen_timeout, settings.deep_sleep, settings.gps_on, settings.bt_on,
                     settings.tz, settings.tz_auto_dst, settings.mesh_sound, settings.mesh_gps, settings.mesh_ble_sleep, settings.map_mesh, settings.touch_wake, settings.etr_sound,
#define EB(i) settings.etr_best[i], settings.etr_medal[i]
                     EB(0), EB(1), EB(2), EB(3), EB(4),
                     settings.lang == LANG_FR ? "fr" : "en", settings.music_dir);
    if(!strcmp(buf, last)) return;            /* nothing changed: spare the flash */
    int ok = write_cfg(CFG_FLASH, buf, n) == 0;
    if(ok) tt_unlink(CFG_OLD_FLASH);          /* an old file must never be read instead */
    if(hw_sd_mounted()) { tt_mkdir(APP_DIR, 0755); write_cfg(CFG_SD, buf, n); }
    tt_sync();
    if(ok) strcpy(last, buf);                 /* else: try again at the next save */
}

int hw_usb_available(void)
{
    char rel[64], path[160];
    if(tt_read_file("/proc/sys/kernel/osrelease", rel, sizeof(rel)) <= 0) return 0;
    snprintf(path, sizeof(path), "/lib/modules/%s/kernel/drivers/usb/gadget/g_ether.ko", rel);
    return tt_file_exists(path);
}

void hw_usb_debug(int on)
{
    if(!hw_usb_available()) return;
    if(on && tt_file_exists("/sys/class/net/usb0")) return;   /* already up (/etc/rc at boot) */
    if(on)
        tt_system("K=/lib/modules/`uname -r`/kernel/drivers/usb/gadget;"
                  "insmod $K/s3c24xx_udc.ko; insmod $K/g_ether.ko; sleep 1;"
                  "ifconfig usb0 " USB_IP " netmask 255.255.255.0 up; udhcpd -f /etc/udhcpd.conf & "
                  "cd /mnt/sdcard 2>/dev/null; /usr/sbin/telnetd -F &");
    else
        tt_system("killall telnetd udhcpd; ifconfig usb0 down; rmmod g_ether; rmmod s3c24xx_udc");
}

/*
 * Dual use with the ORIGINAL TomTom ttsystem: its /etc/rc has /etc/debug set,
 * so start_ttn runs /mnt/sdcard/ttn when it exists -> copy ttui there as "ttn".
 * "Navigation" then execs the real /bin/ttn from the original image; when it
 * exits, rc's main loop starts /mnt/sdcard/ttn (ttui) again.
 */
int hw_have_ttn(void) { return tt_file_exists("/bin/ttn"); }

int hw_launch_ttn(void)
{
    extern char **tt_envp;
    audio_shutdown();
    mapr_shutdown();                  /* frees its memory and the open map file (umount) */
    stories_shutdown();
    hw_settings_save();
    tt_sync();
    hw_backlight_set(settings.backlight);
    /* release every device (pwm is exclusive), keep stdio and the GPS FIFO:
     * holding it open while ttn starts keeps gltt from dying of SIGPIPE */
    int keep = gps_fd();
    for(int fd = 3; fd < 256; fd++) if(fd != keep) tt_close(fd);
    char *argv[] = { "ttn", 0 };
    tt_execve("/bin/ttn", argv, tt_envp);
    return -1;
}

/* language change: the simplest way to rebuild every page is a fresh start.
 * Same clean-up as for ttn, then exec ourselves (rc's loop would also restart
 * us after an exit, but a second later and through the boot path). */
void hw_restart_ui(void)
{
    extern char **tt_envp;
    extern int sim_mode;
    if(sim_mode) return;
    audio_shutdown();
    mapr_shutdown();
    stories_shutdown();
    hw_settings_save();
    tt_sync();
    int keep = gps_fd();
    for(int fd = 3; fd < 256; fd++) if(fd != keep) tt_close(fd);
    char *argv[] = { "tt-mesh-ui", 0 };
    tt_execve("/bin/tt-mesh-ui", argv, tt_envp);
    tt_exit(0);                       /* rc starts the UI again */
}

static void write_state(const char *st)
{
    int fd = tt_open("/sys/power/state", TT_O_WRONLY);
    if(fd < 0) return;
    tt_write(fd, st, strlen(st));
    tt_close(fd);
}

/*
 * TomTom kernel (arch/arm/mach-s3c2410/pm.c):
 *   "mem"     -> sleep, resume to Linux on the On/Off button  (= TomTom "off")
 *   "standby" -> sleep with simulated wake-up, back through the bootloader
 *                (= clean reboot; the S3C2412 watchdog/SWRST reset used by
 *                reboot(2) is unreliable and left the unit dead)
 * reboot(POWER_OFF) is never used: it shuts the drivers down before sleeping
 * and the On/Off button can no longer wake the unit.
 */
void hw_power(int reboot)
{
    if(!reboot) {                 /* "off" = suspend, comes back here on wake-up */
        extern void pm_deep_sleep(void);
        audio_cmd(ACMD_STOP, 0);      /* stop the music, let the audio process close /dev/dsp */
        tt_sleep_ms(150);
        hw_settings_save();
        pm_deep_sleep();
        return;
    }
    audio_shutdown();
    mapr_shutdown();                  /* frees its memory and the open map file (umount) */
    stories_shutdown();
    hw_settings_save();
    tt_sync();
    tt_umount2("/mnt/sdcard", 0);
    tt_umount2("/mnt/movinand", 0);
    tt_umount2("/mnt/flash", 0);
    tt_sync();
    tt_sleep_ms(200);
    write_state("standby");
    /* still here: last resort */
    tt_reboot(TT_REBOOT_RESTART);
    for(;;) tt_sleep_ms(1000);
}

/*
 * GPS on/off. Global Locate: /etc/rc keeps gltt (glgps on the XL) running in a loop unless
 * /tmp/gps.off exists. SiRF/NMEA chips: the serial port is closed by gps.c.
 */
void hw_gps_enable(int on)
{
    extern void gps_set_enabled(int on);
    if(on) tt_unlink("/tmp/gps.off");
    else {
        int fd = tt_open("/tmp/gps.off", TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
        if(fd >= 0) tt_close(fd);
        tt_system("killall gltt glgps 2>/dev/null");
    }
    gps_set_enabled(on);
}

int hw_bt_present(void)
{
    char b[8];
    return tt_read_file("/proc/barcelona/bluetooth", b, sizeof(b)) > 0 && b[0] == '1';
}

/* Bluetooth: the chip (CSR BlueCore3 on ttySAC2) needs a BCSP + BCCMD start-up
 * that is not written yet; only the choice is kept for now. */
void hw_bt_enable(int on) { (void)on; }
