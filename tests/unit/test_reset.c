/* test_reset.c: tests for the reset-time parser, with real limit texts. */
#include "tagteam/reset.h"
#include "t.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static void claude_texts_give_their_resets_at(void) {
    /* Each text and resetsAt pair comes from one real transcript line. */
    T_EQ_INT(tt_parse_reset("You've hit your Fable limit \xc2\xb7 resets 8am (Asia/Shanghai). "
                            "Switch to another model to continue.",
                            1795873832),
             1795910400);
    T_EQ_INT(tt_parse_reset("You've hit your Fable limit \xc2\xb7 resets Nov 29 at 8am (Asia/Shanghai). "
                            "Switch to another model to continue.",
                            1795785944),
             1795910400);
    T_EQ_INT(tt_parse_reset("You've hit your weekly limit \xc2\xb7 resets Nov 26 at 3pm (Asia/Shanghai)",
                            1795500570),
             1795676400);
}

static void clock_times_in_utc(void) {
    /* 2026-11-29 04:00 UTC: the next 3am is the next day. */
    T_EQ_INT(tt_parse_reset("resets 3am (UTC)", 1795924800), 1796007600);
    T_EQ_INT(tt_parse_reset("resets 3:30pm (UTC)", 1795910400), 1795966200);
    /* 2026-12-30 12:00 UTC: "Jan 2" is in the next year. */
    T_EQ_INT(tt_parse_reset("resets Jan 2 at 9am (UTC)", 1798632000), 1798880400);
}

static void codex_local_time(void) {
    char *old = getenv("TZ") != NULL ? strdup(getenv("TZ")) : NULL;
    setenv("TZ", "Asia/Shanghai", 1);
    tzset();
    T_EQ_INT(tt_parse_reset("You've hit your usage limit. Visit https://chatgpt.com/settings/usage "
                            "to purchase more credits or try again at Nov 28th, 2026 6:47 AM.",
                            1795500000),
             1795819620);
    T_EQ_INT(tt_parse_reset("try again at Dec 1st, 2026 12:05 PM", 1795500000), 1796097900);
    if (old != NULL)
        setenv("TZ", old, 1);
    else
        unsetenv("TZ");
    tzset();
    free(old);
}

static void agy_relative_times(void) {
    T_EQ_INT(tt_parse_reset("Individual quota reached. Please upgrade your subscription to increase "
                            "your limits. Resets in 4h50m34s.",
                            1000),
             1000 + 17434);
    T_EQ_INT(tt_parse_reset("Resets in 112h50m0s.", 1000), 1000 + 406200);
    T_EQ_INT(tt_parse_reset("You have exhausted your capacity on this model. Resets in 0s.", 1000), 1000);
}

static void texts_with_no_reset_time(void) {
    T_EQ_INT(tt_parse_reset("Please try again in a few minutes.", 1000), 0);
    T_EQ_INT(tt_parse_reset("You've hit your session limit", 1000), 0);
    T_EQ_INT(tt_parse_reset("resets soon", 1000), 0);
    T_EQ_INT(tt_parse_reset("try again at noon", 1000), 0);
    T_EQ_INT(tt_parse_reset("", 1000), 0);
    T_EQ_INT(tt_parse_reset(NULL, 1000), 0);
}

void suite_reset(void) {
    T_RUN(claude_texts_give_their_resets_at);
    T_RUN(clock_times_in_utc);
    T_RUN(codex_local_time);
    T_RUN(agy_relative_times);
    T_RUN(texts_with_no_reset_time);
}
