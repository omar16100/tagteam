/* test_codex.c: tests for the Codex app-server adapter. */
#include "tagteam/codex.h"
#include "t.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct seen {
    int count[TT_EV_ERROR + 1];
    char session[64], model[64], last_message[256], tools[128];
    char approval_tool[32], approval_id[32], approval_detail[512];
    char pool_window[32], limit_text[256], limit_window[32];
    double pool_util;
    long long pool_reset, limit_reset;
    int turn_error;
    tt_event approval; /* a copy, for tt_codex_answer */
    tt_str deltas, sent;
} seen;

static void keep(char *dst, size_t n, const char *src) {
    tt_copy(dst, n, src != NULL ? src : "");
}

static void collect(seen *s, const tt_event *e) {
    s->count[e->kind]++;
    switch (e->kind) {
    case TT_EV_SESSION:
        keep(s->session, sizeof s->session, e->id);
        keep(s->model, sizeof s->model, e->text);
        break;
    case TT_EV_TEXT_DELTA: tt_str_appendz(&s->deltas, e->text); break;
    case TT_EV_MESSAGE: keep(s->last_message, sizeof s->last_message, e->text); break;
    case TT_EV_TOOL_START: {
        size_t n = strlen(s->tools);
        snprintf(s->tools + n, sizeof s->tools - n, "%s%s", n ? "," : "", e->tool);
        break;
    }
    case TT_EV_APPROVAL:
        keep(s->approval_tool, sizeof s->approval_tool, e->tool);
        keep(s->approval_id, sizeof s->approval_id, e->id);
        keep(s->approval_detail, sizeof s->approval_detail, e->detail);
        s->approval = *e;
        s->approval.id = s->approval_id;
        break;
    case TT_EV_POOL:
        keep(s->pool_window, sizeof s->pool_window, e->window);
        s->pool_util = e->utilization;
        s->pool_reset = e->resets_at;
        break;
    case TT_EV_LIMIT:
        keep(s->limit_text, sizeof s->limit_text, e->text);
        keep(s->limit_window, sizeof s->limit_window, e->window);
        s->limit_reset = e->resets_at;
        break;
    case TT_EV_TURN_END: s->turn_error = e->is_error; break;
    default: break;
    }
}

static void feed(tt_codex *c, seen *s, const char *line) {
    tt_event ev[8];
    size_t n = 0;
    T_EQ_INT(tt_codex_decode(c, line, ev, 8, &n, &s->sent), TT_OK);
    for (size_t i = 0; i < n; i++)
        collect(s, &ev[i]);
}

static void start(tt_codex *c, seen *s, tt_approve approve) {
    memset(s, 0, sizeof *s);
    tt_str_init(&s->deltas);
    tt_str_init(&s->sent);
    tt_agent_cfg a = {"codex", TT_ADAPTER_CODEX, "codex", NULL, 0, NULL, 0, "openai", "openai",
                      TT_CLASS_W};
    tt_launch l = {&a, "default", NULL, NULL, "t-01", "/wt/app", approve};
    tt_codex_init(c, &l);
    T_EQ_INT(tt_codex_start(c, "Make note.txt", &s->sent), TT_OK);
}

static void replay(const char *path, tt_codex *c, seen *s) {
    FILE *f = fopen(path, "r");
    T_CHECK(f != NULL);
    if (f == NULL)
        return;
    char *buf = NULL;
    size_t cap = 0;
    ssize_t len;
    while ((len = getline(&buf, &cap, f)) > 0) {
        if (buf[len - 1] == '\n')
            buf[len - 1] = '\0';
        feed(c, s, buf);
    }
    free(buf);
    fclose(f);
}

/* The methods of the lines in s->sent, in order, for example
 * "initialize,initialized,thread/start,turn/start". */
static void sent_methods(seen *s, char *out, size_t size) {
    out[0] = '\0';
    const char *p = tt_str_cstr(&s->sent);
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        char line[4096];
        snprintf(line, sizeof line, "%.*s", (int)(n < sizeof line - 1 ? n : sizeof line - 1), p);
        cJSON *j = cJSON_Parse(line);
        const char *m = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "method"));
        size_t k = strlen(out);
        snprintf(out + k, size - k, "%s%s", k ? "," : "", m != NULL ? m : "answer");
        cJSON_Delete(j);
        p += n + (nl != NULL ? 1 : 0);
    }
}

