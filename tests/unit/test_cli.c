/* test_cli.c: tests for the command dispatch. */
#include "tagteam/cli.h"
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
    T_CONTAINS(r.out, "usage: tagteam <command>");
    done(&r);
}

static void no_command_is_a_usage_error(void) {
    char *argv[] = {"tagteam", NULL};
    cli_result r = run(1, argv);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "usage: tagteam <command>");
    done(&r);
}

static void unknown_command_is_a_usage_error(void) {
    char *argv[] = {"tagteam", "frobnicate", NULL};
    cli_result r = run(2, argv);
    T_EQ_INT(r.code, 2);
    T_CONTAINS(r.err, "unknown command \"frobnicate\"");
    done(&r);
}

void suite_cli(void) {
    T_RUN(version_prints_the_version);
    T_RUN(help_prints_usage);
    T_RUN(no_command_is_a_usage_error);
    T_RUN(unknown_command_is_a_usage_error);
}
