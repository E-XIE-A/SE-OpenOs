/* Which programs from the disk may run (made by this build, signed, or unsigned after an explicit
 * command), the console commands about it, and boot modes for tests. */
#include "perm.h"
#include "app.h"
#include "blk.h"

/* The build puts the trusted public key here: 64 hexadecimal digits, or nothing. */
#ifndef PERM_TRUSTED_KEY
#define PERM_TRUSTED_KEY ""
#endif
_Static_assert(sizeof PERM_TRUSTED_KEY == 1 || sizeof PERM_TRUSTED_KEY == 65, "PERM_TRUSTED_KEY must be 64 hexadecimal digits");

/* release-build.py looks for this text in kernel.elf, because a release must not trust anybody's key. */
#define KEY_LABEL "trusted key: ["
__attribute__((used)) static const char key_text[] = KEY_LABEL PERM_TRUSTED_KEY "]";
static const uint8_t *trusted_key(void) {   /* NULL: trust nobody */
    static uint8_t key[32];
    const char *text = key_text + sizeof KEY_LABEL - 1;
    if (sizeof PERM_TRUSTED_KEY != 65) return NULL;
    for (int i = 0; i < 64; i++) {
        char c = text[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return NULL;
        key[i / 2] = (uint8_t)(i % 2 ? key[i / 2] | v : v << 4);
    }
    return key;
}
static const char *const verdicts[] = {
    "signed by the trusted key", "not from this build, and not signed", "its signature footer is damaged", "signed with a key that this kernel does not trust",
    "the signature is wrong: the file was changed or forged" };

static uint64_t tree_now(void) { struct process *p = current_process(); return p ? process_tree(p) : 0; }
static uint64_t pid_now(void) { struct process *p = current_process(); return p ? process_pid(p) : 0; }
int perm_check_program(const uint8_t *image, size_t size, const char *file_name, struct perm_manifest *out) {
    if (perm_known(image, size, file_name, out)) return 0;
    enum perm_verdict v = perm_verify(image, size, trusted_key(), out);
    if (v == PERM_SIGNED) return 0;
    for (size_t i = 0; i < sizeof out->name - 1 && file_name[i]; i++) out->name[i] = file_name[i];
    if (v == PERM_UNSIGNED) { out->wants = *perm_minimal(); return E_NOSIG; }
    perm_audit(AUDIT_SIGNATURE, tree_now(), pid_now(), "refused: %s: %s", out->name, verdicts[v]);
    return E_BADSIG;
}
void perm_audit_refused(const char *name) {
    perm_audit(AUDIT_SIGNATURE, tree_now(), pid_now(), "refused: %s: not from this build", name);
}
void perm_audit_start(const char *name, int pid, const struct perm_set *set) {
    perm_audit(AUDIT_START, tree_now(), pid_now(), "from disk: %s, pid %d, permissions 0x%lx", name, pid, (unsigned long)set->bits);
}

/* ---- console ---- */
static char *next_word(char *s) {           /* ends the first word; the rest */
    while (*s && *s != ' ') s++;
    if (*s) *s++ = '\0';
    while (*s == ' ') s++;
    return s;
}
static void show_limits(const struct perm_set *s) {
    kprintf("  permissions:");
    perm_print(s);
    kprintf("  open files: %u, disk space: ", s->open_files);
    if (s->disk_kib == PERM_UNLIMITED) kprintf("no limit\n"); else kprintf("%u KiB\n", s->disk_kib);
}
static void show_perms(const char *what) {
    const uint8_t *key = trusted_key();
    if (!*what) {
        if (key) { kprintf("Trusted key: "); for (int i = 0; i < 32; i++) kprintf("%02x", key[i]); kprintf("\n"); }
        else kprintf("No trusted key was built in: no signed program can run.\n");
        kprintf("Random numbers: %s\n"
                "run-unsigned FILE [ARGUMENT]  run a program that is not from this build, console only\n"
                "perms PROGRAM or perms /FILE  what a program may do\naudit [verify | find HASH]    security events\n",
                perm_random_strong() ? "strong" : "WEAK, do not make keys with them");
    } else if (*what == '/') {
        struct app_image f;
        struct perm_manifest m;
        int rc = app_image_read(what, &f);
        if (rc) { kprintf("%s: cannot be read as a program (error %d)\n", what, rc); return; }
        bool known = perm_known(f.data, f.size, app_base_name(what), &m);
        enum perm_verdict v = known ? PERM_SIGNED : perm_verify(f.data, f.size, key, &m);
        app_image_free(&f);
        kprintf("%s: %s\n", what, known ? "part of this build" : verdicts[v]);
        if (v == PERM_SIGNED && !known) kprintf("  name %s, version %lu\n", m.name, m.version);
        if (v == PERM_SIGNED) show_limits(&m.wants);
        if (v == PERM_UNSIGNED) show_limits(perm_minimal());
    } else {
        struct perm_set s;
        if (!perm_builtin(what, &s)) { kprintf("%s: not a program of this system\n", what); return; }
        kprintf("%s:\n", what);
        show_limits(&s);
    }
}
void perm_help(void) {
    kprintf("perms     permissions of programs; also: run-unsigned, audit\n");
}
bool perm_command(char *line) {
    char *arg = next_word(line);
    if (streq(line, "perms")) show_perms(arg);
    else if (streq(line, "audit")) perm_audit_command(arg);
    else {
        if (arg != line && *arg) arg[-1] = ' ';     /* put it back for whoever looks next */
        return false;
    }
    return true;
}

/* ---- boot modes for tests ---- */
void __stack_chk_fail(void) { panic("a stack buffer was overrun in thread '%s'", sched_current_name()); }
__attribute__((noinline)) static void overrun(volatile size_t *n) {
    volatile char buffer[16];
    for (size_t i = 0; i < *n; i++) buffer[i] = 'x';
}
/* test=audit-cut-N writes the audit log and switches the machine off after N sectors.
 * test=audit-late-N counts them from the moment when both files are full and the older one is
 * about to go. Whatever the moment, the next start (test=audit-check) must find a good log, not
 * a false alarm. */
static void audit_work(int64_t cut, bool late) {
    uint64_t start = blk_written, number;
    uint8_t hash[32];
    if (!late) blk_stop_after = cut;
    for (int i = 0; i < 2 * (int)AUDIT_FILE_RECORDS + 60; i++) {
        perm_audit(AUDIT_USE, 1, 1, "work %d", i);
        if (i % 8 == 7) perm_audit_tree_ended(1);       /* no limit for this test */
        if (i < 12 || i % 40 == 39) perm_audit_flush();
        perm_audit_head(&number, hash);
        if (!late || number != 2 * AUDIT_FILE_RECORDS) continue;
        perm_audit_flush();
        start = blk_written;
        blk_stop_after = cut;
    }
    perm_audit_flush();
    kprintf("AUDIT-WORK: done, %lu sectors\n", blk_written - start);
}
static int failures;
static void report(bool ok, const char *name) {
    kprintf("%s: %s\n", ok ? "PASS" : "FAIL", name);
    failures += !ok;
}
bool perm_boot_test(const char *mode) {
    static const char *const cuts[] = { "test=audit-cut-", "test=audit-late-" };
    if (streq(mode, "test=smash")) {
        volatile size_t size = 48;
        overrun(&size);
        return true;
    }
    if (streq(mode, "test=perm")) {        /* only the tests in selftest_perm.c: seconds in place of a minute */
        selftest_perm(report);
        perm_audit_flush();
        kprintf("PERM-TEST: %s\n", failures ? "failed" : "passed");
        return true;
    }
    if (streq(mode, "test=audit-check")) {
        uint64_t records, bad;
        kprintf("AUDIT-CHECK: state %d, ", perm_audit_verify_disk(&records, &bad));
        kprintf("%lu records\n", records);
        return true;
    }
    for (int late = 0; late < 2; late++) {
        size_t i = 0;
        int64_t n = 0;
        while (cuts[late][i] && mode[i] == cuts[late][i]) i++;
        if (cuts[late][i] || !mode[i]) continue;
        for (; mode[i]; i++) {
            if (mode[i] < '0' || mode[i] > '9' || n > 100000000) return false;
            n = n * 10 + (mode[i] - '0');
        }
        audit_work(n, late);
        return true;
    }
    return false;
}
