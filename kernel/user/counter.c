/* Counts to 5, one step a second. Try: run counter & */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    for (uint64_t i = 1; i <= 5; i++) {
        print("[counter] ");
        print_number(i);
        print("\n");
        sys_sleep(100);
    }
    return 0;
}
