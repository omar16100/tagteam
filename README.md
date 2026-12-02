# tagteam

tagteam is a coding agent CLI, like `claude` or `codex`, with one difference: when the active agent hits a usage limit, tagteam gives the task to the next agent in a ladder. The conversation continues in the same window. The next agent works in the same git worktree, with a handoff file that tells it what the previous agent did.

In tag-team wrestling, a tired partner tags in a fresh one. tagteam does the same for Claude Code, Codex CLI and Antigravity CLI, each with its own 5-hour and weekly limits.

> **Status: early development.** `tagteam -p` runs a task with Claude Code and Codex, and hands the task to the next rung at a usage limit. The chat UI and agy come next. See the [chat UI plan](docs/plans/2026-11-28-2344_tagteam-chat-ui.md).

## Try it

```sh
make
./build/release/tagteam -p -C ~/src/app "Add a test for the date parser"
```

tagteam makes the task worktree `../app.tagteam/<task>` on the branch `tagteam/<task>`, runs the first rung of the ladder there in headless mode, and prints the reply. Tool calls, approvals, limits and handoffs go to stderr. By default, `-p` allows file edits inside the task worktree and denies other tool calls (`--approve none|edits|all`).

At a usage limit, tagteam:

1. blocks the quota pool of that rung until its reset time (a model limit, such as a Fable limit, blocks only that model),
2. makes a checkpoint commit in the worktree,
3. writes `.tagteam/handoff/NN.md` (the task, the last status, the recent conversation and the changes),
4. starts the next free rung, which reads the handoff file and continues.

When all rungs are blocked, tagteam waits until the earliest reset. With `--no-wait`, it exits with code 3.

## Options and exit codes

```text
tagteam -p [options] <prompt>
```

| Option | Meaning |
|---|---|
| `-p`, `--print` | No UI. Print the reply and exit. The prompt can also come on standard input. |
| `-C`, `--cd <dir>` | A directory in the repository. The default is `.`. |
| `-n`, `--name <task>` | The task name. The default comes from the prompt. |
| `-l`, `--ladder <name>` | The ladder. The default is `task.ladder`. |
| `--class W\|C` | The data class of the task. The default is `task.data_class`. |
| `--approve none\|edits\|all` | The tool calls to allow. The default is `edits`. See [the security model](docs/security.md). |
| `--config <file>` | The config file. |
| `--no-wait` | When all rungs are blocked, exit with code 3. Do not wait. |

| Exit code | Meaning |
|---|---|
| 0 | The task is done. |
| 1 | Error. |
| 2 | Usage error. |
| 3 | A usage limit blocks all rungs, and `--no-wait` is set. |
| 4 | Login error. |

## Configuration

Without a config file, tagteam uses your normal `claude` command. To set profiles and ladders, write `~/.config/tagteam/config.toml`:

```toml
[task]
ladder = "main"
data_class = "C"          # W: work data, C: code only

[agents.claude-personal]
adapter = "claude"
bin = "claude"
env = { CLAUDE_CONFIG_DIR = "~/.claude-personal" }
pool = "anthropic-personal"
vendor = "anthropic"
data_class = "C"

[agents.codex]
adapter = "codex"         # runs "codex app-server"
bin = "codex"
pool = "openai"
vendor = "openai"
data_class = "C"

[ladders]
main = ["claude-personal:opus", "claude-personal:sonnet", "codex:default"]
```

See [the configuration reference](docs/configuration.md) for all keys.

## How it works (planned)

```text
$ tagteam "Add OAuth login"
┌ tagteam · oauth · rung 1/3 claude-work:opus ──────┐
│ you: Add OAuth login                              │
│ claude: I read the auth module first ...          │
│ ── Fable limit · resets 8am · handoff to codex ── │
│ codex: I continue from the handoff file ...       │
├───────────────────────────────────────────────────┤
│ ❯ type a message                                  │
└───────────────────────────────────────────────────┘
```

1. You write a ladder of rungs, for example `claude-work:opus`, then `codex:default`.
2. `tagteam "Add OAuth login"` makes a worktree and a branch, and starts the first rung in headless mode behind the tagteam chat UI.
3. tagteam reads the structured events of each agent protocol (Claude Code stream-json, Codex app-server, agy ACP).
4. At a limit, tagteam stops the agent, makes a checkpoint commit, writes a handoff file and starts the next rung. You stay in the same chat.
5. When all rungs are blocked, tagteam waits until the earliest reset, then continues.
6. `tagteam -p "<prompt>"` runs a task with no UI and prints the result.
7. You review the task branch and merge it yourself.

## Rules that tagteam keeps

- It uses only the login of each CLI. It reads no token files and sends no network requests to model vendors.
- It does not rotate between two accounts of the same vendor.
- It never sends a work task (data class `W`) to a code-only agent (data class `C`).
- It uses only the documented flags, hooks and local files of each CLI.

Read the terms of each subscription before you use automation with it.

## Build

Requirements: a C11 compiler, make, git, and the agent programs that you want to use (`claude`, `codex`). tmux is not needed. Tested on macOS with Apple clang. A Linux build is not tested yet.

```sh
make            # build/release/tagteam
make test       # unit tests
make asan       # unit tests with AddressSanitizer and UBSan
```

## Documents

- [Architecture](docs/architecture.md)
- [Configuration reference](docs/configuration.md)
- [Security model](docs/security.md)
- [Original spec (first name: baton)](docs/spec-v0.md)
- [Spec review](docs/review.md)
- [S0 spike results](docs/spikes.md)
- [Plans](docs/plans/index.md)

## License

MIT. See [LICENSE](LICENSE). The vendored libraries in `vendor/` (cJSON and tomlc17) are also MIT. See [vendor/README.md](vendor/README.md).
