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
    SYS_CLOSE,      /* close(handle): always closes; E_IO = the disk has failed, so what was written may be lost */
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
    /* Windows and programs with a screen: the structs are at the end of this file. */
    SYS_APP_OPEN,   /* app_open(struct app_window *): window number */
    SYS_APP_DRAW,   /* app_draw(window, struct app_pixels *): copy a part of the program's picture to its window */
    SYS_APP_SIZE,   /* app_size(window, width, height): usually the answer to APP_RESIZE; the window is then empty */
    SYS_APP_TITLE,  /* app_title(window, text) */
    SYS_APP_CLOSE,  /* app_close(window) */
    SYS_APP_EVENT,  /* app_event(struct app_event *, ticks, handle): 1, or 0 when the time is up; ticks -1 = no limit.
                     * With a pipe as handle (else -1) it also ends when that can be read: APP_INPUT */
    SYS_APP_NOTIFY, /* app_notify(text): a short message on the screen, kept in the history */
    SYS_APP_NOTES,  /* app_notes(number, struct app_note *): like log_read */
    SYS_APP_LOOK,   /* app_look(new, current): struct app_look pointers, 0 = none */
    SYS_APP_STOP,   /* app_stop(pid, below): below 1 = whatever a child of ours started, not the child itself: how many;
                     * below 0 = any program: needs PERM_SYSTEM */
    SYS_TIME,       /* time(what): 0: seconds since the start of 1970, from the clock of the board; 1: 0 if that is UTC, 1 if it is the time of the place */
    SYS_RANDOM,     /* random(buf, len, flags): len, at most PERM_RANDOM_MAX; PERM_RANDOM_STRONG refuses a weak source */
    SYS_PERM_GET,   /* perm_get(struct perm_info *): own permissions and use of the limits */
    SYS_PERM_DROP,  /* perm_drop(keep, path or NULL, PERM_DROP_ who): give up permissions for ever */
    /* Network. Times are in ticks. Details: documentation/NETWORKING.md */
    SYS_NET_CONNECT, /* net_connect(address, port, timeout): handle of a TCP connection; timeout 0 = 20 seconds */
    SYS_NET_LISTEN, /* net_listen(port): handle that can only be accepted from */
    SYS_NET_ACCEPT, /* net_accept(handle, struct net_addr *from or 0): handle of the next connection */
    SYS_NET_UDP,    /* net_udp(own port or 0, address or 0, port): handle; with an address, only for that partner */
    SYS_NET_SEND,   /* net_send(handle, data, length, struct net_addr *to): one UDP datagram */
    SYS_NET_RECEIVE, /* net_receive(handle, data, length, struct net_addr *from or 0): one UDP datagram */
    SYS_NET_RESOLVE, /* net_resolve(name, timeout): IPv4 address; timeout 0 = 10 seconds */
    SYS_NET_PING,   /* net_ping(address, timeout): microseconds */
    SYS_NET_CONTROL, /* net_control(handle, NET_SET_ or NET_FINISH, value) */
    SYS_NET_STATUS, /* net_status(struct net_status *) */
    SYS_NET_LIST,   /* net_list(index, struct net_entry *): E_NOENT = empty slot, E_INVAL = past the last */
    SYS_APP_WANTS,  /* app_wants(window, APP_WANTS_ bits): what this window takes from now on. Only a phone looks at it */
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
    E_NOSIG = -16,  /* the program file is not from this build, and not signed */
    E_BADSIG = -17, /* the program file has a wrong signature, or one by an unknown key */
    E_NONET = -20,  /* no network device, no address yet, or it was lost */
    E_TIMEDOUT = -21, /* no answer in time */
    E_REFUSED = -22, /* nothing listens on that port */
    E_RESET = -23,  /* the other side broke off the connection */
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
#define ARG_MAX   256                       /* room for a path */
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

/* Network. An IPv4 address is one number: 10.0.2.2 is 0x0a000202. */
#define NET_DATAGRAM_MAX 1472
#define NET_HOST_MAX 254                    /* a name to resolve, including the end marker */
enum net_control { NET_SET_TIMEOUT, /* ticks that one read, write or accept may wait; 0 = no limit */
                   NET_FINISH };    /* TCP: we send nothing more, but still read */
