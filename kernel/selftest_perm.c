/* Self-tests for permissions, signatures, the audit log, random numbers and quotas. */
#include "perm.h"
#include "perm_crypto.h"
#include "app.h"
#include "blk.h"
#include "file.h"
#include "fs.h"

static void (*check)(bool ok, const char *name);

/* ---- published test vectors ---- */
static int digit(char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; }
static size_t bytes(uint8_t *out, const char *hex) {
    size_t n = 0;
    for (; hex[2 * n]; n++) out[n] = (uint8_t)(digit(hex[2 * n]) << 4 | digit(hex[2 * n + 1]));
    return n;
}
static bool is(const uint8_t *got, const char *hex) {
    uint8_t want[64];
    size_t n = bytes(want, hex);
    for (size_t i = 0; i < n; i++) if (got[i] != want[i]) return false;
    return true;
}
static size_t length(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static void test_hashes(void) {
    static const struct { const char *text, *sha256, *sha512; } v[] = {     /* NIST FIPS 180 examples */
        { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e" },
        { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "" },
        { "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu", "",
          "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909" },
    };
    uint8_t a[32], b[64], block[1000];
    bool ok = true;
    for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
        perm_sha256(v[i].text, length(v[i].text), a);
        perm_sha512(v[i].text, length(v[i].text), b);
        ok = ok && is(a, v[i].sha256) && is(b, v[i].sha512);
    }
    struct perm_sha256 c;
    struct perm_sha512 d;
    memset(block, 'a', sizeof block);
    perm_sha256_init(&c);
    perm_sha512_init(&d);
    for (int i = 0; i < 1000; i++) { perm_sha256_add(&c, block, i % 2 ? 999 : 1); perm_sha256_add(&c, block, i % 2 ? 1 : 999); perm_sha512_add(&d, block, sizeof block); }
    perm_sha256_end(&c, a);
    perm_sha512_end(&d, b);
    check(ok && is(a, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") &&
          is(b, "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973ebde0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b"),
          "crypto: SHA-256 and SHA-512 match the NIST examples");
}
static void test_signature_vectors(void) {
    static const struct { const char *key, *message, *signature; } v[] = {      /* RFC 8032, 7.1, tests 1 to 3 */
        { "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
          "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
        { "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
          "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" },
        { "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
          "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a" },
    };
    uint8_t key[32], message[4], s[64];
    bool ok = true, refused = true;
    for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
        size_t n = bytes(message, v[i].message);
        bytes(key, v[i].key);
        bytes(s, v[i].signature);
        ok = ok && perm_ed25519_verify(s, message, n, key);
        for (int bit = 0; bit < 512; bit += 37) {       /* a different one each time round */
            int at = (bit + (int)i * 11) % 512;
            s[at / 8] ^= (uint8_t)(1 << at % 8);
            refused = refused && !perm_ed25519_verify(s, message, n, key);
            s[at / 8] ^= (uint8_t)(1 << at % 8);
        }
        key[i * 7] ^= 4;
        refused = refused && !perm_ed25519_verify(s, message, n, key);
        key[i * 7] ^= 4;
        message[0] ^= 1;
        refused = refused && !perm_ed25519_verify(s, message, n ? n : 1, key);
    }
    check(ok, "crypto: Ed25519 accepts the RFC 8032 signatures");
    check(refused, "crypto: Ed25519 refuses every changed signature, key and message");
    /* S + group order is the same number modulo the order, but not a valid signature. */
    static const uint8_t order[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14, [31] = 0x10 };
    unsigned carry = 0;
    for (int i = 0; i < 32; i++) { carry += s[32 + i] + order[i]; s[32 + i] = (uint8_t)carry; carry >>= 8; }
    bytes(message, "af82");
    refused = !perm_ed25519_verify(s, message, 2, key);
    /* With the neutral point as the key, R = neutral and S = 0 would sign every message. */
    memset(key, 0, sizeof key);
    memset(s, 0, sizeof s);
    key[0] = s[0] = 1;
    refused = refused && !perm_ed25519_verify(s, "x", 1, key);
    key[31] = 0x80;                                     /* the same point with "negative zero" */
    refused = refused && !perm_ed25519_verify(s, "x", 1, key);
    memset(key, 0xff, sizeof key);                      /* y = p + 1, the neutral point written wrongly */
    key[0] = 0xee;
    key[31] = 0x7f;
    refused = refused && !perm_ed25519_verify(s, "x", 1, key);
    check(refused, "crypto: Ed25519 refuses second forms of numbers and weak keys");
}
static void test_random(void) {
    uint8_t key[32], nonce[12], out[64], a[600], b[600];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    bytes(nonce, "000000090000004a00000000");
    perm_chacha20_block(key, 1, nonce, out);            /* RFC 8439, 2.3.2 */
    check(is(out, "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4ed2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e"),
          "crypto: ChaCha20 matches RFC 8439");
    perm_random(a, sizeof a);
    perm_random(b, sizeof b);
    int equal = 0, repeats = 0;
    for (int i = 0; i < 600; i++) { equal += a[i] == b[i]; repeats += i >= 64 && a[i] == a[i - 64]; }
    check(equal < 20 && repeats < 20 && perm_random64() != perm_random64() && perm_random_key_changes(), "random: numbers do not repeat");
    check(__stack_chk_guard != 0x5e0be25ec0de0000UL && !(__stack_chk_guard & 0xff), "random: the stack guard was replaced at start-up");
}

/* ---- sets ---- */
static bool may(const char *directory, const char *path) {
    struct perm_set s = { .bits = PERM_FILES_READ, .path_count = 1 };
    for (size_t i = 0; directory[i]; i++) s.path[0].path[i] = directory[i];
    s.path[0].rights = PERM_FILES_READ;
    return perm_allows(&s, path, PERM_FILES_READ);
}
/* Small random sets and paths over few names, so that they often overlap. */
static uint64_t dice;
static uint32_t roll(uint32_t n) { dice ^= dice << 13; dice ^= dice >> 7; dice ^= dice << 17; return (uint32_t)(dice >> 20) % n; }
static void random_path(char *out) {
    int depth = (int)roll(4), n = 0;
    for (int i = 0; i < depth; i++) {
        out[n++] = '/';
        out[n++] = (char)('a' + roll(2));
        if (!roll(3)) out[n++] = 'b';
    }
    if (!n) out[n++] = '/';
    out[n] = '\0';
}
static void random_set(struct perm_set *s) {
    memset(s, 0, sizeof *s);
    s->bits = roll(PERM_ALL + 1) | (roll(4) ? PERM_FILES : 0);
    s->open_files = roll(9);
    s->disk_kib = roll(3) ? roll(1000) : PERM_UNLIMITED;
    s->path_count = roll(PERM_PATHS + 1);
    for (uint32_t i = 0; i < s->path_count; i++) { random_path(s->path[i].path); s->path[i].rights = 1 + roll(3); }
}
static void test_sets(void) {
    check(may("/", "/") && may("/", "/a/b") && may("/a", "/a") && may("/a", "/a/b") && may("/a/b", "/a/b/c") && may("/a.b", "/a.b/..x") &&
          !may("/a", "/ab") && !may("/a", "/") && !may("/a/b", "/a") && !may("/a/b", "/a/bc") && !may("/a", "/A") && !may("/a", "/b/a") &&
          !may("/a", "/a/../b") && !may("/a", "/a/") && !may("/a", "//a") && !may("/a", "a") && !may("/a", ""), "permissions: directories cover exactly what is inside them");
    static struct perm_set a, b, c;
    char path[32];
    bool smaller = true, complete = true;
    dice = 88172645463325252UL;
    for (int i = 0; i < 20000; i++) {
        random_set(&a);
        random_set(&b);
        c = a;
        perm_intersect(&c, &b);
        smaller = smaller && !(c.bits & ~(a.bits & b.bits)) && c.open_files <= a.open_files && c.open_files <= b.open_files &&
                  c.disk_kib <= a.disk_kib && c.disk_kib <= b.disk_kib && c.path_count <= PERM_PATHS;
        for (int k = 0; k < 8; k++) {
            uint32_t rights = 1 + roll(2);
            random_path(path);
            bool both = perm_allows(&a, path, rights) && perm_allows(&b, path, rights), now = perm_allows(&c, path, rights);
            smaller = smaller && (!now || both);
            complete = complete && (now || !both || c.path_count == PERM_PATHS);    /* a full list may allow less */
        }
    }
    memcpy(&a, perm_full(), sizeof a);
    memcpy(&b, perm_full(), sizeof b);
    b.bits &= ~PERM_SYSTEM;
    bool kept = true;
    static const char *const places[] = { "/bin", "/bin/ls", "/apps", "/apps/clock", "/apps/a/b" };
    for (unsigned i = 0; i < sizeof places / sizeof *places; i++)
        kept = kept && perm_allows(&a, places[i], PERM_FILES) && perm_allows(&b, places[i], PERM_FILES_READ) && !perm_allows(&b, places[i], PERM_FILES_WRITE);
    check(kept && perm_allows(&b, "/bins", PERM_FILES_WRITE) && perm_allows(&b, "/home/bin", PERM_FILES_WRITE), "permissions: only a system-level right can change /bin and /apps");
    check(smaller, "permissions: a combined set never allows more than either one (20,000 random pairs)");
    check(complete, "permissions: a combined set allows everything that both allow");
    check(perm_check(PERM_NETWORK | PERM_SCREEN) && perm_check_path("/x", PERM_FILES), "permissions: the kernel's own threads are not limited");
    bool listed = true;
    for (uint64_t nr = 0; nr < SYS_COUNT; nr++) listed = listed && !perm_syscall(nr);
    check(listed && perm_minimal()->bits == PERM_CONSOLE && !perm_minimal()->path_count, "permissions: every system call has a rule, and the default is small");
}

/* ---- programs ---- */
static int finish(int pid) {
    if (pid < 0) return pid;
    for (int i = 0; i < 3000 && !proc_finished((uint64_t)pid); i++) thread_sleep(1);
    bool ended = proc_finished((uint64_t)pid);
    if (!ended) proc_kill((uint64_t)pid, 0);
    int status = proc_wait((uint64_t)pid, 0);
    return ended ? status : -100;
}
static int run(const char *arg, const struct perm_set *limit) { return finish(proc_spawn_limited("permtest", arg, limit)); }
static void expect(const char *arg, const struct perm_set *limit, const char *name) {
    int status = run(arg, limit);
    if (status) kprintf("      status %d\n", status);
    check(!status, name);
}
static uint64_t head_number(void) { uint64_t n; uint8_t h[32]; perm_audit_head(&n, h); return n; }
static bool has(const char *text, const char *part) {
    for (; *text; text++) {
        size_t i = 0;
        while (part[i] && text[i] == part[i]) i++;
        if (!part[i]) return true;
    }
    return false;
}
static int count_since(uint64_t from, uint32_t event, const char *part) {
    struct perm_record r;
    int n = 0;
    for (uint64_t i = from + 1; i <= head_number(); i++) n += perm_audit_get(i, &r) && r.event == event && has(r.text, part);
    return n;
}
static void test_programs(void) {
    size_t before = pmm_free_count();
    static const struct perm_set none, no_inspect = { .bits = PERM_SCREEN | PERM_NETWORK };
    expect("nothing", &none, "permissions: with none, every protected system call is refused");
    expect("no-inspect", &no_inspect, "permissions: windows and the network do not show what other programs do");
    expect("minimal", perm_minimal(), "permissions: the minimal set is the console and nothing else");
    expect("drop", perm_full(), "permissions: giving some up is final, for a program and its children");
    int place[2][9], others[2] = { 0, 0 };
    for (int kind = 0; kind < 2; kind++) for (int i = 0; i < 9; i++) {
        place[kind][i] = run(kind ? "heap-place" : "stack-place", NULL);
        others[kind] += place[kind][i] >= 0 && place[kind][i] != place[kind][0];
    }
    bool moved = others[0] >= 6 && others[1] >= 6;
    for (int kind = 0; !moved && kind < 2; kind++) for (int i = 0; i < 9; i++) kprintf("%s%d%s", i ? " " : "      ", place[kind][i], i == 8 ? "\n" : "");
    check(moved, "random: every start has another place for the stack and the heap");
    expect("random", &none, "random: programs get random numbers, and bad requests are refused");
    expect(perm_random_strong() ? "random-strong" : "random-weak", &none, "random: strong numbers are promised only with an entropy device");
    check(run("smash", NULL) == STATUS_FAULT, "random: a program that overruns a stack buffer is stopped");
    check(pmm_free_count() == before, "permissions: nothing is left behind");
}

/* ---- program files: the parts that need no key and no disk ---- */
static void test_program_files(void) {
    static uint8_t file[PERM_FOOTER_SIZE + 64];
    struct perm_manifest m, n;
    uint64_t from = head_number();
    memset(file, 7, sizeof file);
    bool ok = perm_check_program(file, sizeof file, "ls", &m) == E_NOSIG && m.wants.bits == PERM_CONSOLE && !m.wants.path_count && !m.known && streq(m.name, "ls");
    ok = ok && perm_check_program(file, 0, "x", &m) == E_NOSIG && perm_check_program(file, 511, "x", &m) == E_NOSIG;
    check(ok, "programs: a file that is not from this build gets the minimal set, whatever its name");
    memcpy(file + 64, "SEOSIGN1", 8);
    ok = perm_check_program(file, sizeof file, "x", &m) == E_BADSIG && !m.wants.bits && perm_verify(file, sizeof file, NULL, &n) == PERM_BAD_FOOTER;
    check(ok && count_since(from, AUDIT_SIGNATURE, "refused: x: its signature") == 1, "programs: a damaged footer is refused and recorded, never treated as unsigned");
    struct perm_set s;
    int count = 0;
    ok = !perm_builtin("nothing", &s) && s.bits == PERM_CONSOLE;
    for (const char *name; (name = proc_program(count)); count++) if (!perm_builtin(name, &s)) { ok = false; kprintf("      no line for %s in perm_programs.h\n", name); }
    check(ok && count > 20, "programs: every program in the kernel has a line in perm_programs.h");
}
/* What the user starts from the launcher does not share its limits. */
static void test_families(void) {
    bool was = app_allowed;
    struct keys k = { 0 };
    struct proc_row row, opened = { 0 };
    app_allowed = true;
    int pid = proc_spawn("launcher", "", 0);
    for (int i = 0; i < 300 && !app_owns_window((uint64_t)pid); i++) thread_sleep(1);
    app_lock();
    static const uint8_t notices[] = { 49, 24, 20, 23, 46, 18, 31, 28 };    /* the keys n o t i c e s Enter */
    for (unsigned i = 0; i < sizeof notices; i++) { app_key(&k, notices[i], 1); app_key(&k, notices[i], 0); }
    app_unlock();
    for (int i = 0; i < 300 && !opened.pid; i++) {
        thread_sleep(1);
        for (int slot = 0; slot < MAX_PROCS; slot++) if (proc_row(slot, &row) && streq(row.name, "notices")) opened = row;
    }
    check(opened.pid && opened.pid != (uint64_t)pid && opened.family == opened.pid, "limits: a program opened from the launcher is a family of its own");
    if (opened.pid) proc_kill(opened.pid, 0);
    if (!proc_finished((uint64_t)pid)) proc_kill((uint64_t)pid, 0);
    proc_wait((uint64_t)pid, 0);
    for (int i = 0; i < 300 && proc_count(); i++) thread_sleep(1);
    app_allowed = was;
}

/* ---- audit ---- */
static void test_audit(void) {
    struct perm_record r, saved;
    uint64_t from = head_number();
    static const struct perm_set none;
    perm_audit(AUDIT_USE, 0, 7, "a\nb %s %d %lu 0x%lx", "text", 5, 18446744073709551615UL, 0xbeefUL);
    bool ok = perm_audit_get(from + 1, &r) && streq(r.text, "a.b text 5 18446744073709551615 0xbeef") && r.pid == 7 && r.event == AUDIT_USE;
    check(ok && perm_audit_verify_memory(), "audit: events are recorded in the chain");
    static const char digits[] = "0123456789012345678901234567890123456789";
    perm_audit(AUDIT_USE, 0, 7, "%s%s%s%s", digits, digits, digits, digits);
    ok = perm_audit_get(from + 2, &r) && r.text[62] == '2' && !r.text[63];
    check(ok && perm_audit_verify_memory(), "audit: text that is too long is cut to fit");
    bool noticed = true;
    for (size_t at = 0; at < sizeof r; at += 5) {
        uint64_t flags = irq_save();
        perm_audit_tamper(from + 1, at, 1);
        noticed = noticed && !perm_audit_verify_memory();
        perm_audit_tamper(from + 1, at, 1);
        irq_restore(flags);
    }
    check(noticed && perm_audit_verify_memory(), "audit: a change to any part of a record is noticed");

    from = head_number();
    run("flood", &none);
    int denied = count_since(from, AUDIT_DENIED, "/flood"), summary = count_since(from, AUDIT_LEFT_OUT, "more events");
    kprintf("      5000 refusals became %d records and %d summaries\n", denied, summary);
    check(denied >= 5 && denied < 60 && summary >= 1, "audit: a flood of refusals is limited and its size is recorded");

    from = head_number();
    int victim = proc_spawn("probe", "sleep-forever", 0);
    proc_kill((uint64_t)victim, 0);
    ok = finish(victim) == STATUS_KILLED && finish(proc_spawn("probe", "null", 0)) == STATUS_FAULT;
    check(ok && count_since(from, AUDIT_KILL, "probe") == 1 && count_since(from, AUDIT_FAULT, "address 0x8") == 1, "audit: kills and faults are recorded");

    /* More than fits: the oldest records go, the rest is still one chain. */
    for (int i = 0; i < 400; i++) { perm_audit(AUDIT_USE, 1000000, 1, "fill %d", i); if (i % 10 == 9) perm_audit_tree_ended(1000000); if (i % 50 == 49) perm_audit_flush(); }
    perm_audit_tree_ended(1000000);
    memset(&saved, 0, sizeof saved);
    uint64_t end = head_number();
    ok = end > 400 && !perm_audit_get(end - AUDIT_RING, &saved) && perm_audit_get(end - AUDIT_RING + 1, &saved) && saved.number == end - AUDIT_RING + 1;
    check(ok && perm_audit_verify_memory(), "audit: old records make way and the chain still holds");
}

/* ---- tests that need a disk ---- */
static bool put_file(const char *path, const void *data, size_t n) {
    void *f;
    if (file_open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE, &f)) return false;
    size_t done = 0;
    while (done < n) {
        int64_t rc = file_ops.write(f, (const char *)data + done, n - done);
        if (rc <= 0) break;
        done += (size_t)rc;
    }
    file_ops.release(f);
    return done == n;
}
static int64_t get_file(const char *path, void *to, size_t max) {
    void *f;
    int64_t n = 0, rc = file_open(path, OPEN_READ, &f);
    if (rc) return rc;
    while ((size_t)n < max && (rc = file_ops.read(f, (char *)to + n, max - (size_t)n)) > 0) n += rc;
    file_ops.release(f);
    return n;
}
static bool flip_byte(const char *path, uint64_t at, uint8_t bits) {    /* in place, as somebody with the disk would */
    uint8_t c;
    uint32_t ino;
    storage_lock(true);
    bool ok = !fs_open(path, OPEN_READ | OPEN_WRITE, &ino);
    if (ok) {
        ok = fs_read(ino, at, &c, 1) == 1;
        c ^= bits;
        ok = ok && fs_write(ino, at, &c, 1) == 1;
        ok = !fs_close(ino) && ok;
    }
    storage_unlock();
    return ok;
}
static int remove_file(const char *path) { storage_lock(true); int rc = fs_remove(path); storage_unlock(); return rc; }
static int make_dir(const char *path) { storage_lock(true); int rc = fs_mkdir(path); storage_unlock(); return rc; }
static struct perm_set files_set(uint32_t open_files, uint32_t disk_kib) {
    return (struct perm_set){ PERM_FILES | PERM_SPAWN | PERM_CONSOLE, open_files, disk_kib, 3,
        { { "/permtest/a", PERM_FILES }, { "/permtest/ro", PERM_FILES_READ }, { "/permtest/drop", PERM_FILES_WRITE } } };
}
static void test_files(void) {
    static const char *const dirs[] = { "/permtest", "/permtest/a", "/permtest/ro", "/permtest/drop", "/permtest/ab" };
    static const char *const files[] = { "/permtest/secret", "/permtest/a/x", "/permtest/ro/r", "/permtest/drop/d", "/permtest/drop/x", "/permtest/ab/x", "/permtest/a.txt" };
    static uint8_t filler[4096];
    bool ok = true;
    for (unsigned i = 0; i < sizeof dirs / sizeof *dirs; i++) { int rc = make_dir(dirs[i]); ok = ok && (!rc || rc == E_EXIST); }
    for (unsigned i = 0; i < sizeof files / sizeof *files; i++) if (i != 4) ok = ok && put_file(files[i], "data", 4);
    check(ok, "permissions: test files are ready");
    struct perm_set set = files_set(6, PERM_UNLIMITED);
    uint64_t from = head_number();
    expect("paths", &set, "permissions: paths outside the allowed directories cannot be reached in any way");
    check(count_since(from, AUDIT_DENIED, "/permtest/secret") > 0, "permissions: refused paths are recorded");
    expect("audit-files", perm_full(), "audit: no program can change the audit files, whatever its permissions");
    expect("file-quota", &set, "limits: open files are counted for the whole program family");

    void *f;
    ok = !file_open("/permtest/a/older", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE, &f);
    for (int i = 0; ok && i < 25 * 8; i++) ok = file_ops.write(f, (char *)filler, 512) == 512;
    if (ok) file_ops.release(f);
    set.disk_kib = 64;
    from = head_number();
    int status = run("disk-quota", &set);
    if (status) kprintf("      status %d\n", status);
    check(ok && !status, "limits: one program family can only make the disk so much fuller");
    check(count_since(from, AUDIT_QUOTA, "disk space") > 0, "limits: reaching one is recorded");
    storage_lock(true);
    struct dirent d;
    while (fs_list("/permtest/a", 0, &d) == 1) {        /* also what a failed test left */
        char path[64] = "/permtest/a/";
        for (size_t i = 0; d.name[i]; i++) path[12 + i] = d.name[i];
        if (fs_remove(path)) break;
    }
    for (unsigned i = 0; i < sizeof files / sizeof *files; i++) fs_remove(files[i]);
    ok = true;
    for (unsigned i = sizeof dirs / sizeof *dirs; i--;) ok = !fs_remove(dirs[i]) && ok;
    storage_unlock();
    check(ok && !files_open(), "permissions: the test files are gone again");
}
static enum perm_audit_state disk_state(void) { uint64_t a, b; return perm_audit_verify_disk(&a, &b); }
static void test_audit_files(void) {
    /* The writer must stay away while the files are changed behind its back. */
    static uint8_t now[(AUDIT_FILE_RECORDS + 1) * 128], head[128], old_head[128];
    perm_audit(AUDIT_USE, 0, 0, "first");
    check(!perm_audit_flush() && disk_state() == AUDIT_OK, "audit: the files hold the same chain as the memory");
    perm_audit_pause(true);
    int64_t n = get_file("/audit/log", now, sizeof now), old_n = n;
    bool noticed = n >= 256 && get_file("/audit/head", old_head, 128) == 128;
    memcpy(head, old_head, 128);
    for (int64_t at = 0; noticed && at < n; at += n / 24 | 1) {
        noticed = flip_byte("/audit/log", (uint64_t)at, 0x10) && disk_state() == AUDIT_BROKEN;
        noticed = flip_byte("/audit/log", (uint64_t)at, 0x10) && noticed;
        if (!noticed) kprintf("      byte %lu\n", (uint64_t)at);
    }
    check(noticed, "audit: a changed byte anywhere in the file is noticed");
    bool shorter = put_file("/audit/log", now, (size_t)n - 128) && disk_state() == AUDIT_SHORTENED;
    shorter = shorter && put_file("/audit/log", now, (size_t)n - 100) && disk_state() == AUDIT_BROKEN;
    put_file("/audit/log", now, (size_t)n);
    check(shorter && disk_state() == AUDIT_OK, "audit: missing records at the end are noticed");
    remove_file("/audit/head");
    noticed = disk_state() == AUDIT_BROKEN;
    put_file("/audit/head", head, 128);
    check(noticed && disk_state() == AUDIT_OK, "audit: a missing head file is noticed");
    perm_audit_pause(false);

    /* Bring back an older, complete and valid copy of everything. */
    perm_audit(AUDIT_USE, 0, 0, "second");
    bool ok = !perm_audit_flush() && disk_state() == AUDIT_OK;
    perm_audit_pause(true);
    n = get_file("/audit/log", now, sizeof now);
    get_file("/audit/head", head, 128);
    if (n > old_n) {                        /* not when the log was just started again */
        ok = ok && put_file("/audit/log", now, (size_t)old_n) && disk_state() == AUDIT_SHORTENED;
        ok = ok && put_file("/audit/head", old_head, 128) && disk_state() == AUDIT_SHORTENED;
        put_file("/audit/log", now, (size_t)n);
        put_file("/audit/head", head, 128);
    }
    check(ok && disk_state() == AUDIT_OK, "audit: an older copy of the log is noticed");
    perm_audit_pause(false);

    /* Enough to start a new file twice. */
    for (int i = 0; i < 2 * (int)AUDIT_FILE_RECORDS + 40; i++) {
        perm_audit(AUDIT_USE, 1000000, 1, "rotate %d", i);
        if (i % 8 == 7) { perm_audit_tree_ended(1000000); if (i % 40 == 39) ok = !perm_audit_flush() && ok; }
    }
    perm_audit_tree_ended(1000000);
    ok = !perm_audit_flush() && ok;
    uint64_t records, bad;
    enum perm_audit_state state = perm_audit_verify_disk(&records, &bad);
    struct file_stat s1, s2;
    storage_lock(true);
    ok = ok && !fs_stat("/audit/log", &s1) && !fs_stat("/audit/old", &s2) && s2.size == sizeof now && s1.size <= sizeof now;
    storage_unlock();
    check(ok && state == AUDIT_OK && records > AUDIT_FILE_RECORDS && records <= 2 * AUDIT_FILE_RECORDS, "audit: the files stay small and remain one chain");
    remove_file("/audit/old");
    noticed = disk_state() == AUDIT_SHORTENED;
    check(noticed, "audit: a removed older file is noticed");
    /* With the next new file the gap is out of the picture again. */
    for (int i = 0; i < (int)AUDIT_FILE_RECORDS + 8; i++) {
        perm_audit(AUDIT_USE, 1000000, 1, "repair %d", i);
        if (i % 8 == 7) { perm_audit_tree_ended(1000000); if (i % 40 == 39) perm_audit_flush(); }
    }
    perm_audit_tree_ended(1000000);
    perm_audit_flush();
    check(disk_state() == AUDIT_OK && perm_audit_verify_memory(), "audit: the log goes on after that");
}

void selftest_perm(void (*report)(bool ok, const char *name)) {
    check = report;
    test_hashes();
    test_signature_vectors();
    test_random();
    test_sets();
    test_programs();
    test_program_files();
    test_families();
    test_audit();
    if (!storage_ready() || blk_read_only()) { kprintf("SKIP: permission tests for files: no disk to write to\n"); return; }
    struct fs_usage u;
    storage_lock(true);
    fs_usage(&u);
    storage_unlock();
    if (u.free_blocks < 160 || u.free_inodes < 60) { kprintf("SKIP: permission tests for files: the disk is too full\n"); return; }
    test_files();
    test_audit_files();
}
