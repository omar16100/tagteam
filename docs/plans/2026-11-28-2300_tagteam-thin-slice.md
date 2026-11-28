# tagteam: spec review and thin-slice build plan

## Context

The owner wrote a spec for tagteam, a C11 tool. tagteam runs coding agents in tmux. When the active agent hits a usage limit, tagteam moves the task to the next agent in a ladder, with a handoff bundle in the same git worktree.

The owner asked for a review of the spec and wants to build the tool. Decisions from the owner (28 Nov 2026):

- Language: C11, as the spec says.
- Agent model: profiles and data classes (an agent entry has an adapter type, a binary, env, args, a pool, a vendor and a data class).
- Scope: a thin slice first, then grow to the full spec.
- Repository: this repository. The project name changed from tagteam to tagteam on 28 Nov 2026.

Sources of the review: read-only checks on this Mac (Claude Code 2.1.332, codex-cli 0.172.0, agy 1.5.18, tmux 3.7c, real transcripts and rollouts), and one independent reviewer agent that read the spec and the tmux and git manuals.

## Part A: Review findings

### A1. Facts that the spec has correct (verified)

- Claude Code has the `StopFailure` hook. A limit line in the transcript has `"error":"rate_limit"`, `"apiErrorStatus":429` and `quotaLimits.resetsAt` (Unix seconds).
- The setting `autoContinueAtUsageLimit` exists, and its default is `true`. The `/rate-limit-options` menu arms an auto-resume. The CAUTION in the spec is necessary.
- Codex rollouts contain `usage_limit_exceeded` (35 files on this Mac). `codex resume [SESSION_ID] [PROMPT]` exists.
- The agy transcript path `brain/<id>/.system_generated/logs/transcript.jsonl` is correct. `agy --conversation <id>` exists.
- tmux control mode sends `%output` only for the attached session.

### A2. Detection errors (high)

1. **The debounce rule can drop a real limit.** Rule 1 ignores all signals for 60 s after the first one. A medium screen match ("usage limit" in test output) then hides a high `StopFailure` 20 s later, and the task stays at the limit. Also, low signals have no defined outcome. Change: debounce only after an action, keyed by (run, window). A higher-confidence signal always passes. Define the result of a low signal.
2. **agy `RESOURCE_EXHAUSTED` is not always a quota limit.** Real line: `RESOURCE_EXHAUSTED (code 429): We are currently experiencing high demand and are temporarily at capacity. Please try again in a few minutes.` Change: classify it as `transient` (retry the same rung, do not block the pool).
3. **Limit text inside tool output gives false limits.** A real agy line "Third-party quota reached ... Resets in 4h50m34s" came from the output of a shell command that the model ran. The patterns "quota", "usage limit" and "limit reached" also match normal agent output. Change: parsers use only system-level records (Claude `isApiErrorMessage == true`, Codex `payload.error`, agy `source == "SYSTEM"`). Screen text never triggers a handoff in v1.
4. **Codex: the limit is inside the `task_complete` event.** The spec uses `task_complete` as the idle signal. Change: a `task_complete` with `payload.error.codex_error_info == "usage_limit_exceeded"` is a limit, not idle.
5. **Reset patterns do not match real text.** Real: "You've hit your Fable limit · resets Nov 29 at 8am (Asia/Shanghai). Switch to another model to continue." The spec patterns miss "Fable", the date and the time zone. Change: structured reset data first (Claude `resetsAt`; Codex "try again at Nov 28th, 2026 6:47 AM"; agy "Resets in 4h50m34s"). Never apply a 7-day default.
6. **Window types have other names.** A Fable limit has `rateLimitType: "seven_day_overage_included"`. Rule 3 then blocks the whole account and skips `claude:opus`. Change: map `rateLimitType` plus the run model to the window. "Switch to another model" means a model window, so the next rung can be the same agent with another model.
7. **POSIX ERE differs between macOS and glibc.** `\b`, `\d`, `\s` and `(?i)` are not portable. Some existing tools use patterns such as `\b429\b`. Change: `tagteam doctor` rejects backslash classes; use `[[:digit:]]` and `REG_ICASE`.

### A3. State machine and handoff (high)

