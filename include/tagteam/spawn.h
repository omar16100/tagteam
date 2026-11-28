/* spawn.h: start child processes with pipes, without a shell.
 *
 * Each child gets its own process group, the default action for the usual
 * signals, an empty signal mask and no file descriptors of the parent other
 * than its stdin, stdout and stderr.
 */
#ifndef TAGTEAM_SPAWN_H
#define TAGTEAM_SPAWN_H

#include "tagteam/util.h"

#include <stdbool.h>
#include <sys/types.h>

typedef struct tt_spawn_opts {
    const char *const *argv; /* argv[0] is found through PATH */
    const char *const *envp; /* NULL: the environment of tagteam */
    const char *cwd;         /* NULL: the current directory */
    bool pipe_stdin;         /* false: stdin is /dev/null */
} tt_spawn_opts;

typedef struct tt_proc {
    pid_t pid;  /* also the process group ID; 0 after the wait */
    int in_fd;  /* write end of the child stdin, or -1 */
    int out_fd; /* read end of the child stdout (non-blocking), or -1 */
    int err_fd; /* read end of the child stderr (non-blocking), or -1 */
} tt_proc;

int tt_spawn(const tt_spawn_opts *opts, tt_proc *proc);

/* Close the stdin pipe, so the child reads end of file. */
void tt_proc_close_stdin(tt_proc *proc);

/* Wait up to timeout_ms (-1: no limit) for the child to end. exit_code gets
 * the exit status, or 128 + the signal number. TT_ETIMEOUT if it runs on. */
int tt_proc_wait(tt_proc *proc, int timeout_ms, int *exit_code);

/* Send SIGTERM to the process group, wait up to grace_ms, then SIGKILL.
 * Collect the child and close all pipes. */
int tt_proc_kill(tt_proc *proc, int grace_ms, int *exit_code);

/* Close the pipes. Does not wait for the child. */
void tt_proc_close(tt_proc *proc);

/* Run a short command, collect stdout and stderr together (at most
 * max_output bytes), and wait for the end. TT_ETIMEOUT if it runs longer
 * than timeout_ms; then the process group is killed. */
int tt_run_capture(const tt_spawn_opts *opts, int timeout_ms, size_t max_output,
                   tt_str *output, int *exit_code);

/* The same, but stdout goes to out and stderr to err (each at most
 * max_output bytes). out and err can be the same buffer. */
int tt_run_split(const tt_spawn_opts *opts, int timeout_ms, size_t max_output,
                 tt_str *out, tt_str *err, int *exit_code);

#endif
