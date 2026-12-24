/* Permissions for the virtual laboratory (documentation/VIRTUAL-LAB.md).
 *
 *   run SEED DEPTH OPEN-FILES KIB COUNT (BITS N (PATH RIGHTS)...)...
 *
 * COUNT limits have been put on this program, by whoever started it or by itself; PATH is a number in lab_paths.h.
 * It may do what every single one of them allows. That is all this file knows: it asks for hundreds of things at
 * random and compares each answer. The kernel works differently (perm.c keeps one set and makes it smaller), so a
 * mistake in one of the two shows.
 *
 * Exit status: 0 = fine, 100 = no room, 200 + call = that call was allowed but must not be, 220 + call = refused
 * but must be allowed, 240 to 243 = see below. */
#include "lab_lib.h"
#include "lab_paths.h"
#define SELF "lab_rights"
#define NOWHERE 0xffffffffUL                /* a process number that nobody has */
#define UNKNOWN 1000                        /* the call was not made */
#define R PERM_FILES_READ
#define W PERM_FILES_WRITE
enum { WRONG_RIGHTS = 240, OVER_LIMIT, ODD, CHILD_LOST };
enum call { OPEN_R, OPEN_W, OPEN_RW, OPEN_NEW, STAT, LIST, MKDIR, REMOVE, RENAME, START, START_FILE, PROCS, KERNEL_LOG, CONNECT, LISTEN,
            NET_STATUS, NOTES, STOP, PRINT, CALLS };

struct limit { uint32_t bits, count; struct { uint32_t path, rights; } at[PERM_PATHS]; };
struct limits { uint32_t files, kib, count; struct limit list[6]; };
static struct limits own, children;         /* children: what we can still give away */
static uint64_t denied;                     /* the audit log must show as many, or say how many it left out */
static const char *const paths[LAB_PATH_COUNT] = { LAB_PATHS };

static bool covers(const char *directory, const char *path) {
    size_t n = 0;
    while (directory[n]) n++;
    if (n == 1) return true;                /* "/" */
    for (size_t i = 0; i < n; i++) if (directory[i] != path[i]) return false;
    return path[n] == '\0' || path[n] == '/';
}
static uint32_t bits(const struct limits *l) {
    uint32_t all = PERM_ALL;
    for (uint32_t i = 0; i < l->count; i++) all &= l->list[i].bits;
    return all;
}
/* entry: the thing itself is moved or deleted, so a right to exactly this directory is not enough. */
static bool allowed(const struct limits *l, const char *path, uint32_t rights, bool entry) {
    for (uint32_t right = R; right <= W; right <<= 1) {
        if (!(rights & right)) continue;
        for (uint32_t i = 0; i < l->count; i++) {
            const struct limit *one = &l->list[i];
            bool found = false;
            for (uint32_t k = 0; k < one->count; k++) {
                const char *directory = paths[one->at[k].path];
                if (entry && path[1] && same(directory, path)) continue;
                found = found || ((one->at[k].rights & right) && covers(directory, path));
            }
            if (!found || !(one->bits & right)) return false;
        }
    }
    if (covers("/audit", path)) return !(rights & W) && (bits(l) & PERM_INSPECT);
    if ((rights & W) && (covers("/bin", path) || covers("/apps", path))) return bits(l) & PERM_SYSTEM;
    return true;
}
/* Any place below one of the directories, or next to it, or itself. */
static void some_path(char *to) {
    static const char *const ends[] = { "", "", "/x", "/x", "/y", "x", "/x/y" };
    uint64_t at = below(LAB_PATH_COUNT);
    const char *end = ends[below(sizeof ends / sizeof *ends)];
    char *p = add_text(to, paths[at]);
    if (!at && *end == '/') end++;
    /* Of the system's own things only names that do not exist, so that being allowed does no harm. */
    if ((at == 6 || at == 0 || at == 8) && *end) p = add_text(p, *end == '/' ? "/lab-" : "lab-"), end += *end == '/';
    add_text(p, end);
}

