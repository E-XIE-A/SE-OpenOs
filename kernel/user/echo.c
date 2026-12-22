#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char out[ARG_MAX + 1];
    size_t n = 0;
    for (; arg[n]; n++) out[n] = arg[n];
    out[n++] = '\n';
    return write_all(1, out, n) ? 0 : 1;
}
