/*
 * synth.c - the soft synthesizer that plays the "MAILLAGE" demo music.
 *
 * Everything is computed, nothing is sampled: kick, snare, hats, crash and
 * risers come from sines and noise, bass / pad / lead / arpeggio from
 * band-limited (polyBLEP) saws and squares through 2x oversampled state
 * variable filters, then a dotted-eighth delay, a Schroeder reverb, kick
 * side-chain ducking and a soft clipper. Integer only (the ARM9 has no FPU):
 * about 3 % of the CPU at 22050 Hz, in the audio process.
 *
 * Envelopes and filter cutoffs run at control rate (blocks of 32 samples),
 * with linear ramps inside the block so that nothing clicks.
 */
#include "synth.h"
#include "song.h"
#include <string.h>
#include <math.h>

#define BLK 32
#define CLIP16(v) ((v) > 32767 ? 32767 : (v) < -32768 ? -32768 : (v))

static int rate, step_len, step_left;
static long song_step;             /* steps since the start */
static uint32_t samples;           /* rendered so far */

static int16_t sin1k[1024];
static uint32_t note_inc[128];
static int16_t cut_f[128];         /* cutoff 0..127 -> SVF coefficient, Q12 (2x oversampled) */
static uint32_t noise_s = 0x1234567;

static inline int32_t noise(void)
{
    uint32_t x = noise_s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    noise_s = x;
    return (int32_t)x >> 16;
}

static inline int32_t isin(uint32_t ph) { return sin1k[ph >> 22]; }

/* exponential decay per block for a time constant, Q16 */
static int32_t dec(int tau_ms)
{
    return (int32_t)(65536.0f * expf(-(float)BLK * 1000.0f / ((float)rate * (float)tau_ms)));
}

/* ------------------------------------------------------- oscillators */

typedef struct { uint32_t ph, inc, inv; } osc_t;

static void osc_set(osc_t *o, uint32_t inc)
{
    o->inc = inc;
    o->inv = inc > 256 ? (uint32_t)((1ULL << 47) / inc) : 0xFFFFFFFF;
}

/* band-limited saw, -32768..32767 */
static inline int32_t saw(osc_t *o)
{
    uint32_t p = o->ph, inc = o->inc;
    o->ph = p + inc;
    int32_t v = (int32_t)(p ^ 0x80000000u) >> 16;
    if(p < inc) {
        int32_t x = (int32_t)(((uint64_t)p * o->inv) >> 32);
        v -= 2 * x - ((x * x) >> 15) - 32768;
    } else if(p > (uint32_t)-inc) {
        int32_t x = (int32_t)(((uint64_t)(uint32_t)-p * o->inv) >> 32);
        v -= ((x * x) >> 15) - 2 * x + 32768;
    }
    return v;
}

/* square from two saws half a period apart, -32768..32767 */
static inline int32_t square(osc_t *o)
{
    osc_t b = { o->ph + 0x80000000u, o->inc, o->inv };
    int32_t a = saw(o);
    return (a - saw(&b)) >> 1;
}

static uint32_t detune(uint32_t inc, int cents)
{
    return (uint32_t)((float)inc * powf(2.0f, (float)cents / 1200.0f));
}

/* -------------------------------------------------------------- filter */

typedef struct { int32_t low, band; } svf_t;

/* 2x oversampled Chamberlin SVF; f, q in Q12. Returns the low-pass output. */
static inline int32_t svf_lp(svf_t *s, int32_t in, int32_t f, int32_t q)
{
    int32_t low = s->low, band = s->band, high;
    low += (f * band) >> 12; high = in - low - ((q * band) >> 12); band += (f * high) >> 12;
    low += (f * band) >> 12; high = in - low - ((q * band) >> 12); band += (f * high) >> 12;
    s->low = low; s->band = band;
    return low;
}

static inline int32_t svf_bp(svf_t *s, int32_t in, int32_t f, int32_t q)
{
    svf_lp(s, in, f, q);
    return s->band;
}

static inline int32_t cutq(int c) { return cut_f[c < 0 ? 0 : c > 127 ? 127 : c]; }

/* ----------------------------------------------------------- the song */

