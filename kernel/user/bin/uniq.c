/* Leaves out lines equal to the one before. -c: show how often each came, -d: only repeated ones. */
#include "../lib/tool.h"
#define USAGE "uniq [-c] [-d] [FILE]"
static bool counts, repeated;

static void show(const struct tool_text *t, uint64_t times) {
    if (!times || (repeated && times < 2)) return;
    if (counts) tool_printf("%7lu ", times);
    tool_put(&tool_out, t->at, t->n);
    tool_put(&tool_out, "\n", 1);
}
static int64_t run(struct tool_reader *r, const char *name, void *context) {
    struct tool_text *t = context;          /* the last line and the new one take turns */
    uint64_t times = 0;
    int64_t rc;
    int now = 0;
    (void)name;
    while ((rc = tool_line(r, &t[now])) == 1) {
        if (times && t[0].n == t[1].n && !tool_compare_bytes(t[0].at, t[1].at, t[0].n)) { times++; continue; }
        show(&t[!now], times);
        if (tool_out.error) return 1;
        times = 1;
        now = !now;
    }
    show(&t[!now], times);
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    struct tool_text t[2] = {{0}, {0}};
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (o == 'c') counts = true;
        else if (o == 'd') repeated = true;
        else return tool_usage(USAGE);
    }
    if (a.count - a.at > 1) return tool_usage(USAGE);
    int status = tool_each_file("uniq", a.word + a.at, a.count - a.at, run, t);
    tool_text_free(&t[0]);
    tool_text_free(&t[1]);
    return tool_done(status);
}
