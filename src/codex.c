/* codex.c: the Codex app-server adapter (JSON-RPC, no "jsonrpc" field).
 *
 * Requests of tagteam: initialize, thread/start or thread/resume,
 * turn/start. Requests of Codex (approvals) have a "method" and an "id";
 * answers to them use the same id. A line with an "id" and no "method" is
 * an answer to a request of tagteam. */
#include "tagteam/codex.h"

#include "tagteam/cli.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct out {
    tt_codex *c;
    tt_event *ev;
    size_t max, n;
} out;

static char *dup_or_null(const char *s) {
    if (s == NULL)
        return NULL;
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d != NULL)
        memcpy(d, s, n);
    return d;
}

void tt_codex_init(tt_codex *c, const tt_launch *l) {
    memset(c, 0, sizeof *c);
    c->next_id = 1;
    c->cwd = dup_or_null(l->cwd);
    c->model = l->model != NULL && strcmp(l->model, "default") != 0 ? dup_or_null(l->model) : NULL;
    c->resume_id = dup_or_null(l->resume_id);
    c->approve = l->approve;
}

void tt_codex_free(tt_codex *c) {
    tt_arena_free(&c->arena);
    free(c->pending_prompt);
    free(c->cwd);
    free(c->model);
    free(c->resume_id);
    for (size_t i = 0; i < c->n_changes; i++) {
        free(c->changes[i].item_id);
        free(c->changes[i].paths_json);
    }
    memset(c, 0, sizeof *c);
}

int tt_codex_command(const tt_launch *l, tt_arena *arena, const char ***argv_out,
                     const char ***envp_out) {
    const tt_agent_cfg *a = l->agent;
    const char **argv = tt_arena_calloc(arena, a->n_args + 3, sizeof *argv);
    if (argv == NULL)
        return TT_ENOMEM;
    size_t n = 0;
    argv[n++] = a->bin;
    for (size_t i = 0; i < a->n_args; i++)
        argv[n++] = a->args[i];
    argv[n++] = "app-server";
    argv[n] = NULL;
    *argv_out = argv;
    return tt_agent_env(l, arena, envp_out);
}

static int emit(tt_str *o, cJSON *msg) {
    if (msg == NULL)
        return TT_ENOMEM;
    char *p = cJSON_PrintUnformatted(msg);
    cJSON_Delete(msg);
    if (p == NULL)
        return TT_ENOMEM;
    int rc = tt_str_appendz(o, p);
    if (rc == TT_OK)
        rc = tt_str_appendz(o, "\n");
    cJSON_free(p);
    return rc;
}

static int request(tt_codex *c, tt_str *o, const char *method, cJSON *params, int *id_out) {
    cJSON *m = cJSON_CreateObject();
    int id = c->next_id++;
    cJSON_AddNumberToObject(m, "id", id);
    cJSON_AddStringToObject(m, "method", method);
    cJSON_AddItemToObject(m, "params", params != NULL ? params : cJSON_CreateObject());
    if (id_out != NULL)
        *id_out = id;
    return emit(o, m);
}

int tt_codex_start(tt_codex *c, const char *prompt, tt_str *o) {
    free(c->pending_prompt);
    c->pending_prompt = dup_or_null(prompt);
    cJSON *p = cJSON_CreateObject();
    cJSON *ci = cJSON_AddObjectToObject(p, "clientInfo");
    cJSON_AddStringToObject(ci, "name", "tagteam");
    cJSON_AddStringToObject(ci, "version", TT_VERSION);
    return request(c, o, "initialize", p, &c->init_id);
}

static void add_policy(const tt_codex *c, cJSON *p) {
    const char *sandbox = "workspace-write", *policy = "on-request";
    if (c->approve == TT_APPROVE_NONE)
        sandbox = "read-only";
    else if (c->approve == TT_APPROVE_ALL) {
        sandbox = "danger-full-access";
        policy = "never";
    }
    cJSON_AddStringToObject(p, "approvalPolicy", policy);
    cJSON_AddStringToObject(p, "sandbox", sandbox);
}

static int start_thread(tt_codex *c, tt_str *o) {
    cJSON *note = cJSON_CreateObject();
    cJSON_AddStringToObject(note, "method", "initialized");
    int rc = emit(o, note);
    if (rc != TT_OK)
        return rc;
    cJSON *p = cJSON_CreateObject();
    if (c->resume_id != NULL)
        cJSON_AddStringToObject(p, "threadId", c->resume_id);
    if (c->cwd != NULL)
        cJSON_AddStringToObject(p, "cwd", c->cwd);
    if (c->model != NULL)
        cJSON_AddStringToObject(p, "model", c->model);
    add_policy(c, p);
    return request(c, o, c->resume_id != NULL ? "thread/resume" : "thread/start", p,
                   &c->thread_req_id);
}

