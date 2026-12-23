# System calls

Made from `kernel/syscall.h` by `sdk/make_syscalls.py`. Do not edit it by hand.

The number goes in `x8` and the arguments in `x0` to `x3`; then `svc #0`. The result is in `x0`, and a negative one is an error. In C, use the functions from `openos.h`.

| Number | Call | C functions |
| --- | --- | --- |
| 0 | exit(code): never returns; code is kept as 0-255 | none |
| 1 | write(handle, buf, len): bytes written, at most IO_MAX per call | `sys_hwrite(int64_t h, const void *p, size_t n)` |
| 2 | getpid() | `sys_getpid()` |
| 3 | yield() | none |
| 4 | sleep(ticks) | `sys_sleep(uint64_t ticks)` |
| 5 | ticks(): 100 per second since boot | `sys_ticks()` |
| 6 | spawn(name, arg, in, out): new pid; in and out become its handles 0 and 1, -1 = same as ours | `sys_spawn(const char *name, const char *arg)`, `sys_spawn_io(const char *name, const char *arg, int64_t in, int64_t out)` |
| 7 | wait(pid, flags): exit status of a child; WAIT_NOW gives E_AGAIN if it still runs | `sys_wait(int64_t pid)`, `sys_wait_now(int64_t pid)` |
| 8 | kill(pid): children only | `sys_kill(int64_t pid)` |
| 9 | map(pages): address of new zeroed memory | `sys_map(uint64_t pages)` |
| 10 | unmap(address, pages) | `sys_unmap(int64_t addr, uint64_t pages)` |
| 11 | info(struct proc_info *): own resource use | `sys_info(struct proc_info *i)` |
| 12 | read(handle, buf, len): bytes read, 0 at the end | `sys_read(int64_t h, void *p, size_t n)` |
| 13 | close(handle) | `sys_close(int64_t h)` |
| 14 | pipe(int32_t out[2]): out[0] reads what is written to out[1] | `sys_pipe(int32_t ends[2])` |
| 15 | procs(index, struct proc_entry *): E_NOENT = empty slot, E_INVAL = past the last | `sys_procs(uint64_t index, struct proc_entry *e)` |
| 16 | log_read(number, struct log_entry *): number to ask for next, 0 = no more | `sys_log_read(uint64_t number, struct log_entry *e)` |
| 17 | foreground(pid): lend the console to a child, or take it back with our own pid; 0 = we are a shell: Ctrl+C does not kill us, every child is a job of its own | `sys_foreground(int64_t pid)` |
| 18 | open(path, OPEN_ flags): handle | `sys_open(const char *path, uint64_t flags)` |
| 19 | list(path, index, struct dirent *): 1, or 0 past the last entry | `sys_list(const char *path, uint64_t index, struct dirent *d)` |
| 20 | remove(path): a file or an empty directory | `sys_remove(const char *path)` |
| 21 | mkdir(path) | `sys_mkdir(const char *path)` |
| 22 | rename(old, new): replaces an existing file in one step | `sys_rename(const char *from, const char *to)` |
| 23 | stat(path, struct file_stat *) | `sys_stat(const char *path, struct file_stat *s)` |

## Errors

| Name | Value | Meaning |
| --- | --- | --- |
| `E_NOSYS` | -1 | no such system call |
| `E_FAULT` | -2 | bad pointer |
| `E_INVAL` | -3 | bad argument |
| `E_NOENT` | -4 | no such program or file |
| `E_NOMEM` | -5 | out of memory, or over the process limit |
| `E_AGAIN` | -6 | process table or process tree full; still running |
| `E_CHILD` | -7 | not a child of the caller |
| `E_BADELF` | -8 | program file rejected |
| `E_BADH` | -9 | handle not open, or cannot do that |
| `E_LIMIT` | -10 | too many handles or objects |
| `E_EXIST` | -11 | already exists |
| `E_IO` | -12 | device or filesystem damage |
| `E_NOSPC` | -13 | disk full |
| `E_PIPE` | -14 | nobody is reading |

## Limits and flags

| Name | Value | Notes |
| --- | --- | --- |
| `STATUS_FAULT` | `256` |  |
| `STATUS_KILLED` | `257` |  |
| `WAIT_NOW` | `1` |  |
| `FILE_NAME_MAX` | `32` | including the end marker |
| `PATH_MAX` | `256` |  |
| `OPEN_READ` | `1u` |  |
| `OPEN_WRITE` | `2u` |  |
| `OPEN_CREATE` | `4u` | these three need OPEN_WRITE |
| `OPEN_TRUNCATE` | `8u` |  |
| `OPEN_APPEND` | `16u` | every write goes to the current end |
| `OPEN_ALL` | `31u` |  |
| `FILE_REGULAR` | `1u` |  |
| `FILE_DIRECTORY` | `2u` |  |
| `IO_MAX` | `4096` |  |
| `LOG_TEXT` | `80` |  |
| `NAME_MAX` | `16` |  |
| `ARG_MAX` | `256` | room for a path |
| `USER_PAGE` | `16384UL` |  |

## Structures

```c
struct dirent { char name[FILE_NAME_MAX]; uint64_t size; uint32_t type, reserved; };
struct file_stat { uint64_t size; uint32_t type, id; };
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
```
