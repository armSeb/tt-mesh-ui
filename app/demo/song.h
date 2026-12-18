/*
 * song.h - the score of the "MAILLAGE" demo, shared by the synthesizer (audio
 * process) and the visuals (UI process) so that both follow the same bars.
 *
 * 125 BPM, 16th-note steps of exactly 120 ms, 16 steps per bar, 16 bars per
 * section, 11 sections: 5 min 38 s, plus the reverb tail of the last chord.
 */
#ifndef DEMO_SONG_H
#define DEMO_SONG_H
#include <stdint.h>

#define SONG_STEP_MS     120
#define SONG_BAR_MS      (16 * SONG_STEP_MS)
#define SONG_SECT_MS     (16 * SONG_BAR_MS)
#define SONG_NSECT       11
#define SONG_END_MS      (SONG_NSECT * SONG_SECT_MS)
#define SONG_TOTAL_MS    (SONG_END_MS + 4000)

enum {
    F_KICK = 1 << 0, F_HAT = 1 << 1, F_OHAT = 1 << 2, F_SNARE = 1 << 3,
    F_BASS = 1 << 4, F_ROLLBASS = 1 << 5, F_PAD = 1 << 6, F_ARP = 1 << 7,
    F_LEAD = 1 << 8, F_LEADOCT = 1 << 9, F_RISER = 1 << 10, F_ROLL = 1 << 11,
    F_CRASH = 1 << 12, F_ACID = 1 << 13, F_HAT16 = 1 << 14, F_BREAK = 1 << 15,
    F_SUB = 1 << 16, F_FILL = 1 << 17,
};

/* scenes, one per section */
enum { SC_INTRO, SC_MESH, SC_TUNNEL, SC_OBJECTS, SC_WAVES, SC_VOXEL, SC_CUBES,
       SC_PARTICLES, SC_KALEIDO, SC_FINALE, SC_OUTRO };

typedef struct {
    uint32_t flags;
    uint8_t  prog;          /* chord progression */
    int8_t   transpose;
    int8_t   lead;          /* lead melody, -1 = none */
    uint8_t  lead_bar;      /* first bar of the lead */
    uint8_t  arp_bar;       /* first bar of the arpeggio */
    uint8_t  drum_bar;      /* first bar of the drums */
    uint8_t  drum_end;      /* drums stop at this bar */
    uint8_t  cut0, cut1;    /* pad / arp filter, start and end of the section (0..127) */
} song_sect_t;

static const song_sect_t song[SONG_NSECT] = {
    /* intro: pad that opens, arpeggio from bar 8, riser */
    { F_PAD | F_ARP | F_RISER,                                                     0, 0, -1, 16,  8, 16, 16,  30,  80 },
    /* mesh: four on the floor, offbeat bass */
    { F_KICK | F_HAT | F_BASS | F_PAD | F_ARP | F_CRASH | F_FILL,                  0, 0, -1, 16,  0,  0, 16,  70,  90 },
    /* tunnel: snare, rolling bass, the lead comes in */
    { F_KICK | F_HAT | F_OHAT | F_SNARE | F_ROLLBASS | F_PAD | F_ARP | F_LEAD | F_CRASH | F_RISER | F_ROLL,
                                                                                   0, 0,  0,  8,  0,  0, 16,  80, 100 },
    /* objects: everything */
    { F_KICK | F_HAT16 | F_OHAT | F_SNARE | F_ROLLBASS | F_PAD | F_ARP | F_LEAD | F_CRASH | F_FILL,
                                                                                   0, 0,  0,  0,  0,  0, 16, 100, 100 },
    /* waves: breakdown */
    { F_PAD | F_ARP | F_LEAD | F_SUB | F_CRASH,                                    1, 0,  1,  4,  0, 16, 16,  90,  60 },
    /* voxel: build-up */
    { F_KICK | F_HAT | F_BASS | F_PAD | F_ARP | F_RISER | F_ROLL,                  0, 0, -1, 16,  0,  4, 16,  50, 105 },
    /* cubes: drop */
    { F_KICK | F_HAT16 | F_OHAT | F_SNARE | F_ROLLBASS | F_PAD | F_ARP | F_LEAD | F_CRASH | F_FILL,
                                                                                   0, 0,  0,  0,  0,  0, 16, 100, 100 },
    /* particles: drop, lead doubled an octave up */
    { F_KICK | F_HAT16 | F_OHAT | F_SNARE | F_ROLLBASS | F_PAD | F_ARP | F_LEAD | F_LEADOCT | F_CRASH | F_FILL,
                                                                                   0, 0,  0,  0,  0,  0, 16, 100, 100 },
    /* kaleidoscope: acid groove, break on the last bar */
    { F_KICK | F_HAT16 | F_OHAT | F_SNARE | F_BASS | F_ACID | F_PAD | F_ARP | F_RISER | F_BREAK,
                                                                                   2, 0, -1, 16,  0,  0, 15,  70,  95 },
    /* finale: key change, everything */
    { F_KICK | F_HAT16 | F_OHAT | F_SNARE | F_ROLLBASS | F_PAD | F_ARP | F_LEAD | F_LEADOCT | F_CRASH | F_FILL,
                                                                                   0, 2,  0,  0,  0,  0, 16, 105, 105 },
    /* outro: drums leave, final chord */
    { F_KICK | F_HAT | F_BASS | F_PAD | F_ARP | F_LEAD | F_CRASH,                  0, 2,  2,  8,  0,  0,  8,  95,  40 },
};

/* where the music is, for the visuals */
typedef struct {
    int sect, bar, step;      /* bar in the section, step in the bar */
    int sect_ms, bar_ms;      /* time since the start of the section / bar */
    int beat_ms;              /* time since the last quarter note */
    int kick, snare;          /* 1 if a kick / snare is playing in this beat */
} song_pos_t;

static inline void song_where(int t, song_pos_t *p)
{
    if(t < 0) t = 0;
    p->sect = t / SONG_SECT_MS;
    if(p->sect >= SONG_NSECT) p->sect = SONG_NSECT - 1;
    p->sect_ms = t - p->sect * SONG_SECT_MS;
    p->bar = p->sect_ms / SONG_BAR_MS;
    if(p->bar > 15) p->bar = 15;
    p->bar_ms = p->sect_ms - p->bar * SONG_BAR_MS;
    p->step = p->bar_ms / SONG_STEP_MS;
    p->beat_ms = p->bar_ms % (4 * SONG_STEP_MS);
    const song_sect_t *s = &song[p->sect];
    int drums = p->bar >= s->drum_bar && p->bar < s->drum_end && t < SONG_END_MS;
    p->kick = drums && (s->flags & F_KICK) && !((s->flags & F_BREAK) && p->bar == 15);
    p->snare = drums && (s->flags & F_SNARE) && (p->step >> 2) % 2 == 1;
}

#endif
