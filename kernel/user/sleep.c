/* sleep SECONDS */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    uint64_t seconds;
    if (!parse_number(arg, &seconds)) { print("Usage: sleep SECONDS\n"); return 2; }
    sys_sleep(seconds * 100);
    return 0;
}
