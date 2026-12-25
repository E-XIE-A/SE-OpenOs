/* The emulator as a program for Linux, for tests. Its serial port is standard input and output.
 *
 *   emu [--kernel FILE] [--append TEXT] [--disk FILE] [--ram MIB] [--no-screen] [--no-input] [--no-random]
 *       [--icount NS] [--seed N] [--stats] [--seconds N] and any number of steps, done in this order:
 *       --wait TEXT  --serial TEXT  --keys TEXT  --taps X,Y[;X,Y...]  --pause MS  --screendump FILE
 *
 * It also understands the options of qemu-system-aarch64 that tests/run_kernel_qemu.py uses, and the
 * few QMP commands of tests/screen_qemu.py, so that the same tests can run on both. */
#define _GNU_SOURCE
#include "../emu/emu.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static void die(const char *what, const char *more) {
    fprintf(stderr, "emu: %s%s%s\n", what, more ? ": " : "", more ? more : "");
    exit(2);
}

/* ---- what the emulator asks for ---- */
static uint64_t seed;
static bool fixed;
uint64_t host_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
uint64_t host_utc(void) { return fixed ? 1767225600 : (uint64_t)time(NULL); }
void host_random(uint8_t *to, uint32_t n) {
    if (!fixed) { if (getrandom(to, n, 0) != (ssize_t)n) die("no random numbers", NULL); return; }
    while (n--) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; *to++ = (uint8_t)(seed >> 24); }
}
static uint8_t out[1 << 16];                /* printed since the last write */
static unsigned out_n;
static char *said;                          /* everything the guest has printed */
static size_t said_n, said_room, looked;
static void flush_out(void) {
    for (unsigned done = 0; done < out_n;) {
        ssize_t n = write(1, out + done, out_n - done);
        if (n <= 0) break;
        done += (unsigned)n;
    }
    out_n = 0;
}
void host_serial(uint8_t c) {
    if (out_n == sizeof out) flush_out();
    out[out_n++] = c;
    if (c == '\r') return;
    if (said_n + 1 >= said_room) {
        said_room = said_room ? 2 * said_room : 1 << 16;
        if (!(said = realloc(said, said_room))) die("out of memory", NULL);
    }
    said[said_n++] = (char)c;
    said[said_n] = '\0';
}
static uint8_t *disk;
static uint64_t disk_size;
static int disk_file = -1;
static bool disk_read_only;
static uint64_t flushes;
static bool save(void) {
    bool good = true;
    for (uint64_t b = 0; b * EMU_BLOCK < disk_size; b++) {
        if (!emu_disk_dirty(b)) continue;
        uint64_t n = disk_size - b * EMU_BLOCK < EMU_BLOCK ? disk_size - b * EMU_BLOCK : EMU_BLOCK;
        if (pwrite(disk_file, disk + b * EMU_BLOCK, n, (off_t)(b * EMU_BLOCK)) != (ssize_t)n) good = false;
        emu_disk_clean(b);
    }
    return good;
}
void host_disk_flush(void) { flushes++; emu_disk_flushed(save()); }

