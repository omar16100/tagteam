/* agent.h: the events that each agent adapter makes from its protocol.
 *
 * The engine and the UI see only these events, so they do not depend on the
 * protocol of an agent (Claude Code stream-json, Codex app-server, agy ACP).
 */
#ifndef TAGTEAM_AGENT_H
#define TAGTEAM_AGENT_H

#include "tagteam/config.h"

#include <stdbool.h>
#include <stdint.h>

/* Which tool calls tagteam allows without a person. */
typedef enum tt_approve {
    TT_APPROVE_NONE,  /* deny each request */
    TT_APPROVE_EDITS, /* allow file edits inside the task worktree only, not in .git */
    TT_APPROVE_ALL    /* allow each request, also shell commands */
} tt_approve;

/* What an adapter needs to start one run. */
typedef struct tt_launch {
    const tt_agent_cfg *agent;
    const char *model;      /* "default": the default model of the agent */
    const char *session_id; /* a new session with this ID, or NULL */
    const char *resume_id;  /* resume this session instead, or NULL */
    const char *run_id;     /* the value of TAGTEAM_RUN_ID */
    const char *cwd;        /* the task worktree */
    tt_approve approve;
} tt_launch;

typedef enum tt_event_kind {
    TT_EV_READY,      /* the agent answered the start request */
    TT_EV_SESSION,    /* id: agent session ID; text: model */
    TT_EV_TEXT_DELTA, /* text: a part of the agent reply */
    TT_EV_MESSAGE,    /* text: a complete agent text message */
    TT_EV_TOOL_START, /* id: tool call ID; tool: name; detail: input JSON */
    TT_EV_TOOL_END,   /* id: tool call ID; is_error */
    TT_EV_APPROVAL,   /* id: request ID; tool; detail: input JSON; text: description */
    TT_EV_POOL,       /* window, resets_at, utilization: the quota state */
    TT_EV_LIMIT,      /* window, model_scope, resets_at, text: a usage limit */
    TT_EV_TRANSIENT,  /* text: a temporary error; try the same rung again later */
    TT_EV_AUTH,       /* text: the login is not valid */
    TT_EV_TURN_END,   /* text: result; is_error */
    TT_EV_ERROR       /* text: another error */
} tt_event_kind;

typedef struct tt_event {
    tt_event_kind kind;
    const char *id;
    const char *text;
    const char *tool;
    const char *detail;
    const char *window;      /* for example "five_hour", "seven_day" */
    const char *model_scope; /* for example "fable" for a model limit, or NULL */
    int64_t resets_at;       /* Unix seconds, 0 if not known */
    double utilization;      /* 0 to 1, or -1 if not known */
    bool is_error;
} tt_event;

const char *tt_event_name(tt_event_kind kind);

/* The environment for an agent run: the current one with the agent env on
 * top, and TAGTEAM_RUN_ID (NULL-terminated, in arena). */
int tt_agent_env(const tt_launch *l, tt_arena *arena, const char ***envp);

#endif
