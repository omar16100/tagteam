/* test_policy.c: tests for the ttfix tool policy. */
#include "../../tools/ttfix/policy.h"
#include "t.h"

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

void suite_policy(void) {
    T_RUN(bash_only_the_expected_command);
    T_RUN(write_only_inside_the_scratch_dir);
    T_RUN(other_tools_are_denied);
}
