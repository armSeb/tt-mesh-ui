/* pack.h - tuxracer.dat: courses, music and sounds of Extreme Tux Racer, made by tools/etr/mketr.py */
#ifndef ETR_PACK_H
#define ETR_PACK_H
#include <stdint.h>

int   pack_open(void);                              /* a file descriptor, < 0 without the file */
int   pack_find(int fd, const char *name, int32_t *size);     /* offset, or -1 */
int   pack_read(int fd, int32_t off, void *buf, int n);       /* 0 = all read */
void *pack_load(int fd, const char *name, int32_t *size);     /* malloc, or 0 */
extern const char *pack_test_path;                  /* simulator */

/* sounds (snd.c), called by the audio process */
enum { SND_NONE, SND_CALM, SND_SPUNKY, SND_RACE, SND_WON, SND_LOST };
enum { SLIDE_SNOW, SLIDE_ROCK, SLIDE_ICE, SLIDES };     /* same order as TR_* */
typedef struct {
    volatile int music, music_seq;                  /* SND_*, counter: starts over when it changes */
    volatile int slide, slide_vol;                  /* SLIDE_*, 0..256 */
    volatile int hit_seq, pickup_seq;               /* counters: one more = plays once */
    volatile int paused, ready;
} snd_ctl_t;
int  snd_open(int rate);                            /* 0, or -1 without the pack */
void snd_render(int16_t *out, int n, snd_ctl_t *c); /* mono */
void snd_close(void);
#endif
