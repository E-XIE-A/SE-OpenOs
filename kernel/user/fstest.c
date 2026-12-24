/* File system test program. The argument picks a test; the result is 0 or the step that failed.
 * Everything happens under /selftest, which the kernel's test creates and removes. */
#include "openos.h"
#define STEP(n, ok) do { if (!(ok)) return n; } while (0)
#define T "/selftest"
#define KERNEL 0xfffffff040200000UL
static uint8_t buf[IO_MAX], other[IO_MAX];

static uint8_t pattern(uint64_t at, uint64_t seed) { return (uint8_t)((at * 31 + (at >> 9) * 7 + seed) ^ at >> 16); }
static bool store_all(int64_t h, const void *p, size_t n) {
    for (size_t done = 0; done < n;) {
        int64_t rc = sys_hwrite(h, (const char *)p + done, n - done);
        if (rc <= 0) return false;
        done += (size_t)rc;
    }
    return true;
}
static int64_t read_all(int64_t h, void *p, size_t n) {     /* until n bytes or the end */
    size_t done = 0;
    while (done < n) {
        int64_t rc = sys_read(h, (char *)p + done, n - done);
        if (rc < 0) return rc;
        if (!rc) break;
        done += (size_t)rc;
    }
    return (int64_t)done;
}
static size_t length(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static bool save(const char *path, const char *text) {
    int64_t h = sys_open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    return h >= 0 && store_all(h, text, length(text)) && sys_close(h) == 0;
}
static bool holds(const char *path, const char *text) {
    int64_t h = sys_open(path, OPEN_READ), n = h < 0 ? -1 : read_all(h, buf, sizeof buf - 1);
    if (n < 0) return false;
    sys_close(h);
    buf[n] = 0;
    return same((char *)buf, text);
}
static int entries(const char *path) {
    struct dirent d;
    int n = 0;
    while (sys_list(path, (uint64_t)n, &d) == 1) n++;
    return n;
}

static int basics(void) {
    struct file_stat s;
    struct dirent d;
    STEP(1, sys_open(T "/a", OPEN_READ) == E_NOENT && sys_open(T "/a", OPEN_WRITE) == E_NOENT);
    STEP(2, save(T "/a", "hello") && holds(T "/a", "hello"));
    STEP(3, sys_stat(T "/a", &s) == 0 && s.size == 5 && s.type == FILE_REGULAR);
    STEP(4, save(T "/a", "bye") && holds(T "/a", "bye"));               /* truncate really truncates */
    int64_t r = sys_open(T "/a", OPEN_READ), w = sys_open(T "/a", OPEN_WRITE);
    STEP(5, r >= 0 && w >= 0 && sys_hwrite(r, "x", 1) == E_BADH && sys_read(w, buf, 1) == E_BADH);
    STEP(6, sys_hwrite(w, "B", 1) == 1 && read_all(r, buf, 9) == 3 && buf[0] == 'B' && buf[1] == 'y');
    STEP(7, sys_read(r, buf, 1) == 0 && sys_close(r) == 0 && sys_close(w) == 0 && sys_close(w) == E_BADH);
    STEP(8, sys_open(T "/a", 0) == E_INVAL && sys_open(T "/a", OPEN_READ | OPEN_CREATE) == E_INVAL &&
            sys_open(T "/a", OPEN_CREATE) == E_INVAL && sys_open(T "/a", OPEN_READ | 32) == E_INVAL && sys_open(T "/a", ~0UL) == E_INVAL);
    STEP(9, sys_list(T, 0, &d) == 1 && same(d.name, "a") && d.size == 3 && d.type == FILE_REGULAR && sys_list(T, 1, &d) == 0);
    STEP(10, sys_list(T "/a", 0, &d) == E_INVAL && sys_list(T "/b", 0, &d) == E_NOENT && sys_list(T, ~0UL, &d) == 0);
    STEP(11, sys_remove(T "/a") == 0 && sys_remove(T "/a") == E_NOENT && sys_stat(T "/a", &s) == E_NOENT);
    return 0;
}
static int paths(void) {
    static const char *const bad[] = {"", "x", "selftest/x", "//", T "/", T "//x", "/../selftest/x", T "/.", T "/..", T "/../x", "/./x",
                                      T "/a\nb", T "/a\x80", T "/a\x7f", T "/12345678901234567890123456789012"};
    struct file_stat s;
    struct dirent d;
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        STEP(1, sys_open(bad[i], OPEN_READ | OPEN_WRITE | OPEN_CREATE) == E_INVAL);
        STEP(2, sys_mkdir(bad[i]) == E_INVAL && sys_remove(bad[i]) == E_INVAL && sys_stat(bad[i], &s) == E_INVAL);
        STEP(3, sys_list(bad[i], 0, &d) == E_INVAL && sys_rename(bad[i], T "/ok") == E_INVAL);
        STEP(4, save(T "/f", "x") && sys_rename(T "/f", bad[i]) == E_INVAL && holds(T "/f", "x"));
    }
    STEP(5, save(T "/1234567890123456789012345678901", "x"));            /* 31 characters */
    STEP(6, save(T "/...", "x") && save(T "/.x", "x") && save(T "/a b", "x"));
    STEP(7, sys_open(T "/f/x", OPEN_READ | OPEN_WRITE | OPEN_CREATE) == E_NOENT && sys_mkdir(T "/f/x") == E_NOENT);  /* f is a file */
    STEP(8, sys_open(T, OPEN_READ) == E_INVAL && sys_open("/", OPEN_WRITE | OPEN_CREATE) == E_INVAL);
    STEP(9, sys_remove("/") == E_INVAL && sys_mkdir("/") == E_EXIST && sys_rename("/", T "/r") == E_INVAL && sys_rename(T "/f", "/") != 0);
    static char longest[PATH_MAX + 1];
    for (int i = 0; i < PATH_MAX; i++) longest[i] = i % 2 ? 'd' : '/';
    STEP(10, sys_open(longest, OPEN_READ) == E_INVAL);                  /* no end within PATH_MAX */
    longest[PATH_MAX - 2] = 0;
    STEP(11, sys_open(longest, OPEN_READ) == E_NOENT);
    STEP(12, sys_open((char *)KERNEL, OPEN_READ) == E_FAULT && sys_stat(NULL, &s) == E_FAULT && sys_rename(T "/f", (char *)KERNEL) == E_FAULT);
    STEP(13, sys_stat(T "/f", (void *)KERNEL) == E_FAULT && sys_list(T, 0, (void *)KERNEL) == E_FAULT);
    STEP(14, sys_stat(T "/f", (void *)(uintptr_t)bad) == E_FAULT);      /* read-only memory */
    int64_t h = sys_open(T "/f", OPEN_READ | OPEN_WRITE);
    STEP(15, sys_read(h, (void *)KERNEL, 1) == E_FAULT && sys_hwrite(h, (void *)KERNEL, 1) == E_FAULT);
    return 0;
}
/* 1 MiB and more, in uneven pieces, past the first pointer block. */
static int big(void) {
    const uint64_t size = (1 << 20) + 12345;
    int64_t h = sys_open(T "/big", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    STEP(1, h >= 0);
    for (uint64_t at = 0, piece = 1; at < size; piece = piece * 7 % 4093 + 1) {
        size_t n = piece < size - at ? piece : size - at;
        for (size_t i = 0; i < n; i++) buf[i] = pattern(at + i, 1);
        STEP(2, store_all(h, buf, n));
        at += n;
    }
    STEP(3, sys_close(h) == 0);
    struct file_stat s;
    STEP(4, sys_stat(T "/big", &s) == 0 && s.size == size);
    STEP(5, (h = sys_open(T "/big", OPEN_READ)) >= 0);
    uint64_t at = 0;
    int64_t n;
    while ((n = sys_read(h, buf, 509)) > 0) {
        for (int64_t i = 0; i < n; i++) STEP(6, buf[i] == pattern(at + (uint64_t)i, 1));
        at += (uint64_t)n;
    }
    STEP(7, n == 0 && at == size && sys_close(h) == 0 && sys_remove(T "/big") == 0);
    return 0;
}
static int append(void) {
    STEP(1, save(T "/log", "one "));
    int64_t a = sys_open(T "/log", OPEN_WRITE | OPEN_APPEND), b = sys_open(T "/log", OPEN_WRITE | OPEN_APPEND);
    STEP(2, a >= 0 && b >= 0 && store_all(a, "two ", 4) && store_all(b, "three ", 6) && store_all(a, "four", 4));
    STEP(3, holds(T "/log", "one two three four"));
    /* Another handle truncates; writing at the old position leaves a gap that reads as zeros. */
    int64_t w = sys_open(T "/log", OPEN_WRITE);
    for (int i = 0; i < 3; i++) STEP(4, store_all(w, other, sizeof other));
    STEP(5, save(T "/log", "") && store_all(w, "end", 3));
    int64_t r = sys_open(T "/log", OPEN_READ);
    STEP(6, read_all(r, buf, sizeof buf) == sizeof buf);
    for (size_t i = 0; i < sizeof buf; i++) STEP(7, buf[i] == 0);
    STEP(8, read_all(r, buf, sizeof buf) == sizeof buf && read_all(r, buf, sizeof buf) == sizeof buf && read_all(r, buf, sizeof buf) == 3 && buf[0] == 'e');
    return 0;
}
static int open_delete(void) {
    struct file_stat s;
    STEP(1, save(T "/gone", "still here"));
    int64_t h = sys_open(T "/gone", OPEN_READ | OPEN_WRITE);
    STEP(2, h >= 0 && sys_remove(T "/gone") == 0 && sys_stat(T "/gone", &s) == E_NOENT);
    for (int i = 0; i < 20; i++) {                                      /* new files must not take its place */
        char name[] = T "/n?";
        name[sizeof name - 2] = (char)('a' + i);
        STEP(3, save(name, "other contents"));
    }
    STEP(4, read_all(h, buf, sizeof buf) == 10 && buf[0] == 's' && buf[9] == 'e');
    STEP(5, store_all(h, " and growing", 12) && sys_close(h) == 0);
    /* The same when a rename replaces an open file. */
    STEP(6, save(T "/old", "old") && save(T "/new", "new") && (h = sys_open(T "/old", OPEN_READ)) >= 0);
    STEP(7, sys_rename(T "/new", T "/old") == 0 && holds(T "/old", "new"));
    STEP(8, read_all(h, buf, sizeof buf) == 3 && buf[0] == 'o' && sys_close(h) == 0);
    return 0;
}
static int directories(void) {
    struct file_stat s;
    STEP(1, sys_mkdir(T "/d") == 0 && sys_mkdir(T "/d") == E_EXIST && sys_mkdir(T "/d/e") == 0 && sys_mkdir(T "/x/y") == E_NOENT);
    STEP(2, save(T "/d/e/f", "deep") && sys_remove(T "/d/e") == E_EXIST && sys_remove(T "/d") == E_EXIST);
    STEP(3, sys_rename(T "/d", T "/d/e/d") == E_INVAL && sys_rename(T "/d", T "/d/z") == E_INVAL && holds(T "/d/e/f", "deep"));
    STEP(4, sys_rename(T "/d/e", T "/moved") == 0 && holds(T "/moved/f", "deep") && sys_stat(T "/d/e", &s) == E_NOENT);
    STEP(5, sys_rename(T "/d", T "/dd") == 0 && sys_rename(T "/dd", T "/dd") == 0 && sys_stat(T "/dd", &s) == 0 && s.type == FILE_DIRECTORY);
    STEP(6, sys_rename(T "/moved/f", T "/dd") == E_EXIST && sys_rename(T "/dd", T "/moved") == E_EXIST && sys_rename(T "/none", T "/q") == E_NOENT);
    STEP(7, sys_rename(T "/moved/f", T "/x/f") == E_NOENT && holds(T "/moved/f", "deep"));
    STEP(8, sys_remove(T "/moved/f") == 0 && sys_remove(T "/moved") == 0 && sys_remove(T "/dd") == 0 && entries(T) == 0);
    /* More than one block of entries, then holes that get used again. */
    char name[] = T "/f???";
    for (int i = 0; i < 150; i++) {
        for (int k = 0, v = i; k < 3; k++, v /= 10) name[sizeof name - 2 - (size_t)k] = (char)('0' + v % 10);
        STEP(9, save(name, name));
    }
    STEP(10, entries(T) == 150);
    for (int i = 0; i < 150; i += 2) {
        for (int k = 0, v = i; k < 3; k++, v /= 10) name[sizeof name - 2 - (size_t)k] = (char)('0' + v % 10);
        STEP(11, holds(name, name) && sys_remove(name) == 0);
    }
    STEP(12, entries(T) == 75 && holds(T "/f149", T "/f149") && sys_stat(T "/f148", &s) == E_NOENT);
    return 0;
}
static int limits(void) {
    int64_t h[16], n = 0, rc;
    STEP(1, save(T "/f", "x"));
    while (n < 16 && (rc = sys_open(T "/f", OPEN_READ)) >= 0) h[n++] = rc;
    STEP(2, n == 6 && rc == E_LIMIT);                                   /* 8 handles, two in use */
    /* An open that cannot succeed must not empty or create the file first. */
    struct file_stat s;
    STEP(4, sys_open(T "/f", OPEN_WRITE | OPEN_TRUNCATE) == E_LIMIT && sys_stat(T "/f", &s) == 0 && s.size == 1);
    STEP(5, sys_open(T "/g", OPEN_WRITE | OPEN_CREATE) == E_LIMIT && sys_stat(T "/g", &s) == E_NOENT);
    for (int64_t i = 0; i < n; i++) STEP(3, sys_close(h[i]) == 0);
    return 0;
}
/* A child started with a file as its standard output writes into that file. */
static int redirect(void) {
    STEP(1, sys_close(1) == 0 && sys_open(T "/out", OPEN_WRITE | OPEN_CREATE) == 1);
    int64_t child = sys_spawn("hello", "file");
    STEP(2, child > 0 && sys_close(1) == 0 && sys_wait(child) == 0);    /* the child's copy keeps it open */
    int64_t h = sys_open(T "/out", OPEN_READ);
    STEP(3, read_all(h, buf, sizeof buf) > 40 && buf[0] == 'H' && buf[4] == 'o');
    return 0;
}
/* Fills the disk, checks that nothing broke, and that deleting gives everything back. */
static int full(void) {
    struct file_stat s;
    STEP(1, save(T "/keep", "safe"));
    int64_t n = 0;
    char name[] = T "/fill?";
    int files = 0;
    for (; n != E_NOSPC && files < 26; files++) {
        name[sizeof name - 2] = (char)('a' + files);
        int64_t h = sys_open(name, OPEN_WRITE | OPEN_CREATE);
        if (h == E_NOSPC) break;
        STEP(2, h >= 0);
        for (int i = 0; i < IO_MAX; i++) buf[i] = pattern((uint64_t)i, (uint64_t)files);
        uint64_t size = 0;
        while ((n = sys_hwrite(h, buf, IO_MAX)) > 0) size += (uint64_t)n;
        STEP(3, n == E_NOSPC || (n == E_LIMIT && size == (26 + 1024) * 4096));      /* the largest file */
        STEP(4, sys_close(h) == 0);
    }
    if (n != E_NOSPC) print("(disk too large to fill)\n");
    else {
        STEP(5, sys_mkdir(T "/dir") == E_NOSPC || sys_open(T "/dir/x", OPEN_WRITE | OPEN_CREATE) == E_NOSPC);
        sys_remove(T "/dir");
    }
    STEP(6, holds(T "/keep", "safe"));
    for (int i = 0; i < files; i++) {
        name[sizeof name - 2] = (char)('a' + i);
        STEP(7, sys_stat(name, &s) == 0);
        int64_t h = sys_open(name, OPEN_READ);
        while ((n = read_all(h, buf, IO_MAX)) > 0)
            for (int64_t k = 0; k < n; k++) STEP(8, buf[k] == pattern((uint64_t)k, (uint64_t)i));
        STEP(9, n == 0 && sys_close(h) == 0 && sys_remove(name) == 0);
    }
    STEP(10, save(T "/after", "room again") && holds(T "/after", "room again"));
    return 0;
}
/* Several copies of this run at once and are killed at random moments. */
static int hammer(uint8_t who, int64_t end) {
    char mine[] = T "/h?", temp[] = T "/t?";
    mine[sizeof mine - 2] = temp[sizeof temp - 2] = (char)who;
    for (uint64_t round = 0; sys_ticks() < end; round++) {
        int64_t h = sys_open(temp, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
        STEP(1, h >= 0);
        for (int i = 0; i < 1500; i++) buf[i] = pattern((uint64_t)i, who + round);
        STEP(2, store_all(h, buf, 1500) && sys_close(h) == 0);
        STEP(3, sys_rename(temp, mine) == 0 && (h = sys_open(mine, OPEN_READ)) >= 0);
        STEP(4, read_all(h, other, sizeof other) == 1500 && sys_close(h) == 0);
        for (int i = 0; i < 1500; i++) STEP(5, other[i] == buf[i]);
        if (round % 5 == 4) STEP(6, sys_remove(mine) == 0);
    }
    return 0;
}
/* A family of these opens as many files as it can and keeps them. Whoever has no handle left starts the next one. */
static int hog(void) {
    int64_t h, last = 0;
    while ((h = sys_open(T "/hog", OPEN_READ | OPEN_WRITE | OPEN_CREATE)) >= 0) last = h;
    if (last == 7) sys_spawn("fstest", "hog");
    for (;;) sys_sleep(100);
}
/* Random mixtures of files, pipes, children and kills. Only the kernel can judge the result:
 * nothing may be left open, locked, running or lost, however this ends. */
static int mix(uint64_t r) {
    static const char *const names[] = {T "/m0", T "/m1", T "/m2", T "/m3/x", T "/m3"};
    int64_t child[4] = {0};
    int32_t p[2];
    struct dirent d;
    r = r * 2654435761u + (uint64_t)sys_getpid() * 40503 + 1;
    for (int i = 0; i < 400; i++) {
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        const char *name = names[(r >> 8) % 5], *other_name = names[(r >> 16) % 5];
        int64_t h = (int64_t)(r >> 24) % 8, h2 = (int64_t)(r >> 32) % 8, *slot = &child[(r >> 40) % 4];
        switch (r % 16) {
        case 0: case 1: sys_open(name, (r >> 48) & OPEN_ALL); break;
        case 2: sys_pipe(p); break;
        case 3: case 4: if (h > 1) sys_close(h); break;
        case 5: case 6: if (h > 1) sys_hwrite(h, buf, (r >> 40) % 3000); break;
        case 7: if (h != 1) sys_read(h, other, (r >> 40) % 512); break;
        case 8: sys_remove(name); break;
        case 9: sys_mkdir(name); break;
        case 10: if (name != names[4] && other_name != names[4]) sys_rename(name, other_name); break;
        case 11: sys_list(T, (r >> 40) % 6, &d); break;
        case 12: case 13:
            if (*slot > 0) break;
            char arg[] = "mix-?";
            arg[4] = (char)('0' + (r >> 50) % 10);
            *slot = syscall4(SYS_SPAWN, (uintptr_t)"fstest", (uintptr_t)arg, (uint64_t)h, h2 == 1 ? ~0UL : (uint64_t)h2);
            break;
        case 14: if (*slot > 0) { sys_kill(*slot); sys_wait(*slot); *slot = 0; } break;
        case 15: sys_yield(); break;
        }
    }
    return 0;
}
static int share(void) {
    int64_t pid[3];
    for (int i = 0; i < 3; i++) STEP(1, (pid[i] = sys_spawn("fstest", i == 0 ? "hammer-A" : i == 1 ? "hammer-B" : "hammer-C")) > 0);
    sys_sleep(40);
    for (int i = 0; i < 3; i++) STEP(2, sys_kill(pid[i]) == 0);
    for (int i = 0; i < 3; i++) STEP(3, sys_wait(pid[i]) == STATUS_KILLED);     /* not an error status */
    return 0;
}

/* ---- power cuts: the runner stops the machine at every sector this writes ---- */
static int cut_work(void) {
    STEP(1, save("/doc", "version 1") && sys_mkdir("/dir") == 0);
    STEP(2, save("/new", "version 2") && sys_rename("/new", "/doc") == 0);
    int64_t h = sys_open("/dir/data", OPEN_WRITE | OPEN_CREATE);
    for (int i = 0; i < IO_MAX; i++) buf[i] = pattern((uint64_t)i, 9);
    for (int i = 0; i < 30; i++) STEP(3, store_all(h, buf, IO_MAX));    /* needs a pointer block */
    STEP(4, sys_close(h) == 0 && sys_rename("/dir/data", "/data") == 0);
    h = sys_open("/data", OPEN_READ);
    STEP(5, sys_remove("/data") == 0 && sys_close(h) == 0);
    STEP(6, sys_remove("/dir") == 0 && save("/last", "done"));
    return 0;
}
/* After any cut: every file is absent or something the workload really wrote. */
static int cut_check(void) {
    struct file_stat s, t;
    bool doc = sys_stat("/doc", &s) == 0;
    if (doc && s.size) STEP(1, holds("/doc", "version 1") || holds("/doc", "version 2"));
    if (sys_stat("/new", &t) == 0 && t.size) STEP(2, holds("/new", "version 2"));
    static const char *const where[] = {"/dir/data", "/data"};
    for (int i = 0; i < 2; i++) {
        if (sys_stat(where[i], &t)) continue;
        int64_t h = sys_open(where[i], OPEN_READ), n;
        uint64_t total = 0;
        while ((n = read_all(h, buf, IO_MAX)) > 0) {
            for (int64_t k = 0; k < n; k++) STEP(3, buf[k] == pattern((uint64_t)k, 9));
            total += (uint64_t)n;
        }
        STEP(4, n == 0 && total == t.size && sys_close(h) == 0);
        if (i) STEP(5, t.size == 30 * IO_MAX);                          /* it was closed before the rename */
    }
    if (sys_stat("/last", &t) == 0) STEP(6, holds("/doc", "version 2") && sys_stat("/dir", &t) == E_NOENT);
    /* The disk still works. */
    STEP(7, save("/again", "works") && holds("/again", "works") && sys_remove("/again") == 0);
    return 0;
}

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, "basics")) return basics();
    if (same(arg, "paths")) return paths();
    if (same(arg, "big")) return big();
    if (same(arg, "append")) return append();
    if (same(arg, "open-delete")) return open_delete();
    if (same(arg, "directories")) return directories();
    if (same(arg, "limits")) return limits();
    if (same(arg, "redirect")) return redirect();
    if (same(arg, "full")) return full();
    if (same(arg, "share")) return share();
    if (same(arg, "hog")) return hog();
    if (arg[0] == 'm' && arg[3] == '-') return mix((uint8_t)arg[4]);
    if (same(arg, "hammer-A") || same(arg, "hammer-B") || same(arg, "hammer-C")) return hammer((uint8_t)arg[7], INT64_MAX);
    if (same(arg, "busy")) return hammer('D', sys_ticks() + 500);
    if (same(arg, "cut-work")) return cut_work();
    if (same(arg, "cut-check")) return cut_check();
    if (same(arg, "close-error")) {         /* the disk fails while close makes the contents permanent */
        int64_t h = sys_open("/note", OPEN_WRITE | OPEN_CREATE);
        STEP(1, h >= 0 && sys_hwrite(h, "x", 1) == 1);
        STEP(2, sys_close(h) == E_IO && sys_close(h) == E_BADH);
        return 0;
    }
    if (same(arg, "no-disk")) {
        struct file_stat s;
        struct dirent d;
        return sys_open("/a", OPEN_READ) == E_IO && sys_open("/a", OPEN_WRITE | OPEN_CREATE) == E_IO && sys_list("/", 0, &d) == E_IO &&
               sys_mkdir("/a") == E_IO && sys_remove("/a") == E_IO && sys_rename("/a", "/b") == E_IO && sys_stat("/", &s) == E_IO ? 0 : 1;
    }
    print("Unknown fstest.\n");
    return 98;
}
