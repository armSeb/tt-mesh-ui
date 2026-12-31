/*
 * power.c - screen sleep / wake, CPU frequency and deep sleep (suspend to RAM)
 *
 *  - On/Off button : /dev/hwstatus (TomTom gpio driver, major 240). The kernel
 *    latches ONOFF_MASK after a ~400 ms press; we read it with IOR_HWSTATUS
 *    and clear it with IOW_RESET_ONOFF_STATE.
 *  - Screen off    : FBIOBLANK powerdown + backlight 0, LVGL refresh paused.
 *    Wake with the On/Off button or a touch on the screen (the touch that
 *    wakes is swallowed, it never clicks a widget).
 *  - CPU           : cpufreq DVS, governor "performance" when the screen is on
 *    or music plays, "powersave" otherwise.
 *  - Deep sleep    : after N minutes of screen off, no music and no USB power,
 *    "mem" -> /sys/power/state. Only the On/Off button wakes the TomTom from it.
 */
#include "power.h"
#include "i18n.h"
#include "hw.h"
#include "audio.h"
#include "tt_sys.h"
#include <string.h>
#include <stdio.h>

#define IOR_HWSTATUS          0x80045500   /* _IOR('U', 0, HARDWARE_STATUS), 4 bytes (OABI) */
#define IOW_RESET_ONOFF_STATE 0x8004550C   /* _IOR('U', 12, UINT32) */
#define ONOFF_MASK            0x001
#define USB_DETECT_MASK       0x002
#define ONOFF_HELD_SUPPORTED  0x4000       /* our kernel patch: live button state */
#define ONOFF_HELD_MASK       0x8000
#define LONG_PRESS_MS         900

#define FBIOBLANK             0x4611
#define FB_BLANK_UNBLANK      0
#define FB_BLANK_POWERDOWN    4

#define CPUFREQ "/sys/devices/system/cpu/cpu0/cpufreq/"

static lv_display_t *disp;
static int hw_fd = -1, fb_fd = -1;
static int screen_off;
static uint32_t off_since, last_poll, ignore_button_until;
static uint16_t hw_status;
static char gov_now[16];
static uint32_t press_t0;          /* button went down (live state available) */
static int pressing, long_fired, wait_release;
static void (*long_press_cb)(void);

void pm_set_long_press_cb(void (*cb)(void)) { long_press_cb = cb; }
extern int sim_mode;
int pm_has_long_press(void) { return sim_mode || (hw_status & ONOFF_HELD_SUPPORTED) != 0; }

static void write_str(const char *path, const char *s)
{
    int fd = tt_open(path, TT_O_WRONLY);
    if(fd < 0) return;
    tt_write(fd, s, strlen(s));
    tt_close(fd);
}

static void set_governor(const char *g)
{
    if(!strcmp(gov_now, g)) return;
    write_str(CPUFREQ "scaling_governor", g);
    strncpy(gov_now, g, sizeof(gov_now) - 1);
}

const char *pm_governor(void) { return pm_cpu_mhz() > 0 && gov_now[0] ? gov_now : TR("pas de cpufreq", "no cpufreq"); }

int pm_cpu_mhz(void)
{
    char b[24];
    if(tt_read_file(CPUFREQ "scaling_cur_freq", b, sizeof(b)) <= 0) return -1;
    long khz = 0;
    for(char *p = b; *p >= '0' && *p <= '9'; p++) khz = khz * 10 + (*p - '0');
    return khz / 1000;
}

static int playing(void) { return audio && (audio->state == AUD_PLAYING || audio->state == AUD_LOADING); }

static void reset_button(void)
{
    if(hw_fd >= 0) tt_ioctl(hw_fd, IOW_RESET_ONOFF_STATE, 0);
}

static int read_status(void)
{
    uint8_t st[8] = {0};
    if(hw_fd < 0 || tt_ioctl(hw_fd, IOR_HWSTATUS, (long)st) < 0) return -1;
    hw_status = st[0] | st[1] << 8;
    return 0;
}

int pm_usb_power(void) { return (hw_status & USB_DETECT_MASK) != 0; }

