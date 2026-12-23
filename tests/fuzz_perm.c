/* Host tests for the crypto and signature code in the kernel, with memory checking. Used by tests/test_perm.py:
 *   gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=all -include string.h -Ikernel tests/fuzz_perm.c \
 *       kernel/perm_sha.c kernel/perm_chacha.c kernel/perm_sign.c kernel/fs.c -o /tmp/fuzz
 * Commands: hash FILE | ed25519 KEY SIGNATURE MESSAGE-FILE | batch FILE | points FILE | chacha KEY COUNTER NONCE | verify FILE KEY | fuzz FILE KEY COUNT
 */
#include <stdio.h>
#include <stdlib.h>
#include "kernel.h"
#include "perm.h"
#include "perm_crypto.h"
#include "perm_ed25519.c"      /* included, so that its inner functions can be tested too */

/* perm_sign.c needs fs_path_ok from fs.c, which wants a disk. */
int blk_read(uint64_t sector, void *buf, uint32_t count) { abort(); }
int blk_write(uint64_t sector, const void *buf, uint32_t count) { abort(); }
int blk_flush(void) { abort(); }
uint64_t blk_sectors(void) { return 0; }
bool blk_read_only(void) { return true; }
void kprintf(const char *fmt, ...) { }

static uint8_t *load(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) exit(3);
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    static uint8_t *data;                               /* static: not a leak when we exit */
    data = malloc(*size ? *size : 1);                   /* the exact size, to catch reads past the end */
    if (fread(data, 1, *size, f) != *size) exit(3);
    fclose(f);
    return data;
}
static void hex(uint8_t *out, const char *s, size_t n) {
    if (strlen(s) != 2 * n) exit(3);
    for (size_t i = 0; i < n; i++) { unsigned v; sscanf(s + 2 * i, "%2x", &v); out[i] = (uint8_t)v; }
}
static void print(const uint8_t *p, size_t n) { while (n--) printf("%02x", *p++); puts(""); }

