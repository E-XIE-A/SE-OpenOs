/* ChaCha20 block function (RFC 8439), written for this kernel. Not audited. */
#include "perm_crypto.h"
#include "kernel.h"

static uint32_t load32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
static void quarter(uint32_t *s, int a, int b, int c, int d) {
    s[a] += s[b]; s[d] = rol(s[d] ^ s[a], 16);
    s[c] += s[d]; s[b] = rol(s[b] ^ s[c], 12);
    s[a] += s[b]; s[d] = rol(s[d] ^ s[a], 8);
    s[c] += s[d]; s[b] = rol(s[b] ^ s[c], 7);
}
void perm_chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t start[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 }, s[16];     /* "expand 32-byte k" */
    for (int i = 0; i < 8; i++) start[4 + i] = load32(key + 4 * i);
    start[12] = counter;
    for (int i = 0; i < 3; i++) start[13 + i] = load32(nonce + 4 * i);
    memcpy(s, start, sizeof s);
    for (int round = 0; round < 10; round++) {
        for (int i = 0; i < 4; i++) quarter(s, i, 4 + i, 8 + i, 12 + i);
        for (int i = 0; i < 4; i++) quarter(s, i, 4 + (i + 1) % 4, 8 + (i + 2) % 4, 12 + (i + 3) % 4);
    }
    for (int i = 0; i < 16; i++) {
        uint32_t v = s[i] + start[i];
        for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(v >> 8 * k);
    }
}
