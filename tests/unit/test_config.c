/* test_config.c: tests for config parsing and validation. */
#include "tagteam/config.h"
#include "t.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *VALID =
    "[task]\n"
    "ladder = \"main\"\n"
    "\n"
    "[agents.claude-work]\n"
    "adapter = \"claude\"\n"
    "bin = \"claude\"\n"
    "env = { CLAUDE_CONFIG_DIR = \"~/.claude-work\" }\n"
    "args = [\"--permission-mode\", \"acceptEdits\"]\n"
    "pool = \"anthropic-work\"\n"
    "vendor = \"anthropic\"\n"
    "data_class = \"W\"\n"
    "\n"
    "[agents.codex]\n"
    "adapter = \"codex\"\n"
    "bin = \"/usr/local/bin/codex\"\n"
    "pool = \"openai\"\n"
    "vendor = \"openai\"\n"
    "data_class = \"W\"\n"
    "\n"
    "[agents.claude-zai]\n"
    "adapter = \"claude\"\n"
    "bin = \"claude\"\n"
    "pool = \"zai\"\n"
    "vendor = \"zai\"\n"
    "data_class = \"C\"\n"
    "\n"
    "[ladders]\n"
    "main = [\"claude-work:fable\", \"claude-work:opus\", \"codex:default\"]\n"
    "cheap = [\"claude-zai:default\", \"codex:default\"]\n";

static int parse(tt_config *cfg, const char *src, tt_str *err) {
    memset(cfg, 0, sizeof *cfg);
    tt_str_init(err);
    return tt_config_parse(cfg, src, strlen(src), "test.toml", "/home/user", err);
}

static void valid_config_parses_with_defaults(void) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg, VALID, &err), TT_OK);
    T_EQ_STR(tt_str_cstr(&err), "");
    T_EQ_INT(cfg.n_agents, 3);
    T_EQ_INT(cfg.n_ladders, 2);
    T_EQ_STR(cfg.ladder, "main");
    T_EQ_STR(cfg.worktree_dir, "../{repo}.tagteam/{task}");
    T_EQ_STR(cfg.branch, "tagteam/{task}");
    T_EQ_INT(cfg.data_class, TT_CLASS_W);
    T_EQ_INT(cfg.max_handoffs, 20);
    T_CHECK(cfg.handoff_commit);
    T_CHECK(!cfg.auto_trust);
    T_EQ_STR(cfg.tmux_socket, "");
    T_EQ_INT(cfg.cooldown_unknown, 3600);
    T_EQ_INT(cfg.cooldown_transient, 300);
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void agent_fields_and_home_expansion(void) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg, VALID, &err), TT_OK);
    const tt_agent_cfg *a = tt_config_agent(&cfg, "claude-work");
    T_CHECK(a != NULL);
    if (a != NULL) {
        T_EQ_INT(a->adapter, TT_ADAPTER_CLAUDE);
        T_EQ_STR(a->bin, "claude");
        T_EQ_INT(a->n_env, 1);
        T_EQ_STR(a->env[0].key, "CLAUDE_CONFIG_DIR");
        T_EQ_STR(a->env[0].value, "/home/user/.claude-work");
        T_EQ_INT(a->n_args, 2);
        T_EQ_STR(a->args[1], "acceptEdits");
        T_EQ_STR(a->pool, "anthropic-work");
        T_EQ_STR(a->vendor, "anthropic");
        T_EQ_INT(a->data_class, TT_CLASS_W);
    }
    T_CHECK(tt_config_agent(&cfg, "nope") == NULL);
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void ladder_rungs_resolve(void) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg, VALID, &err), TT_OK);
    const tt_ladder *l = tt_config_ladder(&cfg, "main");
    T_CHECK(l != NULL);
    if (l != NULL) {
        T_EQ_INT(l->n_rungs, 3);
        T_EQ_STR(l->rungs[0].agent->name, "claude-work");
        T_EQ_STR(l->rungs[0].model, "fable");
        T_EQ_STR(l->rungs[2].agent->name, "codex");
        T_EQ_STR(l->rungs[2].model, "default");
    }
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void expect_error(const char *src, const char *needle) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg, src, &err), TT_ECONFIG);
    T_CONTAINS(tt_str_cstr(&err), needle);
    tt_config_free(&cfg);
    tt_str_free(&err);
}

