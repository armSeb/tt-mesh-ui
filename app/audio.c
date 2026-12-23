/*
 * audio.c - module player process (libxmp-lite: XM, MOD, S3M, IT) + visual analysis
 *
 * The UI forks one audio process at start-up. It owns /dev/dsp (CoolSound
 * OSS emulation, blocking writes) and /dev/sound (native CoolSound, volume),
 * so playback never stutters while LVGL redraws the screen.
 *
 * For every half buffer (~23 ms) it computes a 256-point integer FFT
 * (32 log-spaced bands) and the per-channel volumes, and stamps the frame
 * with the time it will actually be heard (now + SNDCTL_DSP_GETODELAY), so the
 * UI can show visuals in sync with the speaker despite the DMA latency.
 */
#include "audio.h"
#include "tt_sys.h"
#include "xmp.h"
#include "demo/synth.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* OSS (CoolSound ossemu) */
#define SNDCTL_DSP_SPEED     0xC0045002
#define SNDCTL_DSP_SETFMT    0xC0045005
#define SNDCTL_DSP_CHANNELS  0xC0045006
#define SNDCTL_DSP_GETODELAY 0x80045017
#define SNDCTL_DSP_RESET     0x00005000
#define SNDCTL_DSP_GETOSPACE 0x8010500C
/* CoolSound native, /dev/sound: _IOW('S', 5, unsigned int), value passed directly */
#define COOLSOUND_SET_VOLUME 0x40045305

#define RATE_WANTED 22050
#define FRAMES      1024
#define HALF        (FRAMES / 2)
#define FFT_N       256

audio_shm_t *audio;
static int audio_pid = -1;

/* ------------------------------------------------------------ UI side */

static int shm_alloc(void)
{
    size_t sz = (sizeof(audio_shm_t) + 4095) & ~4095;
    audio = tt_mmap(0, sz, TT_PROT_READ | TT_PROT_WRITE, TT_MAP_SHARED | TT_MAP_ANON, -1, 0);
    if(audio == TT_MAP_FAILED) { audio = 0; return -1; }
    memset((void *)audio, 0, sizeof(*audio));
    audio->volume = 70;
    return 0;
}

int audio_start(void)
{
    if(shm_alloc() < 0) return -1;
    int pid = tt_fork();
    if(pid < 0) return -1;
    if(pid == 0) {
        extern void audio_main(void);
        audio_main();
        tt_exit(0);
    }
    audio_pid = pid;
    return 0;
}

void audio_cmd(int cmd, const char *path)
{
    if(!audio) return;
    if(path) {
        strncpy(audio->path, path, sizeof(audio->path) - 1);
        audio->path[sizeof(audio->path) - 1] = 0;
    }
    audio->cmd = cmd;
    __asm__ volatile("" ::: "memory");
    audio->cmd_seq++;
}

void audio_set_volume(int pct)
{
    if(!audio) return;
    audio->volume = pct;
    audio->volume_seq++;
}

void audio_shutdown(void)
{
    if(audio_pid > 0) {
        tt_kill(audio_pid, TT_SIGKILL);
        int st; tt_wait4(audio_pid, &st, 0);
        audio_pid = -1;
    }
}

const vis_frame_t *audio_vis_now(void)
{
    if(!audio) return 0;
    uint32_t head = audio->vis_head, now = tt_ms();
    if(head == 0) return 0;
    /* newest frame whose play time has come */
    for(uint32_t k = 0; k < VIS_RING - 2 && k < head; k++) {
        const vis_frame_t *f = &audio->vis[(head - 1 - k) % VIS_RING];
        if((int32_t)(now - f->t_ms) >= 0) return f;
    }
    return &audio->vis[(head - (head < VIS_RING - 2 ? head : VIS_RING - 2)) % VIS_RING];
}

/* ----------------------------------------------------------- analysis */

static int16_t sin_q15[FFT_N], win_q15[FFT_N];
static uint8_t band_lo[VIS_BANDS], band_hi[VIS_BANDS];

