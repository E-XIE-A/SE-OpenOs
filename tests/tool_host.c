/* Runs a program from kernel/user on Linux, with memory checks. Used by tests/test_tools.py.
 *
 *   PROGRAM IMAGE ARGUMENT < input > output
 *
 * System calls work on the real filesystem code (kernel/fs.c) with IMAGE as the disk, which is saved at
 * the end. openos.h is the real one, except that its svc instruction becomes a call to host_syscall.
 * Environment: FAIL=N:ERROR makes the Nth system call that can fail do so, FAIL=N:ERROR:M also the M-1
 * after it (COUNT=1 prints how many there were); TICKS sets the time; SPAWN=1 lets the shell "start" programs, which are only written to
 * standard error. The program must have closed every file it opened. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../kernel/fs.c"
#undef NAME_MAX
#define NAME_MAX 16

bool streq(const char *a, const char *b) { return !strcmp(a, b); }
void kprintf(const char *f, ...) { (void)f; }
int program_main(const char *arg, uint64_t leftovers);

/* Windows and pipes are in app_host.c, when a program with a window is tested. */
static void die(const char *why) { fprintf(stderr, "HOST: %s\n", why); abort(); }
__attribute__((weak)) int64_t host_more(uint64_t nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d) { (void)nr; (void)a; (void)b; (void)c; (void)d; die("system call not supported here"); return E_NOSYS; }
__attribute__((weak)) int64_t host_pipe_read(char *to, size_t n) { (void)to; (void)n; return E_BADH; }
__attribute__((weak)) int64_t host_pipe_write(const char *from, size_t n) { (void)from; (void)n; return E_BADH; }
__attribute__((weak)) int64_t host_ticks(void) { return getenv("TICKS") ? atoll(getenv("TICKS")) : 1234; }
__attribute__((weak)) bool host_pipes_may_stay;         /* the kernel closes them when a program ends */
__attribute__((weak)) int64_t host_time(void) { return getenv("TIME") ? atoll(getenv("TIME")) : 0; }

/* ---- the disk ---- */
static uint8_t *disk;
static size_t disk_size;
static const char *image;
bool blk_read_only(void) { return getenv("READ_ONLY") != NULL; }
uint64_t blk_sectors(void) { return disk_size / 512; }
int blk_read(uint64_t s, void *b, uint32_t n) { memcpy(b, disk + s * 512, n * 512ul); return 0; }
int blk_write(uint64_t s, const void *b, uint32_t n) { memcpy(disk + s * 512, b, n * 512ul); return 0; }
int blk_flush(void) { return 0; }

/* ---- handles, as in kernel/file.c and handle.c ---- */
enum kind { CLOSED, INPUT, OUTPUT, FILE_HANDLE, PIPE_IN, PIPE_OUT };
static struct { enum kind kind; uint32_t ino; uint64_t flags, at; } handles[8] = {{ .kind = INPUT }, { .kind = OUTPUT }};
static size_t mapped;                       /* pages */
static long calls, fail_at = -1, fail_count = 1;
static int fail_with;

