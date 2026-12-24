/*
 * llm.c - inference of a small Llama-type model with integers only (see llm.h).
 *
 * Numbers: activations are int16 vectors with one shared power-of-two exponent
 * (value = m / 2^e), renormalized after every step; the residual stream is
 * int32 with a fixed exponent; weights are bytes (w + 128) with a multiplier
 * per row. A row times a vector is the inner loop: about 90 % of the time.
 *
 * Bytes are stored in the order 0 2 1 3: "word & 0x00FF00FF" then gives two
 * neighbouring weights as 16-bit halves, ready for SMLABB / SMLATT.
 *
 * Bigger models ("TLM2") have 4-bit weights (w + 8, order 0 2 4 6 1 3 5 7 in a
 * word, same idea with 0x000F000F), a scale for every 32 of them, and keep K
 * and V as bytes: the same inner loops read them.
 */
#include "llm.h"
#include <stdlib.h>
#include <string.h>

#define ACT_MAX  16383                /* 14 bits: 255 * ACT_MAX * 768 wraps, but the sum without +128 fits */
#define MAXL     16
#define K_MAX    7700                 /* q (12 bits, rotated) * k * 48 fits in 32 bits */

typedef struct { int rows, cols, ws, bits; const int32_t *mul; const int8_t *sc; const uint8_t *w; } mat_t;
typedef struct { int e; const int16_t *g; } norm_t;
typedef struct { int kq, vq; norm_t an, fn, qn, kn; mat_t q, k, v, o, w1, w2, w3; } layer_t;

typedef struct {
    char magic[4];
    int32_t dim, hidden, layers, heads, vocab, ctx, rq;
    int32_t soft_q30;                 /* log2(e) / sqrt(head size) */
    int32_t log2e_q30;
    int32_t off_exp2, off_silu, off_rope, off_tok, off_weights, size;
} hdr_t;

typedef struct {                      /* right after hdr_t in a TLM2 file */
    int32_t qk_norm, kv8, eos;
    int32_t off_merges, nmerges, merge0;     /* uint16 pairs; pair i makes token merge0 + i */
    int32_t npre, npost;              /* tokens before and after a question */
    int32_t tpl[16];                  /* these tokens */
} hdr2_t;

static const hdr_t *H;
static const hdr2_t *H2;             /* 0 for a TLM1 file */
static const uint16_t *merges;
static uint16_t byte_tok[256];
static volatile const int *abort_flag;
static uint8_t *kc8, *vc8;            /* K and V as bytes (+128, order 0 2 1 3): same layout */
static int32_t *gsum;                 /* 8 * sum of each 32 values of the vector */
static const int32_t *t_exp2;         /* 2^-(i/256), Q16, 257 entries */
static const int32_t *t_silu;         /* silu(-8 + i/32), Q12, 513 entries */
static const int16_t *t_rope;         /* [ctx][hs/2] cos, sin, Q14 */
static const uint32_t *tok_off;       /* vocab + 1 offsets, then the texts */
static const char *tok_txt;
static mat_t emb;
static norm_t fnorm;
static layer_t L[MAXL];
static int hs, pdim, phid, pctx;      /* head size, sizes rounded up to 32 */
static int16_t *kc, *vc;              /* K [layer][head][pos][hs], V [layer][dim][pos] */
static int32_t *res, *y1, *y2;        /* residual stream, results */
static int16_t *a1, *a2, *prob;
static int32_t *logits;
static int logit_e;
static uint32_t rng = 1;

#define AL32(p) ((const uint8_t *)(((uintptr_t)(p) + 31) & ~(uintptr_t)31))
#define PAD32(n) (((n) + 31) & ~31)
#define SWAP4(i) (((i) & ~3) | "\0\2\1\3"[(i) & 3])      /* where byte i is stored */

/* ------------------------------------------------------------ inner loops */

