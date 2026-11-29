/* test_claude.c: tests for the Claude Code stream-json adapter. */
#include "tagteam/claude.h"
#include "t.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct summary {
    int count[TT_EV_ERROR + 1];
    char session[64], model[64];
    tt_str deltas;
    char last_message[256];
    char tools[128];
    char approval_tool[32], approval_id[64], approval_detail[512];
    char pool_window[64];
    double pool_util;
    long long pool_reset;
    char limit_window[64], limit_scope[32], limit_text[256];
    long long limit_reset;
    char turn_text[128];
    int turn_error;
    int parse_errors;
} summary;

static void copy(char *dst, size_t n, const char *src) {
    tt_copy(dst, n, src != NULL ? src : "");
}

static void collect(summary *s, const tt_event *e) {
    s->count[e->kind]++;
    switch (e->kind) {
    case TT_EV_SESSION:
        copy(s->session, sizeof s->session, e->id);
        copy(s->model, sizeof s->model, e->text);
        break;
    case TT_EV_TEXT_DELTA: tt_str_appendz(&s->deltas, e->text); break;
    case TT_EV_MESSAGE: copy(s->last_message, sizeof s->last_message, e->text); break;
    case TT_EV_TOOL_START:
        if (strlen(s->tools) + strlen(e->tool) + 2 < sizeof s->tools) {
            size_t n = strlen(s->tools);
            snprintf(s->tools + n, sizeof s->tools - n, "%s%s", n ? "," : "", e->tool);
        }
        break;
    case TT_EV_APPROVAL:
        copy(s->approval_tool, sizeof s->approval_tool, e->tool);
        copy(s->approval_id, sizeof s->approval_id, e->id);
        copy(s->approval_detail, sizeof s->approval_detail, e->detail);
        break;
    case TT_EV_POOL:
        copy(s->pool_window, sizeof s->pool_window, e->window);
        s->pool_util = e->utilization;
        s->pool_reset = e->resets_at;
        break;
    case TT_EV_LIMIT:
        copy(s->limit_window, sizeof s->limit_window, e->window);
        copy(s->limit_scope, sizeof s->limit_scope, e->model_scope);
        copy(s->limit_text, sizeof s->limit_text, e->text);
        s->limit_reset = e->resets_at;
        break;
    case TT_EV_TURN_END:
        copy(s->turn_text, sizeof s->turn_text, e->text);
        s->turn_error = e->is_error;
        break;
    default: break;
    }
}

static void decode_line(tt_claude *c, summary *s, const char *line) {
    tt_event ev[8];
    size_t n = 0;
    if (tt_claude_decode(c, line, ev, 8, &n) != TT_OK) {
        s->parse_errors++;
        return;
    }
    for (size_t i = 0; i < n; i++)
        collect(s, &ev[i]);
}

static void decode_file(const char *path, summary *s) {
    memset(s, 0, sizeof *s);
    tt_str_init(&s->deltas);
    s->pool_util = -1;
    FILE *f = fopen(path, "r");
    T_CHECK(f != NULL);
    if (f == NULL)
        return;
    tt_claude c;
    tt_claude_init(&c);
    char *buf = NULL;
    size_t cap = 0;
    ssize_t len;
    while ((len = getline(&buf, &cap, f)) > 0) {
        if (buf[len - 1] == '\n')
            buf[len - 1] = '\0';
        decode_line(&c, s, buf);
    }
    free(buf);
    fclose(f);
    tt_claude_free(&c);
}

