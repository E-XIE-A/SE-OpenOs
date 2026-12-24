/* How fast is this system? Each line: what, a number, its unit. tests/performance.py reads them.
 *
 *   bench [TICKS]      each part takes 50 ticks of 10 ms unless told otherwise
 *
 * It works in /home/.bench and removes that at the end. Stopped halfway, it leaves the file there; the
 * next run removes it.
 *
 * In QEMU the numbers say as much about the PC as about the system. The first line is plain
 * calculation; comparing the others with it takes most of the PC out again. */
#include "../lib/tool.h"
#define USAGE "bench [TICKS]"
#define SCRATCH "/home/.bench"
#define SELF "/bin/bench"
enum { SMALL = 4096, CHUNK = 65536, BIG = 4 * CHUNK, PAGES = 16, PAGE = 16384 };

static uint8_t from[CHUNK], to[CHUNK];
static uint64_t length = 50, began;

static void begin(void) {                   /* at the start of a tick, so that the first one is whole */
    for (int64_t t = sys_ticks(); t == sys_ticks();) { }
    began = (uint64_t)sys_ticks();
}
static bool running(void) { return (uint64_t)sys_ticks() - began < length; }
static void report(const char *what, uint64_t amount, const char *unit) {
    uint64_t took = (uint64_t)sys_ticks() - began;
    tool_printf("%s %lu %s\n", what, amount * 100 / (took ? took : 1), unit);
    tool_flush(&tool_out);
}
static int failed(const char *what, int64_t rc) {
    tool_complain("bench", what, rc);
    sys_remove(SCRATCH);
    return tool_done(1);
}

static void calculate(void) {
    uint64_t x = 88172645463325252UL, n = 0;
    for (begin(); running(); n++) for (int i = 0; i < 10000; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; }
    __asm__ volatile("" : : "r"(x));      /* the result counts, so the compiler keeps the loop */
    report("calculate", n * 10, "thousand-steps/s");
}
static void copy(void) {
    uint64_t n = 0;
    for (begin(); running(); n++) for (int i = 0; i < 4; i++) { from[n % CHUNK]++; __builtin_memcpy(to, from, CHUNK); __asm__ volatile("" ::: "memory"); }
    report("copy", n * 4 * CHUNK / 1024, "KiB/s");
}
static void calls(void) {
    uint64_t n = 0;
    for (begin(); running(); n += 100) for (int i = 0; i < 100; i++) sys_getpid();
    report("system-call", n, "calls/s");
}
static int64_t memory(void) {
    uint64_t n = 0;
    for (begin(); running(); n += PAGES) {
        int64_t at = sys_map(PAGES), rc;
        if (at < 0) return at;
        for (int i = 0; i < PAGES; i++) *(volatile uint8_t *)(at + i * PAGE) = 1;
        if ((rc = sys_unmap(at, PAGES))) return rc;
    }
    report("memory", n, "pages/s");
    return 0;
}
static int64_t start(void) {                /* a program from the disk, checked and started, until it has ended */
    uint64_t n = 0;
    for (begin(); running(); n++) {
        int64_t pid = sys_spawn(SELF, "nothing"), rc;
        if (pid < 0) return pid;
        if ((rc = sys_wait(pid))) return rc < 0 ? rc : E_IO;
    }
    report("start", n, "programs/s");
    return 0;
}
static int64_t through(int64_t in, int64_t out, size_t n) {      /* n bytes into one end and out of another */
    int64_t rc = sys_hwrite(in, from, n);
    if (rc != (int64_t)n) return rc < 0 ? rc : E_IO;
    for (size_t have = 0; have < n; have += (size_t)rc) if ((rc = sys_read(out, to, n - have)) <= 0) return rc ? rc : E_IO;
    return 0;
}
static int64_t pipes(void) {
    int32_t there[2], back[2];              /* 0 reads, 1 writes */
    int64_t rc = sys_pipe(there), pid;
    uint64_t n = 0;
    if (rc) return rc;
    for (begin(); running(); n++) if ((rc = through(there[1], there[0], SMALL))) return rc;
    report("pipe", n * SMALL / 1024, "KiB/s");
    if ((rc = sys_pipe(back))) return rc;
    if ((pid = sys_spawn_io(SELF, "answer", there[0], back[1])) < 0) return pid;
    sys_close(there[0]); sys_close(back[1]);
    for (n = 0, begin(); running(); n++) if ((rc = through(there[1], back[0], 1))) return rc;
    report("talk", n, "answers/s");         /* there and back between two programs */
    sys_close(there[1]); sys_close(back[0]);
    return sys_wait(pid);
}
static int64_t write_file(size_t size) {
    int64_t h = sys_open(SCRATCH, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE), rc = 0;
    if (h < 0) return h;
    for (size_t done = 0; done < size && rc >= 0; done += (size_t)rc) rc = sys_hwrite(h, from, size - done < CHUNK ? size - done : CHUNK);
    int64_t closed = sys_close(h);
    return rc < 0 ? rc : closed;
}
static int64_t files(void) {
    int64_t rc;
    uint64_t n = 0;
    for (begin(); running(); n++) if ((rc = write_file(BIG))) return rc;
    report("write", n * BIG / 1024, "KiB/s");
    for (n = 0, begin(); running();) {
        int64_t h = sys_open(SCRATCH, OPEN_READ);
        if (h < 0) return h;
        while ((rc = sys_read(h, to, CHUNK)) > 0) n += (uint64_t)rc;
        sys_close(h);
        if (rc) return rc;
    }
    report("read", n / 1024, "KiB/s");
    for (n = 0, begin(); running(); n++) if ((rc = sys_remove(SCRATCH)) || (rc = write_file(100))) return rc;
    report("files", n, "files/s");          /* removed and made again */
    return sys_remove(SCRATCH);
}

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, "nothing")) return 0;
    if (same(arg, "answer")) {
        uint8_t c;
        while (sys_read(0, &c, 1) == 1 && sys_hwrite(1, &c, 1) == 1) { }
        return 0;
    }
    if (*arg && (!tool_number(arg, 6000, &length) || !length)) return tool_usage(USAGE);
    int64_t rc;
    calculate();
    copy();
    calls();
    if ((rc = memory())) return failed("memory", rc);
    if ((rc = pipes())) return failed("pipe", rc);
    if ((rc = start())) return failed(SELF, rc);
    if ((rc = files())) return failed(SCRATCH, rc);
    return tool_done(0);
}
