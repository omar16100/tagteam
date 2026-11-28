/* helpers.h: shared helpers for the unit tests. */
#ifndef TAGTEAM_TEST_HELPERS_H
#define TAGTEAM_TEST_HELPERS_H

#include "tagteam/util.h"

#include <stddef.h>

/* Run a shell script; out gets stdout and stderr. Returns the exit code, or -1. */
int th_sh(const char *script, tt_str *out);

/* Make a git repository with one commit in a new temporary directory.
 * repo gets its resolved path (".../app"). Returns 0 on success. */
int th_repo(char *repo, size_t size);

/* Make a new temporary directory; returns its resolved path in dir. */
int th_tmpdir(char *dir, size_t size);

/* Read a whole file into out. Returns 0 on success. */
int th_read(const char *path, tt_str *out);

#endif
