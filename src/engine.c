/* engine.c: run one task turn in print mode ("tagteam -p").
 *
 * Steps: find the repository, choose the first rung that the data class
 * allows, make the task (state directory, worktree, branch), start the agent
 * in the worktree, send the start request and the prompt, and handle the
 * events until the turn ends.
 */
#include "tagteam/engine.h"

#include "tagteam/claude.h"
#include "tagteam/git.h"
#include "tagteam/lines.h"
#include "tagteam/pathcheck.h"
#include "tagteam/spawn.h"

#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_LINE (8u << 20)
#define STDERR_TAIL 600

int tt_parse_approve(const char *s, tt_approve *out) {
    if (strcmp(s, "none") == 0)
        *out = TT_APPROVE_NONE;
    else if (strcmp(s, "edits") == 0)
        *out = TT_APPROVE_EDITS;
    else if (strcmp(s, "all") == 0)
        *out = TT_APPROVE_ALL;
    else
        return TT_EINVAL;
    return TT_OK;
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s != NULL ? s + 1 : path;
}

/* Make the task: a unique name, the state directory, the worktree on a new
 * branch, and task.json. */
static int make_task(const tt_run_opts *o, const char *state_dir, const char *root,
                     tt_data_class cls, const char *ladder, tt_task *t) {
    const tt_config *cfg = o->cfg;
    memset(t, 0, sizeof *t);
    char want[TT_NAME_MAX];
    if (o->name != NULL)
        tt_copy(want, sizeof want, o->name);
    else
        tt_task_slug(o->prompt, want, sizeof want);
    if (tt_task_unique_name(state_dir, want, t->name, sizeof t->name) != TT_OK) {
        fprintf(o->err, "tagteam: no free task name for \"%s\"\n", want);
        return TT_ESTATE;
    }
    snprintf(t->dir, sizeof t->dir, "%s/tasks/%s", state_dir, t->name);
    if (tt_mkdirs(t->dir, 0700) != TT_OK) {
        fprintf(o->err, "tagteam: cannot make %s\n", t->dir);
        return TT_EIO;
    }

    tt_str rel, branch, head, err;
    tt_str_init(&rel);
    tt_str_init(&branch);
    tt_str_init(&head);
    tt_str_init(&err);
    int rc = tt_expand_template(cfg->worktree_dir, base_name(root), t->name, &rel);
    if (rc == TT_OK)
        rc = tt_expand_template(cfg->branch, base_name(root), t->name, &branch);
    if (rc != TT_OK) {
        fprintf(o->err, "tagteam: task.worktree_dir or task.branch has an unknown {name}\n");
        goto out;
    }
    /* Resolve the parent directory, so the record has a clean path. */
    char raw[TT_PATH_MAX], parent[TT_PATH_MAX], real[PATH_MAX];
    if (tt_str_cstr(&rel)[0] == '/')
        snprintf(raw, sizeof raw, "%s", tt_str_cstr(&rel));
    else
        snprintf(raw, sizeof raw, "%s/%s", root, tt_str_cstr(&rel));
    tt_copy(parent, sizeof parent, raw);
    char *slash = strrchr(parent, '/');
    if (slash == NULL || slash == parent) {
        rc = TT_EINVAL;
        goto out;
    }
    *slash = '\0';
    if (tt_mkdirs(parent, 0755) != TT_OK || realpath(parent, real) == NULL) {
        fprintf(o->err, "tagteam: cannot make %s\n", parent);
        rc = TT_EIO;
        goto out;
    }
    snprintf(t->worktree, sizeof t->worktree, "%s/%s", real, base_name(raw));
    if (access(t->worktree, F_OK) == 0) {
        fprintf(o->err, "tagteam: %s exists already\n", t->worktree);
        rc = TT_ESTATE;
        goto out;
    }
    if ((rc = tt_git_head(root, &head)) != TT_OK) {
        fprintf(o->err, "tagteam: the repository has no commit (HEAD)\n");
        goto out;
    }
    if ((rc = tt_git_worktree_add(root, t->worktree, tt_str_cstr(&branch), tt_str_cstr(&head),
                                  &err)) != TT_OK) {
        fprintf(o->err, "tagteam: git worktree add failed: %s\n", tt_str_cstr(&err));
        goto out;
    }
    tt_git_exclude(t->worktree, ".tagteam/");
    tt_copy(t->repo, sizeof t->repo, root);
    tt_copy(t->branch, sizeof t->branch, tt_str_cstr(&branch));
    tt_copy(t->base_commit, sizeof t->base_commit, tt_str_cstr(&head));
    tt_copy(t->ladder, sizeof t->ladder, ladder);
    tt_copy(t->state, sizeof t->state, "active");
    t->data_class = cls;
    t->created_at = (int64_t)time(NULL);
    rc = tt_task_save(t);
out:
    tt_str_free(&rel);
    tt_str_free(&branch);
    tt_str_free(&head);
    tt_str_free(&err);
    return rc;
}

