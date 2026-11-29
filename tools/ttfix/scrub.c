/* scrub.c: remove identifiers and personal data from agent records. */
#include "scrub.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAKE_PREFIX "00000000-0000-4000-8000-"
#define FIXED_ROOT "/home/user/src/app.tagteam/demo"

static const char *const ID_KEYS[] = {
    "uuid", "parentUuid", "sessionId", "session_id", "requestId", "promptId",
    "messageId", "id", "turn_id", "root_turn_id", "conversation_id", "leafUuid",
};

static const struct {
    const char *key;
    const char *value;
} FIXED[] = {
    {"cwd", FIXED_ROOT},
    {"gitBranch", "tagteam/demo"},
    {"creator_user_id", "user-000000000000000000000000"},
    {"last_agent_message", "Done. The tests pass."},
};

/* Lists of the local setup (skills, plugins, MCP servers, tools): private,
 * and not necessary for the adapter tests. They become empty arrays. */
static const char *const EMPTY_LIST_KEYS[] = {
    "commands", "agents", "skills", "plugins", "mcp_servers",
    "slash_commands", "tools", "memory_paths",
};

/* Output of the user's own hooks: private. It becomes an empty string. */
static const char *const EMPTY_TEXT_KEYS[] = {"output", "stdout", "stderr"};

/* Keys whose text can be long and is useful in a fixture. */
static const char *const KEEP_LONG[] = {"text", "message", "error", "content"};

