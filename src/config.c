/* config.c: parse and validate the tagteam TOML configuration.
 *
 * All strings are copied into the config arena, so the TOML result is freed
 * before tt_config_parse() returns. Each problem adds one line to err, and
 * the parse continues, so the user sees all problems at once.
 */
#include "tagteam/config.h"

#include "tomlc17.h"

#include <errno.h>
#include <limits.h>
#include <regex.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct parser {
    tt_config *cfg;
    tt_str *err;
    const char *home;
    int problems;
    int oom;
} parser;

__attribute__((format(printf, 2, 3)))
static void problem(parser *p, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (tt_str_vappendf(p->err, fmt, ap) != TT_OK)
        p->oom = 1;
    va_end(ap);
    if (tt_str_appendz(p->err, "\n") != TT_OK)
        p->oom = 1;
    p->problems++;
}

static const char *copy(parser *p, const char *s) {
    char *d = tt_arena_strdup(&p->cfg->arena, s);
    if (d == NULL)
        p->oom = 1;
    return d;
}

/* Copy a string and replace a leading "~/" with the home directory. */
static const char *copy_path(parser *p, const char *s) {
    if (p->home == NULL || strncmp(s, "~/", 2) != 0)
        return copy(p, s);
    size_t hl = strlen(p->home), sl = strlen(s + 1);
    char *d = tt_arena_alloc(&p->cfg->arena, hl + sl + 1);
    if (d == NULL) {
        p->oom = 1;
        return NULL;
    }
    memcpy(d, p->home, hl);
    memcpy(d + hl, s + 1, sl + 1);
    return d;
}

/* Read an optional string. Returns 1 if the key is present and valid. */
static int opt_str(parser *p, toml_datum_t tab, const char *key,
                   const char *ctx, const char **out) {
    toml_datum_t d = toml_get(tab, key);
    if (d.type == TOML_UNKNOWN)
        return 0;
    if (d.type != TOML_STRING) {
        problem(p, "%s.%s: must be a string", ctx, key);
        return 0;
    }
    *out = copy(p, d.u.s);
    return 1;
}

static void opt_bool(parser *p, toml_datum_t tab, const char *key,
                     const char *ctx, bool *out) {
    toml_datum_t d = toml_get(tab, key);
    if (d.type == TOML_UNKNOWN)
        return;
    if (d.type != TOML_BOOLEAN) {
        problem(p, "%s.%s: must be true or false", ctx, key);
        return;
    }
    *out = d.u.boolean;
}

static void opt_duration(parser *p, toml_datum_t tab, const char *key,
                         const char *ctx, int64_t *out) {
    const char *s = NULL;
    if (!opt_str(p, tab, key, ctx, &s) || s == NULL)
        return;
    if (tt_parse_duration(s, out) != TT_OK)
        problem(p, "%s.%s: \"%s\" is not a duration such as \"30s\", \"60m\" or \"5h\"",
                ctx, key, s);
}

static int parse_class(const char *s, tt_data_class *out) {
    if (strcmp(s, "W") == 0) {
        *out = TT_CLASS_W;
        return 1;
    }
    if (strcmp(s, "C") == 0) {
        *out = TT_CLASS_C;
        return 1;
    }
    return 0;
}

static void parse_task(parser *p, toml_datum_t top) {
    toml_datum_t task = toml_get(top, "task");
    if (task.type == TOML_UNKNOWN)
        return;
    if (task.type != TOML_TABLE) {
        problem(p, "task: must be a table");
        return;
    }
    tt_config *c = p->cfg;
    const char *s = NULL;
    if (opt_str(p, task, "worktree_dir", "task", &s))
        c->worktree_dir = s;
    if (opt_str(p, task, "branch", "task", &s))
        c->branch = s;
    if (opt_str(p, task, "ladder", "task", &s))
        c->ladder = s;
    if (opt_str(p, task, "data_class", "task", &s) && s != NULL &&
        !parse_class(s, &c->data_class))
        problem(p, "task.data_class: must be \"W\" or \"C\"");
    opt_bool(p, task, "handoff_commit", "task", &c->handoff_commit);
    opt_bool(p, task, "auto_trust", "task", &c->auto_trust);
    toml_datum_t mh = toml_get(task, "max_handoffs");
    if (mh.type != TOML_UNKNOWN) {
        if (mh.type != TOML_INT64 || mh.u.int64 < 1 || mh.u.int64 > 1000)
            problem(p, "task.max_handoffs: must be an integer from 1 to 1000");
        else
            c->max_handoffs = (int)mh.u.int64;
    }
}

