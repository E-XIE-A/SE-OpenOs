/* The kernel accepts only absolute paths without empty, "." or ".." parts. */
#ifndef OPENOS_TOOL_PATH_H
#define OPENOS_TOOL_PATH_H
#include "tool_str.h"

/* The absolute path of "path" as seen from the directory "from". ".." at the top stays there.
 * False if it is too long. out must be another buffer than the two inputs. */
static inline bool tool_path_join(char out[PATH_MAX], const char *from, const char *path) {
    size_t n = 0;
    for (int part = path[0] == '/'; part < 2; part++) {
        const char *s = part ? path : from;
        while (*s) {
            size_t len = 0;
            while (*s == '/') s++;
            while (s[len] && s[len] != '/') len++;
            if (len == 2 && s[0] == '.' && s[1] == '.') { while (n && out[--n] != '/') { } }
            else if (len && !(len == 1 && s[0] == '.')) {
                if (len + 1 >= PATH_MAX - n) return false;
                out[n++] = '/';
                tool_move(out + n, s, len);
                n += len;
            }
            s += len;
        }
    }
    if (!n) out[n++] = '/';
    out[n] = '\0';
    return true;
}
static inline const char *tool_path_base(const char *path) {    /* the last part; "" for "/" */
    const char *base = path;
    for (; *path; path++) if (*path == '/') base = path + 1;
    return base;
}
/* dir + "/" + name. False if it is too long. */
static inline bool tool_path_in(char out[PATH_MAX], const char *dir, const char *name) {
    return tool_copy(out, PATH_MAX, dir) && (tool_ends(dir, "/") || tool_append(out, PATH_MAX, "/")) && tool_append(out, PATH_MAX, name);
}
/* A name for a temporary file next to path, for a safe replacement: write it, then rename it. */
static inline bool tool_path_temp(char out[PATH_MAX], const char *path) {
    static unsigned count;
    size_t dir = (size_t)(tool_path_base(path) - path), n = dir;
    if (dir + 24 > PATH_MAX) return false;
    tool_move(out, path, dir);
    out[n] = '\0';
    tool_append(out, PATH_MAX, ".new-");
    uint64_t v = (uint64_t)sys_getpid() * 100 + count++ % 100;
    char digits[20];
    int i = 20;
    do digits[--i] = (char)('0' + v % 10); while (v /= 10);
    n = tool_len(out);
    if (n + (size_t)(20 - i) + 1 > PATH_MAX) return false;
    tool_move(out + n, digits + i, (size_t)(20 - i));
    out[n + (size_t)(20 - i)] = '\0';
    return true;
}
static inline bool tool_is_directory(const char *path) {
    struct file_stat s;
    return !sys_stat(path, &s) && s.type == FILE_DIRECTORY;
}
#endif