static int start_turn(tt_codex *c, const char *text, tt_str *o) {
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "threadId", c->thread_id);
    cJSON *input = cJSON_AddArrayToObject(p, "input");
    cJSON *t = cJSON_CreateObject();
    cJSON_AddStringToObject(t, "type", "text");
    cJSON_AddStringToObject(t, "text", text);
    cJSON_AddItemToArray(input, t);
    return request(c, o, "turn/start", p, &c->turn_req_id);
}

int tt_codex_send_user(tt_codex *c, const char *text, tt_str *o) {
    if (c->thread_id[0] == '\0') {
        free(c->pending_prompt);
        c->pending_prompt = dup_or_null(text);
        return TT_OK;
    }
    return start_turn(c, text, o);
}

int tt_codex_answer(tt_codex *c, const tt_event *approval, bool allow, tt_str *o) {
    (void)c;
    cJSON *id = approval->id != NULL ? cJSON_Parse(approval->id) : NULL;
    if (id == NULL)
        return TT_EPARSE;
    cJSON *m = cJSON_CreateObject();
    cJSON_AddItemToObject(m, "id", id);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(m, "result"), "decision",
                            allow ? "accept" : "decline");
    return emit(o, m);
}

/* --- decoding --- */

static const cJSON *obj(const cJSON *o, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static const char *str(const cJSON *o, const char *key) {
    return cJSON_GetStringValue(obj(o, key));
}

static bool is(const char *a, const char *b) {
    return a != NULL && strcmp(a, b) == 0;
}

static const char *keep(out *o, const char *s) {
    return s != NULL ? tt_arena_strdup(&o->c->arena, s) : NULL;
}

static const char *keep_json(out *o, const cJSON *node) {
    char *p = node != NULL ? cJSON_PrintUnformatted(node) : NULL;
    if (p == NULL)
        return NULL;
    const char *k = keep(o, p);
    cJSON_free(p);
    return k;
}

static tt_event *push(out *o, tt_event_kind kind) {
    if (o->n >= o->max)
        return NULL;
    tt_event *e = &o->ev[o->n++];
    memset(e, 0, sizeof *e);
    e->kind = kind;
    e->utilization = -1;
    return e;
}

/* The name of the error kind: a string, or the key of a one-key object. */
static const char *error_kind(const cJSON *info) {
    if (cJSON_IsString(info))
        return info->valuestring;
    if (cJSON_IsObject(info) && info->child != NULL)
        return info->child->string;
    return NULL;
}

static void classify(out *o, const cJSON *error) {
    const char *kind = error_kind(obj(error, "codexErrorInfo"));
    const char *text = str(error, "message");
    static const char *const transient[] = {
        "serverOverloaded", "rateLimitExceeded", "internalServerError", "httpConnectionFailed",
        "responseStreamConnectionFailed", "responseStreamDisconnected",
        "responseTooManyFailedAttempts", "flexUnavailable", "policyCapacityUnavailable",
    };
    tt_event_kind k = TT_EV_ERROR;
    if (is(kind, "usageLimitExceeded"))
        k = TT_EV_LIMIT;
    else if (is(kind, "unauthorized"))
        k = TT_EV_AUTH;
    for (size_t i = 0; kind != NULL && i < sizeof transient / sizeof transient[0]; i++)
        if (strcmp(kind, transient[i]) == 0)
            k = TT_EV_TRANSIENT;
    tt_event *e = push(o, k);
    if (e != NULL)
        e->text = keep(o, text != NULL ? text : kind);
}

static const char *window_name(out *o, const cJSON *w) {
    const cJSON *mins = obj(w, "windowDurationMins");
    if (!cJSON_IsNumber(mins))
        return NULL;
    int m = (int)mins->valuedouble;
    if (m == 300)
        return "five_hour";
    if (m == 10080)
        return "seven_day";
    char buf[32];
    snprintf(buf, sizeof buf, "window_%dm", m);
    return keep(o, buf);
}

static void decode_rate_limits(out *o, const cJSON *limits) {
    bool reached = obj(limits, "rateLimitReachedType") != NULL &&
                   !cJSON_IsNull(obj(limits, "rateLimitReachedType"));
    const char *names[] = {"primary", "secondary"};
    const char *limit_window = NULL;
    int64_t limit_reset = 0;
    int best = -1;
    for (size_t i = 0; i < 2; i++) {
        const cJSON *w = obj(limits, names[i]);
        if (!cJSON_IsObject(w))
            continue;
        tt_event *e = push(o, TT_EV_POOL);
        if (e == NULL)
            return;
        e->window = window_name(o, w);
        const cJSON *used = obj(w, "usedPercent"), *reset = obj(w, "resetsAt");
        if (cJSON_IsNumber(used))
            e->utilization = used->valuedouble / 100.0;
        if (cJSON_IsNumber(reset))
            e->resets_at = (int64_t)reset->valuedouble;
        int u = cJSON_IsNumber(used) ? (int)used->valuedouble : 0;
        if (u > best) {
            best = u;
            limit_window = e->window;
            limit_reset = e->resets_at;
        }
    }
    if (reached) {
        tt_event *e = push(o, TT_EV_LIMIT);
        if (e != NULL) {
            e->text = keep(o, str(limits, "rateLimitReachedType"));
            e->window = limit_window;
            e->resets_at = limit_reset;
        }
    }
}

static const char *change_paths(out *o, const cJSON *item) {
    cJSON *j = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(j, "file_paths");
    const cJSON *ch;
    cJSON_ArrayForEach(ch, obj(item, "changes")) {
        const char *p = str(ch, "path");
        if (p != NULL)
            cJSON_AddItemToArray(arr, cJSON_CreateString(p));
    }
    const char *k = keep_json(o, j);
    cJSON_Delete(j);
    return k;
}

static void remember_change(tt_codex *c, const char *item_id, const char *paths) {
    if (item_id == NULL || paths == NULL || c->n_changes >= sizeof c->changes / sizeof c->changes[0])
        return;
    c->changes[c->n_changes].item_id = dup_or_null(item_id);
    c->changes[c->n_changes].paths_json = dup_or_null(paths);
    c->n_changes++;
}

static const char *find_change(const tt_codex *c, const char *item_id) {
    for (size_t i = 0; item_id != NULL && i < c->n_changes; i++)
        if (strcmp(c->changes[i].item_id, item_id) == 0)
            return c->changes[i].paths_json;
    return "{\"file_paths\":[]}";
}

static void decode_item(out *o, const cJSON *item, bool started) {
    const char *type = str(item, "type");
    const char *id = str(item, "id");
    if (is(type, "agentMessage")) {
        if (!started) {
            tt_event *e = push(o, TT_EV_MESSAGE);
            if (e != NULL)
                e->text = keep(o, str(item, "text"));
        }
        return;
    }
    if (!is(type, "commandExecution") && !is(type, "fileChange"))
        return;
    if (started) {
        tt_event *e = push(o, TT_EV_TOOL_START);
        if (e == NULL)
            return;
        e->id = keep(o, id);
        e->tool = keep(o, type);
        if (is(type, "fileChange")) {
            e->detail = change_paths(o, item);
            remember_change(o->c, id, e->detail);
        } else {
            cJSON *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "command", str(item, "command") != NULL ? str(item, "command") : "");
            e->detail = keep_json(o, d);
            cJSON_Delete(d);
        }
    } else {
        tt_event *e = push(o, TT_EV_TOOL_END);
        if (e != NULL) {
            e->id = keep(o, id);
            const char *status = str(item, "status");
            e->is_error = is(status, "failed") || is(status, "declined");
        }
    }
}

