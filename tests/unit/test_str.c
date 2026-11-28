/* test_str.c: tests for the tt_str buffer and the bounded copy. */
#include "tagteam/util.h"
#include "t.h"

static void append_keeps_nul(void) {
    tt_str s;
    tt_str_init(&s);
    T_EQ_INT(tt_str_append(&s, "abc", 3), TT_OK);
    T_EQ_INT(s.len, 3);
    T_EQ_STR(s.p, "abc");
    T_EQ_INT(tt_str_appendz(&s, "de"), TT_OK);
    T_EQ_STR(s.p, "abcde");
    tt_str_free(&s);
    T_CHECK(s.p == NULL);
}

static void empty_string_is_valid(void) {
    tt_str s;
    tt_str_init(&s);
    T_EQ_STR(tt_str_cstr(&s), "");
    tt_str_free(&s);
}

static void appendf_formats_and_grows(void) {
    tt_str s;
    tt_str_init(&s);
    for (int i = 0; i < 1000; i++)
        T_EQ_INT(tt_str_appendf(&s, "%d,", i % 10), TT_OK);
    T_EQ_INT(s.len, 2000);
    T_CHECK(strncmp(s.p, "0,1,2,", 6) == 0);
    tt_str_free(&s);
}

static void clear_keeps_buffer(void) {
    tt_str s;
    tt_str_init(&s);
    tt_str_appendz(&s, "hello");
    tt_str_clear(&s);
    T_EQ_INT(s.len, 0);
    T_EQ_STR(s.p, "");
    tt_str_free(&s);
}

static void copy_reports_truncation(void) {
    char buf[4];
    T_EQ_INT(tt_copy(buf, sizeof buf, "abc"), TT_OK);
    T_EQ_STR(buf, "abc");
    T_EQ_INT(tt_copy(buf, sizeof buf, "abcd"), TT_ETOOBIG);
    T_EQ_STR(buf, "abc");
}

static void strerror_names_codes(void) {
    T_EQ_STR(tt_strerror(TT_OK), "ok");
    T_EQ_STR(tt_strerror(TT_ECONFIG), "configuration error");
    T_EQ_STR(tt_strerror(-999), "unknown error");
}

static void uuid4_format_and_uniqueness(void) {
    char a[37], b[37];
    T_EQ_INT(tt_uuid4(a), TT_OK);
    T_EQ_INT(tt_uuid4(b), TT_OK);
    T_EQ_INT(strlen(a), 36);
    T_CHECK(a[8] == '-' && a[13] == '-' && a[18] == '-' && a[23] == '-');
    T_CHECK(a[14] == '4');
    T_CHECK(strchr("89ab", a[19]) != NULL);
    for (int i = 0; i < 36; i++)
        T_CHECK(a[i] == '-' || strchr("0123456789abcdef", a[i]) != NULL);
    T_CHECK(strcmp(a, b) != 0);
}

void suite_str(void) {
    T_RUN(uuid4_format_and_uniqueness);
    T_RUN(append_keeps_nul);
    T_RUN(empty_string_is_valid);
    T_RUN(appendf_formats_and_grows);
    T_RUN(clear_keeps_buffer);
    T_RUN(copy_reports_truncation);
    T_RUN(strerror_names_codes);
}
