/*
 * tt-mesh-ui - LVGL 9.2 system UI for the TomTom ONE (kernel 2.6.13 OABI)
 * Static binary, no libc runtime (OABI syscalls in tt_sys.h, newlib only for
 * string/malloc/math), pid 1's only child besides the audio process.
 */
#include "lvgl.h"
#include "tt_sys.h"
#include "ui.h"
#include "gps.h"
#include "mc.h"
#include "audio.h"
#include "hw.h"
#include "i18n.h"
#include "power.h"
#include "map_proc.h"
#include "map/ttmap.h"
#include <string.h>
#include <stdlib.h>

void tt_assert_fail(void)
{
    tt_puts("tt-mesh-ui: LVGL assertion failed\n");
    tt_exit(3);
}

static uint32_t tick_cb(void) { return tt_ms(); }

int sim_mode;                 /* --sim: no device, hw_restart_ui does nothing */
static int fb_init_sim(const char *path);
/* --------------------------------------------------------- framebuffer */

#define FBIOGET_VSCREENINFO 0x4600
#define FBIOGET_FSCREENINFO 0x4602

static uint8_t *fb_mem;
static uint32_t fb_w, fb_h, fb_bpp, fb_stride;
static int      fb_bgr;          /* red field at offset 0 -> swap R/B */

static int fb_init(void)
{
    uint32_t var[40];            /* struct fb_var_screeninfo (160 bytes) */
    uint8_t  fix[96];            /* struct fb_fix_screeninfo (68 bytes)  */

    int fd = tt_open("/dev/fb", TT_O_RDWR);
    if(fd < 0) fd = tt_open("/dev/fb0", TT_O_RDWR);
    if(fd < 0) { tt_puts("tt-mesh-ui: cannot open /dev/fb\n"); return -1; }

    if(tt_ioctl(fd, FBIOGET_VSCREENINFO, (long)var) < 0 ||
       tt_ioctl(fd, FBIOGET_FSCREENINFO, (long)fix) < 0) {
        tt_puts("tt-mesh-ui: FBIOGET_*SCREENINFO failed\n");
        return -1;
    }
    fb_w   = var[0];
    fb_h   = var[1];
    fb_bpp = var[6];
    fb_bgr = (var[8] == 0 && var[14] != 0);   /* red.offset == 0, blue.offset != 0 */
    uint32_t smem_len = *(uint32_t *)(fix + 20);
    fb_stride         = *(uint32_t *)(fix + 44);
    if(fb_stride == 0) fb_stride = fb_w * fb_bpp / 8;

    size_t len = fb_stride * fb_h;
    if(smem_len && smem_len < len) len = smem_len;
    fb_mem = tt_mmap(0, len, TT_PROT_READ | TT_PROT_WRITE, TT_MAP_SHARED, fd, 0);
    if(fb_mem == TT_MAP_FAILED) { tt_puts("tt-mesh-ui: mmap(/dev/fb) failed\n"); return -1; }

    tt_puts("tt-mesh-ui: fb "); tt_putnum(fb_w); tt_puts("x"); tt_putnum(fb_h);
    tt_puts(" "); tt_putnum(fb_bpp); tt_puts("bpp stride "); tt_putnum(fb_stride);
    tt_puts(fb_bgr ? " BGR\n" : " RGB\n");

    if(fb_bpp != 16 && fb_bpp != 32) { tt_puts("tt-mesh-ui: unsupported bpp\n"); return -1; }
    return 0;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    int32_t w = lv_area_get_width(a);
    const uint16_t *src = (const uint16_t *)px;

    for(int32_t y = a->y1; y <= a->y2; y++) {
        if(fb_bpp == 16) {
            uint16_t *dst = (uint16_t *)(fb_mem + y * fb_stride) + a->x1;
            if(!fb_bgr) {
                lv_memcpy(dst, src, w * 2);
            } else {
                for(int32_t x = 0; x < w; x++) {
                    uint16_t c = src[x];
                    dst[x] = (c >> 11) | (c & 0x07E0) | (c << 11);
                }
            }
        } else { /* 32 bpp XRGB8888 */
            uint32_t *dst = (uint32_t *)(fb_mem + y * fb_stride) + a->x1;
            for(int32_t x = 0; x < w; x++) {
                uint16_t c = src[x];
                uint32_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
                r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2);
                dst[x] = fb_bgr ? (b << 16) | (g << 8) | r : (r << 16) | (g << 8) | b;
            }
        }
        src += w;
    }
    lv_display_flush_ready(disp);
}

