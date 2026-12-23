/* System call interface shared by the kernel and user programs.
 * svc #0: number in x8, arguments in x0-x3, result in x0 (negative = error). */
#ifndef SE_OPENOS_SYSCALL_H
#define SE_OPENOS_SYSCALL_H
#include <stdint.h>
#include "perm_abi.h"

enum syscall_number {
    SYS_EXIT,       /* exit(code): never returns; code is kept as 0-255 */
    SYS_WRITE,      /* write(handle, buf, len): bytes written, at most IO_MAX per call */
    SYS_GETPID,     /* getpid() */
    SYS_YIELD,      /* yield() */
    SYS_SLEEP,      /* sleep(ticks) */
    SYS_TICKS,      /* ticks(): 100 per second since boot */
    SYS_SPAWN,      /* spawn(name, arg, in, out): new pid; in and out become its handles 0 and 1, -1 = same as ours */
    SYS_WAIT,       /* wait(pid, flags): exit status of a child; WAIT_NOW gives E_AGAIN if it still runs */
    SYS_KILL,       /* kill(pid): children only */
    SYS_MAP,        /* map(pages): address of new zeroed memory */
    SYS_UNMAP,      /* unmap(address, pages) */
    SYS_INFO,       /* info(struct proc_info *): own resource use */
    SYS_READ,       /* read(handle, buf, len): bytes read, 0 at the end */
    SYS_CLOSE,      /* close(handle) */
    SYS_PIPE,       /* pipe(int32_t out[2]): out[0] reads what is written to out[1] */
    SYS_PROCS,      /* procs(index, struct proc_entry *): E_NOENT = empty slot, E_INVAL = past the last */
    SYS_LOG_READ,   /* log_read(number, struct log_entry *): number to ask for next, 0 = no more */
    SYS_FOREGROUND, /* foreground(pid): lend the console to a child, or take it back with our own pid;
                     * 0 = we are a shell: Ctrl+C does not kill us, every child is a job of its own */
    SYS_OPEN,       /* open(path, OPEN_ flags): handle */
    SYS_LIST,       /* list(path, index, struct dirent *): 1, or 0 past the last entry */
    SYS_REMOVE,     /* remove(path): a file or an empty directory */
    SYS_MKDIR,      /* mkdir(path) */
    SYS_RENAME,     /* rename(old, new): replaces an existing file in one step */
    SYS_STAT,       /* stat(path, struct file_stat *) */
    SYS_RANDOM,     /* random(buf, len, flags): len, at most PERM_RANDOM_MAX; PERM_RANDOM_STRONG refuses a weak source */
    SYS_PERM_GET,   /* perm_get(struct perm_info *): own permissions and use of the limits */
    SYS_PERM_DROP,  /* perm_drop(keep, path or NULL, PERM_DROP_ who): give up permissions for ever */
    SYS_COUNT
};
enum syscall_error {
    E_NOSYS = -1,   /* no such system call */
    E_FAULT = -2,   /* bad pointer */
    E_INVAL = -3,   /* bad argument */
    E_NOENT = -4,   /* no such program or file */
    E_NOMEM = -5,   /* out of memory, or over the process limit */
    E_AGAIN = -6,   /* process table or process tree full; still running */
    E_CHILD = -7,   /* not a child of the caller */
    E_BADELF = -8,  /* program file rejected */
    E_BADH = -9,    /* handle not open, or cannot do that */
    E_LIMIT = -10,  /* too many handles or objects */
    E_EXIST = -11,  /* already exists */
    E_IO = -12,     /* device or filesystem damage */
    E_NOSPC = -13,  /* disk full */
    E_PIPE = -14,   /* nobody is reading */
    E_PERM = -15,   /* the program does not have that permission */
    E_NOSIG = -16,  /* the program file is not signed */
    E_BADSIG = -17, /* the program file has a wrong signature, or one by an unknown key */
};
/* Exit status: 0-255 from exit(), or one of these. */
#define STATUS_FAULT  256
#define STATUS_KILLED 257

#define WAIT_NOW  1

/* Files. Paths start with '/', have no empty, "." or ".." parts, and only printable ASCII. */
#define FILE_NAME_MAX 32                    /* including the end marker */
#define PATH_MAX      256
#define OPEN_READ     1u
#define OPEN_WRITE    2u
#define OPEN_CREATE   4u                    /* these three need OPEN_WRITE */
#define OPEN_TRUNCATE 8u
#define OPEN_APPEND   16u                   /* every write goes to the current end */
#define OPEN_ALL      31u
#define FILE_REGULAR   1u
#define FILE_DIRECTORY 2u
struct dirent { char name[FILE_NAME_MAX]; uint64_t size; uint32_t type, reserved; };
struct file_stat { uint64_t size; uint32_t type, id; };

#define IO_MAX    4096
#define LOG_TEXT  80
#define NAME_MAX  16
#define ARG_MAX   64
#define USER_PAGE 16384UL

struct proc_info {
    uint64_t pid, parent;
    uint64_t pages, peak_pages, limit_pages;    /* 16 KiB pages, including page tables */
    uint64_t cpu_us, syscalls, switches;
};
struct proc_entry {
    uint64_t pid, parent, job;                  /* parent 0 = started by the kernel, or gone */
    uint64_t pages, cpu_us, syscalls;
    uint32_t finished, foreground;
    char name[NAME_MAX];
};
struct log_entry { uint64_t number, ticks; char text[LOG_TEXT]; };
#endif
