/* Prints the kernel log. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    struct log_entry e;
    for (int64_t n = 0; (n = sys_log_read((uint64_t)n, &e)) > 0;) {
        print_number(e.ticks);
        print("  ");
        print(e.text);
        print("\n");
    }
    return 0;
}
