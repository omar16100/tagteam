/* fake_codex.c: a fake "codex app-server" (JSON-RPC over stdio), for tests.
 *
 *   FAKE_CODEX_MODE      ok (default): reply "Hi from codex"
 *                        limit: a usage limit (the rate-limit window resets
 *                               in FAKE_CODEX_RESET_IN seconds, default 3600)
 *                        file: ask to change codex.txt; write it if accepted
 *   FAKE_CODEX_LOG       a file; gets "argv: ..." and each received line
 */
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static FILE *log_file = NULL;
static char model[128] = "fake-codex-model";

static void emit(cJSON *m) {
    char *s = cJSON_PrintUnformatted(m);
    printf("%s\n", s);
    fflush(stdout);
    cJSON_free(s);
    cJSON_Delete(m);
}

static void emit_raw(const char *json) {
    emit(cJSON_Parse(json));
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

static void result(const cJSON *id, cJSON *res) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddItemToObject(m, "id", cJSON_Duplicate(id, 1));
    cJSON_AddItemToObject(m, "result", res);
    emit(m);
}

static void agent_message(const char *text) {
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "method", "item/completed");
    cJSON *p = cJSON_AddObjectToObject(m, "params");
    cJSON *item = cJSON_AddObjectToObject(p, "item");
    cJSON_AddStringToObject(item, "type", "agentMessage");
    cJSON_AddStringToObject(item, "id", "msg-1");
    cJSON_AddStringToObject(item, "text", text);
    emit(m);
}

static void turn_completed(const char *status, const char *error_json) {
    char buf[1024];
    snprintf(buf, sizeof buf,
             "{\"method\":\"turn/completed\",\"params\":{\"threadId\":\"fake-thread\",\"turn\":"
             "{\"id\":\"turn-1\",\"items\":[],\"status\":\"%s\",\"error\":%s}}}",
             status, error_json != NULL ? error_json : "null");
    emit_raw(buf);
}

static void turn(const char *mode) {
    if (strcmp(mode, "limit") == 0) {
        const char *in = getenv("FAKE_CODEX_RESET_IN");
        long reset = (long)time(NULL) + (in != NULL ? atol(in) : 3600);
        char buf[512];
        snprintf(buf, sizeof buf,
                 "{\"method\":\"account/rateLimits/updated\",\"params\":{\"rateLimits\":{"
                 "\"primary\":{\"usedPercent\":100,\"windowDurationMins\":300,\"resetsAt\":%ld},"
                 "\"rateLimitReachedType\":\"rate_limit_reached\"}}}",
                 reset);
        emit_raw(buf);
        turn_completed("failed", "{\"message\":\"You've hit your usage limit.\","
                                 "\"codexErrorInfo\":\"usageLimitExceeded\"}");
        return;
    }
    if (strcmp(mode, "file") == 0) {
        char cwd[1024], path[1100];
        if (getcwd(cwd, sizeof cwd) == NULL)
            return;
        snprintf(path, sizeof path, "%s/codex.txt", cwd);
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "method", "item/started");
        cJSON *item = cJSON_AddObjectToObject(cJSON_AddObjectToObject(m, "params"), "item");
        cJSON_AddStringToObject(item, "type", "fileChange");
        cJSON_AddStringToObject(item, "id", "change-1");
        cJSON_AddStringToObject(item, "status", "inProgress");
        cJSON *ch = cJSON_CreateObject();
        cJSON_AddStringToObject(ch, "path", path);
        cJSON_AddStringToObject(ch, "diff", "+made by codex\n");
        cJSON_AddItemToArray(cJSON_AddArrayToObject(item, "changes"), ch);
        emit(m);
        cJSON *req = cJSON_Parse("{\"id\":0,\"method\":\"item/fileChange/requestApproval\",\"params\":{"
                                 "\"itemId\":\"change-1\",\"threadId\":\"fake-thread\",\"turnId\":\"turn-1\","
                                 "\"startedAtMs\":0,\"reason\":null,\"grantRoot\":null}}");
        const char *grant = getenv("FAKE_CODEX_GRANT_ROOT");
        if (grant != NULL)
            cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(req, "params"), "grantRoot",
                                      cJSON_CreateString(grant));
        emit(req);
        char line[65536];
        while (read_line(line, sizeof line) != NULL) {
            cJSON *a = cJSON_Parse(line);
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(a, "id");
            const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "method"));
            if (method != NULL || !cJSON_IsNumber(id) || id->valuedouble != 0) {
                cJSON_Delete(a);
                continue;
            }
            const char *d = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(a, "result"), "decision"));
            int ok = d != NULL && strcmp(d, "accept") == 0;
            cJSON_Delete(a);
            if (ok) {
                FILE *f = fopen(path, "w");
                if (f != NULL) {
                    fputs("made by codex\n", f);
                    fclose(f);
                }
            }
            emit_raw(ok ? "{\"method\":\"item/completed\",\"params\":{\"item\":{\"type\":\"fileChange\","
                          "\"id\":\"change-1\",\"status\":\"completed\",\"changes\":[]}}}"
                        : "{\"method\":\"item/completed\",\"params\":{\"item\":{\"type\":\"fileChange\","
                          "\"id\":\"change-1\",\"status\":\"declined\",\"changes\":[]}}}");
            agent_message(ok ? "Wrote codex.txt" : "Declined");
            turn_completed("completed", NULL);
            return;
        }
        return;
    }
    emit_raw("{\"method\":\"item/agentMessage/delta\",\"params\":{\"delta\":\"Hi \",\"itemId\":\"msg-1\","
             "\"threadId\":\"fake-thread\",\"turnId\":\"turn-1\"}}");
    emit_raw("{\"method\":\"item/agentMessage/delta\",\"params\":{\"delta\":\"from codex\",\"itemId\":"
             "\"msg-1\",\"threadId\":\"fake-thread\",\"turnId\":\"turn-1\"}}");
    agent_message("Hi from codex");
    turn_completed("completed", NULL);
}

int main(int argc, char **argv) {
    const char *mode = getenv("FAKE_CODEX_MODE");
    const char *log_path = getenv("FAKE_CODEX_LOG");
    if (mode == NULL)
        mode = "ok";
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
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(m, "id");
        const char *method = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(m, "method"));
        const cJSON *params = cJSON_GetObjectItemCaseSensitive(m, "params");
        if (method != NULL && strcmp(method, "initialize") == 0) {
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(r, "userAgent", "fake-codex");
            result(id, r);
        } else if (method != NULL &&
                   (strcmp(method, "thread/start") == 0 || strcmp(method, "thread/resume") == 0)) {
            const char *mo = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "model"));
            if (mo != NULL)
                snprintf(model, sizeof model, "%s", mo);
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(cJSON_AddObjectToObject(r, "thread"), "id", "fake-thread");
            cJSON_AddStringToObject(r, "model", model);
            result(id, r);
        } else if (method != NULL && strcmp(method, "turn/start") == 0) {
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(cJSON_AddObjectToObject(r, "turn"), "id", "turn-1");
            result(id, r);
            turn(mode);
        }
        cJSON_Delete(m);
    }
    if (log_file != NULL)
        fclose(log_file);
    return 0;
}
