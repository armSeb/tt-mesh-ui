#ifndef HW_H
#define HW_H

#define APP_NAME   "tt-mesh-ui"
#define APP_DIR    "/mnt/sdcard/tt-mesh-ui"     /* settings copy, gltt, logs */
#define USB_IP     "192.168.2.10"
#define USB_DHCP   "192.168.2.100"
#define BAT_MAH    1100                          /* CORK: GOBATTERY_1100 */

typedef struct {
    int ok;
    int mv;            /* battery voltage, mV */
    int charge;        /* 0 no power, 1 charge complete, 2 charging */
    int pct;           /* estimated 0..100 */
    int chg_ma;        /* charge current from the LTC3455 PROG pin, -1 unknown */
} battery_t;

typedef struct {
    int backlight;     /* 5..100 */
    int volume;        /* 0..100 */
    int usb_debug;     /* start USB-ethernet + telnet */
    char music_dir[192];   /* last folder opened in the music browser */
    int screen_timeout;    /* seconds, 0 = never */
    int deep_sleep;        /* minutes of screen off before suspend, 0 = never */
    int gps_on;
    int bt_on;
    int tz;                /* index in tz_zones[] */
    int tz_auto_dst;       /* apply the zone's summer time rule */
    int mesh_sound;        /* chime on private messages and mentions */
    int mesh_gps;          /* share the GPS position in MeshCore adverts */
    int mesh_ble_sleep;    /* turn the radio's Bluetooth off during deep sleep */
    int etr_sound;         /* Tux Racer: 1 = music and effects */
    int etr_best[5], etr_medal[5];    /* best time (1/100 s, 0 = none) and medal (3 = gold) of each course */
    int map_mesh;          /* MeshCore nodes on the map: 0 all, 1 repeaters, 2 none */
    int touch_wake;        /* a touch turns the screen back on */
    int lang;              /* LANG_EN / LANG_FR (i18n.h) */
} settings_t;

extern settings_t settings;

void hw_init(void);
int  hw_backlight_set(int pct);
int  hw_backlight_raw(int level);
int  hw_lightsensor(void);
int  hw_battery(battery_t *b);
int  hw_sd_mounted(void);
void hw_restart_ui(void);              /* save, stop the helpers, exec the UI again */
int  hw_settings_load(void);
void hw_settings_save(void);
void hw_usb_debug(int on);
int  hw_usb_available(void);
int  hw_have_ttn(void);           /* original TomTom navigation present (/bin/ttn) */
int  hw_launch_ttn(void);         /* exec it; returns only on failure */
void hw_power(int reboot);        /* reboot never returns; off = suspend, returns on wake-up */
void hw_gps_enable(int on);       /* start / stop the GPS (gltt or serial port) */
void hw_bt_enable(int on);
int  hw_bt_present(void);

#endif