#define AGENT(name, adapter, pool, vendor, cls)                                \
    "[agents." name "]\nadapter = \"" adapter "\"\nbin = \"x\"\n"            \
    "pool = \"" pool "\"\nvendor = \"" vendor "\"\ndata_class = \"" cls "\"\n"

static void unknown_adapter_is_an_error(void) {
    expect_error(AGENT("a", "grok", "p", "v", "W") "[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a: unknown adapter \"grok\"");
}

static void missing_fields_are_errors(void) {
    expect_error("[agents.a]\nadapter = \"codex\"\n[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a: missing \"bin\"");
    expect_error("[agents.a]\nadapter = \"codex\"\nbin = \"codex\"\n[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a: missing \"pool\"");
}

static void bad_data_class_is_an_error(void) {
    expect_error(AGENT("a", "codex", "p", "v", "X") "[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a: data_class must be \"W\" or \"C\"");
}

static void rung_with_unknown_agent_is_an_error(void) {
    expect_error(AGENT("a", "codex", "p", "v", "W") "[ladders]\ndefault = [\"b:m\"]\n",
                 "ladders.default[0]: unknown agent \"b\"");
}

static void rung_without_model_is_an_error(void) {
    expect_error(AGENT("a", "codex", "p", "v", "W") "[ladders]\ndefault = [\"a\"]\n",
                 "ladders.default[0]: a rung is \"<agent>:<model>\"");
}

static void two_accounts_of_one_vendor_in_a_ladder_is_an_error(void) {
    expect_error(AGENT("work", "claude", "anthropic-work", "anthropic", "W")
                 AGENT("home", "claude", "anthropic-home", "anthropic", "C")
                 "[ladders]\ndefault = [\"work:opus\", \"home:opus\"]\n",
                 "ladders.default: two accounts of vendor \"anthropic\"");
}

static void default_ladder_must_exist(void) {
    expect_error(AGENT("a", "codex", "p", "v", "W") "[ladders]\nother = [\"a:m\"]\n",
                 "task.ladder: no ladder \"default\"");
}

static void toml_syntax_error_has_a_line(void) {
    expect_error("[task\n", "test.toml");
}

static void bad_redact_pattern_is_an_error(void) {
    expect_error(AGENT("a", "codex", "p", "v", "W") "[ladders]\ndefault = [\"a:m\"]\n"
                 "[redact]\npatterns = [\"\\\\bsecret\"]\n",
                 "redact.patterns[0]");
}

static void durations(void) {
    int64_t s = 0;
    T_EQ_INT(tt_parse_duration("30s", &s), TT_OK);
    T_EQ_INT(s, 30);
    T_EQ_INT(tt_parse_duration("60m", &s), TT_OK);
    T_EQ_INT(s, 3600);
    T_EQ_INT(tt_parse_duration("5h", &s), TT_OK);
    T_EQ_INT(s, 18000);
    T_EQ_INT(tt_parse_duration("7d", &s), TT_OK);
    T_EQ_INT(s, 604800);
    T_EQ_INT(tt_parse_duration("1h30m", &s), TT_OK);
    T_EQ_INT(s, 5400);
    T_EQ_INT(tt_parse_duration("", &s), TT_EPARSE);
    T_EQ_INT(tt_parse_duration("5x", &s), TT_EPARSE);
    T_EQ_INT(tt_parse_duration("m", &s), TT_EPARSE);
    T_EQ_INT(tt_parse_duration("-1m", &s), TT_EPARSE);
}

