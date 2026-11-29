/* engine.c: run a task in print mode ("tagteam -p") with handoffs.
 *
 * The loop: choose the first free rung (sched.c), run one turn on it, and
 * stop when a turn ends well. At a limit, block the pool of the rung; at a
 * login error or a crash, mark the rung broken for this task; at a
 * temporary error, try the same rung again (3 tries at most). Then make the
 * checkpoint commit, write the handoff file and start the next rung with
 * the handoff prompt. The same agent with another model resumes its own
 * session. When no rung is free, wait until the earliest reset, or exit 3
 * with --no-wait.
 */
#include "tagteam/engine.h"

#include "tagteam/adapter.h"
#include "tagteam/git.h"
#include "tagteam/handoff.h"
#include "tagteam/lines.h"
#include "tagteam/pathcheck.h"
#include "tagteam/sched.h"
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
#define TRANSIENT_TRIES 3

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

/* Wall-clock time, because a reset time is a wall-clock time. */
static void sleep_until(int64_t at) {
    while ((int64_t)time(NULL) < at) {
        struct timespec ts = {1, 0};
        nanosleep(&ts, NULL);
    }
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s != NULL ? s + 1 : path;
}

static void format_time(int64_t at, char *buf, size_t size) {
    time_t t = (time_t)at;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, size, "%Y-%m-%d %H:%M:%S", &tm);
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

/* --- one run: one agent process and one turn --- */

typedef enum outcome { OUT_DONE, OUT_LIMIT, OUT_TRANSIENT, OUT_AUTH, OUT_ERROR } outcome;

typedef struct limit_info {
    char window[64], model_scope[64], text[512];
    int64_t resets_at;
    bool seen;
} limit_info;

typedef struct session {
    const tt_run_opts *o;
    tt_task *t;
    char rung[TT_NAME_MAX * 2];
    tt_proc proc;
    tt_adapter adapter;
    tt_lines lines;
    int stderr_fd;
    tt_str stderr_tail;
    bool turn_done, streamed;
    outcome result;
    limit_info limit;
    char session_id[128];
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
    static const char *const edits[] = {"Write", "Edit", "MultiEdit", "NotebookEdit", "fileChange"};
    for (size_t i = 0; tool != NULL && i < sizeof edits / sizeof edits[0]; i++)
        if (strcmp(tool, edits[i]) == 0)
            return true;
    return false;
}

/* True if each file of an edit tool call is inside the task worktree. The
 * input has "file_path" or "notebook_path" (Claude Code) or "file_paths"
 * (Codex). */
static bool edit_in_worktree(const session *s, const char *detail) {
    cJSON *input = detail != NULL ? cJSON_Parse(detail) : NULL;
    /* A request for a write grant (Codex grantRoot) is never an edit in the
     * worktree: the grant would let later writes skip this check. */
    const cJSON *grant = cJSON_GetObjectItemCaseSensitive(input, "grant_root");
    if (grant != NULL && !cJSON_IsNull(grant)) {
        cJSON_Delete(input);
        return false;
    }
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "file_path"));
    if (path == NULL)
        path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, "notebook_path"));
    bool ok;
    if (path != NULL) {
        ok = tt_path_inside(path, s->t->worktree);
    } else {
        const cJSON *paths = cJSON_GetObjectItemCaseSensitive(input, "file_paths");
        ok = cJSON_IsArray(paths) && cJSON_GetArraySize(paths) > 0;
        const cJSON *p;
        cJSON_ArrayForEach(p, paths) {
            if (!cJSON_IsString(p) || !tt_path_inside(p->valuestring, s->t->worktree))
                ok = false;
        }
    }
    cJSON_Delete(input);
    return ok;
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

