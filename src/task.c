/* task.c: task names, paths, the task record (task.json) and the log. */
#include "tagteam/task.h"

#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SLUG_MAX 40

int tt_task_slug(const char *prompt, char *out, size_t size) {
    if (size < 5)
        return TT_ETOOBIG;
    size_t n = 0, limit = size - 1 < SLUG_MAX ? size - 1 : SLUG_MAX;
    bool dash = false; /* one dash for each run of other characters */
    for (const unsigned char *p = (const unsigned char *)prompt; *p != '\0'; p++) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            dash = n > 0;
            continue;
        }
        if (dash) {
            if (n + 1 >= limit)
                break;
            out[n++] = '-';
            dash = false;
        }
        if (n >= limit)
            break;
        out[n++] = (char)c;
    }
    out[n] = '\0';
    if (n == 0)
        return tt_copy(out, size, "task");
    return TT_OK;
}

int tt_expand_template(const char *tmpl, const char *repo, const char *task, tt_str *out) {
    for (const char *p = tmpl; *p != '\0';) {
        if (*p != '{') {
            const char *next = strchr(p, '{');
            size_t n = next != NULL ? (size_t)(next - p) : strlen(p);
            int rc = tt_str_append(out, p, n);
            if (rc != TT_OK)
                return rc;
            p += n;
            continue;
        }
        const char *end = strchr(p, '}');
        if (end == NULL)
            return TT_EINVAL;
        size_t n = (size_t)(end - p - 1);
        const char *value = NULL;
        if (n == 4 && strncmp(p + 1, "repo", 4) == 0)
            value = repo;
        else if (n == 4 && strncmp(p + 1, "task", 4) == 0)
            value = task;
        if (value == NULL)
            return TT_EINVAL;
        int rc = tt_str_appendz(out, value);
        if (rc != TT_OK)
            return rc;
        p = end + 1;
    }
    return TT_OK;
}

int tt_state_dir(tt_str *out) {
    const char *xdg = getenv("XDG_STATE_HOME");
    if (xdg != NULL && xdg[0] == '/')
        return tt_str_appendf(out, "%s/tagteam", xdg);
    const char *home = getenv("HOME");
    if (home == NULL || home[0] != '/')
        return TT_ENOENT;
    return tt_str_appendf(out, "%s/.local/state/tagteam", home);
}

static bool exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

int tt_task_unique_name(const char *state_dir, const char *want, char *out, size_t size) {
    char path[TT_PATH_MAX];
    for (int i = 1; i < 1000; i++) {
        char name[TT_NAME_MAX];
        if (i == 1)
            snprintf(name, sizeof name, "%s", want);
        else
            snprintf(name, sizeof name, "%s-%d", want, i);
        snprintf(path, sizeof path, "%s/tasks/%s", state_dir, name);
        if (!exists(path))
            return tt_copy(out, size, name);
    }
    return TT_ESTATE;
}

int tt_mkdirs(const char *path, unsigned mode) {
    char buf[TT_PATH_MAX];
    if (tt_copy(buf, sizeof buf, path) != TT_OK)
        return TT_ETOOBIG;
    for (char *p = buf + 1; *p != '\0'; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(buf, (mode_t)mode) != 0 && errno != EEXIST)
            return TT_EIO;
        *p = '/';
    }
    if (mkdir(buf, (mode_t)mode) != 0 && errno != EEXIST)
        return TT_EIO;
    return TT_OK;
}

int tt_write_file_atomic(const char *path, const char *data, size_t len, unsigned mode) {
    char tmp[TT_PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof tmp)
        return TT_ETOOBIG;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, (mode_t)mode);
    if (fd < 0)
        return TT_EIO;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, data + done, len - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            close(fd);
            unlink(tmp);
            return TT_EIO;
        }
        done += (size_t)n;
    }
    if (fsync(fd) != 0 || close(fd) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return TT_EIO;
    }
    return TT_OK;
}

int tt_task_save(const tt_task *t) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "name", t->name);
    cJSON_AddStringToObject(j, "repo", t->repo);
    cJSON_AddStringToObject(j, "worktree", t->worktree);
    cJSON_AddStringToObject(j, "branch", t->branch);
    cJSON_AddStringToObject(j, "base_commit", t->base_commit);
    cJSON_AddStringToObject(j, "ladder", t->ladder);
    cJSON_AddStringToObject(j, "data_class", t->data_class == TT_CLASS_W ? "W" : "C");
    cJSON_AddStringToObject(j, "state", t->state);
    cJSON_AddNumberToObject(j, "created_at", (double)t->created_at);
    char *text = cJSON_Print(j);
    cJSON_Delete(j);
    if (text == NULL)
        return TT_ENOMEM;
    char path[TT_PATH_MAX];
    snprintf(path, sizeof path, "%s/task.json", t->dir);
    int rc = tt_write_file_atomic(path, text, strlen(text), 0600);
    cJSON_free(text);
    return rc;
}

static void get(const cJSON *j, const char *key, char *dst, size_t size) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    tt_copy(dst, size, cJSON_IsString(v) ? v->valuestring : "");
}

int tt_task_load(const char *dir, tt_task *t) {
    char path[TT_PATH_MAX];
    snprintf(path, sizeof path, "%s/task.json", dir);
    FILE *f = fopen(path, "r");
    if (f == NULL)
        return errno == ENOENT ? TT_ENOENT : TT_EIO;
    tt_str buf;
    tt_str_init(&buf);
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0)
        tt_str_append(&buf, chunk, n);
    fclose(f);
    cJSON *j = cJSON_Parse(tt_str_cstr(&buf));
    tt_str_free(&buf);
    if (j == NULL)
        return TT_EPARSE;
    memset(t, 0, sizeof *t);
    get(j, "name", t->name, sizeof t->name);
    get(j, "repo", t->repo, sizeof t->repo);
    get(j, "worktree", t->worktree, sizeof t->worktree);
    get(j, "branch", t->branch, sizeof t->branch);
    get(j, "base_commit", t->base_commit, sizeof t->base_commit);
    get(j, "ladder", t->ladder, sizeof t->ladder);
    get(j, "state", t->state, sizeof t->state);
    char cls[4];
    get(j, "data_class", cls, sizeof cls);
    t->data_class = strcmp(cls, "C") == 0 ? TT_CLASS_C : TT_CLASS_W;
    const cJSON *c = cJSON_GetObjectItemCaseSensitive(j, "created_at");
    t->created_at = cJSON_IsNumber(c) ? (int64_t)c->valuedouble : 0;
    tt_copy(t->dir, sizeof t->dir, dir);
    cJSON_Delete(j);
    return TT_OK;
}

int tt_convo_append(const tt_task *t, const char *role, const char *rung, const char *text) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "at", (double)time(NULL));
    cJSON_AddStringToObject(j, "role", role);
    if (rung != NULL)
        cJSON_AddStringToObject(j, "rung", rung);
    cJSON_AddStringToObject(j, "text", text != NULL ? text : "");
    char *line = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (line == NULL)
        return TT_ENOMEM;
    char path[TT_PATH_MAX];
    snprintf(path, sizeof path, "%s/conversation.jsonl", t->dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    int rc = TT_OK;
    if (fd < 0) {
        rc = TT_EIO;
    } else {
        size_t len = strlen(line);
        line[len] = '\n'; /* replace the NUL; write len + 1 bytes in one call */
        if (write(fd, line, len + 1) != (ssize_t)(len + 1))
            rc = TT_EIO;
        line[len] = '\0';
        close(fd);
    }
    cJSON_free(line);
    return rc;
}
