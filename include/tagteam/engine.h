/* engine.h: run a task. This first version runs one turn in print mode
 * ("tagteam -p"): it makes the task and its worktree, starts the first rung
 * that the data class allows, streams the reply and stops at the turn end.
 */
#ifndef TAGTEAM_ENGINE_H
#define TAGTEAM_ENGINE_H

#include "tagteam/config.h"
#include "tagteam/task.h"

#include <stdio.h>

/* Exit codes of "tagteam -p". */
#define TT_EXIT_OK 0
#define TT_EXIT_ERROR 1
#define TT_EXIT_USAGE 2
#define TT_EXIT_LIMIT 3
#define TT_EXIT_AUTH 4

/* Which tool calls tagteam allows without a person. */
typedef enum tt_approve {
    TT_APPROVE_NONE,  /* deny each request */
    TT_APPROVE_EDITS, /* allow file edits (Write, Edit, MultiEdit, NotebookEdit)
                         inside the task worktree only, not in .git */
    TT_APPROVE_ALL    /* allow each request, also shell commands */
} tt_approve;

typedef struct tt_run_opts {
    const tt_config *cfg;
    const char *dir;       /* a directory in the repository */
    const char *name;      /* task name, or NULL: from the prompt */
    const char *ladder;    /* ladder name, or NULL: task.ladder */
    const char *prompt;
    int data_class;        /* TT_CLASS_W, TT_CLASS_C, or -1: task.data_class */
    tt_approve approve;
    const char *state_dir; /* NULL: tt_state_dir() */
    int timeout_ms;        /* for the turn; 0: no limit */
    FILE *out;             /* the reply */
    FILE *err;             /* progress, tool calls and errors */
    tt_task *task_out;     /* optional: gets the task record */
} tt_run_opts;

/* Returns one of the TT_EXIT_ codes. */
int tt_run_print(const tt_run_opts *o);

/* Parse "none", "edits" or "all". */
int tt_parse_approve(const char *s, tt_approve *out);

#endif
