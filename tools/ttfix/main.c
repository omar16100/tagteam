/* ttfix: developer tool to make test fixtures from real agent records.
 *
 *   ttfix scrub [--home DIR] [--match TEXT]... [--max N] [--text] IN OUT
 *       Copy the lines of IN that contain each TEXT to OUT, scrubbed.
 *   ttfix record-claude [--model M] [--claude PATH] [--prompt TEXT] PREFIX
 *       Run one Claude Code stream-json turn that needs one tool call, allow
 *       only that expected call (see policy.h), deny all others, and write
 *       PREFIX.input.jsonl and PREFIX.output.jsonl.
 *       This sends one short prompt, so it uses a small amount of quota.
 *       CLAUDE_CONFIG_DIR selects the profile.
 *   ttfix record-codex [--codex PATH] [--prompt TEXT] PREFIX
 *       The same for one Codex app-server turn (read-only sandbox, approvals
 *       on): accept only file changes in the scratch directory, decline the rest.
 */
#include "policy.h"
#include "scrub.h"

#include "tagteam/lines.h"
#include "tagteam/spawn.h"

#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_MATCH 16

static int usage(void) {
    fputs("usage: ttfix scrub [--home DIR] [--match TEXT]... [--max N] [--text] IN OUT\n"
          "       ttfix record-claude [--model M] [--claude PATH] [--prompt TEXT] PREFIX\n"
          "       ttfix record-codex [--codex PATH] [--prompt TEXT] PREFIX\n",
          stderr);
    return 2;
}

static int cmd_scrub(int argc, char **argv) {
    const char *home = getenv("HOME"), *match[MAX_MATCH + 1] = {NULL};
    size_t n_match = 0, max = 0;
    bool text = false;
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "--home") == 0 && i + 1 < argc)
            home = argv[++i];
        else if (strcmp(argv[i], "--match") == 0 && i + 1 < argc && n_match < MAX_MATCH)
            match[n_match++] = argv[++i];
        else if (strcmp(argv[i], "--max") == 0 && i + 1 < argc)
            max = (size_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--text") == 0)
            text = true;
        else
            return usage();
    }
    if (argc - i != 2)
        return usage();
    FILE *in = fopen(argv[i], "r");
    if (in == NULL) {
        fprintf(stderr, "ttfix: %s: %s\n", argv[i], strerror(errno));
        return 1;
    }
    FILE *out = fopen(argv[i + 1], "w");
    if (out == NULL) {
        fprintf(stderr, "ttfix: %s: %s\n", argv[i + 1], strerror(errno));
        fclose(in);
        return 1;
    }
    ttfix_scrub s;
    ttfix_scrub_init(&s, home);
    ttfix_filter f = {n_match > 0 ? match : NULL, max, text};
    size_t written = 0;
    int rc = ttfix_scrub_stream(&s, in, out, &f, &written);
    ttfix_scrub_free(&s);
    fclose(in);
    if (fclose(out) != 0 && rc == TT_OK)
        rc = TT_EIO;
    fprintf(stderr, "ttfix: wrote %zu line(s) to %s%s%s\n", written, argv[i + 1],
            rc == TT_OK ? "" : ": ", rc == TT_OK ? "" : tt_strerror(rc));
    return rc == TT_OK ? 0 : 1;
}

typedef struct recorder {
    tt_proc proc;
    tt_str sent, got; /* raw JSON lines, one per line */
} recorder;

static int send_line(recorder *r, cJSON *msg) {
    char *line = cJSON_PrintUnformatted(msg);
    if (line == NULL)
        return TT_ENOMEM;
    size_t len = strlen(line);
    tt_str_appendz(&r->sent, line);
    tt_str_appendz(&r->sent, "\n");
    int rc = TT_OK;
    if (write(r->proc.in_fd, line, len) != (ssize_t)len || write(r->proc.in_fd, "\n", 1) != 1)
        rc = TT_EIO;
    cJSON_free(line);
    return rc;
}

