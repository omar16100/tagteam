/* test_engine.c: tests for "tagteam -p" with the fake Claude agent.
 * The runner gets the path of the fake agent in TT_FAKE_CLAUDE. */
#include "tagteam/engine.h"
#include "helpers.h"
#include "t.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef struct run {
    int code;
    char *out, *err;
    tt_task task;
    char repo[1024], state[1024], log[1100];
} run;

static int load_config(tt_config *cfg, const char *agent_class) {
    const char *fake = getenv("TT_FAKE_CLAUDE");
    if (fake == NULL)
        return TT_ENOENT;
    tt_str src, err;
    tt_str_init(&src);
    tt_str_init(&err);
    tt_str_appendf(&src,
                   "[task]\nladder = \"main\"\ndata_class = \"C\"\n"
                   "[agents.fake]\nadapter = \"claude\"\nbin = \"%s\"\npool = \"fake\"\n"
                   "vendor = \"fake\"\ndata_class = \"%s\"\n"
                   "[ladders]\nmain = [\"fake:opus\"]\n",
                   fake, agent_class);
    int rc = tt_config_parse(cfg, tt_str_cstr(&src), src.len, "test", "/home/user", &err);
    if (rc != TT_OK)
        fprintf(stderr, "config: %s\n", tt_str_cstr(&err));
    tt_str_free(&src);
    tt_str_free(&err);
    return rc;
}

static run go(const char *mode, const char *prompt, tt_approve approve, int data_class,
              const char *agent_class, bool in_repo) {
    run r;
    memset(&r, 0, sizeof r);
    tt_config cfg;
    if (load_config(&cfg, agent_class) != TT_OK) {
        T_FAIL("TT_FAKE_CLAUDE is not set or the config does not parse");
        r.code = -1;
        return r;
    }
    if (in_repo)
        T_EQ_INT(th_repo(r.repo, sizeof r.repo), 0);
    else
        T_EQ_INT(th_tmpdir(r.repo, sizeof r.repo), 0);
    T_EQ_INT(th_tmpdir(r.state, sizeof r.state), 0);
    snprintf(r.log, sizeof r.log, "%s/fake.log", r.state);
    setenv("FAKE_CLAUDE_MODE", mode, 1);
    setenv("FAKE_CLAUDE_LOG", r.log, 1);
    size_t n_out = 0, n_err = 0;
    FILE *out = open_memstream(&r.out, &n_out);
    FILE *err = open_memstream(&r.err, &n_err);
    tt_run_opts o = {.cfg = &cfg, .dir = r.repo, .prompt = prompt, .data_class = data_class,
                     .approve = approve, .state_dir = r.state, .timeout_ms = 20000, .out = out,
                     .err = err, .task_out = &r.task, .no_wait = true};
    r.code = tt_run_print(&o);
    fclose(out);
    fclose(err);
    unsetenv("FAKE_CLAUDE_MODE");
    unsetenv("FAKE_CLAUDE_LOG");
    tt_config_free(&cfg);
    return r;
}

static void done(run *r) {
    free(r->out);
    free(r->err);
}

