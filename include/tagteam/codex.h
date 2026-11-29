/* codex.h: the Codex adapter (codex app-server, JSON-RPC over stdio).
 *
 * The protocol is request and response, so the adapter keeps state: it
 * sends "initialize", then "initialized" and "thread/start" (or
 * "thread/resume"), and sends the prompt with "turn/start" when the thread
 * exists. tt_codex_decode() can therefore also produce lines to send.
 *
 * The approval policy sets the Codex sandbox: none = read-only, edits =
 * workspace-write (writes in the worktree), all = danger-full-access with
 * no approvals.
 */
#ifndef TAGTEAM_CODEX_H
#define TAGTEAM_CODEX_H

#include "tagteam/agent.h"
#include "tagteam/util.h"

#include <stddef.h>

typedef struct tt_codex_change {
    char *item_id;
    char *paths_json; /* {"file_paths":[...]} */
} tt_codex_change;

typedef struct tt_codex {
    tt_arena arena; /* the strings of the last decoded events */
    int next_id;
    int init_id, thread_req_id, turn_req_id;
    char thread_id[128];
    char *pending_prompt; /* sent when the thread exists */
    char *cwd, *model, *resume_id;
    tt_approve approve;
    tt_codex_change changes[64];
    size_t n_changes;
} tt_codex;

void tt_codex_init(tt_codex *c, const tt_launch *l);
void tt_codex_free(tt_codex *c);

/* argv: the profile binary and args, then "app-server"; the agent env. */
int tt_codex_command(const tt_launch *l, tt_arena *arena, const char ***argv,
                     const char ***envp);

/* The first line to send ("initialize"); the prompt waits for the thread. */
int tt_codex_start(tt_codex *c, const char *prompt, tt_str *out);

/* Decode one line into events. out can get lines to send. */
int tt_codex_decode(tt_codex *c, const char *line, tt_event *ev, size_t max, size_t *n,
                    tt_str *out);

/* Answer an approval event: "accept" or "decline". */
int tt_codex_answer(tt_codex *c, const tt_event *approval, bool allow, tt_str *out);

/* A next user turn on the same thread. */
int tt_codex_send_user(tt_codex *c, const char *text, tt_str *out);

#endif