/* ---- the calls ---- */
static uint32_t used_kib(void) { struct perm_info i; return sys_perm_get(&i) ? 0 : i.tree_disk_kib; }
static int64_t open_and_close(const char *path, uint64_t flags, int *problem) {
    static char block[IO_MAX];
    struct perm_info info;
    uint32_t before = used_kib();
    int64_t h = sys_open(path, flags);
    if (h < 0) return h;
    if (sys_perm_get(&info)) *problem = ODD;
    else if (info.tree_files > own.files) *problem = OVER_LIMIT;
    if (flags & OPEN_WRITE) for (uint64_t n = below(4); n; n--) if (sys_hwrite(h, block, sizeof block) < 0) break;
    sys_close(h);
    uint32_t after = used_kib();            /* deleting is always possible, growing only up to the limit */
    if (own.kib != PERM_UNLIMITED && after > before && after > own.kib) *problem = OVER_LIMIT;
    return 0;
}
static int64_t started(int64_t pid) {
    if (pid < 0) return pid;
    int64_t status = sys_wait(pid);
    return status < 0 ? status : 0;
}
static int64_t start_file(void) {           /* what it prints goes nowhere */
    int32_t end[2];
    int64_t rc = sys_pipe(end);
    if (rc) return UNKNOWN;
    int64_t pid = sys_spawn_io("/bin/calc", "1", -1, end[1]);
    sys_close(end[1]);
    sys_close(end[0]);
    return started(pid);
}
static bool system_folder(const char *path) { return same(path, "/bin") || same(path, "/etc"); }    /* the others still need them */
static int one_call(void) {
    char a[ARG_MAX], b[ARG_MAX];
    struct file_stat s;
    struct dirent d;
    struct proc_entry p;
    struct log_entry l;
    struct net_status n;
    struct app_note note;
    enum call call = (enum call)(below(3) ? below(START) : below(CALLS));
    int64_t rc = 0;
    int problem = 0;
    bool may;
    some_path(a);
    some_path(b);
    switch (call) {
    case OPEN_R:   may = allowed(&own, a, R, false); rc = open_and_close(a, OPEN_READ, &problem); break;
    case OPEN_W:   may = allowed(&own, a, W, false); rc = open_and_close(a, OPEN_WRITE | OPEN_CREATE, &problem); break;
    case OPEN_RW:  may = allowed(&own, a, R | W, false); rc = open_and_close(a, OPEN_READ | OPEN_WRITE | OPEN_CREATE, &problem); break;
    case OPEN_NEW: may = allowed(&own, a, W, false); rc = open_and_close(a, OPEN_WRITE | OPEN_CREATE | (below(2) ? OPEN_TRUNCATE : OPEN_APPEND), &problem); break;
    case STAT:     may = allowed(&own, a, R, false); rc = sys_stat(a, &s); break;
    case LIST:     may = allowed(&own, a, R, false); rc = sys_list(a, below(3), &d); break;
    case MKDIR:    may = allowed(&own, a, W, false); rc = sys_mkdir(a); break;
    case REMOVE:   may = allowed(&own, a, W, true); if (may && system_folder(a)) return 0; rc = sys_remove(a); break;
    case RENAME:   may = allowed(&own, a, R | W, true) && allowed(&own, b, W, true); if (may && system_folder(a)) return 0; rc = sys_rename(a, b); break;
    case START:    may = bits(&own) & PERM_SPAWN; rc = started(sys_spawn("lab_work", "exit")); break;
    case START_FILE: may = (bits(&own) & PERM_SPAWN) && allowed(&own, "/bin/calc", R, false); rc = start_file(); break;
    case PROCS:    may = bits(&own) & PERM_INSPECT; rc = sys_procs(below(20), &p); break;
    case KERNEL_LOG: may = bits(&own) & PERM_INSPECT; rc = sys_log_read(0, &l); break;
    case CONNECT:  may = bits(&own) & PERM_NETWORK; rc = sys_net_connect(0x7f000001u, 1, 50); if (rc >= 0) sys_close(rc); break;
    case LISTEN:   may = bits(&own) & PERM_NETWORK; rc = sys_net_listen((uint16_t)(40000 + below(9000))); if (rc >= 0) sys_close(rc); break;
    case NET_STATUS: may = bits(&own) & PERM_INSPECT; rc = sys_net_status(&n); break;
    case NOTES:    may = (bits(&own) & (PERM_SCREEN | PERM_INSPECT)) == (PERM_SCREEN | PERM_INSPECT); rc = syscall(SYS_APP_NOTES, 0, (uintptr_t)&note); break;
    case STOP:     may = bits(&own) & PERM_SYSTEM; rc = syscall(SYS_APP_STOP, NOWHERE, 0); break;
    default:       may = bits(&own) & PERM_CONSOLE; rc = sys_write("", 0); break;
    }
    if (problem) return problem;
    if (rc == UNKNOWN) return SHORT;
    denied += rc == E_PERM;
    if (may == (rc != E_PERM)) return 0;
    if (bits(&own) & PERM_CONSOLE) { char line[600]; add_text(add_text(add_text(add_text(add_text(line, "      "), a), " to "), b), "\n"); print(line); }
    return (may ? 220 : 200) + (int)call;
}

