/* agent.c: names of the adapter events (for logs and tests). */
#include "tagteam/agent.h"

const char *tt_event_name(tt_event_kind kind) {
    switch (kind) {
    case TT_EV_READY: return "ready";
    case TT_EV_SESSION: return "session";
    case TT_EV_TEXT_DELTA: return "text_delta";
    case TT_EV_MESSAGE: return "message";
    case TT_EV_TOOL_START: return "tool_start";
    case TT_EV_TOOL_END: return "tool_end";
    case TT_EV_APPROVAL: return "approval";
    case TT_EV_POOL: return "pool";
    case TT_EV_LIMIT: return "limit";
    case TT_EV_TRANSIENT: return "transient";
    case TT_EV_AUTH: return "auth";
    case TT_EV_TURN_END: return "turn_end";
    case TT_EV_ERROR: return "error";
    }
    return "unknown";
}