static void approve(session *s, const tt_event *e) {
    bool allow = false;
    const char *why = "";
    if (s->o->approve == TT_APPROVE_ALL) {
        allow = true;
    } else if (s->o->approve == TT_APPROVE_EDITS && is_edit_tool(e->tool)) {
        allow = edit_in_worktree(s, e->detail);
        if (!allow)
            why = e->detail != NULL && strstr(e->detail, "\"grant_root\"") != NULL
                      ? " (asks for a write grant for the session)"
                      : " (outside the task worktree)";
    }
    const char *message = why[0] != '\0'
                              ? "tagteam allows file edits only inside the task worktree, "
                                "one change at a time."
                              : "tagteam -p does not allow this tool call. "
                                "Use --approve to change the policy.";
    tt_str line;
    tt_str_init(&line);
    if (tt_adapter_answer(&s->adapter, e, allow, message, &line) == TT_OK)
        send_line(s, &line);
    tt_str_free(&line);
    end_stream_line(s);
    fprintf(s->o->err, "[approval] %s: %s%s\n", e->tool != NULL ? e->tool : "?",
            allow ? "allowed" : "denied", why);
}

/* Keep the limit event with the most information (a reset time). */
static void keep_limit(session *s, const tt_event *e) {
    limit_info *l = &s->limit;
    if (l->seen && l->resets_at > 0 && e->resets_at <= 0)
        return;
    if (e->window != NULL || !l->seen)
        tt_copy(l->window, sizeof l->window, e->window != NULL ? e->window : "");
    if (e->model_scope != NULL || !l->seen)
        tt_copy(l->model_scope, sizeof l->model_scope, e->model_scope != NULL ? e->model_scope : "");
    if (e->text != NULL || !l->seen)
        tt_copy(l->text, sizeof l->text, e->text != NULL ? e->text : "");
    l->resets_at = e->resets_at;
    l->seen = true;
}

/* A limit is the most important result of a turn, then a login error. */
static void set_result(session *s, outcome r) {
    if (s->result == OUT_LIMIT || (s->result == OUT_AUTH && r != OUT_LIMIT))
        return;
    s->result = r;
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
        end_stream_line(s);
        if (!s->limit.seen) {
            fprintf(err, "[limit] %s: %s", s->rung, e->text != NULL ? e->text : "usage limit");
            if (e->window != NULL)
                fprintf(err, " (window %s)", e->window);
            fputc('\n', err);
        }
        keep_limit(s, e);
        set_result(s, OUT_LIMIT);
        break;
    case TT_EV_AUTH:
        end_stream_line(s);
        fprintf(err, "[auth] %s: %s\n", s->rung, e->text != NULL ? e->text : "login error");
        set_result(s, OUT_AUTH);
        break;
    case TT_EV_TRANSIENT:
        end_stream_line(s);
        fprintf(err, "[transient] %s: %s\n", s->rung, e->text != NULL ? e->text : "");
        set_result(s, OUT_TRANSIENT);
        break;
    case TT_EV_ERROR:
        end_stream_line(s);
        fprintf(err, "[error] %s: %s\n", s->rung, e->text != NULL ? e->text : "");
        set_result(s, OUT_ERROR);
        break;
    case TT_EV_TURN_END:
        end_stream_line(s);
        if (e->is_error && s->result == OUT_DONE)
            set_result(s, OUT_ERROR);
        s->turn_done = true;
        break;
    case TT_EV_SESSION:
        tt_copy(s->session_id, sizeof s->session_id, e->id != NULL ? e->id : "");
        break;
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
            tt_str reply;
            tt_str_init(&reply);
            if (tt_adapter_decode(&s->adapter, line, ev, 8, &count, &reply) == TT_OK) {
                if (reply.len > 0)
                    send_line(s, &reply);
                for (size_t i = 0; i < count; i++)
                    handle(s, &ev[i]);
            }
            tt_str_free(&reply);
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

static const char *const OUTCOME_NAMES[] = {"done", "limit", "transient", "auth", "error"};

static void save_run(const session *s, int seq) {
    char path[TT_PATH_MAX];
    snprintf(path, sizeof path, "%s/runs/%02d/run.json", s->t->dir, seq);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "rung", s->rung);
    cJSON_AddStringToObject(j, "session_id", s->session_id);
    cJSON_AddNumberToObject(j, "ended_at", (double)time(NULL));
    cJSON_AddStringToObject(j, "result", OUTCOME_NAMES[s->result]);
    char *text = cJSON_Print(j);
    cJSON_Delete(j);
    if (text != NULL) {
        tt_write_file_atomic(path, text, strlen(text), 0600);
        cJSON_free(text);
    }
}

