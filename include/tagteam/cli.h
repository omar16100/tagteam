/* cli.h: the command-line entry point. main() only calls tt_cli_main(). */
#ifndef TAGTEAM_CLI_H
#define TAGTEAM_CLI_H

#include <stdio.h>

#define TT_VERSION "0.0.1"

/* Run one command. Returns the process exit code: 0 for success, 1 for a
 * failed command, 2 for a usage error. */
int tt_cli_main(int argc, char **argv, FILE *out, FILE *err);

#endif
