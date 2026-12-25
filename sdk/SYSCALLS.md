# System calls

Made from `kernel/syscall.h` by `sdk/make_syscalls.py`. Do not edit it by hand.

The number goes in `x8` and the arguments in `x0` to `x3`; then `svc #0`. The result is in `x0`, and a negative one is an error. In C, use the functions from `openos.h`.

| Number | Call | C functions |
| --- | --- | --- |
| 0 | exit(code): never returns; code is kept as 0-255 | none |
| 1 | write(handle, buf, len): bytes written, at most IO_MAX per call | `sys_hwrite(int64_t h, const void *p, size_t n)` |
| 2 | getpid() | `sys_getpid()` |
| 3 | yield() | `sys_yield()` |
| 4 | sleep(ticks) | `sys_sleep(uint64_t ticks)` |
| 5 | ticks(): 100 per second since boot | `sys_ticks()` |
| 6 | spawn(name, arg, in, out): new pid; in and out become its handles 0 and 1, -1 = same as ours | `sys_spawn(const char *name, const char *arg)`, `sys_spawn_io(const char *name, const char *arg, int64_t in, int64_t out)` |
| 7 | wait(pid, flags): exit status of a child; WAIT_NOW gives E_AGAIN if it still runs | `sys_wait(int64_t pid)`, `sys_wait_now(int64_t pid)` |
| 8 | kill(pid): children only | `sys_kill(int64_t pid)` |
| 9 | map(pages): address of new zeroed memory | `sys_map(uint64_t pages)` |
| 10 | unmap(address, pages) | `sys_unmap(int64_t addr, uint64_t pages)` |
| 11 | info(struct proc_info *): own resource use | `sys_info(struct proc_info *i)` |
| 12 | read(handle, buf, len): bytes read, 0 at the end | `sys_read(int64_t h, void *p, size_t n)` |
| 13 | close(handle): always closes; E_IO = the disk has failed, so what was written may be lost | `sys_close(int64_t h)` |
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
| 24 | app_open(struct app_window *): window number | `sys_app_open(const struct app_window *w)` |
| 25 | app_draw(window, struct app_pixels *): copy a part of the program's picture to its window | `sys_app_draw(int64_t win, const struct app_pixels *p)` |
| 26 | app_size(window, width, height): usually the answer to APP_RESIZE; the window is then empty | `sys_app_size(int64_t win, int w, int h)` |
| 27 | app_title(window, text) | `sys_app_title(int64_t win, const char *t)` |
| 28 | app_close(window) | `sys_app_close(int64_t win)` |
| 29 | app_event(struct app_event *, ticks, handle): 1, or 0 when the time is up; ticks -1 = no limit. With a pipe as handle (else -1) it also ends when that can be read: APP_INPUT | `sys_app_event(struct app_event *e, uint64_t ticks, int64_t h)` |
| 30 | app_notify(text): a short message on the screen, kept in the history | `sys_app_notify(const char *text)` |
| 31 | app_notes(number, struct app_note *): like log_read | `sys_app_notes(uint64_t from, struct app_note *n)` |
| 32 | app_look(new, current): struct app_look pointers, 0 = none | `sys_app_look(const struct app_look *to, struct app_look *now)` |
| 33 | app_stop(pid, below): below 1 = whatever a child of ours started, not the child itself: how many; below 0 = any program: needs PERM_SYSTEM | `sys_app_stop(int64_t pid, uint64_t below)` |
| 34 | time(what): 0: seconds since the start of 1970, from the clock of the board; 1: 0 if that is UTC, 1 if it is the time of the place | `sys_time()`, `sys_time_is_local()` |
| 35 | random(buf, len, flags): len, at most PERM_RANDOM_MAX; PERM_RANDOM_STRONG refuses a weak source | `sys_random(void *p, size_t n, uint64_t flags)` |
| 36 | perm_get(struct perm_info *): own permissions and use of the limits | `sys_perm_get(struct perm_info *i)` |
| 37 | perm_drop(keep, path or NULL, PERM_DROP_ who): give up permissions for ever | `sys_perm_drop(uint64_t keep, const char *path, uint64_t who)` |
| 38 | net_connect(address, port, timeout): handle of a TCP connection; timeout 0 = 20 seconds | `sys_net_connect(uint32_t addr, uint16_t port, uint64_t wait)` |
| 39 | net_listen(port): handle that can only be accepted from | `sys_net_listen(uint16_t port)` |
| 40 | net_accept(handle, struct net_addr *from or 0): handle of the next connection | `sys_net_accept(int64_t h, struct net_addr *from)` |
| 41 | net_udp(own port or 0, address or 0, port): handle; with an address, only for that partner | `sys_net_udp(uint16_t own, uint32_t addr, uint16_t port)` |
| 42 | net_send(handle, data, length, struct net_addr *to): one UDP datagram | `sys_net_send(int64_t h, const void *p, size_t n, const struct net_addr *to)` |
| 43 | net_receive(handle, data, length, struct net_addr *from or 0): one UDP datagram | `sys_net_receive(int64_t h, void *p, size_t n, struct net_addr *from)` |
| 44 | net_resolve(name, timeout): IPv4 address; timeout 0 = 10 seconds | `sys_net_resolve(const char *name, uint64_t wait)` |
| 45 | net_ping(address, timeout): microseconds | `sys_net_ping(uint32_t addr, uint64_t wait)` |
| 46 | net_control(handle, NET_SET_ or NET_FINISH, value) | `sys_net_control(int64_t h, uint64_t what, uint64_t value)` |
| 47 | net_status(struct net_status *) | `sys_net_status(struct net_status *s)` |
| 48 | net_list(index, struct net_entry *): E_NOENT = empty slot, E_INVAL = past the last | `sys_net_list(uint64_t index, struct net_entry *e)` |
| 49 | app_wants(window, APP_WANTS_ bits): what this window takes from now on. Only a phone looks at it | `sys_app_wants(int64_t win, unsigned what)` |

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
| `E_PERM` | -15 | the program does not have that permission |
| `E_NOSIG` | -16 | the program file is not from this build, and not signed |
| `E_BADSIG` | -17 | the program file has a wrong signature, or one by an unknown key |
| `E_NONET` | -20 | no network device, no address yet, or it was lost |
| `E_TIMEDOUT` | -21 | no answer in time |
| `E_REFUSED` | -22 | nothing listens on that port |
| `E_RESET` | -23 | the other side broke off the connection |

