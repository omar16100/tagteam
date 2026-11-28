# tagteam: own chat UI with headless agents

Date: 28 Nov 2026. Status: in progress. This plan replaces Part B of [the thin-slice plan](2026-11-28-2300_tagteam-thin-slice.md). Its review findings (Part A) stay valid, but the findings about tmux, the screen and the start gate no longer apply.

## Context

The owner wants a command-line interface like `claude` or `codex`, with tagteam's own chat UI. So tagteam draws the conversation itself and runs each agent in a headless mode behind the UI. At a limit, the conversation continues in the same window with the next agent.

This design removes three problems of the tmux design:

- Headless modes show no trust dialogs (verified for `claude -p`; ACP and app-server need no TUI).
- tagteam reads structured protocol events, not screen text.
- tagteam owns the conversation record, so the handoff file needs no transcript parser.

## Command-line interface

```text
tagteam [options] [prompt]        open the chat UI; with a prompt, start a new task
tagteam -p [options] <prompt>     no UI: run the task, print the result, exit
tagteam resume [task]             open a task again (the newest task if none)
tagteam ls                        list tasks
tagteam stop <task>               stop a task
tagteam doctor                    check the agents, the config and the tools
tagteam version | help

options:
  -C, --cd <dir>            repository (default: the current directory)
  -n, --name <task>         task name (default: from the prompt)
  -l, --ladder <name>       ladder (default: task.ladder)
  -c, --config <key=value>  override one config value (TOML value)
  --class W|C               data class of the task (default: task.data_class)
  --approve ask|edits|all   approval policy (default: ask; -p mode: edits)
```

Slash commands in the UI: `/handoff [rung]`, `/model <model>`, `/ladder`, `/status`, `/stop`, `/quit`.

## Agent protocols

| Agent | Headless mode | Turn input | Limit signal | Approvals |
|---|---|---|---|---|
| Claude Code | `claude -p --input-format stream-json --output-format stream-json --verbose --include-partial-messages --permission-prompt-tool stdio --session-id <uuid> --settings <json>` | one `user` JSON line for each turn | `result` with an API error; transcript line with `quotaLimits` (S0 fixtures) | `control_request` `can_use_tool`, answer with `control_response` |
| Codex | `codex app-server` (JSON-RPC v2) | `thread/start`, then `turn/start` | `turn/completed` with `TurnError.codexErrorInfo` = `usageLimitExceeded` (limit) or `serverOverloaded` / `rateLimitExceeded` (transient) | server requests `item/commandExecution/requestApproval`, `item/fileChange/requestApproval` |
| agy | `agy acp` (first-party ACP server) | `session/new`, then `session/prompt` | agent text "quota reached ... Resets in", log line `errorreport.go` (S0 fixtures) | `session/request_permission` |

Verified on 28 Nov 2026 with no quota: the Claude `initialize` control request answers with the account, the commands and the model list; the Codex app-server schema (`codex app-server generate-json-schema`) has the methods above; `agy acp` answered `initialize` and `session/new` (toad check).

Each adapter is one C file that turns its protocol into the same events:
`text_delta`, `message`, `tool_start`, `tool_end`, `approval_request`, `turn_end`, `limit` (window, reset time), `transient`, `auth_error`, `session_id`.

## Architecture

- One process: the UI (or the `-p` printer), one engine and one agent child process. One `poll(2)` loop reads the terminal, the agent stdout and stderr pipes, and the timers.
- The agent runs with `posix_spawn` and pipes, in its own process group, in the task worktree.
- State in `~/.local/state/tagteam/tasks/<task>/`: `task.json`, `conversation.jsonl` (all user and agent messages, written by tagteam), `runs/<seq>/run.json`, `runs/<seq>/agent.log` (stderr), `handoff.journal`. A shared `pools.json` with `flock`.
- Handoff: stop the agent (SIGTERM to the process group, then SIGKILL), guarded checkpoint commit, bundle from `conversation.jsonl` and git, start the next rung with the bundle prompt. Same agent and account with another model: Claude `set_model` control request, no restart.
- WAIT: the UI shows the reset time and a countdown. The task starts again after the earliest reset.
- UI library: termbox2 v2.7.0 (MIT, one header), vendored.
- tmux is not necessary. To keep a task alive after the terminal closes, run tagteam inside tmux. A detached mode (daemon and socket) comes later.

## Steps (each test-first)

1. **C1, process and line tools.** `spawn.c` (pipes, process group, signal reset, close-on-exec, timeout, kill) and a JSON-lines reader (partial lines, a size cap). Unit tests with `/bin/sh` children.
2. **C2, Claude adapter.** Encoder (user turn, control responses) and decoder (stream-json lines to events). Record real stream-json fixtures with one short prompt. Unit tests on the fixtures.
3. **C3, engine and `-p` mode.** Task creation (worktree, branch), the session loop, `conversation.jsonl`, the `-p` printer. First usable command: `tagteam -p "<prompt>"` with Claude Code.
4. **C4, Codex adapter and handoff.** App-server encoder and decoder, the scheduler, the handoff journal, the bundle writer, WAIT. Integration tests with fake agents (small C programs that speak each protocol and send a limit) never spend quota.
5. **C5, chat UI.** termbox2: header (task, rung, model, state), transcript with scrollback, input line, approval prompt, handoff banner, slash commands.
6. **C6, agy adapter.** ACP client, the agy log watcher for the account quota.
7. **C7, resume and doctor.** `tagteam resume`, `tagteam ls`, `tagteam stop`, `tagteam doctor`.

## Verification

- `make test` and `make asan` pass; a clean clone builds.
- Fake-agent integration test: a task starts on fake Claude, gets a limit, hands off to fake Codex with a bundle, goes to WAIT when both are blocked, and starts again after the fake reset.
- Manual check: `tagteam -p "Reply with PONG"` prints PONG through Claude Code; the chat UI opens, streams a reply, asks for an approval and runs `/handoff codex:default`.
- Not verified until daily use: a real limit for each vendor.
