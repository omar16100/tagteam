/* scrub.h: remove identifiers and personal data from agent records, so that
 * real records can become test fixtures. Part of the ttfix developer tool.
 *
 * Rules: ID keys get fake UUIDs (the same input gets the same fake ID);
 * home paths, /Users/<name>, email addresses, UUIDs, IPv6 hosts and tokens
 * in text are replaced; some keys get fixed neutral values; time zone names
 * with UTC+8 become Asia/Shanghai; long strings are cut. A second scrub of a
 * scrubbed record changes nothing.
 */
#ifndef TTFIX_SCRUB_H
#define TTFIX_SCRUB_H

#include "tagteam/util.h"

#include "cJSON.h"

#include <regex.h>
#include <stdbool.h>
#include <stdio.h>

typedef struct ttfix_scrub {
    const char *home; /* may be NULL */
    char **ids;       /* original IDs; the fake ID number is the index + 1 */
    size_t n_ids;
    size_t cap_ids;
    regex_t re_users, re_email, re_uuid, re_ipv6, re_token;
    bool ready;
} ttfix_scrub;

int ttfix_scrub_init(ttfix_scrub *s, const char *home);
void ttfix_scrub_free(ttfix_scrub *s);

/* Scrub one text value into out. */
int ttfix_scrub_text(ttfix_scrub *s, const char *in, tt_str *out);

/* Scrub a JSON tree in place. key is the key of node in its parent, or NULL. */
int ttfix_scrub_json(ttfix_scrub *s, cJSON *node, const char *key);

/* Parse one JSON line, scrub it and print it (unformatted) into out. */
int ttfix_scrub_line(ttfix_scrub *s, const char *line, tt_str *out);

/* Which lines of a file to keep. */
typedef struct ttfix_filter {
    const char *const *match; /* each string must be in the line; NULL-terminated */
    size_t max_lines;         /* 0: no limit */
    bool text;                /* lines are text (a log), not JSON */
} ttfix_filter;

/* Copy the lines of "in" that pass the filter to "out", scrubbed. A JSON
 * line that does not parse is an error. *written gets the line count. */
int ttfix_scrub_stream(ttfix_scrub *s, FILE *in, FILE *out, const ttfix_filter *f,
                       size_t *written);

#endif
