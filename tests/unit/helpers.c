/* helpers.c: shared helpers for the unit tests. */
#include "helpers.h"

#include "tagteam/spawn.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int th_sh(const char *script, tt_str *out) {
    const char *argv[] = {"/bin/sh", "-c", script, NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    int code = -1;
    tt_str_clear(out);
    if (tt_run_capture(&o, 30000, 1u << 16, out, &code) != TT_OK)
        return -1;
    return code;
}

int th_tmpdir(char *dir, size_t size) {
    char tmpl[] = "/tmp/tagteam-test.XXXXXX";
    char real[PATH_MAX];
    if (mkdtemp(tmpl) == NULL || realpath(tmpl, real) == NULL)
        return -1;
    return tt_copy(dir, size, real) == TT_OK ? 0 : -1;
}

int th_repo(char *repo, size_t size) {
    char base[PATH_MAX];
    if (th_tmpdir(base, sizeof base) != 0)
        return -1;
    snprintf(repo, size, "%s/app", base);
    char script[PATH_MAX * 2 + 256];
    snprintf(script, sizeof script,
             "set -e; mkdir -p '%s/sub' && cd '%s' && git init -q -b main && echo hi > README && "
             "git add README && git -c user.name=t -c user.email=t@example.com commit -q -m init",
             repo, repo);
    tt_str out;
    tt_str_init(&out);
    int rc = th_sh(script, &out);
    tt_str_free(&out);
    return rc;
}

int th_read(const char *path, tt_str *out) {
    FILE *f = fopen(path, "r");
    if (f == NULL)
        return -1;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        tt_str_append(out, buf, n);
    fclose(f);
    return 0;
}
