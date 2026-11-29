/* sched.h: quota blocks and the choice of the next rung.
 *
 * A block says that a quota pool (one account) cannot be used until a time.
 * A block with a model blocks only the rungs of that model in the pool (a
 * model window, for example "You've hit your Fable limit"). Blocks are kept
 * in pools.json in the state directory, shared by all tasks, under flock(2).
 */
#ifndef TAGTEAM_SCHED_H
#define TAGTEAM_SCHED_H

#include "tagteam/agent.h"
#include "tagteam/config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct tt_block {
    char pool[64];
    char window[64];
    char model[64]; /* "" blocks the whole pool */
    int64_t until;  /* Unix seconds */
} tt_block;

typedef struct tt_pools {
    tt_block *b;
    size_t n, cap;
} tt_pools;

void tt_pools_init(tt_pools *p);
void tt_pools_free(tt_pools *p);
int tt_pools_load(const char *path, tt_pools *p); /* a missing file is empty */
int tt_pools_save(const char *path, const tt_pools *p);

/* Lock the file, load it, add the block (it replaces a block with the same
 * pool, window and model), drop the blocks that ended before now, save. */
int tt_pools_add(const char *path, const tt_block *add, int64_t now);

/* The end of the block that covers the rung at now, or 0 if it is free. */
int64_t tt_rung_blocked(const tt_pools *p, const tt_rung *r, int64_t now);

typedef struct tt_pick {
    const tt_rung *rung; /* NULL: no rung is free */
    size_t index;
    int64_t wait_until; /* if rung is NULL: the earliest end of a block, or 0 */
} tt_pick;

/* The first rung in ladder order that the data class allows, that no block
 * covers and that is not broken (broken may be NULL). */
void tt_sched_pick(const tt_ladder *l, tt_data_class cls, const tt_pools *p, int64_t now,
                   const bool *broken, tt_pick *out);

/* The block for a limit event of a run on rung r: until the reset time of
 * the event, else the time in its text, else now + cooldown_unknown. */
void tt_block_from_limit(const tt_event *e, const tt_rung *r, int64_t now,
                         int64_t cooldown_unknown, tt_block *out);

#endif
