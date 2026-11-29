/* test_policy.c: tests for the ttfix tool policy. */
#include "../../tools/ttfix/policy.h"
#include "helpers.h"
#include "t.h"

#include <stdio.h>

static bool allowed(const char *tool, const char *input_json) {
    cJSON *input = cJSON_Parse(input_json);
    bool ok = ttfix_tool_allowed(tool, input, "/tmp/ttfix-claude.abc");
    cJSON_Delete(input);
    return ok;
}

static void bash_only_the_expected_command(void) {
    T_CHECK(allowed("Bash", "{\"command\":\"echo tagteam-ok\"}"));
    T_CHECK(!allowed("Bash", "{\"command\":\"echo tagteam-ok; rm -rf ~\"}"));
    T_CHECK(!allowed("Bash", "{\"command\":\"curl example.com\"}"));
    T_CHECK(!allowed("Bash", "{}"));
}

static void write_only_inside_the_scratch_dir(void) {
    T_CHECK(allowed("Write", "{\"file_path\":\"/tmp/ttfix-claude.abc/note.txt\",\"content\":\"hi\"}"));
    T_CHECK(allowed("Edit", "{\"file_path\":\"/private/tmp/ttfix-claude.abc/sub/a.txt\"}"));
    T_CHECK(!allowed("Write", "{\"file_path\":\"/tmp/ttfix-claude.abc/../../etc/x\"}"));
    T_CHECK(!allowed("Write", "{\"file_path\":\"/tmp/ttfix-claude.abcdef/x\"}"));
    T_CHECK(!allowed("Write", "{\"file_path\":\"/home/user/.ssh/config\"}"));
    T_CHECK(!allowed("Write", "{\"file_path\":\"note.txt\"}"));
}

static void other_tools_are_denied(void) {
    T_CHECK(!allowed("WebFetch", "{\"url\":\"https://example.com\"}"));
    T_CHECK(!allowed("Read", "{\"file_path\":\"/tmp/ttfix-claude.abc/x\"}"));
    T_CHECK(!allowed(NULL, "{}"));
}

static void codex_changes_only_in_the_scratch_dir(void) {
    char dir[1024];
    T_EQ_INT(th_tmpdir(dir, sizeof dir), 0);
    char json[2400];
    snprintf(json, sizeof json,
             "{\"type\":\"fileChange\",\"changes\":[{\"path\":\"%s/note.txt\",\"kind\":\"add\","
             "\"diff\":\"\"},{\"path\":\"%s/sub/b.txt\",\"kind\":\"add\",\"diff\":\"\"}]}",
             dir, dir);
    cJSON *ok = cJSON_Parse(json);
    T_CHECK(ttfix_codex_change_allowed(ok, dir));
    cJSON_Delete(ok);
    snprintf(json, sizeof json,
             "{\"type\":\"fileChange\",\"changes\":[{\"path\":\"%s/note.txt\"},"
             "{\"path\":\"/etc/hosts\"}]}",
             dir);
    cJSON *bad = cJSON_Parse(json);
    T_CHECK(!ttfix_codex_change_allowed(bad, dir));
    cJSON_Delete(bad);
    cJSON *empty = cJSON_Parse("{\"type\":\"fileChange\",\"changes\":[]}");
    T_CHECK(!ttfix_codex_change_allowed(empty, dir));
    cJSON_Delete(empty);
    T_CHECK(!ttfix_codex_change_allowed(NULL, dir));
}

static void codex_command_only_the_expected_one(void) {
    T_CHECK(ttfix_codex_command_allowed("echo tagteam-ok"));
    T_CHECK(!ttfix_codex_command_allowed("echo tagteam-ok && rm -rf ~"));
    T_CHECK(!ttfix_codex_command_allowed(NULL));
}

void suite_policy(void) {
    T_RUN(codex_changes_only_in_the_scratch_dir);
    T_RUN(codex_command_only_the_expected_one);
    T_RUN(bash_only_the_expected_command);
    T_RUN(write_only_inside_the_scratch_dir);
    T_RUN(other_tools_are_denied);
}
