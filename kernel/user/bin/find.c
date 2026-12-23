/* Lists everything below a directory. PATTERN is for the name: * is any text, ? one character. */
#include "../lib/tool.h"
#define USAGE "find [-f] [-d] [DIR [PATTERN]]   (-f: only files, -d: only directories)"
static const char *pattern;
static uint32_t only;

static enum tool_walk_next visit(void *context, const char *path, const struct dirent *d, bool after) {
    (void)context;
    if (!after && (!only || d->type == only) && (!pattern || tool_match_name(pattern, d->name))) tool_printf("%s\n", path);
    return tool_out.error ? TOOL_WALK_STOP : TOOL_WALK_ON;
}
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct tool_args a;
    char path[PATH_MAX];
    if (!tool_split(&a, arg)) return tool_usage(USAGE);
    for (char o; (o = tool_option(&a));) {
        if (o == 'f') only = FILE_REGULAR;
        else if (o == 'd') only = FILE_DIRECTORY;
        else return tool_usage(USAGE);
    }
    if (a.count - a.at > 2) return tool_usage(USAGE);
    const char *from = tool_next(&a);
    pattern = tool_next(&a);
    int64_t rc = tool_copy(path, sizeof path, from ? from : "/") ? tool_walk(path, visit, NULL) : E_INVAL;
    if (rc < 0) tool_complain("find", path, rc);
    return tool_done(rc < 0);
}
