/* Open files and the file system calls. All calls into fs.c happen under the storage lock. */
#include "file.h"
#include "blk.h"
#include "fs.h"
#include "perm.h"

struct file { int refs; uint32_t ino; uint64_t flags, position, tree; uint32_t disk_kib; };      /* refs 0 = free */
static struct file files[MAX_OPEN_FILES];
static bool locked;
static int waiting;
uint64_t storage_turns;

bool storage_lock(bool must) {
    uint64_t flags = irq_save();
    while (locked && (must || !process_killed())) { waiting++; thread_block(&locked); waiting--; }
    bool got = !locked;
    if (got) { locked = true; storage_turns++; }
    irq_restore(flags);
    return got;
}
void storage_unlock(void) {
    uint64_t flags = irq_save();
    locked = false;
    thread_wake(&locked);
    if (waiting) thread_yield();            /* or a busy program takes it back before they can run */
    irq_restore(flags);
}
#define KILLED_WHILE_WAITING E_AGAIN        /* never seen: the process exits before user mode */

/* ---- open files ---- */
int file_open(const char *path, uint64_t flags, void **obj) {
    if (!storage_lock(false)) return KILLED_WHILE_WAITING;
    int rc = E_LIMIT;
    struct file *f = NULL;
    struct process *p = current_process();
    uint64_t tree = p ? process_tree(p) : 0;
    for (int i = p ? KERNEL_FILES : 0; i < MAX_OPEN_FILES && !f; i++) if (!files[i].refs) f = &files[i];
    if (!perm_file_room(files_open_by(tree))) f = NULL;
    uint32_t ino;
    struct perm_disk quota;
    perm_disk_begin(&quota, perm_disk_limit());
    if (f && !(rc = fs_open(path, flags, &ino))) {
        *f = (struct file){ 1, ino, flags, 0, tree, perm_disk_limit() };
        *obj = f;
    }
    perm_disk_end(&quota);
    storage_unlock();
    return rc;
}
static int64_t transfer(struct file *f, char *in, const char *out, size_t n) {
    if (!storage_lock(false)) return KILLED_WHILE_WAITING;
    int64_t rc = 0;
    struct perm_disk quota;
    perm_disk_begin(&quota, f->disk_kib);     /* whoever opened it: a handle can be passed on */
    if (out && (f->flags & OPEN_APPEND)) {
        rc = fs_size(f->ino);
        if (rc >= 0) f->position = (uint64_t)rc;
    }
    if (rc >= 0) rc = in ? fs_read(f->ino, f->position, in, n) : fs_write(f->ino, f->position, out, n);
    if (rc > 0) f->position += (uint64_t)rc;
    perm_disk_end(&quota);
    storage_unlock();
    return rc;
}
static int64_t file_read(void *obj, char *buf, size_t n) {
    struct file *f = obj;
    return f->flags & OPEN_READ ? transfer(f, buf, NULL, n) : E_BADH;
}
static int64_t file_write(void *obj, const char *buf, size_t n) {
    struct file *f = obj;
    return f->flags & OPEN_WRITE ? transfer(f, NULL, buf, n) : E_BADH;
}
static void file_retain(void *obj) {
    uint64_t flags = irq_save();
    ((struct file *)obj)->refs++;
    irq_restore(flags);
}
static void file_release(void *obj) {
    struct file *f = obj;
    storage_lock(true);                     /* also keeps file_open away from a slot being closed */
    uint64_t flags = irq_save();
    bool last = !--f->refs;
    irq_restore(flags);
    struct perm_disk quota;
    perm_disk_begin(&quota, f->disk_kib);
    if (last) fs_close(f->ino);             /* nobody is left to tell about an error */
    perm_disk_end(&quota);
    storage_unlock();
}
const struct handle_ops file_ops = { file_read, file_write, file_retain, file_release };

int files_open_by(uint64_t tree) {
    int n = 0;
    for (int i = 0; i < MAX_OPEN_FILES; i++) n += files[i].refs && files[i].tree == tree;
    return n;
}
int files_open(void) {
    int n = 0;
    for (int i = 0; i < MAX_OPEN_FILES; i++) n += files[i].refs != 0;
    return n;
}