static void pattern_portability(void) {
    tt_str err;
    tt_str_init(&err);
    T_EQ_INT(tt_pattern_check("hit your [A-Za-z ]+ limit", &err), TT_OK);
    T_EQ_INT(tt_pattern_check("[[:digit:]]{3}", &err), TT_OK);
    T_EQ_INT(tt_pattern_check("a\\.b", &err), TT_OK);
    T_EQ_INT(tt_pattern_check("\\b429\\b", &err), TT_EINVAL);
    T_CONTAINS(tt_str_cstr(&err), "\\b");
    tt_str_clear(&err);
    T_EQ_INT(tt_pattern_check("\\d+", &err), TT_EINVAL);
    T_EQ_INT(tt_pattern_check("(?i)limit", &err), TT_EINVAL);
    T_EQ_INT(tt_pattern_check("(", &err), TT_EINVAL);
    tt_str_free(&err);
}

static void class_rule(void) {
    T_CHECK(tt_class_allows(TT_CLASS_W, TT_CLASS_W));
    T_CHECK(!tt_class_allows(TT_CLASS_W, TT_CLASS_C));
    T_CHECK(tt_class_allows(TT_CLASS_C, TT_CLASS_C));
    T_CHECK(tt_class_allows(TT_CLASS_C, TT_CLASS_W));
}

#define MINIMAL AGENT("a", "codex", "p", "v", "W") "[ladders]\ndefault = [\"a:m\"]\n"

static void task_tmux_and_cooldown_values(void) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg,
                   "[task]\nworktree_dir = \"~/wt/{task}\"\nbranch = \"t/{task}\"\n"
                   "data_class = \"C\"\nhandoff_commit = false\nauto_trust = true\nmax_handoffs = 5\n"
                   "[tmux]\nsocket = \"agents\"\n"
                   "[cooldown]\nunknown = \"2h\"\ntransient = \"90s\"\n" MINIMAL,
                   &err),
             TT_OK);
    T_EQ_STR(cfg.worktree_dir, "~/wt/{task}");
    T_EQ_STR(cfg.branch, "t/{task}");
    T_EQ_INT(cfg.data_class, TT_CLASS_C);
    T_CHECK(!cfg.handoff_commit);
    T_CHECK(cfg.auto_trust);
    T_EQ_INT(cfg.max_handoffs, 5);
    T_EQ_STR(cfg.tmux_socket, "agents");
    T_EQ_INT(cfg.cooldown_unknown, 7200);
    T_EQ_INT(cfg.cooldown_transient, 90);
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void task_value_errors(void) {
    expect_error("[task]\nmax_handoffs = 0\n" MINIMAL, "task.max_handoffs: must be an integer from 1 to 1000");
    expect_error("[task]\nmax_handoffs = \"5\"\n" MINIMAL, "task.max_handoffs: must be an integer from 1 to 1000");
    expect_error("[task]\ndata_class = \"X\"\n" MINIMAL, "task.data_class: must be \"W\" or \"C\"");
    expect_error("[task]\nauto_trust = \"yes\"\n" MINIMAL, "task.auto_trust: must be true or false");
    expect_error("[task]\nbranch = 1\n" MINIMAL, "task.branch: must be a string");
    expect_error("[cooldown]\nunknown = \"soon\"\n" MINIMAL, "cooldown.unknown: \"soon\" is not a duration");
}

static void agent_type_errors(void) {
    expect_error("[agents.a]\nadapter = \"codex\"\nbin = \"x\"\npool = \"p\"\nvendor = \"v\"\n"
                 "data_class = \"W\"\nenv = { A = 1 }\n[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a.env.A: must be a string");
    expect_error("[agents.a]\nadapter = \"codex\"\nbin = \"x\"\npool = \"p\"\nvendor = \"v\"\n"
                 "data_class = \"W\"\nargs = [1]\n[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a.args[0]: must be a string");
    expect_error("[agents.a]\nadapter = \"codex\"\nbin = \"\"\npool = \"p\"\nvendor = \"v\"\n"
                 "data_class = \"W\"\n[ladders]\ndefault = [\"a:m\"]\n",
                 "agents.a.bin: must be a non-empty string");
}