static void fft_init(void)
{
    for(int i = 0; i < FFT_N; i++) {
        sin_q15[i] = (int16_t)(32767.0 * sin(2.0 * M_PI * i / FFT_N));
        win_q15[i] = (int16_t)(32767.0 * (0.5 - 0.5 * cos(2.0 * M_PI * i / (FFT_N - 1))));
    }
    /* log-spaced bands over bins 1..127 (86 Hz .. 11 kHz at 22050 Hz) */
    int prev = 1;
    for(int b = 0; b < VIS_BANDS; b++) {
        int hi = (int)(1.5 * pow(127.0 / 1.5, (b + 1) / (double)VIS_BANDS) + 0.5);
        if(hi <= prev) hi = prev + 1;
        if(hi > 128) hi = 128;
        band_lo[b] = prev; band_hi[b] = hi;
        prev = hi;
    }
}

static void fft(int32_t *re, int32_t *im)
{
    for(int i = 1, j = 0; i < FFT_N; i++) {            /* bit reversal */
        int bit = FFT_N >> 1;
        for(; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if(i < j) { int32_t t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for(int len = 2; len <= FFT_N; len <<= 1) {
        int step = FFT_N / len, half = len >> 1;
        for(int i = 0; i < FFT_N; i += len)
            for(int j = 0; j < half; j++) {
                int32_t wr = sin_q15[(j * step + FFT_N / 4) & (FFT_N - 1)];   /* cos */
                int32_t wi = -sin_q15[j * step];
                int a = i + j, b = a + half;
                int32_t tr = ((re[b] * wr) >> 15) - ((im[b] * wi) >> 15);
                int32_t ti = ((re[b] * wi) >> 15) + ((im[b] * wr) >> 15);
                re[b] = (re[a] - tr) >> 1; im[b] = (im[a] - ti) >> 1;
                re[a] = (re[a] + tr) >> 1; im[a] = (im[a] + ti) >> 1;
            }
    }
}

static void analyse(const int16_t *s, int ch, uint8_t *out)
{
    static int32_t re[FFT_N], im[FFT_N];
    for(int i = 0; i < FFT_N; i++) {
        int v = ch == 2 ? (s[2 * i] + s[2 * i + 1]) / 2 : s[i];
        re[i] = (v * win_q15[i]) >> 15;
        im[i] = 0;
    }
    fft(re, im);
    for(int b = 0; b < VIS_BANDS; b++) {
        float sum = 0;
        for(int k = band_lo[b]; k < band_hi[b]; k++) sum += (float)re[k] * re[k] + (float)im[k] * im[k];
        sum /= (band_hi[b] - band_lo[b]);
        float db = 10.0f * log10f(sum + 1.0f) + (float)b * 0.35f;   /* slight treble tilt */
        int v = (int)((db - 20.0f) * 100.0f / 40.0f);
        out[b] = v < 0 ? 0 : v > 100 ? 100 : v;
    }
}

static void snapshot_pattern(xmp_context ctx, int pos)
{
    struct xmp_module_info mi;
    xmp_get_module_info(ctx, &mi);
    const struct xmp_module *m = mi.mod;
    pat_snap_t *p = &audio->pat[pos & 1];
    if(pos < 0 || pos >= m->len) return;
    int pat = m->xxo[pos];
    if(pat >= m->pat) return;
    const struct xmp_pattern *xp = m->xxp[pat];
    int rows = xp->rows > PAT_ROWS ? PAT_ROWS : xp->rows;
    int nch = m->chn > PAT_CH ? PAT_CH : m->chn;
    p->pos = -1;
    for(int c = 0; c < nch; c++) {
        const struct xmp_track *t = m->xxt[xp->index[c]];
        for(int r = 0; r < rows; r++) p->note[r][c] = r < t->rows ? t->event[r].note : 0;
    }
    p->rows = rows; p->nch = nch;
    __asm__ volatile("" ::: "memory");
    p->pos = pos;
}

static int vis_last_pos = -1, vis_last_row = -1;

static void push_vis(xmp_context ctx, const int16_t *buf, int ch, uint32_t t_ms)
{
    struct xmp_frame_info fi;
    xmp_get_frame_info(ctx, &fi);
    audio->pos = fi.pos; audio->pattern = fi.pattern; audio->row = fi.row;
    audio->num_rows = fi.num_rows; audio->time_ms = fi.time; audio->total_ms = fi.total_time;
    audio->bpm = fi.bpm; audio->speed = fi.speed;

    if(fi.pos != vis_last_pos) {
        snapshot_pattern(ctx, fi.pos);
        if(fi.pos + 1 < audio->len) snapshot_pattern(ctx, fi.pos + 1);   /* pre-load next */
    }
    int new_row = fi.row != vis_last_row || fi.pos != vis_last_pos;
    vis_last_pos = fi.pos; vis_last_row = fi.row;

    for(int half = 0; half < 2; half++) {
        vis_frame_t *f = &audio->vis[audio->vis_head % VIS_RING];
        f->t_ms = t_ms + half * HALF * 1000 / audio->rate;
        f->pos = fi.pos; f->row = fi.row;
        analyse(buf + half * HALF * ch, ch, f->fft);
        for(int c = 0; c < VIS_CH; c++) {
            const struct xmp_channel_info *ci = &fi.channel_info[c];
            int v = (c < audio->nch && ci->period) ? ci->volume * 100 / 64 : 0;
            f->ch[c] = v > 100 ? 100 : v;
            f->hit[c] = half == 0 && new_row && c < audio->nch && ci->event.note && ci->event.note < 0x80;
        }
        __asm__ volatile("" ::: "memory");
        audio->vis_head++;
    }
}

/* --------------------------------------------------------- audio side */

static int dsp_fd = -1, snd_fd = -1;
static int last_vol_seq = -1;

static void apply_volume(void)
{
    if(snd_fd < 0) snd_fd = tt_open("/dev/sound", TT_O_RDONLY);
    last_vol_seq = audio->volume_seq;
    if(snd_fd < 0) return;
    int pct = audio->volume;
    /* WM8711 output gain: 121 = 0 dB, 1 dB steps, <= 47 = mute */
    unsigned v = pct <= 0 ? 0 : 121 - (100 - pct) * 60 / 100;
    tt_ioctl(snd_fd, COOLSOUND_SET_VOLUME, v);
}

static int dsp_open(void)
{
    if(dsp_fd >= 0) return 0;
    dsp_fd = tt_open("/dev/dsp", TT_O_WRONLY);
    if(dsp_fd < 0) { strcpy(audio->err, "cannot open /dev/dsp"); return -1; }
    int rate = RATE_WANTED, ch = 0, fmt = 0x10 /* AFMT_S16_LE */;
    tt_ioctl(dsp_fd, SNDCTL_DSP_SETFMT, (long)&fmt);
    tt_ioctl(dsp_fd, SNDCTL_DSP_SPEED, (long)&rate);
    tt_ioctl(dsp_fd, SNDCTL_DSP_CHANNELS, (long)&ch);
    if(rate < 8000 || rate > 48000) rate = RATE_WANTED;
    if(ch != 1 && ch != 2) ch = 1;
    audio->rate = rate;
    audio->channels = ch;
    apply_volume();
    return 0;
}

static void dsp_close(void)
{
    if(dsp_fd >= 0) { tt_close(dsp_fd); dsp_fd = -1; }
}

static uint32_t dsp_delay_ms(void)
{
    int bytes = 0;
    if(dsp_fd < 0 || tt_ioctl(dsp_fd, SNDCTL_DSP_GETODELAY, (long)&bytes) < 0 || bytes < 0) return 0;
    return (uint32_t)bytes * 1000 / (audio->rate * audio->channels * 2);
}

/* The driver queues 64 KB, 0.74 s of sound: fine for music, too late for a game's effects. This keeps
 * about 8 KB (90 ms) in the queue. The queue is a ring that goes on turning when it is empty: once the
 * player has overtaken the writer (it then looks nearly full), start again from silence. */
#define GAME_QUEUE 8192
static int game_wait(void)                              /* 1: write now */
{
    int i[4];                                           /* fragments, their number, their size, free bytes */
    if(tt_ioctl(dsp_fd, SNDCTL_DSP_GETOSPACE, (long)i) < 0) return 1;       /* the write waits by itself */
    int queued = i[1] * i[2] - 1 - i[3];
    if(queued > i[1] * i[2] / 2) { tt_ioctl(dsp_fd, SNDCTL_DSP_RESET, 0); return 1; }
    if(queued < GAME_QUEUE) return 1;
    tt_sleep_ms(5);
    return 0;
}

static int write_all(int fd, const void *buf, int len)
{
    const char *p = buf;
    while(len > 0) {
        long r = tt_write(fd, p, len);
        if(r <= 0) return -1;
        p += r; len -= r;
    }
    return 0;
}

static void *load_file(const char *path, long *size)
{
    struct tt_kstat st;
    if(tt_stat(path, &st) < 0 || st.st_size == 0 || st.st_size > 16 * 1024 * 1024) return 0;
    int fd = tt_open(path, TT_O_RDONLY);
    if(fd < 0) return 0;
    char *buf = malloc(st.st_size);
    long n = 0;
    while(buf && n < (long)st.st_size) {
        long r = tt_read(fd, buf + n, st.st_size - n);
        if(r <= 0) break;
        n += r;
    }
    tt_close(fd);
    if(!buf || n != (long)st.st_size) { free(buf); return 0; }
    *size = n;
    return buf;
}

static void tone(int16_t *buf, int hz, int ms)
{
    int rate = audio->rate, ch = audio->channels;
    int len = rate * ms / 1000, done = 0;
    uint32_t phase = 0, step = (uint32_t)(hz * 65536.0 * 65536.0 / rate);
    while(done < len) {
        int n = len - done > FRAMES ? FRAMES : len - done;
        for(int i = 0; i < n; i++, done++) {
            int env = done < 300 ? done * 256 / 300 : (len - done < 600 ? (len - done) * 256 / 600 : 256);
            int16_t s = (int16_t)((sin_q15[phase >> 24] * env) >> 9);
            buf[i * ch] = s;
            if(ch == 2) buf[i * 2 + 1] = s;
            phase += step;
        }
        write_all(dsp_fd, buf, n * ch * 2);
    }
}

static void beep(int16_t *buf)
{
    if(dsp_open() < 0) return;
    tone(buf, 880, 166);
}

static void chime(int16_t *buf)       /* new message: two short rising notes (B5, E6) */
{
    if(dsp_open() < 0) return;
    tone(buf, 988, 90);
    tone(buf, 1319, 140);
}

static xmp_context ctx;
static void *mod_mem;
static int loaded, demo, game;

static int load_module(const char *path)
{
    long size = 0;
    audio->err[0] = 0;
    mod_mem = load_file(path, &size);
    if(!mod_mem || xmp_load_module_from_memory(ctx, mod_mem, size) < 0) {
        strcpy(audio->err, mod_mem ? "unknown format" : "cannot read the file");
        free(mod_mem); mod_mem = 0;
        return -1;
    }
    struct xmp_module_info mi;
    xmp_get_module_info(ctx, &mi);
    strncpy(audio->title, mi.mod->name, sizeof(audio->title) - 1);
    strncpy(audio->type, mi.mod->type, sizeof(audio->type) - 1);
    audio->len = mi.mod->len;
    audio->nch = mi.mod->chn;
    vis_last_pos = vis_last_row = -1;
    audio->pat[0].pos = audio->pat[1].pos = -1;
    return 0;
}

static void unload_module(void)
{
    if(loaded) { xmp_end_player(ctx); xmp_release_module(ctx); loaded = 0; }
    free(mod_mem); mod_mem = 0;
}

void audio_main(void)
{
    static int16_t buf[FRAMES * 2];
    tt_setpriority(0, 0, -10);   /* PRIO_PROCESS, self: higher priority than the UI */
    fft_init();
    ctx = xmp_create_context();
    int seen_seq = 0;

    for(;;) {
        if(audio->volume_seq != last_vol_seq) apply_volume();

        if(audio->cmd_seq != seen_seq) {
            seen_seq = audio->cmd_seq;
            int cmd = audio->cmd;
            if(cmd == ACMD_PLAY || cmd == ACMD_STOP || cmd == ACMD_DEMO || cmd == ACMD_GAME) {
                unload_module();
                if(game) snd_close();
                demo = game = 0;
                audio->state = AUD_IDLE;
                audio->title[0] = 0; audio->type[0] = 0;
                if(cmd == ACMD_STOP) dsp_close();
            }
            if(cmd == ACMD_PLAY) {
                audio->state = AUD_LOADING;
                if(load_module(audio->path) < 0) audio->state = AUD_ERROR;
                else if(dsp_open() < 0) { xmp_release_module(ctx); free(mod_mem); mod_mem = 0; audio->state = AUD_ERROR; }
                else {
                    xmp_start_player(ctx, audio->rate, audio->channels == 1 ? XMP_FORMAT_MONO : 0);
                    xmp_set_player(ctx, XMP_PLAYER_INTERP, XMP_INTERP_LINEAR);
                    loaded = 1;
                    audio->state = AUD_PLAYING;
                }
            } else if(cmd == ACMD_DEMO) {
                /* the demo's music: synthesized here, song time published for the picture */
                if(dsp_open() < 0) audio->state = AUD_ERROR;
                else {
                    synth_init(audio->rate);
                    strcpy(audio->title, "MAILLAGE");
                    strcpy(audio->type, "démo");
                    demo = 1;
                    audio->state = AUD_PLAYING;
                }
            } else if(cmd == ACMD_GAME) {
                /* Tux Racer: music and effects from tuxracer.dat, driven by audio->game */
                if(dsp_open() < 0) audio->state = AUD_ERROR;
                else if(snd_open(audio->rate) < 0) dsp_close();
                else { tt_ioctl(dsp_fd, SNDCTL_DSP_RESET, 0); game = 1; audio->game.ready = 1; }
            } else if(cmd == ACMD_PAUSE && loaded) {
                audio->state = audio->state == AUD_PLAYING ? AUD_PAUSED : AUD_PLAYING;
            } else if(cmd == ACMD_NEXTPOS && loaded) {
                xmp_next_position(ctx);
            } else if(cmd == ACMD_PREVPOS && loaded) {
                xmp_prev_position(ctx);
            } else if(cmd == ACMD_BEEP && !demo && !game && !(loaded && audio->state == AUD_PLAYING)) {
                beep(buf);
                if(!loaded) dsp_close();
            } else if(cmd == ACMD_CHIME && !demo && !game && !(loaded && audio->state == AUD_PLAYING)) {
                chime(buf);
                if(!loaded) dsp_close();
            }
        }

        if(demo) {
            int ch = audio->channels;
            if(synth_done()) { demo = 0; audio->state = AUD_IDLE; continue; }
            int ms = (int)synth_ms();
            synth_render(buf, FRAMES);
            if(ch == 2) for(int i = FRAMES - 1; i >= 0; i--) buf[2 * i] = buf[2 * i + 1] = buf[i];
            audio->demo_ms = ms;
            __asm__ volatile("" ::: "memory");
            audio->demo_stamp = tt_ms() + dsp_delay_ms();
            if(write_all(dsp_fd, buf, FRAMES * ch * 2) < 0) { demo = 0; audio->state = AUD_ERROR; }
        } else if(game) {
            if(!game_wait()) continue;
            int ch = audio->channels, n = FRAMES / 4;            /* short buffers: effects follow the picture */
            snd_render(buf, n, &audio->game);
            if(ch == 2) for(int i = n - 1; i >= 0; i--) buf[2 * i] = buf[2 * i + 1] = buf[i];
            if(write_all(dsp_fd, buf, n * ch * 2) < 0) { snd_close(); game = 0; audio->state = AUD_ERROR; }
        } else if(loaded && audio->state == AUD_PLAYING) {
            int ch = audio->channels;
            int bytes = FRAMES * ch * 2;
            if(xmp_play_buffer(ctx, buf, bytes, 1) < 0) {   /* -XMP_END */
                unload_module();
                audio->state = AUD_ENDED;
                continue;
            }
            push_vis(ctx, buf, ch, tt_ms() + dsp_delay_ms());
            if(write_all(dsp_fd, buf, bytes) < 0) {
                strcpy(audio->err, "/dev/dsp write error");
                audio->state = AUD_ERROR;
            }
        } else {
            if(!loaded && !demo && !game && dsp_fd >= 0 && audio->state != AUD_LOADING) dsp_close();
            tt_sleep_ms(20);
        }
    }
}

/* --------------------------------------------------- host test / sim */

static uint32_t sim_t0, sim_frames;

int audio_sim(const char *in)
{
    if(shm_alloc() < 0) return -1;
    fft_init();
    ctx = xmp_create_context();
    audio->rate = RATE_WANTED; audio->channels = 1;
    strncpy(audio->path, in, sizeof(audio->path) - 1);
    if(load_module(in) < 0) { audio->state = AUD_ERROR; return -1; }
    xmp_start_player(ctx, RATE_WANTED, XMP_FORMAT_MONO);
    loaded = 1;
    audio->state = AUD_PLAYING;
    sim_t0 = tt_ms(); sim_frames = 0;
    return 0;
}

void audio_sim_step(void)   /* decode in real time, no output */
{
    static int16_t buf[FRAMES];
    if(!loaded) return;
    while((tt_ms() - sim_t0) * (RATE_WANTED / 1000) > sim_frames * FRAMES) {
        if(xmp_play_buffer(ctx, buf, sizeof(buf), 1) < 0) { unload_module(); audio->state = AUD_ENDED; return; }
        push_vis(ctx, buf, 1, sim_t0 + sim_frames * FRAMES * 1000 / RATE_WANTED);
        sim_frames++;
    }
}

int audio_render_test(const char *in, const char *out, int seconds)
{
    if(shm_alloc() < 0) return 1;
    fft_init();
    ctx = xmp_create_context();
    audio->rate = RATE_WANTED; audio->channels = 1;
    if(load_module(in) < 0) { tt_puts("render: load failed\n"); return 1; }
    tt_puts("render: \""); tt_puts(audio->title); tt_puts("\" "); tt_puts(audio->type);
    tt_puts(", "); tt_putnum(audio->nch); tt_puts(" ch\n");
    xmp_start_player(ctx, RATE_WANTED, XMP_FORMAT_MONO);
    xmp_set_player(ctx, XMP_PLAYER_INTERP, XMP_INTERP_LINEAR);
    int fd = tt_open(out, TT_O_WRONLY | TT_O_CREAT | TT_O_TRUNC);
    static int16_t buf[FRAMES];
    long total = (long)RATE_WANTED * seconds;
    uint32_t t0 = tt_ms(), tvis = 0;
    while(total > 0) {
        if(xmp_play_buffer(ctx, buf, sizeof(buf), 1) < 0) break;
        uint32_t a = tt_ms();
        push_vis(ctx, buf, 1, 0);
        tvis += tt_ms() - a;
        tt_write(fd, buf, sizeof(buf));
        total -= FRAMES;
    }
    tt_puts("render: total "); tt_putnum(tt_ms() - t0); tt_puts(" ms, analysis "); tt_putnum(tvis); tt_puts(" ms\n");
    const vis_frame_t *f = &audio->vis[(audio->vis_head - 1) % VIS_RING];
    tt_puts("render: last fft:");
    for(int b = 0; b < VIS_BANDS; b++) { tt_puts(" "); tt_putnum(f->fft[b]); }
    tt_puts("\n");
    tt_close(fd);
    return 0;
}
