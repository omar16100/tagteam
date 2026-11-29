/* test_scrub.c: tests for the ttfix scrubber. */
#include "../../tools/ttfix/scrub.h"
#include "t.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static tt_str g_text, g_line;

static const char *text(ttfix_scrub *s, const char *in) {
    tt_str_clear(&g_text);
    T_EQ_INT(ttfix_scrub_text(s, in, &g_text), TT_OK);
    return tt_str_cstr(&g_text);
}

static const char *line(ttfix_scrub *s, const char *in) {
    tt_str_clear(&g_line);
    T_EQ_INT(ttfix_scrub_line(s, in, &g_line), TT_OK);
    return tt_str_cstr(&g_line);
}

static void id_keys_get_stable_fake_ids(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    T_EQ_STR(line(&s, "{\"uuid\":\"abc\",\"sessionId\":\"abc\",\"requestId\":\"req_9\"}"),
             "{\"uuid\":\"00000000-0000-4000-8000-000000000001\","
             "\"sessionId\":\"00000000-0000-4000-8000-000000000001\","
             "\"requestId\":\"00000000-0000-4000-8000-000000000002\"}");
    T_EQ_STR(line(&s, "{\"id\":\"00000000-0000-4000-8000-000000000042\"}"),
             "{\"id\":\"00000000-0000-4000-8000-000000000042\"}");
    ttfix_scrub_free(&s);
}

static void linked_ids_stay_linked(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    /* An ID with a UUID inside keeps its prefix, in each field. */
    T_EQ_STR(line(&s, "{\"id\":\"exec-7aa6fef5-5f4e-4ac9-8fcb-19c4de299a70\","
                      "\"itemId\":\"exec-7aa6fef5-5f4e-4ac9-8fcb-19c4de299a70\"}"),
             "{\"id\":\"exec-00000000-0000-4000-8000-000000000001\","
             "\"itemId\":\"exec-00000000-0000-4000-8000-000000000001\"}");
    /* An ID without a UUID gets the same fake ID under each ID key. */
    T_EQ_STR(line(&s, "{\"id\":\"toolu_01ABC\",\"tool_use_id\":\"toolu_01ABC\",\"threadId\":\"t-x\"}"),
             "{\"id\":\"00000000-0000-4000-8000-000000000002\","
             "\"tool_use_id\":\"00000000-0000-4000-8000-000000000002\","
             "\"threadId\":\"00000000-0000-4000-8000-000000000003\"}");
    ttfix_scrub_free(&s);
}

static void paths_emails_and_uuids_in_text(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, "/Users/alice"), TT_OK);
    T_EQ_STR(text(&s, "/Users/alice/src and /Users/bob.x/y"), "/home/user/src and /home/user/y");
    T_EQ_STR(text(&s, "mail a.b+c@mail.example.org now"), "mail user@example.com now");
    T_EQ_STR(text(&s, "id 7aa6fef5-5f4e-4ac9-8fcb-19c4de299a70."),
             "id 00000000-0000-4000-8000-000000000001.");
    T_EQ_STR(text(&s, "tcp [2402:1980:9c6:c6a2::1]:57197 down"), "tcp [2001:db8::1]:443 down");
    ttfix_scrub_free(&s);
}

static void tokens_and_time_zones(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    T_EQ_STR(text(&s, "key sk-ant-abcdefghijklmnop end"), "key <redacted> end");
    T_EQ_STR(text(&s, "ghp_0123456789abcdefXYZ"), "<redacted>");
    T_EQ_STR(text(&s, "resets 8am (Asia/Hong_Kong)"), "resets 8am (Asia/Shanghai)");
    T_EQ_STR(text(&s, "Australia/Perth"), "Asia/Shanghai");
    ttfix_scrub_free(&s);
}

