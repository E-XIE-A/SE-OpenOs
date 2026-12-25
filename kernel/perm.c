/* Permission sets, path rules, the table of system calls and the quotas per process tree. */
#include "perm.h"
#include "perm_crypto.h"
#include "file.h"
#include "fs.h"

/* ---- sets ---- */
#define EVERYWHERE { "/", PERM_FILES }
static const struct perm_set full = { PERM_ALL, MAX_HANDLES * MAX_PROCS, PERM_UNLIMITED, 1, { EVERYWHERE } };
static const struct perm_set minimal = { PERM_CONSOLE, 0, 0, 0, { { "", 0 } } };
const struct perm_set *perm_full(void) { return &full; }
const struct perm_set *perm_minimal(void) { return &minimal; }

/* What each program of the system gets at most: perm_programs.h. */
enum {
#define P(name, permissions, folder, rights) line_##name,
#include "perm_programs.h"
    LINES
};
static const struct { const char *name; struct perm_set set; } lines[] = {
#define P(name, permissions, folder, rights) \
    { #name, { permissions, rights ? 24 : 0, (rights) & PERM_FILES_WRITE ? PERM_UNLIMITED : 0, rights ? 1 : 0, { { folder, rights } } } },
#include "perm_programs.h"
};
bool perm_builtin(const char *name, struct perm_set *out) {
    *out = minimal;
    for (int i = 0; i < LINES; i++) if (streq(lines[i].name, name)) { *out = lines[i].set; return true; }
    return false;
}
/* The programs for the disk that were made by the same build: their hash and their line above. */
static const struct { uint16_t line; uint8_t hash[32]; } known[] = {
#include "perm_known.h"
};
bool perm_known(const uint8_t *image, size_t size, const char *file_name, struct perm_manifest *out) {
    uint8_t hash[32];
    memset(out, 0, sizeof *out);
    perm_sha256(image, size, hash);
    for (unsigned i = 0; i < sizeof known / sizeof *known; i++) {
        /* The name counts too, or somebody could put "rm" in the place of "ls". */
        const char *name = lines[known[i].line].name;
        bool same = streq(name, file_name);
        for (int k = 0; k < 32; k++) same = same && hash[k] == known[i].hash[k];
        if (!same) continue;
        for (int k = 0; name[k]; k++) out->name[k] = name[k];
        out->wants = lines[known[i].line].set;
        out->known = true;
        return true;
    }
    return false;
}

/* Paths have no empty, "." or ".." parts (fs_path_ok) and SEFS has no links, so comparing names is enough. */
bool perm_path_covers(const char *directory, const char *path) {
    if (!directory[1]) return true;         /* "/" */
    while (*directory && *directory == *path) { directory++; path++; }
    return !*directory && (!*path || *path == '/');
}
static bool allows(const struct perm_set *set, const char *path, uint32_t rights, bool below) {
    if (!rights) return true;
    if ((rights & ~set->bits) || !fs_path_ok(path)) return false;
    /* The programs of the system: a shell session or an editor cannot change them. */
    if ((rights & PERM_FILES_WRITE) && !(set->bits & PERM_SYSTEM) && (perm_path_covers("/bin", path) || perm_path_covers("/apps", path))) return false;
    /* The audit files: written only by the kernel itself. */
    if (perm_path_covers("/audit", path) && ((rights & PERM_FILES_WRITE) || !(set->bits & PERM_INSPECT))) return false;
    uint32_t found = 0;
    for (uint32_t i = 0; i < set->path_count; i++) {
        const struct perm_path *p = &set->path[i];
        if (below && path[1] && streq(p->path, path)) continue;     /* the root itself is refused by fs.c */
        if (perm_path_covers(p->path, path)) found |= p->rights;
    }
    return (found & rights) == rights;
}
bool perm_allows(const struct perm_set *set, const char *path, uint32_t rights) { return allows(set, path, rights, false); }

static uint32_t least(uint32_t a, uint32_t b) { return a < b ? a : b; }
static void add_path(struct perm_set *to, const struct perm_path *p, uint32_t rights) {
    rights &= to->bits;
    if (!rights) return;
    for (uint32_t i = 0; i < to->path_count; i++)
        if (streq(to->path[i].path, p->path)) { to->path[i].rights |= rights; return; }
    if (to->path_count == PERM_PATHS) return;                       /* no room: the result is smaller, never larger */
    to->path[to->path_count] = *p;
    to->path[to->path_count++].rights = rights;
}
void perm_intersect(struct perm_set *to, const struct perm_set *limit) {
    struct perm_set old = *to;
    memset(to, 0, sizeof *to);
    to->bits = old.bits & limit->bits;
    to->open_files = least(old.open_files, limit->open_files);
    to->disk_kib = least(old.disk_kib, limit->disk_kib);
    for (uint32_t i = 0; i < old.path_count; i++)
        for (uint32_t k = 0; k < limit->path_count; k++) {
            const struct perm_path *a = &old.path[i], *b = &limit->path[k];
            /* What two directories have in common is the inner one, if one is inside the other. */
            if (perm_path_covers(a->path, b->path)) add_path(to, b, a->rights & b->rights);
            else if (perm_path_covers(b->path, a->path)) add_path(to, a, a->rights & b->rights);
        }
}

/* ---- checks for the current process ---- */
static const char *name_of(uint32_t bits) {
    static const char *const names[] = {"files-read", "files-write", "spawn", "console", "screen", "network", "inspect", "system"};
    for (int i = 0; i < 8; i++) if (bits >> i & 1) return names[i];
    return "nothing";
}
void perm_print(const struct perm_set *set) {
    for (uint32_t bit = 1; bit < PERM_ALL; bit <<= 1) if (set->bits & bit) kprintf(" %s", name_of(bit));
    if (!set->bits) kprintf(" none");
    for (uint32_t i = 0; i < set->path_count; i++)
        kprintf(" %s%s:%s", set->path[i].rights & PERM_FILES_READ ? "r" : "", set->path[i].rights & PERM_FILES_WRITE ? "w" : "", set->path[i].path);
    kprintf("\n");
}
bool perm_check(uint32_t bits) {
    struct process *p = current_process();
    if (!p) return true;
    struct perm_state *s = process_perms(p);
    uint32_t missing = bits & ~s->own.bits;
    if (missing) {
        perm_audit(AUDIT_DENIED, process_tree(p), process_pid(p), "%s: no permission: %s", process_name(p), name_of(missing));
        return false;
    }
    uint32_t news = bits & (PERM_NETWORK | PERM_SCREEN | PERM_SYSTEM) & ~s->noted;  /* the first use of each */
    if (news) {
        s->noted |= news;
        perm_audit(AUDIT_USE, process_tree(p), process_pid(p), "%s: uses %s", process_name(p), name_of(news));
    }
    return true;
}
static bool check_path(const char *path, uint32_t rights, bool below) {
    struct process *p = current_process();
    if (!p || allows(&process_perms(p)->own, path, rights, below)) return true;
    perm_audit(AUDIT_DENIED, process_tree(p), process_pid(p), "%s: %s %s", process_name(p),
               rights & PERM_FILES_WRITE ? "change" : "read", path);
    return false;
}
bool perm_check_path(const char *path, uint32_t rights) { return check_path(path, rights, false); }
bool perm_check_entry(const char *path, uint32_t rights) { return check_path(path, rights, true); }

/* What each system call needs before it even looks at its arguments. Calls whose need depends
 * on an argument are marked FREE and check it themselves: READ and WRITE (proc.c: the console),
 * OPEN and all paths (file.c), SPAWN of a file (proc.c). A call that is missing here is refused. */
#define LISTED 0x80000000u
#define FREE   LISTED
static const uint32_t needs[] = {
    [SYS_EXIT] = FREE, [SYS_WRITE] = FREE, [SYS_GETPID] = FREE, [SYS_YIELD] = FREE, [SYS_SLEEP] = FREE, [SYS_TICKS] = FREE,
    [SYS_SPAWN] = LISTED | PERM_SPAWN,
    [SYS_WAIT] = FREE, [SYS_KILL] = FREE,   /* own children only, and only PERM_SPAWN gives children */
    [SYS_MAP] = FREE, [SYS_UNMAP] = FREE, [SYS_INFO] = FREE, [SYS_READ] = FREE, [SYS_CLOSE] = FREE, [SYS_PIPE] = FREE,
    [SYS_PROCS] = LISTED | PERM_INSPECT, [SYS_LOG_READ] = LISTED | PERM_INSPECT,
    [SYS_FOREGROUND] = LISTED | PERM_CONSOLE,
    [SYS_OPEN] = FREE, [SYS_LIST] = LISTED | PERM_FILES_READ, [SYS_STAT] = LISTED | PERM_FILES_READ,
    [SYS_REMOVE] = LISTED | PERM_FILES_WRITE, [SYS_MKDIR] = LISTED | PERM_FILES_WRITE, [SYS_RENAME] = LISTED | PERM_FILES_WRITE,
    [SYS_APP_OPEN] = LISTED | PERM_SCREEN, [SYS_APP_DRAW] = LISTED | PERM_SCREEN, [SYS_APP_SIZE] = LISTED | PERM_SCREEN,
    [SYS_APP_TITLE] = LISTED | PERM_SCREEN, [SYS_APP_CLOSE] = LISTED | PERM_SCREEN, [SYS_APP_EVENT] = LISTED | PERM_SCREEN,
    [SYS_APP_NOTIFY] = LISTED | PERM_SCREEN, [SYS_APP_LOOK] = LISTED | PERM_SCREEN, [SYS_APP_WANTS] = LISTED | PERM_SCREEN,
    [SYS_APP_NOTES] = LISTED | PERM_SCREEN | PERM_INSPECT,  /* messages of all programs */
    [SYS_APP_STOP] = FREE,                  /* below its own children; anything else asks for PERM_SYSTEM (app_window.c) */
    /* Handles are not asked about again: whoever gets a connection from its parent may read and write it. */
    [SYS_NET_CONNECT] = LISTED | PERM_NETWORK, [SYS_NET_LISTEN] = LISTED | PERM_NETWORK, [SYS_NET_ACCEPT] = LISTED | PERM_NETWORK,
    [SYS_NET_UDP] = LISTED | PERM_NETWORK, [SYS_NET_SEND] = LISTED | PERM_NETWORK, [SYS_NET_RECEIVE] = LISTED | PERM_NETWORK,
    [SYS_NET_RESOLVE] = LISTED | PERM_NETWORK, [SYS_NET_PING] = LISTED | PERM_NETWORK, [SYS_NET_CONTROL] = LISTED | PERM_NETWORK,
    [SYS_NET_STATUS] = LISTED | PERM_INSPECT, [SYS_NET_LIST] = LISTED | PERM_INSPECT,          /* connections of all programs */
    [SYS_TIME] = FREE, [SYS_RANDOM] = FREE, [SYS_PERM_GET] = FREE, [SYS_PERM_DROP] = FREE,     /* own permissions, only downwards */
};
_Static_assert(sizeof needs / sizeof *needs == SYS_COUNT, "every system call needs a line in this table");
int perm_syscall(uint64_t nr) {
    if (nr >= SYS_COUNT) return 0;          /* answered with E_NOSYS */
    uint32_t need = needs[nr];
    if (!(need & LISTED)) { klog("perm: system call %lu has no rule, refused", nr); return E_PERM; }
    return perm_check(need & ~LISTED) ? 0 : E_PERM;
}

/* ---- quotas ---- */
static struct { uint64_t id, blocks, inodes; int members; } trees[MAX_PROCS];
static int tree_slot(uint64_t id) {
    for (int i = 0; i < MAX_PROCS; i++) if (trees[i].members && trees[i].id == id) return i;
    return -1;
}
void perm_tree_enter(uint64_t id) {
    uint64_t flags = irq_save();
    int i = tree_slot(id);
    for (int k = 0; i < 0; k++) if (!trees[k].members) { i = k; trees[k].id = id; trees[k].blocks = trees[k].inodes = 0; }
    trees[i].members++;                     /* there are as many slots as processes, so one was free */
    irq_restore(flags);
}
void perm_tree_leave(uint64_t id) {
    uint64_t flags = irq_save();
    int i = tree_slot(id);
    if (i >= 0 && !--trees[i].members) perm_audit_tree_ended(id);
    irq_restore(flags);
}
static void quota_reached(struct process *p, const char *what) {
    perm_audit(AUDIT_QUOTA, process_tree(p), process_pid(p), "%s: limit reached: %s", process_name(p), what);
}
bool perm_file_room(int in_tree) {
    struct process *p = current_process();
    if (!p) return true;
    if (in_tree < (int)least(process_perms(p)->own.open_files, 1u << 20)) return true;
    quota_reached(p, "open files");
    return false;
}
/* The rule: a tree can make the disk at most disk_kib fuller than it was. Deleting gives room
 * back, but never more than the tree has used. Each file also counts as one block. */
static uint64_t minus(uint64_t a, uint64_t b) { return a > b ? a - b : 0; }
uint32_t perm_disk_limit(void) {
    struct process *p = current_process();
    return p ? process_perms(p)->own.disk_kib : PERM_UNLIMITED;
}
void perm_disk_begin(struct perm_disk *d, uint32_t limit_kib) {
    struct process *p = current_process();
    struct fs_usage u;
    fs_usage(&u);
    *d = (struct perm_disk){ u.free_blocks, u.free_inodes, limit_kib != PERM_UNLIMITED };
    if (!p) return;
    int i = tree_slot(process_tree(p));
    uint64_t limit = limit_kib, blocks = PERM_KERNEL_BLOCKS, inodes = 1;
    if (d->limited) {
        limit /= SEFS_BLOCK / 1024;
        uint64_t b = minus(u.free_blocks, minus(limit, trees[i].blocks)), n = minus(u.free_inodes, minus(limit, trees[i].inodes));
        if (b > blocks) blocks = b;
        if (n > inodes) inodes = n;
    }
    fs_set_floor((uint32_t)blocks, (uint32_t)inodes);
}
void perm_disk_end(const struct perm_disk *d) {
    struct process *p = current_process();
    if (!p) return;
    bool hit = fs_set_floor(0, 0);
    struct fs_usage u;
    fs_usage(&u);
    int i = tree_slot(process_tree(p));
    if (!fs_mounted()) return;
    trees[i].blocks = minus(trees[i].blocks + d->blocks, u.free_blocks);
    trees[i].inodes = minus(trees[i].inodes + d->inodes, u.free_inodes);
    if (hit && d->limited) quota_reached(p, "disk space");
}

/* ---- system calls ---- */
static int64_t sys_random(uint64_t root, uint64_t to, uint64_t n, uint64_t flags) {
    uint8_t bytes[PERM_RANDOM_MAX];
    if (n > sizeof bytes || (flags & ~(uint64_t)PERM_RANDOM_STRONG)) return E_INVAL;
    if ((flags & PERM_RANDOM_STRONG) && !perm_random_strong()) return E_AGAIN;
    perm_random(bytes, n);
    bool ok = uvm_copy_out(root, to, bytes, n);
    memset(bytes, 0, sizeof bytes);
    return ok ? (int64_t)n : E_FAULT;
}
static int64_t sys_perm_get(struct process *p, uint64_t to) {
    struct perm_info info;
    memset(&info, 0, sizeof info);          /* no kernel values in the gaps */
    info.own = process_perms(p)->own;
    info.children = process_perms(p)->children;
    info.tree_files = (uint32_t)files_open_by(process_tree(p));
    info.tree_disk_kib = (uint32_t)(trees[tree_slot(process_tree(p))].blocks * (SEFS_BLOCK / 1024));
    return uvm_copy_out(process_root(p), to, &info, sizeof info) ? 0 : E_FAULT;
}
static int64_t sys_perm_drop(struct process *p, uint64_t keep, uint64_t upath, uint64_t who) {
    struct perm_state *s = process_perms(p);
    struct perm_set limit = full;
    if ((keep & ~(uint64_t)PERM_ALL) || who > PERM_DROP_CHILDREN) return E_INVAL;
    limit.bits = (uint32_t)keep;
    if (upath) {
        int rc = copy_user_string(limit.path[0].path, upath, PERM_PATH_MAX);
        if (rc) return rc;
        if (!fs_path_ok(limit.path[0].path)) return E_INVAL;
    }
    perm_intersect(&s->children, &limit);
    if (who == PERM_DROP_OWN) perm_intersect(&s->own, &limit);
    return 0;
}
int64_t perm_sys(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    struct process *p = current_process();
    switch (nr) {
    case SYS_RANDOM:    return sys_random(process_root(p), a0, a1, a2);
    case SYS_PERM_GET:  return sys_perm_get(p, a0);
    case SYS_PERM_DROP: return sys_perm_drop(p, a0, a1, a2);
    default:            return E_NOSYS;
    }
}