static void end_run(int status) {
    int open = 0;
    for (int i = 2; i < 8; i++) if (handles[i].kind != CLOSED && !(host_pipes_may_stay && handles[i].kind != FILE_HANDLE)) { open++; if (handles[i].kind == FILE_HANDLE) fs_close(handles[i].ino); }
    if (open) { fprintf(stderr, "LEAK: %d open handles\n", open); status = 99; }
    if (getenv("COUNT")) fprintf(stderr, "CALLS %ld\n", calls);
    if (fs_mounted()) {
        fs_sync();
        FILE *f = fopen(image, "wb");
        if (!f || fwrite(disk, 1, disk_size, f) != disk_size || fclose(f)) abort();
    }
    exit(status);
}
static int new_handle(enum kind kind, uint32_t ino, uint64_t flags) {
    for (int i = 0; i < 8; i++) if (handles[i].kind == CLOSED) {
        handles[i].kind = kind; handles[i].ino = ino; handles[i].flags = flags; handles[i].at = 0;
        return i;
    }
    return E_LIMIT;
}
static const char *string(uint64_t p, size_t max) {     /* too long: the kernel refuses it */
    const char *s = (const char *)(uintptr_t)p;
    if (!s) die("null string");
    return strnlen(s, max) < max ? s : NULL;
}
static int64_t do_read(uint64_t h, char *buf, size_t n) {
    if (h < 8 && handles[h].kind == PIPE_IN) return host_pipe_read(buf, n);
    if (h >= 8 || (handles[h].kind != INPUT && !(handles[h].kind == FILE_HANDLE && handles[h].flags & OPEN_READ))) return E_BADH;
    if (n > 512) n = 512;
    if (handles[h].kind == INPUT) return read(0, buf, n);
    int64_t rc = fs_read(handles[h].ino, handles[h].at, buf, n);
    if (rc > 0) handles[h].at += rc;
    return rc;
}
static int64_t do_write(uint64_t h, const char *buf, size_t n) {
    if (h < 8 && handles[h].kind == PIPE_OUT) return host_pipe_write(buf, n);
    if (h >= 8 || (handles[h].kind != OUTPUT && !(handles[h].kind == FILE_HANDLE && handles[h].flags & OPEN_WRITE))) return E_BADH;
    if (n > IO_MAX) n = IO_MAX;
    if (handles[h].kind == OUTPUT) {
        int64_t rc = write(1, buf, n);
        return rc < 0 ? (errno == EPIPE ? E_PIPE : E_IO) : rc;
    }
    int64_t done = 0;
    while (done < (int64_t)n) {
        size_t part = n - done < 512 ? n - done : 512;
        if (handles[h].flags & OPEN_APPEND) handles[h].at = fs_size(handles[h].ino);
        int64_t rc = fs_write(handles[h].ino, handles[h].at, buf + done, part);
        if (rc <= 0) return done ? done : rc;
        done += rc;
        handles[h].at += rc;
        if (rc < (int64_t)part) break;
    }
    return done;
}

static bool fails(void) { long n = calls++; return fail_at >= 0 && n >= fail_at && n < fail_at + fail_count; }
bool host_memory_fails(void) { return fails(); }

/* ---- pretended programs ---- */
static int64_t status_of[4096];
static int next_pid = 100;
static int64_t spawn(uint64_t uname, uint64_t uarg, uint64_t in, uint64_t out) {
    const char *name = string(uname, PATH_MAX), *arg = string(uarg, ARG_MAX);
    if (!getenv("SPAWN")) return E_NOENT;
    if (!name || !arg || (name[0] != '/' && strlen(name) >= NAME_MAX)) return E_INVAL;
    if (!strcmp(name, "missing") || (!strcmp(name, "calc") && !getenv("ALL"))) return E_NOENT;
    if ((in != ~0ul && (in >= 8 || (handles[in].kind != INPUT && handles[in].kind != FILE_HANDLE && handles[in].kind != PIPE_IN)))
        || (out != ~0ul && (out >= 8 || (handles[out].kind != OUTPUT && handles[out].kind != FILE_HANDLE && handles[out].kind != PIPE_OUT)))) die("bad handle for spawn");
    static const char *const kinds[] = {"closed", "input", "output", "file", "pipe", "pipe"};
    fflush(stdout);
    fprintf(stderr, "START %s [%s] %s %s\n", name, arg, in == ~0ul ? "same" : kinds[handles[in].kind], out == ~0ul ? "same" : kinds[handles[out].kind]);
    status_of[next_pid % 4096] = !strcmp(name, "status") ? atoi(arg) : 0;
    return next_pid++;
}

