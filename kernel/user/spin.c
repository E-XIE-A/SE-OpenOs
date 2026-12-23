/* Never gives up the CPU by choice. Stop it with Ctrl+C or kill. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    for (volatile uint64_t n = 0;; n++) { }
}