static void parse_tmux_and_cooldown(parser *p, toml_datum_t top) {
    toml_datum_t tmux = toml_get(top, "tmux");
    if (tmux.type == TOML_TABLE) {
        const char *s = NULL;
        if (opt_str(p, tmux, "socket", "tmux", &s))
            p->cfg->tmux_socket = s;
    } else if (tmux.type != TOML_UNKNOWN) {
        problem(p, "tmux: must be a table");
    }
    toml_datum_t cd = toml_get(top, "cooldown");
    if (cd.type == TOML_TABLE) {
        opt_duration(p, cd, "unknown", "cooldown", &p->cfg->cooldown_unknown);
        opt_duration(p, cd, "transient", "cooldown", &p->cfg->cooldown_transient);
    } else if (cd.type != TOML_UNKNOWN) {
        problem(p, "cooldown: must be a table");
    }
}

static int adapter_kind(const char *s, tt_adapter_kind *out) {
    if (strcmp(s, "claude") == 0)
        *out = TT_ADAPTER_CLAUDE;
    else if (strcmp(s, "codex") == 0)
        *out = TT_ADAPTER_CODEX;
    else if (strcmp(s, "agy") == 0)
        *out = TT_ADAPTER_AGY;
    else
        return 0;
    return 1;
}

static const char *req_str(parser *p, toml_datum_t tab, const char *key,
                           const char *ctx) {
    toml_datum_t d = toml_get(tab, key);
    if (d.type == TOML_UNKNOWN) {
        problem(p, "%s: missing \"%s\"", ctx, key);
        return NULL;
    }
    if (d.type != TOML_STRING || d.u.str.len == 0) {
        problem(p, "%s.%s: must be a non-empty string", ctx, key);
        return NULL;
    }
    return d.u.s;
}

static void parse_agent(parser *p, const char *name, toml_datum_t tab,
                        tt_agent_cfg *a) {
    char ctx[160];
    snprintf(ctx, sizeof ctx, "agents.%s", name);
    a->name = copy(p, name);
    if (tab.type != TOML_TABLE) {
        problem(p, "%s: must be a table", ctx);
        return;
    }
    const char *s = req_str(p, tab, "adapter", ctx);
    if (s != NULL && !adapter_kind(s, &a->adapter))
        problem(p, "%s: unknown adapter \"%s\" (use claude, codex or agy)", ctx, s);
    if ((s = req_str(p, tab, "bin", ctx)) != NULL)
        a->bin = copy_path(p, s);
    if ((s = req_str(p, tab, "pool", ctx)) != NULL)
        a->pool = copy(p, s);
    if ((s = req_str(p, tab, "vendor", ctx)) != NULL)
        a->vendor = copy(p, s);
    if ((s = req_str(p, tab, "data_class", ctx)) != NULL && !parse_class(s, &a->data_class))
        problem(p, "%s: data_class must be \"W\" or \"C\"", ctx);

    toml_datum_t env = toml_get(tab, "env");
    if (env.type == TOML_TABLE) {
        size_t n = (size_t)env.u.tab.size;
        a->env = tt_arena_calloc(&p->cfg->arena, n > 0 ? n : 1, sizeof *a->env);
        if (a->env == NULL) {
            p->oom = 1;
            return;
        }
        for (size_t i = 0; i < n; i++) {
            toml_datum_t v = env.u.tab.value[i];
            if (v.type != TOML_STRING) {
                problem(p, "%s.env.%s: must be a string", ctx, env.u.tab.key[i]);
                continue;
            }
            a->env[a->n_env].key = copy(p, env.u.tab.key[i]);
            a->env[a->n_env].value = copy_path(p, v.u.s);
            a->n_env++;
        }
    } else if (env.type != TOML_UNKNOWN) {
        problem(p, "%s.env: must be a table of strings", ctx);
    }

    toml_datum_t args = toml_get(tab, "args");
    if (args.type == TOML_ARRAY) {
        size_t n = (size_t)args.u.arr.size;
        a->args = tt_arena_calloc(&p->cfg->arena, n > 0 ? n : 1, sizeof *a->args);
        if (a->args == NULL) {
            p->oom = 1;
            return;
        }
        for (size_t i = 0; i < n; i++) {
            toml_datum_t v = args.u.arr.elem[i];
            if (v.type != TOML_STRING) {
                problem(p, "%s.args[%zu]: must be a string", ctx, i);
                continue;
            }
            a->args[a->n_args++] = copy(p, v.u.s);
        }
    } else if (args.type != TOML_UNKNOWN) {
        problem(p, "%s.args: must be an array of strings", ctx);
    }
}

