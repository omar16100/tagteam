/* spawn.c: posix_spawn with pipes, a new process group, default signals and
 * no inherited descriptors. No shell is used. */
#include "tagteam/spawn.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <AvailabilityMacros.h>
#endif

extern char **environ;

/* POSIX 2024 names the call posix_spawn_file_actions_addchdir. macOS 26
 * deprecates the older _np name; glibc has only the _np name today. */
static int add_chdir(posix_spawn_file_actions_t *fa, const char *dir) {
#if defined(__APPLE__) && defined(MAC_OS_VERSION_26_0) && MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_VERSION_26_0
    return posix_spawn_file_actions_addchdir(fa, dir);
#else
    return posix_spawn_file_actions_addchdir_np(fa, dir);
#endif
}

static const int DEFAULT_SIGNALS[] = {
    SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD, SIGTSTP, SIGTTIN, SIGTTOU, SIGALRM, SIGUSR1, SIGUSR2,
};

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void close_fd(int *fd) {
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static int make_pipe(int fds[2]) {
    if (pipe(fds) != 0)
        return TT_EIO;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return TT_OK;
}

static void set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0)
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int exit_code_of(int status) {
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 255;
}

int tt_spawn(const tt_spawn_opts *opts, tt_proc *proc) {
    proc->pid = 0;
    proc->in_fd = proc->out_fd = proc->err_fd = -1;
    if (opts->argv == NULL || opts->argv[0] == NULL)
        return TT_EINVAL;

    int in[2] = {-1, -1}, out[2] = {-1, -1}, err[2] = {-1, -1};
    int rc = TT_OK;
    if ((opts->pipe_stdin && make_pipe(in) != TT_OK) || make_pipe(out) != TT_OK ||
        make_pipe(err) != TT_OK) {
        rc = TT_EIO;
        goto fail_pipes;
    }

    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&attr);

    if (opts->pipe_stdin)
        posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    else
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
#if defined(__linux__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif
    if (opts->cwd != NULL)
        add_chdir(&fa, opts->cwd);

    sigset_t mask, def;
    sigemptyset(&mask);
    sigemptyset(&def);
    for (size_t i = 0; i < sizeof DEFAULT_SIGNALS / sizeof DEFAULT_SIGNALS[0]; i++)
        sigaddset(&def, DEFAULT_SIGNALS[i]);
    posix_spawnattr_setsigmask(&attr, &mask);
    posix_spawnattr_setsigdefault(&attr, &def);
    posix_spawnattr_setpgroup(&attr, 0);
    short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setflags(&attr, flags);

    char *const *argv = (char *const *)(void *)opts->argv;
    char *const *envp = opts->envp != NULL ? (char *const *)(void *)opts->envp : environ;
    pid_t pid = 0;
    int sp = strchr(opts->argv[0], '/') != NULL
                 ? posix_spawn(&pid, opts->argv[0], &fa, &attr, argv, envp)
                 : posix_spawnp(&pid, opts->argv[0], &fa, &attr, argv, envp);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    if (sp != 0) {
        rc = TT_ESPAWN;
        goto fail_pipes;
    }

    close_fd(&in[0]);
    close_fd(&out[1]);
    close_fd(&err[1]);
    set_nonblock(out[0]);
    set_nonblock(err[0]);
    proc->pid = pid;
    proc->in_fd = in[1];
    proc->out_fd = out[0];
    proc->err_fd = err[0];
    return TT_OK;

fail_pipes:
    close_fd(&in[0]);
    close_fd(&in[1]);
    close_fd(&out[0]);
    close_fd(&out[1]);
    close_fd(&err[0]);
    close_fd(&err[1]);
    return rc;
}

void tt_proc_close_stdin(tt_proc *proc) {
    close_fd(&proc->in_fd);
}

void tt_proc_close(tt_proc *proc) {
    close_fd(&proc->in_fd);
    close_fd(&proc->out_fd);
    close_fd(&proc->err_fd);
}

int tt_proc_wait(tt_proc *proc, int timeout_ms, int *exit_code) {
    if (proc->pid <= 0)
        return TT_ESTATE;
    long deadline = timeout_ms < 0 ? 0 : now_ms() + timeout_ms;
    for (;;) {
        int status = 0;
        pid_t r = waitpid(proc->pid, &status, timeout_ms < 0 ? 0 : WNOHANG);
        if (r == proc->pid) {
            if (exit_code != NULL)
                *exit_code = exit_code_of(status);
            proc->pid = 0;
            return TT_OK;
        }
        if (r < 0 && errno != EINTR)
            return TT_EIO;
        if (timeout_ms >= 0 && now_ms() >= deadline)
            return TT_ETIMEOUT;
        if (timeout_ms >= 0)
            sleep_ms(10);
    }
}

int tt_proc_kill(tt_proc *proc, int grace_ms, int *exit_code) {
    tt_proc_close_stdin(proc);
    int code = 0, rc = TT_OK;
    if (proc->pid > 0) {
        pid_t group = proc->pid;
        kill(-group, SIGTERM);
        if (tt_proc_wait(proc, grace_ms, &code) == TT_ETIMEOUT) {
            kill(-group, SIGKILL);
            rc = tt_proc_wait(proc, -1, &code);
        }
        /* Members of the group that ignore SIGTERM must also end. */
        kill(-group, SIGKILL);
    }
    if (exit_code != NULL)
        *exit_code = code;
    tt_proc_close(proc);
    return rc;
}

static void drain(int *fd, tt_str *output, size_t max_output) {
    char buf[4096];
    for (;;) {
        ssize_t n = read(*fd, buf, sizeof buf);
        if (n > 0) {
            size_t room = output->len < max_output ? max_output - output->len : 0;
            size_t keep = (size_t)n < room ? (size_t)n : room;
            if (keep > 0)
                tt_str_append(output, buf, keep);
            continue;
        }
        if (n == 0)
            close_fd(fd);
        return; /* n < 0: EAGAIN or an error */
    }
}

int tt_run_capture(const tt_spawn_opts *opts, int timeout_ms, size_t max_output,
                   tt_str *output, int *exit_code) {
    return tt_run_split(opts, timeout_ms, max_output, output, output, exit_code);
}

int tt_run_split(const tt_spawn_opts *opts, int timeout_ms, size_t max_output,
                 tt_str *out, tt_str *err, int *exit_code) {
    tt_spawn_opts o = *opts;
    o.pipe_stdin = false;
    tt_proc p;
    int rc = tt_spawn(&o, &p);
    if (rc != TT_OK)
        return rc;
    long deadline = now_ms() + timeout_ms;
    while (p.out_fd >= 0 || p.err_fd >= 0) {
        long left = deadline - now_ms();
        if (left <= 0) {
            tt_proc_kill(&p, 200, exit_code);
            return TT_ETIMEOUT;
        }
        struct pollfd pfd[2] = {{p.out_fd, POLLIN, 0}, {p.err_fd, POLLIN, 0}};
        int n = poll(pfd, 2, (int)(left < 100 ? left : 100));
        if (n < 0 && errno != EINTR)
            break;
        if (p.out_fd >= 0)
            drain(&p.out_fd, out, max_output);
        if (p.err_fd >= 0)
            drain(&p.err_fd, err, max_output);
    }
    long left = deadline - now_ms();
    rc = tt_proc_wait(&p, left > 0 ? (int)left : 0, exit_code);
    if (rc == TT_ETIMEOUT) {
        tt_proc_kill(&p, 200, exit_code);
        return TT_ETIMEOUT;
    }
    tt_proc_close(&p);
    return rc;
}