static void decode_server_request(out *o, const cJSON *root, const char *method, tt_str *send) {
    const cJSON *params = obj(root, "params");
    const char *raw_id = keep_json(o, obj(root, "id"));
    if (is(method, "item/commandExecution/requestApproval") ||
        is(method, "item/fileChange/requestApproval")) {
        tt_event *e = push(o, TT_EV_APPROVAL);
        if (e == NULL)
            return;
        e->id = raw_id;
        e->text = keep(o, str(params, "reason"));
        if (is(method, "item/fileChange/requestApproval")) {
            e->tool = "fileChange";
            /* grantRoot asks for writes under a folder for the rest of the
             * session; it goes to the policy, which denies it. */
            cJSON *d = cJSON_Parse(find_change(o->c, str(params, "itemId")));
            const cJSON *grant = obj(params, "grantRoot");
            if (d != NULL && grant != NULL && !cJSON_IsNull(grant))
                cJSON_AddItemToObject(d, "grant_root", cJSON_Duplicate(grant, 1));
            e->detail = d != NULL ? keep_json(o, d) : keep(o, "{\"file_paths\":[]}");
            cJSON_Delete(d);
        } else {
            e->tool = "commandExecution";
            cJSON *d = cJSON_CreateObject();
            const char *cmd = str(params, "command");
            cJSON_AddStringToObject(d, "command", cmd != NULL ? cmd : "");
            e->detail = keep_json(o, d);
            cJSON_Delete(d);
        }
        return;
    }
    /* Codex waits for each answer, so an unknown request gets an error. */
    cJSON *m = cJSON_CreateObject();
    cJSON_AddItemToObject(m, "id", cJSON_Duplicate(obj(root, "id"), 1));
    cJSON *err = cJSON_AddObjectToObject(m, "error");
    cJSON_AddNumberToObject(err, "code", -32601);
    cJSON_AddStringToObject(err, "message", "tagteam does not support this request");
    emit(send, m);
}

