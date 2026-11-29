/* test_sched.c: tests for quota blocks and the choice of the next rung. */
#include "tagteam/sched.h"
#include "helpers.h"
#include "t.h"

#include <stdio.h>
#include <string.h>

static tt_agent_cfg work = {"claude-work", TT_ADAPTER_CLAUDE, "claude", NULL, 0, NULL, 0,
                            "anthropic-work", "anthropic", TT_CLASS_W};
static tt_agent_cfg codex = {"codex", TT_ADAPTER_CODEX, "codex", NULL, 0, NULL, 0,
                             "openai", "openai", TT_CLASS_W};
static tt_agent_cfg zai = {"claude-zai", TT_ADAPTER_CLAUDE, "claude", NULL, 0, NULL, 0,
                           "zai", "zai", TT_CLASS_C};

static tt_rung rungs[] = {
    {&work, "fable"}, {&work, "opus"}, {&zai, "default"}, {&codex, "default"},
};
static tt_ladder ladder = {"main", rungs, 4};

static tt_block block(const char *pool, const char *model, int64_t until) {
    tt_block b;
    memset(&b, 0, sizeof b);
    tt_copy(b.pool, sizeof b.pool, pool);
    tt_copy(b.window, sizeof b.window, "five_hour");
    tt_copy(b.model, sizeof b.model, model);
    b.until = until;
    return b;
}

static void pool_and_model_blocks(void) {
    tt_block b[2] = {block("anthropic-work", "", 2000), block("openai", "", 500)};
    tt_pools p = {b, 2, 2};
    T_EQ_INT(tt_rung_blocked(&p, &rungs[0], 1000), 2000);
    T_EQ_INT(tt_rung_blocked(&p, &rungs[1], 1000), 2000); /* same pool, other model */
    T_EQ_INT(tt_rung_blocked(&p, &rungs[3], 1000), 0);    /* the block ended at 500 */
    tt_block m[1] = {block("anthropic-work", "fable", 2000)};
    tt_pools q = {m, 1, 1};
    T_EQ_INT(tt_rung_blocked(&q, &rungs[0], 1000), 2000);
    T_EQ_INT(tt_rung_blocked(&q, &rungs[1], 1000), 0); /* a model block spares opus */
}

static void pick_follows_ladder_order_class_and_blocks(void) {
    tt_pools empty = {NULL, 0, 0};
    tt_pick k;
    tt_sched_pick(&ladder, TT_CLASS_W, &empty, 1000, NULL, &k);
    T_CHECK(k.rung == &rungs[0]);
    tt_block m[1] = {block("anthropic-work", "fable", 2000)};
    tt_pools q = {m, 1, 1};
    tt_sched_pick(&ladder, TT_CLASS_W, &q, 1000, NULL, &k);
    T_CHECK(k.rung == &rungs[1]);
    T_EQ_INT(k.index, 1);
    /* A work task skips the code-only rung. */
    tt_block w[1] = {block("anthropic-work", "", 3000)};
    tt_pools r = {w, 1, 1};
    tt_sched_pick(&ladder, TT_CLASS_W, &r, 1000, NULL, &k);
    T_CHECK(k.rung == &rungs[3]);
    tt_sched_pick(&ladder, TT_CLASS_C, &r, 1000, NULL, &k);
    T_CHECK(k.rung == &rungs[2]);
    /* A broken rung is skipped. */
    bool broken[4] = {false, false, false, true};
    tt_sched_pick(&ladder, TT_CLASS_W, &r, 1000, broken, &k);
    T_CHECK(k.rung == NULL);
    T_EQ_INT(k.wait_until, 3000);
}

static void all_blocked_waits_for_the_earliest_end(void) {
    tt_block b[3] = {block("anthropic-work", "", 5000), block("openai", "", 4000),
                     block("zai", "", 3000)};
    tt_pools p = {b, 3, 3};
    tt_pick k;
    tt_sched_pick(&ladder, TT_CLASS_W, &p, 1000, NULL, &k);
    T_CHECK(k.rung == NULL);
    T_EQ_INT(k.wait_until, 4000); /* zai (3000) is not allowed for W */
    tt_sched_pick(&ladder, TT_CLASS_C, &p, 1000, NULL, &k);
    T_EQ_INT(k.wait_until, 3000);
    tt_ladder none = {"x", rungs + 2, 1};
    tt_sched_pick(&none, TT_CLASS_W, &p, 1000, NULL, &k);
    T_CHECK(k.rung == NULL);
    T_EQ_INT(k.wait_until, 0); /* no rung is allowed at all */
}

static void blocks_from_limit_events(void) {
    tt_event e;
    memset(&e, 0, sizeof e);
    e.kind = TT_EV_LIMIT;
    e.window = "seven_day_overage_included";
    e.model_scope = "fable";
    e.resets_at = 9000;
    tt_block b;
    tt_block_from_limit(&e, &rungs[0], 1000, 3600, &b);
    T_EQ_STR(b.pool, "anthropic-work");
    T_EQ_STR(b.window, "seven_day_overage_included");
    T_EQ_STR(b.model, "fable");
    T_EQ_INT(b.until, 9000);
    memset(&e, 0, sizeof e);
    e.kind = TT_EV_LIMIT;
    e.text = "Individual quota reached. Resets in 1h.";
    tt_block_from_limit(&e, &rungs[3], 1000, 3600, &b);
    T_EQ_STR(b.window, "unknown");
    T_EQ_STR(b.model, "");
    T_EQ_INT(b.until, 1000 + 3600);
    e.text = "usage limit";
    tt_block_from_limit(&e, &rungs[3], 1000, 1800, &b);
    T_EQ_INT(b.until, 1000 + 1800);
}

static void pools_file(void) {
    char dir[1024], path[1100];
    T_EQ_INT(th_tmpdir(dir, sizeof dir), 0);
    snprintf(path, sizeof path, "%s/pools.json", dir);
    tt_pools p;
    tt_pools_init(&p);
    T_EQ_INT(tt_pools_load(path, &p), TT_OK); /* missing file */
    T_EQ_INT(p.n, 0);
    tt_block a = block("openai", "", 2000), b = block("zai", "", 1500);
    T_EQ_INT(tt_pools_add(path, &a, 1000), TT_OK);
    T_EQ_INT(tt_pools_add(path, &b, 1000), TT_OK);
    a.until = 2500; /* the same pool, window and model: replaced */
    T_EQ_INT(tt_pools_add(path, &a, 1000), TT_OK);
    T_EQ_INT(tt_pools_load(path, &p), TT_OK);
    T_EQ_INT(p.n, 2);
    tt_pools_free(&p);
    tt_block c = block("anthropic-work", "fable", 9000);
    T_EQ_INT(tt_pools_add(path, &c, 1800), TT_OK); /* zai ended at 1500: dropped */
    T_EQ_INT(tt_pools_load(path, &p), TT_OK);
    T_EQ_INT(p.n, 2);
    T_EQ_INT(tt_rung_blocked(&p, &rungs[3], 1800), 2500);
    T_EQ_INT(tt_rung_blocked(&p, &rungs[0], 1800), 9000);
    T_EQ_INT(tt_rung_blocked(&p, &rungs[2], 1800), 0);
    tt_pools_free(&p);
}

void suite_sched(void) {
    T_RUN(pool_and_model_blocks);
    T_RUN(pick_follows_ladder_order_class_and_blocks);
    T_RUN(all_blocked_waits_for_the_earliest_end);
    T_RUN(blocks_from_limit_events);
    T_RUN(pools_file);
}