/* ---- keys ---- */
static const struct { const char *name; uint8_t code; } names[] = {
    {"esc", 1}, {"minus", 12}, {"equal", 13}, {"backspace", 14}, {"tab", 15}, {"bracket_left", 26}, {"bracket_right", 27}, {"ret", 28},
    {"ctrl", 29}, {"semicolon", 39}, {"apostrophe", 40}, {"grave_accent", 41}, {"shift", 42}, {"backslash", 43}, {"comma", 51}, {"dot", 52},
    {"slash", 53}, {"shift_r", 54}, {"alt", 56}, {"spc", 57}, {"caps_lock", 58}, {"f1", 59}, {"f2", 60}, {"f3", 61}, {"f4", 62}, {"f5", 63},
    {"f6", 64}, {"f7", 65}, {"f8", 66}, {"f9", 67}, {"f10", 68}, {"f11", 87}, {"f12", 88}, {"ctrl_r", 97}, {"alt_r", 100}, {"home", 102},
    {"up", 103}, {"pgup", 104}, {"left", 105}, {"right", 106}, {"end", 107}, {"down", 108}, {"pgdn", 109}, {"insert", 110}, {"delete", 111}, {"meta_l", 125}, {"menu", 139},
};
static unsigned key_code(const char *s, size_t n) {
    static const char rows[] = "\0\0" "1234567890\0\0\0\0" "qwertyuiop\0\0\0\0" "asdfghjkl\0\0\0\0\0" "zxcvbnm";
    if (n == 1) for (unsigned i = 2; i < sizeof rows - 1; i++) if (rows[i] && rows[i] == *s) return i;
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) if (strlen(names[i].name) == n && !memcmp(names[i].name, s, n)) return names[i].code;
    return 0;
}
/* Keys go down and up at their own time: a queue of moments. */
static struct later { uint64_t at; unsigned code; bool down; } later[4096];
static unsigned later_first, later_end;
static uint64_t last_key;
static void press(const unsigned *codes, int n, uint64_t hold) {
    uint64_t t = host_ns();
    if (t < last_key) t = last_key;
    for (int i = 0; i < n; i++) later[later_end++ % 4096] = (struct later){ t, codes[i], true };
    for (int i = n; i-- > 0;) later[later_end++ % 4096] = (struct later){ t + hold, codes[i], false };
    last_key = t + hold + 1000000;
}
static void type(char c) {
    static const char shifted[] = "!@#$%^&*()_+{}|:\"~<>?", base[] = "1234567890-=[]\\;'`,./";
    static const struct { char c; const char *name; } others[] = { {' ', "spc"}, {'\n', "ret"}, {'\b', "backspace"}, {'\t', "tab"}, {'-', "minus"},
        {'=', "equal"}, {',', "comma"}, {'.', "dot"}, {'/', "slash"}, {';', "semicolon"}, {'\'', "apostrophe"}, {'[', "bracket_left"},
        {']', "bracket_right"}, {'\\', "backslash"}, {'`', "grave_accent"}, {27, "esc"} };
    unsigned codes[2];
    int n = 0;
    const char *s = c ? strchr(shifted, c) : NULL;
    if (s) { codes[n++] = 42; c = base[s - shifted]; }
    if (c >= 'A' && c <= 'Z') { codes[n++] = 42; c = (char)(c + 32); }
    if (c == 3) { codes[n++] = 29; c = 'c'; }
    codes[n] = key_code(&c, 1);
    for (unsigned i = 0; i < sizeof others / sizeof *others; i++) if (others[i].c == c) codes[n] = key_code(others[i].name, strlen(others[i].name));
    if (codes[n]) press(codes, n + 1, 15000000);
}

/* ---- the picture ---- */
static bool screendump(const char *path) {
    struct emu_picture p;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    if (emu_picture(&p)) {
        fprintf(f, "P6\n%u %u\n255\n", p.width, p.height);
        for (uint32_t y = 0; y < p.height; y++) for (uint32_t x = 0; x < p.width; x++) {
            const uint8_t *q = p.pixels + (size_t)y * p.stride + 4 * (size_t)x;
            fputc(q[2], f); fputc(q[1], f); fputc(q[0], f);
        }
    } else fprintf(f, "P6\n1 1\n255\n%c%c%c", 0, 0, 0);
    return !fclose(f);
}

