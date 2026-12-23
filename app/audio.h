#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>
#include "etr/pack.h"

enum { AUD_IDLE = 0, AUD_LOADING, AUD_PLAYING, AUD_PAUSED, AUD_ENDED, AUD_ERROR };
enum { ACMD_NONE = 0, ACMD_PLAY, ACMD_STOP, ACMD_PAUSE, ACMD_NEXTPOS, ACMD_PREVPOS, ACMD_BEEP, ACMD_CHIME, ACMD_DEMO, ACMD_GAME };

#define VIS_BANDS 32
#define VIS_CH    16          /* channels exported for the VU meters */
#define VIS_RING  32
#define PAT_CH    8           /* channels exported for the tracker view */
#define PAT_ROWS  256

/* one analysis frame, stamped with the time it will actually be heard */
typedef struct {
    uint32_t t_ms;
    int16_t  pos, row;
    uint8_t  fft[VIS_BANDS];  /* 0..100 */
    uint8_t  ch[VIS_CH];      /* 0..100 */
    uint8_t  hit[VIS_CH];     /* note triggered on this row */
} vis_frame_t;

typedef struct {
    int16_t pos, rows, nch;
    uint8_t note[PAT_ROWS][PAT_CH];   /* libxmp note+1, 0 = none, 0x81.. = off/cut/fade */
} pat_snap_t;

/* shared between the UI process and the audio process (anonymous shared mapping) */
typedef struct {
    volatile int  cmd_seq;
    volatile int  cmd;
    char          path[256];

    volatile int  volume;         /* 0..100, applied by the audio process */
    volatile int  volume_seq;

    volatile int  state;          /* AUD_* */
    volatile int  pos, len, pattern, row, num_rows;
    volatile int  time_ms, total_ms, bpm, speed;
    volatile int  nch;            /* module channels */
    volatile int  rate, channels;
    char          title[64];
    char          type[48];
    char          err[80];

    volatile int  demo_ms;        /* demo music: song time heard at demo_stamp (tt_ms) */
    volatile uint32_t demo_stamp;

    snd_ctl_t     game;           /* Tux Racer: music and effects to play (etr/snd.c) */

    volatile uint32_t vis_head;   /* number of frames written */
    vis_frame_t   vis[VIS_RING];
    pat_snap_t    pat[2];         /* indexed by pos & 1 */
} audio_shm_t;

extern audio_shm_t *audio;

int  audio_start(void);           /* fork the audio process */
void audio_cmd(int cmd, const char *path);
void audio_set_volume(int pct);
void audio_shutdown(void);
const vis_frame_t *audio_vis_now(void);   /* frame matching what is heard now */
int  audio_render_test(const char *in, const char *out, int seconds);   /* host test */
int  audio_sim(const char *in);   /* sim: decode in the UI process (no /dev/dsp) */
void audio_sim_step(void);

#endif
