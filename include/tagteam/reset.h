/* reset.h: read a reset time from the text of a limit message.
 *
 * Used when a limit event has no structured reset time. Known forms:
 *   "Resets in 4h50m34s"                      (agy; relative to now)
 *   "try again at Nov 28th, 2026 6:47 AM"     (Codex; local time)
 *   "resets 8am (Asia/Shanghai)"              (Claude Code; the next 8am there)
 *   "resets Nov 29 at 8am (Asia/Shanghai)"    (Claude Code; that day)
 */
#ifndef TAGTEAM_RESET_H
#define TAGTEAM_RESET_H

#include <stdint.h>

/* The reset time in Unix seconds, or 0 if the text has none. */
int64_t tt_parse_reset(const char *text, int64_t now);

#endif
