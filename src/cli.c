/* cli.c: command dispatch. Each command returns an exit code. */
#include "tagteam/cli.h"

#include <string.h>

static const char USAGE[] =
    "usage: tagteam <command> [options]\n"
    "\n"
    "commands:\n"
    "  version   print the version\n"
    "  help      print this text\n";

int tt_cli_main(int argc, char **argv, FILE *out, FILE *err) {
    if (argc < 2) {
        fputs(USAGE, err);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        fprintf(out, "tagteam %s\n", TT_VERSION);
        return 0;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        fputs(USAGE, out);
        return 0;
    }
    fprintf(err, "tagteam: unknown command \"%s\"\n\n", cmd);
    fputs(USAGE, err);
    return 2;
}
