/*
 * preview.c - render the demo on a PC (video frames + music), to check it
 * without a TomTom:
 *
 *   make -C tools/demo
 *   tools/demo/preview video 320 240 25 > frames.rgb ; tools/demo/preview wav > music.raw
 *   ffmpeg -f rawvideo -pix_fmt rgb24 -s 320x240 -r 25 -i frames.rgb \
 *          -f s16le -ar 22050 -ac 1 -i music.raw demo.mp4
 *
 *   preview video W H FPS [from_s to_s]   RGB24 frames on stdout
 *   preview shot W H t_ms                 one RGB24 frame on stdout
 *   preview wav                           the music, s16le mono 22050 Hz
 * DEMO_LANG=en: texts in English (French by default)
 */
#include "../../app/demo/demo.h"
#include "../../app/demo/gfx.h"
#include "../../app/demo/synth.h"
#include "../../app/demo/song.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void out_frame(int t, uint8_t *rgb)
{
    int bright, flash;
    uint16_t pal[256];
    demo_frame(t, &bright, &flash);
    pal_to565(pal, bright, flash, 0);
    for(int i = 0; i < W * H; i++) {
        uint16_t c = pal[cv[i]];
        int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
        rgb[i * 3] = (r << 3) | (r >> 2); rgb[i * 3 + 1] = (g << 2) | (g >> 4); rgb[i * 3 + 2] = (b << 3) | (b >> 2);
    }
    fwrite(rgb, 3, W * H, stdout);
}

int main(int argc, char **argv)
{
    const char *lang = getenv("DEMO_LANG");
    demo_en = lang && !strcmp(lang, "en");
    if(argc > 1 && !strcmp(argv[1], "wav")) {
        synth_init(22050);
        static int16_t b[1024];
        while(!synth_done()) { synth_render(b, 1024); fwrite(b, 2, 1024, stdout); }
        return 0;
    }
    if(argc < 5) { fprintf(stderr, "usage: see preview.c\n"); return 1; }
    int w = atoi(argv[2]), h = atoi(argv[3]);
    if(demo_init(w, h) < 0) return 1;
    uint8_t *rgb = malloc(w * h * 3);
    if(!strcmp(argv[1], "shot")) {
        int t = atoi(argv[4]);
        FILE *o = stdout;
        stdout = fopen("/dev/null", "wb");
        for(int k = 12; k > 0; k--) out_frame(t - k * 40, rgb);   /* feedback effects need a few frames */
        fclose(stdout); stdout = o;
        out_frame(t, rgb);
        return 0;
    }
    if(!strcmp(argv[1], "bench")) {          /* bench W H frames: time per section */
        int n = atoi(argv[4]);
        for(int sc = 0; sc < SONG_NSECT; sc++) {
            int bright, flash;
            struct timespec a, b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            for(int f = 0; f < n; f++) demo_frame(sc * SONG_SECT_MS + 2000 + f * (SONG_SECT_MS - 4000) / n, &bright, &flash);
            clock_gettime(CLOCK_MONOTONIC, &b);
            fprintf(stderr, "section %2d: %.3f ms/frame\n", sc, ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6) / n);
        }
        return 0;
    }
    int fps = atoi(argv[4]);
    double from = argc > 5 ? atof(argv[5]) : 0, to = argc > 6 ? atof(argv[6]) : SONG_TOTAL_MS / 1000.0;
    clock_t c0 = clock();
    long n = 0;
    for(long f = (long)(from * fps); f < (long)(to * fps); f++, n++) out_frame((int)(f * 1000 / fps), rgb);
    fprintf(stderr, "%ld frames, %.2f ms/frame on this PC\n", n, (clock() - c0) * 1000.0 / CLOCKS_PER_SEC / (n ? n : 1));
    return 0;
}