/* Answer a can_use_tool request. Only the calls that policy.c allows get
 * "allow" (with the same input); all others get "deny". */
static int answer_tool(recorder *r, const cJSON *msg, const char *scratch_dir) {
    const cJSON *req = cJSON_GetObjectItemCaseSensitive(msg, "request");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(msg, "request_id");
    const cJSON *tool = cJSON_GetObjectItemCaseSensitive(req, "tool_name");
    const cJSON *input = cJSON_GetObjectItemCaseSensitive(req, "input");
    bool ok = ttfix_tool_allowed(cJSON_IsString(tool) ? tool->valuestring : NULL, input, scratch_dir);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "type", "control_response");
    cJSON *outer = cJSON_AddObjectToObject(resp, "response");
    cJSON_AddStringToObject(outer, "subtype", "success");
    cJSON_AddStringToObject(outer, "request_id", cJSON_IsString(id) ? id->valuestring : "");
    cJSON *inner = cJSON_AddObjectToObject(outer, "response");
    if (ok) {
        cJSON_AddStringToObject(inner, "behavior", "allow");
        cJSON_AddItemToObject(inner, "updatedInput", cJSON_Duplicate(input, 1));
    } else {
        cJSON_AddStringToObject(inner, "behavior", "deny");
        cJSON_AddStringToObject(inner, "message", "ttfix allows only the expected test call.");
        fprintf(stderr, "ttfix: denied a %s call\n", cJSON_IsString(tool) ? tool->valuestring : "?");
    }
    int rc = send_line(r, resp);
    cJSON_Delete(resp);
    return rc;
}

static void count_kind(tt_str *kinds, const cJSON *msg) {
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(msg, "type");
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(msg, "subtype");
    const cJSON *ev = cJSON_GetObjectItemCaseSensitive(msg, "event");
    const cJSON *rq = cJSON_GetObjectItemCaseSensitive(msg, "request");
    const cJSON *et = cJSON_GetObjectItemCaseSensitive(ev, "type");
    const cJSON *rs = cJSON_GetObjectItemCaseSensitive(rq, "subtype");
    tt_str_appendf(kinds, " %s%s%s%s%s%s%s", cJSON_IsString(t) ? t->valuestring : "?",
                   cJSON_IsString(st) ? "/" : "", cJSON_IsString(st) ? st->valuestring : "",
                   cJSON_IsString(et) ? "/" : "", cJSON_IsString(et) ? et->valuestring : "",
                   cJSON_IsString(rs) ? "/" : "", cJSON_IsString(rs) ? rs->valuestring : "");
}

static int write_scrubbed(ttfix_scrub *s, const char *path, const tt_str *lines) {
    FILE *f = fopen(path, "w");
    if (f == NULL)
        return TT_EIO;
    int rc = TT_OK;
    const char *p = tt_str_cstr(lines);
    tt_str one, out;
    tt_str_init(&one);
    tt_str_init(&out);
    while (*p != '\0' && rc == TT_OK) {
        const char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        tt_str_clear(&one);
        tt_str_clear(&out);
        tt_str_append(&one, p, n);
        rc = ttfix_scrub_line(s, tt_str_cstr(&one), &out);
        if (rc == TT_OK)
            fprintf(f, "%s\n", tt_str_cstr(&out));
        p += n + (nl != NULL ? 1 : 0);
    }
    tt_str_free(&one);
    tt_str_free(&out);
    if (fclose(f) != 0 && rc == TT_OK)
        rc = TT_EIO;
    return rc;
}