#if defined(__arm__) && defined(__ARM_FEATURE_DSP) && !defined(__thumb__)
/* one row of 4-bit weights: sum over the groups of ((w . x - gs) >> 5) * sc */
int32_t llm_dot4(const uint8_t *w, const int16_t *x, const int32_t *gs, const int8_t *sc, int groups);
__asm__(
    ".text\n.align 2\n.arm\n.global llm_dot4\n.type llm_dot4, %function\n"
    "llm_dot4:\n"
    "stmfd sp!, {r4-r11, lr}\n"
    "ldr lr, [sp, #36]\n"
    "mov r4, #0x0F\n"
    "orr r4, r4, #0x0F0000\n"
    "mov r12, #0\n"
    "1:\n"
    "mov r11, #0\n"
    ".rept 4\n"
    "ldr r5, [r0], #4\n"
    "ldmia r1!, {r6-r9}\n"
    "and r10, r4, r5\n"
    "smlabb r11, r10, r6, r11\n"
    "smlatt r11, r10, r6, r11\n"
    "and r10, r4, r5, lsr #4\n"
    "smlabb r11, r10, r7, r11\n"
    "smlatt r11, r10, r7, r11\n"
    "and r10, r4, r5, lsr #8\n"
    "smlabb r11, r10, r8, r11\n"
    "smlatt r11, r10, r8, r11\n"
    "and r10, r4, r5, lsr #12\n"
    "smlabb r11, r10, r9, r11\n"
    "smlatt r11, r10, r9, r11\n"
    ".endr\n"
    "ldr r5, [r2], #4\n"
    "ldrsb r6, [r3], #1\n"
    "subs lr, lr, #1\n"
    "sub r11, r11, r5\n"
    "mov r11, r11, asr #5\n"
    "mla r12, r11, r6, r12\n"
    "bne 1b\n"
    "mov r0, r12\n"
    "ldmfd sp!, {r4-r11, pc}\n"
    ".size llm_dot4, . - llm_dot4\n");