void pm_init(lv_display_t *d)
{
    disp = d;
    hw_fd = tt_open("/dev/hwstatus", TT_O_RDONLY);
    fb_fd = tt_open("/dev/fb", TT_O_RDWR);
    if(fb_fd < 0) fb_fd = tt_open("/dev/fb0", TT_O_RDWR);
    reset_button();
    read_status();
    set_governor("performance");
}

int pm_screen_off(void) { return screen_off; }
int pm_touch_wakes(void) { return settings.touch_wake || hw_fd < 0; }   /* no On/Off button: nothing else would */

void pm_sleep_screen(void)
{
    if(screen_off) return;
    screen_off = 1;
    off_since = tt_ms();
    lv_timer_pause(lv_display_get_refr_timer(disp));    /* no rendering while dark */
    hw_backlight_raw(0);
    if(fb_fd >= 0) tt_ioctl(fb_fd, FBIOBLANK, FB_BLANK_POWERDOWN);
}

void pm_wake(void)
{
    if(!screen_off) { lv_display_trigger_activity(disp); return; }
    screen_off = 0;
    set_governor("performance");
    if(fb_fd >= 0) tt_ioctl(fb_fd, FBIOBLANK, FB_BLANK_UNBLANK);
    lv_timer_resume(lv_display_get_refr_timer(disp));
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(disp);                                   /* draw before light comes on */
    hw_backlight_set(settings.backlight);
    lv_display_trigger_activity(disp);
}

void pm_deep_sleep(void)
{
    extern void mc_suspend(void);
    mc_suspend();                                        /* radio Bluetooth off, if asked */
    pm_sleep_screen();
    hw_settings_save();
    tt_sync();
    reset_button();
    /* blocks until the On/Off button wakes the TomTom up */
    write_str("/sys/power/state", "mem");
    /* back from suspend: the wake-up press latched ONOFF, ignore it, and the
     * button may still be down: wait for its release before reading it again */
    ignore_button_until = tt_ms() + 1500;
    wait_release = 1;
    reset_button();
    pm_wake();
    extern void mc_resume(void);
    mc_resume();
}

static void short_press(void)
{
    if(screen_off) pm_wake(); else pm_sleep_screen();
}

static void button(uint32_t now)
{
    if(hw_status & ONOFF_HELD_SUPPORTED) {
        /* patched kernel: we see the button itself -> short and long presses */
        int held = (hw_status & ONOFF_HELD_MASK) != 0;
        if(hw_status & ONOFF_MASK) reset_button();        /* latch not used */
        if(wait_release) { if(!held) wait_release = 0; return; }
        if(held && !pressing) { pressing = 1; press_t0 = now; long_fired = 0; }
        else if(held && pressing && !long_fired && now - press_t0 >= LONG_PRESS_MS) {
            long_fired = 1;
            if(screen_off) pm_wake();
            if(long_press_cb) long_press_cb();
        } else if(!held && pressing) {
            pressing = 0;
            if(!long_fired) short_press();
        }
        return;
    }
    /* stock kernel: only the latched event (button held ~0.4 s) */
    if(hw_status & ONOFF_MASK) {
        reset_button();
        if((int32_t)(now - ignore_button_until) >= 0) short_press();
    }
}

void pm_tick(void)
{
    uint32_t now = tt_ms();
    if(now - last_poll < 100) return;
    last_poll = now;

    while(tt_wait4(-1, 0, 1 /* WNOHANG */) > 0) ;      /* reap helper shells */

    if(read_status() == 0) button(now);

    if(!screen_off) {
        if(settings.screen_timeout > 0 && lv_display_get_inactive_time(disp) > (uint32_t)settings.screen_timeout * 1000)
            pm_sleep_screen();
        return;
    }

    /* screen off */
    set_governor(playing() ? "performance" : "powersave");
    if(settings.deep_sleep > 0 && !playing() && !pm_usb_power() &&
       now - off_since > (uint32_t)settings.deep_sleep * 60000)
        pm_deep_sleep();
}
