/* A small program to start from. Build it:  sdk/build.sh sdk/template/greet.c
 * It greets every word of its argument and counts what you type until Ctrl+D. */
#include "lib/tool.h"

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;                        /* always 0; the kernel's own tests look at it */
    struct tool_args args;
    if (!tool_split(&args, arg)) return tool_usage("greet [NAME ...]");
    for (const char *name; (name = tool_next(&args));) tool_printf("Hello, %s!\n", name);

    static struct tool_reader in;           /* large buffers belong here, not on the 64 KiB stack */
    struct tool_text line = {0};
    uint64_t lines = 0;
    int64_t rc;
    tool_printf("Type something, Ctrl+D ends.\n");
    tool_flush(&tool_out);                  /* output is buffered: show it before waiting */
    tool_reader_init(&in, 0);
    while ((rc = tool_line(&in, &line)) == 1) lines++;
    tool_text_free(&line);
    if (rc < 0) { tool_complain("greet", "input", rc); return tool_done(1); }
    tool_printf("You typed %lu lines.\n", lines);
    return tool_done(0);                    /* writes out the buffer; 0 means success */
}