typedef struct session {
    const tt_run_opts *o;
    tt_task *t;
    char rung[TT_NAME_MAX * 2];
    tt_proc proc;
    tt_claude dec;
    tt_lines lines;
    int stderr_fd;
    tt_str stderr_tail;
    bool turn_done, streamed, limit_seen;
    int exit_code;
} session;

static int send_line(session *s, const tt_str *line) {
    size_t done = 0;
    while (done < line->len) {
        ssize_t n = write(s->proc.in_fd, line->p + done, line->len - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return TT_EIO;
        done += (size_t)n;
    }
    return TT_OK;
}

static bool is_edit_tool(const char *tool) {
    static const char *const edits[] = {"Write", "Edit", "MultiEdit", "NotebookEdit"};
    for (size_t i = 0; tool != NULL && i < sizeof edits / sizeof edits[0]; i++)
        if (strcmp(tool, edits[i]) == 0)
            return true;
    return false;
}

static void end_stream_line(session *s) {
    if (s->streamed) {
        fputc('\n', s->o->out);
        s->streamed = false;
    }
}

static void print_cut(FILE *f, const char *text, size_t max) {
    if (text == NULL)
        return;
    size_t n = strlen(text);
    if (n <= max) {
        fputs(text, f);
        return;
    }
    fwrite(text, 1, max, f);
    fputs("...", f);
}

/* True if the file of an edit tool call is inside the task worktree. */
static bool edit_in_worktree(const session *s, const char *detail) {
    cJSON *input = detail != NULL ? cJSON_Parse(detail) : NULL;
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "file_path"));
    if (path == NULL)
        path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "notebook_path"));
    bool ok = path != NULL && tt_path_inside(path, s->t->worktree);
    cJSON_Delete(input);
    return ok;
}

static void approve(session *s, const tt_event *e) {
    bool allow = false;
    const char *why = "";
    if (s->o->approve == TT_APPROVE_ALL) {
        allow = true;
    } else if (s->o->approve == TT_APPROVE_EDITS && is_edit_tool(e->tool)) {
        allow = edit_in_worktree(s, e->detail);
        if (!allow)
            why = " (outside the task worktree)";
    }
    tt_str line;
    tt_str_init(&line);
    int rc = allow ? tt_claude_encode_allow(&line, e->id != NULL ? e->id : "",
                                            e->detail != NULL ? e->detail : "{}")
                   : tt_claude_encode_deny(&line, e->id != NULL ? e->id : "",
                                           why[0] != '\0'
                                               ? "tagteam allows file edits only inside the "
                                                 "task worktree."
                                               : "tagteam -p does not allow this tool call. "
                                                 "Use --approve to change the policy.");
    if (rc == TT_OK)
        send_line(s, &line);
    tt_str_free(&line);
    end_stream_line(s);
    fprintf(s->o->err, "[approval] %s: %s%s\n", e->tool != NULL ? e->tool : "?",
            allow ? "allowed" : "denied", why);
}