8. **The handoff is not crash-safe.** The kill is step 1 and the record is step 6. A crash after `new-session` and before the record makes a second agent start in the same worktree at restart. A crash after step 1 leaves no agent. Change: write a handoff journal (handoff row plus a pending next run) before each action. Each step has a step counter and is repeatable. Allow one handoff for each task at a time. Drop signals and replays for runs that are not ACTIVE.
9. **No transition table.** DONE comes only from `stop`; a clean agent exit is not defined. A limit during PAUSED is lost, and the state after resume is not defined. If all rungs are broken, WAIT has no timer. Adapters and the start-up check also change state, although "only the scheduler changes state". Change: one transition table that every writer uses. Add `STOPPING` and `NEEDS_USER`. Go to FAILED when all rungs are broken.
10. **Stopping the old run with quit keys is unsafe.** The keys can join a half-typed prompt or go into a limit menu. Killing only the pane process leaves test runners and dev servers alive. Change: send no keys. Send SIGTERM to the process group, wait, then SIGKILL. Read the transcript after the exit.
11. **The checkpoint commit can fail or hang.** Causes: an `index.lock` from a killed git, a rebase or merge in progress, slow or file-changing pre-commit hooks, a GPG passphrase prompt, a branch that the agent changed, and untracked secrets (redaction covers only the bundle). Change: `git -c commit.gpgsign=false commit --no-verify` with a timeout; skip the commit on a lock, a rebase or a branch change; skip files larger than 5 MiB; write a failed commit into the bundle, and continue the handoff.
12. **`.git/info/exclude` does not exist in a linked worktree** (`.git` is a file there). Use `git rev-parse --git-path info/exclude`.
13. **WAIT and auto-continue.** The spec does not say if WAIT kills the run. With auto-continue on, Claude continues at the reset while tagteam also starts a run. Change: WAIT always stops the run. `tagteam doctor` checks the setting for each configured profile (each `CLAUDE_CONFIG_DIR`), not one file.
14. **Return to a higher rung causes loops.** A 60 min default cooldown can end while the account is still blocked: return, limit, handoff, two times each hour, then FAILED after about 10 hours. The `Stop` hook also fires when you type. Change: `return_policy = "stay"` in v1. Later, allow a return only with a known reset time that is past, no attached client and N idle minutes. Count repeat limits apart from `max_handoffs`.

### A4. Gaps that stop an unattended run (high)

15. **Blocking dialogs at start.** A new worktree can show the Claude trust dialog, the Codex trust prompt, a login screen or an update notice, and tagteam sees no signal. Change: a start gate polls `capture-pane` until a ready pattern or a known dialog shows. S0 result: the Codex `-c` trust override does not skip the prompt, and all three agents show a trust dialog for a new path (see [spikes.md](../spikes.md)). For Claude, keep worktrees below a trusted parent (doctor checks). Otherwise the run goes to `NEEDS_USER`.
16. **Permission prompts.** Interactive agents stop at approval prompts. Change: `NEEDS_USER` from the Claude `Notification` and `PermissionRequest` hooks (both exist in the binary). tagteam never hands off a run in `NEEDS_USER`, except on a limit.
17. **The user can type in the pane.** Change: no handoff and no model switch while a client is attached (`#{session_attached}`), except on a limit.

### A5. Fit with real setups (high)

