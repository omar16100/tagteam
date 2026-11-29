/* handoff.h: the checkpoint commit and the handoff file of a handoff.
 *
 * The handoff file .tagteam/handoff/NN.md in the worktree tells the next
 * agent what the previous agent did. .tagteam/ is in info/exclude, so the
 * file never goes into a commit.
 */
#ifndef TAGTEAM_HANDOFF_H
#define TAGTEAM_HANDOFF_H

#include "tagteam/task.h"
#include "tagteam/util.h"

#include <stdbool.h>

#define TT_CHECKPOINT_MAX_FILE (5u << 20)

typedef struct tt_checkpoint {
    bool committed;
    char reason[256]; /* why there is no commit: "no changes", "a rebase is in progress" ... */
    tt_str skipped;   /* files that are too large to commit, one for each line */
    char head[64];    /* HEAD after the step */
} tt_checkpoint;

void tt_checkpoint_init(tt_checkpoint *c);
void tt_checkpoint_free(tt_checkpoint *c);

/* Commit all changes in the worktree as "tagteam: checkpoint NN", with no
 * hooks and no signature. Skip the commit (TT_OK, committed false, a
 * reason) if git is in a rebase, a merge or has an index.lock, or if the
 * branch is not the task branch. Files larger than 5 MiB stay out. */
int tt_checkpoint_commit(const tt_task *t, int seq, tt_checkpoint *out);

typedef struct tt_handoff_info {
    int seq;
    const char *from_rung;
    const char *to_rung;
    const char *reason;
    const char *prompt; /* the original task prompt */
    const tt_checkpoint *checkpoint;
    const char *const *redact; /* ERE patterns; matches become "<redacted>" */
    size_t n_redact;
} tt_handoff_info;

/* Write .tagteam/handoff/NN.md (mode 0600). rel_path gets the path that is
 * relative to the worktree. */
int tt_handoff_write(const tt_task *t, const tt_handoff_info *h, tt_str *rel_path);

/* The prompt for the next agent. */
int tt_handoff_prompt(const char *rel_path, tt_str *out);

/* Replace each match of the patterns in text with "<redacted>". */
int tt_redact(const char *text, const char *const *patterns, size_t n, tt_str *out);

#endif
