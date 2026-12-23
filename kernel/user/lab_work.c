/* Load and save programs for the virtual laboratory (documentation/VIRTUAL-LAB.md). The first word of
 * the argument picks one. Exit status 0 = fine, SHORT = the machine ran out of something, which is
 * allowed; DISK_OFF and MISSING are for lab.c to judge; anything else names the promise that was broken. */
#include "openos.h"
#define SELF  "lab_work"
#define SHORT 100                           /* no memory, handles, process slots or disk space */
#define UNREAD 101                          /* source: the reader went away first */
#define DISK_OFF 102                        /* the kernel has given up on the disk */
#define MISSING 103                         /* somebody else has removed or renamed our file */
#define SLOTS 6
static uint8_t buf[IO_MAX];
static uint64_t rng;

static uint64_t next(void) {                /* splitmix64; lab/content.py has the same one */
    uint64_t z = (rng += 0x9e3779b97f4a7c15UL);
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9UL;
    z = (z ^ z >> 27) * 0x94d049bb133111ebUL;
    return z ^ z >> 31;
}
static uint64_t below(uint64_t n) { return next() % n; }
/* What byte number at of the file or stream called key must be. */
static uint8_t pattern(uint64_t key, uint64_t at) { return (uint8_t)((key >> (at & 3) * 8) + at * 31 + (at >> 9) * 7); }

/* ---- words ---- */
static uint64_t number(const char **s) {
    uint64_t v = 0;
    while (**s == ' ') ++*s;
    while (**s >= '0' && **s <= '9') v = v * 10 + (uint64_t)(*(*s)++ - '0');
    return v;
}
static bool command(const char **s, const char *word) {
    const char *p = *s;
    while (*word && *p == *word) { p++; word++; }
    if (*word || (*p && *p != ' ')) return false;
    *s = p;
    return true;
}
static char *add_text(char *to, const char *s) { while (*s) *to++ = *s++; *to = 0; return to; }
static char *add_number(char *to, uint64_t v) {
    char digits[20];
    int n = 0;
    do digits[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n) *to++ = digits[--n];
    *to = 0;
    return to;
}
static char *add_hex(char *to, uint64_t v) {
    for (int i = 28; i >= 0; i -= 4) *to++ = "0123456789abcdef"[v >> i & 15];
    *to = 0;
    return to;
}
static void say(const char *what, uint64_t a, uint64_t b, uint64_t c) {    /* one write, so lines never mix */
    char line[80];
    add_text(add_number(add_text(add_number(add_text(add_number(add_text(line, what), a), " "), b), " "), c), "\n");
    print(line);
}
static bool scarce(int64_t rc) { return rc == E_NOMEM || rc == E_AGAIN || rc == E_LIMIT || rc == E_NOSPC; }
static bool disk_is_off(void) { struct file_stat s; return sys_stat("/", &s) == E_IO; }
/* What an error means for the status of this program: code, unless there is an excuse. */
static int failed(int64_t rc, int code) {
    if (scarce(rc)) return SHORT;
    if (rc == E_IO && disk_is_off()) return DISK_OFF;
    return rc == E_NOENT ? MISSING : code;
}
/* Runs a program from the disk and waits for it: its status, or an error. */
static int64_t tool(const char *program, const char *from, const char *to) {
    char arg[ARG_MAX];
    add_text(add_text(add_text(arg, from), to ? " " : ""), to ? to : "");
    int64_t pid = sys_spawn(program, arg);
    return pid < 0 ? pid : sys_wait(pid);
}

