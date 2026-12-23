/* Renames or moves files and directories. An existing file is replaced in one step. */
#include "copy.h"
#define USAGE "mv FROM ... TO"

int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    int status = 0;
    char target[PATH_MAX];
    if (!tool_split(&a, arg) || tool_option(&a) || a.count - a.at < 2) return tool_usage(USAGE);
    const char *to = a.word[--a.count];
    if (a.count - a.at > 1 && !tool_is_directory(to)) { tool_printf("mv: %s: not a directory\n", to); return tool_done(1); }
    for (const char *from; (from = tool_next(&a));) {
        int64_t rc = copy_target(target, from, to) ? 0 : E_LIMIT;
        if (!rc && copy_same(from, target)) { tool_printf("mv: %s: this is the same file\n", from); status = 1; continue; }
        if (!rc && copy_inside(target, from)) { tool_printf("mv: %s: cannot move a directory into itself\n", from); status = 1; continue; }
        if (!rc) rc = sys_rename(from, target);
        if (rc) { tool_complain("mv", from, rc); status = 1; }
    }
    return tool_done(status);
}