/* ---- QMP, as far as the tests use it ---- */
static int listener = -1, control = -1;
static unsigned abs_x = 16384, abs_y = 16384;
static bool button;
static void say(const char *s) { if (write(control, s, strlen(s)) < 0) { close(control); control = -1; } }
static const char *after(const char *s, const char *end, const char *what) {
    const char *p = s ? memmem(s, (size_t)(end - s), what, strlen(what)) : NULL;
    return p ? p + strlen(what) : NULL;
}
static void command(const char *line, size_t n) {
    const char *end = line + n, *name = after(line, end, "\"execute\"");
    if (name) name = after(name, end, "\"");
    if (!name) return;
    if (!strncmp(name, "send-key\"", 9)) {
        unsigned codes[8];
        int count = 0;
        for (const char *p = line; (p = after(p, end, "\"data\"")) && count < 8;) {
            const char *a = after(p, end, "\""), *b = a ? memchr(a, '"', (size_t)(end - a)) : NULL;
            if (!b) break;
            if ((codes[count] = key_code(a, (size_t)(b - a)))) count++;
            else fprintf(stderr, "emu: no key %.*s\n", (int)(b - a), a);
            p = b;
        }
        const char *hold = after(line, end, "\"hold-time\"");
        press(codes, count, (hold ? strtoull(hold + strspn(hold, ": "), NULL, 10) : 100) * 1000000);
    } else if (!strncmp(name, "input-send-event\"", 17)) {
        for (const char *p = line; (p = after(p, end, "\"type\""));) {
            const char *kind = after(p, end, "\""), *value = after(p, end, "\"value\""), *axis = after(p, end, "\"axis\"");
            const char *down = after(p, end, "\"down\""), *stop = after(p, end, "}}");
            if (!kind || !stop) break;
            long v = value && value < stop ? strtol(value + strspn(value, ": "), NULL, 10) : 0;
            if (!strncmp(kind, "abs", 3) && axis && axis < stop) *(strcspn(axis, "x") < strcspn(axis, "y") ? &abs_x : &abs_y) = (unsigned)v;
            if (!strncmp(kind, "btn", 3) && down && down < stop && after(p, stop, "\"left\"")) button = down[strspn(down, ": ")] == 't';
            p = stop;
        }
        emu_pointer(abs_x, abs_y, button);
    } else if (!strncmp(name, "screendump\"", 11)) {
        const char *a = after(line, end, "\"filename\"");
        a = a ? after(a, end, "\"") : NULL;
        const char *b = a ? memchr(a, '"', (size_t)(end - a)) : NULL;
        char path[4096];
        if (!b || (size_t)(b - a) >= sizeof path) return;
        memcpy(path, a, (size_t)(b - a));
        path[b - a] = '\0';
        if (!screendump(path)) { say("{\"error\": {\"class\": \"GenericError\", \"desc\": \"cannot write the file\"}}\r\n"); return; }
    } else if (!strncmp(name, "quit\"", 5)) { save(); exit(0); }
    say("{\"return\": {}}\r\n");
}
static void talk(void) {
    static char buffer[1 << 16];
    static size_t n;
    if (control < 0) {
        control = accept(listener, NULL, NULL);
        if (control < 0) return;
        fcntl(control, F_SETFL, O_NONBLOCK);
        n = 0;
        say("{\"QMP\": {\"version\": {}, \"capabilities\": []}}\r\n");
        return;
    }
    ssize_t got = read(control, buffer + n, sizeof buffer - 1 - n);
    if (got <= 0) { if (!got || errno != EAGAIN) { close(control); control = -1; } return; }
    n += (size_t)got;
    for (char *line; (line = memchr(buffer, '\n', n));) {
        size_t used = (size_t)(line - buffer) + 1;
        *line = '\0';
        command(buffer, used - 1);
        memmove(buffer, buffer + used, n -= used);
    }
    if (n == sizeof buffer - 1) n = 0;
}

/* ---- options ---- */
static struct step { const char *what, *value; } steps[256];
static int step, step_count;
static uint64_t pause_until;
static const char *serial_left;
static bool do_step(void) {                 /* true when this step is over */
    const char *what = steps[step].what, *value = steps[step].value;
    if (!strcmp(what, "wait")) {
        const char *hit = said ? strstr(said + looked, value) : NULL;
        if (hit) looked = (size_t)(hit - said) + strlen(value);
        return hit;
    }
    if (!strcmp(what, "pause")) {
        if (!pause_until) pause_until = host_ns() + strtoull(value, NULL, 10) * 1000000;
        if (host_ns() < pause_until) return false;
        pause_until = 0;
        return true;
    }
    if (!strcmp(what, "serial")) {
        if (!serial_left) serial_left = value;
        while (*serial_left && emu_serial_room()) emu_serial_in((uint8_t)(*serial_left == '\n' ? '\r' : *serial_left)), serial_left++;
        if (*serial_left) return false;
        serial_left = NULL;
        return true;
    }
    if (!strcmp(what, "keys")) { while (*value) type(*value++); return true; }
    if (later_first != later_end) return false;             /* the keys come first */
    if (!strcmp(what, "taps")) {            /* one at a time: down now, up after 60 ms, then on */
        static const char *left;
        static bool down;
        struct emu_picture p;
        if (pause_until && host_ns() < pause_until) return false;
        if (!left) left = value;
        char *rest;
        unsigned long x = strtoul(left, &rest, 10), y = *rest == ',' ? strtoul(rest + 1, &rest, 10) : 0;
        if (!emu_picture(&p)) return true;
        down = !down;
        emu_pointer((unsigned)((x * 32768 + p.width - 1) / p.width), (unsigned)((y * 32768 + p.height - 1) / p.height), down);
        pause_until = host_ns() + 60000000;
        if (down) return false;
        left = *rest == ';' ? rest + 1 : NULL;
        return !left;
    }
    if (!screendump(value)) die("cannot write", value);
    return true;
}
static uint8_t *read_file(const char *path, size_t *n) {
    int f = open(path, O_RDONLY);
    struct stat s;
    if (f < 0 || fstat(f, &s)) die("cannot read", path);
    uint8_t *data = malloc((size_t)s.st_size + 1);
    for (size_t at = 0; at < (size_t)s.st_size;) {
        ssize_t got = read(f, data + at, (size_t)s.st_size - at);
        if (got <= 0) die("cannot read", path);
        at += (size_t)got;
    }
    close(f);
    *n = (size_t)s.st_size;
    return data;
}
static bool starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

