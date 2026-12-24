#ifndef POWER_H
#define POWER_H
#include "lvgl.h"

void pm_init(lv_display_t *disp);
void pm_tick(void);              /* call from the main loop */
int  pm_screen_off(void);
int  pm_touch_wakes(void);       /* a touch turns the screen back on */
void pm_wake(void);
void pm_sleep_screen(void);
int  pm_cpu_mhz(void);           /* current CPU frequency, -1 if unknown */
const char *pm_governor(void);
int  pm_usb_power(void);
void pm_deep_sleep(void);
void pm_set_long_press_cb(void (*cb)(void));   /* On/Off held ~1 s */
int  pm_has_long_press(void);       /* kernel exposes the live button state */        /* suspend to RAM now, returns after On/Off wake-up */

#endif