/* chord progressions, two bars per chord: bass root, three pad notes */
static const uint8_t progs[3][4][4] = {
    { { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 48, 55, 60, 64 }, { 43, 55, 59, 62 } },   /* Am F C G */
    { { 41, 57, 60, 65 }, { 43, 55, 59, 62 }, { 40, 55, 59, 64 }, { 45, 57, 60, 64 } },   /* F G Em Am */
    { { 45, 57, 60, 64 }, { 48, 55, 60, 64 }, { 50, 57, 62, 65 }, { 41, 57, 60, 65 } },   /* Am C Dm F */
};

typedef struct { uint8_t step, note, len; } mnote_t;

static const mnote_t lead_a[] = {      /* over Am F C G, 8 bars */
    {0,76,3},{3,81,3},{6,79,4},{10,76,2},{12,74,4},
    {16,72,3},{19,74,3},{22,76,4},{26,69,6},
    {32,81,3},{35,84,3},{38,81,4},{42,79,2},{44,77,4},
    {48,76,3},{51,77,3},{54,81,4},{58,72,6},
    {64,79,3},{67,76,3},{70,79,4},{74,84,2},{76,83,4},
    {80,79,3},{83,76,3},{86,74,4},{90,76,6},
    {96,74,3},{99,79,3},{102,83,4},{106,81,2},{108,79,4},
    {112,71,3},{115,74,3},{118,79,10},
    {255,0,0} };
static const mnote_t lead_b[] = {      /* breakdown, over F G Em Am */
    {0,81,12},{12,79,4},{16,77,8},{24,76,8},
    {32,74,12},{44,79,4},{48,83,16},
    {64,79,12},{76,81,4},{80,83,8},{88,79,8},
    {96,76,12},{108,74,4},{112,72,6},{118,71,2},{120,69,8},
    {255,0,0} };
static const mnote_t lead_c[] = {      /* outro: Am F, then the tonic */
    {0,81,6},{6,79,6},{12,76,4},
    {16,74,6},{22,76,10},
    {32,84,6},{38,81,6},{44,77,4},
    {48,79,6},{54,81,10},
    {64,76,12},{76,74,4},{80,72,8},{88,71,8},
    {96,69,30},
    {255,0,0} };
static const mnote_t *const leads[] = { lead_a, lead_b, lead_c };

/* ---------------------------------------------------------- instruments */

static struct { uint32_t ph, inc, base; int32_t extra, amp, amp_k, click; } kick;
static struct { uint32_t ph, inc; int32_t tamp, namp, tk, nk; svf_t f; } snare;
static struct { int32_t amp, k, lp1, lp2; } hat;
static struct { int32_t amp, k; int32_t lp, prev; } crash;
static struct { int32_t amp; svf_t f; int on; } riser;

static struct {
    osc_t o[2]; uint32_t sph; int32_t amp, gate, env, env_k, rel_k, acc;
    svf_t f; int on;
} bass;

static struct { uint32_t ph, inc; int32_t amp, target; } sub;

typedef struct { osc_t o[6]; int32_t amp, att, state; } padbank_t;   /* state 1 = attack/sustain, 2 = release */
static struct { padbank_t b[2]; int cur; svf_t f; int32_t lfo; } pad;

static struct {
    osc_t o[3], oct; int32_t amp, target, env, gate, age;
    uint32_t base_inc[3], base_oct; int octave; svf_t f; int on;
} lead;

static struct { osc_t o; int32_t amp, env; svf_t f; } arp;

static int32_t duck = 65536;
static int32_t k_kick, k_tone, k_snn, k_hat, k_ohat, k_crash, k_bassenv, k_bassrel, k_arpamp, k_arpenv,
               k_leadenv, k_leadrel, k_padrel, k_duck;
static uint32_t vib_inc;
static int cur_cut, cur_sect, cur_lead_cut, acid_cut;

/* ---------------------------------------------------------------- fx */

#define DLY_LEN 8192
static int16_t dly_buf[DLY_LEN];
static int dly_pos, dly_len;
static int32_t dly_lp;

static const int comb_len_44k[4] = { 1116, 1188, 1277, 1356 };
static const int ap_len_44k[2] = { 556, 441 };
static int16_t comb_buf[4][1400], ap_buf[2][600];
static int comb_n[4], comb_p[4], ap_n[2], ap_p[2];
static int32_t comb_lp[4];

