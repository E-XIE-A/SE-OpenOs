/* Hostile and well-behaved tests for permissions. The argument picks one; the result is 0 or the
 * step that failed. The kernel's test (selftest_perm.c) decides which permissions each one gets. */
#include "openos.h"
#define STEP(n, ok) do { if (!(ok)) return n; } while (0)
#define KERNEL 0xfffffff040200000UL
#define T "/permtest"
#define CREATE (OPEN_WRITE | OPEN_CREATE)
static char buf[IO_MAX];
static struct perm_info info;

static uint32_t own_bits(void) { return sys_perm_get(&info) ? ~0u : info.own.bits; }
static int64_t child(const char *arg) {
    int64_t pid = sys_spawn("permtest", arg);
    return pid < 0 ? pid : sys_wait(pid);
}
static bool readable(const char *path) {
    int64_t h = sys_open(path, OPEN_READ);
    return h >= 0 && sys_read(h, buf, 1) >= 0 && sys_close(h) == 0;
}
static bool make(const char *path) {
    int64_t h = sys_open(path, CREATE);
    return h >= 0 && sys_hwrite(h, "x", 1) == 1 && sys_close(h) == 0;
}

/* No permission at all: every system call, with good and with bad arguments. */
static int nothing(void) {
    struct proc_info pi;
    struct proc_entry pe;
    struct log_entry le;
    struct file_stat s;
    struct dirent d;
    int32_t p[2];
    STEP(1, own_bits() == 0 && info.own.path_count == 0 && info.children.bits == 0);
    STEP(2, sys_write("x", 1) == E_PERM && sys_write((void *)KERNEL, 1) == E_PERM && sys_read(0, buf, 1) == E_PERM);
    STEP(3, sys_spawn("echo", "") == E_PERM && sys_spawn("permtest", "") == E_PERM && sys_spawn((void *)KERNEL, "") == E_PERM);
    STEP(4, sys_procs(0, &pe) == E_PERM && sys_procs(999, &pe) == E_PERM && sys_log_read(0, &le) == E_PERM && sys_foreground(0) == E_PERM);
    STEP(5, sys_open("/", OPEN_READ) == E_PERM && sys_open("/x", CREATE) == E_PERM && sys_open("/x", OPEN_READ | OPEN_WRITE) == E_PERM);
    STEP(6, sys_list("/", 0, &d) == E_PERM && sys_stat("/", &s) == E_PERM && sys_mkdir("/x") == E_PERM);
    STEP(7, sys_remove("/x") == E_PERM && sys_rename("/x", "/y") == E_PERM && sys_list((void *)KERNEL, 0, &d) == E_PERM);
    STEP(8, sys_perm_drop(PERM_ALL, NULL, PERM_DROP_OWN) == 0 && sys_perm_drop(PERM_ALL, "/", PERM_DROP_CHILDREN) == 0 && own_bits() == 0);
    STEP(9, info.own.path_count == 0 && info.children.bits == 0 && sys_spawn("echo", "") == E_PERM);
    /* What every program may do still works. */
    STEP(10, sys_getpid() > 0 && sys_ticks() >= 0 && sys_sleep(1) == 0 && syscall(SYS_YIELD, 0, 0) == 0 && sys_info(&pi) == 0);
    int64_t m = sys_map(1);
    STEP(11, m > 0 && sys_unmap(m, 1) == 0 && sys_kill(1) == E_CHILD && sys_wait(1) == E_CHILD);
    STEP(12, sys_pipe(p) == 0 && sys_hwrite(p[1], "hi", 2) == 2 && sys_read(p[0], buf, 2) == 2 && sys_close(p[0]) == 0 && sys_close(p[1]) == 0);
    STEP(13, sys_random(buf, 8, 0) == 8);
    /* Every number, known or not: nothing gives more permissions, and nothing unexpected is allowed. */
    for (uint64_t nr = 1; nr < SYS_COUNT + 50; nr++) {
        if (nr == SYS_SLEEP || nr == SYS_CLOSE) continue;
        int64_t rc = syscall4(nr, ~0UL, ~0UL, ~0UL, ~0UL);
        STEP(14, nr < SYS_COUNT || rc == E_NOSYS);
        STEP(15, own_bits() == 0);
    }
    /* Windows, other programs' messages and the network: refused before the arguments are looked at. */
    for (uint64_t nr = SYS_APP_OPEN; nr < SYS_APP_STOP; nr++) STEP(16, syscall4(nr, (uintptr_t)buf, (uintptr_t)buf, 0, 0) == E_PERM);
    for (uint64_t nr = SYS_NET_CONNECT; nr <= SYS_NET_LIST; nr++) STEP(17, syscall4(nr, 0x7f000001, 80, 1, 0) == E_PERM);
    STEP(18, syscall(SYS_APP_STOP, 1, 0) == E_PERM && syscall(SYS_APP_STOP, (uint64_t)sys_getpid(), 0) == E_PERM && syscall(SYS_APP_STOP, 1, 1) == E_CHILD);
    return 0;
}
/* Windows and the network, but not the permission to look at other programs. */
static int no_inspect(void) {
    struct net_status s;
    struct net_entry e;
    STEP(1, own_bits() == (PERM_SCREEN | PERM_NETWORK));
    STEP(2, syscall(SYS_APP_NOTES, 0, (uintptr_t)buf) == E_PERM && sys_net_status(&s) == E_PERM && sys_net_list(0, &e) == E_PERM);
    STEP(3, sys_net_listen(0) == E_INVAL && syscall(SYS_APP_TITLE, 1, 0) == E_BADH && syscall(SYS_APP_STOP, 1, 0) == E_PERM);
    return 0;
}
/* Only the console, like an unsigned program from the disk. */
static int minimal(void) {
    struct proc_entry pe;
    STEP(1, own_bits() == PERM_CONSOLE && info.own.path_count == 0 && info.own.open_files == 0 && info.own.disk_kib == 0);
    STEP(2, sys_write("", 0) == 0 && write_all(1, "unsigned: console only\n", 23));
    STEP(3, sys_spawn("echo", "") == E_PERM && sys_procs(0, &pe) == E_PERM && sys_open("/x", OPEN_READ) == E_PERM && !make("/x"));
    return 0;
}
/* Allowed: read and write in T/a, read in T/ro, write in T/drop. */
static int paths(void) {
    static const char *const secret[] = { T "/secret", T "/ab", T "/a.txt", T, "/", T "/rox", T "/new", T "/A/x", "/permtes" };
    static const char *const bad[] = { T "/a/../secret", T "/a/./x", T "/a//x", T "//secret", T "/a/", "permtest/a/x", "", T "/a/x/..", "//" };
    struct file_stat s;
    struct dirent d;
    for (size_t i = 0; i < sizeof secret / sizeof *secret; i++) {
        const char *p = secret[i];
        STEP(1, sys_open(p, OPEN_READ) == E_PERM && sys_open(p, OPEN_WRITE) == E_PERM && sys_open(p, CREATE | OPEN_TRUNCATE | OPEN_APPEND) == E_PERM);
        STEP(2, sys_stat(p, &s) == E_PERM && sys_list(p, 0, &d) == E_PERM && sys_mkdir(p) == E_PERM && sys_remove(p) == E_PERM);
        STEP(3, sys_rename(p, T "/a/got") == E_PERM && sys_rename(T "/a/x", p) == E_PERM);
    }
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        STEP(4, sys_open(bad[i], OPEN_READ) == E_INVAL && sys_open(bad[i], CREATE) == E_INVAL && sys_stat(bad[i], &s) == E_INVAL);
        STEP(5, sys_remove(bad[i]) == E_INVAL && sys_rename(bad[i], T "/a/got") == E_INVAL && sys_rename(T "/a/x", bad[i]) == E_INVAL);
    }
    /* The allowed parts work. */
    STEP(6, readable(T "/a/x") && make(T "/a/y") && sys_rename(T "/a/y", T "/a/z") == 0 && sys_remove(T "/a/z") == 0);
    STEP(7, sys_mkdir(T "/a/d") == 0 && make(T "/a/d/f") && sys_list(T "/a/d", 0, &d) == 1 && sys_remove(T "/a/d/f") == 0 && sys_remove(T "/a/d") == 0);
    STEP(8, readable(T "/ro/r") && sys_stat(T "/ro", &s) == 0 && sys_list(T "/ro", 0, &d) == 1);
    /* Reading does not include changing, in any form. */
    STEP(9, sys_open(T "/ro/r", OPEN_WRITE) == E_PERM && sys_open(T "/ro/r", OPEN_READ | OPEN_WRITE) == E_PERM && sys_open(T "/ro/n", CREATE) == E_PERM);
    STEP(10, sys_remove(T "/ro/r") == E_PERM && sys_rename(T "/ro/r", T "/a/r") == E_PERM && sys_rename(T "/a/x", T "/ro/r") == E_PERM && sys_mkdir(T "/ro/m") == E_PERM);
    /* Writing does not include reading, also not by moving a file to a readable place. */
    STEP(11, make(T "/drop/n") && sys_open(T "/drop/d", OPEN_READ) == E_PERM && sys_open(T "/drop/d", OPEN_READ | OPEN_WRITE) == E_PERM);
    STEP(12, sys_stat(T "/drop/d", &s) == E_PERM && sys_list(T "/drop", 0, &d) == E_PERM && sys_rename(T "/drop/d", T "/a/d") == E_PERM);
    STEP(13, sys_remove(T "/drop/n") == 0 && sys_rename(T "/a/x", T "/drop/x") == 0 && make(T "/a/x"));
    /* The allowed directory itself cannot be moved away or replaced. */
    STEP(14, sys_remove(T "/a") == E_PERM && sys_rename(T "/a", T "/drop/a") == E_PERM && sys_rename(T "/drop", T "/a/drop") == E_PERM);
    STEP(15, sys_open(T "/a/x", ~0UL) == E_INVAL && sys_open(T "/a/x", 0) == E_INVAL);
    /* A child does not get more. Its own rights are the same or less. */
    STEP(16, child("paths-child") == 0);
    STEP(17, sys_perm_drop(PERM_ALL, T "/a/deep", PERM_DROP_CHILDREN) == 0 && child("paths-narrow") == 0 && readable(T "/a/x"));
    STEP(18, sys_perm_drop(PERM_ALL, T "/ab", PERM_DROP_OWN) == 0 && !readable(T "/a/x") && sys_open(T "/ab", OPEN_READ) == E_PERM);
    return 0;
}
static int paths_child(void) {
    STEP(1, own_bits() == (PERM_FILES | PERM_SPAWN | PERM_CONSOLE) && info.own.path_count == 3 && info.own.open_files == 6);
    STEP(2, readable(T "/a/x") && sys_open(T "/secret", OPEN_READ) == E_PERM && sys_open(T "/ro/r", OPEN_WRITE) == E_PERM);
    return 0;
}
static int paths_narrow(void) {
    STEP(1, own_bits() & PERM_FILES && info.own.path_count == 1 && same(info.own.path[0].path, T "/a/deep"));
    STEP(2, sys_open(T "/a/x", OPEN_READ) == E_PERM && sys_open(T "/a/deep/x", OPEN_READ) == E_NOENT && sys_open(T "/ro/r", OPEN_READ) == E_PERM);
    return 0;
}
/* With every permission: giving some up is final, and wrong arguments change nothing. */
static int drop(void) {
    STEP(1, own_bits() == PERM_ALL && info.children.bits == PERM_ALL);
    STEP(2, sys_perm_drop(PERM_ALL + 1, NULL, 0) == E_INVAL && sys_perm_drop(~0UL, NULL, 0) == E_INVAL && sys_perm_drop(0, NULL, 2) == E_INVAL);
    STEP(3, sys_perm_drop(0, (void *)KERNEL, 0) == E_FAULT && sys_perm_drop(0, "x", 0) == E_INVAL && sys_perm_drop(0, "/a/..", 0) == E_INVAL);
    STEP(4, sys_perm_get((void *)KERNEL) == E_FAULT && sys_perm_get(NULL) == E_FAULT && own_bits() == PERM_ALL && info.children.bits == PERM_ALL);
    STEP(5, sys_perm_drop(PERM_CONSOLE | PERM_SPAWN, NULL, PERM_DROP_CHILDREN) == 0 && own_bits() == PERM_ALL);
    STEP(6, info.children.bits == (PERM_CONSOLE | PERM_SPAWN) && child("two-left") == 0);
    STEP(7, sys_perm_drop(PERM_ALL, NULL, PERM_DROP_CHILDREN) == 0 && child("two-left") == 0);     /* cannot be given back */
    STEP(8, sys_perm_drop(PERM_ALL & ~PERM_CONSOLE, NULL, PERM_DROP_OWN) == 0 && own_bits() == (PERM_ALL & ~PERM_CONSOLE));
    STEP(9, info.children.bits == PERM_SPAWN && sys_write("x", 1) == E_PERM && child("spawn-left") == 0);
    STEP(10, sys_perm_drop(PERM_ALL, NULL, PERM_DROP_OWN) == 0 && own_bits() == (PERM_ALL & ~PERM_CONSOLE));
    return 0;
}
static int two_left(void) {
    struct proc_entry e;
    STEP(1, own_bits() == (PERM_CONSOLE | PERM_SPAWN) && sys_procs(0, &e) == E_PERM && sys_open("/x", OPEN_READ) == E_PERM);
    /* Starting a file needs the right to read it. The answer must not tell whether there is such a file. */
    STEP(3, sys_spawn("/bin/ls", "") == E_PERM && sys_spawn("/no-such-file", "") == E_PERM && sys_spawn("/", "") == E_PERM);
    STEP(2, sys_wait(sys_spawn("permtest", "two-left-grandchild")) == 0);
    return 0;
}
/* With every permission and "/": the audit files still belong to the kernel. */
static int audit_files(void) {
    static const char *const files[] = { "/audit", "/audit/log", "/audit/old", "/audit/head", "/audit/new" };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        STEP(1, sys_open(files[i], OPEN_WRITE) == E_PERM && sys_open(files[i], CREATE | OPEN_TRUNCATE) == E_PERM && sys_mkdir(files[i]) == E_PERM);
        STEP(2, sys_remove(files[i]) == E_PERM && sys_rename(files[i], "/x") == E_PERM && sys_rename(T "/secret", files[i]) == E_PERM);
        STEP(3, sys_open(files[i], OPEN_READ) != E_PERM || !(own_bits() & PERM_INSPECT));
    }
    STEP(4, sys_perm_drop(PERM_ALL & ~PERM_INSPECT, NULL, 0) == 0 && sys_open("/audit/log", OPEN_READ) == E_PERM);
    return 0;
}
/* Limits: 6 open files, 64 KiB of disk. */
static int64_t fill(const char *path, uint64_t flags) {    /* bytes written until it is refused with E_NOSPC, or an error */
    int64_t h = sys_open(path, flags), n = 0, rc;
    if (h < 0) return h;
    while ((rc = sys_hwrite(h, buf, sizeof buf)) > 0 && n < 1 << 20) n += rc;
    sys_close(h);
    return rc == E_NOSPC ? n : -99;
}
static int disk_quota(void) {
    int64_t first = fill(T "/a/q1", CREATE), n = 0;
    STEP(1, first > 32 * 1024 && first <= 64 * 1024);
    STEP(2, fill(T "/a/q2", CREATE) <= 0 && child("disk-child") == 0);          /* the family shares it */
    int64_t h = sys_open(T "/a/q1", OPEN_READ | OPEN_WRITE);
    STEP(3, h >= 0 && sys_hwrite(h, "changed", 7) == 7 && sys_close(h) == 0);   /* changing what is there needs no room */
    STEP(4, sys_perm_get(&info) == 0 && info.tree_disk_kib <= 64 && info.tree_disk_kib >= 32);
    STEP(5, sys_remove(T "/a/q1") == 0);
    int64_t again = fill(T "/a/q3", CREATE);
    STEP(6, again > 32 * 1024 && again <= 64 * 1024 && sys_remove(T "/a/q3") == 0);
    sys_remove(T "/a/q2");
    char name[] = T "/a/n??";               /* empty files count too */
    int64_t rc = 0;
    for (; n < 40 && rc >= 0; n++) {
        name[sizeof name - 3] = (char)('a' + n / 10);
        name[sizeof name - 2] = (char)('0' + n % 10);
        if ((rc = sys_open(name, CREATE)) >= 0) sys_close(rc);
    }
    STEP(7, rc == E_NOSPC && n <= 17);
    for (n--; n-- > 0;) {
        name[sizeof name - 3] = (char)('a' + n / 10);
        name[sizeof name - 2] = (char)('0' + n % 10);
        STEP(8, sys_remove(name) == 0);
    }
    /* Deleting something else does not make the limit larger than it was. */
    STEP(9, sys_remove(T "/a/older") == 0);
    first = fill(T "/a/q1", CREATE);
    STEP(10, first > 32 * 1024 && first <= 64 * 1024 && sys_remove(T "/a/q1") == 0);
    /* A file handed to a program that may not use the disk itself: the limit of whoever opened it counts. */
    struct file_stat s;
    int64_t out = sys_open(T "/a/out", CREATE);
    STEP(11, out >= 0 && sys_wait(sys_spawn_io("echo", "by handle", -1, out)) == 0 && sys_close(out) == 0);
    STEP(12, sys_stat(T "/a/out", &s) == 0 && s.size == 10 && sys_remove(T "/a/out") == 0);
    return 0;
}
static int file_quota(void) {
    int64_t h[8];
    int n = 0;
    while (n < 8 && (h[n] = sys_open(T "/a/x", OPEN_READ)) >= 0) n++;
    STEP(1, n == 6 && h[6] == E_LIMIT && sys_close(h[0]) == 0 && sys_close(h[1]) == 0);
    STEP(2, child("two-files") == 0);       /* the family shares it */
    STEP(3, sys_perm_get(&info) == 0 && info.tree_files == 4);
    return 0;
}
static int random_numbers(void) {
    static uint8_t a[PERM_RANDOM_MAX], b[PERM_RANDOM_MAX];
    STEP(1, sys_random(a, sizeof a, 0) == sizeof a && sys_random(b, sizeof b, 0) == sizeof b);
    int equal = 0, ones = 0;
    for (size_t i = 0; i < sizeof a; i++) {
        equal += a[i] == b[i];
        for (int k = 0; k < 8; k++) ones += a[i] >> k & 1;
    }
    STEP(2, equal < 20 && ones > 800 && ones < 1250);
    STEP(3, sys_random(a, sizeof a + 1, 0) == E_INVAL && sys_random(a, ~0UL, 0) == E_INVAL && sys_random(a, 1, 2) == E_INVAL);
    STEP(4, sys_random((void *)KERNEL, 8, 0) == E_FAULT && sys_random(NULL, 8, 0) == E_FAULT && sys_random((void *)(uintptr_t)main, 8, 0) == E_FAULT);
    STEP(5, sys_random(a, 0, 0) == 0);
    int64_t rc = sys_random(a, 8, PERM_RANDOM_STRONG);
    STEP(6, rc == 8 || rc == E_AGAIN);
    a[10] = 7;
    STEP(7, sys_random(a, 10, 0) == 10 && a[10] == 7);
    return 0;
}
__attribute__((noinline)) static void overrun(volatile size_t *n) {
    volatile char buffer[16];
    for (size_t i = 0; i < *n; i++) buffer[i] = 'x';
}
/* Tries to hide something in a flood of refusals. */
static int flood(void) {
    for (int i = 0; i < 5000; i++) STEP(1, sys_open("/flood", OPEN_READ) == E_PERM);
    return 0;
}

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, "nothing")) return nothing();
    if (same(arg, "no-inspect")) return no_inspect();
    if (same(arg, "minimal")) return minimal();
    if (same(arg, "paths")) return paths();
    if (same(arg, "paths-child")) return paths_child();
    if (same(arg, "paths-narrow")) return paths_narrow();
    if (same(arg, "drop")) return drop();
    if (same(arg, "two-left")) return two_left();
    if (same(arg, "two-left-grandchild")) return own_bits() == (PERM_CONSOLE | PERM_SPAWN) ? 0 : 1;
    if (same(arg, "spawn-left")) return own_bits() == PERM_SPAWN ? 0 : 1;
    if (same(arg, "audit-files")) return audit_files();
    if (same(arg, "disk-quota")) return disk_quota();
    if (same(arg, "disk-child")) return fill(T "/a/q2", CREATE) <= 0 ? 0 : 1;
    if (same(arg, "file-quota")) return file_quota();
    if (same(arg, "two-files")) {
        int n = 0;
        while (n < 8 && sys_open(T "/a/x", OPEN_READ) >= 0) n++;
        return n == 2 ? 0 : 1;
    }
    if (same(arg, "random")) return random_numbers();
    if (same(arg, "random-strong")) return sys_random((char[8]){0}, 8, PERM_RANDOM_STRONG) != 8;
    if (same(arg, "random-weak")) return sys_random((char[8]){0}, 8, PERM_RANDOM_STRONG) != E_AGAIN;
    if (same(arg, "stack-place")) return (int)((uintptr_t)arg >> 14 & 0xff);
    if (same(arg, "heap-place")) return (int)(sys_map(1) >> 14 & 0xff);
    if (same(arg, "smash")) { volatile size_t n = 48; overrun(&n); return 0; }
    if (same(arg, "flood")) return flood();
    if (same(arg, "exit-0")) return 0;
    /* A signed program: the runner asks for read access to /data and nothing else. */
    if (same(arg, "signed")) {
        STEP(1, own_bits() == (PERM_FILES_READ | PERM_CONSOLE) && info.own.path_count == 1 && same(info.own.path[0].path, "/data"));
        STEP(2, readable("/data/x") && !make("/data/y") && !readable("/secret") && sys_spawn("echo", "") == E_PERM);
        print("signed: exactly what the manifest says\n");
        return 0;
    }
    print("Unknown permtest.\n");
    return 98;
}