/* ---------------------------------------------------------- touchscreen */

/*
 * TomTom touchscreen driver (drivers/barcelona/ts): calibration = MATRIX
 * { long An..Fn, Divider; int xMin, xMax, yMin, yMax } (44 bytes). Only the
 * four bounds are used by the driver. They come from the factory file
 * /mnt/flash/sysfile/cal (16 bytes: xMin, xMax, yMax, yMin), or from the
 * user's file ("xMax xMin yMax yMin"), same rules as TomTom's ttcalib.
 */
#define TS_GET_CAL     0x802C660A   /* _IOR('f', 10, MATRIX) */
#define TS_SET_CAL     0x402C660B   /* _IOW('f', 11, MATRIX) */
#define TS_SET_RAW_ON  0x0000660E   /* _IO('f', 14) */
#define TS_SET_RAW_OFF 0x0000660F   /* _IO('f', 15) */

typedef struct { uint16_t pressure, x, y, pad; } ts_event_t;
typedef struct { int32_t An, Bn, Cn, Dn, En, Fn, Divider, xMin, xMax, yMin, yMax; } ts_matrix_t;

static int        ts_fd = -1;
static ts_event_t ts_last;

static int parse_ints(const char *s, int *v, int n)
{
    int k = 0;
    while(*s && k < n) {
        while(*s && (*s < '0' || *s > '9') && *s != '-') s++;
        if(!*s) break;
        int neg = *s == '-'; if(neg) s++;
        int x = 0; while(*s >= '0' && *s <= '9') x = x * 10 + (*s++ - '0');
        v[k++] = neg ? -x : x;
    }
    return k;
}

/* the user's calibration (Paramètres > Affichage) lives in the internal flash,
 * mounted before the UI starts; the SD card (internal memory on the XL) is
 * mounted in the background a few seconds later, so its calib.txt is only a
 * copy, read when the flash has none. */
#define CALIB_FLASH "/mnt/flash/tt-mesh-ui.cal"
#define CALIB_SD    "/mnt/sdcard/calib.txt"
static int ts_cal_from_sd;        /* 1 = no user calibration found yet: look at the SD card once mounted */

static void ts_calibrate(void)
{
    int xmin, xmax, ymin, ymax, v[4];
    char txt[128];
    ts_cal_from_sd = 0;
    if((tt_read_file(CALIB_FLASH, txt, sizeof(txt)) > 0 || tt_read_file(CALIB_SD, txt, sizeof(txt)) > 0)
       && parse_ints(txt, v, 4) == 4) {
        xmax = v[0]; xmin = v[1]; ymax = v[2]; ymin = v[3];
    } else {
        ts_cal_from_sd = 1;
        int fd = tt_open("/mnt/flash/sysfile/cal", TT_O_RDONLY);
        if(fd < 0 || tt_read(fd, v, 16) != 16) { if(fd >= 0) tt_close(fd); tt_puts("tt-mesh-ui: no touchscreen calibration\n"); return; }
        tt_close(fd);
        xmin = v[0]; xmax = v[1]; ymax = v[2]; ymin = v[3];
    }
    if(xmin == xmax || ymin == ymax) { tt_puts("tt-mesh-ui: bad touchscreen calibration\n"); return; }
    ts_matrix_t m;
    memset(&m, 0, sizeof(m));
    tt_ioctl(ts_fd, TS_GET_CAL, (long)&m);       /* keep An..Divider as the driver has them */
    m.xMin = xmin; m.xMax = xmax; m.yMin = ymin; m.yMax = ymax;
    if(tt_ioctl(ts_fd, TS_SET_CAL, (long)&m) == 0) {
        tt_puts("tt-mesh-ui: touchscreen x "); tt_putnum(xmin); tt_puts(".."); tt_putnum(xmax);
        tt_puts(" y "); tt_putnum(ymin); tt_puts(".."); tt_putnum(ymax); tt_puts("\n");
    }
}

