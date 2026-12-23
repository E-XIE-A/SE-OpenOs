/* Prints its argument. Quotes are removed, blanks are kept. */
#include "lib/tool_args.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    char out[ARG_MAX + 1];
    tool_copy(out, sizeof out - 1, arg);
    tool_unquote(out);
    size_t n = tool_len(out);
    out[n++] = '\n';
    return write_all(1, out, n) ? 0 : 1;
}
