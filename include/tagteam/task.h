/* task.h: task names, paths, the task record and the conversation log.
 *
 * State lives in $XDG_STATE_HOME/tagteam (default ~/.local/state/tagteam):
 *   tasks/<name>/task.json           the task record (mode 0600)
 *   tasks/<name>/conversation.jsonl  one JSON line for each message
 */
#ifndef TAGTEAM_TASK_H
#define TAGTEAM_TASK_H

#include "tagteam/config.h"
#include "tagteam/util.h"

#include <stdint.h>

#define TT_NAME_MAX 64
#define TT_PATH_MAX 1024

typedef struct tt_task {
    char name[TT_NAME_MAX];
    char repo[TT_PATH_MAX];     /* the main repository root */
    char worktree[TT_PATH_MAX]; /* the worktree of the task */
    char branch[TT_NAME_MAX * 2];
    char base_commit[64];
    char ladder[TT_NAME_MAX];
    tt_data_class data_class;
    char dir[TT_PATH_MAX]; /* the state directory of the task */
    char state[16];        /* for example "active", "wait", "done", "failed" */
    int64_t created_at;
} tt_task;

/* A task name from a prompt: lower case ASCII letters, digits and "-",
 * at most 40 characters. "task" if nothing is left. */
int tt_task_slug(const char *prompt, char *out, size_t size);

/* Replace {repo} and {task} in a template. TT_EINVAL for another {...}. */
int tt_expand_template(const char *tmpl, const char *repo, const char *task, tt_str *out);

/* $XDG_STATE_HOME/tagteam, else $HOME/.local/state/tagteam. */
int tt_state_dir(tt_str *out);

/* want, or want-2, want-3 ... if tasks/<want> exists in state_dir. */
int tt_task_unique_name(const char *state_dir, const char *want, char *out, size_t size);

/* Make each missing directory of path (like mkdir -p) with mode. */
int tt_mkdirs(const char *path, unsigned mode);

/* Write a file through a temporary file and rename(2). */
int tt_write_file_atomic(const char *path, const char *data, size_t len, unsigned mode);

int tt_task_save(const tt_task *t);
int tt_task_load(const char *dir, tt_task *t);

/* Append one line to conversation.jsonl: {"at", "role", "rung", "text"}.
 * role: "user", "agent", "tool" or "system". rung may be NULL. */
int tt_convo_append(const tt_task *t, const char *role, const char *rung, const char *text);

#endif
