/* test_git.c: tests for the git helpers, with a temporary repository. */
#include "tagteam/git.h"
#include "tagteam/spawn.h"
#include "t.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int sh(const char *script, tt_str *out) {
    const char *argv[] = {"/bin/sh", "-c", script, NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    int code = -1;
    tt_str_clear(out);
    if (tt_run_capture(&o, 20000, 1u << 16, out, &code) != TT_OK)
        return -1;
    return code;
}

/* A repository with one commit; the path is in repo (resolved, no symlinks). */
static int make_repo(char *repo, size_t size) {
    char tmpl[] = "/tmp/tagteam-git-test.XXXXXX";
    if (mkdtemp(tmpl) == NULL)
        return -1;
    char real[1024];
    if (realpath(tmpl, real) == NULL)
        return -1;
    snprintf(repo, size, "%s/app", real);
    char script[2048];
    snprintf(script, sizeof script,
             "set -e; mkdir -p '%s/sub' && cd '%s' && git init -q -b main && echo hi > README && "
             "git add README && git -c user.name=t -c user.email=t@example.com commit -q -m init",
             repo, repo);
    tt_str out;
    tt_str_init(&out);
    int rc = sh(script, &out);
    tt_str_free(&out);
    return rc;
}

static void root_and_head(void) {
    char repo[1024], sub[1100];
    T_EQ_INT(make_repo(repo, sizeof repo), 0);
    snprintf(sub, sizeof sub, "%s/sub", repo);
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(tt_git_root(sub, &s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), repo);
    tt_str_clear(&s);
    T_EQ_INT(tt_git_head(repo, &s), TT_OK);
    T_EQ_INT(s.len, 40);
    tt_str_clear(&s);
    T_EQ_INT(tt_git_root("/", &s), TT_ENOENT);
    tt_str_free(&s);
}

static void worktree_add_makes_branch_and_files(void) {
    char repo[1024], wt[1100], script[2400];
    T_EQ_INT(make_repo(repo, sizeof repo), 0);
    snprintf(wt, sizeof wt, "%s.tagteam/oauth", repo);
    tt_str head, err, out;
    tt_str_init(&head);
    tt_str_init(&err);
    tt_str_init(&out);
    T_EQ_INT(tt_git_head(repo, &head), TT_OK);
    T_EQ_INT(tt_git_worktree_add(repo, wt, "tagteam/oauth", tt_str_cstr(&head), &err), TT_OK);
    snprintf(script, sizeof script, "cat '%s/README' && git -C '%s' branch --show-current", wt, wt);
    T_EQ_INT(sh(script, &out), 0);
    T_EQ_STR(tt_str_cstr(&out), "hi\ntagteam/oauth\n");
    /* The same branch again fails, and err says why. */
    tt_str_clear(&err);
    snprintf(wt, sizeof wt, "%s.tagteam/oauth-again", repo);
    T_EQ_INT(tt_git_worktree_add(repo, wt, "tagteam/oauth", tt_str_cstr(&head), &err), TT_EIO);
    T_CONTAINS(tt_str_cstr(&err), "tagteam/oauth");
    tt_str_free(&head);
    tt_str_free(&err);
    tt_str_free(&out);
}

static void exclude_once_also_from_a_worktree(void) {
    char repo[1024], wt[1100], script[2400];
    T_EQ_INT(make_repo(repo, sizeof repo), 0);
    snprintf(wt, sizeof wt, "%s.tagteam/x", repo);
    tt_str head, err, out;
    tt_str_init(&head);
    tt_str_init(&err);
    tt_str_init(&out);
    tt_git_head(repo, &head);
    T_EQ_INT(tt_git_worktree_add(repo, wt, "tagteam/x", tt_str_cstr(&head), &err), TT_OK);
    T_EQ_INT(tt_git_exclude(wt, ".tagteam/"), TT_OK);
    T_EQ_INT(tt_git_exclude(wt, ".tagteam/"), TT_OK);
    T_EQ_INT(tt_git_exclude(repo, ".tagteam/"), TT_OK);
    snprintf(script, sizeof script,
             "grep -c '^\\.tagteam/$' \"$(git -C '%s' rev-parse --path-format=absolute --git-path info/exclude)\"",
             wt);
    T_EQ_INT(sh(script, &out), 0);
    T_EQ_STR(tt_str_cstr(&out), "1\n");
    /* The pattern works: a file in .tagteam/ is not shown as untracked. */
    snprintf(script, sizeof script,
             "mkdir -p '%s/.tagteam' && echo x > '%s/.tagteam/h.md' && git -C '%s' status --porcelain",
             wt, wt, wt);
    T_EQ_INT(sh(script, &out), 0);
    T_EQ_STR(tt_str_cstr(&out), "");
    tt_str_free(&head);
    tt_str_free(&err);
    tt_str_free(&out);
}

void suite_git(void) {
    T_RUN(root_and_head);
    T_RUN(worktree_add_makes_branch_and_files);
    T_RUN(exclude_once_also_from_a_worktree);
}