/* Whatever is accepted must be a manifest that the rest of the kernel can use safely. */
static void check_result(enum perm_verdict v, const struct perm_manifest *m) {
    static const struct perm_manifest empty;
    if (v != PERM_SIGNED) { if (memcmp(m, &empty, sizeof empty)) { puts("REFUSED FILE LEFT A MANIFEST"); exit(1); } return; }
    if (!memchr(m->name, 0, sizeof m->name) || !m->name[0] || m->wants.path_count > PERM_PATHS || (m->wants.bits & ~PERM_ALL)) exit(1);
    for (uint32_t i = 0; i < m->wants.path_count; i++)
        if (!memchr(m->wants.path[i].path, 0, PERM_PATH_MAX) || m->wants.path[i].path[0] != '/') exit(1);
}
static int fuzz(const uint8_t *file, size_t size, const uint8_t *key, long rounds) {
    struct perm_manifest m;
    long count[5] = {0}, same = 0;
    if (perm_verify(file, size, key, &m) != PERM_SIGNED) return puts("the unmodified file was refused"), 1;
    srand(1);
    static const uint32_t nasty[] = {0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 512, 511, 5, 256};
    for (long i = 0; i < rounds; i++) {
        size_t n = rand() % 4 ? size : rand() % 3 ? size - rand() % 600 : (size_t)rand() % (size + 1);
        size_t extra = rand() % 16 ? 0 : 1 + rand() % 600;
        uint8_t *d = malloc(n + extra ? n + extra : 1);
        memcpy(d, file, n);
        for (size_t k = n; k < n + extra; k++) d[k] = (uint8_t)rand();
        if (extra > 512 && rand() % 2) memcpy(d + n + extra - 512, file + size - 512, 512);     /* the footer moved */
        for (int e = rand() % 4; e && n + extra > 600; e--) {
            size_t at = rand() % 8 ? n + extra - 512 + rand() % 512 : (size_t)rand() % (n + extra);
            if (rand() % 2) d[at] ^= (uint8_t)(1 << rand() % 8);
            else if ((at &= ~(size_t)3) + 4 <= n + extra) memcpy(d + at, &nasty[rand() % 9], 4);
        }
        uint8_t other[32];
        memcpy(other, key, 32);
        bool changed_key = rand() % 16 == 0;
        if (changed_key) other[rand() % 32] ^= (uint8_t)(1 << rand() % 8);
        enum perm_verdict v = perm_verify(d, n + extra, other, &m);
        check_result(v, &m);
        bool original = !changed_key && n + extra == size && !memcmp(d, file, size);
        if ((v == PERM_SIGNED) != original) return printf("round %ld: %s\n", i, original ? "GOOD FILE REFUSED" : "CHANGED FILE ACCEPTED"), 1;
        same += original;
        count[v]++;
        free(d);
    }
    printf("fuzz: %ld files, %ld of them unchanged and accepted; refused: %ld unsigned, %ld bad footer, %ld other key, %ld bad signature; no memory errors\n",
           rounds, same, count[1], count[2], count[3], count[4]);
    return 0;
}
/* Every single bit of the footer, and every length. */
static int exhaustive(uint8_t *file, size_t size, const uint8_t *key) {
    struct perm_manifest m;
    for (size_t bit = (size - 512) * 8; bit < size * 8; bit++) {
        file[bit / 8] ^= (uint8_t)(1 << bit % 8);
        if (perm_verify(file, size, key, &m) == PERM_SIGNED) return printf("bit %zu of the footer does not matter\n", bit - (size - 512) * 8), 1;
        file[bit / 8] ^= (uint8_t)(1 << bit % 8);
    }
    for (size_t n = size > 1200 ? size - 1200 : 0; n < size; n++) {
        uint8_t *d = malloc(n ? n : 1);
        memcpy(d, file, n);
        if (perm_verify(d, n, key, &m) == PERM_SIGNED) return printf("accepted when cut to %zu bytes\n", n), 1;
        free(d);
    }
    return 0;
}
int main(int argc, char **argv) {
    uint8_t key[32], out[64], nonce[12], s[64];
    size_t n;
    if (argc == 3 && !strcmp(argv[1], "hash")) {
        uint8_t *d = load(argv[2], &n);
        perm_sha256(d, n, out); print(out, 32);
        perm_sha512(d, n, out); print(out, 64);
        /* The same in uneven pieces. */
        struct perm_sha256 a; struct perm_sha512 b;
        perm_sha256_init(&a); perm_sha512_init(&b);
        for (size_t at = 0, piece = 1; at < n; piece = piece * 7 % 301 + 1) {
            size_t k = piece < n - at ? piece : n - at;
            perm_sha256_add(&a, d + at, k); perm_sha512_add(&b, d + at, k);
            at += k;
        }
        perm_sha256_end(&a, out); print(out, 32);
        perm_sha512_end(&b, out); print(out, 64);
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "ed25519")) {
        hex(key, argv[2], 32); hex(s, argv[3], 64);
        uint8_t *d = load(argv[4], &n);
        return puts(perm_ed25519_verify(s, d, n, key) ? "yes" : "no"), 0;
    }
    if (argc == 3 && !strcmp(argv[1], "batch")) {       /* records of key 32, signature 64, message 32 */
        uint8_t *d = load(argv[2], &n);
        for (size_t at = 0; at + 128 <= n; at += 128) putchar(perm_ed25519_verify(d + at + 32, d + at + 96, 32, d + at) ? '1' : '0');
        return puts(""), 0;
    }
    if (argc == 3 && !strcmp(argv[1], "points")) {      /* 32 bytes each: is this a valid point? */
        uint8_t *d = load(argv[2], &n);
        struct point p;
        for (size_t at = 0; at + 32 <= n; at += 32) {
            bool ok = decode_point(&p, d + at);
            if (ok) encode_point(out, &p);
            putchar(!ok ? '0' : memcmp(out, d + at, 32) ? '!' : '1');
        }
        return puts(""), 0;
    }
    if (argc == 5 && !strcmp(argv[1], "chacha")) {
        hex(key, argv[2], 32); hex(nonce, argv[4], 12);
        perm_chacha20_block(key, (uint32_t)strtoul(argv[3], NULL, 10), nonce, out);
        return print(out, 64), 0;
    }
    if (argc >= 4 && (!strcmp(argv[1], "verify") || !strcmp(argv[1], "fuzz"))) {
        uint8_t *d = load(argv[2], &n);
        hex(key, argv[3], 32);
        if (argc == 5) return fuzz(d, n, key, atol(argv[4])) || exhaustive(d, n, key);
        static const char *const names[] = {"signed", "unsigned", "bad-footer", "unknown-key", "bad-signature"};
        struct perm_manifest m;
        enum perm_verdict v = perm_verify(d, n, key, &m);
        check_result(v, &m);
        printf("%s %s %u %u %u %llu", names[v], m.name[0] ? m.name : "-", m.wants.bits, m.wants.open_files, m.wants.disk_kib, (unsigned long long)m.version);
        for (uint32_t i = 0; i < m.wants.path_count; i++) printf(" %u:%s", m.wants.path[i].rights, m.wants.path[i].path);
        return puts(""), 0;
    }
    return 3;
}