/* ---- the sets that the kernel shows ---- */
static bool shown(const struct perm_set *s, const struct limits *l) {
    if (s->bits != bits(l) || s->open_files != l->files || s->disk_kib != l->kib || s->path_count > PERM_PATHS) return false;
    for (int i = 0; i < LAB_PATH_COUNT; i++)
        for (uint32_t right = R; right <= W; right <<= 1) {
            bool there = false, should = bits(l) & right;
            for (uint32_t k = 0; k < s->path_count; k++) there = there || ((s->path[k].rights & right) && covers(s->path[k].path, paths[i]));
            for (uint32_t k = 0; k < l->count; k++) {
                bool found = false;
                for (uint32_t j = 0; j < l->list[k].count; j++) found = found || ((l->list[k].at[j].rights & right) && covers(paths[l->list[k].at[j].path], paths[i]));
                should = should && found;
            }
            if (there != should) return false;
        }
    return true;
}
static int look(void) {
    struct perm_info info;
    if (sys_perm_get(&info)) return ODD;
    return shown(&info.own, &own) && shown(&info.children, &children) ? 0 : WRONG_RIGHTS;
}

/* ---- giving up rights, and giving them away ---- */
static int drop(void) {
    if (own.count == 6 || children.count == 6) return 0;
    struct limit one = { .bits = (uint32_t)(below(2) ? PERM_ALL & ~(1u << below(8)) : next() & PERM_ALL), .count = 1 };
    bool with_path = below(2), only_children = below(2);
    one.at[0].path = (uint32_t)(with_path ? below(LAB_PATH_COUNT) : 0);
    one.at[0].rights = R | W;
    int64_t rc = sys_perm_drop(one.bits, with_path ? paths[one.at[0].path] : 0, only_children ? PERM_DROP_CHILDREN : PERM_DROP_OWN);
    if (rc) return ODD;
    children.list[children.count++] = one;
    if (!only_children) own.list[own.count++] = one;
    return look();
}
static int child(uint64_t depth) {
    char arg[ARG_MAX], *p = add_text(arg, "run ");
    if (!depth || !(bits(&own) & PERM_SPAWN)) return 0;
    uint64_t head[] = { next() >> 40, depth - 1, children.files, children.kib, children.count };
    for (int i = 0; i < 5; i++) p = add_text(add_number(p, head[i]), " ");
    for (uint32_t i = 0; i < children.count; i++) {
        p = add_text(add_number(add_text(add_number(p, children.list[i].bits), " "), children.list[i].count), " ");
        for (uint32_t k = 0; k < children.list[i].count; k++) p = add_text(add_number(add_text(add_number(p, children.list[i].at[k].path), " "), children.list[i].at[k].rights), " ");
    }
    int64_t pid = sys_spawn(SELF, arg);
    if (pid < 0) return scarce(pid) ? SHORT : pid == E_PERM ? 220 + START : ODD;
    int64_t status = sys_wait(pid);
    return status < 0 ? CHILD_LOST : status == STATUS_KILLED ? SHORT : (int)status;
}

int main(const char *arg, uint64_t leftovers) {
    if (leftovers || !command(&arg, "run")) return 2;
    rng = number(&arg);
    uint64_t depth = number(&arg);
    own.files = (uint32_t)number(&arg);
    own.kib = (uint32_t)number(&arg);
    own.count = (uint32_t)number(&arg);
    if (own.count > 6) return 2;
    for (uint32_t i = 0; i < own.count; i++) {
        struct limit *l = &own.list[i];
        l->bits = (uint32_t)number(&arg);
        l->count = (uint32_t)number(&arg);
        if (l->count > PERM_PATHS) return 2;
        for (uint32_t k = 0; k < l->count; k++) {
            l->at[k].path = (uint32_t)number(&arg);
            l->at[k].rights = (uint32_t)number(&arg);
            if (l->at[k].path >= LAB_PATH_COUNT) return 2;
        }
    }
    children = own;
    struct proc_info me;
    bool alone = !depth && !sys_info(&me) && !me.parent;        /* nobody else shares our place in the audit log */
    int status = look(), lacked = 0;
    for (uint64_t steps = 20 + below(60); steps && !status; steps--) {
        status = below(25) ? one_call() : below(2) ? drop() : child(depth);
        if (status == SHORT) { lacked = SHORT; status = 0; }
    }
    if (alone && (bits(&own) & PERM_CONSOLE)) say("LAB-DENIED: ", (uint64_t)sys_getpid(), denied, 0);
    return status ? status : lacked;
}