static void done(tt_codex *c, seen *s) {
    tt_codex_free(c);
    tt_str_free(&s->deltas);
    tt_str_free(&s->sent);
}

static void declined_command_turn(void) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_EDITS);
    replay("fixtures/codex/appserver-command-declined.output.jsonl", &c, &s);
    char methods[512];
    sent_methods(&s, methods, sizeof methods);
    T_EQ_STR(methods, "initialize,initialized,thread/start,turn/start");
    /* thread/start uses the worktree and the edits sandbox; turn/start has
     * the thread ID and the prompt. */
    T_CONTAINS(tt_str_cstr(&s.sent), "\"cwd\":\"/wt/app\"");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"sandbox\":\"workspace-write\"");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"approvalPolicy\":\"on-request\"");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"threadId\":\"00000000-0000-4000-8000-000000000001\"");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"text\":\"Make note.txt\"");
    T_EQ_INT(s.count[TT_EV_READY], 1);
    T_EQ_STR(s.session, "00000000-0000-4000-8000-000000000001");
    T_EQ_STR(s.model, "gpt-6-astra");
    T_CHECK(s.count[TT_EV_TEXT_DELTA] > 0);
    T_CHECK(s.last_message[0] != '\0');
    T_CONTAINS(s.tools, "commandExecution");
    T_EQ_STR(s.approval_tool, "commandExecution");
    T_CHECK(s.approval_id[0] >= '0' && s.approval_id[0] <= '9');
    T_CONTAINS(s.approval_detail, "\"command\":\"");
    T_EQ_STR(s.pool_window, "seven_day");
    T_CHECK(s.pool_util > 0.12 && s.pool_util < 0.14);
    T_CHECK(s.pool_reset > 1796000000);
    T_EQ_INT(s.count[TT_EV_TURN_END], 1);
    T_EQ_INT(s.turn_error, 0);
    T_EQ_INT(s.count[TT_EV_LIMIT], 0);
    /* The answer goes back with the same JSON-RPC id. */
    tt_str a;
    tt_str_init(&a);
    T_EQ_INT(tt_codex_answer(&c, &s.approval, false, &a), TT_OK);
    char want[128];
    snprintf(want, sizeof want, "{\"id\":%s,\"result\":{\"decision\":\"decline\"}}\n", s.approval_id);
    T_EQ_STR(tt_str_cstr(&a), want);
    tt_str_free(&a);
    done(&c, &s);
}

static void accepted_file_change_turn(void) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_EDITS);
    replay("fixtures/codex/appserver-file-change.output.jsonl", &c, &s);
    T_EQ_STR(s.approval_tool, "fileChange");
    T_CONTAINS(s.approval_detail, "\"file_paths\"");
    T_CONTAINS(s.approval_detail, "note.txt");
    T_EQ_STR(s.last_message, "DONE");
    T_EQ_INT(s.count[TT_EV_TOOL_END], 1);
    tt_str a;
    tt_str_init(&a);
    T_EQ_INT(tt_codex_answer(&c, &s.approval, true, &a), TT_OK);
    T_EQ_STR(tt_str_cstr(&a), "{\"id\":0,\"result\":{\"decision\":\"accept\"}}\n");
    tt_str_free(&a);
    done(&c, &s);
}

static seen one(const char *line) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_EDITS);
    tt_str_clear(&s.sent);
    feed(&c, &s, line);
    seen copy = s;
    tt_str_init(&copy.deltas);
    tt_str_init(&copy.sent);
    tt_str_appendz(&copy.sent, tt_str_cstr(&s.sent));
    done(&c, &s);
    return copy;
}

