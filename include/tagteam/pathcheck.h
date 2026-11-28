/* pathcheck.h: is a path inside a directory, after symlinks are resolved?
 *
 * tagteam uses this check before it allows a file edit of an agent. */
#ifndef TAGTEAM_PATHCHECK_H
#define TAGTEAM_PATHCHECK_H

#include <stdbool.h>

/* True if path is inside root. A relative path is relative to root. The
 * path need not exist: the deepest part that exists is resolved with
 * realpath(3), so a symlink that points out of root is found. A path is never
 * inside if it has a ".." part, a ".git" part below root (in any case), or an
 * entry that exists but does not resolve (a dangling symlink or a loop).
 *
 * Limit: the agent writes after this check. Under --approve edits the agent
 * has no shell, so it cannot make a symlink in that gap. */
bool tt_path_inside(const char *path, const char *root);

#endif