static void reply_is_streamed_and_logged(void) {
    run r = go("ok", "Say hello", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_EQ_STR(r.out, "Hello\n");
    T_EQ_STR(r.task.name, "say-hello");
    T_EQ_STR(r.task.branch, "tagteam/say-hello");
    T_EQ_STR(r.task.state, "done");
    /* The worktree is a sibling of the repository, on the task branch. */
    char want[1200];
    snprintf(want, sizeof want, "%s.tagteam/say-hello", r.repo);
    T_EQ_STR(r.task.worktree, want);
    struct stat st;
    T_EQ_INT(stat(r.task.worktree, &st), 0);
    /* The agent got the start request and the prompt, with a session ID. */
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(th_read(r.log, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "--session-id ");
    T_CONTAINS(tt_str_cstr(&s), "--model opus");
    T_CONTAINS(tt_str_cstr(&s), "\"subtype\":\"initialize\"");
    T_CONTAINS(tt_str_cstr(&s), "\"content\":\"Say hello\"");
    /* The conversation log has the prompt and the reply. */
    char path[1200];
    snprintf(path, sizeof path, "%s/conversation.jsonl", r.task.dir);
    tt_str_clear(&s);
    T_EQ_INT(th_read(path, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "\"role\":\"user\"");
    T_CONTAINS(tt_str_cstr(&s), "\"text\":\"Say hello\"");
    T_CONTAINS(tt_str_cstr(&s), "\"role\":\"agent\"");
    T_CONTAINS(tt_str_cstr(&s), "\"rung\":\"fake:opus\"");
    T_CONTAINS(tt_str_cstr(&s), "\"text\":\"Hello\"");
    /* The task record is on disk too. */
    tt_task loaded;
    T_EQ_INT(tt_task_load(r.task.dir, &loaded), TT_OK);
    T_EQ_STR(loaded.state, "done");
    tt_str_free(&s);
    done(&r);
}

static void edit_is_allowed_with_approve_edits(void) {
    run r = go("tool", "Write a file", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.out, "Wrote it");
    T_CONTAINS(r.err, "Write");
    T_CONTAINS(r.err, "allowed");
    char path[1200];
    snprintf(path, sizeof path, "%s/out.txt", r.task.worktree);
    struct stat st;
    T_EQ_INT(stat(path, &st), 0);
    done(&r);
}

static void edit_is_denied_with_approve_none(void) {
    run r = go("tool", "Write a file", TT_APPROVE_NONE, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.out, "Denied");
    T_CONTAINS(r.err, "denied");
    done(&r);
}

static void shell_command_needs_approve_all(void) {
    setenv("FAKE_CLAUDE_TOOL", "Bash", 1);
    run r = go("tool", "Run a command", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.out, "Denied");
    T_CONTAINS(r.err, "[approval] Bash: denied");
    done(&r);
    r = go("tool", "Run a command", TT_APPROVE_ALL, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.out, "Ran it");
    T_CONTAINS(r.err, "[approval] Bash: allowed");
    done(&r);
    unsetenv("FAKE_CLAUDE_TOOL");
}

static void edit_outside_the_worktree_is_denied(void) {
    char outside[1024], target[1100];
    T_EQ_INT(th_tmpdir(outside, sizeof outside), 0);
    snprintf(target, sizeof target, "%s/stolen.txt", outside);
    setenv("FAKE_CLAUDE_PATH", target, 1);
    run r = go("tool", "Write a file", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.out, "Denied");
    T_CONTAINS(r.err, "[approval] Write: denied (outside the task worktree)");
    struct stat st;
    T_CHECK(stat(target, &st) != 0);
    done(&r);
    unsetenv("FAKE_CLAUDE_PATH");
}

static void approve_all_prints_a_warning(void) {
    run r = go("ok", "Say hello", TT_APPROVE_ALL, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_OK);
    T_CONTAINS(r.err, "warning: --approve all allows every tool call");
    done(&r);
}

static void limit_stops_with_exit_3(void) {
    run r = go("limit", "Do work", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_LIMIT);
    T_CONTAINS(r.err, "limit");
    T_CONTAINS(r.err, "five_hour");
    T_EQ_STR(r.task.state, "limit");
    done(&r);
}

static void login_error_stops_with_exit_4(void) {
    run r = go("auth", "Do work", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_AUTH);
    T_CONTAINS(r.err, "Invalid API key");
    done(&r);
}

static void agent_crash_is_an_error(void) {
    run r = go("crash", "Do work", TT_APPROVE_EDITS, -1, "C", true);
    T_EQ_INT(r.code, TT_EXIT_ERROR);
    T_CONTAINS(r.err, "ended");
    T_EQ_STR(r.task.state, "failed");
    done(&r);
}

static void directory_outside_git_is_an_error(void) {
    run r = go("ok", "Say hello", TT_APPROVE_EDITS, -1, "C", false);
    T_EQ_INT(r.code, TT_EXIT_ERROR);
    T_CONTAINS(r.err, "not in a git repository");
    done(&r);
}

static void work_task_needs_a_work_agent(void) {
    run r = go("ok", "Say hello", TT_APPROVE_EDITS, TT_CLASS_W, "C", true);
    T_EQ_INT(r.code, TT_EXIT_ERROR);
    T_CONTAINS(r.err, "data class W");
    done(&r);
}

/* --- handoff tests: fake Claude (fc, pool pa) and fake Codex (fx, pool pb) --- */

typedef struct hrun {
    run r;
    char claude_log[1100], codex_log[1100];
    long seconds;
} hrun;

static hrun go_ladder(const char *ladder, bool no_wait) {
    hrun h;
    memset(&h, 0, sizeof h);
    const char *fc = getenv("TT_FAKE_CLAUDE"), *fx = getenv("TT_FAKE_CODEX");
    if (fc == NULL || fx == NULL) {
        T_FAIL("TT_FAKE_CLAUDE or TT_FAKE_CODEX is not set");
        return h;
    }
    tt_str src, err;
    tt_str_init(&src);
    tt_str_init(&err);
    tt_str_appendf(&src,
                   "[task]\nladder = \"main\"\ndata_class = \"C\"\n"
                   "[cooldown]\ntransient = \"1s\"\nunknown = \"60m\"\n"
                   "[agents.fc]\nadapter = \"claude\"\nbin = \"%s\"\npool = \"pa\"\nvendor = \"va\"\n"
                   "data_class = \"C\"\n"
                   "[agents.fx]\nadapter = \"codex\"\nbin = \"%s\"\npool = \"pb\"\nvendor = \"vb\"\n"
                   "data_class = \"C\"\n"
                   "[ladders]\nmain = [%s]\n",
                   fc, fx, ladder);
    tt_config cfg;
    T_EQ_INT(tt_config_parse(&cfg, tt_str_cstr(&src), src.len, "test", "/home/user", &err), TT_OK);
    T_EQ_INT(th_repo(h.r.repo, sizeof h.r.repo), 0);
    T_EQ_INT(th_tmpdir(h.r.state, sizeof h.r.state), 0);
    snprintf(h.claude_log, sizeof h.claude_log, "%s/claude.log", h.r.state);
    snprintf(h.codex_log, sizeof h.codex_log, "%s/codex.log", h.r.state);
    setenv("FAKE_CLAUDE_LOG", h.claude_log, 1);
    setenv("FAKE_CODEX_LOG", h.codex_log, 1);
    size_t n_out = 0, n_err = 0;
    FILE *out = open_memstream(&h.r.out, &n_out);
    FILE *errf = open_memstream(&h.r.err, &n_err);
    tt_run_opts o = {.cfg = &cfg, .dir = h.r.repo, .prompt = "Do the task", .data_class = -1,
                     .approve = TT_APPROVE_EDITS, .state_dir = h.r.state, .timeout_ms = 20000,
                     .out = out, .err = errf, .task_out = &h.r.task, .no_wait = no_wait};
    time_t t0 = time(NULL);
    h.r.code = tt_run_print(&o);
    h.seconds = (long)(time(NULL) - t0);
    fclose(out);
    fclose(errf);
    tt_config_free(&cfg);
    tt_str_free(&src);
    tt_str_free(&err);
    return h;
}

static void clear_fake_env(void) {
    const char *names[] = {"FAKE_CLAUDE_MODE", "FAKE_CLAUDE_LOG", "FAKE_CLAUDE_LIMIT_ONCE",
                           "FAKE_CLAUDE_LIMIT_MODEL", "FAKE_CLAUDE_LIMIT_TEXT",
                           "FAKE_CLAUDE_RESET_IN", "FAKE_CODEX_MODE", "FAKE_CODEX_LOG",
                           "FAKE_CODEX_RESET_IN", "FAKE_CLAUDE_TOOL", "FAKE_CLAUDE_PATH"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        unsetenv(names[i]);
}

static int count_lines_with(const char *path, const char *needle) {
    tt_str s;
    tt_str_init(&s);
    th_read(path, &s);
    int n = 0;
    for (const char *p = tt_str_cstr(&s); (p = strstr(p, needle)) != NULL; p++)
        n++;
    tt_str_free(&s);
    return n;
}

static void limit_hands_off_from_claude_to_codex(void) {
    clear_fake_env();
    setenv("FAKE_CLAUDE_MODE", "limit", 1);
    hrun h = go_ladder("\"fc:opus\", \"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.out, "Hi from codex");
    T_CONTAINS(h.r.err, "[handoff] fc:opus -> fx:default");
    T_EQ_STR(h.r.task.state, "done");
    char path[1200];
    snprintf(path, sizeof path, "%s/.tagteam/handoff/01.md", h.r.task.worktree);
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(th_read(path, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "from: fc:opus");
    T_CONTAINS(tt_str_cstr(&s), "to: fx:default");
    tt_str_clear(&s);
    T_EQ_INT(th_read(h.codex_log, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "Read .tagteam/handoff/01.md first.");
    tt_str_clear(&s);
    snprintf(path, sizeof path, "%s/pools.json", h.r.state);
    T_EQ_INT(th_read(path, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "\"pool\":\t\"pa\"");
    tt_str_free(&s);
    done(&h.r);
    clear_fake_env();
}

static void all_blocked_with_no_wait_exits_3(void) {
    clear_fake_env();
    setenv("FAKE_CLAUDE_MODE", "limit", 1);
    setenv("FAKE_CODEX_MODE", "limit", 1);
    hrun h = go_ladder("\"fc:opus\", \"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_LIMIT);
    T_CONTAINS(h.r.err, "[wait] all rungs are blocked until");
    T_EQ_STR(h.r.task.state, "limit");
    done(&h.r);
    clear_fake_env();
}

static void waits_for_the_earliest_reset_then_continues(void) {
    clear_fake_env();
    char marker[1100], dir[1024];
    T_EQ_INT(th_tmpdir(dir, sizeof dir), 0);
    snprintf(marker, sizeof marker, "%s/limited-once", dir);
    setenv("FAKE_CLAUDE_MODE", "limit", 1);
    setenv("FAKE_CLAUDE_LIMIT_ONCE", marker, 1);
    setenv("FAKE_CLAUDE_RESET_IN", "2", 1);
    setenv("FAKE_CODEX_MODE", "limit", 1);
    setenv("FAKE_CODEX_RESET_IN", "600", 1);
    hrun h = go_ladder("\"fc:opus\", \"fx:default\"", false);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.err, "[wait] all rungs are blocked until");
    T_CONTAINS(h.r.out, "Hello");
    T_CHECK(h.seconds >= 1);
    T_EQ_INT(count_lines_with(h.claude_log, "argv:"), 2);
    done(&h.r);
    clear_fake_env();
}

static void model_limit_resumes_the_same_agent(void) {
    clear_fake_env();
    setenv("FAKE_CLAUDE_MODE", "limit", 1);
    setenv("FAKE_CLAUDE_LIMIT_MODEL", "fable", 1);
    setenv("FAKE_CLAUDE_LIMIT_TEXT", "You've hit your Fable limit \xc2\xb7 resets 3am (UTC)", 1);
    hrun h = go_ladder("\"fc:fable\", \"fc:opus\", \"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.out, "Hello");
    T_CONTAINS(h.r.err, "[handoff] fc:fable -> fc:opus");
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(th_read(h.claude_log, &s), 0);
    /* The second run resumes the session of the first run with Opus. */
    const char *second = strstr(strstr(tt_str_cstr(&s), "argv:") + 1, "argv:");
    T_CHECK(second != NULL);
    if (second != NULL) {
        T_CONTAINS(second, "--resume ");
        T_CONTAINS(second, "--model opus");
    }
    T_EQ_INT(count_lines_with(h.codex_log, "argv:"), 0);
    tt_str_free(&s);
    done(&h.r);
    clear_fake_env();
}

static void codex_edit_inside_the_worktree_is_allowed(void) {
    clear_fake_env();
    setenv("FAKE_CODEX_MODE", "file", 1);
    hrun h = go_ladder("\"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.out, "Wrote codex.txt");
    T_CONTAINS(h.r.err, "[approval] fileChange: allowed");
    char path[1200];
    snprintf(path, sizeof path, "%s/codex.txt", h.r.task.worktree);
    struct stat st;
    T_EQ_INT(stat(path, &st), 0);
    done(&h.r);
    clear_fake_env();
}

static void codex_write_grant_is_denied(void) {
    clear_fake_env();
    setenv("FAKE_CODEX_MODE", "file", 1);
    setenv("FAKE_CODEX_GRANT_ROOT", "/", 1);
    hrun h = go_ladder("\"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.out, "Declined");
    T_CONTAINS(h.r.err, "[approval] fileChange: denied (asks for a write grant for the session)");
    char path[1200];
    snprintf(path, sizeof path, "%s/codex.txt", h.r.task.worktree);
    struct stat st;
    T_CHECK(stat(path, &st) != 0);
    done(&h.r);
    unsetenv("FAKE_CODEX_GRANT_ROOT");
    clear_fake_env();
}

static void login_error_breaks_the_rung_and_hands_off(void) {
    clear_fake_env();
    setenv("FAKE_CLAUDE_MODE", "auth", 1);
    hrun h = go_ladder("\"fc:opus\", \"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.err, "[auth]");
    T_CONTAINS(h.r.err, "[handoff] fc:opus -> fx:default");
    T_CONTAINS(h.r.out, "Hi from codex");
    done(&h.r);
    clear_fake_env();
}

static void temporary_errors_retry_then_break_the_rung(void) {
    clear_fake_env();
    setenv("FAKE_CLAUDE_MODE", "transient", 1);
    hrun h = go_ladder("\"fc:opus\", \"fx:default\"", true);
    T_EQ_INT(h.r.code, TT_EXIT_OK);
    T_CONTAINS(h.r.err, "[retry] fc:opus");
    T_CONTAINS(h.r.err, "[handoff] fc:opus -> fx:default");
    T_EQ_INT(count_lines_with(h.claude_log, "argv:"), 3);
    T_CONTAINS(h.r.out, "Hi from codex");
    done(&h.r);
    clear_fake_env();
}

static void approve_names(void) {
    tt_approve a;
    T_EQ_INT(tt_parse_approve("none", &a), TT_OK);
    T_EQ_INT(a, TT_APPROVE_NONE);
    T_EQ_INT(tt_parse_approve("edits", &a), TT_OK);
    T_EQ_INT(a, TT_APPROVE_EDITS);
    T_EQ_INT(tt_parse_approve("all", &a), TT_OK);
    T_EQ_INT(a, TT_APPROVE_ALL);
    T_EQ_INT(tt_parse_approve("some", &a), TT_EINVAL);
}

void suite_engine(void) {
    T_RUN(reply_is_streamed_and_logged);
    T_RUN(edit_is_allowed_with_approve_edits);
    T_RUN(edit_is_denied_with_approve_none);
    T_RUN(shell_command_needs_approve_all);
    T_RUN(edit_outside_the_worktree_is_denied);
    T_RUN(approve_all_prints_a_warning);
    T_RUN(limit_stops_with_exit_3);
    T_RUN(login_error_stops_with_exit_4);
    T_RUN(agent_crash_is_an_error);
    T_RUN(directory_outside_git_is_an_error);
    T_RUN(work_task_needs_a_work_agent);
    T_RUN(approve_names);
    T_RUN(limit_hands_off_from_claude_to_codex);
    T_RUN(all_blocked_with_no_wait_exits_3);
    T_RUN(waits_for_the_earliest_reset_then_continues);
    T_RUN(model_limit_resumes_the_same_agent);
    T_RUN(codex_edit_inside_the_worktree_is_allowed);
    T_RUN(codex_write_grant_is_denied);
    T_RUN(login_error_breaks_the_rung_and_hands_off);
    T_RUN(temporary_errors_retry_then_break_the_rung);
}
