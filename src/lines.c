/* lines.c: split a byte stream into lines with a size cap for each line. */
#include "tagteam/lines.h"

#include <string.h>

void tt_lines_init(tt_lines *l, size_t max_line) {
    tt_str_init(&l->buf);
    l->start = 0;
    l->max_line = max_line;
    l->skipping = false;
    l->report = false;
}

void tt_lines_free(tt_lines *l) {
    tt_str_free(&l->buf);
    l->start = 0;
}

/* Move the unread bytes to the front when the read part is large. */
static void compact(tt_lines *l) {
    if (l->start == 0)
        return;
    if (l->start == l->buf.len) {
        tt_str_clear(&l->buf);
        l->start = 0;
        return;
    }
    if (l->start < l->buf.len / 2 && l->start < 4096)
        return;
    size_t rest = l->buf.len - l->start;
    memmove(l->buf.p, l->buf.p + l->start, rest);
    l->buf.len = rest;
    l->buf.p[rest] = '\0';
    l->start = 0;
}

int tt_lines_feed(tt_lines *l, const char *data, size_t n) {
    compact(l);
    while (n > 0) {
        if (l->skipping) {
            const char *nl = memchr(data, '\n', n);
            if (nl == NULL)
                return TT_OK;
            n -= (size_t)(nl - data) + 1;
            data = nl + 1;
            l->skipping = false;
            continue;
        }
        const char *nl = memchr(data, '\n', n);
        size_t take = nl != NULL ? (size_t)(nl - data) + 1 : n;
        int rc = tt_str_append(&l->buf, data, take);
        if (rc != TT_OK)
            return rc;
        data += take;
        n -= take;
        /* An incomplete line that is already too long: drop it. */
        size_t pending = l->buf.len - l->start;
        const char *tail = memchr(l->buf.p + l->start, '\n', pending);
        if (tail == NULL && pending > l->max_line) {
            l->buf.len = l->start;
            l->buf.p[l->buf.len] = '\0';
            l->skipping = true;
            l->report = true;
        }
    }
    return TT_OK;
}

int tt_lines_next(tt_lines *l, const char **line, size_t *len) {
    if (l->report) {
        l->report = false;
        return TT_ETOOBIG;
    }
    if (l->buf.p == NULL || l->start >= l->buf.len)
        return 0;
    char *begin = l->buf.p + l->start;
    char *nl = memchr(begin, '\n', l->buf.len - l->start);
    if (nl == NULL)
        return 0;
    size_t n = (size_t)(nl - begin);
    l->start += n + 1;
    if (n > l->max_line)
        return TT_ETOOBIG;
    if (n > 0 && begin[n - 1] == '\r')
        n--;
    begin[n] = '\0';
    *line = begin;
    *len = n;
    return 1;
}

size_t tt_lines_pending(const tt_lines *l) {
    return l->buf.len - l->start;
}
