/* Hashes, signature checking and the random stream. Written for this kernel; not audited.
 * No secret is ever handled except the key of the random generator, so only the ChaCha20 code
 * has to run in constant time (it has no branches or table lookups that depend on data).
 * These files also build on a normal computer for tests/fuzz_perm.c. */
#ifndef SE_OPENOS_PERM_CRYPTO_H
#define SE_OPENOS_PERM_CRYPTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct perm_sha256 { uint32_t h[8]; uint64_t length; uint8_t block[64]; };
void perm_sha256_init(struct perm_sha256 *c);
void perm_sha256_add(struct perm_sha256 *c, const void *data, size_t n);
void perm_sha256_end(struct perm_sha256 *c, uint8_t out[32]);
void perm_sha256(const void *data, size_t n, uint8_t out[32]);

struct perm_sha512 { uint64_t h[8]; uint64_t length; uint8_t block[128]; };
void perm_sha512_init(struct perm_sha512 *c);
void perm_sha512_add(struct perm_sha512 *c, const void *data, size_t n);
void perm_sha512_end(struct perm_sha512 *c, uint8_t out[64]);
void perm_sha512(const void *data, size_t n, uint8_t out[64]);

/* Ed25519 (RFC 8032), strict: S must be below the group order, points must be in their one
 * valid encoding, and public keys of small order are refused. */
bool perm_ed25519_verify(const uint8_t signature[64], const void *message, size_t n, const uint8_t key[32]);

/* One 64-byte block of ChaCha20 as in RFC 8439. */
void perm_chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]);
#endif
