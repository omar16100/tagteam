/* adapter.h: one interface for all agent adapters, so the engine does not
 * depend on the protocol of an agent. */
#ifndef TAGTEAM_ADAPTER_H
#define TAGTEAM_ADAPTER_H

#include "tagteam/agent.h"
#include "tagteam/claude.h"
#include "tagteam/codex.h"

typedef struct tt_adapter {
    tt_adapter_kind kind;
    tt_claude claude;
    tt_codex codex;
} tt_adapter;

/* TT_EINVAL for an adapter that is not ready (agy). */
int tt_adapter_open(tt_adapter *a, const tt_launch *l);
void tt_adapter_close(tt_adapter *a);

int tt_adapter_command(const tt_launch *l, tt_arena *arena, const char ***argv,
                       const char ***envp);

/* The first lines to send, with the prompt (or a part of them). */
int tt_adapter_start(tt_adapter *a, const char *prompt, tt_str *out);

/* Decode one line; out can get lines to send. */
int tt_adapter_decode(tt_adapter *a, const char *line, tt_event *ev, size_t max, size_t *n,
                      tt_str *out);

/* Answer an approval event. message is for a denial. */
int tt_adapter_answer(tt_adapter *a, const tt_event *approval, bool allow, const char *message,
                      tt_str *out);

#endif