/* ---- a mixed load ---- */
static int memory(void) {
    uint64_t n = 1 + below(40), tag = next();
    int64_t at = sys_map(n);
    if (at < 0) return at == E_NOMEM ? SHORT : 10;
    for (uint64_t i = 0; i < n; i++) {
        volatile uint64_t *w = (volatile uint64_t *)(at + (int64_t)(i * USER_PAGE));
        if (w[0] || w[USER_PAGE / 8 - 1] || w[777]) return 11;     /* somebody else's data */
        w[0] = w[USER_PAGE / 8 - 1] = tag ^ i;
    }
    sys_sleep(below(3));
    for (uint64_t i = 0; i < n; i++) {
        volatile uint64_t *w = (volatile uint64_t *)(at + (int64_t)(i * USER_PAGE));
        if (w[0] != (tag ^ i) || w[USER_PAGE / 8 - 1] != (tag ^ i)) return 12;
    }
    if (below(4) && sys_unmap(at, n)) return 13;                    /* sometimes the exit has to do it */
    return 0;
}
static int source(uint64_t key, uint64_t size) {
    for (uint64_t at = 0; at < size;) {
        uint64_t n = 1 + below(sizeof buf);
        if (n > size - at) n = size - at;
        for (uint64_t i = 0; i < n; i++) buf[i] = pattern(key, at + i);
        if (!write_all(1, (char *)buf, n)) return UNREAD;
        at += n;
    }
    return 0;
}
static int stream(void) {
    int32_t end[2];
    char arg[ARG_MAX];
    uint64_t key = next() >> 32, size = below(60000), at = 0, stop = below(4) ? size + 1 : below(size + 1);
    int64_t rc = sys_pipe(end), n = 0;
    if (rc) return scarce(rc) ? SHORT : 20;
    add_number(add_text(add_number(add_text(arg, "source "), key), " "), size);
    int64_t child = sys_spawn_io(SELF, arg, -1, end[1]);
    sys_close(end[1]);
    if (child < 0) { sys_close(end[0]); return scarce(child) ? SHORT : 21; }
    bool killed = !below(6);
    if (killed) { sys_sleep(below(3)); if (sys_kill(child)) return 22; }
    while (at < stop && (n = sys_read(end[0], buf, 1 + below(sizeof buf))) > 0)
        for (int64_t i = 0; i < n; i++, at++) if (buf[i] != pattern(key, at)) return 23;
    if (n < 0) return 24;
    if (sys_close(end[0])) return 25;
    rc = sys_wait(child);
    if (killed && rc == STATUS_KILLED) return 0;
    if (rc == UNREAD) return stop <= size ? 0 : 26;
    if (rc) return rc < 0 ? 27 : 28;
    return at == size || stop <= size ? 0 : 29;                    /* all of it arrived, once */
}
static int check_file(const char *path, uint64_t key, uint64_t *size) {     /* always a beginning of the pattern */
    int64_t h = sys_open(path, OPEN_READ), n;
    uint64_t at = 0;
    if (h < 0) return failed(h, 30);
    while ((n = sys_read(h, buf, sizeof buf)) > 0)
        for (int64_t i = 0; i < n; i++, at++) if (buf[i] != pattern(key, at)) return 31;
    *size = at;
    int64_t rc = sys_close(h);
    return n < 0 ? failed(n, 32) : rc ? failed(rc, 33) : 0;
}
/* Copies a file with cp from the disk. A copy that is there is complete, whatever happened to cp. */
static int copy(const char *path, const char *to, uint64_t key, uint64_t size) {
    struct file_stat s;
    uint64_t found = 0;
    if (sys_stat("/bin/cp", &s)) return 0;
    int64_t rc = tool("/bin/cp", path, to);
    if (rc < 0) return rc == E_NOMEM || rc == E_AGAIN ? SHORT : failed(rc, 45);
    if (rc > 1) return 46;
    int status = sys_stat(to, &s) ? 0 : check_file(to, key, &found);
    if (status) return status;
    if (found && found != size) return 47;
    if (rc) return disk_is_off() ? DISK_OFF : SHORT;                /* cp has said why: no room, no memory, no file */
    return size && !found && !sys_stat(path, &s) && !disk_is_off() ? 48 : 0;
}
static int file(void) {
    char path[32], other[32], third[32];
    uint64_t key = next() >> 32, size = below(below(5) ? 9000 : 90000), at = 0, found = 0;
    add_text(add_hex(add_text(path, "/lab/"), key), ".a");
    add_text(add_hex(add_text(other, "/lab/"), key), ".b");
    add_text(add_hex(add_text(third, "/lab/"), key), ".c");
    int64_t h = sys_open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE), rc = 0;
    if (h < 0) return failed(h, 34);
    while (at < size) {
        uint64_t n = 1 + below(sizeof buf);
        if (n > size - at) n = size - at;
        for (uint64_t i = 0; i < n; i++) buf[i] = pattern(key, at + i);
        if ((rc = sys_hwrite(h, buf, n)) <= 0) break;
        at += (uint64_t)rc;
    }
    if (rc < 0 && !scarce(rc)) { sys_close(h); return failed(rc, 35); }
    if ((rc = sys_close(h))) return failed(rc, 36);
    int status = check_file(path, key, &found);
    if (status) return status;
    if (found != at) return 37;
    if (!below(4) && (status = copy(path, third, key, at)) && status != SHORT) return status;
    if (below(2)) {
        if ((rc = sys_rename(path, other))) return failed(rc, 38);
        if ((rc = sys_open(path, OPEN_READ)) != E_NOENT) return failed(rc, 39);
        if ((status = check_file(other, key, &found))) return status;
        if (found != at) return 40;
    } else if (below(2)) {
        if ((rc = sys_remove(path))) return failed(rc, 41);
    }
    return at < size || status == SHORT ? SHORT : 0;
}
static int mix(uint64_t steps) {
    struct file_stat s;
    bool disk = sys_stat("/lab", &s) == 0, lacked = false;
    while (steps--) {
        int rc = 0;
        switch (below(disk ? 8 : 5)) {
        case 0: case 1: rc = memory(); break;
        case 2: case 3: rc = stream(); break;
        case 4: sys_sleep(below(4)); break;
        default: rc = file();
        }
        if (rc == SHORT) lacked = true; else if (rc) return rc;
    }
    if (!below(3)) sys_spawn(SELF, "nap 5");                        /* an orphan for the kernel to collect */
    return lacked ? SHORT : 0;
}
/* Check every file in /lab, and delete it unless keep is set. ".new-" files are what a stopped cp leaves behind. */
static int sweep(bool keep) {
    struct dirent d;
    char path[48];
    uint64_t files = 0, size, bytes = 0, others = 0;
    int64_t rc;
    while ((rc = sys_list("/lab", keep ? files + others : others, &d)) == 1) {
        uint64_t key = 0, n = 0;
        for (; n < 8 && ((d.name[n] >= '0' && d.name[n] <= '9') || (d.name[n] >= 'a' && d.name[n] <= 'f')); n++)
            key = key << 4 | (uint64_t)(d.name[n] <= '9' ? d.name[n] - '0' : d.name[n] - 'a' + 10);
        add_text(add_text(path, "/lab/"), d.name);
        bool ours = n == 8 && d.name[8] == '.' && d.name[9] >= 'a' && d.name[9] <= 'c' && !d.name[10] && d.type == FILE_REGULAR;
        if (!ours) {
            if (d.type != FILE_REGULAR || d.name[0] != '.' || sys_remove(path)) { others++; if (d.name[0] != '.') return 49; }
            continue;
        }
        int status = check_file(path, key, &size);
        if (status) return status;
        if (size != d.size) return 42;
        if (!keep && (rc = sys_remove(path))) return failed(rc, 43);
        files++;
        bytes += size;
    }
    say("LAB-SWEEP: ", files, bytes, keep);
    return rc ? failed(rc, 44) : 0;
}