static void tool_turn_events(void) {
    summary s;
    decode_file("fixtures/claude/stream-tool-turn.output.jsonl", &s);
    T_EQ_INT(s.parse_errors, 0);
    T_EQ_INT(s.count[TT_EV_READY], 1);
    T_EQ_INT(s.count[TT_EV_SESSION], 1);
    T_CHECK(strncmp(s.session, "00000000-0000-4000-8000-", 24) == 0);
    T_EQ_STR(s.model, "claude-haiku-5-5");
    T_CHECK(s.count[TT_EV_TEXT_DELTA] > 0);
    T_CONTAINS(tt_str_cstr(&s.deltas), "DONE");
    T_EQ_STR(s.last_message, "DONE");
    T_EQ_STR(s.tools, "Bash");
    T_EQ_INT(s.count[TT_EV_TOOL_END], 1);
    T_EQ_STR(s.pool_window, "seven_day");
    T_CHECK(s.pool_util >= 0 && s.pool_util <= 1);
    T_CHECK(s.pool_reset > 1796000000);
    T_EQ_INT(s.count[TT_EV_TURN_END], 1);
    T_EQ_STR(s.turn_text, "DONE");
    T_EQ_INT(s.turn_error, 0);
    T_EQ_INT(s.count[TT_EV_LIMIT], 0);
    T_EQ_INT(s.count[TT_EV_APPROVAL], 0);
    tt_str_free(&s.deltas);
}

static void permission_request_event(void) {
    summary s;
    decode_file("fixtures/claude/stream-permission-turn.output.jsonl", &s);
    T_EQ_INT(s.parse_errors, 0);
    T_EQ_INT(s.count[TT_EV_APPROVAL], 1);
    T_EQ_STR(s.approval_tool, "Write");
    T_CHECK(strncmp(s.approval_id, "00000000-0000-4000-8000-", 24) == 0);
    T_CONTAINS(s.approval_detail, "note.txt");
    /* The answer in the input fixture has the same request ID. */
    FILE *f = fopen("fixtures/claude/stream-permission-turn.input.jsonl", "r");
    char input[8192] = {0};
    size_t got = f != NULL ? fread(input, 1, sizeof input - 1, f) : 0;
    if (f != NULL)
        fclose(f);
    input[got] = '\0';
    char want[128];
    snprintf(want, sizeof want, "\"request_id\":\"%s\"", s.approval_id);
    T_CONTAINS(input, want);
    T_EQ_STR(s.turn_text, "DONE");
    tt_str_free(&s.deltas);
}

static void model_limit_from_a_transcript_line(void) {
    summary s;
    decode_file("fixtures/claude/transcript-fable-limit-time.jsonl", &s);
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_STR(s.limit_window, "seven_day_overage_included");
    T_EQ_STR(s.limit_scope, "fable");
    T_EQ_INT(s.limit_reset, 1795910400);
    T_CONTAINS(s.limit_text, "Fable limit");
    T_EQ_INT(s.count[TT_EV_MESSAGE], 0);
    tt_str_free(&s.deltas);
}

static void weekly_limit_has_no_model_scope(void) {
    summary s;
    decode_file("fixtures/claude/transcript-weekly-limit.jsonl", &s);
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_STR(s.limit_window, "seven_day");
    T_EQ_STR(s.limit_scope, "");
    T_EQ_INT(s.limit_reset, 1795676400);
    tt_str_free(&s.deltas);
}

static void normal_assistant_line_is_a_message(void) {
    summary s;
    decode_file("fixtures/claude/transcript-normal-assistant.jsonl", &s);
    T_EQ_INT(s.count[TT_EV_LIMIT], 0);
    T_EQ_STR(s.last_message, "I read the files first. Then I run the tests.");
    tt_str_free(&s.deltas);
}

static summary decode_one(const char *line) {
    summary s;
    memset(&s, 0, sizeof s);
    tt_str_init(&s.deltas);
    s.pool_util = -1;
    tt_claude c;
    tt_claude_init(&c);
    decode_line(&c, &s, line);
    tt_claude_free(&c);
    tt_str_free(&s.deltas);
    return s;
}

static void result_errors_are_classified(void) {
    summary s = decode_one("{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":true,"
                           "\"api_error_status\":529,\"result\":\"Overloaded\"}");
    T_EQ_INT(s.count[TT_EV_TRANSIENT], 1);
    T_EQ_INT(s.count[TT_EV_TURN_END], 1);
    T_EQ_INT(s.turn_error, 1);
    s = decode_one("{\"type\":\"result\",\"is_error\":true,\"api_error_status\":401,"
                   "\"result\":\"Invalid API key\"}");
    T_EQ_INT(s.count[TT_EV_AUTH], 1);
    s = decode_one("{\"type\":\"result\",\"is_error\":true,\"api_error_status\":429,"
                   "\"result\":\"You've hit your session limit\"}");
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_STR(s.limit_scope, "");
    s = decode_one("{\"type\":\"result\",\"is_error\":true,\"result\":\"Something failed\"}");
    T_EQ_INT(s.count[TT_EV_ERROR], 1);
}

