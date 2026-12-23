/* Counts lines, words and bytes of files, or of standard input. */
#include "lib/tool.h"
struct counts { uint64_t lines, words, bytes; };

static void show(const struct counts *c, const char *name) {
    tool_printf("%lu %lu %lu%s%s\n", c->lines, c->words, c->bytes, name ? " " : "", name ? name : "");
}
static int64_t run(struct tool_reader *r, const char *name, void *context) {
    struct counts c = {0}, *total = context;
    bool in_word = false;
    for (; tool_fill_reader(r); r->at = r->have) {
        c.bytes += r->have;
        for (size_t i = r->at; i < r->have; i++) {
            bool space = tool_blank(r->buf[i]) || r->buf[i] == '\n';
            c.lines += r->buf[i] == '\n';
            c.words += !space && !in_word;
            in_word = !space;
        }
    }
    if (r->error) return r->error;
    show(&c, name);
    total->lines += c.lines;
    total->words += c.words;
    total->bytes += c.bytes;
    return 0;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    struct counts total = {0};
    if (!tool_split(&a, arg) || tool_option(&a)) return tool_usage("wc [FILE ...]");
    int status = tool_each_file("wc", a.word + a.at, a.count - a.at, run, &total);
    if (a.count - a.at > 1) show(&total, "total");
    return tool_done(status);
}
