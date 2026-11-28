# S0 spike results

The spikes ran before the rename from baton to tagteam. They used the variable `BATON_RUN_ID` (now `TAGTEAM_RUN_ID`) and the test server `baton-spike`.

Date: 28 Nov 2026. Machine: macOS 26.5 (arm64), tmux 3.7c, Claude Code 2.1.332, codex-cli 0.172.0, agy 1.5.18.
Each spike ran on a separate tmux server (`tmux -L baton-spike`) in scratch repositories below `/tmp`. No spike sent a model prompt, except where the text says so.

## Results

| # | Question | Result | Effect on the plan |
|---|---|---|---|
| 1 | Do per-run hooks from `claude --settings '<json>'` work? | Yes. `SessionStart` fired from the `--settings` JSON. | Inject hooks for each run. No change to `~/.claude/settings.json`. |
| 2 | Does `BATON_RUN_ID` from `tmux new-session -e` reach the hook? | Yes (`run=spike-1` in the hook record). | Use `-e BATON_RUN_ID=<id>`. |
| 3 | What does the `SessionStart` payload contain? | `session_id`, `transcript_path`, `cwd`, `model`, `source` (`startup`), `hook_event_name`. | `transcript_path` gives the file to tail. No search for the transcript. |
| 4 | Does a hook fire before the trust dialog? | No. In a new path, Claude shows the trust dialog first, and `SessionStart` fires only after the answer. | The start gate must read the screen. A hook cannot report the dialog. |
| 5 | Can an API error give a `StopFailure` payload at no cost? | No. An unknown model fails before the turn ("There's an issue with the selected model"), and no hook fires. | The transcript limit line (verified format) is the primary Claude signal. `StopFailure` is a second signal until a real payload is recorded. |
| 6 | Where is `autoContinueAtUsageLimit`? | In the settings schema: "When a claude.ai usage limit stops your session, wait for the limit to reset and continue the task automatically. When off, the limit dialog offers the wait as a choice". Default `true`. | Set `"autoContinueAtUsageLimit": false` in the per-run `--settings` JSON. The effect at a real limit is not verified. |
| 7 | Does `codex -c 'projects."<dir>".trust_level="trusted"'` skip the Codex trust prompt? | **No.** The prompt "Trust this folder? ... 1. Trust and continue" still showed. | Plan item A4.15 was wrong. The start gate handles the Codex trust prompt. |
| 8 | Does agy show a trust dialog? | Yes: "Do you trust the contents of this project?", default "Yes, I trust this folder". | The start gate handles it. |
| 9 | Does `tmux new-session -P -F` give IDs? | Yes: `$0 %0 58378` for `'#{session_id} #{pane_id} #{pane_pid}'`. | Keep session and pane IDs. Do not target runs by name. |
| 10 | When does Codex write the rollout file? | At the first turn. An idle session with no prompt has no rollout file. | tagteam gives the first prompt in argv, so the file appears at once. Match it by `session_meta.cwd`. |
| 11 | Where does agy write the account quota error? | Not in the transcript. In the log file `log/<kind>-<YYYYMMDD_HHMMSS>[-<pid>].log` as an `errorreport.go` line: `RESOURCE_EXHAUSTED (code 429): Individual quota reached ... Resets in 112h50m0s.` | agy needs two sources: the transcript (model capacity) and the log (account quota). |
| 12 | What agy transcript records exist for limits? | `source: SYSTEM`, `type: ERROR_MESSAGE`: "temporarily at capacity ... try again in a few minutes" (transient) and "You have exhausted your capacity on this model. Resets in 0s." (model window). Quota text in `source: MODEL` lines is tool output. | Parser rules for the agy fixtures. |

## Screen patterns for the start gate

Text from the real screens. A pattern is a fixed substring unless the text says otherwise.

| Agent | Screen | Text | Key to accept |
|---|---|---|---|
| Claude | Trust dialog | `Quick safety check: Is this a project you created or one you trust?` | `Down`, `Enter` (the default is "No, exit") |
| Claude | Ready | `Claude Code v` and the prompt line `❯` | none |
| Codex | Trust prompt | `Trust this folder?` and `1. Trust and continue` | `Enter` |
| Codex | Ready | `Ask Codex to do anything` and `Ready` in the status line | none |
| agy | Trust dialog | `Do you trust the contents of this project?` | `Enter` (the default is "Yes, I trust this folder") |
| agy | Ready | not captured yet | none |

## Open items

- A real `StopFailure` payload at a limit. Record it at the first real limit (S5).
- The agy ready screen, and how an agy log file names its working directory (`workspaceDirs=[]` was empty in ACP mode).
- The effect of `autoContinueAtUsageLimit: false` from `--settings` at a real limit.
- Whether Codex and Claude trust a linked worktree when the main repository is trusted.

## Decision needed

Trust dialogs show for each new worktree path, for all three agents. tagteam can accept them for worktrees that it made from your repository (`auto_trust = true`), or stop and ask you each time (`NEEDS_USER`). The plan default is to stop and ask.

## C2 recording notes (Claude Code stream-json)

Recorded on 28 Nov 2026 with `ttfix record-claude` (Claude Code 2.1.332, model `haiku`). Fixtures: `tests/fixtures/claude/stream-tool-turn.*` and `tests/fixtures/claude/stream-permission-turn.*`.

- The `initialize` control request needs no prompt. Its answer has the account, the version, the commands and the model list.
- A `rate_limit_event` line comes during a turn: `rate_limit_info` with `status`, `resetsAt`, `rateLimitType` and `unifiedWindows` (for example `seven_day.utilization`). tagteam can show the pool state before a limit.
- A tool call that needs permission sends `control_request` with `request.subtype = "can_use_tool"`, `tool_name`, `input`, `tool_use_id`, `description`, `display_name` and `permission_suggestions`. The answer is `control_response` with `response.response = {"behavior": "allow", "updatedInput": ...}`.
- Read-only shell commands (for example `echo`) and the user allow rules need no permission. `--setting-sources local` skips the user settings for a recording.
- The turn ends with a `result` line: `subtype`, `is_error`, `result`, `stop_reason`, `num_turns`, `session_id`, `permission_denials`.
