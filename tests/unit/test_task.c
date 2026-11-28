/* test_task.c: tests for task names, paths, the task record and the log. */
#include "tagteam/task.h"
#include "t.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void slug(const char *prompt, const char *want) {
    char out[TT_NAME_MAX];
    T_EQ_INT(tt_task_slug(prompt, out, sizeof out), TT_OK);
    T_EQ_STR(out, want);
}

static void slugs(void) {
    slug("Add OAuth login!", "add-oauth-login");
    slug("  Fix   the  tests  ", "fix-the-tests");
    slug("F\xc3\xbcge X hinzu", "f-ge-x-hinzu");
    slug("!!!", "task");
    slug("", "task");
    slug("Refactor the payment service so that retries use exponential backoff everywhere",
         "refactor-the-payment-service-so-that-ret");
    slug("ends with a dash at forty characters ab-c", "ends-with-a-dash-at-forty-characters-ab");
}

static void templates(void) {
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(tt_expand_template("../{repo}.tagteam/{task}", "app", "oauth", &s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "../app.tagteam/oauth");
    tt_str_clear(&s);
    T_EQ_INT(tt_expand_template("tagteam/{task}", "app", "oauth", &s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "tagteam/oauth");
    tt_str_clear(&s);
    T_EQ_INT(tt_expand_template("x/{user}/{task}", "app", "oauth", &s), TT_EINVAL);
    tt_str_clear(&s);
    T_EQ_INT(tt_expand_template("x/{task", "app", "oauth", &s), TT_EINVAL);
    tt_str_free(&s);
}

static char *tmpdir(void) {
    static char path[64];
    snprintf(path, sizeof path, "/tmp/tagteam-task-test.XXXXXX");
    return mkdtemp(path);
}

static void state_dir_uses_xdg_then_home(void) {
    char *old_xdg = getenv("XDG_STATE_HOME") ? strdup(getenv("XDG_STATE_HOME")) : NULL;
    char *old_home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    tt_str s;
    tt_str_init(&s);
    setenv("XDG_STATE_HOME", "/xs", 1);
    T_EQ_INT(tt_state_dir(&s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "/xs/tagteam");
    tt_str_clear(&s);
    unsetenv("XDG_STATE_HOME");
    setenv("HOME", "/h", 1);
    T_EQ_INT(tt_state_dir(&s), TT_OK);
    T_EQ_STR(tt_str_cstr(&s), "/h/.local/state/tagteam");
    tt_str_free(&s);
    if (old_xdg != NULL)
        setenv("XDG_STATE_HOME", old_xdg, 1);
    if (old_home != NULL)
        setenv("HOME", old_home, 1);
    free(old_xdg);
    free(old_home);
}

static void mkdirs_and_unique_names(void) {
    char *root = tmpdir();
    T_CHECK(root != NULL);
    char path[256], name[TT_NAME_MAX];
    snprintf(path, sizeof path, "%s/tasks/oauth", root);
    T_EQ_INT(tt_mkdirs(path, 0700), TT_OK);
    T_EQ_INT(tt_mkdirs(path, 0700), TT_OK);
    struct stat st;
    T_EQ_INT(stat(path, &st), 0);
    T_EQ_INT(st.st_mode & 0777, 0700);
    T_EQ_INT(tt_task_unique_name(root, "login", name, sizeof name), TT_OK);
    T_EQ_STR(name, "login");
    T_EQ_INT(tt_task_unique_name(root, "oauth", name, sizeof name), TT_OK);
    T_EQ_STR(name, "oauth-2");
    snprintf(path, sizeof path, "%s/tasks/oauth-2", root);
    tt_mkdirs(path, 0700);
    T_EQ_INT(tt_task_unique_name(root, "oauth", name, sizeof name), TT_OK);
    T_EQ_STR(name, "oauth-3");
}

static void atomic_write(void) {
    char *root = tmpdir();
    char path[256];
    snprintf(path, sizeof path, "%s/f.json", root);
    T_EQ_INT(tt_write_file_atomic(path, "one", 3, 0600), TT_OK);
    T_EQ_INT(tt_write_file_atomic(path, "second", 6, 0600), TT_OK);
    FILE *f = fopen(path, "r");
    char buf[16] = {0};
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f)
        fclose(f);
    buf[n] = '\0';
    T_EQ_STR(buf, "second");
    struct stat st;
    T_EQ_INT(stat(path, &st), 0);
    T_EQ_INT(st.st_mode & 0777, 0600);
}

static void task_record_round_trip(void) {
    char *root = tmpdir();
    tt_task t, u;
    memset(&t, 0, sizeof t);
    tt_copy(t.name, sizeof t.name, "oauth");
    tt_copy(t.repo, sizeof t.repo, "/src/app");
    tt_copy(t.worktree, sizeof t.worktree, "/src/app.tagteam/oauth");
    tt_copy(t.branch, sizeof t.branch, "tagteam/oauth");
    tt_copy(t.base_commit, sizeof t.base_commit, "0123abcd");
    tt_copy(t.ladder, sizeof t.ladder, "default");
    tt_copy(t.state, sizeof t.state, "active");
    t.data_class = TT_CLASS_C;
    t.created_at = 1796000000;
    snprintf(t.dir, sizeof t.dir, "%s/tasks/oauth", root);
    T_EQ_INT(tt_mkdirs(t.dir, 0700), TT_OK);
    T_EQ_INT(tt_task_save(&t), TT_OK);
    memset(&u, 0, sizeof u);
    T_EQ_INT(tt_task_load(t.dir, &u), TT_OK);
    T_EQ_STR(u.name, "oauth");
    T_EQ_STR(u.repo, "/src/app");
    T_EQ_STR(u.worktree, "/src/app.tagteam/oauth");
    T_EQ_STR(u.branch, "tagteam/oauth");
    T_EQ_STR(u.base_commit, "0123abcd");
    T_EQ_STR(u.ladder, "default");
    T_EQ_STR(u.state, "active");
    T_EQ_STR(u.dir, t.dir);
    T_EQ_INT(u.data_class, TT_CLASS_C);
    T_EQ_INT(u.created_at, 1796000000);
    T_EQ_INT(tt_task_load("/nonexistent/tagteam", &u), TT_ENOENT);
}

static void conversation_log(void) {
    char *root = tmpdir();
    tt_task t;
    memset(&t, 0, sizeof t);
    snprintf(t.dir, sizeof t.dir, "%s", root);
    T_EQ_INT(tt_convo_append(&t, "user", NULL, "Add \"OAuth\"\nlogin"), TT_OK);
    T_EQ_INT(tt_convo_append(&t, "agent", "claude:opus", "I read the code."), TT_OK);
    char path[256];
    snprintf(path, sizeof path, "%s/conversation.jsonl", root);
    FILE *f = fopen(path, "r");
    T_CHECK(f != NULL);
    if (f == NULL)
        return;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        cJSON *j = cJSON_Parse(line);
        T_CHECK(j != NULL);
        const cJSON *role = cJSON_GetObjectItemCaseSensitive(j, "role");
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(j, "text");
        const cJSON *rung = cJSON_GetObjectItemCaseSensitive(j, "rung");
        const cJSON *at = cJSON_GetObjectItemCaseSensitive(j, "at");
        T_CHECK(cJSON_IsNumber(at) && at->valuedouble > 1700000000);
        if (n == 0) {
            T_EQ_STR(role->valuestring, "user");
            T_EQ_STR(text->valuestring, "Add \"OAuth\"\nlogin");
            T_CHECK(rung == NULL);
        } else {
            T_EQ_STR(role->valuestring, "agent");
            T_EQ_STR(rung->valuestring, "claude:opus");
        }
        cJSON_Delete(j);
        n++;
    }
    fclose(f);
    T_EQ_INT(n, 2);
}

void suite_task(void) {
    T_RUN(slugs);
    T_RUN(templates);
    T_RUN(state_dir_uses_xdg_then_home);
    T_RUN(mkdirs_and_unique_names);
    T_RUN(atomic_write);
    T_RUN(task_record_round_trip);
    T_RUN(conversation_log);
}