static void print_reset(FILE *f, int64_t at) {
    if (at <= 0)
        return;
    time_t tt = (time_t)at;
    struct tm tm;
    char buf[32];
    localtime_r(&tt, &tm);
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    fprintf(f, ", resets %s", buf);
}

static void handle(session *s, const tt_event *e) {
    FILE *out = s->o->out, *err = s->o->err;
    switch (e->kind) {
    case TT_EV_TEXT_DELTA:
        if (e->text != NULL) {
            fputs(e->text, out);
            fflush(out);
            s->streamed = true;
        }
        break;
    case TT_EV_MESSAGE:
        if (s->streamed)
            end_stream_line(s);
        else if (e->text != NULL)
            fprintf(out, "%s\n", e->text);
        tt_convo_append(s->t, "agent", s->rung, e->text);
        break;
    case TT_EV_TOOL_START:
        end_stream_line(s);
        fprintf(err, "[tool] %s ", e->tool != NULL ? e->tool : "?");
        print_cut(err, e->detail, 160);
        fputc('\n', err);
        tt_convo_append(s->t, "tool", s->rung, e->tool);
        break;
    case TT_EV_APPROVAL:
        approve(s, e);
        break;
    case TT_EV_LIMIT:
        if (!s->limit_seen) {
            end_stream_line(s);
            fprintf(err, "[limit] %s: %s (window %s", s->rung, e->text != NULL ? e->text : "",
                    e->window != NULL ? e->window : "unknown");
            print_reset(err, e->resets_at);
            fputs(")\n", err);
            tt_convo_append(s->t, "system", s->rung, "usage limit");
        }
        s->limit_seen = true;
        s->exit_code = TT_EXIT_LIMIT;
        break;
    case TT_EV_AUTH:
        end_stream_line(s);
        fprintf(err, "[auth] %s: %s\n", s->rung, e->text != NULL ? e->text : "login error");
        if (s->exit_code == TT_EXIT_OK)
            s->exit_code = TT_EXIT_AUTH;
        break;
    case TT_EV_TRANSIENT:
    case TT_EV_ERROR:
        end_stream_line(s);
        fprintf(err, "[%s] %s: %s\n", e->kind == TT_EV_TRANSIENT ? "transient" : "error", s->rung,
                e->text != NULL ? e->text : "");
        if (s->exit_code == TT_EXIT_OK)
            s->exit_code = TT_EXIT_ERROR;
        break;
    case TT_EV_TURN_END:
        end_stream_line(s);
        if (e->is_error && s->exit_code == TT_EXIT_OK)
            s->exit_code = TT_EXIT_ERROR;
        s->turn_done = true;
        break;
    case TT_EV_SESSION: {
        char path[TT_PATH_MAX];
        snprintf(path, sizeof path, "%s/runs/01/run.json", s->t->dir);
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "rung", s->rung);
        cJSON_AddStringToObject(j, "session_id", e->id != NULL ? e->id : "");
        cJSON_AddNumberToObject(j, "started_at", (double)time(NULL));
        char *text = cJSON_Print(j);
        cJSON_Delete(j);
        if (text != NULL) {
            tt_write_file_atomic(path, text, strlen(text), 0600);
            cJSON_free(text);
        }
        break;
    }
    default: break;
    }
}

static void read_stdout(session *s) {
    char buf[65536];
    for (;;) {
        ssize_t n = read(s->proc.out_fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0) {
            close(s->proc.out_fd);
            s->proc.out_fd = -1;
        }
        if (n <= 0)
            return;
        tt_lines_feed(&s->lines, buf, (size_t)n);
        const char *line;
        size_t len;
        int got;
        while ((got = tt_lines_next(&s->lines, &line, &len)) != 0) {
            if (got < 0 || len == 0)
                continue;
            tt_event ev[8];
            size_t count = 0;
            if (tt_claude_decode(&s->dec, line, ev, 8, &count) != TT_OK)
                continue;
            for (size_t i = 0; i < count; i++)
                handle(s, &ev[i]);
        }
    }
}