static void fixed_keys_get_neutral_values(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    T_EQ_STR(line(&s, "{\"cwd\":\"/work/secret\",\"gitBranch\":\"web/ticket_1\","
                      "\"creator_user_id\":\"user-X\",\"last_agent_message\":\"work notes\","
                      "\"runtime_workspace_roots\":[\"/work/secret\"],\"last_agent_message_n\":1}"),
             "{\"cwd\":\"/home/user/src/app.tagteam/demo\",\"gitBranch\":\"tagteam/demo\","
             "\"creator_user_id\":\"user-000000000000000000000000\","
             "\"last_agent_message\":\"Done. The tests pass.\","
             "\"runtime_workspace_roots\":[\"/home/user/src/app.tagteam/demo\"],"
             "\"last_agent_message_n\":1}");
    T_EQ_STR(line(&s, "{\"last_agent_message\":null}"), "{\"last_agent_message\":null}");
    ttfix_scrub_free(&s);
}

static void environment_lists_and_hook_output_are_emptied(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    T_EQ_STR(line(&s, "{\"commands\":[{\"name\":\"work-skill\"}],\"skills\":[\"a\"],"
                      "\"plugins\":[{\"name\":\"p\"}],\"mcp_servers\":[{\"name\":\"m\"}],"
                      "\"slash_commands\":[\"x\"],\"tools\":[\"Bash\"],\"agents\":[\"rev\"],"
                      "\"memory_paths\":{\"user\":\"/m\"},\"models\":[{\"value\":\"haiku\"}]}"),
             "{\"commands\":[],\"skills\":[],\"plugins\":[],\"mcp_servers\":[],"
             "\"slash_commands\":[],\"tools\":[],\"agents\":[],\"memory_paths\":[],"
             "\"models\":[{\"value\":\"haiku\"}]}");
    T_EQ_STR(line(&s, "{\"subtype\":\"hook_response\",\"output\":\"private text\","
                      "\"stdout\":\"x\",\"stderr\":\"y\",\"exit_code\":0}"),
             "{\"subtype\":\"hook_response\",\"output\":\"\",\"stdout\":\"\",\"stderr\":\"\","
             "\"exit_code\":0}");
    ttfix_scrub_free(&s);
}

static void long_strings_are_cut_by_characters(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    tt_str in, want;
    tt_str_init(&in);
    tt_str_init(&want);
    /* 500 two-byte characters under a normal key: cut to 400 characters. */
    tt_str_appendz(&in, "{\"note\":\"");
    for (int i = 0; i < 500; i++)
        tt_str_appendz(&in, "\xc3\xa9");
    tt_str_appendz(&in, "\"}");
    tt_str_appendz(&want, "{\"note\":\"");
    for (int i = 0; i < 400; i++)
        tt_str_appendz(&want, "\xc3\xa9");
    tt_str_appendz(&want, "...[cut]\"}");
    T_EQ_STR(line(&s, tt_str_cstr(&in)), tt_str_cstr(&want));
    /* The same length under "text" stays (its limit is 1600). */
    tt_str_clear(&in);
    tt_str_appendz(&in, "{\"text\":\"");
    for (int i = 0; i < 500; i++)
        tt_str_appendz(&in, "a");
    tt_str_appendz(&in, "\"}");
    T_EQ_STR(line(&s, tt_str_cstr(&in)), tt_str_cstr(&in));
    tt_str_free(&in);
    tt_str_free(&want);
    ttfix_scrub_free(&s);
}

static void bad_json_is_an_error(void) {
    ttfix_scrub s;
    tt_str out;
    tt_str_init(&out);
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    T_EQ_INT(ttfix_scrub_line(&s, "{not json", &out), TT_EPARSE);
    tt_str_free(&out);
    ttfix_scrub_free(&s);
}

/* Each committed fixture line is already scrubbed: a second scrub must not
 * change it. The runner starts in tests/, so the fixtures are here. */
