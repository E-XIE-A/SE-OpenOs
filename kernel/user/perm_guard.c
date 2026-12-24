/* Linked into every program: a random value that detects overrun buffers on the stack. */
#include "openos.h"
uint64_t __stack_chk_guard;
void __stack_chk_fail(void) __attribute__((noreturn));
void __stack_chk_fail(void) { for (;;) __asm__ volatile("brk #1"); }       /* the kernel stops the program */
__attribute__((no_stack_protector)) void perm_guard_init(void) {
    uint64_t v = 0;
    sys_random(&v, sizeof v, 0);
    __stack_chk_guard = v << 8;             /* a zero byte first stops string copies */
}
