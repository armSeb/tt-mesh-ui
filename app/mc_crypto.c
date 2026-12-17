/*
 * mc_crypto.c - the little cryptography the MeshCore app needs on the TomTom:
 *   - SHA-256: region keys (first 16 bytes of SHA-256("#name"), as MeshCore's
 *     TransportKeyStore::getAutoKeyFor)
 *   - AES-128 block decryption: reading back the first block of our own channel
 *     messages when repeaters send them again (timestamp = which message)
 * Plain C, small and slow enough is fine: a few blocks per second at most.
 */
#include "mc_crypto.h"
#include <string.h>

/* ------------------------------------------------------------------ SHA-256 */

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(uint32_t *h, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, k;
    for(int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for(int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for(int i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

void mc_sha256(uint8_t out[32], const void *data, int len)
{
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const uint8_t *p = data;
    int n = len;
    while(n >= 64) { sha256_block(h, p); p += 64; n -= 64; }
    uint8_t last[128];
    memset(last, 0, sizeof(last));
    memcpy(last, p, n);
    last[n] = 0x80;
    int tot = n + 9 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for(int i = 0; i < 8; i++) last[tot - 1 - i] = bits >> (8 * i);
    sha256_block(h, last);
    if(tot == 128) sha256_block(h, last + 64);
    for(int i = 0; i < 8; i++) { out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = h[i]; }
}

/* HMAC-SHA256 (key <= 64 bytes, message <= 320 bytes): MeshCore transport codes */
void mc_hmac_sha256(uint8_t out[32], const uint8_t *key, int klen, const void *msg, int len)
{
    static uint8_t buf[64 + 320];
    uint8_t ih[32];
    if(len > 320) len = 320;
    for(int i = 0; i < 64; i++) buf[i] = (i < klen ? key[i] : 0) ^ 0x36;
    memcpy(buf + 64, msg, len);
    mc_sha256(ih, buf, 64 + len);
    for(int i = 0; i < 64; i++) buf[i] = (i < klen ? key[i] : 0) ^ 0x5c;
    memcpy(buf + 64, ih, 32);
    mc_sha256(out, buf, 96);
}

/* ------------------------------------------------------------- AES-128 decrypt */

static uint8_t sbox[256], isbox[256];

static uint8_t xt(uint8_t x) { return x << 1 ^ (x & 0x80 ? 0x1b : 0); }
static uint8_t mul(uint8_t a, uint8_t b) { uint8_t r = 0; while(b) { if(b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }

static void aes_tables(void)
{
    if(sbox[0]) return;                       /* sbox[0] = 0x63 once built */
    uint8_t p = 1, q = 1;
    do {                                      /* p walks the group with generator 3, q = p^-1 */
        p = p ^ xt(p);
        q ^= q << 1; q ^= q << 2; q ^= q << 4; if(q & 0x80) q ^= 0x09;
        uint8_t x = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4);
        sbox[p] = x ^ 0x63;
    } while(p != 1);
    sbox[0] = 0x63;
    for(int i = 0; i < 256; i++) isbox[sbox[i]] = i;
}

static void expand(const uint8_t key[16], uint8_t rk[176])
{
    memcpy(rk, key, 16);
    uint8_t rc = 1;
    for(int i = 16; i < 176; i += 4) {
        uint8_t t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
        if(i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = sbox[t[1]] ^ rc; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
            rc = xt(rc);
        }
        for(int j = 0; j < 4; j++) rk[i + j] = rk[i - 16 + j] ^ t[j];
    }
}

void mc_aes128_decrypt(const uint8_t key[16], uint8_t out[16], const uint8_t in[16])
{
    uint8_t rk[176], s[16], t[16];
    aes_tables();
    expand(key, rk);
    for(int i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
    for(int r = 9; r >= 0; r--) {
        for(int c = 0; c < 4; c++)            /* inverse shift rows + inverse sub bytes */
            for(int row = 0; row < 4; row++) t[4 * ((c + row) % 4) + row] = isbox[s[4 * c + row]];
        for(int i = 0; i < 16; i++) t[i] ^= rk[16 * r + i];
        if(r) for(int c = 0; c < 4; c++) {    /* inverse mix columns */
            uint8_t *a = t + 4 * c, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
            a[0] = mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9);
            a[1] = mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13);
            a[2] = mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11);
            a[3] = mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14);
        }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}
