/* Shows the lines in which a pattern occurs. The patterns are described in lib/tool_match.h.
 * Exit status: 0 found, 1 not found, 2 a problem. */
#include "../lib/tool.h"
#define USAGE "grep [-i] [-v] [-n] [-c] [-F] PATTERN [FILE ...]   (-F: plain text)"
static struct tool_pattern pattern;
static struct tool_text line;
static bool invert, numbers, count_only, names, found;

static int64_t run(struct tool_reader *r, const char *name, void *context) {
    uint64_t number = 0, hits = 0;
    int64_t rc;
    (void)context;
    while ((rc = tool_line(r, &line)) == 1) {
        number++;
        if (tool_pattern_in(&pattern, line.at ? line.at : "", line.n) == invert) continue;
        hits++;
        found = true;
        if (count_only) continue;
        if (names) tool_printf("%s:", name);
        if (numbers) tool_printf("%lu:", number);
        tool_put(&tool_out, line.at, line.n);
        tool_put(&tool_out, "\n", 1);
        if (!name) tool_flush(&tool_out);
        if (tool_out.error) return 1;
    }
    if (count_only && !rc) {
        if (names) tool_printf("%s:", name);
        tool_printf("%lu\n", hits);
    }
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    bool plain = false, fold = false;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (o == 'i') fold = true;
        else if (o == 'v') invert = true;
        else if (o == 'n') numbers = true;
        else if (o == 'c') count_only = true;
        else if (o == 'F') plain = true;
        else return tool_usage(USAGE);
    }
    const char *text = tool_next(&a);
    if (!text) return tool_usage(USAGE);
    if (!tool_pattern_init(&pattern, text, plain, fold)) { tool_printf("grep: bad pattern: %s\n", text); return tool_done(2); }
    names = a.count - a.at > 1;
    int status = tool_each_file("grep", a.word + a.at, a.count - a.at, run, NULL);
    tool_text_free(&line);
    return tool_done(status ? status : found ? 0 : 1);
}
