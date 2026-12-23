/* Visits everything below a directory. */
#ifndef OPENOS_TOOL_WALK_H
#define OPENOS_TOOL_WALK_H
#include "tool_path.h"

enum tool_walk_next {
    TOOL_WALK_ON,                           /* continue; enter it if it is a directory */
    TOOL_WALK_SKIP,                         /* do not enter this directory */
    TOOL_WALK_GONE,                         /* the visitor has deleted it */
    TOOL_WALK_STOP
};
/* Called for every file and directory, with "after" false, and a second time for a directory after its
 * contents, with "after" true. path is the walker's own buffer: do not change it. */
typedef enum tool_walk_next tool_visit(void *context, const char *path, const struct dirent *d, bool after);

/* path must be a directory and is used as the buffer. Returns 0, 1 if stopped, or an error
 * with the path where it happened in the buffer. */
static inline int64_t tool_walk(char path[PATH_MAX], tool_visit *visit, void *context) {
    size_t end = tool_len(path);
    struct dirent d;
    int64_t rc;
    for (uint64_t i = 0; (rc = sys_list(path, i, &d)) == 1; i++) {
        size_t n = end;
        if (n > 1) path[n++] = '/';         /* the path "/" already ends with one */
        if (n + tool_len(d.name) >= PATH_MAX) { path[end] = '\0'; return E_LIMIT; }
        tool_copy(path + n, PATH_MAX - n, d.name);
        enum tool_walk_next next = visit(context, path, &d, false);
        if (next == TOOL_WALK_ON && d.type == FILE_DIRECTORY) {
            if ((rc = tool_walk(path, visit, context))) return rc;
            next = visit(context, path, &d, true);
        }
        path[end] = '\0';
        if (next == TOOL_WALK_STOP) return 1;
        if (next == TOOL_WALK_GONE) i--;    /* the entries after it have moved up */
    }
    return rc;
}
#endif