/* ---- saves that must survive ----
 * /save/s0 to s5 are replaced over and over: write /save/new, close, rename. Every version has a
 * number, and a file starts with its slot, version and size. SAVED is printed only after the
 * kernel has said that the change is permanent, so whatever happens next must not undo it. */
static uint64_t save_seed;
static uint64_t slot_key(uint64_t version, uint64_t slot) { return version * 8 + slot; }
static void slot_path(char *path, uint64_t slot) { add_number(add_text(path, "/save/s"), slot); }
static void header(char *to, uint64_t slot, uint64_t version, uint64_t size) {
    for (int i = 0; i < 32; i++) to[i] = ' ';
    char *end = add_number(add_text(add_number(add_text(add_number(to, slot), " "), version), " "), size);
    *end = ' ';
}
static uint8_t save_byte(const char *head, uint64_t key, uint64_t at) { return at < 32 ? (uint8_t)head[at] : pattern(key, at); }
static bool save_one(uint64_t version) {
    rng = save_seed ^ version * 1000003;                            /* the host can work out the same choices */
    uint64_t slot = below(SLOTS), size = 32 + below(below(4) ? 6000 : 70000);
    char head[33], path[32];
    struct file_stat s;
    int step = 1;
    slot_path(path, slot);
    header(head, slot, version, size);
    int64_t h = sys_open("/save/new", OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE), rc = h;
    if (h >= 0) {
        for (uint64_t at = 0; at < size && rc >= 0;) {
            uint64_t n = size - at < sizeof buf ? size - at : sizeof buf;
            for (uint64_t i = 0; i < n; i++) buf[i] = save_byte(head, slot_key(version, slot), at + i);
            rc = sys_hwrite(h, buf, n);
            if (rc > 0) at += (uint64_t)rc; else if (!rc) rc = E_NOSPC;
        }
        if (rc < 0) step = 2;
        int64_t closed = sys_close(h);      /* the first promise: this fails when the disk has failed */
        if (rc >= 0 && closed) { step = 5; rc = closed; }
        if (rc >= 0 && ((rc = sys_stat("/save/new", &s)) < 0 || s.size != size)) { step = 3; if (!rc) rc = E_IO; }
        if (rc >= 0 && (rc = sys_rename("/save/new", path)) < 0) step = 4;
    }
    if (rc < 0) { say("LAB-LOST: ", slot, version, (uint64_t)step * 100 + (uint64_t)-rc); return false; }
    say("LAB-SAVED: ", slot, version, size);
    return true;
}
static int save(uint64_t count) {
    uint64_t newest = 0;
    int bad = 0, lost = 0;
    int64_t rc = sys_mkdir("/save");
    if (rc && rc != E_EXIST) { print("LAB-SAVE: no usable disk\n"); return SHORT; }
    for (uint64_t slot = 0; slot < SLOTS; slot++) {
        char path[32], head[33];
        slot_path(path, slot);
        int64_t h = sys_open(path, OPEN_READ), n;
        if (h == E_NOENT) continue;
        uint64_t at = 0, version = 0, size = 0;
        bool ok = h >= 0;
        while (ok && (n = sys_read(h, buf, sizeof buf)) > 0) {
            if (!at) {
                const char *p = (const char *)buf;
                ok = n >= 32 && number(&p) == slot;
                version = number(&p);
                size = number(&p);
                header(head, slot, version, size);
            }
            for (int64_t i = 0; i < n; i++, at++) ok = ok && buf[i] == save_byte(head, slot_key(version, slot), at);
        }
        if (h >= 0) sys_close(h);
        ok = ok && !n && at == size;
        say(ok ? "LAB-FOUND: " : "LAB-BROKEN: ", slot, version, at);
        bad += !ok;
        if (version > newest) newest = version;
    }
    for (uint64_t i = 1; i <= count && lost < 3; i++) lost += !save_one(newest + i);
    return bad ? 50 : lost ? SHORT : 0;
}

int main(const char *arg, uint64_t leftovers) {
    if (leftovers) return 1;
    if (command(&arg, "exit")) return 0;
    if (command(&arg, "nap")) { sys_sleep(number(&arg)); return 0; }
    if (command(&arg, "calls")) { for (uint64_t n = number(&arg); n; n--) sys_getpid(); return 0; }
    if (command(&arg, "sweep")) return sweep(false);
    if (command(&arg, "keep")) return sweep(true);
    if (command(&arg, "source")) { uint64_t key = number(&arg); rng = key; return source(key, number(&arg)); }
    if (command(&arg, "mix")) { rng = number(&arg); return mix(number(&arg)); }
    if (command(&arg, "stream")) { rng = number(&arg); return stream(); }
    if (command(&arg, "save")) { save_seed = number(&arg); return save(number(&arg)); }
    return 2;
}