## Limits and flags

| Name | Value | Notes |
| --- | --- | --- |
| `PERM_FILES_READ` | `1u` | open for reading, list, stat: only inside the allowed directories |
| `PERM_FILES_WRITE` | `2u` | create, change, rename, delete: only inside the allowed directories |
| `PERM_SPAWN` | `4u` | start other programs |
| `PERM_CONSOLE` | `8u` | type and print on the console |
| `PERM_SCREEN` | `16u` | windows and drawing (checked by the window code) |
| `PERM_NETWORK` | `32u` | sockets (checked by the network code) |
| `PERM_INSPECT` | `64u` | see all programs, the kernel log and the audit files |
| `PERM_SYSTEM` | `128u` | system control, such as shutting down (nothing uses it yet) |
| `PERM_ALL` | `255u` |  |
| `PERM_FILES` | `(PERM_FILES_READ \| PERM_FILES_WRITE)` |  |
| `PERM_PATHS` | `4` |  |
| `PERM_PATH_MAX` | `64` | including the end marker |
| `PERM_UNLIMITED` | `0xffffffffu` |  |
| `PERM_DROP_OWN` | `0` | the calling program, and so also everything it starts later |
| `PERM_DROP_CHILDREN` | `1` | only programs it starts later |
| `PERM_RANDOM_MAX` | `256` | bytes per SYS_RANDOM call |
| `PERM_RANDOM_STRONG` | `1` | flag: refuse with E_AGAIN if the source is only a weak one |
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
| `NET_DATAGRAM_MAX` | `1472` |  |
| `NET_HOST_MAX` | `254` | a name to resolve, including the end marker |
| `APP_WINDOWS` | `16` | on the whole screen, with the console |
| `APP_PER_PROCESS` | `4` |  |
| `APP_MIN_W` | `160` |  |
| `APP_MIN_H` | `80` |  |
| `APP_MAX_W` | `1240` |  |
| `APP_MAX_H` | `700` |  |
| `APP_TITLE_MAX` | `48` | text sizes include the end marker |
| `APP_NOTE_MAX` | `96` |  |
| `APP_RESIZABLE` | `1u` | window flags |
| `APP_CENTRED` | `2u` |  |
| `APP_WANTS_TEXT` | `1u` | text now: the phone shows its keyboard |
| `APP_WANTS_DRAGS` | `2u` | every step of the finger, as a pointer with a button held, instead of scrolling |
| `APP_ACCENTS` | `5` |  |
| `APP_SPEEDS` | `5` | pointer speed 1 to 5 |

## Structures

```c
struct perm_path { char path[PERM_PATH_MAX]; uint32_t rights; };       /* rights: FILES_READ, FILES_WRITE or both */
struct perm_set {
    uint32_t bits;
    uint32_t open_files;                    /* open files at one time, for the whole process tree */
    uint32_t disk_kib;                      /* how much the whole process tree may make the disk fuller */
    uint32_t path_count;
    struct perm_path path[PERM_PATHS];
};
struct perm_info { struct perm_set own, children; uint32_t tree_files, tree_disk_kib; };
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
struct net_addr { uint32_t addr; uint16_t port, reserved; };
struct net_entry { uint64_t owner; struct net_addr local, remote; uint32_t state, handles, receive_queue, send_queue; };
struct net_counters { uint64_t frames_in, frames_out, bytes_in, bytes_out, bad, dropped, resent, resets; };
struct net_status { uint32_t device, addr, mask, gateway, dns, reserved; uint64_t lease_seconds; uint8_t mac[8]; struct net_counters count; };
struct log_entry { uint64_t number, ticks; char text[LOG_TEXT]; };
struct app_window { int32_t w, h; uint32_t flags, reserved; char title[APP_TITLE_MAX]; };
struct app_pixels { uint64_t pixels; int32_t stride, x, y, w, h, reserved; };
struct app_event { uint32_t type, window; int32_t x, y; uint32_t key, mods, buttons, reserved; };
struct app_note { uint64_t number, ticks; char from[NAME_MAX], text[APP_NOTE_MAX]; };
struct app_look {
    uint32_t accent, clock, speed;
    uint32_t colour;                        /* of that accent: only read */
    uint32_t touch;                         /* 1: a phone. One window fills the screen, and a finger needs big rows and buttons: only read */
};
```
