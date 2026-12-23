/* Copying one file, for cp and mv. The new contents get a temporary name first, so a full disk or a
 * power cut never leaves half a file under the final name. */
#ifndef OPENOS_COPY_H
#define OPENOS_COPY_H
#include "../lib/tool.h"

static inline int64_t copy_file(const char *from, const char *to) {
    char temp[PATH_MAX], buf[2048];
    struct file_stat a, b;
    int64_t rc = sys_stat(from, &a);
    if (rc) return rc;
    if (a.type != FILE_REGULAR || (!sys_stat(to, &b) && b.type != FILE_REGULAR)) return E_INVAL;
    if (!tool_path_temp(temp, to)) return E_LIMIT;
    int64_t in = sys_open(from, OPEN_READ);
    if (in < 0) return in;
    int64_t out = sys_open(temp, OPEN_WRITE | OPEN_CREATE | OPEN_TRUNCATE);
    if (out < 0) { sys_close(in); return out; }
    while ((rc = sys_read(in, buf, sizeof buf)) > 0) {
        for (int64_t done = 0, n; done < rc; done += n)
            if ((n = sys_hwrite(out, buf + done, (size_t)(rc - done))) <= 0) { rc = n ? n : E_IO; break; }
        if (rc < 0) break;
    }
    sys_close(in);
    sys_close(out);
    if (!rc) rc = sys_rename(temp, to);
    if (rc) sys_remove(temp);
    return rc;
}
/* Where "from" goes if "to" was given: into it if it is a directory. */
static inline bool copy_target(char out[PATH_MAX], const char *from, const char *to) {
    return tool_is_directory(to) ? tool_path_in(out, to, tool_path_base(from)) : tool_copy(out, PATH_MAX, to);
}
static inline bool copy_same(const char *a, const char *b) {
    struct file_stat x, y;
    return !sys_stat(a, &x) && !sys_stat(b, &y) && x.id == y.id;
}
static inline bool copy_inside(const char *path, const char *dir) {     /* path is dir, or below it */
    size_t n = tool_len(dir);
    return tool_starts(path, dir) && (!path[n] || path[n] == '/' || same(dir, "/"));
}
#endif
