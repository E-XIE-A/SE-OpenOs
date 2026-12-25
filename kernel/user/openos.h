/* Library for SE OpenOS user programs. */
#ifndef OPENOS_USER_H
#define OPENOS_USER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../syscall.h"

int main(const char *arg, uint64_t leftovers);

static inline int64_t syscall4(uint64_t nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    register uint64_t x0 __asm__("x0") = a;
    register uint64_t x1 __asm__("x1") = b;
    register uint64_t x2 __asm__("x2") = c;
    register uint64_t x3 __asm__("x3") = d;
    register uint64_t x8 __asm__("x8") = nr;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory");
    return (int64_t)x0;
}
static inline int64_t syscall(uint64_t nr, uint64_t a, uint64_t b) { return syscall4(nr, a, b, 0, 0); }
static inline int64_t sys_hwrite(int64_t h, const void *p, size_t n) { return syscall4(SYS_WRITE, (uint64_t)h, (uintptr_t)p, n, 0); }
static inline int64_t sys_write(const void *p, size_t n) { return sys_hwrite(1, p, n); }
static inline int64_t sys_read(int64_t h, void *p, size_t n) { return syscall4(SYS_READ, (uint64_t)h, (uintptr_t)p, n, 0); }
static inline int64_t sys_close(int64_t h) { return syscall(SYS_CLOSE, (uint64_t)h, 0); }
static inline int64_t sys_getpid(void) { return syscall(SYS_GETPID, 0, 0); }
static inline int64_t sys_yield(void) { return syscall(SYS_YIELD, 0, 0); }
static inline int64_t sys_sleep(uint64_t ticks) { return syscall(SYS_SLEEP, ticks, 0); }
static inline int64_t sys_ticks(void) { return syscall(SYS_TICKS, 0, 0); }
static inline int64_t sys_time(void) { return syscall(SYS_TIME, 0, 0); }
static inline int64_t sys_time_is_local(void) { return syscall(SYS_TIME, 1, 0); }
static inline int64_t sys_spawn(const char *name, const char *arg) { return syscall4(SYS_SPAWN, (uintptr_t)name, (uintptr_t)arg, ~0UL, ~0UL); }
static inline int64_t sys_wait(int64_t pid) { return syscall(SYS_WAIT, (uint64_t)pid, 0); }
static inline int64_t sys_kill(int64_t pid) { return syscall(SYS_KILL, (uint64_t)pid, 0); }
static inline int64_t sys_map(uint64_t pages) { return syscall(SYS_MAP, pages, 0); }
static inline int64_t sys_unmap(int64_t addr, uint64_t pages) { return syscall(SYS_UNMAP, (uint64_t)addr, pages); }
static inline int64_t sys_info(struct proc_info *i) { return syscall(SYS_INFO, (uintptr_t)i, 0); }
static inline int64_t sys_open(const char *path, uint64_t flags) { return syscall(SYS_OPEN, (uintptr_t)path, flags); }
static inline int64_t sys_list(const char *path, uint64_t index, struct dirent *d) { return syscall4(SYS_LIST, (uintptr_t)path, index, (uintptr_t)d, 0); }
static inline int64_t sys_remove(const char *path) { return syscall(SYS_REMOVE, (uintptr_t)path, 0); }
static inline int64_t sys_mkdir(const char *path) { return syscall(SYS_MKDIR, (uintptr_t)path, 0); }
static inline int64_t sys_rename(const char *from, const char *to) { return syscall(SYS_RENAME, (uintptr_t)from, (uintptr_t)to); }
static inline int64_t sys_stat(const char *path, struct file_stat *s) { return syscall(SYS_STAT, (uintptr_t)path, (uintptr_t)s); }

static inline int64_t sys_random(void *p, size_t n, uint64_t flags) { return syscall4(SYS_RANDOM, (uintptr_t)p, n, flags, 0); }
static inline int64_t sys_perm_get(struct perm_info *i) { return syscall(SYS_PERM_GET, (uintptr_t)i, 0); }
static inline int64_t sys_perm_drop(uint64_t keep, const char *path, uint64_t who) { return syscall4(SYS_PERM_DROP, keep, (uintptr_t)path, who, 0); }