int64_t host_syscall(uint64_t nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    char *p = (char *)(uintptr_t)b;
    const char *path;
    uint32_t ino;
    int64_t rc;
    int can_fail = nr == SYS_WRITE || nr == SYS_READ || nr == SYS_MAP || nr == SYS_SPAWN || nr == SYS_PIPE || (nr >= SYS_OPEN && nr <= SYS_STAT);
    if (can_fail && fails()) return fail_with;
    if (calls > 3000000) die("runs for ever");
    switch (nr) {
    case SYS_EXIT: end_run(a & 255);
    case SYS_WRITE: return do_write(a, p, c);
    case SYS_READ: return do_read(a, p, c);
    case SYS_CLOSE:
        if (a >= 8 || handles[a].kind == CLOSED) die("closing a handle that is not open");
        if (handles[a].kind == FILE_HANDLE) fs_close(handles[a].ino);
        handles[a].kind = CLOSED;
        return 0;
    case SYS_GETPID: return 7;
    case SYS_YIELD: case SYS_SLEEP: return 0;
    case SYS_TICKS: return host_ticks();
    case SYS_TIME: return a ? getenv("LOCAL_TIME") != NULL : host_time();
    case SYS_MAP: {
        if (!a || a > 240 - mapped) return a ? E_NOMEM : E_INVAL;
        static uint8_t *next;               /* 16 KiB pages with a gap after each area, as in the kernel */
        if (!next) next = (uint8_t *)(((uintptr_t)mmap(NULL, 1ul << 36, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0) + 16383) & ~16383ul);
        uint8_t *at = next;
        next += (a + 1) * USER_PAGE;
        if (mprotect(at, a * USER_PAGE, PROT_READ | PROT_WRITE)) die("mprotect");
        mapped += a;
        return (int64_t)(uintptr_t)at;
    }
    case SYS_UNMAP: mapped -= b; return mprotect((void *)(uintptr_t)a, b * USER_PAGE, PROT_NONE) ? E_INVAL : 0;
    case SYS_INFO: *(struct proc_info *)(uintptr_t)a = (struct proc_info){ .pid = 7, .pages = mapped + 12, .limit_pages = 256 }; return 0;
    case SYS_OPEN:
        if (!(path = string(a, PATH_MAX))) return E_INVAL;
        if ((rc = fs_open(path, b, &ino))) return rc;
        if ((rc = new_handle(FILE_HANDLE, ino, b)) < 0) fs_close(ino);
        return rc;
    case SYS_LIST: return (path = string(a, PATH_MAX)) ? fs_list(path, b, (struct dirent *)(uintptr_t)c) : E_INVAL;
    case SYS_REMOVE: return (path = string(a, PATH_MAX)) ? fs_remove(path) : E_INVAL;
    case SYS_MKDIR: return (path = string(a, PATH_MAX)) ? fs_mkdir(path) : E_INVAL;
    case SYS_STAT: return (path = string(a, PATH_MAX)) ? fs_stat(path, (struct file_stat *)(uintptr_t)b) : E_INVAL;
    case SYS_RENAME: return string(a, PATH_MAX) && string(b, PATH_MAX) ? fs_rename((const char *)(uintptr_t)a, (const char *)(uintptr_t)b) : E_INVAL;
    case SYS_SPAWN: return spawn(a, b, c, d);
    case SYS_WAIT:
        if (a < 100 || (int64_t)a >= next_pid || status_of[a % 4096] < 0) return E_CHILD;
        rc = status_of[a % 4096];
        status_of[a % 4096] = -1;
        return rc;
    case SYS_KILL: return a >= 100 && (int64_t)a < next_pid ? 0 : E_CHILD;
    case SYS_FOREGROUND: return 0;
    case SYS_PIPE: {
        int32_t *out = (int32_t *)(uintptr_t)a;
        if ((out[0] = new_handle(PIPE_IN, 0, 0)) < 0) return E_LIMIT;
        if ((out[1] = new_handle(PIPE_OUT, 0, 0)) < 0) { handles[out[0]].kind = CLOSED; return E_LIMIT; }
        return 0;
    }
    }
    return host_more(nr, a, b, c, d);
}
int main(int argc, char **argv) {
    if (argc != 3 || strlen(argv[2]) >= ARG_MAX) return 98;
    char *arg = strdup(argv[2]);            /* its own block, so that reading past the end is noticed */
    image = argv[1];
    FILE *f = fopen(image, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        disk_size = ftell(f);
        rewind(f);
        disk = malloc(disk_size);
        if (fread(disk, 1, disk_size, f) != disk_size) return 98;
        fclose(f);
        fs_mount();
    }
    if (getenv("FAIL")) sscanf(getenv("FAIL"), "%ld:%d:%ld", &fail_at, &fail_with, &fail_count);
    int status = program_main(arg, 0);
    free(arg);
    end_run(status);
}