18. **Global hooks in a shared, symlinked settings file.** Some setups share one `~/.claude/settings.json` between Claude profiles through a symlink. An atomic rename breaks the link, and the hooks fire in each Claude session of the user. Change: inject the hooks for each run with `claude --settings '<json>'` (this flag merges with user settings). `tagteam hook` exits 0 at once, with no output, if `TAGTEAM_RUN_ID` is not set (Claude reads hook output).
19. **Use the default tmux server, not `-L tagteam`.** Many users work inside tmux all day. From inside tmux, `-L tagteam attach` makes a nested client, and other tmux tools see only the default server. Change: default server with the `tt-` prefix, `tmux_socket` as an option, `switch-client` from inside tmux. Tests use `-L tagteam-test`.
20. **tmux targets match by prefix and glob.** `tt-oauth-1` can match `tt-oauth-10` (tmux.1, target rules). Names also change `.` and `:` (`gpt-6.2-astra`, `glm-5.3[1m]`). Change: keep the IDs from `new-session -P -F '#{session_id} #{pane_id}'`, or use `=name`. Sanitize names to `[A-Za-z0-9_-]`.
21. **The bare binary is not the user's `claude` command.** Shell wrappers often add `--mcp-config`, `--settings`, `CLAUDE_CONFIG_DIR` and a trust step. Change: agent entries carry `env` and `args`, so one entry can equal a shell wrapper. Resolve the absolute binary path at `tagteam new`. Pass profile directories with `new-session -e`, and derive watch paths from them.
22. **Run correlation for Codex and agy.** You run many Codex and agy sessions at the same time. Change: match by the cwd recorded in the log (Codex `session_meta`) and a creation time after the run start, not by "newest file". The agy record of the cwd is not verified.
23. **Data class.** A work task (class W) must never go to a class C rung (for example a personal account, or a Claude Code profile on a third-party gateway). Change: each agent has `data_class`, each task has a class, the scheduler skips rungs that do not match. Keep the non-goal "no rotation between two accounts of one vendor": the config check rejects such a ladder.
24. **A local usage monitor can give the pool data.** For example, the local HTTP API of OpenUsage gives `resetsAt`, `utilization` and `windowSeconds` for all providers, also Claude. A later `poll_usage` can read it (local only, so G5 stays true).

### A6. C and build issues (medium)

25. **Remove from v1:** SQLite (about 1 to 1.5 MiB, risk for the 2 MiB goal), the socket IPC, pipe-pane FIFOs (a FIFO with no writer spins on end-of-file; at restart `pipe-pane -o` closes a live pipe and opens none), kqueue and inotify (watches do not recurse, so the new `~/.codex/sessions/YYYY/MM/DD` directory at midnight is missed). Use 1 s `stat` polling of known files and `capture-pane` polls.
26. **Build:** `-Wconversion -Werror` fails on cJSON and tomlc17, so set flags for each file. Apple clang has no libFuzzer (needs Homebrew LLVM). macOS make is GNU Make 3.81. `_POSIX_C_SOURCE=200809L` hides `getpeereid` and `memmem`, so set feature macros for each platform. Measure the binary size in S1.
27. **Process rules:** set close-on-exec on each descriptor; reset signals in children with `POSIX_SPAWN_SETSIGDEF` and `POSIX_SPAWN_SETSIGMASK`; `posix_spawn` cannot change directory, so use `git -C` and `tmux -c`; one reaper for child processes; run git work outside the main loop or with a timeout.
28. **Data rules:** store cooldowns as wall-clock deadlines (Linux `CLOCK_MONOTONIC` stops during suspend) and cap the poll timeout. Transcript lines can be megabytes: buffer partial lines, cap the size, and filter by substring before cJSON. Use `REG_STARTEND` for regex on buffers.

### A7. Open decisions in the spec

- Decision 1 (layout): one session for each run, on the default server.
- Decision 2 (return policy): `stay` in v1.
- Decision 3 (checkpoint commit): on, with the guards in item 11.
- Decision 4 (agy first prompt): solved. `agy -i "<prompt>"` (`--prompt-interactive`) exists.
- Decision 5 (Codex usage poll): off. A local usage monitor is the better source later.

## Part B: Thin-slice plan (C11)

### Goal of the slice

One task moves from Claude Code to Codex at a real limit signal, with a crash-safe handoff and a bundle. It waits when all rungs are blocked, and it starts again after the reset. agy joins after the S0 spike confirms a system-level quota record. Each part is test-first (red, green, refactor).

### Design of the slice

- One binary `tagteam`. `tagteam new` starts a supervisor for the task: a detached process (`setsid`) with a pid file and a log file. No socket.
- State: JSON files with cJSON in `~/.local/state/tagteam/`: `tasks/<task>/task.json`, `tasks/<task>/runs/<seq>/run.json`, `tasks/<task>/runs/<seq>/events.jsonl`, `tasks/<task>/handoff.journal`, and a shared `pools.json` with `flock`. Write each file atomically (temporary file plus `rename`).
- Hooks: `tagteam hook claude <event>` appends one line to the `events.jsonl` of its run and exits 0. Hooks come from `--settings` for each run.
- Signals: Claude `StopFailure` hook and transcript line (high), Codex rollout `task_complete` error (high). `capture-pane` polls only for the start gate and `NEEDS_USER`.
- Pure functions for the detectors, the transition table and the scheduler (input structs, output decision), so unit tests need no tmux.
- Config: TOML with tomlc17. `[agents.<name>]` has `adapter`, `bin`, `env`, `args`, `pool`, `vendor`, `data_class`. Ladders list `<agent>:<model>` rungs.