static void read_stderr(session *s) {
    char buf[8192];
    for (;;) {
        ssize_t n = read(s->proc.err_fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0) {
            close(s->proc.err_fd);
            s->proc.err_fd = -1;
        }
        if (n <= 0)
            return;
        if (s->stderr_fd >= 0 && write(s->stderr_fd, buf, (size_t)n) < 0) {
            /* The log is for diagnosis only; go on without it. */
        }
        tt_str_append(&s->stderr_tail, buf, (size_t)n);
        if (s->stderr_tail.len > 4 * STDERR_TAIL) {
            size_t keep = STDERR_TAIL;
            memmove(s->stderr_tail.p, s->stderr_tail.p + s->stderr_tail.len - keep, keep);
            s->stderr_tail.len = keep;
            s->stderr_tail.p[keep] = '\0';
        }
    }
}

static int run_turn(session *s, const tt_rung *rung) {
    const tt_run_opts *o = s->o;
    char run_dir[TT_PATH_MAX], log_path[TT_PATH_MAX + 32], run_id[TT_NAME_MAX + 8];
    char session_id[37];
    snprintf(run_dir, sizeof run_dir, "%s/runs/01", s->t->dir);
    tt_mkdirs(run_dir, 0700);
    snprintf(log_path, sizeof log_path, "%s/agent.stderr", run_dir);
    s->stderr_fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    snprintf(run_id, sizeof run_id, "%s-01", s->t->name);
    if (tt_uuid4(session_id) != TT_OK)
        return TT_EIO;

    tt_arena arena = {0};
    const char **argv = NULL, **envp = NULL;
    tt_launch l = {rung->agent, rung->model, session_id, NULL, run_id, s->t->worktree, o->approve};
    int rc = tt_claude_command(&l, &arena, &argv, &envp);
    tt_spawn_opts so = {argv, envp, s->t->worktree, true};
    if (rc == TT_OK)
        rc = tt_spawn(&so, &s->proc);
    tt_arena_free(&arena);
    if (rc != TT_OK) {
        fprintf(o->err, "tagteam: cannot start %s (%s)\n", rung->agent->bin, tt_strerror(rc));
        return rc;
    }

    tt_str line;
    tt_str_init(&line);
    tt_claude_encode_init(&line, "tagteam-init");
    tt_claude_encode_user(&line, o->prompt);
    rc = send_line(s, &line);
    tt_str_free(&line);

    long deadline = o->timeout_ms > 0 ? now_ms() + o->timeout_ms : 0;
    while (rc == TT_OK && !s->turn_done && s->proc.out_fd >= 0) {
        if (deadline != 0 && now_ms() > deadline) {
            end_stream_line(s);
            fprintf(o->err, "[error] %s: no turn end after %d ms\n", s->rung, o->timeout_ms);
            s->exit_code = TT_EXIT_ERROR;
            break;
        }
        struct pollfd pfd[2] = {{s->proc.out_fd, POLLIN, 0}, {s->proc.err_fd, POLLIN, 0}};
        int n = poll(pfd, s->proc.err_fd >= 0 ? 2 : 1, 500);
        if (n < 0 && errno != EINTR)
            break;
        if (s->proc.err_fd >= 0)
            read_stderr(s);
        read_stdout(s);
    }

    int code = 0;
    tt_proc_close_stdin(&s->proc);
    if (!s->turn_done) {
        if (s->proc.err_fd >= 0)
            read_stderr(s);
        if (tt_proc_wait(&s->proc, 2000, &code) == TT_ETIMEOUT)
            tt_proc_kill(&s->proc, 2000, &code);
        if (s->exit_code == TT_EXIT_OK || s->exit_code == TT_EXIT_ERROR) {
            end_stream_line(s);
            fprintf(o->err, "[error] %s: the agent ended before the turn ended (exit %d). stderr: %s\n",
                    s->rung, code, tt_str_cstr(&s->stderr_tail));
            s->exit_code = TT_EXIT_ERROR;
        }
    } else if (tt_proc_wait(&s->proc, 5000, &code) == TT_ETIMEOUT) {
        tt_proc_kill(&s->proc, 2000, &code);
    }
    tt_proc_close(&s->proc);
    if (s->stderr_fd >= 0)
        close(s->stderr_fd);
    return TT_OK;
}

