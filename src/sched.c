/* sched.c: quota blocks (pools.json) and the choice of the next rung.
 *
 * pools.json: {"blocks":[{"pool","window","model","until"}, ...]}.
 * Writers hold an exclusive flock(2) and rewrite the file in place (a
 * rename would move the file away from the lock); readers hold a shared one. */
#include "tagteam/sched.h"

#include "tagteam/reset.h"

#include "cJSON.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

void tt_pools_init(tt_pools *p) {
    p->b = NULL;
    p->n = p->cap = 0;
}

void tt_pools_free(tt_pools *p) {
    free(p->b);
    tt_pools_init(p);
}

static int push_block(tt_pools *p, const tt_block *b) {
    if (p->n == p->cap) {
        size_t cap = p->cap != 0 ? p->cap * 2 : 8;
        tt_block *nb = realloc(p->b, cap * sizeof *nb);
        if (nb == NULL)
            return TT_ENOMEM;
        p->b = nb;
        p->cap = cap;
    }
    p->b[p->n++] = *b;
    return TT_OK;
}

static int read_fd(int fd, tt_str *out) {
    char buf[4096];
    ssize_t n;
    lseek(fd, 0, SEEK_SET);
    while ((n = read(fd, buf, sizeof buf)) > 0)
        tt_str_append(out, buf, (size_t)n);
    return n < 0 ? TT_EIO : TT_OK;
}

static int parse(const char *text, tt_pools *p) {
    tt_pools_init(p);
    if (text[0] == '\0')
        return TT_OK;
    cJSON *root = cJSON_Parse(text);
    if (root == NULL)
        return TT_EPARSE;
    const cJSON *b;
    cJSON_ArrayForEach(b, cJSON_GetObjectItemCaseSensitive(root, "blocks")) {
        tt_block x;
        memset(&x, 0, sizeof x);
        const char *pool = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b, "pool"));
        const char *win = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b, "window"));
        const char *model = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b, "model"));
        const cJSON *until = cJSON_GetObjectItemCaseSensitive(b, "until");
        if (pool == NULL || !cJSON_IsNumber(until))
            continue;
        tt_copy(x.pool, sizeof x.pool, pool);
        tt_copy(x.window, sizeof x.window, win != NULL ? win : "unknown");
        tt_copy(x.model, sizeof x.model, model != NULL ? model : "");
        x.until = (int64_t)until->valuedouble;
        push_block(p, &x);
    }
    cJSON_Delete(root);
    return TT_OK;
}

static char *print(const tt_pools *p) {
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "blocks");
    for (size_t i = 0; i < p->n; i++) {
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "pool", p->b[i].pool);
        cJSON_AddStringToObject(b, "window", p->b[i].window);
        cJSON_AddStringToObject(b, "model", p->b[i].model);
        cJSON_AddNumberToObject(b, "until", (double)p->b[i].until);
        cJSON_AddItemToArray(arr, b);
    }
    char *text = cJSON_Print(root);
    cJSON_Delete(root);
    return text;
}

int tt_pools_load(const char *path, tt_pools *p) {
    tt_pools_init(p);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return TT_OK; /* no blocks yet */
    flock(fd, LOCK_SH);
    tt_str text;
    tt_str_init(&text);
    int rc = read_fd(fd, &text);
    flock(fd, LOCK_UN);
    close(fd);
    if (rc == TT_OK)
        rc = parse(tt_str_cstr(&text), p);
    tt_str_free(&text);
    return rc;
}

static int write_fd(int fd, const char *text) {
    size_t len = strlen(text);
    if (ftruncate(fd, 0) != 0 || lseek(fd, 0, SEEK_SET) != 0)
        return TT_EIO;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, text + done, len - done);
        if (n <= 0)
            return TT_EIO;
        done += (size_t)n;
    }
    return fsync(fd) == 0 ? TT_OK : TT_EIO;
}

int tt_pools_save(const char *path, const tt_pools *p) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return TT_EIO;
    flock(fd, LOCK_EX);
    char *text = print(p);
    int rc = text != NULL ? write_fd(fd, text) : TT_ENOMEM;
    cJSON_free(text);
    flock(fd, LOCK_UN);
    close(fd);
    return rc;
}

int tt_pools_add(const char *path, const tt_block *add, int64_t now) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return TT_EIO;
    flock(fd, LOCK_EX);
    tt_str text;
    tt_str_init(&text);
    tt_pools old, kept;
    int rc = read_fd(fd, &text);
    if (rc == TT_OK)
        rc = parse(tt_str_cstr(&text), &old);
    tt_str_free(&text);
    tt_pools_init(&kept);
    if (rc == TT_OK) {
        for (size_t i = 0; i < old.n; i++) {
            const tt_block *b = &old.b[i];
            bool same = strcmp(b->pool, add->pool) == 0 && strcmp(b->window, add->window) == 0 &&
                        strcmp(b->model, add->model) == 0;
            if (!same && b->until > now)
                push_block(&kept, b);
        }
        push_block(&kept, add);
        char *out = print(&kept);
        rc = out != NULL ? write_fd(fd, out) : TT_ENOMEM;
        cJSON_free(out);
        tt_pools_free(&old);
    }
    tt_pools_free(&kept);
    flock(fd, LOCK_UN);
    close(fd);
    return rc;
}

int64_t tt_rung_blocked(const tt_pools *p, const tt_rung *r, int64_t now) {
    int64_t until = 0;
    for (size_t i = 0; i < p->n; i++) {
        const tt_block *b = &p->b[i];
        if (b->until <= now || strcmp(b->pool, r->agent->pool) != 0)
            continue;
        if (b->model[0] != '\0' && strcmp(b->model, r->model) != 0)
            continue;
        if (b->until > until)
            until = b->until;
    }
    return until;
}

void tt_sched_pick(const tt_ladder *l, tt_data_class cls, const tt_pools *p, int64_t now,
                   const bool *broken, tt_pick *out) {
    out->rung = NULL;
    out->index = 0;
    out->wait_until = 0;
    for (size_t i = 0; i < l->n_rungs; i++) {
        const tt_rung *r = &l->rungs[i];
        if (!tt_class_allows(cls, r->agent->data_class) || (broken != NULL && broken[i]))
            continue;
        int64_t until = tt_rung_blocked(p, r, now);
        if (until == 0) {
            out->rung = r;
            out->index = i;
            return;
        }
        if (out->wait_until == 0 || until < out->wait_until)
            out->wait_until = until;
    }
}

void tt_block_from_limit(const tt_event *e, const tt_rung *r, int64_t now,
                         int64_t cooldown_unknown, tt_block *out) {
    memset(out, 0, sizeof *out);
    tt_copy(out->pool, sizeof out->pool, r->agent->pool);
    tt_copy(out->window, sizeof out->window, e->window != NULL ? e->window : "unknown");
    if (e->model_scope != NULL)
        tt_copy(out->model, sizeof out->model, r->model);
    int64_t until = e->resets_at;
    if (until <= now)
        until = tt_parse_reset(e->text, now);
    if (until <= now)
        until = now + cooldown_unknown;
    out->until = until;
}
