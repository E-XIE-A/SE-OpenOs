/* Makes directories; with -p also the missing ones above, and an existing one is fine. */
#include "../lib/tool.h"
#define USAGE "mkdir [-p] DIR ..."

static int64_t with_parents(const char *path) {
    char part[PATH_MAX];
    int64_t rc = 0;
    if (!tool_copy(part, sizeof part, path)) return E_INVAL;
    for (size_t i = 1; !rc && part[0]; i++) {
        char c = part[i];
        if (c && c != '/') continue;
        part[i] = '\0';
        if (!tool_is_directory(part)) rc = sys_mkdir(part);
        part[i] = c;
        if (!c) break;
    }
    return rc;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    bool parents = false;
    int status = 0;
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) if (o == 'p') parents = true; else return tool_usage(USAGE);
    if (a.at == a.count) return tool_usage(USAGE);
    for (const char *path; (path = tool_next(&a));) {
        int64_t rc = parents ? with_parents(path) : sys_mkdir(path);
        if (rc) { tool_complain("mkdir", path, rc); status = 1; }
    }
    return tool_done(status);
}
