/* git.h: the git operations of tagteam. Each one runs git as a child
 * process (no shell) with a timeout. */
#ifndef TAGTEAM_GIT_H
#define TAGTEAM_GIT_H

#include "tagteam/util.h"

/* Run "git -C dir <args...>" (args NULL-terminated, at most 12). out gets
 * stdout and err gets stderr (either can be NULL); exit_code gets the exit
 * status. Returns TT_OK if git ran, also when its exit status is not 0. */
int tt_git(const char *dir, const char *const *args, tt_str *out, tt_str *err, int *exit_code);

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
