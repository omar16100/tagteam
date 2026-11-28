/* pathcheck.h: is a path inside a directory, after symlinks are resolved?
 *
 * tagteam uses this check before it allows a file edit of an agent. */
#ifndef TAGTEAM_PATHCHECK_H
#define TAGTEAM_PATHCHECK_H

#include <stdbool.h>

/* True if path is inside root. A relative path is relative to root. The
 * path need not exist: the deepest part that exists is resolved with
 * realpath(3), so a symlink that points out of root is found. A path with a
 * ".." part, or with a ".git" part below root, is never inside. */
bool tt_path_inside(const char *path, const char *root);

#endif