static inline int32_t reverb(int32_t in)
{
    int32_t out = 0;
    for(int i = 0; i < 4; i++) {
        int32_t y = comb_buf[i][comb_p[i]];
        comb_lp[i] += (y - comb_lp[i]) >> 2;             /* damping */
        int32_t w = (in >> 2) + ((comb_lp[i] * 27) >> 5);  /* feedback ~0.84 */
        w = CLIP16(w);
        comb_buf[i][comb_p[i]] = (int16_t)w;
        if(++comb_p[i] >= comb_n[i]) comb_p[i] = 0;
        out += y;
    }
    for(int i = 0; i < 2; i++) {
        int32_t b = ap_buf[i][ap_p[i]];
        int32_t w = out + (b >> 1);
        w = CLIP16(w);
        ap_buf[i][ap_p[i]] = (int16_t)w;
        if(++ap_p[i] >= ap_n[i]) ap_p[i] = 0;
        out = b - (w >> 1);
    }
    return out;
}

/* ------------------------------------------------------------- triggers */

static void kick_hit(void)
{
    kick.ph = 0; kick.base = note_inc[33] ;            /* A1, 55 Hz -> sweeps down to it */
    kick.extra = (int32_t)(note_inc[33] * 3);
    kick.amp = 27000; kick.click = 48;
    duck = 65536 * 35 / 100;
}

static void snare_hit(int vol)    /* vol 0..256 */
{
    snare.ph = 0; snare.inc = note_inc[54];            /* ~185 Hz */
    snare.tamp = 5500 * vol >> 8; snare.namp = 9500 * vol >> 8;
}

static void hat_hit(int open, int vol)
{
    hat.amp = (open ? 3200 : 3600) * vol >> 8;
    hat.k = open ? k_ohat : k_hat;
}

static void crash_hit(void) { crash.amp = 5200; }

static void bass_note(int note, int acc)
{
    uint32_t inc = note_inc[note];
    osc_set(&bass.o[0], detune(inc, -6));
    osc_set(&bass.o[1], detune(inc, 6));
    bass.gate = step_len * 3 / 2;
    bass.env = 65536; bass.acc = acc; bass.on = 1;
}

static void lead_note(int note, int len, int oct)
{
    uint32_t inc = note_inc[note];
    lead.base_inc[0] = detune(inc, -11); lead.base_inc[1] = inc; lead.base_inc[2] = detune(inc, 11);
    for(int i = 0; i < 3; i++) osc_set(&lead.o[i], lead.base_inc[i]);
    lead.base_oct = note < 116 ? note_inc[note + 12] : inc;
    osc_set(&lead.oct, lead.base_oct);
    lead.octave = oct;
    lead.gate = len * step_len - step_len / 4;
    lead.env = 65536; lead.age = 0; lead.on = 1;
}

static void arp_note(int note)
{
    osc_set(&arp.o, note_inc[note]);
    arp.amp = 4200; arp.env = 65536;
}

static void pad_chord(const uint8_t *ch, int tr)
{
    padbank_t *old = &pad.b[pad.cur];
    old->state = 2;
    pad.cur ^= 1;
    padbank_t *b = &pad.b[pad.cur];
    static const int det[2] = { -9, 8 };
    for(int n = 0; n < 3; n++)
        for(int k = 0; k < 2; k++) {
            osc_set(&b->o[n * 2 + k], detune(note_inc[ch[n + 1] + tr], det[k] + n * 2));
            b->o[n * 2 + k].ph = noise() << 16;       /* free phases: no flanging */
        }
    b->state = 1; b->amp = 0;
}

