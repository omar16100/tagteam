/* test_pathcheck.c: tests for tt_path_inside. */
#include "tagteam/pathcheck.h"
#include "helpers.h"
#include "t.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static void paths_inside_and_outside(void) {
    char root[1024], p[1200], outside[1024];
    T_EQ_INT(th_tmpdir(root, sizeof root), 0);
    T_EQ_INT(th_tmpdir(outside, sizeof outside), 0);
    snprintf(p, sizeof p, "%s/src", root);
    mkdir(p, 0755);

    snprintf(p, sizeof p, "%s/src/a.c", root);
    T_CHECK(tt_path_inside(p, root));                 /* new file, parent exists */
    snprintf(p, sizeof p, "%s/new/dir/b.c", root);
    T_CHECK(tt_path_inside(p, root));                 /* new directories */
    T_CHECK(tt_path_inside("src/c.c", root));         /* relative to root */
    T_CHECK(!tt_path_inside(root, root));             /* the root itself is not a file */

    snprintf(p, sizeof p, "%s/x.txt", outside);
    T_CHECK(!tt_path_inside(p, root));                /* another directory */
    T_CHECK(!tt_path_inside("/etc/passwd", root));
    snprintf(p, sizeof p, "%s/../escape.txt", root);
    T_CHECK(!tt_path_inside(p, root));                /* a ".." part */
    T_CHECK(!tt_path_inside("src/../../escape.txt", root));
    snprintf(p, sizeof p, "%s/.git/hooks/pre-commit", root);
    T_CHECK(!tt_path_inside(p, root));                /* the git directory */
    T_CHECK(!tt_path_inside(".git", root));
    T_CHECK(!tt_path_inside("", root));
    T_CHECK(!tt_path_inside(NULL, root));

    /* A root with the same prefix is not inside: /x/app vs /x/app2. */
    char sibling[1100];
    snprintf(sibling, sizeof sibling, "%s2", root);
    mkdir(sibling, 0755);
    snprintf(p, sizeof p, "%s/a.c", sibling);
    T_CHECK(!tt_path_inside(p, root));

    /* A symlink in root that points out of root. */
    char link[1200];
    snprintf(link, sizeof link, "%s/link", root);
    T_EQ_INT(symlink(outside, link), 0);
    snprintf(p, sizeof p, "%s/link/out.txt", root);
    T_CHECK(!tt_path_inside(p, root));
    snprintf(p, sizeof p, "%s/file-link", root);
    char target[1200];
    snprintf(target, sizeof target, "%s/target.txt", outside);
    FILE *f = fopen(target, "w");
    if (f != NULL)
        fclose(f);
    T_EQ_INT(symlink(target, p), 0);
    T_CHECK(!tt_path_inside(p, root));                /* an existing file that is a symlink */
}

static void dangling_symlinks_and_git_case(void) {
    char root[1024], outside[1024], link[1200], p[1300];
    T_EQ_INT(th_tmpdir(root, sizeof root), 0);
    T_EQ_INT(th_tmpdir(outside, sizeof outside), 0);
    /* A symlink to a file that does not exist yet: a write would create it
     * outside root. */
    char missing[1200];
    snprintf(missing, sizeof missing, "%s/authorized_keys", outside);
    snprintf(link, sizeof link, "%s/evil", root);
    T_EQ_INT(symlink(missing, link), 0);
    T_CHECK(!tt_path_inside(link, root));
    T_CHECK(!tt_path_inside("evil", root));
    /* A symlink to a directory that does not exist. */
    char missing_dir[1200];
    snprintf(missing_dir, sizeof missing_dir, "%s/no/such/dir", outside);
    snprintf(link, sizeof link, "%s/d", root);
    T_EQ_INT(symlink(missing_dir, link), 0);
    snprintf(p, sizeof p, "%s/d/x.txt", root);
    T_CHECK(!tt_path_inside(p, root));
    /* .git in another case is the same entry on a case-insensitive file system. */
    T_CHECK(!tt_path_inside(".GIT/config", root));
    T_CHECK(!tt_path_inside("sub/.Git", root));
    T_CHECK(tt_path_inside("sub/.github/workflows/ci.yml", root));
}

void suite_pathcheck(void) {
    T_RUN(paths_inside_and_outside);
    T_RUN(dangling_symlinks_and_git_case);
}
