/* Programs from the disk (signed, or unsigned after an explicit command), console commands and boot modes. */
#include "perm.h"
#include "blk.h"
#include "file.h"
#include "fs.h"

/* The build puts the trusted public key here: 64 hexadecimal digits, or nothing. */
#ifndef PERM_TRUSTED_KEY
#define PERM_TRUSTED_KEY ""
#endif
_Static_assert(sizeof PERM_TRUSTED_KEY == 1 || sizeof PERM_TRUSTED_KEY == 65, "PERM_TRUSTED_KEY must be 64 hexadecimal digits");

static const uint8_t *trusted_key(void) {   /* NULL: trust nobody */
    static const char text[] = PERM_TRUSTED_KEY;
    static uint8_t key[32];
    if (sizeof text != 65) return NULL;
    for (int i = 0; i < 64; i++) {
        char c = text[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return NULL;
        key[i / 2] = (uint8_t)(i % 2 ? key[i / 2] | v : v << 4);
    }
    return key;
}
static const char *const verdicts[] = {
    "signed by the trusted key", "not signed", "its signature footer is damaged", "signed with a key that this kernel does not trust",
    "the signature is wrong: the file was changed or forged" };

int perm_check_program_named(const uint8_t *image, size_t size, struct perm_manifest *out) {
    enum perm_verdict v = perm_verify(image, size, trusted_key(), out);
    if (v == PERM_SIGNED) return 0;
    if (v == PERM_UNSIGNED) { out->wants = *perm_minimal(); return E_NOSIG; }
    struct process *p = current_process();
    perm_audit(AUDIT_SIGNATURE, p ? process_tree(p) : 0, p ? process_pid(p) : 0, "refused: %s", verdicts[v]);
    return E_BADSIG;
}
int perm_check_program(const uint8_t *image, size_t size, struct perm_set *granted) {
    struct perm_manifest m;
    int rc = perm_check_program_named(image, size, &m);
    *granted = m.wants;
    return rc;
}

/* The whole file in kernel memory, so that what is checked is also what runs. */
struct image { uint8_t *data; size_t size, pages; };
static void free_image(struct image *f) {
    for (size_t i = 0; i < f->pages; i++) pmm_free(V2P((uintptr_t)f->data) + i * PAGE_SIZE);
}
static int read_image(const char *path, struct image *f) {
    struct file_stat s;
    void *h;
    int64_t rc = file_open(path, OPEN_READ, &h), n = 0;
    if (rc) return (int)rc;
    storage_lock(true);
    rc = fs_stat(path, &s);
    storage_unlock();
    *f = (struct image){ .size = s.size, .pages = (s.size + PAGE_SIZE - 1) / PAGE_SIZE };
    uint64_t pa = !rc && f->pages ? pmm_alloc_contig(f->pages) : 0;
    if (!rc && !pa) rc = f->pages ? E_NOMEM : E_BADELF;
    if (!rc) {
        f->data = (uint8_t *)P2V(pa);
        size_t have = 0;
        while (have < f->size && (n = file_ops.read(h, (char *)f->data + have, f->size - have < HANDLE_IO_MAX ? f->size - have : HANDLE_IO_MAX)) > 0) have += (size_t)n;
        if (have < f->size) { rc = n < 0 ? n : E_IO; free_image(f); }
    }
    file_ops.release(h);
    return (int)rc;
}
static const char *last_part(const char *path) {
    const char *name = path;
    for (; *path; path++) if (*path == '/') name = path + 1;
    return name;
}
int perm_run_file(const char *path, const char *arg, bool unsigned_too) {
    struct image f;
    struct perm_manifest m;
    int rc = read_image(path, &f);
    if (rc) return rc;
    rc = perm_check_program_named(f.data, f.size, &m);
    if (rc == E_NOSIG && unsigned_too) rc = 0;
    if (!rc) rc = proc_spawn_image(m.name[0] ? m.name : last_part(path), f.data, f.size, arg, 0, ~0UL, ~0UL, &m.wants);
    free_image(&f);
    return rc;
}

/* ---- console ---- */
static char *next_word(char *s) {           /* ends the first word; the rest */
    while (*s && *s != ' ') s++;
    if (*s) *s++ = '\0';
    while (*s == ' ') s++;
    return s;
}
static void explain(const char *path, int rc) {
    kprintf("%s: %s\n", path,
            rc == E_NOSIG ? "not signed. 'run-unsigned' starts it with the console and nothing else"
            : rc == E_BADSIG ? "REFUSED: its signature is wrong, or its key is not trusted ('perms FILE' says more)"
            : rc == E_BADELF ? "not a program for this system" : rc == E_NOENT ? "not found"
            : rc == E_INVAL ? "bad path" : rc == E_IO ? "cannot be read" : "cannot be started");
}
static void run_file(char *path, bool unsigned_too) {
    char *arg = next_word(path);
    int pid = perm_run_file(path, arg, unsigned_too);
    if (pid < 0) { explain(path, pid); return; }
    proc_foreground((uint64_t)pid);
    while (!proc_finished((uint64_t)pid)) thread_sleep(1);
    proc_foreground(0);
    int status = proc_wait((uint64_t)pid, 0);
    if (status == STATUS_FAULT) kprintf("Stopped by a fault. The kernel is still running.\n");
    else if (status == STATUS_KILLED) kprintf("Killed.\n");
    else kprintf("Finished with status %d.\n", status);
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
                "runfile FILE [ARGUMENT]       run a signed program from the disk\n"
                "run-unsigned FILE [ARGUMENT]  run an unsigned one, console only\n"
                "perms PROGRAM or perms /FILE  what a program may do\naudit [verify | find HASH]    security events\n",
                perm_random_strong() ? "strong" : "WEAK, do not make keys with them");
    } else if (*what == '/') {
        struct image f;
        struct perm_manifest m;
        int rc = read_image(what, &f);
        if (rc) { explain(what, rc); return; }
        enum perm_verdict v = perm_verify(f.data, f.size, key, &m);
        free_image(&f);
        kprintf("%s: %s\n", what, verdicts[v]);
        if (v == PERM_SIGNED) { kprintf("  name %s, version %lu\n", m.name, m.version); show_limits(&m.wants); }
        if (v == PERM_UNSIGNED) show_limits(perm_minimal());
    } else {
        struct perm_set s;
        perm_builtin(what, &s);
        kprintf("%s, as a built-in program:\n", what);
        show_limits(&s);
    }
}
void perm_help(void) {
    kprintf("perms     permissions and signed programs; also: runfile, run-unsigned, audit\n");
}
bool perm_command(char *line) {
    static const char *const names[] = {"runfile", "run-unsigned", "perms", "audit"};
    int which = -1;
    for (int i = 0; i < 4; i++) {
        size_t n = 0;
        while (names[i][n] && names[i][n] == line[n]) n++;
        if (!names[i][n] && (!line[n] || line[n] == ' ')) which = i;
    }
    if (which < 0) return false;
    char *arg = next_word(line);
    if (which <= 1 && !*arg) kprintf("Which file?\n");
    else if (which <= 1) run_file(arg, which == 1);
    else if (which == 2) show_perms(arg);
    else perm_audit_command(arg);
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