static void parse_agents(parser *p, toml_datum_t top) {
    toml_datum_t agents = toml_get(top, "agents");
    if (agents.type == TOML_UNKNOWN) {
        problem(p, "agents: no agent is defined");
        return;
    }
    if (agents.type != TOML_TABLE) {
        problem(p, "agents: must be a table");
        return;
    }
    size_t n = (size_t)agents.u.tab.size;
    tt_config *c = p->cfg;
    c->agents = tt_arena_calloc(&c->arena, n > 0 ? n : 1, sizeof *c->agents);
    if (c->agents == NULL) {
        p->oom = 1;
        return;
    }
    for (size_t i = 0; i < n; i++)
        parse_agent(p, agents.u.tab.key[i], agents.u.tab.value[i], &c->agents[i]);
    c->n_agents = n;
}

static void check_vendor_rule(parser *p, const tt_ladder *l) {
    for (size_t i = 0; i < l->n_rungs; i++) {
        const tt_agent_cfg *a = l->rungs[i].agent;
        if (a == NULL || a->vendor == NULL || a->pool == NULL)
            continue;
        for (size_t j = 0; j < i; j++) {
            const tt_agent_cfg *b = l->rungs[j].agent;
            if (b == NULL || b->vendor == NULL || b->pool == NULL)
                continue;
            if (strcmp(a->vendor, b->vendor) == 0 && strcmp(a->pool, b->pool) != 0) {
                problem(p, "ladders.%s: two accounts of vendor \"%s\" (pools \"%s\" and \"%s\"); "
                        "use one account for each vendor",
                        l->name, a->vendor, b->pool, a->pool);
                return;
            }
        }
    }
}

static void parse_ladder(parser *p, const char *name, toml_datum_t arr, tt_ladder *l) {
    l->name = copy(p, name);
    if (arr.type != TOML_ARRAY) {
        problem(p, "ladders.%s: must be an array of \"<agent>:<model>\" strings", name);
        return;
    }
    size_t n = (size_t)arr.u.arr.size;
    l->rungs = tt_arena_calloc(&p->cfg->arena, n > 0 ? n : 1, sizeof *l->rungs);
    if (l->rungs == NULL) {
        p->oom = 1;
        return;
    }
    if (n == 0)
        problem(p, "ladders.%s: has no rungs", name);
    for (size_t i = 0; i < n; i++) {
        toml_datum_t v = arr.u.arr.elem[i];
        const char *colon = v.type == TOML_STRING ? strchr(v.u.s, ':') : NULL;
        if (colon == NULL || colon == v.u.s || colon[1] == '\0') {
            problem(p, "ladders.%s[%zu]: a rung is \"<agent>:<model>\"", name, i);
            continue;
        }
        char agent[128];
        size_t alen = (size_t)(colon - v.u.s);
        if (alen >= sizeof agent) {
            problem(p, "ladders.%s[%zu]: agent name is too long", name, i);
            continue;
        }
        memcpy(agent, v.u.s, alen);
        agent[alen] = '\0';
        const tt_agent_cfg *a = tt_config_agent(p->cfg, agent);
        if (a == NULL) {
            problem(p, "ladders.%s[%zu]: unknown agent \"%s\"", name, i, agent);
            continue;
        }
        l->rungs[l->n_rungs].agent = a;
        l->rungs[l->n_rungs].model = copy(p, colon + 1);
        l->n_rungs++;
    }
    check_vendor_rule(p, l);
}

