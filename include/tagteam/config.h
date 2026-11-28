/* config.h: the tagteam configuration (TOML) and its validation.
 *
 * An agent entry is one adapter type with one profile: a binary, env
 * variables, extra arguments, a quota pool, a vendor and a data class.
 * A ladder is an ordered list of rungs "<agent>:<model>".
 */
#ifndef TAGTEAM_CONFIG_H
#define TAGTEAM_CONFIG_H

#include "tagteam/util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum tt_adapter_kind {
    TT_ADAPTER_CLAUDE,
    TT_ADAPTER_CODEX,
    TT_ADAPTER_AGY
} tt_adapter_kind;

/* W: work data allowed. C: code only. A W task runs only on W agents. */
typedef enum tt_data_class {
    TT_CLASS_C = 0,
    TT_CLASS_W = 1
} tt_data_class;

typedef struct tt_kv {
    const char *key;
    const char *value;
} tt_kv;

typedef struct tt_agent_cfg {
    const char *name;
    tt_adapter_kind adapter;
    const char *bin;
    tt_kv *env;
    size_t n_env;
    const char **args;
    size_t n_args;
    const char *pool;
    const char *vendor;
    tt_data_class data_class;
} tt_agent_cfg;

typedef struct tt_rung {
    const tt_agent_cfg *agent;
    const char *model;
} tt_rung;

typedef struct tt_ladder {
    const char *name;
    tt_rung *rungs;
    size_t n_rungs;
} tt_ladder;

typedef struct tt_config {
    tt_arena arena;
    /* [task] */
    const char *worktree_dir;
    const char *branch;
    const char *ladder;
    tt_data_class data_class;
    bool handoff_commit;
    bool auto_trust;
    int max_handoffs;
    /* [tmux] */
    const char *tmux_socket; /* "" means the default server */
    /* [cooldown], in seconds */
    int64_t cooldown_unknown;
    int64_t cooldown_transient;
    /* [agents], [ladders], [redact] */
    tt_agent_cfg *agents;
    size_t n_agents;
    tt_ladder *ladders;
    size_t n_ladders;
    const char **redact;
    size_t n_redact;
} tt_config;

/* Parse and validate a configuration. "home" replaces a leading "~/" in
 * paths and env values. On TT_ECONFIG, err holds one line for each problem.
 * Call tt_config_free() after each call, also after a failure. */
int tt_config_parse(tt_config *cfg, const char *src, size_t len,
                    const char *name, const char *home, tt_str *err);
int tt_config_load(tt_config *cfg, const char *path, const char *home,
                   tt_str *err);
void tt_config_free(tt_config *cfg);

/* The default path: $XDG_CONFIG_HOME/tagteam/config.toml, else
 * $HOME/.config/tagteam/config.toml. */
int tt_config_default_path(tt_str *out);

const tt_agent_cfg *tt_config_agent(const tt_config *cfg, const char *name);
const tt_ladder *tt_config_ladder(const tt_config *cfg, const char *name);

/* True if a task of class task_class may run on an agent of agent_class. */
bool tt_class_allows(tt_data_class task_class, tt_data_class agent_class);

/* Parse "30s", "60m", "5h", "7d" or a sum such as "1h30m" into seconds. */
int tt_parse_duration(const char *s, int64_t *out_seconds);

/* Check that an ERE pattern compiles and uses only portable syntax (no
 * \b, \d, \s, \w or their capitals, no (?i)). */
int tt_pattern_check(const char *pattern, tt_str *err);

const char *tt_adapter_name(tt_adapter_kind kind);

#endif
