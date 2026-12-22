/* Counts lines, words and bytes of standard input. */
#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)arg; (void)leftovers;
    char buf[512];
    int64_t n;
    uint64_t lines = 0, words = 0, bytes = 0;
    bool in_word = false;
    while ((n = sys_read(0, buf, sizeof buf)) > 0) {
        bytes += (uint64_t)n;
        for (int64_t i = 0; i < n; i++) {
            bool space = buf[i] == ' ' || buf[i] == '\n' || buf[i] == '\t';
            lines += buf[i] == '\n';
            words += !space && !in_word;
            in_word = !space;
        }
    }
    print_number(lines); print(" ");
    print_number(words); print(" ");
    print_number(bytes); print("\n");
    return n ? 1 : 0;
}
