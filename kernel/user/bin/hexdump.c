/* Shows bytes as hexadecimal numbers and as characters. */
#include "../lib/tool.h"
#define USAGE "hexdump [-n BYTES] [FILE]"
static uint64_t limit = UINT64_MAX;

static int64_t run(struct tool_reader *r, const char *name, void *context) {
    uint64_t at = 0;
    (void)name;
    (void)context;
    for (int n = 16; n == 16;) {
        uint8_t row[16];
        int c;
        for (n = 0; n < 16 && at + (uint64_t)n < limit && (c = tool_getc(r)) >= 0;) row[n++] = (uint8_t)c;
        if (!n) break;
        tool_printf("%08lx ", at);
        for (int i = 0; i < 16; i++) {
            if (i == 8) tool_put(&tool_out, " ", 1);
            if (i < n) tool_printf(" %02x", row[i]); else tool_put(&tool_out, "   ", 3);
        }
        tool_put(&tool_out, "  |", 3);
        for (int i = 0; i < n; i++) tool_put(&tool_out, row[i] >= 32 && row[i] < 127 ? (char *)&row[i] : ".", 1);
        tool_put(&tool_out, "|\n", 2);
        if (tool_out.error) return 1;
        at += (uint64_t)n;
    }
    return r->error;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) if (o != 'n' || !tool_option_number(&a, UINT64_MAX, &limit)) return tool_usage(USAGE);
    if (a.count - a.at > 1) return tool_usage(USAGE);
    return tool_done(tool_each_file("hexdump", a.word + a.at, a.count - a.at, run, NULL));
}