int main(int argc, char **argv) {
    static char drive[4096];
    struct emu_config c = { .screen = true, .keyboard = true, .tablet = true, .random = true, .append = "" };
    const char *kernel = "kernel/kernel.elf", *disk_path = NULL;
    uint64_t ram_mib = 128, seconds = 0;
    bool stats = false, no_reboot = false;
    if (argc > 1 && !strcmp(argv[1], "--version")) { puts("SE OpenOS web emulator, native build"); return 0; }
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] != '-') c.screen = c.keyboard = c.tablet = c.random = false;   /* QEMU has them only if asked */
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--no-screen")) { c.screen = false; continue; }
        if (!strcmp(a, "--no-input")) { c.keyboard = c.tablet = false; continue; }
        if (!strcmp(a, "--no-random")) { c.random = false; continue; }
        if (!strcmp(a, "--stats")) { stats = true; continue; }
        if (!strcmp(a, "-no-reboot")) { no_reboot = true; continue; }
        if (!v) die("a value is missing after", a);
        i++;
        if (!strcmp(a, "--kernel") || !strcmp(a, "-kernel")) kernel = v;
        else if (!strcmp(a, "--append") || !strcmp(a, "-append")) c.append = v;
        else if (!strcmp(a, "--disk")) disk_path = v;
        else if (!strcmp(a, "--ram")) ram_mib = strtoull(v, NULL, 10);
        else if (!strcmp(a, "--icount")) c.icount = (uint32_t)strtoul(v, NULL, 10);
        else if (!strcmp(a, "--seed")) { fixed = true; seed = strtoull(v, NULL, 10) | 1; }
        else if (!strcmp(a, "--seconds")) seconds = strtoull(v, NULL, 10);
        else if (starts(a, "--") && step_count < 256 && (!strcmp(a, "--wait") || !strcmp(a, "--serial") || !strcmp(a, "--keys") || !strcmp(a, "--taps") || !strcmp(a, "--pause") || !strcmp(a, "--screendump")))
            steps[step_count++] = (struct step){ a + 2, v };
        else if (!strcmp(a, "-m")) ram_mib = strtoull(v, NULL, 10) * (v[strlen(v) - 1] == 'G' ? 1024 : 1);
        else if (!strcmp(a, "-icount")) c.icount = 1u << (starts(v, "shift=") ? strtoul(v + 6, NULL, 10) : 0);
        else if (!strcmp(a, "-device")) {
            if (starts(v, "ramfb")) c.screen = true;
            else if (starts(v, "virtio-keyboard-device")) c.keyboard = true;
            else if (starts(v, "virtio-tablet-device")) c.tablet = true;
            else if (starts(v, "virtio-rng-device")) c.random = true;
            else if (!starts(v, "virtio-blk-device")) die("this device is not emulated", v);
        } else if (!strcmp(a, "-drive")) {
            const char *file = strstr(v, "file=");
            size_t n = 0;
            if (!file) die("a drive without a file", v);
            for (file += 5; *file && n < sizeof drive - 1; file++) {        /* a comma in the name is written twice */
                if (*file == ',') { if (file[1] != ',') break; file++; }
                drive[n++] = *file;
            }
            if (starts(drive, "blkdebug:")) die("not emulated", drive);
            disk_path = drive;
            disk_read_only = strstr(v, "readonly=on");
        } else if (!strcmp(a, "-global")) {
            if (strstr(v, "force-legacy=true")) die("not emulated", v);
        } else if (!strcmp(a, "-qmp")) {
            const char *port = strrchr(v, ':');
            struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons((uint16_t)strtoul(port ? port + 1 : "0", NULL, 10)) };
            int yes = 1;
            listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
            if (bind(listener, (struct sockaddr *)&at, sizeof at) || listen(listener, 1)) die("cannot listen", v);
        } else if (!strcmp(a, "-M")) { if (strcmp(v, "virt")) die("this machine is not emulated", v); }
        else if (!strcmp(a, "-cpu")) { if (strcmp(v, "cortex-a76")) die("this processor is not emulated", v); }
        else if (strcmp(a, "-smp") && strcmp(a, "-display") && strcmp(a, "-monitor") && strcmp(a, "-serial") && strcmp(a, "-nic") && strcmp(a, "-object") && strcmp(a, "-name"))
            die("unknown option", a);
    }
    signal(SIGPIPE, SIG_IGN);
    c.elf = read_file(kernel, &c.elf_size);
    c.ram_size = ram_mib << 20;
    c.ram = mmap(NULL, c.ram_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (c.ram == MAP_FAILED) die("not enough memory", NULL);
    c.ram = (uint8_t *)(((uintptr_t)c.ram + 16383) & ~(uintptr_t)16383);        /* always aligned already, or nearly: */
    if (disk_path) {
        size_t n;
        disk_file = open(disk_path, disk_read_only ? O_RDONLY : O_RDWR);
        if (disk_file < 0) die("cannot open", disk_path);
        disk = read_file(disk_path, &n);
        disk_size = n;
        c.disk = disk;
        c.disk_size = n & ~(size_t)511;
        c.disk_read_only = disk_read_only;
    }
    const char *problem = emu_start(&c);
    if (problem) die(problem, NULL);

    struct termios was;
    bool terminal = !tcgetattr(0, &was);
    if (terminal) { struct termios raw = was; cfmakeraw(&raw); raw.c_oflag |= OPOST; tcsetattr(0, TCSANOW, &raw); }
    uint8_t in[256];
    unsigned in_at = 0, in_n = 0;
    bool closed = false;
    uint64_t start = host_ns(), busy = 0;
    enum emu_state state = EMU_BUSY;
    while (!seconds || host_ns() - start < seconds * 1000000000u) {
        uint64_t t = host_ns();
        state = emu_run(t + 5000000);
        busy += host_ns() - t;
        if (state == EMU_OFF || (state == EMU_RESET && no_reboot)) break;
        if (state == EMU_RESET) {
            save();
            memset(c.ram, 0, c.ram_size);
            if ((problem = emu_start(&c))) die(problem, NULL);
            continue;
        }
        flush_out();
        while (in_at < in_n && emu_serial_room()) emu_serial_in(in[in_at++]);
        uint64_t now = host_ns(), wake = state == EMU_IDLE ? emu_wake() : now;
        while (later_first != later_end && later[later_first % 4096].at <= now) {
            struct later *k = &later[later_first++ % 4096];
            emu_key(k->code, k->down);
            wake = now;
        }
        if (later_first != later_end && later[later_first % 4096].at < wake) wake = later[later_first % 4096].at;
        while (step < step_count && do_step()) { step++; wake = now; }
        if (step < step_count && wake > now + 10000000) wake = now + 10000000;
        struct pollfd wait[2] = { { closed || in_at < in_n ? -1 : 0, POLLIN, 0 }, { control >= 0 ? control : listener, POLLIN, 0 } };
        int ms = wake == ~0ull ? 1000 : wake > now ? (int)((wake - now) / 1000000) : 0;
        if (in_at < in_n && ms > 5) ms = 5;
        if (poll(wait, 2, ms) > 0) {
            if (wait[0].revents) {
                ssize_t n = read(0, in, sizeof in);
                if (n <= 0) closed = true;
                in_at = 0;
                in_n = n > 0 ? (unsigned)n : 0;
                if (terminal && n == 1 && in[0] == 29) break;       /* Ctrl+] ends it */
            }
            if (wait[1].revents) talk();
        } else if (wake > now && wake - now < 1000000) usleep((useconds_t)((wake - now) / 1000));
    }
    flush_out();
    while (step < step_count && !strcmp(steps[step].what, "screendump")) do_step(), step++;
    if (terminal) tcsetattr(0, TCSANOW, &was);
    if (disk && !disk_read_only) save();
    if (stats) {
        double s = (double)(host_ns() - start) / 1e9, b = (double)busy / 1e9;
        fprintf(stderr, "emu: %llu instructions in %.2f s, %.2f s of them running: %.0f million per second; %llu flushes\n",
                (unsigned long long)emu_instructions(), s, b, (double)emu_instructions() / b / 1e6, (unsigned long long)flushes);
    }
    if (step < step_count) { fprintf(stderr, "emu: never got to --%s %s\n", steps[step].what, steps[step].value); return 1; }
    return state == EMU_OFF || state == EMU_RESET || seconds ? 0 : 1;
}
