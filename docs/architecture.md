# Architecture

This document describes how `tagteam -p` runs a task. The chat UI is not built yet. It will use the same engine.

## Flow of one task

1. The CLI reads the options and the config, and finds the git repository.
2. The engine makes a task: a name, a worktree, a branch and a record in the state directory.
3. The scheduler picks the first rung of the ladder that the data class allows, that no limit blocks, and that is not broken.
4. The engine starts the agent of that rung in headless mode and sends the prompt.
5. The adapter decodes the output of the agent into events. The engine prints the reply, answers approval requests and notes the result of the turn.
6. If the turn ends with no error, the task is done. Otherwise the engine does the handoff (see below) and goes back to step 3.

## Source files

| Area | Files | Job |
|---|---|---|
| CLI | `cli.c`, `main.c` | Options, config load, exit codes. |
| Config | `config.c` | TOML parse and checks. |
| Engine | `engine.c` | The task loop, the approval policy, the handoff steps. |
| Scheduler | `sched.c`, `reset.c` | Quota blocks in `pools.json`, the choice of the next rung, the parser for reset times. |
| Handoff | `handoff.c`, `git.c` | The checkpoint commit, the handoff file, redaction. |
| Adapters | `adapter.c`, `claude.c`, `codex.c`, `agent.c` | One interface for each agent protocol. |
| Process | `spawn.c`, `lines.c` | Start and stop agent processes, split output into lines. |
| Task state | `task.c`, `pathcheck.c` | Names, paths, the task record, the conversation log, the path check. |
| Base | `str.c`, `arena.c`, `uuid.c` | String buffer, arena allocator, UUID. |

The code in `vendor/` is cJSON and tomlc17. Do not edit it.

## Adapters

An adapter turns the protocol of one agent into one list of events. The engine does not know the protocols.

| Adapter | Command | Protocol |
|---|---|---|
| `claude` | `claude -p --input-format stream-json --output-format stream-json ...` | JSON lines. Tool requests come as `can_use_tool` control requests. |
| `codex` | `codex app-server` | JSON-RPC over standard input and output. |
| `agy` | `agy acp` | Not ready. The adapter returns an error. |

The events are: ready, session, text delta, message, tool start, tool end, approval, pool state, limit, transient error, login error, turn end and error. A limit event can have a window name, a model scope and a reset time.

tagteam sets `autoContinueAtUsageLimit` to `false` for Claude Code. tagteam must decide what happens at a limit, not the agent. The effect at a real limit is not verified yet.

## Results of a turn

| Result | Cause | What the engine does |
|---|---|---|
| done | The turn ends with no error. | Exit 0. |
| limit | A usage limit event. | Block the pool, hand off to the next rung. |
| transient | A temporary error, such as a busy server. | Try the same rung again after the `transient` cooldown. After 3 tries, the rung is broken. |
| login error | The agent needs a login. | The rung is broken for this task. Exit 4 if no rung is left. |
| error | The agent crashed or sent bad data. | The rung is broken for this task. |

A model limit blocks only that model of the pool. Other models of the pool stay free. A limit that names no model blocks the whole pool. If the limit text has no reset time, the block lasts as long as the `unknown` cooldown.

If the next rung uses the same agent entry with a different model, it resumes the session of the previous rung. Otherwise it starts a new session and reads the handoff file.

## The handoff

When a run fails, the engine does these steps. After each step it writes the step name to `handoff.journal` in the task directory.

1. `failed`: the engine notes that the run failed.
2. `committed`: the engine makes the checkpoint commit.
3. `written`: the engine writes `.tagteam/handoff/NN.md` in the worktree.

Then the engine picks the next rung and sends it this prompt: "You continue a task from a different agent. Read `<path>` first. Then continue the task."

Nothing reads the journal yet. The command `tagteam resume` will use it to finish a handoff that a crash stopped.

If all rungs are blocked, the engine waits until the earliest reset time, and then picks again. With `--no-wait`, it exits with code 3. A task stops with an error after `task.max_handoffs` failed runs.

## State on disk

The state directory is `$XDG_STATE_HOME/tagteam`. If `XDG_STATE_HOME` is not set, it is `~/.local/state/tagteam`.

| Path | Content |
|---|---|
| `pools.json` | The quota blocks. All tasks share this file. Writers hold an exclusive `flock`. |
| `tasks/<task>/task.json` | The task record: name, worktree, branch, base commit, ladder, data class, state. |
| `tasks/<task>/conversation.jsonl` | One line for each message of the user, the agent and the system. |
| `tasks/<task>/handoff.journal` | The last step of the last handoff. |

The worktree is `../<repo>.tagteam/<task>` by default, on the branch `tagteam/<task>`. The directory `.tagteam/` in the worktree is in the git exclude file.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | The task is done. |
| 1 | Error. |
| 2 | Usage error. |
| 3 | All rungs are blocked by a usage limit, and `--no-wait` is set. |
| 4 | Login error, and no rung is left. |

## Tests

- `make test` builds and runs the unit tests. The tests in `tests/unit/` start the real engine with fake agents.
- The fake agents are `tests/fake-agents/fake_claude.c` and `fake_codex.c`. Environment variables select a mode: for example a usage limit, a temporary error or a file change.
- `tests/fixtures/` has real records of Claude Code and Codex, with the private data removed by `ttfix scrub`. `ttfix record-claude` and `ttfix record-codex` make new records. They are in `tools/ttfix/`.
- `make asan` runs the same tests with AddressSanitizer and UBSan.
