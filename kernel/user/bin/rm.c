/* Deletes files and empty directories; with -r directories and everything in them. There is no undo. */
#include "../lib/tool.h"
#define USAGE "rm [-r] PATH ..."
static int status;

static void problem(const char *path, int64_t rc) { tool_complain("rm", path, rc); status = 1; }
static enum tool_walk_next visit(void *context, const char *path, const struct dirent *d, bool after) {
    (void)context;
    if (d->type == FILE_DIRECTORY && !after) return TOOL_WALK_ON;
    int64_t rc = sys_remove(path);
    if (!rc) return TOOL_WALK_GONE;
    problem(path, rc);
    return rc == E_IO ? TOOL_WALK_STOP : TOOL_WALK_ON;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    bool deep = false;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) if (o == 'r') deep = true; else return tool_usage(USAGE);
    if (a.at == a.count) return tool_usage(USAGE);
    for (const char *path; (path = tool_next(&a));) {
        int64_t rc = 0;
        if (same(path, "/")) { tool_printf("rm: the whole disk cannot be deleted\n"); status = 1; continue; }
        if (deep && tool_is_directory(path)) {
            char buf[PATH_MAX];
            tool_copy(buf, sizeof buf, path);
            if ((rc = tool_walk(buf, visit, NULL)) < 0) problem(buf, rc);
            if (rc) continue;
        }
        if ((rc = sys_remove(path))) problem(path, rc);
    }
    return tool_done(status);
}
