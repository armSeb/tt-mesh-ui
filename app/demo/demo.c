/*
 * demo.c - plays "MAILLAGE" full screen on the TomTom.
 *
 * LVGL is paused: the scenes draw into an 8-bit canvas that is converted
 * through the palette straight into the framebuffer. The music is
 * synthesized by the audio process (audio.c, ACMD_DEMO), which publishes the
 * song time of what the speaker plays now: the picture follows that clock,
 * so picture and sound stay in sync whatever the frame rate.
 *
 * One touch shows the frame rate and "touch again to quit"; a second touch
 * within 3 s quits. Per-section frame rates go to the log (/tmp/tt-mesh-ui.log).
 */
#include "demo.h"
#include "gfx.h"
#include "song.h"
#include "../audio.h"
#include "../tt_sys.h"
#include "../gps.h"
#include "../mc.h"
#include "../i18n.h"
#include "lvgl.h"
#include <string.h>
#include <stdio.h>

extern int demo_fb(uint8_t **mem, int *w, int *h, int *stride, int *bpp, int *bgr);
extern int demo_touch(void);          /* main.c: 1 while the screen is touched */
extern void demo_touch_done(void);    /* main.c: forget the touch, LVGL must not see it */

static void blit(uint8_t *fb, int stride, int bpp, const uint16_t *pal)
{
    for(int y = 0; y < H; y++) {
        const uint8_t *s = rows[y];
        if(bpp == 16) {
            uint32_t *d = (uint32_t *)(fb + y * stride);
            for(int x = 0; x < W; x += 4) {
                uint32_t a = *(const uint32_t *)(s + x);
                d[0] = pal[a & 255] | (uint32_t)pal[(a >> 8) & 255] << 16;
                d[1] = pal[(a >> 16) & 255] | (uint32_t)pal[a >> 24] << 16;
                d += 2;
            }
        } else {
            uint32_t *d = (uint32_t *)(fb + y * stride);
            for(int x = 0; x < W; x++) {
                uint16_t c = pal[s[x]];
                uint32_t r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
                d[x] = (r << 16) | (g << 8) | b;
            }
        }
    }
}

int demo_run(void)
{
    uint8_t *fb;
    int w, h, stride, bpp, bgr;
    if(demo_fb(&fb, &w, &h, &stride, &bpp, &bgr) < 0 || (w & 3)) return -1;
    demo_en = !LANG_IS_FR;
    for(int y = 0; y < h; y++) memset(fb + y * stride, 0, w * bpp / 8);

    uint32_t t0 = tt_ms();
    if(demo_init(w, h) < 0) { demo_free(); tt_puts("demo: out of memory\n"); return -1; }
    char msg[96];
    snprintf(msg, sizeof(msg), "demo: %dx%d, tables in %u ms\n", w, h, (unsigned)(tt_ms() - t0));
    tt_puts(msg);

    int sound = audio != 0;
    if(sound) {
        audio->demo_stamp = 0;
        audio_cmd(ACMD_DEMO, 0);
        uint32_t w0 = tt_ms();
        while(!audio->demo_stamp && tt_ms() - w0 < 1500) tt_sleep_ms(10);
        if(!audio->demo_stamp) sound = 0;          /* no /dev/dsp: run on our own clock */
    }

    static uint16_t pal[256];
    uint32_t start = tt_ms(), last_poll = 0, overlay_until = 0, fps_t0 = start;
    int t = 0, frames = 0, fps = 0, touching = demo_touch(), quit = 0;
    int sect_frames[SONG_NSECT] = { 0 }, sect_ms[SONG_NSECT] = { 0 };
    while(!quit) {
        uint32_t now = tt_ms(), f0 = now;
        int nt;
        if(sound && audio->state == AUD_PLAYING) nt = audio->demo_ms + (int)(now - audio->demo_stamp);
        else nt = (int)(now - start);
        if(nt > t || nt < t - 200) t = nt;          /* never backwards (clock jitter) */
        if(t >= SONG_TOTAL_MS || (sound && audio->state != AUD_PLAYING && t > 1000)) break;

        int bright, flash;
        demo_frame(t, &bright, &flash);
        if(now < overlay_until) {
            snprintf(msg, sizeof(msg), TR("%d IMAGES/S - TOUCHER POUR QUITTER", "%d FPS - TOUCH TO QUIT"), fps);
            int size = W * 16 / (text_width(msg) + 8);
            text_draw(msg, 4 * size, (H - 12) * 16 - 6 * size, size, 255, 0);
        }
        pal_to565(pal, bright, flash, bgr);
        blit(fb, stride, bpp, pal);

        int touch = demo_touch();
        if(touch && !touching) {
            if(now < overlay_until) quit = 1;
            else overlay_until = now + 3000;
        }
        touching = touch;
        if(now - last_poll > 100) { gps_poll(); mc_poll(); last_poll = now; }

        frames++;
        if(now - fps_t0 >= 1000) { fps = frames * 1000 / (now - fps_t0); frames = 0; fps_t0 = now; }
        int sct = t / SONG_SECT_MS;
        uint32_t ft = tt_ms() - f0;
        if(sct < SONG_NSECT) { sect_frames[sct]++; sect_ms[sct] += ft; }
        if(ft < 16) tt_sleep_ms(16 - ft);           /* 60 images/s at most */
    }

    if(sound) audio_cmd(ACMD_STOP, 0);
    for(int s = 0; s < SONG_NSECT; s++)
        if(sect_frames[s]) {
            snprintf(msg, sizeof(msg), "demo: section %d: %d frames, %d ms/frame\n", s, sect_frames[s], sect_ms[s] / sect_frames[s]);
            tt_puts(msg);
        }
    demo_free();
    while(demo_touch()) tt_sleep_ms(20);            /* wait for the finger to leave */
    demo_touch_done();
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_display_trigger_activity(NULL);
    return 0;
}

/* --demo-shot fb.raw t: the picture at time t into the simulator's framebuffer (checks the ARM build) */
int demo_shot(int t)
{
    uint8_t *fb;
    int w, h, stride, bpp, bgr, bright, flash;
    static uint16_t pal[256];
    demo_en = !LANG_IS_FR;
    if(demo_fb(&fb, &w, &h, &stride, &bpp, &bgr) < 0 || demo_init(w, h) < 0) return 1;
    for(int k = 12; k >= 0; k--) demo_frame(t - k * 40, &bright, &flash);
    pal_to565(pal, bright, flash, bgr);
    blit(fb, stride, bpp, pal);
    return 0;
}

/* --demo-bench [w h frames]: ms per frame of every section, drawing and palette copy included */
int demo_bench(int w, int h, int frames)
{
    static uint16_t pal[256];
    static uint8_t fbm[480 * 272 * 2];
    if(w > 480 || h > 272 || demo_init(w, h) < 0) return 1;
    char msg[80];
    for(int s = 0; s < SONG_NSECT; s++) {
        uint32_t t0 = tt_ms();
        for(int f = 0; f < frames; f++) {
            int bright, flash;
            demo_frame(s * SONG_SECT_MS + 2000 + f * (SONG_SECT_MS - 4000) / frames, &bright, &flash);
            pal_to565(pal, bright, flash, 0);
            blit(fbm, w * 2, 16, pal);
        }
        uint32_t dt = tt_ms() - t0;
        snprintf(msg, sizeof(msg), "demo: section %d: %u ms/frame (%u images/s)\n", s, (unsigned)(dt / frames), (unsigned)(frames * 1000 / (dt ? dt : 1)));
        tt_puts(msg);
    }
    return 0;
}