static int cmd_record_claude(int argc, char **argv) {
    const char *model = "haiku", *claude = "claude", *sources = NULL;
    const char *prompt = "Run the shell command `echo tagteam-ok` with the Bash tool. "
                         "Then reply with the single word DONE.";
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "--model") == 0 && i + 1 < argc)
            model = argv[++i];
        else if (strcmp(argv[i], "--claude") == 0 && i + 1 < argc)
            claude = argv[++i];
        else if (strcmp(argv[i], "--prompt") == 0 && i + 1 < argc)
            prompt = argv[++i];
        else if (strcmp(argv[i], "--sources") == 0 && i + 1 < argc)
            sources = argv[++i];
        else
            return usage();
    }
    if (argc - i != 1)
        return usage();
    const char *prefix = argv[i];

    char dir[] = "/tmp/ttfix-claude.XXXXXX";
    if (mkdtemp(dir) == NULL) {
        perror("ttfix: mkdtemp");
        return 1;
    }
    const char *git_argv[] = {"git", "init", "-q", NULL};
    tt_spawn_opts git = {git_argv, NULL, dir, false};
    tt_str tmp;
    tt_str_init(&tmp);
    int code = 0;
    if (tt_run_capture(&git, 10000, 4096, &tmp, &code) != TT_OK || code != 0) {
        fprintf(stderr, "ttfix: git init failed in %s\n", dir);
        return 1;
    }

    char session[37];
    if (tt_uuid4(session) != TT_OK) {
        fputs("ttfix: cannot read /dev/urandom\n", stderr);
        return 1;
    }
    const char *cargv[24] = {
        claude, "-p", "--input-format", "stream-json", "--output-format", "stream-json",
        "--verbose", "--include-partial-messages", "--permission-prompt-tool", "stdio",
        "--permission-mode", "default", "--model", model, "--session-id", session,
        "--settings", "{\"autoContinueAtUsageLimit\":false}", NULL,
    };
    if (sources != NULL) {
        /* For example "local": skip the user settings, so tools ask first. */
        cargv[18] = "--setting-sources";
        cargv[19] = sources;
        cargv[20] = NULL;
    }
    recorder r;
    tt_str_init(&r.sent);
    tt_str_init(&r.got);
    tt_spawn_opts o = {cargv, NULL, dir, true};
    if (tt_spawn(&o, &r.proc) != TT_OK) {
        fprintf(stderr, "ttfix: cannot start %s\n", claude);
        return 1;
    }

    cJSON *init = cJSON_Parse("{\"type\":\"control_request\",\"request_id\":\"req-init\","
                              "\"request\":{\"subtype\":\"initialize\"}}");
    send_line(&r, init);
    cJSON_Delete(init);
    cJSON *user = cJSON_CreateObject();
    cJSON_AddStringToObject(user, "type", "user");
    cJSON *m = cJSON_AddObjectToObject(user, "message");
    cJSON_AddStringToObject(m, "role", "user");
    cJSON_AddStringToObject(m, "content", prompt);
    send_line(&r, user);
    cJSON_Delete(user);

    tt_lines lines;
    tt_lines_init(&lines, 4u << 20);
    tt_str kinds, err;
    tt_str_init(&kinds);
    tt_str_init(&err);
    bool done = false;
    time_t deadline = time(NULL) + 180;
    while (!done && time(NULL) < deadline && r.proc.out_fd >= 0) {
        struct pollfd pfd[2] = {{r.proc.out_fd, POLLIN, 0}, {r.proc.err_fd, POLLIN, 0}};
        if (poll(pfd, 2, 500) <= 0)
            continue;
        char buf[65536];
        ssize_t n;
        if (r.proc.err_fd >= 0 && (n = read(r.proc.err_fd, buf, sizeof buf)) > 0)
            tt_str_append(&err, buf, (size_t)n);
        n = read(r.proc.out_fd, buf, sizeof buf);
        if (n == 0)
            break;
        if (n < 0)
            continue;
        tt_lines_feed(&lines, buf, (size_t)n);
        const char *line;
        size_t len;
        int got;
        while ((got = tt_lines_next(&lines, &line, &len)) != 0) {
            if (got < 0 || len == 0)
                continue;
            tt_str_append(&r.got, line, len);
            tt_str_appendz(&r.got, "\n");
            cJSON *msg = cJSON_Parse(line);
            if (msg == NULL)
                continue;
            count_kind(&kinds, msg);
            const cJSON *t = cJSON_GetObjectItemCaseSensitive(msg, "type");
            const cJSON *rq = cJSON_GetObjectItemCaseSensitive(msg, "request");
            const cJSON *rs = cJSON_GetObjectItemCaseSensitive(rq, "subtype");
            if (cJSON_IsString(t) && strcmp(t->valuestring, "control_request") == 0 &&
                cJSON_IsString(rs) && strcmp(rs->valuestring, "can_use_tool") == 0)
                answer_tool(&r, msg, dir);
            if (cJSON_IsString(t) && strcmp(t->valuestring, "result") == 0)
                done = true;
            cJSON_Delete(msg);
        }
    }
    tt_proc_kill(&r.proc, 3000, &code);
    tt_lines_free(&lines);

    ttfix_scrub s;
    ttfix_scrub_init(&s, getenv("HOME"));
    tt_str path;
    tt_str_init(&path);
    tt_str_appendf(&path, "%s.input.jsonl", prefix);
    int rc = write_scrubbed(&s, tt_str_cstr(&path), &r.sent);
    tt_str_clear(&path);
    tt_str_appendf(&path, "%s.output.jsonl", prefix);
    if (rc == TT_OK)
        rc = write_scrubbed(&s, tt_str_cstr(&path), &r.got);
    tt_str clean;
    tt_str_init(&clean);
    size_t tail = err.len > 400 ? err.len - 400 : 0;
    ttfix_scrub_text(&s, tt_str_cstr(&err) + tail, &clean);
    ttfix_scrub_free(&s);

    printf("result seen: %s\nevents:%s\nstderr tail: %s\nscratch dir: %s\n", done ? "yes" : "no",
           tt_str_cstr(&kinds), tt_str_cstr(&clean), dir);
    tt_str_free(&r.sent);
    tt_str_free(&r.got);
    tt_str_free(&kinds);
    tt_str_free(&err);
    tt_str_free(&clean);
    tt_str_free(&path);
    tt_str_free(&tmp);
    return done && rc == TT_OK ? 0 : 1;
}