static void committed_fixtures_are_stable(void) {
    const char *dirs[] = {"fixtures/claude", "fixtures/codex", "fixtures/agy"};
    int files = 0;
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        DIR *dir = opendir(dirs[d]);
        T_CHECK(dir != NULL);
        if (dir == NULL)
            continue;
        struct dirent *e;
        while ((e = readdir(dir)) != NULL) {
            size_t n = strlen(e->d_name);
            if (n < 7 || strcmp(e->d_name + n - 6, ".jsonl") != 0)
                continue;
            char path[512];
            snprintf(path, sizeof path, "%s/%s", dirs[d], e->d_name);
            FILE *f = fopen(path, "r");
            if (f == NULL)
                continue;
            files++;
            ttfix_scrub s;
            ttfix_scrub_init(&s, NULL);
            char *buf = NULL;
            size_t cap = 0;
            ssize_t len;
            while ((len = getline(&buf, &cap, f)) > 0) {
                if (buf[len - 1] == '\n')
                    buf[len - 1] = '\0';
                tt_str out;
                tt_str_init(&out);
                T_EQ_INT(ttfix_scrub_line(&s, buf, &out), TT_OK);
                cJSON *a = cJSON_Parse(buf), *b = cJSON_Parse(tt_str_cstr(&out));
                if (!cJSON_Compare(a, b, 1))
                    T_FAIL("%s changes after a second scrub", path);
                cJSON_Delete(a);
                cJSON_Delete(b);
                tt_str_free(&out);
            }
            free(buf);
            fclose(f);
            ttfix_scrub_free(&s);
        }
        closedir(dir);
    }
    T_CHECK(files >= 10);
}

static void stream_filters_and_scrubs(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, NULL), TT_OK);
    FILE *in = tmpfile(), *out = tmpfile();
    fputs("{\"a\":\"keep rate_limit\",\"uuid\":\"x\"}\n"
          "{\"a\":\"drop\"}\n"
          "{\"a\":\"keep rate_limit 2\"}\n"
          "{\"a\":\"keep rate_limit 3\"}\n", in);
    rewind(in);
    const char *match[] = {"keep", "rate_limit", NULL};
    ttfix_filter f = {match, 2, false};
    size_t n = 0;
    T_EQ_INT(ttfix_scrub_stream(&s, in, out, &f, &n), TT_OK);
    T_EQ_INT(n, 2);
    rewind(out);
    char buf[256] = {0};
    size_t got = fread(buf, 1, sizeof buf - 1, out);
    buf[got] = '\0';
    T_EQ_STR(buf, "{\"a\":\"keep rate_limit\",\"uuid\":\"00000000-0000-4000-8000-000000000001\"}\n"
                  "{\"a\":\"keep rate_limit 2\"}\n");
    fclose(in);
    fclose(out);
    ttfix_scrub_free(&s);
}

static void stream_text_mode_and_bad_json(void) {
    ttfix_scrub s;
    T_EQ_INT(ttfix_scrub_init(&s, "/Users/alice"), TT_OK);
    FILE *in = tmpfile(), *out = tmpfile();
    fputs("E1121 log for /Users/alice/x\nnot json\n", in);
    rewind(in);
    ttfix_filter text = {NULL, 0, true};
    size_t n = 0;
    T_EQ_INT(ttfix_scrub_stream(&s, in, out, &text, &n), TT_OK);
    T_EQ_INT(n, 2);
    rewind(out);
    char buf[128] = {0};
    size_t got = fread(buf, 1, sizeof buf - 1, out);
    buf[got] = '\0';
    T_EQ_STR(buf, "E1121 log for /home/user/x\nnot json\n");
    rewind(in);
    ttfix_filter json = {NULL, 0, false};
    T_EQ_INT(ttfix_scrub_stream(&s, in, out, &json, &n), TT_EPARSE);
    fclose(in);
    fclose(out);
    ttfix_scrub_free(&s);
}

void suite_scrub(void) {
    T_RUN(stream_filters_and_scrubs);
    T_RUN(stream_text_mode_and_bad_json);
    T_RUN(id_keys_get_stable_fake_ids);
    T_RUN(linked_ids_stay_linked);
    T_RUN(paths_emails_and_uuids_in_text);
    T_RUN(tokens_and_time_zones);
    T_RUN(fixed_keys_get_neutral_values);
    T_RUN(environment_lists_and_hook_output_are_emptied);
    T_RUN(long_strings_are_cut_by_characters);
    T_RUN(bad_json_is_an_error);
    T_RUN(committed_fixtures_are_stable);
    tt_str_free(&g_text);
    tt_str_free(&g_line);
}