/* ---- system calls ---- */
/* 0, E_INVAL for a path that is not valid, or E_PERM. The bits themselves were checked by perm_syscall. */
static int permitted(uint64_t nr, const char *path, const char *other, uint64_t flags) {
    if (!fs_path_ok(path) || (nr == SYS_RENAME && !fs_path_ok(other))) return E_INVAL;
    bool ok = false;
    switch (nr) {
    case SYS_OPEN:   ok = perm_check_path(path, (flags & OPEN_READ ? PERM_FILES_READ : 0) | (flags & (OPEN_ALL & ~OPEN_READ) ? PERM_FILES_WRITE : 0)); break;
    case SYS_LIST: case SYS_STAT:
                     ok = perm_check_path(path, PERM_FILES_READ); break;
    case SYS_MKDIR:  ok = perm_check_path(path, PERM_FILES_WRITE); break;
    case SYS_REMOVE: ok = perm_check_entry(path, PERM_FILES_WRITE); break;
    /* Reading the old place is needed too: a rename must not move something unreadable to a readable place. */
    case SYS_RENAME: ok = perm_check_entry(path, PERM_FILES) && perm_check_entry(other, PERM_FILES_WRITE); break;
    }
    return ok ? 0 : E_PERM;
}
static int64_t copy_result(uint64_t to, const void *from, size_t n) {
    return uvm_copy_out(process_root(current_process()), to, from, n) ? 0 : E_FAULT;
}
int64_t file_syscall(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    char path[PATH_MAX], other[PATH_MAX];
    int64_t rc = copy_user_string(path, a0, sizeof path);
    if (!rc && nr == SYS_RENAME) rc = copy_user_string(other, a1, sizeof other);
    if (!rc) rc = permitted(nr, path, other, a1);
    if (rc) return rc;
    if (nr == SYS_OPEN) {
        void *f;
        uint64_t h = 0;                     /* look for room first: opening may create or empty the file */
        while (h < MAX_HANDLES && handle_get(current_process(), h)) h++;
        if (h == MAX_HANDLES) return E_LIMIT;
        if ((rc = file_open(path, a1, &f))) return rc;
        return handle_install(current_process(), &file_ops, f);
    }
    struct dirent entry;
    struct file_stat info;
    if (!storage_lock(false)) return KILLED_WHILE_WAITING;
    struct perm_disk quota;
    perm_disk_begin(&quota, perm_disk_limit());
    switch (nr) {
    case SYS_LIST:   rc = fs_list(path, a1, &entry); break;
    case SYS_REMOVE: rc = fs_remove(path); break;
    case SYS_MKDIR:  rc = fs_mkdir(path); break;
    case SYS_RENAME: rc = fs_rename(path, other); break;
    case SYS_STAT:   rc = fs_stat(path, &info); break;
    default:         rc = E_NOSYS;
    }
    perm_disk_end(&quota);
    storage_unlock();
    if (nr == SYS_LIST && rc == 1 && copy_result(a2, &entry, sizeof entry)) return E_FAULT;
    if (nr == SYS_STAT && !rc) return copy_result(a1, &info, sizeof info);
    return rc;
}

/* ---- start and stop ---- */
static int mount(void) {
    int rc = fs_mount();
    struct fs_usage u;
    fs_usage(&u);
    if (!rc) kprintf("[ok] disk: %lu KiB, %lu KiB free%s\n", blk_sectors() / 2, u.free_blocks * (SEFS_BLOCK / 1024),
                     blk_read_only() ? ", read-only" : "");
    else kprintf("[--] disk: %s; files are off\n", rc == E_NOENT ? "no SEFS filesystem on it" : "damaged or unreadable");
    return rc;
}
void storage_init(void) {
    if (!blk_init()) { kprintf("[--] no disk; files are off\n"); return; }
    mount();
}
bool storage_ready(void) { return fs_mounted(); }
int storage_sync(void) {
    storage_lock(true);
    int rc = fs_mounted() ? fs_sync() : 0;
    storage_unlock();
    return rc;
}
int storage_remount(void) {
    storage_lock(true);
    int rc = files_open() ? E_AGAIN : fs_sync();
    if (!rc) rc = mount();
    storage_unlock();
    return rc;
}