/* sum of w[i] * x[i], w unsigned bytes (order 0 2 1 3), n a multiple of 32 */
static __attribute__((noinline)) int32_t dot8(const uint8_t *w, const int16_t *x, int n)
{
    int32_t acc = 0;
    uint32_t mask = 0x00FF00FF;
    __asm__ volatile(
        "1:\n"
        ".rept 4\n"
        "ldmia %[w]!, {r4, r5}\n"
        "ldmia %[x]!, {r6, r7, r8, r9}\n"
        "and r10, %[m], r4\n"
        "smlabb %[a], r10, r6, %[a]\n"
        "smlatt %[a], r10, r6, %[a]\n"
        "and r10, %[m], r4, lsr #8\n"
        "smlabb %[a], r10, r7, %[a]\n"
        "smlatt %[a], r10, r7, %[a]\n"
        "and r10, %[m], r5\n"
        "smlabb %[a], r10, r8, %[a]\n"
        "smlatt %[a], r10, r8, %[a]\n"
        "and r10, %[m], r5, lsr #8\n"
        "smlabb %[a], r10, r9, %[a]\n"
        "smlatt %[a], r10, r9, %[a]\n"
        ".endr\n"
        "subs %[n], %[n], #32\n"
        "bne 1b\n"
        : [w] "+r"(w), [x] "+r"(x), [n] "+r"(n), [a] "+r"(acc)
        : [m] "r"(mask)
        : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
    return acc;
}

/* sum of a[i] * b[i], n a multiple of 8 */
static __attribute__((noinline)) int32_t dot16(const int16_t *a, const int16_t *b, int n)
{
    int32_t acc = 0;
    __asm__ volatile(
        "1:\n"
        "ldmia %[p]!, {r4, r5, r6, r7}\n"
        "ldmia %[q]!, {r8, r9, r10, r12}\n"
        "smlabb %[a], r4, r8, %[a]\n"
        "smlatt %[a], r4, r8, %[a]\n"
        "smlabb %[a], r5, r9, %[a]\n"
        "smlatt %[a], r5, r9, %[a]\n"
        "smlabb %[a], r6, r10, %[a]\n"
        "smlatt %[a], r6, r10, %[a]\n"
        "smlabb %[a], r7, r12, %[a]\n"
        "smlatt %[a], r7, r12, %[a]\n"
        "subs %[n], %[n], #8\n"
        "bne 1b\n"
        : [p] "+r"(a), [q] "+r"(b), [n] "+r"(n), [a] "+r"(acc)
        :
        : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r12", "cc", "memory");
    return acc;
}
#else
static int32_t llm_dot4(const uint8_t *w, const int16_t *x, const int32_t *gs, const int8_t *sc, int groups)
{
    int32_t sum = 0;
    for(int g = 0; g < groups; g++, w += 16, x += 32) {
        int32_t acc = 0;
        for(int i = 0; i < 32; i++) {
            const uint8_t *b = w + i / 8 * 4;                          /* nibble 0-7 of a word: 0 2 4 6 1 3 5 7 */
            int k = (i & 7) / 2 + (i & 1) * 4;
            acc += (b[k / 2] >> (k & 1) * 4 & 15) * x[i];
        }
        sum += ((acc - gs[g]) >> 5) * sc[g];
    }
    return sum;
}
static int32_t dot8(const uint8_t *w, const int16_t *x, int n)
{
    uint32_t acc = 0;
    for(int i = 0; i < n; i++) acc += (uint32_t)((int32_t)w[SWAP4(i)] * x[i]);
    return (int32_t)acc;
}
static int32_t dot16(const int16_t *a, const int16_t *b, int n)
{
    uint32_t acc = 0;
    for(int i = 0; i < n; i++) acc += (uint32_t)((int32_t)a[i] * b[i]);
    return (int32_t)acc;
}
#endif

/* ----------------------------------------------------------------- vectors */

static inline int32_t shr(int64_t v, int s)      /* rounded; s < 0 shifts left */
{
    if(s <= 0) return (int32_t)((uint64_t)v << -s);
    if(s > 62) return 0;
    return (int32_t)((v + ((int64_t)1 << (s - 1))) >> s);
}

static inline int32_t shr32(int32_t v, int s)
{
    if(s <= 0) return (int32_t)((uint32_t)v << -s);
    if(s > 31) return 0;
    return (v >> s) + ((v >> (s - 1)) & 1);
}

/* y / 2^ey -> int16 of at most "bits" bits, returns the new exponent */
static int norm16(const int32_t *y, int ey, int16_t *out, int n, int pad, int bits)
{
    uint32_t any = 0;
    for(int i = 0; i < n; i++) any |= (uint32_t)(y[i] ^ (y[i] >> 31));
    int s = (any ? 32 - __builtin_clz(any) : 0) - bits;
    int max = (1 << bits) - 1;
    if(s > 0) {
        int32_t half = 1 << (s - 1);
        for(int i = 0; i < n; i++) { int32_t v = ((y[i] >> 1) + (half >> 1)) >> (s - 1); out[i] = v > max ? max : v; }
    } else
        for(int i = 0; i < n; i++) out[i] = y[i] * (1 << -s);
    for(int i = n; i < pad; i++) out[i] = 0;
    return ey - s;
}

/* W x, returns the exponent of y */
static int matmul(const mat_t *m, const int16_t *x, int e, int32_t *y)
{
    int n = PAD32(m->cols);
    if(m->bits == 4) {
        int g = n / 32;
        for(int k = 0; k < g; k++) {
            int32_t t = 0;
            for(int i = k * 32; i < k * 32 + 32; i++) t += x[i];
            gsum[k] = t * 8;
        }
        const uint8_t *w = m->w;
        const int8_t *sc = m->sc;
        for(int r = 0; r < m->rows; r++, w += n / 2, sc += g) {
            if(abort_flag && *abort_flag) break;
            y[r] = ((int64_t)llm_dot4(w, x, gsum, sc, g) * m->mul[r]) >> 16;
        }
        return e + m->ws - 16 - 5;
    }
    int32_t sum = 0;
    for(int i = 0; i < m->cols; i++) sum += x[i];
    uint32_t off = (uint32_t)sum << 7;
    const uint8_t *w = m->w;
    for(int r = 0; r < m->rows; r++, w += n)
        y[r] = ((int64_t)(int32_t)((uint32_t)dot8(w, x, n) - off) * m->mul[r]) >> 16;
    return e + m->ws - 16;
}

static uint32_t isqrt64(uint64_t v)
{
    uint64_t r = 0, b = (uint64_t)1 << 62;
    while(b > v) b >>= 2;
    while(b) {
        if(v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return (uint32_t)r;
}

/* RMS norm of x (n values) times g -> y / 2^(returned exponent) */
static int rms_scale(const int32_t *x, const norm_t *g, int n, int32_t *y)
{
    static int16_t t[1024];
    int ex = norm16(x, 0, t, n, n, 14);                                /* t = x * 2^ex */
    uint64_t ss = 0;
    for(int i = 0; i < n; i++) ss += (uint32_t)((int32_t)t[i] * t[i]);
    uint32_t rms = isqrt64((ss / (uint32_t)n) << 16);                  /* Q8 */
    if(!rms) rms = 1;
    int32_t inv = (int32_t)(((uint64_t)1 << 38) / rms);                /* 2^30 / rms */
    /* x itself, not t: a few values of the state are far bigger than the others */
    for(int i = 0; i < n; i++) y[i] = (int32_t)(((int64_t)x[i] * g->g[i]) >> 15);
    int e = norm16(y, 0, t, n, n, 14);
    for(int i = 0; i < n; i++) y[i] = (int32_t)(((int64_t)t[i] * inv) >> 14);
    return 30 - 14 + g->e + e - 15 - ex;
}

/* RMS norm of the residual stream -> out (int16), returns its exponent */
static int rmsnorm(const norm_t *g, int16_t *out)
{
    int e = rms_scale(res, g, H->dim, y1);
    return norm16(y1, e, out, H->dim, pdim, 14);
}

static void add_res(const int32_t *y, int e)
{
    int s = e - H->rq;
    for(int i = 0; i < H->dim; i++) res[i] += shr32(y[i], s);
}

static inline uint32_t exp2neg(uint32_t t)       /* 2^-t, t in Q16 -> Q16 */
{
    uint32_t i = t >> 16, f = (t >> 8) & 255, r = t & 255;
    if(i > 17) return 0;
    uint32_t a = t_exp2[f], b = t_exp2[f + 1];
    return (a - (((a - b) * r) >> 8)) >> i;
}

/* d >= 0 (exponent e) times a Q30 constant -> Q16 */
static inline uint32_t scale_q16(uint32_t d, int32_t c_q30, int e)
{
    int s = 14 + e;
    uint64_t v = (uint64_t)d * (uint32_t)c_q30;
    v = s >= 0 ? (s > 63 ? 0 : v >> s) : v << -s;
    return v > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)v;
}

static void rope(int16_t *v, int pos, int max)
{
    const int16_t *t = t_rope + pos * hs;
    for(int h = 0; h < H->heads; h++, v += hs)
        for(int i = 0; i < hs; i += 2) {
            int32_t a = v[i], b = v[i + 1], c = t[i], s = t[i + 1];
            int32_t p = (a * c - b * s + 8192) >> 14, q = (a * s + b * c + 8192) >> 14;
            v[i]     = p > max ? max : p < -max ? -max : p;
            v[i + 1] = q > max ? max : q < -max ? -max : q;
        }
}

/* ------------------------------------------------------------------- model */

/* Qwen3: q and k are normalized head by head, with the same weights */
static int head_norm(const norm_t *g)
{
    /* one exponent for all heads: each head's own, brought to the first one's */
    int e0 = 0;
    for(int h = 0; h < H->heads; h++) {
        int32_t *p = y1 + h * hs;
        int e = rms_scale(p, g, hs, p);
        if(!h) e0 = e;
        else if(e != e0) for(int i = 0; i < hs; i++) p[i] = shr32(p[i], e - e0);
    }
    return e0;
}

static void attention(int l, int pos)
{
    const layer_t *y = &L[l];
    int dim = H->dim, nh = H->heads, n8 = kc8 ? (pos + 32) & ~31 : (pos + 8) & ~7;
    int e = rmsnorm(&y->an, a1);

    int ek = matmul(&y->k, a1, e, y1);
    if(H2 && H2->qk_norm) ek = head_norm(&y->kn);
    for(int i = 0; i < dim; i++) {
        int32_t v = shr32(y1[i], ek - y->kq);
        a2[i] = v > K_MAX ? K_MAX : v < -K_MAX ? -K_MAX : v;
    }
    rope(a2, pos, K_MAX);
    size_t base = (size_t)l * pctx * dim;
    if(kc8)
        for(int i = 0; i < dim; i++) {
            int32_t v = (a2[i] + 32) >> 6;                             /* kq counts 6 bits more than the bytes */
            kc8[base + (i / hs * pctx + pos) * hs + SWAP4(i % hs)] = (v > 127 ? 127 : v < -127 ? -127 : v) + 128;
        }
    else
        for(int h = 0; h < nh; h++) memcpy(kc + base + (h * pctx + pos) * hs, a2 + h * hs, hs * 2);

    int ev = matmul(&y->v, a1, e, y1);
    for(int i = 0; i < dim; i++) {
        int32_t v = shr32(y1[i], ev - y->vq);
        if(vc8) {
            v = (v + 32) >> 6;
            vc8[base + i * pctx + SWAP4(pos)] = (v > 127 ? 127 : v < -127 ? -127 : v) + 128;
        } else vc[base + i * pctx + pos] = v > ACT_MAX ? ACT_MAX : v < -ACT_MAX ? -ACT_MAX : v;
    }

    int eq = matmul(&y->q, a1, e, y1);
    if(H2 && H2->qk_norm) eq = head_norm(&y->qn);
    eq = norm16(y1, eq, a2, dim, pdim, 12);
    rope(a2, pos, 32767);

    for(int h = 0; h < nh; h++) {
        const int16_t *q = a2 + h * hs;
        size_t at = base + (size_t)h * pctx * hs;
        int32_t best = INT32_MIN, off = 0;
        if(kc8) for(int i = 0; i < hs; i++) off += q[i];
        for(int t = 0; t <= pos; t++, at += hs) {
            y2[t] = kc8 ? (dot8(kc8 + at, q, hs) - off * 128) * 64 : dot16(q, kc + at, hs);
            if(y2[t] > best) best = y2[t];
        }
        uint32_t sum = 0;
        for(int t = 0; t <= pos; t++) {
            y2[t] = exp2neg(scale_q16((uint32_t)best - (uint32_t)y2[t], H->soft_q30, eq + y->kq));
            sum += y2[t];
        }
        uint32_t inv = (uint32_t)(((uint64_t)1 << 47) / sum);          /* sum >= 1 in Q16 */
        for(int t = 0; t <= pos; t++) {
            uint32_t p = (uint32_t)(((uint64_t)(uint32_t)y2[t] * inv) >> 32);
            prob[t] = p > 32767 ? 32767 : p;
        }
        for(int t = pos + 1; t < n8; t++) prob[t] = 0;
        for(int t = off = 0; t <= pos; t++) off += prob[t];
        for(int i = h * hs; i < (h + 1) * hs; i++)
            y1[i] = vc8 ? (dot8(vc8 + base + i * pctx, prob, n8) - off * 128) * 64 : dot16(prob, vc + base + i * pctx, n8);
    }
    e = norm16(y1, 15 + y->vq, a1, dim, pdim, 14);
    e = matmul(&y->o, a1, e, y1);
    add_res(y1, e);
}

static void feed_forward(int l)
{
    const layer_t *y = &L[l];
    int n = H->hidden;
    int e = rmsnorm(&y->fn, a1);
    int e1 = matmul(&y->w1, a1, e, y1);
    int e3 = matmul(&y->w3, a1, e, y2);
    for(int i = 0; i < n; i++) {
        int32_t z = shr32(y1[i], e1 - 12);                             /* Q12 */
        if(z <= -8 * 4096) y1[i] = 0;
        else if(z < 8 * 4096) {
            uint32_t u = z + 8 * 4096, f = u & 127;
            int32_t a = t_silu[u >> 7];
            y1[i] = a + (((t_silu[(u >> 7) + 1] - a) * (int32_t)f) >> 7);
        } else y1[i] = z;
    }
    e1 = norm16(y1, 12, a1, n, phid, 14);
    e3 = norm16(y2, e3, a2, n, phid, 14);
    for(int i = 0; i < n; i++) y1[i] = (int32_t)a1[i] * a2[i];
    e = norm16(y1, e1 + e3, a1, n, phid, 14);
    e = matmul(&y->w2, a1, e, y1);
    add_res(y1, e);
}

const int32_t *llm_forward(int tok, int pos, int want_logits, int *exp)
{
    if(tok < 0 || tok >= H->vocab || pos < 0 || pos >= H->ctx) return 0;
    if(emb.bits == 4) {
        const uint8_t *w = emb.w + (size_t)tok * (pdim / 2);
        const int8_t *sc = emb.sc + (size_t)tok * (pdim / 32);
        for(int i = 0; i < H->dim; i++) {
            int k = (i & 7) / 2 + (i & 1) * 4, v = w[i / 8 * 4 + k / 2] >> (k & 1) * 4 & 15;
            res[i] = shr((int64_t)((v - 8) * sc[i / 32]) * emb.mul[tok], emb.ws - H->rq);
        }
    } else {
        const uint8_t *w = emb.w + (size_t)tok * pdim;
        for(int i = 0; i < H->dim; i++)
            res[i] = shr((int64_t)((int32_t)w[SWAP4(i)] - 128) * emb.mul[tok], emb.ws - H->rq);
    }
    for(int l = 0; l < H->layers; l++) {
        attention(l, pos); feed_forward(l);
        if(abort_flag && *abort_flag) return 0;
    }
    if(!want_logits) return 0;
    int e = rmsnorm(&fnorm, a1);
    logit_e = matmul(&emb, a1, e, logits);
    if(exp) *exp = logit_e;
    return logits;
}

/* ---------------------------------------------------------------- the file */

static const uint8_t *rd_mat(const uint8_t *p, mat_t *m)
{
    const int32_t *h = (const int32_t *)p;
    m->rows = h[0]; m->cols = h[1]; m->ws = h[2]; m->bits = h[3];      /* bits: 4, or 0 = 8 */
    m->mul = h + 4;
    if(m->bits == 4) {
        size_t g = PAD32(m->cols) / 32;
        m->sc = (const int8_t *)(m->mul + m->rows);
        m->w = AL32(m->sc + m->rows * g);
        return AL32(m->w + m->rows * g * 16);
    }
    m->w = AL32(m->mul + m->rows);
    return AL32(m->w + (size_t)m->rows * PAD32(m->cols));
}

static const uint8_t *rd_norm(const uint8_t *p, norm_t *n, int len)
{
    n->e = *(const int32_t *)p;
    n->g = (const int16_t *)(p + 4);
    return AL32(n->g + len);
}

int llm_init(const void *file, uint32_t size)
{
    H = file;
    if(size < sizeof(*H) || memcmp(H->magic, "TLM", 3) || (H->magic[3] != '1' && H->magic[3] != '2') || (uint32_t)H->size != size ||
       H->layers > MAXL || H->dim > 1024 || H->hidden > (H->magic[3] == '2' ? 4096 : 768) || H->ctx > 1024) return -1;
    const uint8_t *b = file, *p = b + H->off_weights;
    H2 = H->magic[3] == '2' ? (const hdr2_t *)(H + 1) : 0;
    t_exp2 = (const int32_t *)(b + H->off_exp2);
    t_silu = (const int32_t *)(b + H->off_silu);
    t_rope = (const int16_t *)(b + H->off_rope);
    tok_off = (const uint32_t *)(b + H->off_tok);
    tok_txt = (const char *)(tok_off + H->vocab + 1);
    p = rd_mat(p, &emb);
    p = rd_norm(p, &fnorm, H->dim);
    for(int l = 0; l < H->layers; l++) {
        layer_t *y = &L[l];
        y->kq = ((const int32_t *)p)[0]; y->vq = ((const int32_t *)p)[1];
        p = rd_norm(AL32(p + 8), &y->an, H->dim);
        if(H2 && H2->qk_norm) { p = rd_norm(p, &y->qn, H->dim / H->heads); p = rd_norm(p, &y->kn, H->dim / H->heads); }
        p = rd_mat(p, &y->q); p = rd_mat(p, &y->k); p = rd_mat(p, &y->v); p = rd_mat(p, &y->o);
        p = rd_norm(p, &y->fn, H->dim);
        p = rd_mat(p, &y->w1); p = rd_mat(p, &y->w2); p = rd_mat(p, &y->w3);
    }
    if(p != b + size) return -1;
    hs = H->dim / H->heads;
    pdim = PAD32(H->dim); phid = PAD32(H->hidden); pctx = PAD32(H->ctx);
    int big = phid > pdim ? phid : pdim;
    if(pctx > big) big = pctx;
    if(H2) {
        merges = (const uint16_t *)(b + H2->off_merges);
        for(int t = 0, l; t < H2->merge0; t++) { const char *c = llm_piece(t, &l); if(l == 1) byte_tok[(uint8_t)*c] = t; }
    }
    if(!res) {
        size_t kv = (size_t)H->layers * pctx * H->dim;
        if(H2 && H2->kv8) { kc8 = malloc(kv); vc8 = malloc(kv); if(kc8) memset(kc8, 128, kv); if(vc8) memset(vc8, 128, kv); }
        else { kc = calloc(2, kv); vc = calloc(2, kv); }
        gsum = malloc(big / 32 * 4);
        res = malloc(pdim * 4); y1 = malloc(big * 4); y2 = malloc(big * 4);
        a1 = malloc(big * 2); a2 = malloc(big * 2); prob = malloc(pctx * 2);
        logits = malloc(H->vocab * 4);
    }
    return ((kc && vc) || (kc8 && vc8)) && gsum && res && y1 && y2 && a1 && a2 && prob && logits ? 0 : -2;
}

void llm_set_abort(volatile const int *flag) { abort_flag = flag; }
int llm_eos(void) { return H2 ? H2->eos : LLM_EOS; }
const int32_t *llm_template(int *npre, int *npost) { *npre = H2 ? H2->npre : 0; *npost = H2 ? H2->npost : 0; return H2 ? H2->tpl : 0; }
int llm_ctx(void) { return H->ctx; }
int llm_vocab(void) { return H->vocab; }

const char *llm_piece(int tok, int *len)
{
    *len = tok_off[tok + 1] - tok_off[tok];
    return tok_txt + tok_off[tok];
}

static int is_letter(uint8_t c) { return (c | 32) - 'a' < 26u || c >= 128; }
static int is_digit(uint8_t c) { return c - '0' < 10u; }
static int is_space(uint8_t c) { return c == ' ' || c - 9 < 5u; }

/* length of the first word, as the model's tokenizer cuts them (GPT type regular expression) */
static int word_len(const char *s)
{
    static const char *const suf[] = { "s", "t", "re", "ve", "m", "ll", "d" };
    int n = 0;
    if(*s == '\'')
        for(int k = 0; k < 7; k++) {
            int l = strlen(suf[k]), i = 0;
            while(i < l && (s[1 + i] | 32) == suf[k][i]) i++;
            if(i == l) return 1 + l;
        }
    if(!is_letter(s[0]) && !is_digit(s[0]) && s[0] != '\n' && s[0] != '\r') n = 1;
    if(is_letter(s[n])) { while(is_letter(s[n])) n++; return n; }
    if(is_digit(s[0])) return 1;
    n = s[0] == ' ';
    if(s[n] && !is_space(s[n]) && !is_digit(s[n])) {
        while(s[n] && !is_space(s[n]) && !is_letter(s[n]) && !is_digit(s[n])) n++;
        while(s[n] == '\n' || s[n] == '\r') n++;
        return n;
    }
    for(n = 0; is_space(s[n]); ) n++;
    for(int k = n; k > 0; k--) if(s[k - 1] == '\n' || s[k - 1] == '\r') return k;
    return s[n] && n > 1 ? n - 1 : n;                                  /* the last space belongs to the next word */
}

/* byte pair encoding: every merge, in the order of the training, wherever it applies inside a word */
static int encode_bpe(const char *s, uint16_t *out, int max)
{
    static uint8_t first[512];
    int n = 0;
    if(max > 512) max = 512;
    while(*s && n < max) {
        int l = word_len(s);
        for(int i = 0; i < l && n < max; i++, n++) { out[n] = byte_tok[(uint8_t)s[i]]; first[n] = !i; }
        s += l;
    }
    for(int m = 0; m < H2->nmerges; m++) {
        uint16_t a = merges[m * 2], b = merges[m * 2 + 1];
        for(int i = 0; i + 1 < n; i++) {
            if(out[i] != a || out[i + 1] != b || first[i + 1]) continue;
            out[i] = H2->merge0 + m;
            memmove(out + i + 1, out + i + 2, (n - i - 2) * 2);
            memmove(first + i + 1, first + i + 2, n - i - 2);
            n--;
        }
    }
    return n;
}

int llm_encode(const char *text, uint16_t *out, int max)
{
    if(H2) return encode_bpe(text, out, max);
    /* TLM1: longest token first, the same cut as the original tokenizer for common words */
    char buf[512] = " ";                 /* words start with a space, the first one too */
    int n = 0, end;
    while(*text == ' ') text++;
    strncat(buf, text, sizeof(buf) - 2);
    for(end = strlen(buf); end && buf[end - 1] == ' '; ) buf[--end] = 0;   /* the next word brings its own */
    const char *s = buf;
    while(*s && n < max) {
        int best = -1, bl = 0;
        for(int t = 3; t < H->vocab; t++) {
            int l; const char *p = llm_piece(t, &l);
            if(l > bl && !strncmp(s, p, l)) { best = t; bl = l; }
        }
        if(best < 0) { s++; continue; }
        out[n++] = best;
        s += bl;
    }
    return n;
}

/* ---------------------------------------------------------------- sampling */

void llm_seed(uint32_t s) { rng = s ? s : 1; }

static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

/* tokens written lately lose some of their chances (small models repeat themselves) */
void llm_penalty(const uint16_t *last, int n, int log_q8)
{
    int32_t d = shr((int64_t)log_q8 << 24, 32 - logit_e);
    for(int i = 0; i < n; i++) {
        int k = 0;
        while(k < i && last[k] != last[i]) k++;
        if(k == i) logits[last[i]] -= d;                               /* once per token */
    }
}

int llm_sample(int temp_q8, int topp_q8)
{
    static uint16_t cand[512];
    static uint32_t cp[512];
    int n = 0, top = 0;
    for(int i = 1; i < H->vocab; i++) if(logits[i] > logits[top]) top = i;
    if(temp_q8 <= 0) return top;
    int32_t c = (int32_t)(((int64_t)H->log2e_q30 << 8) / temp_q8);     /* temperature >= 0.75 */
    uint32_t sum = 0;
    for(int i = 0; i < H->vocab && n < 512; i++) {
        uint32_t p = exp2neg(scale_q16((uint32_t)logits[top] - (uint32_t)logits[i], c, logit_e));
        if(p < 16) continue;                                           /* 4000 times less likely than the best */
        cand[n] = i; cp[n++] = p; sum += p;
    }
    /* most likely first, until a random share of the first topp of the total */
    uint32_t r = (uint32_t)(((uint64_t)rnd() * ((uint64_t)sum * topp_q8 >> 8)) >> 32), acc = 0;
    for(;;) {
        int b = 0;
        for(int i = 1; i < n; i++) if(cp[i] > cp[b]) b = i;
        if(!cp[b]) return top;
        acc += cp[b];
        if(acc > r) return cand[b];
        cp[b] = 0;
    }
}