static void do_step(void)
{
    long st = song_step++;
    int sect = (int)(st / 256);
    if(sect >= SONG_NSECT) {                   /* tail: let everything ring out */
        if(pad.b[pad.cur].state == 1) pad.b[pad.cur].state = 2;
        lead.on = 0; bass.on = 0; sub.target = 0; riser.on = 0;
        return;
    }
    const song_sect_t *s = &song[sect];
    int bar = (int)(st / 16) % 16, step = (int)(st % 16), f = s->flags, tr = s->transpose;
    int ci = (bar / 2) % 4;
    if(sect == SC_OUTRO && bar >= 12) ci = 0;
    const uint8_t *ch = progs[s->prog][ci];
    int drums = bar >= s->drum_bar && bar < s->drum_end;
    int brk = (f & F_BREAK) && bar == 15;
    cur_sect = sect;
    cur_cut = s->cut0 + (s->cut1 - s->cut0) * (bar * 16 + step) / 256;

    /* chord changes */
    if(step == 0 && (bar % 2 == 0 || (sect == SC_OUTRO && bar == 12)) && (f & F_PAD)) {
        if(!(sect == SC_OUTRO && bar > 12)) pad_chord(ch, tr);
    }
    if(step == 0 && bar == 0 && (f & F_CRASH)) crash_hit();

    /* drums */
    if(drums && !brk) {
        int roll = (f & F_ROLL) && bar >= 12;
        if((f & F_KICK) && step % 4 == 0) kick_hit();
        if((f & F_SNARE) && !roll && (step == 4 || step == 12)) snare_hit(256);
        if((f & F_FILL) && bar == 15 && step >= 12) snare_hit(140 + (step - 12) * 30);
        if(roll) {
            int vol = 70 + ((bar - 12) * 16 + step) * 186 / 64;
            if(bar < 14 ? step % 2 == 0 : 1) snare_hit(vol);
        }
        if(f & F_HAT16) hat_hit(0, step % 4 == 2 ? 256 : step % 2 ? 110 : 150);
        else if((f & F_HAT) && step % 4 == 2) hat_hit(0, 256);
        if((f & F_OHAT) && step % 4 == 2) hat_hit(1, 256);
    }

    /* bass */
    if((f & (F_BASS | F_ROLLBASS)) && drums && !brk) {
        int root = ch[0] + tr;
        if(f & F_ACID) {
            static const int8_t acid_oct[16] = { 0, 12, 0, 0, 12, 0, 24, 0, 0, 12, 0, 12, 0, 0, 24, 12 };
            static const uint8_t acid_acc[16] = { 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 0 };
            if(step % 4 != 0 || step == 8) bass_note(root + acid_oct[step], acid_acc[step]);
        } else if(f & F_ROLLBASS) {
            if(step % 4 != 0) bass_note(root + (step % 4 == 2 ? 12 : 0), step % 4 == 2);
        } else if(step % 4 == 2) bass_note(root, 1);
    }
    if(f & F_SUB) {
        if(step == 0 && bar % 2 == 0) { sub.inc = note_inc[ch[0] + tr]; sub.target = 9000; }
    } else sub.target = 0;

    /* arpeggio */
    if((f & F_ARP) && bar >= s->arp_bar && !brk && !(sect == SC_OUTRO && bar >= 14)) {
        static const uint8_t pat[16] = { 0, 1, 2, 3, 2, 1, 0, 1, 2, 3, 4, 3, 2, 1, 2, 3 };
        int tones[5] = { ch[1] + 12, ch[2] + 12, ch[3] + 12, ch[1] + 24, ch[2] + 24 };
        arp_note(tones[pat[step]] + tr);
    }

    /* lead */
    if((f & F_LEAD) && s->lead >= 0 && bar >= s->lead_bar) {
        int ls = ((bar - s->lead_bar) * 16 + step) % 128;
        for(const mnote_t *m = leads[(int)s->lead]; m->step != 255; m++)
            if(m->step == ls) { lead_note(m->note + tr, m->len, (f & F_LEADOCT) != 0); break; }
    }

    /* riser over the last 4 bars (8 in the intro) */
    int rbars = sect == SC_INTRO ? 8 : 4;
    riser.on = (f & F_RISER) && bar >= 16 - rbars;
    if(riser.on) riser.amp = ((bar - (16 - rbars)) * 16 + step) * 256 / (rbars * 16);   /* 0..255 */
}

/* --------------------------------------------------------------- render */

static int32_t mix[BLK], bus[BLK], rsend[BLK], dsend[BLK];

