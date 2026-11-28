/* test_lines.c: tests for the line splitter. */
#include "tagteam/lines.h"
#include "t.h"

#include <string.h>

static int next(tt_lines *l, char *out, size_t size) {
    const char *line;
    size_t len;
    int rc = tt_lines_next(l, &line, &len);
    if (rc == 1) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(out, line, n);
        out[n] = '\0';
    }
    return rc;
}

static void two_lines_in_one_feed(void) {
    tt_lines l;
    char s[64];
    tt_lines_init(&l, 1024);
    T_EQ_INT(tt_lines_feed(&l, "a\nbc\n", 5), TT_OK);
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_STR(s, "a");
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_STR(s, "bc");
    T_EQ_INT(next(&l, s, sizeof s), 0);
    tt_lines_free(&l);
}

static void line_split_over_feeds(void) {
    tt_lines l;
    char s[64];
    tt_lines_init(&l, 1024);
    tt_lines_feed(&l, "{\"a\":", 5);
    T_EQ_INT(next(&l, s, sizeof s), 0);
    T_EQ_INT(tt_lines_pending(&l), 5);
    tt_lines_feed(&l, "1}\r\nx", 5);
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_STR(s, "{\"a\":1}");
    T_EQ_INT(next(&l, s, sizeof s), 0);
    T_EQ_INT(tt_lines_pending(&l), 1);
    tt_lines_free(&l);
}

static void empty_line_is_a_line(void) {
    tt_lines l;
    char s[8];
    tt_lines_init(&l, 16);
    tt_lines_feed(&l, "\n\n", 2);
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_STR(s, "");
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_INT(next(&l, s, sizeof s), 0);
    tt_lines_free(&l);
}

static void long_line_is_dropped_once(void) {
    tt_lines l;
    char s[32];
    tt_lines_init(&l, 8);
    tt_lines_feed(&l, "0123456789", 10);
    tt_lines_feed(&l, "abcdef\nok\n", 10);
    T_EQ_INT(next(&l, s, sizeof s), TT_ETOOBIG);
    T_EQ_INT(next(&l, s, sizeof s), 1);
    T_EQ_STR(s, "ok");
    T_EQ_INT(next(&l, s, sizeof s), 0);
    tt_lines_free(&l);
}

static void many_lines_do_not_grow_the_buffer(void) {
    tt_lines l;
    char s[16];
    tt_lines_init(&l, 64);
    for (int i = 0; i < 10000; i++) {
        tt_lines_feed(&l, "line\n", 5);
        T_EQ_INT(next(&l, s, sizeof s), 1);
    }
    T_CHECK(l.buf.cap < 4096);
    tt_lines_free(&l);
}

void suite_lines(void) {
    T_RUN(two_lines_in_one_feed);
    T_RUN(line_split_over_feeds);
    T_RUN(empty_line_is_a_line);
    T_RUN(long_line_is_dropped_once);
    T_RUN(many_lines_do_not_grow_the_buffer);
}
