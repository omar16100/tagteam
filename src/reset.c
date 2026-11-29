/* reset.c: read a reset time from the text of a limit message.
 *
 * Time zones: the zone in "(Asia/Shanghai)" is applied by a short change of
 * TZ around mktime(3) and localtime_r(3). tagteam has one thread, so this is
 * safe. */
#include "tagteam/reset.h"

#include "tagteam/config.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static const char *find_nocase(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (const char *p = hay; *p != '\0'; p++)
        if (strncasecmp(p, needle, n) == 0)
            return p;
    return NULL;
}

static int month_of(const char *p) {
    static const char *const names[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                        "jul", "aug", "sep", "oct", "nov", "dec"};
    for (int i = 0; i < 12; i++)
        if (strncasecmp(p, names[i], 3) == 0 && !isalpha((unsigned char)p[3]))
            return i;
    return -1;
}

/* Run mktime or localtime_r with TZ set to zone (NULL: the current TZ). */
typedef struct tz_saved {
    char *old;
    bool changed;
} tz_saved;

static tz_saved tz_push(const char *zone) {
    tz_saved s = {NULL, false};
    if (zone == NULL)
        return s;
    const char *old = getenv("TZ");
    if (old != NULL) {
        size_t n = strlen(old) + 1;
        s.old = malloc(n);
        if (s.old != NULL)
            memcpy(s.old, old, n);
    }
    setenv("TZ", zone, 1);
    tzset();
    s.changed = true;
    return s;
}

static void tz_pop(tz_saved s) {
    if (!s.changed)
        return;
    if (s.old != NULL)
        setenv("TZ", s.old, 1);
    else
        unsetenv("TZ");
    tzset();
    free(s.old);
}

static int64_t make_time(struct tm *tm, const char *zone) {
    tz_saved s = tz_push(zone);
    tm->tm_isdst = -1;
    time_t t = mktime(tm);
    tz_pop(s);
    return t == (time_t)-1 ? 0 : (int64_t)t;
}

static void break_time(int64_t at, const char *zone, struct tm *out) {
    tz_saved s = tz_push(zone);
    time_t t = (time_t)at;
    localtime_r(&t, out);
    tz_pop(s);
}

static const char *skip_spaces(const char *p) {
    while (*p == ' ')
        p++;
    return p;
}

/* "8am", "3:30pm", "6:47 AM": hour (0-23) and minute. */
static bool parse_clock(const char *p, int *hour, int *minute, const char **end) {
    if (!isdigit((unsigned char)*p))
        return false;
    int h = 0, m = 0;
    while (isdigit((unsigned char)*p))
        h = h * 10 + (*p++ - '0');
    if (*p == ':') {
        p++;
        if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1]))
            return false;
        m = (p[0] - '0') * 10 + (p[1] - '0');
        p += 2;
    }
    p = skip_spaces(p);
    bool pm;
    if (strncasecmp(p, "am", 2) == 0)
        pm = false;
    else if (strncasecmp(p, "pm", 2) == 0)
        pm = true;
    else
        return false;
    if (h < 1 || h > 12 || m > 59)
        return false;
    *hour = (h % 12) + (pm ? 12 : 0);
    *minute = m;
    *end = p + 2;
    return true;
}

/* " (Asia/Shanghai)" gives "Asia/Shanghai". */
static bool parse_zone(const char *p, char *zone, size_t size) {
    p = skip_spaces(p);
    if (*p != '(')
        return false;
    p++;
    size_t n = 0;
    while (*p != ')' && *p != '\0') {
        char c = *p++;
        if (!(isalnum((unsigned char)c) || c == '/' || c == '_' || c == '+' || c == '-'))
            return false;
        if (n + 1 >= size)
            return false;
        zone[n++] = c;
    }
    zone[n] = '\0';
    return *p == ')' && n > 0;
}

/* "Resets in 4h50m34s" */
static int64_t relative(const char *p, int64_t now) {
    char token[32];
    size_t n = 0;
    while ((isdigit((unsigned char)*p) || *p == 'h' || *p == 'm' || *p == 's' || *p == 'd') &&
           n + 1 < sizeof token)
        token[n++] = *p++;
    token[n] = '\0';
    int64_t seconds;
    if (n == 0 || tt_parse_duration(token, &seconds) != TT_OK)
        return 0;
    return now + seconds;
}

/* "Nov 28th, 2026 6:47 AM" in the local time zone. */
static int64_t try_again_at(const char *p) {
    int mon = month_of(p);
    if (mon < 0)
        return 0;
    p = skip_spaces(p + 3);
    int day = 0, year = 0, hour, minute;
    while (isdigit((unsigned char)*p))
        day = day * 10 + (*p++ - '0');
    while (isalpha((unsigned char)*p)) /* st, nd, rd, th */
        p++;
    if (*p == ',')
        p++;
    p = skip_spaces(p);
    for (int i = 0; i < 4; i++) {
        if (!isdigit((unsigned char)*p))
            return 0;
        year = year * 10 + (*p++ - '0');
    }
    p = skip_spaces(p);
    const char *end;
    if (day < 1 || day > 31 || !parse_clock(p, &hour, &minute, &end))
        return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = year - 1900;
    tm.tm_mon = mon;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    return make_time(&tm, NULL);
}

/* "8am (Zone)" or "Nov 29 at 8am (Zone)": the next such time after now. */
static int64_t resets_at(const char *p, int64_t now) {
    int mon = month_of(p), day = 0, hour, minute;
    if (mon >= 0) {
        p = skip_spaces(p + 3);
        while (isdigit((unsigned char)*p))
            day = day * 10 + (*p++ - '0');
        p = skip_spaces(p);
        if (day < 1 || day > 31 || strncasecmp(p, "at ", 3) != 0)
            return 0;
        p += 3;
    }
    const char *end;
    if (!parse_clock(p, &hour, &minute, &end))
        return 0;
    char zone_buf[64];
    const char *zone = parse_zone(end, zone_buf, sizeof zone_buf) ? zone_buf : NULL;

    struct tm today;
    break_time(now, zone, &today);
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = today.tm_year;
    tm.tm_mon = mon >= 0 ? mon : today.tm_mon;
    tm.tm_mday = mon >= 0 ? day : today.tm_mday;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    struct tm copy = tm;
    int64_t t = make_time(&copy, zone);
    if (mon >= 0 && t != 0 && t < now - 12 * 3600) {
        tm.tm_year += 1; /* the date is in the next year */
        copy = tm;
        t = make_time(&copy, zone);
    } else if (mon < 0 && t != 0 && t <= now) {
        tm.tm_mday += 1; /* the time is tomorrow */
        copy = tm;
        t = make_time(&copy, zone);
    }
    return t;
}

int64_t tt_parse_reset(const char *text, int64_t now) {
    if (text == NULL)
        return 0;
    const char *p;
    if ((p = find_nocase(text, "resets in ")) != NULL)
        return relative(p + strlen("resets in "), now);
    if ((p = find_nocase(text, "try again at ")) != NULL)
        return try_again_at(p + strlen("try again at "));
    if ((p = find_nocase(text, "resets ")) != NULL)
        return resets_at(p + strlen("resets "), now);
    return 0;
}