/* --- Codex app-server (JSON-RPC without the "jsonrpc" field) --- */

typedef struct codex_item {
    char id[128];
    bool allowed;
} codex_item;

static int rpc_request(recorder *r, int id, const char *method, cJSON *params) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddNumberToObject(m, "id", id);
    cJSON_AddStringToObject(m, "method", method);
    if (params != NULL)
        cJSON_AddItemToObject(m, "params", params);
    int rc = send_line(r, m);
    cJSON_Delete(m);
    return rc;
}

static int rpc_answer(recorder *r, const cJSON *id, const char *decision) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddItemToObject(m, "id", cJSON_Duplicate(id, 1));
    if (decision != NULL) {
        cJSON_AddStringToObject(cJSON_AddObjectToObject(m, "result"), "decision", decision);
    } else {
        cJSON *e = cJSON_AddObjectToObject(m, "error");
        cJSON_AddNumberToObject(e, "code", -32601);
        cJSON_AddStringToObject(e, "message", "ttfix does not support this request");
    }
    int rc = send_line(r, m);
    cJSON_Delete(m);
    return rc;
}

static int cmd_record_codex(int argc, char **argv) {
    const char *codex = "codex";
    const char *prompt = "Create a file named note.txt that contains the word hi. "
                         "Then reply with the single word DONE.";
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "--codex") == 0 && i + 1 < argc)
            codex = argv[++i];
        else if (strcmp(argv[i], "--prompt") == 0 && i + 1 < argc)
            prompt = argv[++i];
        else
            return usage();
    }
    if (argc - i != 1)
        return usage();
    const char *prefix = argv[i];

    char tmpl[] = "/tmp/ttfix-codex.XXXXXX", dir[PATH_MAX];
    if (mkdtemp(tmpl) == NULL || realpath(tmpl, dir) == NULL) {
        perror("ttfix: mkdtemp");
        return 1;
    }
    const char *git_argv[] = {"git", "init", "-q", NULL};
    tt_spawn_opts git = {git_argv, NULL, dir, false};
    tt_str tmp;
    tt_str_init(&tmp);
    int code = 0;
    if (tt_run_capture(&git, 10000, 4096, &tmp, &code) != TT_OK || code != 0) {
        fprintf(stderr, "ttfix: git init failed in %s\n", dir);
        return 1;
    }

    const char *cargv[] = {codex, "app-server", NULL};
    recorder r;
    tt_str_init(&r.sent);
    tt_str_init(&r.got);
    tt_spawn_opts o = {cargv, NULL, dir, true};
    if (tt_spawn(&o, &r.proc) != TT_OK) {
        fprintf(stderr, "ttfix: cannot start %s\n", codex);
        return 1;
    }
    cJSON *init = cJSON_CreateObject();
    cJSON *ci = cJSON_AddObjectToObject(init, "clientInfo");
    cJSON_AddStringToObject(ci, "name", "ttfix");
    cJSON_AddStringToObject(ci, "version", "0.0.1");
    rpc_request(&r, 1, "initialize", init);

    codex_item items[32];
    size_t n_items = 0;
    tt_lines lines;
    tt_lines_init(&lines, 8u << 20);
    tt_str kinds, err;
    tt_str_init(&kinds);
    tt_str_init(&err);
    bool done = false;
    time_t deadline = time(NULL) + 240;
    while (!done && time(NULL) < deadline && r.proc.out_fd >= 0) {
        struct pollfd pfd[2] = {{r.proc.out_fd, POLLIN, 0}, {r.proc.err_fd, POLLIN, 0}};
        if (poll(pfd, 2, 500) <= 0)
            continue;
        char buf[65536];
        ssize_t n;
        if (r.proc.err_fd >= 0 && (n = read(r.proc.err_fd, buf, sizeof buf)) > 0)
            tt_str_append(&err, buf, (size_t)n);
        n = read(r.proc.out_fd, buf, sizeof buf);
        if (n == 0)
            break;
        if (n < 0)
            continue;
        tt_lines_feed(&lines, buf, (size_t)n);
        const char *line;
        size_t len;
        int got;
        while ((got = tt_lines_next(&lines, &line, &len)) != 0) {
            if (got < 0 || len == 0)
                continue;
            tt_str_append(&r.got, line, len);
            tt_str_appendz(&r.got, "\n");
            cJSON *msg = cJSON_Parse(line);
            if (msg == NULL)
                continue;
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(msg, "id");
            const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(msg, "method"));
            const cJSON *params = cJSON_GetObjectItemCaseSensitive(msg, "params");
            tt_str_appendf(&kinds, " %s", method != NULL ? method : "response");
            if (method == NULL && cJSON_IsNumber(id)) {
                int rid = (int)id->valuedouble;
                const cJSON *result = cJSON_GetObjectItemCaseSensitive(msg, "result");
                if (result == NULL) {
                    fprintf(stderr, "ttfix: request %d failed: %.300s\n", rid, line);
                    done = true;
                } else if (rid == 1) {
                    cJSON *note = cJSON_CreateObject();
                    cJSON_AddStringToObject(note, "method", "initialized");
                    send_line(&r, note);
                    cJSON_Delete(note);
                    cJSON *ts = cJSON_CreateObject();
                    cJSON_AddStringToObject(ts, "cwd", dir);
                    cJSON_AddStringToObject(ts, "approvalPolicy", "untrusted");
                    cJSON_AddStringToObject(ts, "sandbox", "read-only");
                    rpc_request(&r, 2, "thread/start", ts);
                } else if (rid == 2) {
                    const char *tid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
                        cJSON_GetObjectItemCaseSensitive(result, "thread"), "id"));
                    cJSON *turn = cJSON_CreateObject();
                    cJSON_AddStringToObject(turn, "threadId", tid != NULL ? tid : "");
                    cJSON *input = cJSON_AddArrayToObject(turn, "input");
                    cJSON *text = cJSON_CreateObject();
                    cJSON_AddStringToObject(text, "type", "text");
                    cJSON_AddStringToObject(text, "text", prompt);
                    cJSON_AddItemToArray(input, text);
                    rpc_request(&r, 3, "turn/start", turn);
                }
            } else if (method != NULL && id != NULL) {
                /* A server request: approvals by the ttfix policy only. */
                const char *item_id =
                    cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "itemId"));
                if (strcmp(method, "item/fileChange/requestApproval") == 0) {
                    bool ok = false;
                    for (size_t k = 0; item_id != NULL && k < n_items; k++)
                        if (strcmp(items[k].id, item_id) == 0)
                            ok = items[k].allowed;
                    rpc_answer(&r, id, ok ? "accept" : "decline");
                    if (!ok)
                        fputs("ttfix: declined a file change\n", stderr);
                } else if (strcmp(method, "item/commandExecution/requestApproval") == 0) {
                    const char *cmd =
                        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "command"));
                    bool ok = ttfix_codex_command_allowed(cmd);
                    rpc_answer(&r, id, ok ? "accept" : "decline");
                    if (!ok)
                        fprintf(stderr, "ttfix: declined the command %.120s\n", cmd != NULL ? cmd : "?");
                } else {
                    rpc_answer(&r, id, NULL);
                }
            } else if (method != NULL && strcmp(method, "item/started") == 0) {
                const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, "item");
                const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "type"));
                const char *iid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "id"));
                if (type != NULL && strcmp(type, "fileChange") == 0 && iid != NULL && n_items < 32) {
                    tt_copy(items[n_items].id, sizeof items[n_items].id, iid);
                    items[n_items].allowed = ttfix_codex_change_allowed(item, dir);
                    n_items++;
                }
            } else if (method != NULL && strcmp(method, "turn/completed") == 0) {
                done = true;
            }
            cJSON_Delete(msg);
        }
    }
    tt_proc_kill(&r.proc, 3000, &code);
    tt_lines_free(&lines);

    ttfix_scrub s;
    ttfix_scrub_init(&s, getenv("HOME"));
    tt_str path;
    tt_str_init(&path);
    tt_str_appendf(&path, "%s.input.jsonl", prefix);
    int rc = write_scrubbed(&s, tt_str_cstr(&path), &r.sent);
    tt_str_clear(&path);
    tt_str_appendf(&path, "%s.output.jsonl", prefix);
    if (rc == TT_OK)
        rc = write_scrubbed(&s, tt_str_cstr(&path), &r.got);
    tt_str clean;
    tt_str_init(&clean);
    size_t tail = err.len > 400 ? err.len - 400 : 0;
    ttfix_scrub_text(&s, tt_str_cstr(&err) + tail, &clean);
    ttfix_scrub_free(&s);
    printf("turn completed: %s\nmessages:%s\nstderr tail: %s\nscratch dir: %s\n",
           done ? "yes" : "no", tt_str_cstr(&kinds), tt_str_cstr(&clean), dir);
    tt_str_free(&r.sent);
    tt_str_free(&r.got);
    tt_str_free(&kinds);
    tt_str_free(&err);
    tt_str_free(&clean);
    tt_str_free(&path);
    tt_str_free(&tmp);
    return done && rc == TT_OK ? 0 : 1;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc < 2)
        return usage();
    if (strcmp(argv[1], "scrub") == 0)
        return cmd_scrub(argc, argv);
    if (strcmp(argv[1], "record-claude") == 0)
        return cmd_record_claude(argc, argv);
    if (strcmp(argv[1], "record-codex") == 0)
        return cmd_record_codex(argc, argv);
    return usage();
}
