#ifndef MC_CRYPTO_H
#define MC_CRYPTO_H
#include <stdint.h>

void mc_sha256(uint8_t out[32], const void *data, int len);
void mc_hmac_sha256(uint8_t out[32], const uint8_t *key, int klen, const void *msg, int len);
void mc_aes128_decrypt(const uint8_t key[16], uint8_t out[16], const uint8_t in[16]);

#endif
