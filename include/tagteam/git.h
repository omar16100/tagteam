/* git.h: the git operations of tagteam. Each one runs git as a child
 * process (no shell) with a timeout. */
#ifndef TAGTEAM_GIT_H
#define TAGTEAM_GIT_H

#include "tagteam/util.h"

/* The top directory of the repository that contains dir. */
int tt_git_root(const char *dir, tt_str *root);

/* The full hash of HEAD in repo. */
int tt_git_head(const char *repo, tt_str *commit);

/* git worktree add -b <branch> <path> <base>. On failure, err gets the
 * output of git. */
int tt_git_worktree_add(const char *repo, const char *path, const char *branch,
                        const char *base, tt_str *err);

/* Add a line to the info/exclude file of repo if it is not there. This
 * also works in a linked worktree, where .git is a file. */
int tt_git_exclude(const char *repo, const char *pattern);

#endif