enum net_state { NET_CLOSED, NET_SYN_SENT, NET_SYN_RECEIVED, NET_ESTABLISHED, NET_FIN_WAIT_1, NET_FIN_WAIT_2,
                 NET_CLOSE_WAIT, NET_CLOSING, NET_LAST_ACK, NET_TIME_WAIT, NET_LISTENING, NET_UDP_OPEN };
struct net_addr { uint32_t addr; uint16_t port, reserved; };
struct net_entry { uint64_t owner; struct net_addr local, remote; uint32_t state, handles, receive_queue, send_queue; };
struct net_counters { uint64_t frames_in, frames_out, bytes_in, bytes_out, bad, dropped, resent, resets; };
struct net_status { uint32_t device, addr, mask, gateway, dns, reserved; uint64_t lease_seconds; uint8_t mac[8]; struct net_counters count; };

struct log_entry { uint64_t number, ticks; char text[LOG_TEXT]; };

/* ---- windows ---- */
#define APP_WINDOWS     16                  /* on the whole screen, with the console */
#define APP_PER_PROCESS 4
#define APP_MIN_W       160
#define APP_MIN_H       80
#define APP_MAX_W       1240
#define APP_MAX_H       700
#define APP_TITLE_MAX   48                  /* text sizes include the end marker */
#define APP_NOTE_MAX    96
#define APP_RESIZABLE   1u                  /* window flags */
#define APP_CENTRED     2u
/* On a phone (app_look.touch) every window has the size of the space on the screen, whatever the program
 * asks for: its first events tell that size (APP_RESIZE), and so does another one whenever it changes. */
struct app_window { int32_t w, h; uint32_t flags, reserved; char title[APP_TITLE_MAX]; };
#define APP_WANTS_TEXT  1u                  /* text now: the phone shows its keyboard */
#define APP_WANTS_DRAGS 2u                  /* every step of the finger, as a pointer with a button held, instead of scrolling */
/* Pixel (x, y) of the window comes from pixels[y * stride + x], 0x00RRGGBB. Only the part inside
 * the window is read. */
struct app_pixels { uint64_t pixels; int32_t stride, x, y, w, h, reserved; };

enum app_event_type {
    APP_NONE,
    APP_KEY,        /* key and mods. A character, or an APP_KEY_ value; Ctrl+A is 'a' with APP_CTRL */
    APP_POINTER,    /* x, y inside the window, or beyond it while a button is held; buttons: 1 left, 2 right, 4 middle.
                     * A tap on a phone is a press, a release at the same place, and then x, y = -1: the finger is gone */
    APP_WHEEL,      /* y: steps, positive = away from the user. x: the same way in points, only on a phone; it can come
                     * with y = 0. A list that follows the finger moves by x and does not look at y */
    APP_CLOSE,      /* the user wants the window closed; the program decides */
    APP_RESIZE,     /* x, y: the size the user wants; answer with app_size */
    APP_FOCUS,      /* x: 1 = keys come here now, 0 = no longer */
    APP_LOOK,       /* the settings have changed */
    APP_INPUT,      /* the handle given to app_event can be read */
};
enum { APP_SHIFT = 1, APP_CTRL = 2 };
enum { APP_KEY_ESC = 27, APP_KEY_UP = 0x101, APP_KEY_DOWN, APP_KEY_LEFT, APP_KEY_RIGHT, APP_KEY_HOME, APP_KEY_END,
       APP_KEY_PAGE_UP, APP_KEY_PAGE_DOWN, APP_KEY_DELETE };
struct app_event { uint32_t type, window; int32_t x, y; uint32_t key, mods, buttons, reserved; };

struct app_note { uint64_t number, ticks; char from[NAME_MAX], text[APP_NOTE_MAX]; };

#define APP_ACCENTS 5
enum { APP_CLOCK_UPTIME, APP_CLOCK_24, APP_CLOCK_12, APP_CLOCKS };
#define APP_SPEEDS  5                       /* pointer speed 1 to 5 */
struct app_look {
    uint32_t accent, clock, speed;
    uint32_t colour;                        /* of that accent: only read */
    uint32_t touch;                         /* 1: a phone. One window fills the screen, and a finger needs big rows and buttons: only read */
};
#endif