static void ts_init(void)
{
    ts_fd = tt_open("/dev/ts", TT_O_RDONLY | TT_O_NOCTTY | TT_O_NONBLOCK);
    if(ts_fd < 0) { tt_puts("tt-mesh-ui: cannot open /dev/ts (no touch)\n"); return; }
    ts_calibrate();
    tt_ioctl(ts_fd, TS_SET_RAW_OFF, 0);
}

/* touchscreen calibration tool (calib.c): raw samples go to the hook, not to LVGL */
void (*ts_raw_hook)(int pressed, int x, int y);

int ts_raw_mode(int on)
{
    if(ts_fd < 0) return -1;
    return tt_ioctl(ts_fd, on ? TS_SET_RAW_ON : TS_SET_RAW_OFF, 0);
}

int ts_get_bounds(int *b)          /* xMin, xMax, yMin, yMax */
{
    ts_matrix_t m;
    if(ts_fd < 0 || tt_ioctl(ts_fd, TS_GET_CAL, (long)&m) < 0) return -1;
    b[0] = m.xMin; b[1] = m.xMax; b[2] = m.yMin; b[3] = m.yMax;
    return 0;
}

int ts_set_bounds(const int *b)
{
    ts_matrix_t m;
    if(ts_fd < 0) return -1;
    memset(&m, 0, sizeof(m));
    tt_ioctl(ts_fd, TS_GET_CAL, (long)&m);
    m.xMin = b[0]; m.xMax = b[1]; m.yMin = b[2]; m.yMax = b[3];
    return tt_ioctl(ts_fd, TS_SET_CAL, (long)&m);
}

void ts_reload_calibration(void) { if(ts_fd >= 0) ts_calibrate(); }

/* main loop, every few seconds: a calib.txt found on the SD card once it is
 * mounted (saved by 0.7.5 - 0.8.2, or by TomTom's ttcalib) is applied and
 * copied to the flash, where it is found at the next start */
