/* test_cli.c: tests for the command dispatch. */
#include "tagteam/cli.h"
#include "helpers.h"
#include "t.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct cli_result {
    int code;
    char *out;
    char *err;
} cli_result;

static cli_result run(int argc, char **argv) {
    cli_result r = {0, NULL, NULL};
    size_t n_out = 0, n_err = 0;
    FILE *out = open_memstream(&r.out, &n_out);
    FILE *err = open_memstream(&r.err, &n_err);
    r.code = tt_cli_main(argc, argv, out, err);
    fclose(out);
    fclose(err);
    return r;
}

static void done(cli_result *r) {
    free(r->out);
    free(r->err);
}

static void version_prints_the_version(void) {
    char *argv[] = {"tagteam", "version", NULL};
    cli_result r = run(2, argv);
    T_EQ_INT(r.code, 0);
    T_EQ_STR(r.out, "tagteam " TT_VERSION "\n");
    done(&r);
}

static void help_prints_usage(void) {
    char *argv[] = {"tagteam", "help", NULL};
    cli_result r = run(2, argv);
    T_EQ_INT(r.code, 0);
    T_CONTAINS(r.out, "usage: tagteam [options] [prompt]");
    done(&r);
}

static void no_command_is_a_usage_error(void) {
    char *argv[] = {"tagteam", NULL};
    cli_result r = run(1, argv);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "usage: tagteam [options] [prompt]");
    done(&r);
}

static void unknown_option_is_a_usage_error(void) {
    char *argv[] = {"tagteam", "--frobnicate", NULL};
    cli_result r = run(2, argv);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "unknown option \"--frobnicate\"");
    done(&r);
}

/* A config file that uses the fake agent, in a new temporary directory. */
static void fake_config(char *path, size_t size) {
    char dir[1024];
    T_EQ_INT(th_tmpdir(dir, sizeof dir), 0);
    snprintf(path, size, "%s/config.toml", dir);
    FILE *f = fopen(path, "w");
    T_CHECK(f != NULL);
    if (f == NULL)
        return;
    fprintf(f,
            "[task]\nladder = \"main\"\ndata_class = \"C\"\n"
            "[agents.fake]\nadapter = \"claude\"\nbin = \"%s\"\npool = \"fake\"\n"
            "vendor = \"fake\"\ndata_class = \"C\"\n[ladders]\nmain = [\"fake:default\"]\n",
            getenv("TT_FAKE_CLAUDE") != NULL ? getenv("TT_FAKE_CLAUDE") : "missing");
    fclose(f);
}

static void print_mode_runs_a_task(void) {
    char config[1100], repo[1024], state[1024];
    fake_config(config, sizeof config);
    T_EQ_INT(th_repo(repo, sizeof repo), 0);
    T_EQ_INT(th_tmpdir(state, sizeof state), 0);
    setenv("XDG_STATE_HOME", state, 1);
    char *argv[] = {"tagteam", "-p", "--config", config, "-C", repo, "-n", "greet",
                    "Say", "hello", NULL};
    cli_result r = run(10, argv);
    T_EQ_INT(r.code, 0);
    T_EQ_STR(r.out, "Hello\n");
    char task[1100];
    snprintf(task, sizeof task, "%s/tagteam/tasks/greet/task.json", state);
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(th_read(task, &s), 0);
    T_CONTAINS(tt_str_cstr(&s), "\"state\":\t\"done\"");
    tt_str_free(&s);
    unsetenv("XDG_STATE_HOME");
    done(&r);
}

static void no_wait_exits_3_at_a_limit(void) {
    char config[1100], repo[1024], state[1024];
    fake_config(config, sizeof config);
    T_EQ_INT(th_repo(repo, sizeof repo), 0);
    T_EQ_INT(th_tmpdir(state, sizeof state), 0);
    setenv("XDG_STATE_HOME", state, 1);
    setenv("FAKE_CLAUDE_MODE", "limit", 1);
    char *argv[] = {"tagteam", "-p", "--no-wait", "--config", config, "-C", repo, "x", NULL};
    cli_result r = run(8, argv);
    T_EQ_INT(r.code, 3);
    T_CONTAINS(r.err, "[wait] all rungs are blocked until");
    unsetenv("FAKE_CLAUDE_MODE");
    unsetenv("XDG_STATE_HOME");
    done(&r);
}

static void print_mode_usage_errors(void) {
    char *bad_approve[] = {"tagteam", "-p", "--approve", "some", "x", NULL};
    cli_result r = run(5, bad_approve);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "--approve must be none, edits or all");
    done(&r);
    char *bad_class[] = {"tagteam", "-p", "--class", "X", "x", NULL};
    r = run(5, bad_class);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "--class must be W or C");
    done(&r);
    char *bad_option[] = {"tagteam", "-p", "--frob", "x", NULL};
    r = run(4, bad_option);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "unknown option \"--frob\"");
    done(&r);
    char *no_value[] = {"tagteam", "-p", "-C", NULL};
    r = run(3, no_value);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "-C needs a value");
    done(&r);
}

static void missing_config_file_is_an_error(void) {
    char *argv[] = {"tagteam", "-p", "--config", "/nonexistent/tagteam.toml", "x", NULL};
    cli_result r = run(5, argv);
    T_EQ_INT(r.code, 1);
    T_CONTAINS(r.err, "cannot open");
    done(&r);
}

static void chat_ui_is_not_ready(void) {
    char *argv[] = {"tagteam", "Add", "login", NULL};
    cli_result r = run(3, argv);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "use -p");
    done(&r);
}

void suite_cli(void) {
    T_RUN(print_mode_runs_a_task);
    T_RUN(no_wait_exits_3_at_a_limit);
    T_RUN(print_mode_usage_errors);
    T_RUN(missing_config_file_is_an_error);
    T_RUN(chat_ui_is_not_ready);
    T_RUN(version_prints_the_version);
    T_RUN(help_prints_usage);
    T_RUN(no_command_is_a_usage_error);
    T_RUN(unknown_option_is_a_usage_error);
}