static void render_block(int n)
{
    int i;
    memset(mix, 0, sizeof(mix)); memset(bus, 0, sizeof(bus));
    memset(rsend, 0, sizeof(rsend)); memset(dsend, 0, sizeof(dsend));

    /* kick: sine sweep + click */
    if(kick.amp > 20) {
        int32_t a0 = kick.amp, a1 = (int32_t)(((int64_t)kick.amp * k_kick) >> 16), da = (a1 - a0) / n;
        for(i = 0; i < n; i++, a0 += da) {
            int32_t v = isin(kick.ph);
            kick.ph += kick.base + kick.extra;
            int32_t c = kick.click > 0 ? (kick.click--, noise() >> 2) : 0;
            mix[i] += ((v + c) * (a0 >> 4)) >> 11;
        }
        kick.amp = a1;
        kick.extra = (int32_t)(((int64_t)kick.extra * 59000) >> 16);
    }
    /* snare: tone + filtered noise */
    if(snare.tamp > 20 || snare.namp > 20) {
        int32_t f = cutq(108), q = 2600;
        for(i = 0; i < n; i++) {
            int32_t t = (isin(snare.ph) * snare.tamp) >> 15;
            snare.ph += snare.inc;
            int32_t nz = noise();
            int32_t hp = nz - svf_lp(&snare.f, nz, f, q);
            int32_t v = t + ((hp * snare.namp) >> 15);
            mix[i] += v; rsend[i] += v >> 2;
        }
        snare.tamp = (int32_t)(((int64_t)snare.tamp * k_tone) >> 16);
        snare.namp = (int32_t)(((int64_t)snare.namp * k_snn) >> 16);
    }
    /* hats */
    if(hat.amp > 10) {
        for(i = 0; i < n; i++) {
            int32_t x = noise();
            hat.lp1 += (x - hat.lp1) >> 1; int32_t h = x - hat.lp1;
            hat.lp2 += (h - hat.lp2) >> 2; h -= hat.lp2;
            mix[i] += (h * hat.amp) >> 15;
        }
        hat.amp = (int32_t)(((int64_t)hat.amp * hat.k) >> 16);
    }
    /* crash */
    if(crash.amp > 10) {
        for(i = 0; i < n; i++) {
            int32_t x = noise();
            int32_t h = x - crash.prev; crash.prev = x;
            crash.lp += (h - crash.lp) >> 1;
            int32_t v = (crash.lp * crash.amp) >> 15;
            mix[i] += v; rsend[i] += v >> 1;
        }
        crash.amp = (int32_t)(((int64_t)crash.amp * k_crash) >> 16);
    }
    /* riser: swept band-pass noise */
    if(riser.on) {
        int a = riser.amp;
        int32_t f = cutq(60 + a * 60 / 256), q = 900, g = a * a >> 6;   /* 0..1016 */
        for(i = 0; i < n; i++) {
            int32_t v = (svf_bp(&riser.f, noise(), f, q) * g) >> 12;
            bus[i] += v; rsend[i] += v >> 2;
        }
    }

    /* bass: 2 saws + sine, resonant low-pass with envelope */
    if(bass.on || bass.amp > 10) {
        int target = bass.on ? 9000 : 0;
        if(bass.on) { bass.gate -= n; if(bass.gate <= 0) bass.on = 0; }
        int32_t a0 = bass.amp, a1 = bass.on ? target : (int32_t)(((int64_t)bass.amp * k_bassrel) >> 16);
        if(bass.on && a0 < target) a1 = a0 + (target - a0) / 2;
        int32_t da = (a1 - a0) / n;
        int acid = song[cur_sect].flags & F_ACID;
        int c = acid ? acid_cut + (bass.env * (bass.acc ? 50 : 28) >> 16)
                     : 46 + (bass.env * (bass.acc ? 34 : 22) >> 16) + (cur_cut - 70) / 4;
        int32_t f = cutq(c), q = acid ? 700 : 2400;
        uint32_t sinc = bass.o[1].inc;
        for(i = 0; i < n; i++, a0 += da) {
            int32_t v = (saw(&bass.o[0]) + saw(&bass.o[1])) >> 1;
            v = svf_lp(&bass.f, v, f, q);
            v += isin(bass.sph) >> 1; bass.sph += sinc;
            bus[i] += (v * (a0 >> 4)) >> 11;
        }
        bass.amp = a1;
        bass.env = (int32_t)(((int64_t)bass.env * k_bassenv) >> 16);
    }
    /* sub (breakdown) */
    if(sub.amp > 10 || sub.target) {
        int32_t a1 = sub.amp + (sub.target - sub.amp) / 64, da = (a1 - sub.amp) / n, a0 = sub.amp;
        for(i = 0; i < n; i++, a0 += da) { bus[i] += (isin(sub.ph) * a0) >> 15; sub.ph += sub.inc; }
        sub.amp = a1;
    }

    /* pad: two banks of 3 notes x 2 saws, one shared low-pass */
    {
        int32_t pv[BLK]; int any = 0;
        memset(pv, 0, sizeof(pv));
        for(int b = 0; b < 2; b++) {
            padbank_t *pb = &pad.b[b];
            if(!pb->state) continue;
            int32_t a0 = pb->amp, a1;
            if(pb->state == 1) { a1 = a0 + 65536 * BLK / (rate / 3); if(a1 > 65536) a1 = 65536; }
            else { a1 = (int32_t)(((int64_t)a0 * k_padrel) >> 16); if(a1 < 64) { pb->state = 0; a1 = 0; } }
            int32_t da = (a1 - a0) / n;
            for(i = 0; i < n; i++, a0 += da) {
                int32_t v = 0;
                for(int k = 0; k < 6; k++) v += saw(&pb->o[k]);
                pv[i] += (v >> 4) * (a0 >> 8) >> 8;
            }
            pb->amp = a1; any = 1;
        }
        if(any || pad.f.low) {
            pad.lfo++;                               /* ~6 s period */
            int c = cur_cut + (isin((uint32_t)pad.lfo << 20) * 6 >> 15);
            int32_t f = cutq(c), q = 3000;
            for(i = 0; i < n; i++) {
                int32_t v = svf_lp(&pad.f, pv[i], f, q);
                v = v * 3 >> 2;
                bus[i] += v; rsend[i] += v >> 1;
            }
        }
    }

    /* lead: 3 detuned saws (+ an octave), filter envelope, vibrato */
    if(lead.on || lead.amp > 10) {
        if(lead.on) { lead.gate -= n; if(lead.gate <= 0) lead.on = 0; }
        lead.age += n;
        int32_t a0 = lead.amp, a1;
        int32_t sus = 7000 * 3 / 4 + (7000 / 4) * lead.env / 65536;
        if(lead.on) a1 = a0 < sus ? a0 + (sus - a0) / 3 + 1 : sus;
        else a1 = (int32_t)(((int64_t)a0 * k_leadrel) >> 16);
        int32_t da = (a1 - a0) / n;
        if(lead.age > rate / 5) {             /* vibrato */
            int32_t vib = isin((uint32_t)lead.age * vib_inc);
            for(int k = 0; k < 3; k++) lead.o[k].inc = lead.base_inc[k] + (int32_t)(((int64_t)lead.base_inc[k] * vib) >> 23);
        }
        int c = cur_lead_cut + (lead.env * 30 >> 16);
        int32_t f = cutq(c), q = 2200;
        for(i = 0; i < n; i++, a0 += da) {
            int32_t v = saw(&lead.o[0]) + saw(&lead.o[1]) + saw(&lead.o[2]);
            if(lead.octave) v += saw(&lead.oct) >> 1;
            v = svf_lp(&lead.f, v >> 2, f, q);
            v = (v * (a0 >> 4)) >> 11;
            bus[i] += v; dsend[i] += v >> 1; rsend[i] += v >> 2;
        }
        lead.amp = a1;
        lead.env = (int32_t)(((int64_t)lead.env * k_leadenv) >> 16);
    }

    /* arpeggio: square pluck */
    if(arp.amp > 10) {
        int c = cur_cut - 8 + (arp.env * 36 >> 16);
        int32_t f = cutq(c), q = 2000;
        int32_t a0 = arp.amp, a1 = (int32_t)(((int64_t)arp.amp * k_arpamp) >> 16), da = (a1 - a0) / n;
        for(i = 0; i < n; i++, a0 += da) {
            int32_t v = svf_lp(&arp.f, square(&arp.o), f, q);
            v = (v * a0) >> 15;
            bus[i] += v; dsend[i] += v * 3 >> 2; rsend[i] += v >> 2;
        }
        arp.amp = a1;
        arp.env = (int32_t)(((int64_t)arp.env * k_arpenv) >> 16);
    }

    /* delay, reverb, ducking */
    int32_t d0 = duck, d1 = 65536 - (int32_t)(((int64_t)(65536 - duck) * k_duck) >> 16);
    int32_t dd = (d1 - d0) / n;
    for(i = 0; i < n; i++, d0 += dd) {
        int rp = dly_pos - dly_len; if(rp < 0) rp += DLY_LEN;
        int32_t dy = dly_buf[rp];
        dly_lp += (dy - dly_lp) >> 1;
        int32_t w = dsend[i] + (dly_lp * 7 >> 4);
        w = CLIP16(w);
        dly_buf[dly_pos] = (int16_t)w;
        dly_pos = (dly_pos + 1) & (DLY_LEN - 1);
        int32_t r = reverb(rsend[i] + (dy >> 2));
        int32_t music = bus[i] + (dy >> 1) + (r >> 1);
        int32_t g = 65536 - ((65536 - d0) >> 1);          /* duck by up to ~1/3 */
        mix[i] += (int32_t)(((int64_t)music * g) >> 16);
    }
    duck = d1;
}