### Steps

1. **S0, spikes and fixtures (no model quota where possible).** Write each result into `docs/spikes.md`:
   - `claude --settings '{"hooks":...}'` adds hooks next to the user hooks, and `TAGTEAM_RUN_ID` reaches the hook. Where `autoContinueAtUsageLimit` lives, and if `--settings` can set it.
   - Codex per-run trust override with `-c`; interactive start with a positional prompt; `session_meta` cwd.
   - agy: `-i` first prompt; a system-level quota record; how a brain directory records its cwd.
   - Ready patterns and dialog patterns on the screen for each agent.
   - Start recording now: copy real hook payloads, transcript limit lines and rollout lines, with secrets removed, into `tests/fixtures/` (the samples from this review are the first ones).
2. **S1, skeleton.** Repository, `Makefile` (strict flags for `src/`, relaxed flags for `vendor/`, targets `all`, `debug`, `asan`, `test`), vendored cJSON and tomlc17, `str.c`, `arena.c`, `spawn.c` (the process rules in item 27), a small test runner, config load and validation (data class, vendor rule, regex check), `tagteam doctor`.
3. **S2, parsers.** Table-driven tests first: Claude transcript line and hook payload, Codex rollout line; reset parsers (epoch, "Nov 28th, 2026 6:47 AM", "Resets in 4h50m34s", "resets Nov 29 at 8am (Asia/Shanghai)"); classes `limit`, `transient`, `idle`, `needs_user`, `none`. Add the agy parser with its fixtures (capacity line = `transient`, tool-output line = `none`).
4. **S3, run lifecycle.** `tmux.c` (IDs from `-P -F`, `=name` targets), worktree creation, per-run hooks, `tagteam hook`, the 1 s file tailer, the start gate, and the commands `new`, `attach`, `status`, `stop`. Integration tests with fake agents on `tmux -L tagteam-test`.
5. **S4, handoff and scheduler.** Transition table and scheduler (tests first), `pools.json` with `flock`, the handoff journal with repeatable steps, process-group stop, the guarded checkpoint commit, the bundle writer (golden files), redaction, WAIT with a wall-clock timer, same-agent resume with another model. Integration tests: fake Claude limit, then fake Codex, then WAIT, then resume; a `kill -9` of the supervisor during each handoff step.
6. **S5, daily use.** Use tagteam on real tasks. Do not spend quota to force a limit. Record the event rows and the time from signal to new run.

Later, toward the full spec: agy in the ladder (after S0), daemon with socket, several tasks, SQLite, pipe-pane stream, return to a higher rung, in-session `/model` switch (confirm with `PostModelSwitch`), local usage monitor as a usage source, fuzzing with Homebrew LLVM, man pages, Linux CI.

### Repository files (first commits)

- `docs/spec-v0.md`: the original spec, verbatim.
- `docs/review.md`: Part A of this plan.
- `docs/plans/2026-11-28-2300_tagteam-thin-slice.md` and `docs/plans/index.md`: a copy of this plan and the index (project rule).
- `Makefile`, `include/tagteam/*.h`, `src/*.c`, `src/adapters/{claude,codex,agy}.c`, `vendor/`, `tests/unit/`, `tests/fixtures/`, `tests/fake-agents/`, `tests/integration/run.sh`.

## Verification

- `make test` and `make asan test` pass on macOS with Apple clang.
- Parser tests pass on the real fixtures: the agy capacity line (`transient`), the agy tool-output line (`none`), the Codex `task_complete` error (`limit`), and the Claude Fable limit line (model window, `resetsAt` read).
- `tests/integration/run.sh` on `tmux -L tagteam-test`: a fake task goes through a handoff, writes a bundle, goes to WAIT and starts again after the fake reset. A `kill -9` of the supervisor at each handoff step never gives two live runs for one task.
- A manual check: `tagteam new` in a scratch repository starts real Claude Code in a `tt-` session, and the `SessionStart` hook event arrives in `events.jsonl`.
- Not verified in the slice: real limits for each vendor (S5 daily use), and agy in a ladder.
