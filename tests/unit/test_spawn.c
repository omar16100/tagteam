/* test_spawn.c: tests for the process runner. They start /bin/sh children. */
#include "tagteam/spawn.h"
#include "t.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int sh(const char *script, const char *cwd, const char *const *envp,
              int timeout_ms, tt_str *out, int *code) {
    const char *argv[] = {"/bin/sh", "-c", script, NULL};
    tt_spawn_opts o = {argv, envp, cwd, false};
    tt_str_clear(out);
    return tt_run_capture(&o, timeout_ms, 1u << 16, out, code);
}

static void capture_output_and_exit_code(void) {
    tt_str out;
    int code = -1;
    tt_str_init(&out);
    T_EQ_INT(sh("echo hello; echo err >&2; exit 3", NULL, NULL, 5000, &out, &code), TT_OK);
    T_EQ_INT(code, 3);
    T_CONTAINS(tt_str_cstr(&out), "hello\n");
    T_CONTAINS(tt_str_cstr(&out), "err\n");
    tt_str_free(&out);
}

static void split_keeps_stdout_and_stderr_apart(void) {
    const char *argv[] = {"/bin/sh", "-c", "echo out; echo err >&2; echo out2", NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    tt_str out, err;
    int code = -1;
    tt_str_init(&out);
    tt_str_init(&err);
    T_EQ_INT(tt_run_split(&o, 5000, 4096, &out, &err, &code), TT_OK);
    T_EQ_INT(code, 0);
    T_EQ_STR(tt_str_cstr(&out), "out\nout2\n");
    T_EQ_STR(tt_str_cstr(&err), "err\n");
    tt_str_free(&out);
    tt_str_free(&err);
}

static void path_lookup_works(void) {
    const char *argv[] = {"echo", "via-path", NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    tt_str out;
    int code = -1;
    tt_str_init(&out);
    T_EQ_INT(tt_run_capture(&o, 5000, 4096, &out, &code), TT_OK);
    T_EQ_INT(code, 0);
    T_EQ_STR(tt_str_cstr(&out), "via-path\n");
    tt_str_free(&out);
}

static void missing_binary_fails(void) {
    const char *argv[] = {"tagteam-no-such-binary-x", NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    tt_str out;
    int code = 0;
    tt_str_init(&out);
    int rc = tt_run_capture(&o, 5000, 4096, &out, &code);
    T_CHECK(rc == TT_ESPAWN || (rc == TT_OK && code == 127));
    tt_str_free(&out);
}

static void cwd_and_env_are_used(void) {
    tt_str out;
    int code = -1;
    const char *envp[] = {"TT_TEST_VALUE=42", "PATH=/usr/bin:/bin", NULL};
    tt_str_init(&out);
    T_EQ_INT(sh("cd -P . && pwd -P; echo \"v=$TT_TEST_VALUE\"", "/", envp, 5000, &out, &code), TT_OK);
    T_EQ_INT(code, 0);
    T_EQ_STR(tt_str_cstr(&out), "/\nv=42\n");
    tt_str_free(&out);
}

static void timeout_kills_the_child(void) {
    tt_str out;
    int code = 0;
    tt_str_init(&out);
    long t0 = now_ms();
    T_EQ_INT(sh("sleep 20", NULL, NULL, 200, &out, &code), TT_ETIMEOUT);
    T_CHECK(now_ms() - t0 < 3000);
    tt_str_free(&out);
}

static void child_gets_default_sigpipe(void) {
    tt_str out;
    int code = 0;
    void (*old)(int) = signal(SIGPIPE, SIG_IGN);
    tt_str_init(&out);
    T_EQ_INT(sh("kill -PIPE $$; echo alive", NULL, NULL, 5000, &out, &code), TT_OK);
    T_EQ_INT(code, 128 + SIGPIPE);
    T_CHECK(strstr(tt_str_cstr(&out), "alive") == NULL);
    tt_str_free(&out);
    signal(SIGPIPE, old);
}

static void parent_descriptors_are_not_inherited(void) {
    int fd = open("/dev/null", O_RDONLY); /* no O_CLOEXEC on purpose */
    T_CHECK(fd > 2);
    char script[128];
    snprintf(script, sizeof script, "if [ -e /dev/fd/%d ]; then echo open; else echo closed; fi", fd);
    tt_str out;
    int code = -1;
    tt_str_init(&out);
    T_EQ_INT(sh(script, NULL, NULL, 5000, &out, &code), TT_OK);
    T_EQ_STR(tt_str_cstr(&out), "closed\n");
    tt_str_free(&out);
    close(fd);
}

static void stdin_pipe_round_trip(void) {
    const char *argv[] = {"/bin/cat", NULL};
    tt_spawn_opts o = {argv, NULL, NULL, true};
    tt_proc p;
    T_EQ_INT(tt_spawn(&o, &p), TT_OK);
    T_EQ_INT(write(p.in_fd, "ping\n", 5), 5);
    tt_proc_close_stdin(&p);
    char buf[16] = {0};
    size_t got = 0;
    long t0 = now_ms();
    while (got < 5 && now_ms() - t0 < 3000) {
        struct pollfd pfd = {p.out_fd, POLLIN, 0};
        if (poll(&pfd, 1, 100) > 0) {
            ssize_t n = read(p.out_fd, buf + got, sizeof buf - 1 - got);
            if (n > 0)
                got += (size_t)n;
        }
    }
    T_EQ_STR(buf, "ping\n");
    int code = -1;
    T_EQ_INT(tt_proc_wait(&p, 3000, &code), TT_OK);
    T_EQ_INT(code, 0);
    tt_proc_close(&p);
}

static void kill_stops_the_process_group(void) {
    const char *argv[] = {"/bin/sh", "-c", "sleep 30 & echo $!; wait", NULL};
    tt_spawn_opts o = {argv, NULL, NULL, false};
    tt_proc p;
    T_EQ_INT(tt_spawn(&o, &p), TT_OK);
    char buf[32] = {0};
    size_t got = 0;
    long t0 = now_ms();
    while (strchr(buf, '\n') == NULL && now_ms() - t0 < 3000) {
        struct pollfd pfd = {p.out_fd, POLLIN, 0};
        if (poll(&pfd, 1, 100) > 0) {
            ssize_t n = read(p.out_fd, buf + got, sizeof buf - 1 - got);
            if (n > 0)
                got += (size_t)n;
        }
    }
    pid_t grandchild = (pid_t)atoi(buf);
    T_CHECK(grandchild > 0);
    int code = 0;
    T_EQ_INT(tt_proc_kill(&p, 500, &code), TT_OK);
    T_EQ_INT(code, 128 + SIGTERM);
    T_EQ_INT(p.pid, 0);
    int gone = 0;
    for (int i = 0; i < 50 && !gone; i++) {
        if (grandchild > 0 && kill(grandchild, 0) != 0 && errno == ESRCH)
            gone = 1;
        else
            usleep(20000);
    }
    T_CHECK(gone);
}

void suite_spawn(void) {
    T_RUN(capture_output_and_exit_code);
    T_RUN(split_keeps_stdout_and_stderr_apart);
    T_RUN(path_lookup_works);
    T_RUN(missing_binary_fails);
    T_RUN(cwd_and_env_are_used);
    T_RUN(timeout_kills_the_child);
    T_RUN(child_gets_default_sigpipe);
    T_RUN(parent_descriptors_are_not_inherited);
    T_RUN(stdin_pipe_round_trip);
    T_RUN(kill_stops_the_process_group);
}