static inline bool same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static inline void print(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    sys_write(s, n);
}
static inline void print_number(uint64_t v) {
    char buf[20];
    int i = 20;
    do buf[--i] = (char)('0' + v % 10); while (v /= 10);
    sys_write(buf + i, (size_t)(20 - i));
}

/* Pipes, jobs and lists. in and out are handles of ours, or -1 to share handles 0 and 1. */
static inline int64_t sys_spawn_io(const char *name, const char *arg, int64_t in, int64_t out) {
    return syscall4(SYS_SPAWN, (uintptr_t)name, (uintptr_t)arg, (uint64_t)in, (uint64_t)out);
}
static inline int64_t sys_pipe(int32_t ends[2]) { return syscall(SYS_PIPE, (uintptr_t)ends, 0); }
static inline int64_t sys_wait_now(int64_t pid) { return syscall(SYS_WAIT, (uint64_t)pid, WAIT_NOW); }
static inline int64_t sys_procs(uint64_t index, struct proc_entry *e) { return syscall(SYS_PROCS, index, (uintptr_t)e); }
static inline int64_t sys_log_read(uint64_t number, struct log_entry *e) { return syscall(SYS_LOG_READ, number, (uintptr_t)e); }
static inline int64_t sys_foreground(int64_t pid) { return syscall(SYS_FOREGROUND, (uint64_t)pid, 0); }

/* Network. An address is one number; helpers for text are in netlib.h. */
static inline int64_t sys_net_connect(uint32_t addr, uint16_t port, uint64_t wait) { return syscall4(SYS_NET_CONNECT, addr, port, wait, 0); }
static inline int64_t sys_net_listen(uint16_t port) { return syscall(SYS_NET_LISTEN, port, 0); }
static inline int64_t sys_net_accept(int64_t h, struct net_addr *from) { return syscall(SYS_NET_ACCEPT, (uint64_t)h, (uintptr_t)from); }
static inline int64_t sys_net_udp(uint16_t own, uint32_t addr, uint16_t port) { return syscall4(SYS_NET_UDP, own, addr, port, 0); }
static inline int64_t sys_net_send(int64_t h, const void *p, size_t n, const struct net_addr *to) { return syscall4(SYS_NET_SEND, (uint64_t)h, (uintptr_t)p, n, (uintptr_t)to); }
static inline int64_t sys_net_receive(int64_t h, void *p, size_t n, struct net_addr *from) { return syscall4(SYS_NET_RECEIVE, (uint64_t)h, (uintptr_t)p, n, (uintptr_t)from); }
static inline int64_t sys_net_resolve(const char *name, uint64_t wait) { return syscall(SYS_NET_RESOLVE, (uintptr_t)name, wait); }
static inline int64_t sys_net_ping(uint32_t addr, uint64_t wait) { return syscall(SYS_NET_PING, addr, wait); }
static inline int64_t sys_net_control(int64_t h, uint64_t what, uint64_t value) { return syscall4(SYS_NET_CONTROL, (uint64_t)h, what, value, 0); }
static inline int64_t sys_net_status(struct net_status *s) { return syscall(SYS_NET_STATUS, (uintptr_t)s, 0); }
static inline int64_t sys_net_list(uint64_t index, struct net_entry *e) { return syscall(SYS_NET_LIST, index, (uintptr_t)e); }

static inline bool write_all(int64_t h, const char *p, size_t n) {
    while (n) {
        int64_t done = sys_hwrite(h, p, n);
        if (done <= 0) return false;
        p += done;
        n -= (size_t)done;
    }
    return true;
}
static inline bool parse_number(const char *s, uint64_t *out) {
    if (!*s) return false;
    for (*out = 0; *s; s++) {
        if (*s < '0' || *s > '9' || *out > 1000000000) return false;
        *out = *out * 10 + (uint64_t)(*s - '0');
    }
    return true;
}
#endif
