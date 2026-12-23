/* System call interface shared by the kernel and user programs.
 * svc #0: number in x8, arguments in x0-x2, result in x0 (negative = error). */
#ifndef SE_OPENOS_SYSCALL_H
#define SE_OPENOS_SYSCALL_H
#include <stdint.h>

enum syscall_number {
    SYS_EXIT,       /* exit(code): never returns; code is kept as 0-255 */
    SYS_WRITE,      /* write(buf, len): bytes written, at most WRITE_MAX per call */
    SYS_GETPID,     /* getpid() */
    SYS_YIELD,      /* yield() */
    SYS_SLEEP,      /* sleep(ticks) */
    SYS_TICKS,      /* ticks(): 100 per second since boot */
    SYS_SPAWN,      /* spawn(name, arg): new pid */
    SYS_WAIT,       /* wait(pid): exit status of a child */
    SYS_KILL,       /* kill(pid): children only */
    SYS_MAP,        /* map(pages): address of new zeroed memory */
    SYS_UNMAP,      /* unmap(address, pages) */
    SYS_INFO,       /* info(struct proc_info *): own resource use */
    SYS_COUNT
};
enum syscall_error {
    E_NOSYS = -1,   /* no such system call */
    E_FAULT = -2,   /* bad pointer */
    E_INVAL = -3,   /* bad argument */
    E_NOENT = -4,   /* no such program */
    E_NOMEM = -5,   /* out of memory, or over the process limit */
    E_AGAIN = -6,   /* process table full */
    E_CHILD = -7,   /* not a child of the caller */
    E_BADELF = -8,  /* program file rejected */
};
/* Exit status: 0-255 from exit(), or one of these. */
#define STATUS_FAULT  256
#define STATUS_KILLED 257

#define WRITE_MAX 4096
#define NAME_MAX  16
#define ARG_MAX   64
#define USER_PAGE 16384UL

struct proc_info {
    uint64_t pid, parent;
    uint64_t pages, peak_pages, limit_pages;    /* 16 KiB pages, including page tables */
    uint64_t cpu_us, syscalls, switches;
};
#endif
