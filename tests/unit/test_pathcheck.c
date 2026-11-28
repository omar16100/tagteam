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

void suite_pathcheck(void) {
    T_RUN(paths_inside_and_outside);
}
