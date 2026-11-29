/* fake_claude.c: a fake Claude Code that speaks stream-json, for tests.
 *
 * It reads one JSON line for each message on stdin and answers like
 * "claude -p --input-format stream-json --output-format stream-json".
 *
 *   FAKE_CLAUDE_MODE  ok (default): reply "Hello" in two text parts
 *                     tool: ask to Write out.txt; write it if allowed
 *                     limit: a session limit (429) that resets in 1 h
 *                     transient: an overload error (529)
 *                     auth: a login error (401)
 *                     crash: exit with status 3 after the init line
 *   FAKE_CLAUDE_LOG   a file; gets "argv: ..." and each received line
 */
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *session = "fake-session";
static const char *model = "fake-model";
static FILE *log_file = NULL;

static void emit(cJSON *msg) {
    char *s = cJSON_PrintUnformatted(msg);
    fputs(s, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    cJSON_free(s);
    cJSON_Delete(msg);
}

static void emit_raw(const char *json) {
    emit(cJSON_Parse(json));
}

static void emit_init(void) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "system");
    cJSON_AddStringToObject(m, "subtype", "init");
    cJSON_AddStringToObject(m, "session_id", session);
    cJSON_AddStringToObject(m, "model", model);
    emit(m);
}

static void emit_delta(const char *text) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "stream_event");
    cJSON *ev = cJSON_AddObjectToObject(m, "event");
    cJSON_AddStringToObject(ev, "type", "content_block_delta");
    cJSON *d = cJSON_AddObjectToObject(ev, "delta");
    cJSON_AddStringToObject(d, "type", "text_delta");
    cJSON_AddStringToObject(d, "text", text);
    emit(m);
}

static void emit_text(const char *text) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "assistant");
    cJSON *msg = cJSON_AddObjectToObject(m, "message");
    cJSON *content = cJSON_AddArrayToObject(msg, "content");
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "type", "text");
    cJSON_AddStringToObject(b, "text", text);
    cJSON_AddItemToArray(content, b);
    emit(m);
}

static void emit_result(const char *text, int is_error, int status) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "type", "result");
    cJSON_AddStringToObject(m, "subtype", "success");
    cJSON_AddBoolToObject(m, "is_error", is_error);
    if (status != 0)
        cJSON_AddNumberToObject(m, "api_error_status", status);
    cJSON_AddStringToObject(m, "result", text);
    cJSON_AddStringToObject(m, "session_id", session);
    emit(m);
}

static char *read_line(char *buf, size_t size) {
    if (fgets(buf, (int)size, stdin) == NULL)
        return NULL;
    if (log_file != NULL) {
        fputs(buf, log_file);
        fflush(log_file);
    }
    return buf;
}

static void turn_tool(void) {
    char cwd[1024], path[1100];
    if (getcwd(cwd, sizeof cwd) == NULL)
        return;
    snprintf(path, sizeof path, "%s/out.txt", cwd);
    const char *path_override = getenv("FAKE_CLAUDE_PATH");
    if (path_override != NULL)
        snprintf(path, sizeof path, "%s", path_override);
    const char *tool = getenv("FAKE_CLAUDE_TOOL");
    if (tool == NULL)
        tool = "Write";
    int is_write = strcmp(tool, "Write") == 0;
    emit_init();
    cJSON *input = cJSON_CreateObject();
    if (is_write) {
        cJSON_AddStringToObject(input, "file_path", path);
        cJSON_AddStringToObject(input, "content", "made by fake\n");
    } else {
        cJSON_AddStringToObject(input, "command", "echo hi");
    }

    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "type", "assistant");
    cJSON *content = cJSON_AddArrayToObject(cJSON_AddObjectToObject(a, "message"), "content");
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "type", "tool_use");
    cJSON_AddStringToObject(b, "id", "tu-1");
    cJSON_AddStringToObject(b, "name", tool);
    cJSON_AddItemToObject(b, "input", cJSON_Duplicate(input, 1));
    cJSON_AddItemToArray(content, b);
    emit(a);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "type", "control_request");
    cJSON_AddStringToObject(r, "request_id", "perm-1");
    cJSON *req = cJSON_AddObjectToObject(r, "request");
    cJSON_AddStringToObject(req, "subtype", "can_use_tool");
    cJSON_AddStringToObject(req, "tool_name", tool);
    cJSON_AddItemToObject(req, "input", input);
    cJSON_AddStringToObject(req, "tool_use_id", "tu-1");
    cJSON_AddStringToObject(req, "description", is_write ? "Write out.txt" : "Run a command");
    emit(r);

    char line[65536];
    while (read_line(line, sizeof line) != NULL) {
        cJSON *m = cJSON_Parse(line);
        const cJSON *resp = cJSON_GetObjectItemCaseSensitive(m, "response");
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(resp, "request_id");
        if (!cJSON_IsString(id) || strcmp(id->valuestring, "perm-1") != 0) {
            cJSON_Delete(m);
            continue;
        }
        const cJSON *inner = cJSON_GetObjectItemCaseSensitive(resp, "response");
        const cJSON *behavior = cJSON_GetObjectItemCaseSensitive(inner, "behavior");
        int allow = cJSON_IsString(behavior) && strcmp(behavior->valuestring, "allow") == 0;
        cJSON_Delete(m);
        if (allow && is_write) {
            FILE *f = fopen(path, "w");
            if (f != NULL) {
                fputs("made by fake\n", f);
                fclose(f);
            }
        }
        emit_raw(allow ? "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\","
                         "\"tool_use_id\":\"tu-1\",\"content\":\"ok\"}]}}"
                       : "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\","
                         "\"tool_use_id\":\"tu-1\",\"is_error\":true,\"content\":\"denied\"}]}}");
        const char *reply = !allow ? "Denied" : is_write ? "Wrote it" : "Ran it";
        emit_text(reply);
        emit_result(reply, 0, 0);
        return;
    }
}

