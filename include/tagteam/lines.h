/* lines.h: split a byte stream into lines (for JSON lines from agents).
 *
 * Feed bytes as they arrive; take complete lines. A line longer than
 * max_line is dropped, and tt_lines_next() reports TT_ETOOBIG one time for it.
 * A trailing "\r" is removed.
 */
#ifndef TAGTEAM_LINES_H
#define TAGTEAM_LINES_H

#include "tagteam/util.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct tt_lines {
    tt_str buf;
    size_t start;    /* first byte that is not consumed */
    size_t max_line;
    bool skipping;   /* in a line that is too long */
    bool report;     /* report TT_ETOOBIG at the next call */
} tt_lines;

void tt_lines_init(tt_lines *l, size_t max_line);
void tt_lines_free(tt_lines *l);
int tt_lines_feed(tt_lines *l, const char *data, size_t n);

/* 1: *line and *len give the next line (valid until the next feed).
 * 0: no complete line. TT_ETOOBIG: a line was too long and was dropped. */
int tt_lines_next(tt_lines *l, const char **line, size_t *len);

/* The bytes of an incomplete last line (for example at end of file). */
size_t tt_lines_pending(const tt_lines *l);

#endif
