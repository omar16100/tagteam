/* pathcheck.c: is a path inside a directory, after symlinks are resolved? */
#include "tagteam/pathcheck.h"

#include "tagteam/util.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* True if one "/"-separated part of p equals name. Without case if nocase
 * (macOS file systems usually ignore case, so ".GIT" is ".git"). */
static bool has_part(const char *p, const char *name, bool nocase) {
    size_t n = strlen(name);
    while (*p != '\0') {
        while (*p == '/')
            p++;
        const char *end = strchr(p, '/');
        size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
        if (len == n && (nocase ? strncasecmp(p, name, n) : strncmp(p, name, n)) == 0)
            return true;
        p += len;
    }
    return false;
}

bool tt_path_inside(const char *path, const char *root) {
    if (path == NULL || path[0] == '\0' || root == NULL)
        return false;
    char real_root[PATH_MAX], full[PATH_MAX], prefix[PATH_MAX], resolved[PATH_MAX];
    if (realpath(root, real_root) == NULL)
        return false;
    int n = path[0] == '/' ? snprintf(full, sizeof full, "%s", path)
                           : snprintf(full, sizeof full, "%s/%s", root, path);
    if (n < 0 || (size_t)n >= sizeof full || has_part(full, "..", false))
        return false;

    /* Resolve the deepest part that exists; keep the rest as it is. An entry
     * that exists but does not resolve (a dangling symlink, a loop) is a way
     * out of root: a write would follow it, so it is never inside. */
    tt_copy(prefix, sizeof prefix, full);
    const char *rest = "";
    for (;;) {
        if (realpath(prefix, resolved) != NULL)
            break;
        struct stat st;
        if (lstat(prefix, &st) == 0)
            return false;
        char *slash = strrchr(prefix, '/');
        if (slash == NULL || slash == prefix)
            return false;
        *slash = '\0';
        rest = full + (slash - prefix) + 1;
    }
    char target[PATH_MAX];
    n = rest[0] != '\0' ? snprintf(target, sizeof target, "%s/%s", resolved, rest)
                        : snprintf(target, sizeof target, "%s", resolved);
    if (n < 0 || (size_t)n >= sizeof target)
        return false;

    size_t rl = strlen(real_root);
    if (strncmp(target, real_root, rl) != 0 || target[rl] != '/' || target[rl + 1] == '\0')
        return false;
    return !has_part(target + rl + 1, ".git", true);
}