static void bin_home_expansion(void) {
    tt_config cfg;
    tt_str err;
    T_EQ_INT(parse(&cfg,
                   "[agents.a]\nadapter = \"agy\"\nbin = \"~/bin/agy\"\npool = \"p\"\n"
                   "vendor = \"v\"\ndata_class = \"C\"\n[ladders]\ndefault = [\"a:m\"]\n",
                   &err),
             TT_OK);
    T_EQ_STR(cfg.agents[0].bin, "/home/user/bin/agy");
    T_EQ_INT(cfg.agents[0].adapter, TT_ADAPTER_AGY);
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void missing_sections_are_errors(void) {
    expect_error("[ladders]\ndefault = [\"a:m\"]\n", "agents: no agent is defined");
    expect_error(AGENT("a", "codex", "p", "v", "W"), "ladders: no ladder is defined");
    expect_error(AGENT("a", "codex", "p", "v", "W") "[ladders]\ndefault = []\n", "ladders.default: has no rungs");
}

static void load_reads_a_file(void) {
    char path[] = "/tmp/tagteam-config-test.XXXXXX";
    int fd = mkstemp(path);
    T_CHECK(fd >= 0);
    if (fd < 0)
        return;
    FILE *f = fdopen(fd, "w");
    fputs(VALID, f);
    fclose(f);
    tt_config cfg;
    tt_str err;
    tt_str_init(&err);
    T_EQ_INT(tt_config_load(&cfg, path, "/home/user", &err), TT_OK);
    T_EQ_INT(cfg.n_agents, 3);
    tt_config_free(&cfg);
    unlink(path);
    tt_str_clear(&err);
    T_EQ_INT(tt_config_load(&cfg, path, "/home/user", &err), TT_ENOENT);
    T_CONTAINS(tt_str_cstr(&err), "cannot open");
    tt_config_free(&cfg);
    tt_str_free(&err);
}

static void default_path_uses_xdg_then_home(void) {
    char *old_xdg = getenv("XDG_CONFIG_HOME") ? strdup(getenv("XDG_CONFIG_HOME")) : NULL;
    char *old_home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    tt_str s;
    tt_str_init(&s);
    setenv("XDG_CONFIG_HOME", "/xdg", 1);
    T_EQ_INT(tt_config_default_path(&s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "/xdg/tagteam/config.toml");
    tt_str_clear(&s);
    unsetenv("XDG_CONFIG_HOME");
    setenv("HOME", "/h", 1);
    T_EQ_INT(tt_config_default_path(&s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "/h/.config/tagteam/config.toml");
    tt_str_free(&s);
    if (old_xdg != NULL)
        setenv("XDG_CONFIG_HOME", old_xdg, 1);
    if (old_home != NULL)
        setenv("HOME", old_home, 1);
    free(old_xdg);
    free(old_home);
}

static void adapter_names(void) {
    T_EQ_STR(tt_adapter_name(TT_ADAPTER_CLAUDE), "claude");
    T_EQ_STR(tt_adapter_name(TT_ADAPTER_CODEX), "codex");
    T_EQ_STR(tt_adapter_name(TT_ADAPTER_AGY), "agy");
}

void suite_config(void) {
    T_RUN(valid_config_parses_with_defaults);
    T_RUN(agent_fields_and_home_expansion);
    T_RUN(ladder_rungs_resolve);
    T_RUN(unknown_adapter_is_an_error);
    T_RUN(missing_fields_are_errors);
    T_RUN(bad_data_class_is_an_error);
    T_RUN(rung_with_unknown_agent_is_an_error);
    T_RUN(rung_without_model_is_an_error);
    T_RUN(two_accounts_of_one_vendor_in_a_ladder_is_an_error);
    T_RUN(default_ladder_must_exist);
    T_RUN(toml_syntax_error_has_a_line);
    T_RUN(bad_redact_pattern_is_an_error);
    T_RUN(durations);
    T_RUN(pattern_portability);
    T_RUN(class_rule);
    T_RUN(task_tmux_and_cooldown_values);
    T_RUN(task_value_errors);
    T_RUN(agent_type_errors);
    T_RUN(bin_home_expansion);
    T_RUN(missing_sections_are_errors);
    T_RUN(load_reads_a_file);
    T_RUN(default_path_uses_xdg_then_home);
    T_RUN(adapter_names);
}