static void parse_ladders(parser *p, toml_datum_t top) {
    toml_datum_t ladders = toml_get(top, "ladders");
    if (ladders.type == TOML_UNKNOWN) {
        problem(p, "ladders: no ladder is defined");
        return;
    }
    if (ladders.type != TOML_TABLE) {
        problem(p, "ladders: must be a table");
        return;
    }
    size_t n = (size_t)ladders.u.tab.size;
    tt_config *c = p->cfg;
    c->ladders = tt_arena_calloc(&c->arena, n > 0 ? n : 1, sizeof *c->ladders);
    if (c->ladders == NULL) {
        p->oom = 1;
        return;
    }
    for (size_t i = 0; i < n; i++)
        parse_ladder(p, ladders.u.tab.key[i], ladders.u.tab.value[i], &c->ladders[i]);
    c->n_ladders = n;
    if (c->ladder != NULL && tt_config_ladder(c, c->ladder) == NULL)
        problem(p, "task.ladder: no ladder \"%s\"", c->ladder);
}

static void parse_redact(parser *p, toml_datum_t top) {
    toml_datum_t r = toml_get(top, "redact");
    if (r.type == TOML_UNKNOWN)
        return;
    toml_datum_t pats = r.type == TOML_TABLE ? toml_get(r, "patterns") : r;
    if (pats.type == TOML_UNKNOWN)
        return;
    if (pats.type != TOML_ARRAY) {
        problem(p, "redact.patterns: must be an array of strings");
        return;
    }
    size_t n = (size_t)pats.u.arr.size;
    tt_config *c = p->cfg;
    c->redact = tt_arena_calloc(&c->arena, n > 0 ? n : 1, sizeof *c->redact);
    if (c->redact == NULL) {
        p->oom = 1;
        return;
    }
    tt_str why;
    tt_str_init(&why);
    for (size_t i = 0; i < n; i++) {
        toml_datum_t v = pats.u.arr.elem[i];
        if (v.type != TOML_STRING) {
            problem(p, "redact.patterns[%zu]: must be a string", i);
            continue;
        }
        tt_str_clear(&why);
        if (tt_pattern_check(v.u.s, &why) != TT_OK) {
            problem(p, "redact.patterns[%zu]: %s", i, tt_str_cstr(&why));
            continue;
        }
        c->redact[c->n_redact++] = copy(p, v.u.s);
    }
    tt_str_free(&why);
}

int tt_config_parse(tt_config *cfg, const char *src, size_t len,
                    const char *name, const char *home, tt_str *err) {
    memset(cfg, 0, sizeof *cfg);
    parser p = {cfg, err, home, 0, 0};
    cfg->worktree_dir = "../{repo}.tagteam/{task}";
    cfg->branch = "tagteam/{task}";
    cfg->ladder = "default";
    cfg->data_class = TT_CLASS_W;
    cfg->handoff_commit = true;
    cfg->auto_trust = false;
    cfg->max_handoffs = 20;
    cfg->tmux_socket = "";
    cfg->cooldown_unknown = 3600;
    cfg->cooldown_transient = 300;

    if (len > INT_MAX) {
        problem(&p, "%s: the file is too large", name);
        return TT_ECONFIG;
    }
    toml_result_t r = toml_parse(src, (int)len);
    if (!r.ok) {
        problem(&p, "%s: %s", name, r.errmsg);
        toml_free(r);
        return TT_ECONFIG;
    }
    parse_task(&p, r.toptab);
    parse_tmux_and_cooldown(&p, r.toptab);
    parse_agents(&p, r.toptab);
    parse_ladders(&p, r.toptab);
    parse_redact(&p, r.toptab);
    toml_free(r);
    if (p.oom)
        return TT_ENOMEM;
    return p.problems == 0 ? TT_OK : TT_ECONFIG;
}

int tt_config_load(tt_config *cfg, const char *path, const char *home,
                   tt_str *err) {
    memset(cfg, 0, sizeof *cfg);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        tt_str_appendf(err, "%s: cannot open: %s\n", path, strerror(errno));
        return errno == ENOENT ? TT_ENOENT : TT_EIO;
    }
    tt_str buf;
    tt_str_init(&buf);
    char chunk[8192];
    size_t n;
    int rc = TT_OK;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
        if ((rc = tt_str_append(&buf, chunk, n)) != TT_OK)
            break;
        if (buf.len > (1u << 20)) {
            tt_str_appendf(err, "%s: the file is larger than 1 MiB\n", path);
            rc = TT_ETOOBIG;
            break;
        }
    }
    if (rc == TT_OK && ferror(f)) {
        tt_str_appendf(err, "%s: read error\n", path);
        rc = TT_EIO;
    }
    fclose(f);
    if (rc == TT_OK)
        rc = tt_config_parse(cfg, tt_str_cstr(&buf), buf.len, path, home, err);
    tt_str_free(&buf);
    return rc;
}

