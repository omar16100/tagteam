# tagteam

tagteam runs coding agents in tmux. When the active agent hits a usage limit, tagteam gives the task to the next agent in a ladder. The next agent continues in the same git worktree, with a handoff file that tells it what the previous agent did.

In tag-team wrestling, a tired partner tags in a fresh one. tagteam does the same for Claude Code, Codex CLI and Antigravity CLI, each with its own 5-hour and weekly limits.

> **Status: early development.** tagteam does not run tasks yet. The current work is the thin slice in the [build plan](docs/plans/2026-11-28-2300_tagteam-thin-slice.md): one task moves from Claude Code to Codex at a real limit signal.

## How it works (planned)

1. You write a ladder of rungs, for example `claude-work:opus`, then `codex:default`.
2. `tagteam new "Add OAuth login" --name oauth` makes a worktree and a branch, and starts the first rung in a tmux session.
3. tagteam reads the agent hooks, transcripts and rollout files. It does not read the screen to decide on a limit.
4. At a limit, tagteam stops the run, makes a checkpoint commit, writes a handoff file and starts the next rung.
5. When all rungs are blocked, tagteam waits until the earliest reset, then continues.
6. You review the task branch and merge it yourself.

## Rules that tagteam keeps

- It uses only the login of each CLI. It reads no token files and sends no network requests to model vendors.
- It does not rotate between two accounts of the same vendor.
- It never sends a work task (data class `W`) to a code-only agent (data class `C`).
- It uses only the documented flags, hooks and local files of each CLI.

Read the terms of each subscription before you use automation with it.

## Build

Requirements: a C11 compiler, make, tmux 3.2 or later, git. Tested on macOS with Apple clang.

```sh
make            # build/release/tagteam
make test       # unit tests
make asan       # unit tests with AddressSanitizer and UBSan
```

## Documents

- [Original spec (first name: baton)](docs/spec-v0.md)
- [Spec review](docs/review.md)
- [S0 spike results](docs/spikes.md)
- [Plans](docs/plans/index.md)

## License

MIT. See [LICENSE](LICENSE). The vendored libraries in `vendor/` (cJSON and tomlc17) are also MIT. See [vendor/README.md](vendor/README.md).
