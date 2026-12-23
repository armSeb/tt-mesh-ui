/*
 * snd.c - music and sound effects of the Extreme Tux Racer port, mixed in the audio process.
 *
 * Everything is IMA ADPCM, mono, 22050 Hz, in blocks of 1024 bytes that stand alone. The music is read
 * from the card a few blocks at a time; the effects stay in memory.
 */
#include "pack.h"
#include "../tt_sys.h"
#include <stdlib.h>
#include <string.h>

#define BLOCK 1024
#define SPB   2041                                  /* samples in a block */
#define SRC_RATE 22050
#define CHUNK 8                                     /* blocks of music read at once: 0.7 s */

static const int16_t step_t[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157,
    173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
    13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int8_t index_t[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

typedef struct {
    uint8_t *data;                                  /* effects: everything; music: CHUNK blocks */
    int32_t size, block, off;                       /* bytes; block being played; music: place in the pack */
    int pos, pred, index, on, loop, stream;         /* pos = next sample of the block */
} voice_t;

static voice_t music, slide[SLIDES], hit, pickup;
static int pack = -1, step, frac, prev, cur, seen_music, seen_hit, seen_pickup, vol[SLIDES];

static void rewind_voice(voice_t *v) { v->block = v->pos = 0; v->on = v->data != 0; }

static inline int next(voice_t *v)
{
    if(!v->on) return 0;
    const uint8_t *b = v->data + (v->stream ? v->block % CHUNK : v->block) * BLOCK;
    if(v->pos == 0) {                               /* header: first sample, index */
        if(v->stream && v->block % CHUNK == 0) {
            int left = v->size - v->block * BLOCK;
            if(pack_read(pack, v->off + v->block * BLOCK, v->data, left < CHUNK * BLOCK ? left : CHUNK * BLOCK) < 0) { v->on = 0; return 0; }
        }
        v->pred = (int16_t)(b[0] | b[1] << 8);
        v->index = b[2] > 88 ? 88 : b[2];
        v->pos = 1;
        return v->pred;
    }
    int i = v->pos - 1, n = (b[4 + (i >> 1)] >> (i & 1) * 4) & 15, s = step_t[v->index], d = s >> 3;
    if(n & 4) d += s;
    if(n & 2) d += s >> 1;
    if(n & 1) d += s >> 2;
    int p = n & 8 ? v->pred - d : v->pred + d, x = v->index + index_t[n & 7];
    v->pred = p < -32768 ? -32768 : p > 32767 ? 32767 : p;
    v->index = x < 0 ? 0 : x > 88 ? 88 : x;
    if(++v->pos == SPB) {
        v->pos = 0;
        if(++v->block * BLOCK >= v->size) { v->block = 0; v->on = v->loop; }
    }
    return v->pred;
}

static void effect(voice_t *v, const char *name, int loop)
{
    memset(v, 0, sizeof(*v));
    v->data = pack_load(pack, name, &v->size);
    v->loop = loop;
    v->size &= ~(BLOCK - 1);
}

static void music_start(int k)
{
    static const char *const name[] = { "", "calm", "spunky", "race", "won", "lost" };
    music.on = 0;
    if(k <= SND_NONE || k > SND_LOST || !music.data) return;
    music.off = pack_find(pack, name[k], &music.size);
    if(music.off < 0) return;
    music.size &= ~(BLOCK - 1);
    music.loop = k <= SND_RACE; music.stream = 1;
    rewind_voice(&music);
}

int snd_open(int rate)
{
    snd_close();
    pack = pack_open();
    if(pack < 0) return -1;
    memset(&music, 0, sizeof(music));
    music.data = malloc(CHUNK * BLOCK);
    effect(&slide[SLIDE_SNOW], "snow", 1); effect(&slide[SLIDE_ROCK], "rock", 1); effect(&slide[SLIDE_ICE], "ice", 1);
    effect(&hit, "hit", 0); effect(&pickup, "pickup", 0);
    for(int i = 0; i < SLIDES; i++) { rewind_voice(&slide[i]); vol[i] = 0; }
    step = (int)(((int64_t)SRC_RATE << 16) / rate);
    frac = prev = cur = seen_music = seen_hit = seen_pickup = 0;
    return 0;
}

void snd_close(void)
{
    if(pack < 0) return;
    tt_close(pack);
    pack = -1;
    free(music.data); free(hit.data); free(pickup.data);
    for(int i = 0; i < SLIDES; i++) free(slide[i].data);
}

static int mix(void)
{
    int s = next(&music) * 160;
    for(int i = 0; i < SLIDES; i++) if(vol[i]) s += next(&slide[i]) * vol[i];
    if(hit.on) s += next(&hit) * 256;
    if(pickup.on) s += next(&pickup) * 256;
    s >>= 8;
    return s < -32768 ? -32768 : s > 32767 ? 32767 : s;
}

void snd_render(int16_t *out, int n, snd_ctl_t *c)
{
    static const int gain[SLIDES] = { 200, 256, 154 };          /* racing.cpp: SetSoundVolumes */
    if(c->music_seq != seen_music) { seen_music = c->music_seq; music_start(c->music); }
    if(c->hit_seq != seen_hit) { seen_hit = c->hit_seq; rewind_voice(&hit); }
    if(c->pickup_seq != seen_pickup) { seen_pickup = c->pickup_seq; rewind_voice(&pickup); }
    if(c->paused) { memset(out, 0, n * 2); return; }
    for(int i = 0; i < n; i++) {
        if((i & 31) == 0)                               /* volumes slide: no clicks */
            for(int k = 0; k < SLIDES; k++) {
                int want = c->slide == k ? c->slide_vol * gain[k] >> 8 : 0, d = want - vol[k];
                vol[k] += d > 6 ? 6 : d < -6 ? -6 : d;
            }
        if(step == 65536) { *out++ = (int16_t)mix(); continue; }
        *out++ = (int16_t)(prev + ((cur - prev) * (frac >> 2) >> 14));
        for(frac += step; frac >= 65536; frac -= 65536) { prev = cur; cur = mix(); }
    }
}
