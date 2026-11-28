/* claude.c: decode Claude Code stream-json lines into events, and encode the
 * lines that tagteam sends. Messages of subagents (parent_tool_use_id set)
 * are not shown in the main conversation. */
#include "tagteam/claude.h"

#include "cJSON.h"

#include <ctype.h>
#include <string.h>

typedef struct out {
    tt_claude *c;
    tt_event *ev;
    size_t max, n;
} out;

void tt_claude_init(tt_claude *c) {
    c->arena.head = NULL;
}

void tt_claude_free(tt_claude *c) {
    tt_arena_free(&c->arena);
}

static const char *str(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static const cJSON *obj(const cJSON *o, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static bool is(const char *a, const char *b) {
    return a != NULL && strcmp(a, b) == 0;
}

static const char *keep(out *o, const char *s) {
    return s != NULL ? tt_arena_strdup(&o->c->arena, s) : NULL;
}

static const char *keep_json(out *o, const cJSON *node) {
    if (node == NULL)
        return NULL;
    char *p = cJSON_PrintUnformatted(node);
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

static bool top_level(const cJSON *root) {
    const cJSON *p = obj(root, "parent_tool_use_id");
    return p == NULL || cJSON_IsNull(p);
}

/* "You've hit your Fable limit" gives "fable". General windows give NULL. */
static const char *model_scope(out *o, const char *text) {
    static const char *const general[] = {"session", "weekly", "usage", "5-hour", "daily", "monthly"};
    if (text == NULL)
        return NULL;
    const char *p = strstr(text, "hit your ");
    if (p == NULL)
        return NULL;
    p += strlen("hit your ");
    const char *end = strstr(p, " limit");
    if (end == NULL || end == p || end - p > 32)
        return NULL;
    char word[33];
    size_t n = (size_t)(end - p);
    for (size_t i = 0; i < n; i++)
        word[i] = (char)tolower((unsigned char)p[i]);
    word[n] = '\0';
    for (size_t i = 0; i < sizeof general / sizeof general[0]; i++)
        if (strcmp(word, general[i]) == 0)
            return NULL;
    return keep(o, word);
}

static const char *first_text(const cJSON *message) {
    const cJSON *content = obj(message, "content");
    if (cJSON_IsString(content))
        return content->valuestring;
    const cJSON *b;
    cJSON_ArrayForEach(b, content) {
        if (is(str(b, "type"), "text"))
            return str(b, "text");
    }
    return NULL;
}

static void limit_event(out *o, const char *text, const cJSON *quota) {
    tt_event *e = push(o, TT_EV_LIMIT);
    if (e == NULL)
        return;
    e->text = keep(o, text);
    e->model_scope = model_scope(o, text);
    if (quota != NULL) {
        e->window = keep(o, str(quota, "rateLimitType"));
        const cJSON *r = obj(quota, "resetsAt");
        if (cJSON_IsNumber(r))
            e->resets_at = (int64_t)r->valuedouble;
    }
}

static void decode_assistant(out *o, const cJSON *root) {
    if (!top_level(root))
        return;
    const cJSON *message = obj(root, "message");
    const char *error = str(root, "error");
    if (error != NULL) {
        const char *text = first_text(message);
        if (is(error, "rate_limit")) {
            const cJSON *quota = obj(root, "quotaLimits");
            if (quota == NULL)
                quota = obj(obj(root, "apiErrorParams"), "rate_limit_info");
            limit_event(o, text, quota);
            return;
        }
        tt_event_kind kind = TT_EV_ERROR;
        if (is(error, "server_error") || is(error, "overloaded"))
            kind = TT_EV_TRANSIENT;
        else if (is(error, "authentication_failed"))
            kind = TT_EV_AUTH;
        tt_event *e = push(o, kind);
        if (e != NULL)
            e->text = keep(o, text != NULL ? text : error);
        return;
    }
    const cJSON *b;
    cJSON_ArrayForEach(b, obj(message, "content")) {
        const char *type = str(b, "type");
        if (is(type, "text")) {
            const char *text = str(b, "text");
            if (text != NULL && text[0] != '\0') {
                tt_event *e = push(o, TT_EV_MESSAGE);
                if (e != NULL)
                    e->text = keep(o, text);
            }
        } else if (is(type, "tool_use")) {
            tt_event *e = push(o, TT_EV_TOOL_START);
            if (e != NULL) {
                e->id = keep(o, str(b, "id"));
                e->tool = keep(o, str(b, "name"));
                e->detail = keep_json(o, obj(b, "input"));
            }
        }
    }
}

static void decode_user(out *o, const cJSON *root) {
    if (!top_level(root))
        return;
    const cJSON *b;
    cJSON_ArrayForEach(b, obj(obj(root, "message"), "content")) {
        if (!is(str(b, "type"), "tool_result"))
            continue;
        tt_event *e = push(o, TT_EV_TOOL_END);
        if (e != NULL) {
            e->id = keep(o, str(b, "tool_use_id"));
            e->is_error = cJSON_IsTrue(obj(b, "is_error"));
        }
    }
}

static void decode_rate_limit(out *o, const cJSON *root) {
    const cJSON *info = obj(root, "rate_limit_info");
    if (info == NULL)
        return;
    tt_event *e = push(o, TT_EV_POOL);
    if (e == NULL)
        return;
    const char *window = str(info, "rateLimitType");
    e->window = keep(o, window);
    const cJSON *r = obj(info, "resetsAt");
    if (cJSON_IsNumber(r))
        e->resets_at = (int64_t)r->valuedouble;
    const cJSON *u = obj(obj(obj(info, "unifiedWindows"), window != NULL ? window : ""), "utilization");
    if (cJSON_IsNumber(u))
        e->utilization = u->valuedouble;
    if (is(str(info, "status"), "rejected"))
        limit_event(o, "The usage limit was reached.", info);
}

static void decode_result(out *o, const cJSON *root) {
    bool is_error = cJSON_IsTrue(obj(root, "is_error"));
    const char *text = str(root, "result");
    if (is_error) {
        const cJSON *st = obj(root, "api_error_status");
        int status = cJSON_IsNumber(st) ? (int)st->valuedouble : 0;
        if (status == 429) {
            limit_event(o, text, NULL);
        } else {
            tt_event_kind kind = TT_EV_ERROR;
            if (status >= 500)
                kind = TT_EV_TRANSIENT;
            else if (status == 401 || status == 403)
                kind = TT_EV_AUTH;
            tt_event *e = push(o, kind);
            if (e != NULL)
                e->text = keep(o, text);
        }
    }
    tt_event *e = push(o, TT_EV_TURN_END);
    if (e != NULL) {
        e->text = keep(o, text);
        e->is_error = is_error;
    }
}

int tt_claude_decode(tt_claude *c, const char *line, tt_event *ev, size_t max, size_t *n) {
    tt_arena_free(&c->arena);
    *n = 0;
    cJSON *root = cJSON_Parse(line);
    if (root == NULL)
        return TT_EPARSE;
    out o = {c, ev, max, 0};
    const char *type = str(root, "type");
    if (is(type, "control_response")) {
        const cJSON *resp = obj(root, "response");
        if (is(str(resp, "subtype"), "error")) {
            tt_event *e = push(&o, TT_EV_ERROR);
            if (e != NULL)
                e->text = keep(&o, str(resp, "error"));
        } else if (obj(obj(resp, "response"), "commands") != NULL ||
                   obj(obj(resp, "response"), "models") != NULL) {
            push(&o, TT_EV_READY);
        }
    } else if (is(type, "system")) {
        if (is(str(root, "subtype"), "init")) {
            tt_event *e = push(&o, TT_EV_SESSION);
            if (e != NULL) {
                e->id = keep(&o, str(root, "session_id"));
                e->text = keep(&o, str(root, "model"));
            }
        }
    } else if (is(type, "stream_event")) {
        const cJSON *event = obj(root, "event");
        const cJSON *delta = obj(event, "delta");
        if (top_level(root) && is(str(event, "type"), "content_block_delta") &&
            is(str(delta, "type"), "text_delta")) {
            tt_event *e = push(&o, TT_EV_TEXT_DELTA);
            if (e != NULL)
                e->text = keep(&o, str(delta, "text"));
        }
    } else if (is(type, "assistant")) {
        decode_assistant(&o, root);
    } else if (is(type, "user")) {
        decode_user(&o, root);
    } else if (is(type, "control_request")) {
        const cJSON *req = obj(root, "request");
        if (is(str(req, "subtype"), "can_use_tool")) {
            tt_event *e = push(&o, TT_EV_APPROVAL);
            if (e != NULL) {
                e->id = keep(&o, str(root, "request_id"));
                e->tool = keep(&o, str(req, "tool_name"));
                e->detail = keep_json(&o, obj(req, "input"));
                const char *d = str(req, "description");
                e->text = keep(&o, d != NULL ? d : str(req, "display_name"));
            }
        }
    } else if (is(type, "rate_limit_event")) {
        decode_rate_limit(&o, root);
    } else if (is(type, "result")) {
        decode_result(&o, root);
    }
    cJSON_Delete(root);
    *n = o.n;
    return TT_OK;
}

static int emit(tt_str *out_line, cJSON *msg) {
    if (msg == NULL)
        return TT_ENOMEM;
    char *p = cJSON_PrintUnformatted(msg);
    cJSON_Delete(msg);
    if (p == NULL)
        return TT_ENOMEM;
    int rc = tt_str_appendz(out_line, p);
    if (rc == TT_OK)
        rc = tt_str_appendz(out_line, "\n");
    cJSON_free(p);
    return rc;
}

static cJSON *control_request(const char *request_id, const char *subtype) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "control_request");
    cJSON_AddStringToObject(m, "request_id", request_id);
    cJSON *r = cJSON_AddObjectToObject(m, "request");
    cJSON_AddStringToObject(r, "subtype", subtype);
    return m;
}

int tt_claude_encode_init(tt_str *o, const char *request_id) {
    return emit(o, control_request(request_id, "initialize"));
}

int tt_claude_encode_set_model(tt_str *o, const char *request_id, const char *model) {
    cJSON *m = control_request(request_id, "set_model");
    cJSON_AddStringToObject(cJSON_GetObjectItemCaseSensitive(m, "request"), "model", model);
    return emit(o, m);
}

int tt_claude_encode_interrupt(tt_str *o, const char *request_id) {
    return emit(o, control_request(request_id, "interrupt"));
}

int tt_claude_encode_user(tt_str *o, const char *text) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "user");
    cJSON *msg = cJSON_AddObjectToObject(m, "message");
    cJSON_AddStringToObject(msg, "role", "user");
    cJSON_AddStringToObject(msg, "content", text);
    return emit(o, m);
}