static void grant_root_goes_into_the_approval(void) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_EDITS);
    feed(&c, &s, "{\"method\":\"item/started\",\"params\":{\"item\":{\"type\":\"fileChange\","
                 "\"id\":\"ch-1\",\"status\":\"inProgress\",\"changes\":[{\"path\":\"/wt/app/a.txt\","
                 "\"kind\":{\"type\":\"add\"},\"diff\":\"\"}]}}}");
    feed(&c, &s, "{\"id\":4,\"method\":\"item/fileChange/requestApproval\",\"params\":"
                 "{\"itemId\":\"ch-1\",\"grantRoot\":\"/\",\"threadId\":\"t\",\"turnId\":\"u\","
                 "\"startedAtMs\":0,\"reason\":null}}");
    T_CONTAINS(s.approval_detail, "\"grant_root\":\"/\"");
    T_CONTAINS(s.approval_detail, "/wt/app/a.txt");
    done(&c, &s);
}

static void failed_turns_are_classified(void) {
    seen s = one("{\"method\":\"turn/completed\",\"params\":{\"threadId\":\"t\",\"turn\":{\"id\":\"u\","
                 "\"items\":[],\"status\":\"failed\",\"error\":{\"message\":\"You've hit your usage "
                 "limit. Try again at Nov 28th, 2026 6:47 AM.\",\"codexErrorInfo\":\"usageLimitExceeded\"}}}}");
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_CONTAINS(s.limit_text, "usage limit");
    T_EQ_INT(s.count[TT_EV_TURN_END], 1);
    T_EQ_INT(s.turn_error, 1);
    tt_str_free(&s.sent);
    s = one("{\"method\":\"turn/completed\",\"params\":{\"turn\":{\"status\":\"failed\",\"error\":"
            "{\"message\":\"stream closed\",\"codexErrorInfo\":{\"responseStreamDisconnected\":"
            "{\"httpStatusCode\":null}}}}}}");
    T_EQ_INT(s.count[TT_EV_TRANSIENT], 1);
    tt_str_free(&s.sent);
    s = one("{\"method\":\"turn/completed\",\"params\":{\"turn\":{\"status\":\"failed\",\"error\":"
            "{\"message\":\"Too many requests\",\"codexErrorInfo\":\"rateLimitExceeded\"}}}}");
    T_EQ_INT(s.count[TT_EV_TRANSIENT], 1);
    T_EQ_INT(s.count[TT_EV_LIMIT], 0);
    tt_str_free(&s.sent);
    s = one("{\"method\":\"turn/completed\",\"params\":{\"turn\":{\"status\":\"failed\",\"error\":"
            "{\"message\":\"Sign in again\",\"codexErrorInfo\":\"unauthorized\"}}}}");
    T_EQ_INT(s.count[TT_EV_AUTH], 1);
    tt_str_free(&s.sent);
}

static void error_notifications(void) {
    seen s = one("{\"method\":\"error\",\"params\":{\"error\":{\"message\":\"retrying\","
                 "\"codexErrorInfo\":\"serverOverloaded\"},\"threadId\":\"t\",\"turnId\":\"u\","
                 "\"willRetry\":true}}");
    T_EQ_INT(s.count[TT_EV_TRANSIENT] + s.count[TT_EV_LIMIT] + s.count[TT_EV_ERROR], 0);
    tt_str_free(&s.sent);
    s = one("{\"method\":\"error\",\"params\":{\"error\":{\"message\":\"limit\","
            "\"codexErrorInfo\":\"usageLimitExceeded\"},\"threadId\":\"t\",\"turnId\":\"u\","
            "\"willRetry\":false}}");
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_INT(s.count[TT_EV_TURN_END], 0);
    tt_str_free(&s.sent);
}

static void reached_rate_limit_is_a_limit(void) {
    seen s = one("{\"method\":\"account/rateLimits/updated\",\"params\":{\"rateLimits\":{"
                 "\"primary\":{\"usedPercent\":100,\"windowDurationMins\":300,\"resetsAt\":1796300000},"
                 "\"rateLimitReachedType\":\"rate_limit_reached\"}}}");
    T_EQ_INT(s.count[TT_EV_POOL], 1);
    T_EQ_STR(s.pool_window, "five_hour");
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_STR(s.limit_window, "five_hour");
    T_EQ_INT(s.limit_reset, 1796300000);
    tt_str_free(&s.sent);
}