static void ts_calib_sd_poll(void)
{
    static uint32_t last;
    if(!ts_cal_from_sd || ts_fd < 0 || tt_ms() - last < 2000) return;
    last = tt_ms();
    extern int hw_sd_mounted(void);
    if(!hw_sd_mounted()) return;
    ts_cal_from_sd = 0;                          /* look only once */
    char txt[128];
    int n = tt_read_file(CALIB_SD, txt, sizeof(txt)), v[4];
    if(n <= 0 || parse_ints(txt, v, 4) != 4) return;
    int fd = tt_open(CALIB_FLASH, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    if(fd >= 0) { tt_write(fd, txt, n); tt_close(fd); tt_sync(); }
    ts_calibrate();
}
int  ts_present(void) { return ts_fd >= 0; }

static void ts_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    ts_event_t ev;
    if(ts_raw_hook) {
        while(ts_fd >= 0 && tt_read(ts_fd, &ev, sizeof(ev)) == (long)sizeof(ev))
            if(ts_raw_hook) ts_raw_hook(ev.pressure != 0, ev.x, ev.y);
        data->state = LV_INDEV_STATE_RELEASED;
        ts_last.pressure = 0;
        return;
    }
    if(ts_fd >= 0) {
        /* drain everything that is pending, keep the latest sample */
        while(tt_read(ts_fd, &ev, sizeof(ev)) == (long)sizeof(ev)) ts_last = ev;
    }
    /* screen off: a touch wakes the screen at most (setting), it never reaches the widgets */
    static int swallow;
    if(pm_screen_off() && ts_last.pressure) { if(pm_touch_wakes()) pm_wake(); swallow = 1; }
    if(swallow) {
        if(!ts_last.pressure) swallow = 0;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    int32_t x = ts_last.x, y = ts_last.y;
    if(x >= (int32_t)fb_w) x = fb_w - 1;
    if(y >= (int32_t)fb_h) y = fb_h - 1;
    data->point.x = x;
    data->point.y = y;
    data->state = ts_last.pressure ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}


/* demo (demo/demo.c): direct access to the screen and the touchscreen while LVGL is paused */
int demo_fb(uint8_t **mem, int *w, int *h, int *stride, int *bpp, int *bgr)
{
    if(!fb_mem) return -1;
    *mem = fb_mem; *w = fb_w; *h = fb_h; *stride = fb_stride; *bpp = fb_bpp; *bgr = fb_bgr;
    return 0;
}

int demo_touch(void)
{
    ts_event_t ev;
    while(ts_fd >= 0 && tt_read(ts_fd, &ev, sizeof(ev)) == (long)sizeof(ev)) ts_last = ev;
    return ts_last.pressure != 0;
}

int demo_touch_xy(int *x, int *y)       /* same, with the position */
{
    int p = demo_touch();
    *x = ts_last.x < fb_w ? ts_last.x : (int)fb_w - 1;
    *y = ts_last.y < fb_h ? ts_last.y : (int)fb_h - 1;
    return p;
}

void demo_touch_done(void) { ts_last.pressure = 0; }

/* no usable /dev/fb (screen unplugged, driver error): keep running headless in
 * a memory framebuffer, so that GPS, music, settings and the USB network
 * (telnet, for debugging) still work */
static int fb_init_headless(void)
{
    fb_w = 320; fb_h = 240; fb_bpp = 16; fb_stride = 640; fb_bgr = 0;
    fb_mem = malloc(fb_stride * fb_h);
    if(!fb_mem) return -1;
    tt_puts("tt-mesh-ui: no framebuffer, running headless\n");
    return 0;
}

static int fb_init_sim(const char *path)
{
    int fd = tt_open(path, TT_O_RDWR);
    if(fd < 0) { tt_puts("tt-mesh-ui: cannot open sim file\n"); return -1; }
    /* the file size picks the screen: 480x272x2 bytes = XL, anything else = ONE */
    struct tt_kstat st;
    int xl = tt_fstat(fd, &st) == 0 && st.st_size >= 480 * 272 * 2;
    fb_w = xl ? 480 : 320; fb_h = xl ? 272 : 240; fb_bpp = 16; fb_stride = fb_w * 2; fb_bgr = 0;
    fb_mem = tt_mmap(0, fb_stride * fb_h, TT_PROT_READ | TT_PROT_WRITE, TT_MAP_SHARED, fd, 0);
    return fb_mem == TT_MAP_FAILED ? -1 : 0;
}

/* canned NMEA for the simulator (Landes, 3D fix, 9 satellites) */
static const char *sim_nmea =
    "$GPGGA,093512.000,4353.6210,N,00049.8730,W,1,07,1.1,62.4,M,49.6,M,,0000*7B\r\n"
    "$GPGSA,A,3,02,05,12,13,15,18,25,,,,,,1.9,1.1,1.5*32\r\n"
    "$GPGSV,3,1,09,02,45,054,42,05,21,288,35,12,67,233,44,13,12,040,28*7B\r\n"
    "$GPGSV,3,2,09,15,30,140,39,18,55,315,41,25,40,190,37,29,08,098,18*76\r\n"
    "$GPGSV,3,3,09,31,05,340,*40\r\n"
    "$GPRMC,093512.000,A,4353.6210,N,00049.8730,W,47.25,212.4,151226,,,A*77\r\n";

/* LVGL draw buffer: half a screen (malloc'd once the screen size is known) */
static uint8_t *draw_buf;
static uint32_t draw_buf_size;

char **tt_envp;

/*
 * Write the gzip'd initramfs section of a TTBL image to stdout. Used by /etc/rc
 * to fetch the GL GPS daemon from the TomTom's OWN firmware on first boot, so
 * that no TomTom binary is ever shipped with this system. It is section 0 in
 * the ONE's images and section 1 in the XL's (kernel first): take the first
 * section that starts with the gzip magic.
 */
static int ttbl_sec0(const char *path)
{
    int fd = tt_open(path, TT_O_RDONLY);
    if(fd < 0) return 1;
    uint32_t h[3];
    if(tt_read(fd, h, 4) != 4 || h[0] != 0x4C425454 /* "TTBL" */) { tt_close(fd); return 1; }
    static char buf[16384];
    for(int sec = 0; sec < 4; sec++) {
        if(tt_read(fd, h, 10) != 10 || h[0] == 0) break;   /* len, load address, 2 data bytes */
        uint32_t left = h[0] - 2;
        if((h[2] & 0xFFFF) == 0x8B1F) {                     /* gzip */
            tt_write(1, &h[2], 2);
            while(left) {
                long n = tt_read(fd, buf, left < sizeof(buf) ? left : sizeof(buf));
                if(n <= 0) break;
                tt_write(1, buf, n);
                left -= n;
            }
            tt_close(fd);
            return left ? 1 : 0;
        }
        if(tt_lseek(fd, left + 16, 1 /* SEEK_CUR */) < 0) break;   /* data + signature */
    }
    tt_close(fd);
    return 1;
}

/* --map-bench file.ttm z [lon lat]: time the renderer on a 4x3 block of tiles
 * (a bit more than one 320x240 screen) around a point, default the map centre */
static int map_bench(int argc, char **argv)
{
    ttmap_t *m = ttmap_open(argv[2]);
    if(!m) { tt_puts("map: cannot open\n"); return 1; }
    ttmap_info_t in; ttmap_info(m, &in);
    int z = atoi(argv[3]);
    int32_t cx, cy;
    if(argc > 5) ttmap_lonlat_to_px((int32_t)(atof(argv[4]) * 1e6), (int32_t)(atof(argv[5]) * 1e6), z, &cx, &cy);
    else {
        int s = in.zmax - z;
        cx = s >= 0 ? (in.bx0 / 2 + in.bx1 / 2) >> s : (in.bx0 / 2 + in.bx1 / 2) << -s;
        cy = s >= 0 ? (in.by0 / 2 + in.by1 / 2) >> s : (in.by0 / 2 + in.by1 / 2) << -s;
    }
    static uint16_t tile[256 * 256] __attribute__((aligned(4)));
    uint32_t total = 0, worst = 0;
    int n = 0;
    tt_puts("map: z"); tt_putnum(z); tt_puts(", "); tt_putnum(in.tiles); tt_puts(" tiles in file\n");
    for(int ty = (cy >> 8) - 1; ty <= (cy >> 8) + 1; ty++)
        for(int tx = (cx >> 8) - 2; tx <= (cx >> 8) + 1; tx++) {
            ttmap_stats_t st;
            uint32_t t0 = tt_ms();
            ttmap_render(m, z, tx, ty, tile, 256, 0, &st);
            uint32_t dt = tt_ms() - t0;
            total += dt; n++;
            if(dt > worst) worst = dt;
            tt_puts("  tile "); tt_putnum(tx); tt_puts(","); tt_putnum(ty); tt_puts(": "); tt_putnum(dt);
            tt_puts(" ms, "); tt_putnum(st.edges); tt_puts(" edges, "); tt_putnum(st.glyphs); tt_puts(" glyphs\n");
        }
    tt_puts("map: "); tt_putnum(n); tt_puts(" tiles, total "); tt_putnum(total); tt_puts(" ms, mean ");
    tt_putnum(total / n); tt_puts(" ms, worst "); tt_putnum(worst); tt_puts(" ms\n");
    ttmap_close(m);
    return 0;
}

int main(int argc, char **argv)
{
    tt_envp = argv + argc + 1;          /* environment as given by /etc/rc */
    tt_puts("tt-mesh-ui: start\n");

    int force_lang = -1;                                 /* --lang en|fr before any other option */
    if(argc > 2 && !strcmp(argv[1], "--lang")) {
        force_lang = !strcmp(argv[2], "fr") ? LANG_FR : LANG_EN;
        argv[2] = argv[0]; argv += 2; argc -= 2;
        settings.lang = force_lang;                      /* also for the tools below (--demo-shot) */
    }

    if(argc > 2 && !strcmp(argv[1], "--ttbl-sec0"))     /* --ttbl-sec0 ttsystem > initramfs.gz */
        return ttbl_sec0(argv[2]);

    if(argc > 6 && !strcmp(argv[1], "--map-tile")) {   /* --map-tile file.ttm z x y out.raw (check vs PC) */
        ttmap_t *mp = ttmap_open(argv[2]);
        static uint16_t t[256 * 256] __attribute__((aligned(4)));
        if(!mp || ttmap_render(mp, atoi(argv[3]), atoi(argv[4]), atoi(argv[5]), t, 256, 0, 0)) return 1;
        int fd = tt_open(argv[6], TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
        tt_write(fd, t, sizeof(t)); tt_close(fd);
        return 0;
    }
    if(argc > 3 && !strcmp(argv[1], "--map-bench"))    /* --map-bench file.ttm z [lon lat] */
        return map_bench(argc, argv);

    if(argc > 3 && !strcmp(argv[1], "--demo-shot")) {  /* --demo-shot fb.raw t_ms: one picture of the demo */
        if(fb_init_sim(argv[2]) < 0) return 1;
        extern int demo_shot(int t);
        return demo_shot(atoi(argv[3]));
    }
    if(argc > 1 && !strcmp(argv[1], "--demo-bench")) { /* time every scene of the demo, no sound, no screen */
        extern int demo_bench(int w, int h, int frames);
        return demo_bench(argc > 2 ? atoi(argv[2]) : 320, argc > 3 ? atoi(argv[3]) : 240, argc > 4 ? atoi(argv[4]) : 60);
    }
    if(argc > 3 && !strcmp(argv[1], "--etr-shot")) {   /* --etr-shot fb.raw t_ms [course]: the sledge game at a time (<= 0: its menus) */
        if(fb_init_sim(argv[2]) < 0) return 1;
        extern int etr_shot(int t, int course);
        return etr_shot(atoi(argv[3]), argc > 4 ? atoi(argv[4]) : 0);
    }
    if(argc > 1 && !strcmp(argv[1], "--etr-bench")) {  /* --etr-bench [480 272 [course]]: ms per frame over a whole race */
        extern int etr_bench(int w, int h, int course);
        return etr_bench(argc > 2 ? atoi(argv[2]) : 480, argc > 3 ? atoi(argv[3]) : 272, argc > 4 ? atoi(argv[4]) : 0);
    }
    if(argc > 1 && !strcmp(argv[1], "--llm-bench")) {  /* --llm-bench ["opening" [seed]]: a story and its speed */
        extern int stories_bench(int is_chat, const char *opening, int seed);
        return stories_bench(0, argc > 2 ? argv[2] : "Once upon a time", argc > 3 ? atoi(argv[3]) : 1);
    }
    if(argc > 1 && !strcmp(argv[1], "--chat-bench")) { /* --chat-bench ["question" [seed]]: the same with the assistant */
        extern int stories_bench(int is_chat, const char *opening, int seed);
        return stories_bench(1, argc > 2 ? argv[2] : "What is the capital of France?", argc > 3 ? atoi(argv[3]) : 1);
    }
    if(argc > 3 && !strcmp(argv[1], "--render"))       /* --render in.xm out.raw seconds */
        return audio_render_test(argv[2], argv[3], argc > 4 ? argv[4][0] - '0' : 5);

    int sim_tab = 0, sim_vis = 0;
    if(argc > 2 && !strcmp(argv[1], "--sim")) {        /* --sim fb.raw tab [module] [vis] */
        sim_mode = 1;
        if(fb_init_sim(argv[2]) < 0) return 1;
        sim_tab = argc > 3 ? atoi(argv[3]) : 0;
        if(argc > 4) audio_sim(argv[4]);
        if(argc > 5) sim_vis = argv[5][0] - '0';
        extern int hw_sim_sd; hw_sim_sd = tt_file_exists("/mnt/sdcard");
        mapr_start();
    } else {
        audio_start();                       /* fork early: small children */
        mapr_start();
        if(fb_init() < 0) fb_init_headless();
        ts_init();
    }

    hw_init();
    hw_settings_load();                      /* flash copy: available at once */
    if(force_lang >= 0) settings.lang = force_lang;
    hw_backlight_set(settings.backlight);
    audio_set_volume(settings.volume);
    gps_init();
    mc_init();
    if(!settings.gps_on) hw_gps_enable(0);
    if(sim_mode) {
        static char nmea[1024];           /* /tmp/mc-sim-nmea: another position */
        int nn = tt_read_file("/tmp/mc-sim-nmea", nmea, sizeof(nmea));
        if(nn > 0) { gps_feed(nmea, nn); gps_feed("\r\n", 2); } else gps_feed(sim_nmea, strlen(sim_nmea));
        strcpy(gps.status, TR("position 3D (GL)", "3D position (GL)"));
        extern int64_t tz_sim_time; tz_sim_time = 1797327312LL;   /* 2026-12-15 09:35:12 UTC */
        if(!mc_sim_dev()) mc_sim();   /* /tmp/mc-sim-dev names a pty: talk to tools/fake_radio.py */
    }

    extern int ui_scr_w, ui_scr_h;
    ui_scr_w = fb_w; ui_scr_h = fb_h;
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *disp = lv_display_create(fb_w, fb_h);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(disp, flush_cb);
    draw_buf_size = fb_w * (fb_h / 2) * 2;
    draw_buf = malloc(draw_buf_size + 8);
    draw_buf = (uint8_t *)(((uintptr_t)draw_buf + 7) & ~(uintptr_t)7);
    lv_display_set_buffers(disp, draw_buf, NULL, draw_buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_theme_t *th = lv_theme_default_init(disp, lv_color_hex(0x4c9bff), lv_color_hex(0x4ade80), 1, &tt_font_14);
    lv_display_set_theme(disp, th);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, ts_read_cb);

    ui_build();
    if(!sim_mode) pm_init(disp);
    if(settings.usb_debug && !sim_mode) hw_usb_debug(1);

    if(sim_mode) {
        ui_sim(sim_tab);
        ui_set_vis_mode(sim_vis);
        uint32_t t0 = tt_ms(), sim_ms = tt_file_exists("/tmp/mc-sim-dev") ? 12000 : 3500;
        char ms[16];
        if(tt_read_file("/tmp/mc-sim-ms", ms, sizeof(ms)) > 0) sim_ms = atoi(ms);   /* longer runs */
        while(tt_ms() - t0 < sim_ms) {
            audio_sim_step();
            if(tt_file_exists("/tmp/mc-sim-resume")) { tt_unlink("/tmp/mc-sim-resume"); mc_resume(); }  /* fake wake-up */
            mc_poll();
            lv_timer_handler();
            tt_sleep_ms(5);
        }
        lv_refr_now(NULL);
        return 0;
    }

    for(;;) {
        gps_poll();
        mc_poll();
        ts_calib_sd_poll();
        pm_tick();
        uint32_t idle = lv_timer_handler();
        if(pm_screen_off()) idle = 50;          /* dark: slow loop, low CPU */
        else if(idle > 5) idle = 5;
        tt_sleep_ms(idle ? idle : 1);
    }
}