/* In limit mode: send the limit only for FAKE_CLAUDE_LIMIT_MODEL (if set),
 * and only one time if FAKE_CLAUDE_LIMIT_ONCE names a marker file. */
static int limit_now(void) {
    const char *only = getenv("FAKE_CLAUDE_LIMIT_MODEL");
    if (only != NULL && strcmp(only, model) != 0)
        return 0;
    const char *once = getenv("FAKE_CLAUDE_LIMIT_ONCE");
    if (once != NULL) {
        if (access(once, F_OK) == 0)
            return 0;
        FILE *f = fopen(once, "w");
        if (f != NULL)
            fclose(f);
    }
    return 1;
}

static void turn(const char *mode) {
    if (strcmp(mode, "tool") == 0) {
        turn_tool();
    } else if (strcmp(mode, "limit") == 0 && limit_now()) {
        emit_init();
        const char *text = getenv("FAKE_CLAUDE_LIMIT_TEXT");
        if (text == NULL)
            text = "You've hit your session limit \xc2\xb7 resets 3am (UTC)";
        const char *in = getenv("FAKE_CLAUDE_RESET_IN");
        long reset_in = in != NULL ? atol(in) : 3600;
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "type", "assistant");
        cJSON_AddStringToObject(m, "error", "rate_limit");
        cJSON *content = cJSON_AddArrayToObject(cJSON_AddObjectToObject(m, "message"), "content");
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "type", "text");
        cJSON_AddStringToObject(b, "text", text);
        cJSON_AddItemToArray(content, b);
        cJSON *q = cJSON_AddObjectToObject(m, "quotaLimits");
        cJSON_AddStringToObject(q, "rateLimitType", "five_hour");
        cJSON_AddNumberToObject(q, "resetsAt", (double)(time(NULL) + reset_in));
        emit(m);
        emit_result(text, 1, 429);
    } else if (strcmp(mode, "transient") == 0) {
        emit_init();
        emit_result("Overloaded", 1, 529);
    } else if (strcmp(mode, "auth") == 0) {
        emit_init();
        emit_result("Invalid API key", 1, 401);
    } else if (strcmp(mode, "crash") == 0) {
        emit_init();
        exit(3);
    } else {
        emit_init();
        emit_delta("Hel");
        emit_delta("lo");
        emit_text("Hello");
        emit_result("Hello", 0, 0);
    }
}

int main(int argc, char **argv) {
    const char *mode = getenv("FAKE_CLAUDE_MODE");
    const char *log_path = getenv("FAKE_CLAUDE_LOG");
    if (mode == NULL)
        mode = "ok";
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--session-id") == 0 || strcmp(argv[i], "--resume") == 0)
            session = argv[i + 1];
        else if (strcmp(argv[i], "--model") == 0)
            model = argv[i + 1];
    }
    if (log_path != NULL && (log_file = fopen(log_path, "a")) != NULL) {
        fputs("argv:", log_file);
        for (int i = 0; i < argc; i++)
            fprintf(log_file, " %s", argv[i]);
        fputc('\n', log_file);
        fflush(log_file);
    }
    char line[65536];
    while (read_line(line, sizeof line) != NULL) {
        cJSON *m = cJSON_Parse(line);
        const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(m, "type"));
        if (type != NULL && strcmp(type, "control_request") == 0) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(m, "request_id");
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(r, "type", "control_response");
            cJSON *resp = cJSON_AddObjectToObject(r, "response");
            cJSON_AddStringToObject(resp, "subtype", "success");
            cJSON_AddStringToObject(resp, "request_id", cJSON_IsString(id) ? id->valuestring : "");
            cJSON *inner = cJSON_AddObjectToObject(resp, "response");
            cJSON_AddArrayToObject(inner, "commands");
            cJSON *models = cJSON_AddArrayToObject(inner, "models");
            cJSON *def = cJSON_CreateObject();
            cJSON_AddStringToObject(def, "value", "default");
            cJSON_AddItemToArray(models, def);
            emit(r);
        } else if (type != NULL && strcmp(type, "user") == 0) {
            turn(mode);
        }
        cJSON_Delete(m);
    }
    if (log_file != NULL)
        fclose(log_file);
    return 0;
}
