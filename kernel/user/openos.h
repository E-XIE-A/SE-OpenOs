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
static inline int64_t sys_sleep(uint64_t ticks) { return syscall(SYS_SLEEP, ticks, 0); }
static inline int64_t sys_ticks(void) { return syscall(SYS_TICKS, 0, 0); }
static inline int64_t sys_spawn(const char *name, const char *arg) { return syscall(SYS_SPAWN, (uintptr_t)name, (uintptr_t)arg); }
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
#endif
