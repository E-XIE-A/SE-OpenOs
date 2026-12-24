/* Open files, the storage lock, and everything the rest of the kernel needs from storage. */
#ifndef SE_OPENOS_FILE_H
#define SE_OPENOS_FILE_H
#include "handle.h"

#define MAX_OPEN_FILES 64
#define KERNEL_FILES   2                    /* of those, only for the kernel console */
extern const struct handle_ops file_ops;

/* The storage lock sleeps. A process is only killed on its way back to user mode, so whoever
 * holds the lock always finishes and releases it. Waiting stops early if the waiter is killed,
 * except with must = true, for work that has to happen even then (closing files). */
bool storage_lock(bool must);
void storage_unlock(void);
extern uint64_t storage_turns;              /* times the lock was taken; for tests */

void storage_init(void);                    /* finds a disk and mounts it; fine without one */
bool storage_ready(void);
int storage_sync(void);
int storage_remount(void);                  /* for tests; E_AGAIN while a file is open */
int64_t file_syscall(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2);
int file_open(const char *path, uint64_t flags, void **obj);    /* for the kernel; obj goes with file_ops */
int files_open(void);
int files_open_by(uint64_t tree);            /* by one process tree; 0 = the kernel */

/* filecmd.c: console commands */
bool file_command(char *line);              /* false: not one of ours */
void file_help(void);

/* selftest_fs.c */
void test_storage(void (*check)(bool ok, const char *name));
bool storage_boot_test(const char *mode);   /* false: not one of ours */
#endif
