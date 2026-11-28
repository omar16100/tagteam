/* policy.c: the tool calls that "ttfix record-claude" allows. */
#include "policy.h"

#include <string.h>

#define EXPECTED_COMMAND "echo tagteam-ok"

static bool has_prefix_dir(const char *path, const char *dir) {
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && path[n] == '/';
}

/* An absolute path with no ".." part, inside dir (macOS also shows /tmp as
 * /private/tmp). */
static bool inside(const char *path, const char *dir) {
    if (path == NULL || path[0] != '/' || dir == NULL || dir[0] != '/')
        return false;
    for (const char *p = path; (p = strstr(p, "..")) != NULL; p += 2)
        if ((p == path || p[-1] == '/') && (p[2] == '/' || p[2] == '\0'))
            return false;
    if (has_prefix_dir(path, dir))
        return true;
    static const char PRIVATE[] = "/private";
    return strncmp(path, PRIVATE, sizeof PRIVATE - 1) == 0 &&
           has_prefix_dir(path + sizeof PRIVATE - 1, dir);
}

bool ttfix_tool_allowed(const char *tool, const cJSON *input, const char *scratch_dir) {
    if (tool == NULL || input == NULL)
        return false;
    if (strcmp(tool, "Bash") == 0) {
        const cJSON *cmd = cJSON_GetObjectItemCaseSensitive(input, "command");
        return cJSON_IsString(cmd) && strcmp(cmd->valuestring, EXPECTED_COMMAND) == 0;
    }
    if (strcmp(tool, "Write") == 0 || strcmp(tool, "Edit") == 0) {
        const cJSON *fp = cJSON_GetObjectItemCaseSensitive(input, "file_path");
        return cJSON_IsString(fp) && inside(fp->valuestring, scratch_dir);
    }
    return false;
}