static void decode_response(out *o, const cJSON *root, tt_str *send) {
    const cJSON *idn = obj(root, "id");
    if (!cJSON_IsNumber(idn))
        return;
    int id = (int)idn->valuedouble;
    const cJSON *result = obj(root, "result");
    const cJSON *error = obj(root, "error");
    tt_codex *c = o->c;
    bool ours = id == c->init_id || id == c->thread_req_id || id == c->turn_req_id;
    if (error != NULL) {
        if (!ours)
            return;
        tt_event *e = push(o, TT_EV_ERROR);
        if (e != NULL)
            e->text = keep(o, str(error, "message"));
        tt_event *t = push(o, TT_EV_TURN_END);
        if (t != NULL) {
            t->is_error = true;
            t->text = e != NULL ? e->text : NULL;
        }
        return;
    }
    if (id == c->init_id) {
        push(o, TT_EV_READY);
        start_thread(c, send);
    } else if (id == c->thread_req_id) {
        const char *tid = str(obj(result, "thread"), "id");
        tt_copy(c->thread_id, sizeof c->thread_id, tid != NULL ? tid : "");
        tt_event *e = push(o, TT_EV_SESSION);
        if (e != NULL) {
            e->id = keep(o, c->thread_id);
            e->text = keep(o, str(result, "model"));
        }
        if (c->pending_prompt != NULL) {
            start_turn(c, c->pending_prompt, send);
            free(c->pending_prompt);
            c->pending_prompt = NULL;
        }
    }
}

int tt_codex_decode(tt_codex *c, const char *line, tt_event *ev, size_t max, size_t *n,
                    tt_str *send) {
    tt_arena_free(&c->arena);
    *n = 0;
    cJSON *root = cJSON_Parse(line);
    if (root == NULL)
        return TT_EPARSE;
    out o = {c, ev, max, 0};
    const char *method = str(root, "method");
    const cJSON *params = obj(root, "params");
    bool has_id = obj(root, "id") != NULL && !cJSON_IsNull(obj(root, "id"));
    if (method == NULL && has_id) {
        decode_response(&o, root, send);
    } else if (method != NULL && has_id) {
        decode_server_request(&o, root, method, send);
    } else if (is(method, "item/agentMessage/delta")) {
        tt_event *e = push(&o, TT_EV_TEXT_DELTA);
        if (e != NULL)
            e->text = keep(&o, str(params, "delta"));
    } else if (is(method, "item/started") || is(method, "item/completed")) {
        decode_item(&o, obj(params, "item"), is(method, "item/started"));
    } else if (is(method, "account/rateLimits/updated")) {
        decode_rate_limits(&o, obj(params, "rateLimits"));
    } else if (is(method, "error")) {
        if (!cJSON_IsTrue(obj(params, "willRetry")))
            classify(&o, obj(params, "error"));
    } else if (is(method, "turn/completed")) {
        const cJSON *turn = obj(params, "turn");
        const char *status = str(turn, "status");
        const cJSON *error = obj(turn, "error");
        bool failed = !is(status, "completed");
        if (failed && cJSON_IsObject(error))
            classify(&o, error);
        tt_event *e = push(&o, TT_EV_TURN_END);
        if (e != NULL)
            e->is_error = failed;
    }
    cJSON_Delete(root);
    *n = o.n;
    return TT_OK;
}