static cJSON *control_response(const char *request_id, cJSON **inner) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "control_response");
    cJSON *r = cJSON_AddObjectToObject(m, "response");
    cJSON_AddStringToObject(r, "subtype", "success");
    cJSON_AddStringToObject(r, "request_id", request_id);
    *inner = cJSON_AddObjectToObject(r, "response");
    return m;
}

int tt_claude_encode_allow(tt_str *o, const char *request_id, const char *input_json) {
    cJSON *input = cJSON_Parse(input_json);
    if (input == NULL)
        return TT_EPARSE;
    cJSON *inner;
    cJSON *m = control_response(request_id, &inner);
    cJSON_AddStringToObject(inner, "behavior", "allow");
    cJSON_AddItemToObject(inner, "updatedInput", input);
    return emit(o, m);
}

int tt_claude_encode_deny(tt_str *o, const char *request_id, const char *message) {
    cJSON *inner;
    cJSON *m = control_response(request_id, &inner);
    cJSON_AddStringToObject(inner, "behavior", "deny");
    cJSON_AddStringToObject(inner, "message", message);
    return emit(o, m);
}

extern char **environ;

static const char *const STREAM_FLAGS[] = {
    "-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
    "--include-partial-messages", "--permission-prompt-tool", "stdio",
};

#define TAGTEAM_SETTINGS "{\"autoContinueAtUsageLimit\":false}"

