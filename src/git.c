/* git.c: git operations through child processes (no shell). */
#include "tagteam/git.h"

#include "tagteam/spawn.h"
#include "tagteam/task.h"

#include <stdio.h>
#include <string.h>

#define GIT_TIMEOUT_MS 60000
#define GIT_MAX_OUTPUT (1u << 20)

int tt_git(const char *dir, const char *const *args, tt_str *out, tt_str *err, int *exit_code) {
    const char *argv[16];
    tt_str sink_out, sink_err;
    tt_str_init(&sink_out);
    tt_str_init(&sink_err);
    size_t n = 0;
    argv[n++] = "git";
    argv[n++] = "-C";
    argv[n++] = dir;
    for (size_t i = 0; args[i] != NULL && n < 15; i++)
        argv[n++] = args[i];
    argv[n] = NULL;
    tt_spawn_opts o = {argv, NULL, NULL, false};
    int code = -1;
    int rc = tt_run_split(&o, GIT_TIMEOUT_MS, GIT_MAX_OUTPUT, out != NULL ? out : &sink_out,
                          err != NULL ? err : &sink_err, &code);
    tt_str_free(&sink_out);
    tt_str_free(&sink_err);
    if (exit_code != NULL)
        *exit_code = code;
    return rc;
}

/* Run git; TT_EIO if its exit status is not 0. */
static int git(const char *dir, const char *const *args, tt_str *out, tt_str *err) {
    int code = -1;
    int rc = tt_git(dir, args, out, err, &code);
    if (rc != TT_OK)
        return rc;
    return code == 0 ? TT_OK : TT_EIO;
}

static void trim(tt_str *s) {
    while (s->len > 0 && (s->p[s->len - 1] == '\n' || s->p[s->len - 1] == '\r'))
        s->p[--s->len] = '\0';
}

static int git_line(const char *dir, const char *const *args, tt_str *out) {
    tt_str err;
    tt_str_init(&err);
    int rc = git(dir, args, out, &err);
    tt_str_free(&err);
    if (rc == TT_OK)
        trim(out);
    return rc;
}

int tt_git_root(const char *dir, tt_str *root) {
    const char *args[] = {"rev-parse", "--show-toplevel", NULL};
    int rc = git_line(dir, args, root);
    return rc == TT_EIO ? TT_ENOENT : rc;
}

int tt_git_head(const char *repo, tt_str *commit) {
    const char *args[] = {"rev-parse", "--verify", "HEAD", NULL};
    return git_line(repo, args, commit);
}

int tt_git_worktree_add(const char *repo, const char *path, const char *branch,
                        const char *base, tt_str *err) {
    const char *args[] = {"worktree", "add", "-q", "-b", branch, path, base, NULL};
    tt_str out;
    tt_str_init(&out);
    int rc = git(repo, args, &out, err);
    tt_str_free(&out);
    trim(err);
    return rc;
}

int tt_git_exclude(const char *repo, const char *pattern) {
    const char *args[] = {"rev-parse", "--path-format=absolute", "--git-path", "info/exclude", NULL};
    tt_str path;
    tt_str_init(&path);
    int rc = git_line(repo, args, &path);
    if (rc != TT_OK) {
        tt_str_free(&path);
        return rc;
    }
    /* Read the file and look for the pattern on its own line. */
    tt_str body;
    tt_str_init(&body);
    FILE *f = fopen(tt_str_cstr(&path), "r");
    if (f != NULL) {
        char chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof chunk, f)) > 0)
            tt_str_append(&body, chunk, n);
        fclose(f);
    }
    bool found = false;
    for (const char *p = tt_str_cstr(&body); *p != '\0' && !found;) {
        const char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        found = n == strlen(pattern) && strncmp(p, pattern, n) == 0;
        p += n + (nl != NULL ? 1 : 0);
    }
    if (!found) {
        char dir[TT_PATH_MAX];
        tt_copy(dir, sizeof dir, tt_str_cstr(&path));
        char *slash = strrchr(dir, '/');
        if (slash != NULL) {
            *slash = '\0';
            tt_mkdirs(dir, 0755);
        }
        f = fopen(tt_str_cstr(&path), "a");
        if (f == NULL) {
            rc = TT_EIO;
        } else {
            bool need_nl = body.len > 0 && body.p[body.len - 1] != '\n';
            if (fprintf(f, "%s%s\n", need_nl ? "\n" : "", pattern) < 0)
                rc = TT_EIO;
            if (fclose(f) != 0)
                rc = TT_EIO;
        }
    }
    tt_str_free(&body);
    tt_str_free(&path);
    return rc;
}
