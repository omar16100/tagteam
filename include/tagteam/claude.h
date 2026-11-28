/* claude.h: the Claude Code adapter (stream-json protocol).
 *
 * Claude Code runs as
 *   claude -p --input-format stream-json --output-format stream-json
 *          --verbose --include-partial-messages --permission-prompt-tool stdio
 * and reads one JSON line for each message on stdin.
 */
#ifndef TAGTEAM_CLAUDE_H
#define TAGTEAM_CLAUDE_H

#include "tagteam/agent.h"
#include "tagteam/config.h"
#include "tagteam/util.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct tt_claude {
    tt_arena arena; /* the strings of the last decoded events */
} tt_claude;

void tt_claude_init(tt_claude *c);
void tt_claude_free(tt_claude *c);

/* Decode one output line into at most max events; *n gets the count. The
 * event strings stay valid until the next call. TT_EPARSE: not JSON. */
int tt_claude_decode(tt_claude *c, const char *line, tt_event *ev, size_t max, size_t *n);

typedef struct tt_claude_launch {
    const tt_agent_cfg *agent;
    const char *model;      /* "default": no --model flag */
    const char *session_id; /* a new session with this ID, or NULL */
    const char *resume_id;  /* resume this session instead, or NULL */
    const char *run_id;     /* the value of TAGTEAM_RUN_ID */
} tt_claude_launch;

/* Build the argv and the environment (both NULL-terminated, in arena) of a
 * Claude Code run. The environment is the current one, with the agent env
 * on top, and TAGTEAM_RUN_ID. */
int tt_claude_command(const tt_claude_launch *l, tt_arena *arena, const char ***argv,
                      const char ***envp);

/* Each encoder appends one JSON line and "\n" to out. */
int tt_claude_encode_init(tt_str *out, const char *request_id);
int tt_claude_encode_user(tt_str *out, const char *text);
int tt_claude_encode_allow(tt_str *out, const char *request_id, const char *input_json);
int tt_claude_encode_deny(tt_str *out, const char *request_id, const char *message);
int tt_claude_encode_set_model(tt_str *out, const char *request_id, const char *model);
int tt_claude_encode_interrupt(tt_str *out, const char *request_id);

#endif
