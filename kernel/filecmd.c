/* Console commands for files: ls, cat, write, rm, mkdir, df. */
#include "blk.h"
#include "file.h"
#include "fs.h"

static const char *reason(int64_t rc) {
    switch (rc) {
    case E_NOENT: return "not found";
    case E_INVAL: return "bad path, or the wrong kind of file";
    case E_EXIST: return "already exists, or the directory is not empty";
    case E_NOSPC: return "the disk is full";
    case E_IO:    return storage_ready() ? "damaged or read-only disk" : "no usable disk";
    case E_LIMIT: return "too large, or too many open files";
    default:      return "failed";
    }
}
static void report(const char *path, int64_t rc) { if (rc < 0) kprintf("%s: %s\n", path, reason(rc)); }

static void list(const char *path) {
    struct dirent d;
    int rc;
    for (uint64_t i = 0;; i++) {
        storage_lock(true);
        rc = fs_list(path, i, &d);
        storage_unlock();
        if (rc != 1) break;
        if (d.type == FILE_DIRECTORY) kprintf("     dir  %s\n", d.name);
        else kprintf("%8lu  %s\n", d.size, d.name);
    }
    report(path, rc);
}
static void show(const char *path) {
    void *f;
    char buf[HANDLE_IO_MAX], last = '\n';
    int64_t n = file_open(path, OPEN_READ, &f);
    if (n < 0) { report(path, n); return; }
    while ((n = file_ops.read(f, buf, sizeof buf)) > 0 && uart_getc() != 3) {   /* Ctrl+C stops it */
        console_write(buf, (size_t)n);
        last = buf[n - 1];
    }
    if (last != '\n') kprintf("\n");
    file_ops.release(f);
    report(path, n);
}
static void write_text(const char *path, char *text) {
    void *f;
    size_t n = 0;
    while (text[n]) n++;
    text[n++] = '\n';                       /* the end marker's place; the length is known */
    int64_t rc = file_open(path, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE, &f);
    if (rc < 0) { report(path, rc); return; }
    rc = file_ops.write(f, text, n);
    file_ops.release(f);
    if (rc >= 0 && (size_t)rc < n) rc = E_NOSPC;
    report(path, rc);
}
static void usage(void) {
    struct fs_usage u;
    storage_lock(true);
    fs_usage(&u);
    storage_unlock();
    if (!storage_ready()) { kprintf("No usable disk.\n"); return; }
    kprintf("%lu KiB, %lu KiB free, room for %lu more files\n", u.blocks * (SEFS_BLOCK / 1024),
            u.free_blocks * (SEFS_BLOCK / 1024), u.free_inodes);
}
void file_help(void) {
    kprintf("ls [DIR]  list files\ncat FILE  show a file\nwrite FILE TEXT\nrm PATH   delete a file or an empty directory\n"
            "mkdir DIR\ndf        disk space\n");
}
bool file_command(char *line) {
    char *arg = line;
    while (*arg && *arg != ' ') arg++;
    if (*arg) *arg++ = '\0';
    if (streq(line, "ls")) list(*arg ? arg : "/");
    else if (streq(line, "df")) usage();
    else if (streq(line, "cat")) show(arg);
    else if (streq(line, "rm") || streq(line, "mkdir")) {
        storage_lock(true);
        int rc = line[0] == 'r' ? fs_remove(arg) : fs_mkdir(arg);
        storage_unlock();
        report(arg, rc);
    } else if (streq(line, "write")) {
        char *text = arg;
        while (*text && *text != ' ') text++;
        if (*text) *text++ = '\0';
        write_text(arg, text);
    } else {
        if (arg != line && (arg[-1] == '\0')) arg[-1] = ' ';    /* put it back for the error message */
        return false;
    }
    return true;
}