/* Run one turn of rung r with prompt. resume_id: resume this session. */
static void run_turn(session *s, const tt_rung *r, const char *prompt, int seq,
                     const char *resume_id) {
    const tt_run_opts *o = s->o;
    char run_dir[TT_PATH_MAX], log_path[TT_PATH_MAX + 32], run_id[TT_NAME_MAX + 8];
    char session_id[37] = "";
    snprintf(run_dir, sizeof run_dir, "%s/runs/%02d", s->t->dir, seq);
    tt_mkdirs(run_dir, 0700);
    snprintf(log_path, sizeof log_path, "%s/agent.stderr", run_dir);
    s->stderr_fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    snprintf(run_id, sizeof run_id, "%s-%02d", s->t->name, seq);
    if (resume_id == NULL && tt_uuid4(session_id) != TT_OK) {
        set_result(s, OUT_ERROR);
        return;
    }
    tt_launch l = {r->agent, r->model, resume_id == NULL ? session_id : NULL, resume_id,
                   run_id, s->t->worktree, o->approve};
    tt_arena arena = {0};
    const char **argv = NULL, **envp = NULL;
    int rc = tt_adapter_open(&s->adapter, &l);
    if (rc == TT_OK)
        rc = tt_adapter_command(&l, &arena, &argv, &envp);
    tt_spawn_opts so = {argv, envp, s->t->worktree, true};
    if (rc == TT_OK)
        rc = tt_spawn(&so, &s->proc);
    tt_arena_free(&arena);
    if (rc != TT_OK) {
        fprintf(o->err, "[error] %s: cannot start %s (%s)\n", s->rung, r->agent->bin,
                rc == TT_EINVAL ? "the adapter is not ready yet" : tt_strerror(rc));
        set_result(s, OUT_ERROR);
        if (s->stderr_fd >= 0)
            close(s->stderr_fd);
        tt_adapter_close(&s->adapter);
        return;
    }

    tt_str line;
    tt_str_init(&line);
    rc = tt_adapter_start(&s->adapter, prompt, &line);
    if (rc == TT_OK)
        rc = send_line(s, &line);
    tt_str_free(&line);

    long deadline = o->timeout_ms > 0 ? now_ms() + o->timeout_ms : 0;
    while (rc == TT_OK && !s->turn_done && s->proc.out_fd >= 0) {
        if (deadline != 0 && now_ms() > deadline) {
            end_stream_line(s);
            fprintf(o->err, "[error] %s: no turn end after %d ms\n", s->rung, o->timeout_ms);
            set_result(s, OUT_ERROR);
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
        if (s->result == OUT_DONE || s->result == OUT_ERROR) {
            end_stream_line(s);
            fprintf(o->err, "[error] %s: the agent ended before the turn ended (exit %d). stderr: %s\n",
                    s->rung, code, tt_str_cstr(&s->stderr_tail));
            set_result(s, OUT_ERROR);
        }
    } else if (tt_proc_wait(&s->proc, 5000, &code) == TT_ETIMEOUT) {
        tt_proc_kill(&s->proc, 2000, &code);
    }
    tt_proc_close(&s->proc);
    if (s->stderr_fd >= 0)
        close(s->stderr_fd);
    save_run(s, seq);
    tt_adapter_close(&s->adapter);
}

/* --- the task loop --- */

/* The handoff journal: the last step of the last handoff, so that a later
 * "tagteam resume" can finish a handoff that a crash stopped. */
static void journal(const tt_task *t, int seq, const char *from, const char *to,
                    const char *reason, const char *step) {
    char path[TT_PATH_MAX];
    snprintf(path, sizeof path, "%s/handoff.journal", t->dir);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "seq", seq);
    cJSON_AddStringToObject(j, "from", from);
    cJSON_AddStringToObject(j, "to", to);
    cJSON_AddStringToObject(j, "reason", reason);
    cJSON_AddStringToObject(j, "step", step);
    cJSON_AddNumberToObject(j, "at", (double)time(NULL));
    char *text = cJSON_Print(j);
    cJSON_Delete(j);
    if (text != NULL) {
        tt_write_file_atomic(path, text, strlen(text), 0600);
        cJSON_free(text);
    }
}

