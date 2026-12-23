/* Example services for init. "steady" works for ever, "crash" always crashes, "once" ends normally. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    if (same(arg, "steady")) for (;;) sys_sleep(100);
    if (same(arg, "crash")) { sys_sleep(1); *(volatile uint64_t *)8 = 1; }
    return same(arg, "once") ? 0 : 2;
}
