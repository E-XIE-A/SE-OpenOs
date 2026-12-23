/* Copies files, or standard input, to standard output. */
#include "lib/tool.h"
static int64_t run(struct tool_reader *r, const char *name, void *context) {
    (void)name; (void)context;
    for (; tool_fill_reader(r); r->at = r->have) {
        tool_put(&tool_out, r->buf, r->have);
        if (!tool_flush(&tool_out)) return 1;       /* tool_done explains */
    }
    return r->error;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    if (!tool_split(&a, arg) || tool_option(&a)) return tool_usage("cat [FILE ...]");
    return tool_done(tool_each_file("cat", a.word + a.at, a.count - a.at, run, NULL));
}