static bool has_arg(const tt_agent_cfg *a, const char *flag) {
    for (size_t i = 0; i < a->n_args; i++)
        if (strcmp(a->args[i], flag) == 0 || (strncmp(a->args[i], flag, strlen(flag)) == 0 &&
                                              a->args[i][strlen(flag)] == '='))
            return true;
    return false;
}

static const char *env_entry(tt_arena *arena, const char *key, const char *value) {
    size_t kl = strlen(key), vl = strlen(value);
    char *e = tt_arena_alloc(arena, kl + vl + 2);
    if (e == NULL)
        return NULL;
    memcpy(e, key, kl);
    e[kl] = '=';
    memcpy(e + kl + 1, value, vl + 1);
    return e;
}

/* True if the environ entry e sets one of the names in the agent env. */
static bool overridden(const char *e, const tt_agent_cfg *a) {
    for (size_t i = 0; i < a->n_env; i++) {
        size_t n = strlen(a->env[i].key);
        if (strncmp(e, a->env[i].key, n) == 0 && e[n] == '=')
            return true;
    }
    return strncmp(e, "TAGTEAM_RUN_ID=", 15) == 0;
}

int tt_claude_command(const tt_claude_launch *l, tt_arena *arena, const char ***argv_out,
                      const char ***envp_out) {
    const tt_agent_cfg *a = l->agent;
    size_t cap = 1 + a->n_args + sizeof STREAM_FLAGS / sizeof STREAM_FLAGS[0] + 8;
    const char **argv = tt_arena_calloc(arena, cap, sizeof *argv);
    if (argv == NULL)
        return TT_ENOMEM;
    size_t n = 0;
    argv[n++] = a->bin;
    for (size_t i = 0; i < a->n_args; i++)
        argv[n++] = a->args[i];
    for (size_t i = 0; i < sizeof STREAM_FLAGS / sizeof STREAM_FLAGS[0]; i++)
        argv[n++] = STREAM_FLAGS[i];
    if (l->model != NULL && strcmp(l->model, "default") != 0) {
        argv[n++] = "--model";
        argv[n++] = l->model;
    }
    if (l->resume_id != NULL) {
        argv[n++] = "--resume";
        argv[n++] = l->resume_id;
    } else if (l->session_id != NULL) {
        argv[n++] = "--session-id";
        argv[n++] = l->session_id;
    }
    /* Two --settings flags conflict, so a profile with its own keeps it. */
    if (!has_arg(a, "--settings")) {
        argv[n++] = "--settings";
        argv[n++] = TAGTEAM_SETTINGS;
    }
    argv[n] = NULL;

    size_t count = 0;
    while (environ[count] != NULL)
        count++;
    const char **envp = tt_arena_calloc(arena, count + a->n_env + 2, sizeof *envp);
    if (envp == NULL)
        return TT_ENOMEM;
    size_t m = 0;
    for (size_t i = 0; i < count; i++)
        if (!overridden(environ[i], a))
            envp[m++] = environ[i];
    for (size_t i = 0; i < a->n_env; i++)
        if ((envp[m] = env_entry(arena, a->env[i].key, a->env[i].value)) != NULL)
            m++;
    if (l->run_id != NULL && (envp[m] = env_entry(arena, "TAGTEAM_RUN_ID", l->run_id)) != NULL)
        m++;
    envp[m] = NULL;
    *argv_out = argv;
    *envp_out = envp;
    return TT_OK;
}