/* Zones with the UTC+8 offset. Asia/Shanghai keeps the reset times correct. */
static const char *const TZ_NAMES[] = {
    "Asia/Singapore", "Asia/Kuala_Lumpur", "Asia/Manila",
    "Asia/Taipei", "Asia/Hong_Kong", "Australia/Perth",
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_STRING 400u

enum repl { R_HOME, R_EMAIL, R_UUID, R_IPV6, R_TOKEN };

static bool in_list(const char *key, const char *const *list, size_t n) {
    if (key == NULL)
        return false;
    for (size_t i = 0; i < n; i++)
        if (strcmp(key, list[i]) == 0)
            return true;
    return false;
}

/* An ID key: one in ID_KEYS, or a key that ends in "Id" or "_id". */
static bool is_id_key(const char *key) {
    if (key == NULL)
        return false;
    if (in_list(key, ID_KEYS, COUNT(ID_KEYS)))
        return true;
    size_t n = strlen(key);
    return (n > 2 && strcmp(key + n - 2, "Id") == 0) || (n > 3 && strcmp(key + n - 3, "_id") == 0);
}

int ttfix_scrub_init(ttfix_scrub *s, const char *home) {
    memset(s, 0, sizeof *s);
    s->home = home;
    if (regcomp(&s->re_users, "/Users/[A-Za-z0-9._-]+", REG_EXTENDED) != 0)
        return TT_EINVAL;
    if (regcomp(&s->re_email, "[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}", REG_EXTENDED) != 0)
        return TT_EINVAL;
    if (regcomp(&s->re_uuid, "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}",
                REG_EXTENDED) != 0)
        return TT_EINVAL;
    if (regcomp(&s->re_ipv6, "\\[[0-9a-f:]{6,}\\]:[0-9]+", REG_EXTENDED) != 0)
        return TT_EINVAL;
    if (regcomp(&s->re_token, "(sk-|ghp_|AIza|eyJ)[A-Za-z0-9._-]{10,}", REG_EXTENDED) != 0)
        return TT_EINVAL;
    s->ready = true;
    return TT_OK;
}

void ttfix_scrub_free(ttfix_scrub *s) {
    if (s->ready) {
        regfree(&s->re_users);
        regfree(&s->re_email);
        regfree(&s->re_uuid);
        regfree(&s->re_ipv6);
        regfree(&s->re_token);
    }
    for (size_t i = 0; i < s->n_ids; i++)
        free(s->ids[i]);
    free(s->ids);
    memset(s, 0, sizeof *s);
}

/* The fake ID for value. A value that is already fake stays the same. */
static int fake_id(ttfix_scrub *s, const char *value, size_t len, tt_str *out) {
    size_t plen = sizeof FAKE_PREFIX - 1;
    if (len >= plen && strncmp(value, FAKE_PREFIX, plen) == 0)
        return tt_str_append(out, value, len);
    size_t i = 0;
    for (; i < s->n_ids; i++)
        if (strlen(s->ids[i]) == len && strncmp(s->ids[i], value, len) == 0)
            break;
    if (i == s->n_ids) {
        if (s->n_ids == s->cap_ids) {
            size_t cap = s->cap_ids != 0 ? s->cap_ids * 2 : 16;
            char **ids = realloc(s->ids, cap * sizeof *ids);
            if (ids == NULL)
                return TT_ENOMEM;
            s->ids = ids;
            s->cap_ids = cap;
        }
        char *copy = malloc(len + 1);
        if (copy == NULL)
            return TT_ENOMEM;
        memcpy(copy, value, len);
        copy[len] = '\0';
        s->ids[s->n_ids++] = copy;
    }
    return tt_str_appendf(out, FAKE_PREFIX "%012zu", i + 1);
}

/* Replace each match of re in "in" and write the result to out. */
static int replace_re(ttfix_scrub *s, const regex_t *re, enum repl kind, const char *in,
                      tt_str *out) {
    tt_str_clear(out);
    const char *p = in;
    int eflags = 0, rc = TT_OK;
    regmatch_t m;
    while (*p != '\0' && regexec(re, p, 1, &m, eflags) == 0) {
        size_t so = (size_t)m.rm_so, eo = (size_t)m.rm_eo;
        if (eo == so) { /* an empty match: keep one byte and go on */
            rc = tt_str_append(out, p, 1);
            p++;
            eflags = REG_NOTBOL;
            continue;
        }
        rc = tt_str_append(out, p, so);
        if (rc != TT_OK)
            return rc;
        switch (kind) {
        case R_HOME: rc = tt_str_appendz(out, "/home/user"); break;
        case R_EMAIL: rc = tt_str_appendz(out, "user@example.com"); break;
        case R_UUID: rc = fake_id(s, p + so, eo - so, out); break;
        case R_IPV6: rc = tt_str_appendz(out, "[2001:db8::1]:443"); break;
        case R_TOKEN: rc = tt_str_appendz(out, "<redacted>"); break;
        }
        if (rc != TT_OK)
            return rc;
        p += eo;
        eflags = REG_NOTBOL;
    }
    return tt_str_appendz(out, p);
}

/* Replace each "find" in "in" with "repl". */
static int replace_text(const char *in, const char *find, const char *repl, tt_str *out) {
    tt_str_clear(out);
    size_t flen = strlen(find);
    const char *p = in, *hit;
    while ((hit = strstr(p, find)) != NULL) {
        int rc = tt_str_append(out, p, (size_t)(hit - p));
        if (rc == TT_OK)
            rc = tt_str_appendz(out, repl);
        if (rc != TT_OK)
            return rc;
        p = hit + flen;
    }
    return tt_str_appendz(out, p);
}

int ttfix_scrub_text(ttfix_scrub *s, const char *in, tt_str *out) {
    tt_str a, b;
    tt_str_init(&a);
    tt_str_init(&b);
    int rc = tt_str_appendz(&a, in);
    if (rc == TT_OK && s->home != NULL && s->home[0] != '\0') {
        rc = replace_text(tt_str_cstr(&a), s->home, "/home/user", &b);
        tt_str t = a; a = b; b = t;
    }
    const struct {
        const regex_t *re;
        enum repl kind;
    } steps[] = {
        {&s->re_users, R_HOME}, {&s->re_email, R_EMAIL}, {&s->re_uuid, R_UUID},
        {&s->re_ipv6, R_IPV6}, {&s->re_token, R_TOKEN},
    };
    for (size_t i = 0; rc == TT_OK && i < COUNT(steps); i++) {
        rc = replace_re(s, steps[i].re, steps[i].kind, tt_str_cstr(&a), &b);
        tt_str t = a; a = b; b = t;
    }
    for (size_t i = 0; rc == TT_OK && i < COUNT(TZ_NAMES); i++) {
        rc = replace_text(tt_str_cstr(&a), TZ_NAMES[i], "Asia/Shanghai", &b);
        tt_str t = a; a = b; b = t;
    }
    if (rc == TT_OK)
        rc = tt_str_appendz(out, tt_str_cstr(&a));
    tt_str_free(&a);
    tt_str_free(&b);
    return rc;
}

/* Cut text after "limit" UTF-8 characters and add "...[cut]". */
static int cut(const char *in, size_t limit, tt_str *out) {
    size_t chars = 0, i = 0;
    for (; in[i] != '\0'; i++) {
        if (((unsigned char)in[i] & 0xC0) != 0x80) {
            if (chars == limit)
                break;
            chars++;
        }
    }
    if (in[i] == '\0')
        return tt_str_appendz(out, in);
    int rc = tt_str_append(out, in, i);
    return rc == TT_OK ? tt_str_appendz(out, "...[cut]") : rc;
}

static int set_string(cJSON *node, const char *value) {
    char *copy = malloc(strlen(value) + 1);
    if (copy == NULL)
        return TT_ENOMEM;
    memcpy(copy, value, strlen(value) + 1);
    if (!(node->type & cJSON_IsReference))
        cJSON_free(node->valuestring);
    node->valuestring = copy;
    node->type &= ~cJSON_IsReference;
    return TT_OK;
}

int ttfix_scrub_json(ttfix_scrub *s, cJSON *node, const char *key) {
    if (in_list(key, EMPTY_LIST_KEYS, COUNT(EMPTY_LIST_KEYS)) &&
        (cJSON_IsArray(node) || cJSON_IsObject(node))) {
        while (node->child != NULL) {
            cJSON *c = node->child;
            node->child = c->next;
            c->next = NULL;
            cJSON_Delete(c);
        }
        node->type = cJSON_Array | (node->type & cJSON_StringIsConst);
        return TT_OK;
    }
    if (cJSON_IsString(node) && in_list(key, EMPTY_TEXT_KEYS, COUNT(EMPTY_TEXT_KEYS)))
        return set_string(node, "");
    if (cJSON_IsString(node)) {
        for (size_t i = 0; key != NULL && i < COUNT(FIXED); i++)
            if (strcmp(key, FIXED[i].key) == 0)
                return set_string(node, FIXED[i].value);
        tt_str v, w;
        tt_str_init(&v);
        tt_str_init(&w);
        int rc;
        regmatch_t m;
        if (is_id_key(key) && regexec(&s->re_uuid, node->valuestring, 1, &m, 0) != 0) {
            /* An ID with no UUID inside: one fake ID for each value. An ID
             * with a UUID inside goes through the text rules below, so the
             * same UUID gets the same fake ID in each field. */
            rc = fake_id(s, node->valuestring, strlen(node->valuestring), &v);
        } else {
            rc = ttfix_scrub_text(s, node->valuestring, &w);
            size_t limit = in_list(key, KEEP_LONG, COUNT(KEEP_LONG)) ? MAX_STRING * 4 : MAX_STRING;
            if (rc == TT_OK)
                rc = cut(tt_str_cstr(&w), limit, &v);
        }
        if (rc == TT_OK)
            rc = set_string(node, tt_str_cstr(&v));
        tt_str_free(&v);
        tt_str_free(&w);
        return rc;
    }
    if (cJSON_IsArray(node) && key != NULL && strcmp(key, "runtime_workspace_roots") == 0) {
        while (node->child != NULL)
            cJSON_DeleteItemFromArray(node, 0);
        cJSON_AddItemToArray(node, cJSON_CreateString(FIXED_ROOT));
        return TT_OK;
    }
    if (cJSON_IsArray(node) || cJSON_IsObject(node)) {
        for (cJSON *c = node->child; c != NULL; c = c->next) {
            const char *k = cJSON_IsObject(node) ? c->string : key;
            int rc = ttfix_scrub_json(s, c, k);
            if (rc != TT_OK)
                return rc;
        }
    }
    return TT_OK;
}

int ttfix_scrub_line(ttfix_scrub *s, const char *line, tt_str *out) {
    cJSON *root = cJSON_Parse(line);
    if (root == NULL)
        return TT_EPARSE;
    int rc = ttfix_scrub_json(s, root, NULL);
    if (rc == TT_OK) {
        char *printed = cJSON_PrintUnformatted(root);
        rc = printed != NULL ? tt_str_appendz(out, printed) : TT_ENOMEM;
        cJSON_free(printed);
    }
    cJSON_Delete(root);
    return rc;
}

static bool passes(const char *line, const ttfix_filter *f) {
    if (f->match == NULL)
        return true;
    for (const char *const *m = f->match; *m != NULL; m++)
        if (strstr(line, *m) == NULL)
            return false;
    return true;
}

int ttfix_scrub_stream(ttfix_scrub *s, FILE *in, FILE *out, const ttfix_filter *f,
                       size_t *written) {
    char *buf = NULL;
    size_t cap = 0, n = 0;
    ssize_t len;
    int rc = TT_OK;
    tt_str line;
    tt_str_init(&line);
    *written = 0;
    while (rc == TT_OK && (f->max_lines == 0 || n < f->max_lines) &&
           (len = getline(&buf, &cap, in)) > 0) {
        if (buf[len - 1] == '\n')
            buf[len - 1] = '\0';
        if (!passes(buf, f))
            continue;
        tt_str_clear(&line);
        rc = f->text ? ttfix_scrub_text(s, buf, &line) : ttfix_scrub_line(s, buf, &line);
        if (rc == TT_OK && fprintf(out, "%s\n", tt_str_cstr(&line)) < 0)
            rc = TT_EIO;
        if (rc == TT_OK)
            n++;
    }
    free(buf);
    tt_str_free(&line);
    *written = n;
    return rc;
}