void tt_config_free(tt_config *cfg) {
    tt_arena_free(&cfg->arena);
    memset(cfg, 0, sizeof *cfg);
}

int tt_config_default_path(tt_str *out) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg != NULL && xdg[0] == '/')
        return tt_str_appendf(out, "%s/tagteam/config.toml", xdg);
    const char *home = getenv("HOME");
    if (home == NULL || home[0] != '/')
        return TT_ENOENT;
    return tt_str_appendf(out, "%s/.config/tagteam/config.toml", home);
}

const tt_agent_cfg *tt_config_agent(const tt_config *cfg, const char *name) {
    for (size_t i = 0; i < cfg->n_agents; i++)
        if (cfg->agents[i].name != NULL && strcmp(cfg->agents[i].name, name) == 0)
            return &cfg->agents[i];
    return NULL;
}

const tt_ladder *tt_config_ladder(const tt_config *cfg, const char *name) {
    for (size_t i = 0; i < cfg->n_ladders; i++)
        if (cfg->ladders[i].name != NULL && strcmp(cfg->ladders[i].name, name) == 0)
            return &cfg->ladders[i];
    return NULL;
}

bool tt_class_allows(tt_data_class task_class, tt_data_class agent_class) {
    return task_class == TT_CLASS_C || agent_class == TT_CLASS_W;
}

int tt_parse_duration(const char *s, int64_t *out_seconds) {
    if (s == NULL || *s == '\0')
        return TT_EPARSE;
    int64_t total = 0;
    while (*s != '\0') {
        if (*s < '0' || *s > '9')
            return TT_EPARSE;
        int64_t n = 0;
        while (*s >= '0' && *s <= '9') {
            if (n > (INT64_MAX - 9) / 10)
                return TT_EPARSE;
            n = n * 10 + (*s - '0');
            s++;
        }
        int64_t unit;
        switch (*s) {
        case 's': unit = 1; break;
        case 'm': unit = 60; break;
        case 'h': unit = 3600; break;
        case 'd': unit = 86400; break;
        default: return TT_EPARSE;
        }
        s++;
        if (n > (INT64_MAX - total) / unit)
            return TT_EPARSE;
        total += n * unit;
    }
    *out_seconds = total;
    return TT_OK;
}

int tt_pattern_check(const char *pattern, tt_str *err) {
    static const char NOT_PORTABLE[] = "bBdDsSwW<>";
    for (const char *c = pattern; *c != '\0'; c++) {
        if (c[0] == '\\' && c[1] != '\0' && strchr(NOT_PORTABLE, c[1]) != NULL) {
            tt_str_appendf(err, "\"\\%c\" is not portable POSIX ERE; use a class such as [[:digit:]] or [[:space:]]",
                           c[1]);
            return TT_EINVAL;
        }
        if (c[0] == '\\' && c[1] != '\0')
            c++;
        else if (c[0] == '(' && c[1] == '?') {
            tt_str_appendz(err, "\"(?\" is not POSIX ERE; tagteam matches without case by default");
            return TT_EINVAL;
        }
    }
    regex_t re;
    int rc = regcomp(&re, pattern, REG_EXTENDED | REG_NOSUB);
    if (rc != 0) {
        char msg[200];
        regerror(rc, &re, msg, sizeof msg);
        tt_str_appendf(err, "does not compile: %s", msg);
        return TT_EINVAL;
    }
    regfree(&re);
    return TT_OK;
}

const char *tt_adapter_name(tt_adapter_kind kind) {
    switch (kind) {
    case TT_ADAPTER_CLAUDE: return "claude";
    case TT_ADAPTER_CODEX: return "codex";
    case TT_ADAPTER_AGY: return "agy";
    }
    return "unknown";
}