int tt_run_print(const tt_run_opts *o) {
    const tt_config *cfg = o->cfg;
    tt_str state_dir, root;
    tt_str_init(&state_dir);
    tt_str_init(&root);
    int exit_code = TT_EXIT_ERROR;

    if (o->state_dir != NULL)
        tt_str_appendz(&state_dir, o->state_dir);
    else if (tt_state_dir(&state_dir) != TT_OK) {
        fprintf(o->err, "tagteam: set HOME or XDG_STATE_HOME\n");
        goto out;
    }
    if (tt_git_root(o->dir, &root) != TT_OK) {
        fprintf(o->err, "tagteam: %s is not in a git repository (use -C <dir>)\n", o->dir);
        goto out;
    }
    const char *ladder_name = o->ladder != NULL ? o->ladder : cfg->ladder;
    const tt_ladder *ladder = tt_config_ladder(cfg, ladder_name);
    if (ladder == NULL) {
        fprintf(o->err, "tagteam: no ladder \"%s\" in the config\n", ladder_name);
        goto out;
    }
    tt_data_class cls = o->data_class < 0 ? cfg->data_class : (tt_data_class)o->data_class;
    const tt_rung *rung = NULL;
    for (size_t i = 0; i < ladder->n_rungs && rung == NULL; i++)
        if (tt_class_allows(cls, ladder->rungs[i].agent->data_class))
            rung = &ladder->rungs[i];
    if (rung == NULL) {
        fprintf(o->err, "tagteam: no rung of ladder \"%s\" allows data class %s\n", ladder_name,
                cls == TT_CLASS_W ? "W" : "C");
        goto out;
    }
    if (rung->agent->adapter != TT_ADAPTER_CLAUDE) {
        fprintf(o->err, "tagteam: the %s adapter is not ready yet\n",
                tt_adapter_name(rung->agent->adapter));
        goto out;
    }

    tt_task task;
    if (make_task(o, tt_str_cstr(&state_dir), tt_str_cstr(&root), cls, ladder_name, &task) !=
        TT_OK)
        goto out;
    tt_convo_append(&task, "user", NULL, o->prompt);
    if (o->approve == TT_APPROVE_ALL)
        fputs("tagteam: warning: --approve all allows every tool call, also shell commands, "
              "with your user rights\n",
              o->err);

    /* A write to an agent that has ended must not stop tagteam. */
    struct sigaction ign, old;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ign, &old);

    session s;
    memset(&s, 0, sizeof s);
    s.o = o;
    s.t = &task;
    s.stderr_fd = -1;
    snprintf(s.rung, sizeof s.rung, "%s:%s", rung->agent->name, rung->model);
    tt_claude_init(&s.dec);
    tt_lines_init(&s.lines, MAX_LINE);
    tt_str_init(&s.stderr_tail);
    if (run_turn(&s, rung) == TT_OK)
        exit_code = s.exit_code;
    tt_claude_free(&s.dec);
    tt_lines_free(&s.lines);
    tt_str_free(&s.stderr_tail);
    sigaction(SIGPIPE, &old, NULL);

    tt_copy(task.state, sizeof task.state,
            exit_code == TT_EXIT_OK ? "done" : exit_code == TT_EXIT_LIMIT ? "limit" : "failed");
    tt_task_save(&task);
    if (o->task_out != NULL)
        *o->task_out = task;
out:
    fflush(o->out);
    fflush(o->err);
    tt_str_free(&state_dir);
    tt_str_free(&root);
    return exit_code;
}
