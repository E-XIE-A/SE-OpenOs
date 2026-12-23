/* The last lines of files or of standard input. Only those lines are kept in memory. */
#include "../lib/tool.h"
#define USAGE "tail [-n LINES] [FILE ...]"
static uint64_t lines = 10;
static bool titles;

static int64_t run(struct tool_reader *r, const char *name, void *context) {
    struct tool_text *t = context;
    size_t start = 0;                       /* of what we still need */
    uint64_t ends = 0;                      /* line ends from there on */
    if (titles) tool_printf("==> %s <==\n", name);
    t->n = 0;
    for (; tool_fill_reader(r); r->at = r->have) {
        if (start > t->n / 2) { tool_move(t->at, t->at + start, t->n - start); t->n -= start; start = 0; }
        if (!tool_text_add(t, r->buf + r->at, r->have - r->at)) return E_NOMEM;
        for (size_t i = r->at; i < r->have; i++) ends += r->buf[i] == '\n';
        /* The last line counts, whether or not it has a line end. */
        while (start < t->n && ends + (t->at[t->n - 1] != '\n') > lines) ends -= t->at[start++] == '\n';
    }
    if (r->error) return r->error;
    tool_put(&tool_out, t->at + start, t->n - start);
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    struct tool_text kept = {0};
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (tool_digit(o)) a.inside--;
        else if (o != 'n') return tool_usage(USAGE);
        if (!tool_option_number(&a, UINT64_MAX - 1, &lines)) return tool_usage(USAGE);
    }
    titles = a.count - a.at > 1;
    int status = tool_each_file("tail", a.word + a.at, a.count - a.at, run, &kept);
    tool_text_free(&kept);
    return tool_done(status);
}
