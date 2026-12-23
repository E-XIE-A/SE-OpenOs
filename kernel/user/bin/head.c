/* The first lines of files or of standard input. */
#include "../lib/tool.h"
#define USAGE "head [-n LINES] [FILE ...]"
static uint64_t lines = 10;
static bool titles;

static int64_t run(struct tool_reader *r, const char *name, void *context) {
    (void)context;
    if (titles) tool_printf("==> %s <==\n", name);
    for (uint64_t left = lines; left && tool_fill_reader(r);) {
        size_t from = r->at;
        while (left && r->at < r->have) left -= r->buf[r->at++] == '\n';
        tool_put(&tool_out, r->buf + from, r->at - from);
        if (!name) tool_flush(&tool_out);   /* somebody may be typing */
        if (tool_out.error) return 1;
    }
    return r->error;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (tool_digit(o)) a.inside--;      /* -5 is short for -n 5 */
        else if (o != 'n') return tool_usage(USAGE);
        if (!tool_option_number(&a, UINT64_MAX, &lines)) return tool_usage(USAGE);
    }
    titles = a.count - a.at > 1;
    return tool_done(tool_each_file("head", a.word + a.at, a.count - a.at, run, NULL));
}