static void rejected_rate_limit_event_is_a_limit(void) {
    summary s = decode_one("{\"type\":\"rate_limit_event\",\"rate_limit_info\":{\"status\":\"rejected\","
                           "\"resetsAt\":1796281200,\"rateLimitType\":\"five_hour\"}}");
    T_EQ_INT(s.count[TT_EV_POOL], 1);
    T_EQ_INT(s.count[TT_EV_LIMIT], 1);
    T_EQ_STR(s.limit_window, "five_hour");
    T_EQ_INT(s.limit_reset, 1796281200);
}

static void assistant_error_kinds(void) {
    summary s = decode_one("{\"type\":\"assistant\",\"error\":\"server_error\",\"message\":"
                           "{\"content\":[{\"type\":\"text\",\"text\":\"API Error: 500\"}]}}");
    T_EQ_INT(s.count[TT_EV_TRANSIENT], 1);
    T_EQ_INT(s.count[TT_EV_MESSAGE], 0);
    s = decode_one("{\"type\":\"assistant\",\"error\":\"authentication_failed\",\"message\":"
                   "{\"content\":[{\"type\":\"text\",\"text\":\"Please log in\"}]}}");
    T_EQ_INT(s.count[TT_EV_AUTH], 1);
}

static void not_json_is_a_parse_error(void) {
    summary s = decode_one("not json");
    T_EQ_INT(s.parse_errors, 1);
    s = decode_one("{\"type\":\"system\",\"subtype\":\"hook_started\"}");
    T_EQ_INT(s.parse_errors, 0);
    T_EQ_INT(s.count[TT_EV_ERROR], 0);
}

static void encoders(void) {
    tt_str o;
    tt_str_init(&o);
    T_EQ_INT(tt_claude_encode_init(&o, "r0"), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"control_request\",\"request_id\":\"r0\","
                              "\"request\":{\"subtype\":\"initialize\"}}\n");
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_user(&o, "fix \"it\"\n"), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"user\",\"message\":{\"role\":\"user\","
                              "\"content\":\"fix \\\"it\\\"\\n\"}}\n");
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_allow(&o, "r1", "{\"a\":1}"), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"control_response\",\"response\":{\"subtype\":\"success\","
                              "\"request_id\":\"r1\",\"response\":{\"behavior\":\"allow\","
                              "\"updatedInput\":{\"a\":1}}}}\n");
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_allow(&o, "r1", "not json"), TT_EPARSE);
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_deny(&o, "r2", "The user said no."), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"control_response\",\"response\":{\"subtype\":\"success\","
                              "\"request_id\":\"r2\",\"response\":{\"behavior\":\"deny\","
                              "\"message\":\"The user said no.\"}}}\n");
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_set_model(&o, "r3", "opus"), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"control_request\",\"request_id\":\"r3\","
                              "\"request\":{\"subtype\":\"set_model\",\"model\":\"opus\"}}\n");
    tt_str_clear(&o);
    T_EQ_INT(tt_claude_encode_interrupt(&o, "r4"), TT_OK);
    T_EQ_STR(tt_str_cstr(&o), "{\"type\":\"control_request\",\"request_id\":\"r4\","
                              "\"request\":{\"subtype\":\"interrupt\"}}\n");
    tt_str_free(&o);
}

static void join(const char *const *v, tt_str *out) {
    tt_str_clear(out);
    for (size_t i = 0; v[i] != NULL; i++)
        tt_str_appendf(out, "%s%s", i ? " " : "", v[i]);
}

static const char *env_value(const char *const *envp, const char *name) {
    size_t n = strlen(name);
    for (size_t i = 0; envp[i] != NULL; i++)
        if (strncmp(envp[i], name, n) == 0 && envp[i][n] == '=')
            return envp[i] + n + 1;
    return NULL;
}