static void rung_name(const tt_rung *r, char *buf, size_t size) {
    snprintf(buf, size, "%s:%s", r->agent->name, r->model);
}

static const char *reason_of(outcome r) {
    switch (r) {
    case OUT_LIMIT: return "usage limit";
    case OUT_TRANSIENT: return "temporary error";
    case OUT_AUTH: return "login error";
    case OUT_ERROR: return "agent error";
    case OUT_DONE: break;
    }
    return "done";
}

static void pick(const char *pools_path, const tt_ladder *l, tt_data_class cls,
                 const bool *broken, tt_pick *k) {
    tt_pools pools;
    tt_pools_load(pools_path, &pools);
    tt_sched_pick(l, cls, &pools, (int64_t)time(NULL), broken, k);
    tt_pools_free(&pools);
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
    bool any = false;
    for (size_t i = 0; i < ladder->n_rungs; i++)
        any = any || tt_class_allows(cls, ladder->rungs[i].agent->data_class);
    if (!any) {
        fprintf(o->err, "tagteam: no rung of ladder \"%s\" allows data class %s\n", ladder_name,
                cls == TT_CLASS_W ? "W" : "C");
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

    struct sigaction ign, old;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ign, &old);

    char pools_path[TT_PATH_MAX];
    snprintf(pools_path, sizeof pools_path, "%s/pools.json", tt_str_cstr(&state_dir));
    bool *broken = calloc(ladder->n_rungs, sizeof *broken);
    int *tries = calloc(ladder->n_rungs, sizeof *tries);
    tt_str prompt, rel;
    tt_str_init(&prompt);
    tt_str_init(&rel);
    tt_str_appendz(&prompt, o->prompt);
    const tt_rung *prev = NULL;
    char prev_session[128] = "";
    outcome last_fail = OUT_DONE;
    int seq = 1, handoffs = 0;
    const char *final_state = "failed";

    while (broken != NULL && tries != NULL) {
        tt_pick k;
        pick(pools_path, ladder, cls, broken, &k);
        if (k.rung == NULL) {
            if (k.wait_until == 0) {
                fprintf(o->err, "[error] no rung of ladder \"%s\" is left for this task\n",
                        ladder_name);
                exit_code = last_fail == OUT_AUTH ? TT_EXIT_AUTH : TT_EXIT_ERROR;
                break;
            }
            char when[32];
            format_time(k.wait_until, when, sizeof when);
            fprintf(o->err, "[wait] all rungs are blocked until %s%s\n", when,
                    o->no_wait ? "" : "; tagteam waits");
            fflush(o->err);
            if (o->no_wait) {
                exit_code = TT_EXIT_LIMIT;
                final_state = "limit";
                break;
            }
            sleep_until(k.wait_until + 1);
            continue;
        }

        const tt_rung *ran = k.rung;
        size_t ran_index = k.index;
        session s;
        memset(&s, 0, sizeof s);
        s.o = o;
        s.t = &task;
        s.stderr_fd = -1;
        rung_name(ran, s.rung, sizeof s.rung);
        tt_lines_init(&s.lines, MAX_LINE);
        tt_str_init(&s.stderr_tail);
        /* The same agent (profile) resumes its own session with the new model. */
        const char *resume =
            prev != NULL && prev->agent == ran->agent && prev_session[0] != '\0' ? prev_session : NULL;
        run_turn(&s, ran, tt_str_cstr(&prompt), seq, resume);
        tt_lines_free(&s.lines);
        tt_str_free(&s.stderr_tail);
        if (s.result == OUT_DONE) {
            exit_code = TT_EXIT_OK;
            final_state = "done";
            break;
        }

        /* The run failed: block the pool, retry the rung, or break it. */
        int64_t now = (int64_t)time(NULL);
        bool retry = false;
        if (s.result == OUT_LIMIT) {
            tt_event e;
            memset(&e, 0, sizeof e);
            e.kind = TT_EV_LIMIT;
            e.window = s.limit.window[0] != '\0' ? s.limit.window : NULL;
            e.model_scope = s.limit.model_scope[0] != '\0' ? s.limit.model_scope : NULL;
            e.text = s.limit.text;
            e.resets_at = s.limit.resets_at;
            tt_block b;
            tt_block_from_limit(&e, ran, now, cfg->cooldown_unknown, &b);
            tt_pools_add(pools_path, &b, now);
        } else if (s.result == OUT_TRANSIENT && ++tries[ran_index] < TRANSIENT_TRIES) {
            retry = true;
            fprintf(o->err, "[retry] %s: temporary error; try %d of %d in %llds\n", s.rung,
                    tries[ran_index] + 1, TRANSIENT_TRIES, (long long)cfg->cooldown_transient);
        } else {
            broken[ran_index] = true;
            fprintf(o->err, "[broken] %s: %s; tagteam does not use it again for this task\n",
                    s.rung, reason_of(s.result));
        }
        last_fail = s.result;
        if (++handoffs > cfg->max_handoffs) {
            fprintf(o->err, "[error] more than %d handoffs (task.max_handoffs)\n", cfg->max_handoffs);
            break;
        }

        /* The next rung, for the handoff file. */
        char to[TT_NAME_MAX * 2] = "the next free rung";
        if (retry) {
            tt_copy(to, sizeof to, s.rung);
        } else {
            pick(pools_path, ladder, cls, broken, &k);
            if (k.rung != NULL)
                rung_name(k.rung, to, sizeof to);
        }
        const char *reason = reason_of(s.result);
        journal(&task, seq, s.rung, to, reason, "failed");
        tt_checkpoint cp;
        tt_checkpoint_init(&cp);
        tt_checkpoint_commit(&task, seq, &cp);
        journal(&task, seq, s.rung, to, reason, "committed");
        tt_handoff_info h = {seq, s.rung, to, reason, o->prompt, &cp, cfg->redact, cfg->n_redact};
        tt_str_clear(&rel);
        if (tt_handoff_write(&task, &h, &rel) == TT_OK) {
            tt_str_clear(&prompt);
            tt_handoff_prompt(tt_str_cstr(&rel), &prompt);
        }
        tt_checkpoint_free(&cp);
        journal(&task, seq, s.rung, to, reason, "written");
        if (!retry && k.rung != NULL)
            fprintf(o->err, "[handoff] %s -> %s (%s)\n", s.rung, to, reason);
        tt_convo_append(&task, "system", s.rung, reason);
        fflush(o->err);
        prev = ran;
        tt_copy(prev_session, sizeof prev_session, s.session_id);
        if (retry)
            sleep_until((int64_t)time(NULL) + cfg->cooldown_transient);
        seq++;
    }

    free(broken);
    free(tries);
    tt_str_free(&prompt);
    tt_str_free(&rel);
    sigaction(SIGPIPE, &old, NULL);
    tt_copy(task.state, sizeof task.state, final_state);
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
