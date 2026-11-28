/* main.c: the program entry. Only main() ends the process. */
#include "tagteam/cli.h"

#include <stdio.h>

int main(int argc, char **argv) {
    return tt_cli_main(argc, argv, stdout, stderr);
}
