/* policy.h: which tool calls "ttfix record-claude" allows.
 *
 * The recorder runs a real agent, so it must not allow arbitrary tools.
 * It allows only: Bash with the exact command "echo tagteam-ok", and Write
 * or Edit for a file inside its own scratch directory. All else is denied.
 */
#ifndef TTFIX_POLICY_H
#define TTFIX_POLICY_H

#include "cJSON.h"

#include <stdbool.h>

bool ttfix_tool_allowed(const char *tool, const cJSON *input, const char *scratch_dir);

/* Codex: a fileChange item is allowed if it has changes and the path of each
 * change is inside the scratch directory. A command is allowed only if it is
 * exactly "echo tagteam-ok". */
bool ttfix_codex_change_allowed(const cJSON *item, const char *scratch_dir);
bool ttfix_codex_command_allowed(const char *command);

#endif
