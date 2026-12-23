/* Copies standard input to standard output. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    char buf[512];
    int64_t n;
    while ((n = sys_read(0, buf, sizeof buf)) > 0) if (!write_all(1, buf, (size_t)n)) return 1;
    return n ? 1 : 0;
}
