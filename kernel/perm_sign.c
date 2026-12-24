/* Signed programs: the footer and its checks. Pure code, also built by tests/fuzz_perm.c.
 *
 * FILE = PROGRAM (a complete ELF file), then exactly 512 bytes, all numbers little-endian:
 *     0  "SEOSIGN1"
 *     8  footer version, 1 (4 bytes)      12  footer size, 512 (4)      16  program size (8)
 *    24  permission bits (4)              28  number of paths, 0-4 (4)
 *    32  open files (4)                   36  disk space in KiB (4)
 *    40  name, 1-31 characters, zero-filled (32)
 *    72  program version (8)              80  first 8 bytes of SHA-256(public key)
 *    88  zeros (8)
 *    96  4 paths of 72 bytes: path, zero-filled (64), rights (4), zeros (4); unused ones are zero
 *   384  zeros (64)
 *   448  Ed25519 signature (64) of "SE OpenOS signed program v1" + zeros to 32 bytes, then
 *        SHA-256(everything in the file before the signature)
 * There is one valid way to write each manifest; anything else is refused. */
#include "perm.h"
#include "perm_crypto.h"
#include "fs.h"

#define PATHS_AT     96u
#define PATH_SIZE    72u
#define SIGNATURE_AT 448u
_Static_assert(PATHS_AT + PERM_PATHS * PATH_SIZE + 64 == SIGNATURE_AT && SIGNATURE_AT + 64 == PERM_FOOTER_SIZE, "footer layout");
static const char magic[9] = "SEOSIGN1";
static const char label[32] = "SE OpenOS signed program v1";

static uint64_t get(const uint8_t *p, int n) {
    uint64_t v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}
static bool same(const uint8_t *a, const void *b, size_t n) {
    const uint8_t *q = b;
    for (size_t i = 0; i < n; i++) if (a[i] != q[i]) return false;
    return true;
}
static bool zeros(const uint8_t *p, size_t n) {
    while (n--) if (*p++) return false;
    return true;
}
/* Text of 1 to size - 1 printable characters, then only zeros. */
static bool text(char *out, const uint8_t *p, size_t size) {
    size_t n = 0;
    while (n < size && p[n] >= 33 && p[n] < 127) n++;
    if (!n || n == size || !zeros(p + n, size - n)) return false;
    memcpy(out, p, size);
    return true;
}
static bool parse(const uint8_t *f, uint64_t program, struct perm_manifest *m) {
    struct perm_set *w = &m->wants;
    if (get(f + 8, 4) != 1 || get(f + 12, 4) != PERM_FOOTER_SIZE || get(f + 16, 8) != program || !program) return false;
    w->bits = (uint32_t)get(f + 24, 4);
    w->path_count = (uint32_t)get(f + 28, 4);
    w->open_files = (uint32_t)get(f + 32, 4);
    w->disk_kib = (uint32_t)get(f + 36, 4);
    m->version = get(f + 72, 8);
    if ((w->bits & ~PERM_ALL) || w->path_count > PERM_PATHS || !text(m->name, f + 40, sizeof m->name)) return false;
    if (!zeros(f + 88, 8) || !zeros(f + SIGNATURE_AT - 64, 64)) return false;
    for (uint32_t i = 0; i < PERM_PATHS; i++) {
        const uint8_t *p = f + PATHS_AT + i * PATH_SIZE;
        if (i >= w->path_count) { if (!zeros(p, PATH_SIZE)) return false; continue; }
        uint32_t rights = (uint32_t)get(p + PERM_PATH_MAX, 4);
        if (!text(w->path[i].path, p, PERM_PATH_MAX) || !fs_path_ok(w->path[i].path) || !zeros(p + PERM_PATH_MAX + 4, 4)) return false;
        if (!rights || (rights & ~PERM_FILES) || (rights & ~w->bits)) return false;     /* a path right needs its permission */
        w->path[i].rights = rights;
    }
    return true;
}
enum perm_verdict perm_verify(const uint8_t *file, size_t size, const uint8_t *key, struct perm_manifest *out) {
    memset(out, 0, sizeof *out);
    if (size < PERM_FOOTER_SIZE) return PERM_UNSIGNED;
    const uint8_t *footer = file + size - PERM_FOOTER_SIZE;
    if (!same(footer, magic, 8)) return PERM_UNSIGNED;
    struct perm_manifest m;
    memset(&m, 0, sizeof m);
    if (!parse(footer, size - PERM_FOOTER_SIZE, &m)) return PERM_BAD_FOOTER;
    uint8_t digest[32], message[sizeof label + 32];
    if (!key) return PERM_UNKNOWN_KEY;
    perm_sha256(key, 32, digest);
    if (!same(footer + 80, digest, 8)) return PERM_UNKNOWN_KEY;
    memcpy(message, label, sizeof label);
    perm_sha256(file, size - 64, message + sizeof label);
    if (!perm_ed25519_verify(footer + SIGNATURE_AT, message, sizeof message, key)) return PERM_BAD_SIGNATURE;
    *out = m;
    return PERM_SIGNED;
}