static int env_count(const char *const *envp, const char *name) {
    size_t n = strlen(name);
    int c = 0;
    for (size_t i = 0; envp[i] != NULL; i++)
        if (strncmp(envp[i], name, n) == 0 && envp[i][n] == '=')
            c++;
    return c;
}

static void command_line_for_a_new_session(void) {
    const char *args[] = {"--permission-mode", "acceptEdits"};
    tt_kv env[] = {{"CLAUDE_CONFIG_DIR", "/p/.claude-work"}};
    tt_agent_cfg a = {"claude-work", TT_ADAPTER_CLAUDE, "/bin/claude", env, 1, args, 2,
                      "anthropic-work", "anthropic", TT_CLASS_W};
    tt_launch l = {&a, "opus", "S-1", NULL, "oauth-01", "/wt", TT_APPROVE_EDITS};
    tt_arena arena = {0};
    const char **argv = NULL, **envp = NULL;
    setenv("CLAUDE_CONFIG_DIR", "/old", 1);
    T_EQ_INT(tt_claude_command(&l, &arena, &argv, &envp), TT_OK);
    tt_str s;
    tt_str_init(&s);
    join(argv, &s);
    T_EQ_STR(tt_str_cstr(&s),
             "/bin/claude --permission-mode acceptEdits -p --input-format stream-json "
             "--output-format stream-json --verbose --include-partial-messages "
             "--permission-prompt-tool stdio --model opus --session-id S-1 "
             "--settings {\"autoContinueAtUsageLimit\":false}");
    T_EQ_STR(env_value(envp, "CLAUDE_CONFIG_DIR"), "/p/.claude-work");
    T_EQ_INT(env_count(envp, "CLAUDE_CONFIG_DIR"), 1);
    T_EQ_STR(env_value(envp, "TAGTEAM_RUN_ID"), "oauth-01");
    T_CHECK(env_value(envp, "PATH") != NULL);
    unsetenv("CLAUDE_CONFIG_DIR");
    tt_str_free(&s);
    tt_arena_free(&arena);
}

static void command_line_for_resume_and_own_settings(void) {
    const char *args[] = {"--settings", "/p/zai-settings.json"};
    tt_agent_cfg a = {"claude-zai", TT_ADAPTER_CLAUDE, "claude", NULL, 0, args, 2, "zai", "zai",
                      TT_CLASS_C};
    tt_launch l = {&a, "default", NULL, "R-9", "x-02", "/wt", TT_APPROVE_EDITS};
    tt_arena arena = {0};
    const char **argv = NULL, **envp = NULL;
    T_EQ_INT(tt_claude_command(&l, &arena, &argv, &envp), TT_OK);
    tt_str s;
    tt_str_init(&s);
    join(argv, &s);
    T_EQ_STR(tt_str_cstr(&s),
             "claude --settings /p/zai-settings.json -p --input-format stream-json "
             "--output-format stream-json --verbose --include-partial-messages "
             "--permission-prompt-tool stdio --resume R-9");
    tt_str_free(&s);
    tt_arena_free(&arena);
}

static void event_names(void) {
    T_EQ_STR(tt_event_name(TT_EV_LIMIT), "limit");
    T_EQ_STR(tt_event_name(TT_EV_TEXT_DELTA), "text_delta");
}

void suite_claude(void) {
    T_RUN(tool_turn_events);
    T_RUN(permission_request_event);
    T_RUN(model_limit_from_a_transcript_line);
    T_RUN(weekly_limit_has_no_model_scope);
    T_RUN(normal_assistant_line_is_a_message);
    T_RUN(result_errors_are_classified);
    T_RUN(rejected_rate_limit_event_is_a_limit);
    T_RUN(assistant_error_kinds);
    T_RUN(not_json_is_a_parse_error);
    T_RUN(encoders);
    T_RUN(command_line_for_a_new_session);
    T_RUN(command_line_for_resume_and_own_settings);
    T_RUN(event_names);
}
