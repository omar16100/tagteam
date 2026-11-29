/* agent.c: names of the adapter events (for logs and tests). */
#include "tagteam/agent.h"

#include <string.h>

const char *tt_event_name(tt_event_kind kind) {
    switch (kind) {
    case TT_EV_READY: return "ready";
    case TT_EV_SESSION: return "session";
    case TT_EV_TEXT_DELTA: return "text_delta";
    case TT_EV_MESSAGE: return "message";
    case TT_EV_TOOL_START: return "tool_start";
    case TT_EV_TOOL_END: return "tool_end";
    case TT_EV_APPROVAL: return "approval";
    case TT_EV_POOL: return "pool";
    case TT_EV_LIMIT: return "limit";
    case TT_EV_TRANSIENT: return "transient";
    case TT_EV_AUTH: return "auth";
    case TT_EV_TURN_END: return "turn_end";
    case TT_EV_ERROR: return "error";
    }
    return "unknown";
}

/* --- the environment of an agent run --- */

extern char **environ;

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

int tt_agent_env(const tt_launch *l, tt_arena *arena, const char ***envp_out) {
    const tt_agent_cfg *a = l->agent;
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
    *envp_out = envp;
    return TT_OK;
}