static inline int16_t softclip(int32_t x)
{
    x = x * 13 >> 4;                                     /* master */
    int32_t a = x < 0 ? -x : x;
    if(a > 20000) {
        a = 20000 + ((a - 20000) * 12767) / (a - 20000 + 12767);    /* knee to 32767 */
        x = x < 0 ? -a : a;
    }
    return (int16_t)x;
}

/* ----------------------------------------------------------------- API */

void synth_init(int sample_rate)
{
    rate = sample_rate;
    step_len = rate * SONG_STEP_MS / 1000;
    for(int i = 0; i < 1024; i++) sin1k[i] = (int16_t)(32767.0f * sinf(6.2831853f * i / 1024));
    for(int n = 0; n < 128; n++)
        note_inc[n] = (uint32_t)(440.0f * powf(2.0f, (n - 69) / 12.0f) * 4294967296.0f / rate);
    for(int c = 0; c < 128; c++) {
        float fc = 30.0f * powf(2.0f, c / 14.0f);
        float f = 2.0f * sinf(3.14159265f * fc / (2.0f * rate));
        if(f > 0.98f) f = 0.98f;
        cut_f[c] = (int16_t)(f * 4096);
    }
    vib_inc = (uint32_t)(5.5f * 4294967296.0f / rate);
    k_kick = dec(170); k_tone = dec(45); k_snn = dec(75); k_hat = dec(14); k_ohat = dec(85);
    k_crash = dec(650); k_bassenv = dec(70); k_bassrel = dec(12); k_arpamp = dec(110); k_arpenv = dec(55);
    k_leadenv = dec(160); k_leadrel = dec(70); k_padrel = dec(380); k_duck = dec(95);

    memset(&kick, 0, sizeof(kick)); memset(&snare, 0, sizeof(snare)); memset(&hat, 0, sizeof(hat));
    memset(&crash, 0, sizeof(crash)); memset(&riser, 0, sizeof(riser)); memset(&bass, 0, sizeof(bass));
    memset(&sub, 0, sizeof(sub)); memset(&pad, 0, sizeof(pad)); memset(&lead, 0, sizeof(lead));
    memset(&arp, 0, sizeof(arp));
    memset(dly_buf, 0, sizeof(dly_buf)); dly_pos = 0; dly_lp = 0;
    dly_len = step_len * 3; if(dly_len >= DLY_LEN) dly_len = DLY_LEN - 1;
    memset(comb_buf, 0, sizeof(comb_buf)); memset(ap_buf, 0, sizeof(ap_buf));
    for(int i = 0; i < 4; i++) { comb_n[i] = comb_len_44k[i] * rate / 44100; if(comb_n[i] > 1400) comb_n[i] = 1400; comb_p[i] = 0; comb_lp[i] = 0; }
    for(int i = 0; i < 2; i++) { ap_n[i] = ap_len_44k[i] * rate / 44100; if(ap_n[i] > 600) ap_n[i] = 600; ap_p[i] = 0; }
    duck = 65536;
    song_step = 0; step_left = 0; samples = 0;
}

void synth_render(int16_t *out, int n)
{
    while(n > 0) {
        if(step_left == 0) {
            do_step();
            step_left = step_len;
            cur_lead_cut = cur_cut + 6;
            acid_cut = 38 + (isin((uint32_t)(song_step % 64) << 26) * 22 >> 15);
        }
        int k = n < BLK ? n : BLK;
        if(k > step_left) k = step_left;
        render_block(k);
        for(int i = 0; i < k; i++) out[i] = softclip(mix[i]);
        out += k; n -= k; step_left -= k; samples += k;
    }
}

uint32_t synth_ms(void) { return (uint32_t)((uint64_t)samples * 1000 / rate); }
int synth_done(void) { return synth_ms() >= SONG_TOTAL_MS; }