static void request_errors_end_the_turn(void) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_EDITS);
    feed(&c, &s, "{\"id\":1,\"result\":{\"userAgent\":\"x\"}}");
    feed(&c, &s, "{\"id\":2,\"error\":{\"code\":-32600,\"message\":\"bad model\"}}");
    T_EQ_INT(s.count[TT_EV_ERROR], 1);
    T_EQ_INT(s.count[TT_EV_TURN_END], 1);
    T_EQ_INT(s.turn_error, 1);
    done(&c, &s);
}

static void unknown_server_requests_get_an_error_answer(void) {
    seen s = one("{\"id\":7,\"method\":\"account/chatgptAuthTokens/refresh\",\"params\":{}}");
    T_EQ_STR(tt_str_cstr(&s.sent),
             "{\"id\":7,\"error\":{\"code\":-32601,\"message\":\"tagteam does not support this request\"}}\n");
    tt_str_free(&s.sent);
}

static void sandbox_follows_the_policy(void) {
    tt_codex c;
    seen s;
    start(&c, &s, TT_APPROVE_NONE);
    feed(&c, &s, "{\"id\":1,\"result\":{}}");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"sandbox\":\"read-only\"");
    done(&c, &s);
    start(&c, &s, TT_APPROVE_ALL);
    feed(&c, &s, "{\"id\":1,\"result\":{}}");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"sandbox\":\"danger-full-access\"");
    T_CONTAINS(tt_str_cstr(&s.sent), "\"approvalPolicy\":\"never\"");
    done(&c, &s);
}

static void command_line(void) {
    const char *args[] = {"-c", "model_reasoning_effort=\"high\""};
    tt_agent_cfg a = {"codex", TT_ADAPTER_CODEX, "/bin/codex", NULL, 0, args, 2, "openai",
                      "openai", TT_CLASS_W};
    tt_launch l = {&a, "gpt-6-astra", NULL, NULL, "t-01", "/wt", TT_APPROVE_EDITS};
    tt_arena arena = {0};
    const char **argv = NULL, **envp = NULL;
    T_EQ_INT(tt_codex_command(&l, &arena, &argv, &envp), TT_OK);
    T_EQ_STR(argv[0], "/bin/codex");
    T_EQ_STR(argv[1], "-c");
    T_EQ_STR(argv[3], "app-server");
    T_CHECK(argv[4] == NULL);
    tt_arena_free(&arena);
}

static void model_goes_into_thread_start(void) {
    tt_codex c;
    tt_agent_cfg a = {"codex", TT_ADAPTER_CODEX, "codex", NULL, 0, NULL, 0, "openai", "openai",
                      TT_CLASS_W};
    tt_launch l = {&a, "gpt-6-sol", NULL, "thread-9", "t-01", "/wt", TT_APPROVE_EDITS};
    tt_codex_init(&c, &l);
    tt_str out;
    tt_str_init(&out);
    tt_codex_start(&c, "go on", &out);
    tt_event ev[4];
    size_t n;
    tt_codex_decode(&c, "{\"id\":1,\"result\":{}}", ev, 4, &n, &out);
    /* A resume uses thread/resume with the old thread ID and the model. */
    T_CONTAINS(tt_str_cstr(&out), "\"method\":\"thread/resume\"");
    T_CONTAINS(tt_str_cstr(&out), "\"threadId\":\"thread-9\"");
    T_CONTAINS(tt_str_cstr(&out), "\"model\":\"gpt-6-sol\"");
    tt_str_free(&out);
    tt_codex_free(&c);
}

void suite_codex(void) {
    T_RUN(declined_command_turn);
    T_RUN(accepted_file_change_turn);
    T_RUN(grant_root_goes_into_the_approval);
    T_RUN(failed_turns_are_classified);
    T_RUN(error_notifications);
    T_RUN(reached_rate_limit_is_a_limit);
    T_RUN(request_errors_end_the_turn);
    T_RUN(unknown_server_requests_get_an_error_answer);
    T_RUN(sandbox_follows_the_policy);
    T_RUN(command_line);
    T_RUN(model_goes_into_thread_start);
}
