/* t.h: a minimal test harness for the tagteam unit tests.
 *
 * Each test file defines one suite function, for example suite_str(). The
 * runner in tests/unit/main.c calls each suite. A failed check records the
 * file and the line, and the test continues.
 */
#ifndef TAGTEAM_T_H
#define TAGTEAM_T_H

#include <stdio.h>
#include <string.h>

extern int t_checks;
extern int t_failures;
extern const char *t_current;

#define T_RUN(fn)                                                              \
    do {                                                                       \
        t_current = #fn;                                                       \
        fn();                                                                  \
    } while (0)

#define T_FAIL(...)                                                            \
    do {                                                                       \
        t_failures++;                                                          \
        fprintf(stderr, "FAIL %s (%s:%d): ", t_current, __FILE__, __LINE__);   \
        fprintf(stderr, __VA_ARGS__);                                          \
        fputc('\n', stderr);                                                   \
    } while (0)

#define T_CHECK(cond)                                                          \
    do {                                                                       \
        t_checks++;                                                            \
        if (!(cond))                                                           \
            T_FAIL("%s", #cond);                                               \
    } while (0)

#define T_EQ_INT(a, b)                                                         \
    do {                                                                       \
        long long t_a_ = (long long)(a), t_b_ = (long long)(b);                \
        t_checks++;                                                            \
        if (t_a_ != t_b_)                                                      \
            T_FAIL("%s == %s: %lld != %lld", #a, #b, t_a_, t_b_);              \
    } while (0)

#define T_EQ_STR(a, b)                                                         \
    do {                                                                       \
        const char *t_a_ = (a), *t_b_ = (b);                                   \
        t_checks++;                                                            \
        if (t_a_ == NULL || t_b_ == NULL || strcmp(t_a_, t_b_) != 0)           \
            T_FAIL("%s == %s: \"%s\" != \"%s\"", #a, #b,                       \
                   t_a_ ? t_a_ : "(null)", t_b_ ? t_b_ : "(null)");            \
    } while (0)

#define T_CONTAINS(hay, needle)                                                \
    do {                                                                       \
        const char *t_h_ = (hay), *t_n_ = (needle);                            \
        t_checks++;                                                            \
        if (t_h_ == NULL || strstr(t_h_, t_n_) == NULL)                        \
            T_FAIL("%s contains \"%s\": got \"%s\"", #hay, t_n_,              \
                   t_h_ ? t_h_ : "(null)");                                    \
    } while (0)

#endif
