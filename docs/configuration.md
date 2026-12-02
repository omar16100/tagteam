# Configuration

tagteam reads one TOML file. The default path is `$XDG_CONFIG_HOME/tagteam/config.toml`. If `XDG_CONFIG_HOME` is not set, the path is `~/.config/tagteam/config.toml`. Use `--config <file>` to read a different file.

If the default file does not exist, tagteam uses a built-in config. It has one agent, your normal `claude` command, in data class `W`.

tagteam checks the file when it starts. If a key is wrong, it prints one line for each problem and exits with code 1.

## Example

```toml
[task]
ladder = "main"
data_class = "C"

[agents.claude-personal]
adapter = "claude"
bin = "claude"
env = { CLAUDE_CONFIG_DIR = "~/.claude-personal" }
pool = "anthropic-personal"
vendor = "anthropic"
data_class = "C"

[agents.codex]
adapter = "codex"
bin = "codex"
pool = "openai"
vendor = "openai"
data_class = "C"

[ladders]
main = ["claude-personal:opus", "claude-personal:sonnet", "codex:default"]

[cooldown]
unknown = "1h"
transient = "5m"

[redact]
patterns = ["sk-[A-Za-z0-9]{20,}"]
```

## `[task]`

| Key | Default | Meaning |
|---|---|---|
| `ladder` | `"default"` | The ladder that a task uses. `-l` overrides it. |
| `data_class` | `"W"` | The data class of a task: `W` or `C`. `--class` overrides it. |
| `worktree_dir` | `"../{repo}.tagteam/{task}"` | The path of the task worktree. A relative path starts at the repository root. |
| `branch` | `"tagteam/{task}"` | The branch of the task worktree. |
| `max_handoffs` | `20` | The maximum number of failed runs for one task, from 1 to 1000. |
| `handoff_commit` | `true` | Read, but not used yet. tagteam always makes the checkpoint commit. |
| `auto_trust` | `false` | Read, but not used yet. |

Two names are valid in `worktree_dir` and `branch`: `{repo}` is the name of the repository directory, and `{task}` is the task name. Any other name in braces is an error.

## `[agents.<name>]`

An agent entry is one profile of one agent program. You can make several entries for one program, for example one for each login.

| Key | Required | Meaning |
|---|---|---|
| `adapter` | yes | `claude`, `codex` or `agy`. The `agy` adapter is not ready yet. |
| `bin` | yes | The command to start. A `~/` at the start of the value becomes your home directory. |
| `pool` | yes | The name of the quota pool. Entries with the same pool share one set of limits. |
| `vendor` | yes | The vendor name, for example `anthropic` or `openai`. |
| `data_class` | yes | `W` (work data allowed) or `C` (code only). |
| `env` | no | A table of environment variables for the agent process. |
| `args` | no | An array of extra arguments for the agent command. |

## `[ladders]`

A ladder is an array of rungs. Each rung is `"<agent>:<model>"`. The agent is the name of an `[agents.<name>]` entry. The model is passed to the agent. The model name `default` means that the agent chooses the model.

tagteam tries the rungs in order. A ladder is not valid if two rungs use the same vendor with different pools. This rule keeps one account for each vendor.

## `[cooldown]`

| Key | Default | Meaning |
|---|---|---|
| `unknown` | `"1h"` | How long a pool stays blocked when the limit text has no reset time. |
| `transient` | `"5m"` | How long tagteam waits before it tries a rung again after a temporary error. |

A duration is a number with a unit: `30s`, `60m`, `5h` or `7d`. You can add them, for example `1h30m`.

## `[redact]`

`patterns` is an array of POSIX extended regular expressions. tagteam replaces each match in the handoff file with `<redacted>`. Use `[[:digit:]]` and `[[:space:]]`. Do not use `\b`, `\d`, `\s`, `\w` or `(?i)`, because they are not portable. tagteam rejects them. The match is case sensitive. To match both cases, write the letters as `[Aa]`.

## `[tmux]`

Read, but not used. The chat UI will not need tmux.
