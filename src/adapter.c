/* adapter.c: dispatch to the adapter of each agent type. */
#include "tagteam/adapter.h"

#include <string.h>

int tt_adapter_open(tt_adapter *a, const tt_launch *l) {
    memset(a, 0, sizeof *a);
    a->kind = l->agent->adapter;
    switch (a->kind) {
    case TT_ADAPTER_CLAUDE: tt_claude_init(&a->claude); return TT_OK;
    case TT_ADAPTER_CODEX: tt_codex_init(&a->codex, l); return TT_OK;
    case TT_ADAPTER_AGY: break;
    }
    return TT_EINVAL;
}

void tt_adapter_close(tt_adapter *a) {
    if (a->kind == TT_ADAPTER_CLAUDE)
        tt_claude_free(&a->claude);
    else if (a->kind == TT_ADAPTER_CODEX)
        tt_codex_free(&a->codex);
}

int tt_adapter_command(const tt_launch *l, tt_arena *arena, const char ***argv,
                       const char ***envp) {
    switch (l->agent->adapter) {
    case TT_ADAPTER_CLAUDE: return tt_claude_command(l, arena, argv, envp);
    case TT_ADAPTER_CODEX: return tt_codex_command(l, arena, argv, envp);
    case TT_ADAPTER_AGY: break;
    }
    return TT_EINVAL;
}

int tt_adapter_start(tt_adapter *a, const char *prompt, tt_str *out) {
    if (a->kind == TT_ADAPTER_CODEX)
        return tt_codex_start(&a->codex, prompt, out);
    int rc = tt_claude_encode_init(out, "tagteam-init");
    return rc == TT_OK ? tt_claude_encode_user(out, prompt) : rc;
}

int tt_adapter_decode(tt_adapter *a, const char *line, tt_event *ev, size_t max, size_t *n,
                      tt_str *out) {
    if (a->kind == TT_ADAPTER_CODEX)
        return tt_codex_decode(&a->codex, line, ev, max, n, out);
    return tt_claude_decode(&a->claude, line, ev, max, n);
}

int tt_adapter_answer(tt_adapter *a, const tt_event *approval, bool allow, const char *message,
                      tt_str *out) {
    if (a->kind == TT_ADAPTER_CODEX)
        return tt_codex_answer(&a->codex, approval, allow, out);
    const char *id = approval->id != NULL ? approval->id : "";
    return allow ? tt_claude_encode_allow(out, id, approval->detail != NULL ? approval->detail : "{}")
                 : tt_claude_encode_deny(out, id, message);
}
