/* Copies standard input to standard output in capital letters. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    char buf[512];
    int64_t n;
    while ((n = sys_read(0, buf, sizeof buf)) > 0) {
        for (int64_t i = 0; i < n; i++) if (buf[i] >= 'a' && buf[i] <= 'z') buf[i] = (char)(buf[i] - 32);
        if (!write_all(1, buf, (size_t)n)) return 1;
    }
    return n ? 1 : 0;
}
