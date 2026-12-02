# Security model

This document describes what tagteam allows an agent to do, and what tagteam does with your data. It describes the code in this repository. It does not describe the agent programs themselves.

## Approval policy

In `-p` mode, the agent sends a request to tagteam before it uses a tool. tagteam answers each request. Use `--approve` to select the policy.

| Policy | Edit tools | Other tools, such as shell commands |
|---|---|---|
| `none` | denied | denied |
| `edits` (default) | allowed inside the task worktree | denied |
| `all` | allowed | allowed |

The edit tools are `Write`, `Edit`, `MultiEdit` and `NotebookEdit` (Claude Code) and `fileChange` (Codex).

`--approve all` gives the agent your user rights, also for shell commands. tagteam prints a warning at the start of the task.

## Path check for edits

Under `--approve edits`, tagteam allows an edit only if every file of the change is inside the task worktree. The check is in `src/pathcheck.c`. It denies a path in these cases:

1. The path is empty, or the worktree path does not exist.
2. The path has a `..` part.
3. The path has a `.git` part. The check ignores the case of the letters, because macOS file systems usually ignore it.
4. The real path is outside the worktree. tagteam resolves the symbolic links of the deepest part that exists. A symbolic link that points outside the worktree is denied.
5. The path is a symbolic link that does not point to a file (a dangling link).

If an edit request has no path, tagteam denies it.

## Write grants

Codex can ask for a write grant (`grantRoot`) with a file change. If tagteam accepts it, Codex can write below that folder for the rest of the session without more requests. A later write would then skip the path check.

Under `--approve edits`, tagteam denies each file change that asks for a write grant. The message in the log is `[approval] fileChange: denied (asks for a write grant for the session)`.

tagteam answers a Codex request only with `accept` or `decline`. It never answers `acceptForSession`. Each change gets its own check.

## Data classes

Each agent entry has a data class: `W` (work data allowed) or `C` (code only). Each task has a data class too.

- A `W` task runs only on rungs with class `W`.
- A `C` task can run on rungs with class `W` or `C`.
- If no rung of the ladder allows the class of the task, tagteam exits with code 1 before it makes the worktree.

The scheduler skips a rung that the class does not allow. A work task never goes to a code-only agent.

## Logins and tokens

- tagteam uses the login of each agent program. It does not read token files.
- tagteam does not send network requests to model vendors. Only the agent programs do that.
- The config allows one account for each vendor in a ladder. Two pools of one vendor in one ladder are an error.

## The handoff file

The handoff file is in `.tagteam/handoff/NN.md` in the task worktree. tagteam writes the file with mode `0600` in a directory with mode `0700`. It adds the directory to the git exclude file of the worktree, so the file is not committed.

- The file has the task text, the last status of the previous agent, the recent conversation and the git changes.
- tagteam replaces each match of the `[redact]` patterns with `<redacted>`. Only the handoff file is redacted. The checkpoint commit and the conversation log are not.
- The file tells the next agent that the conversation text is a record and not an instruction. This reduces the risk that text from a tool result changes the task. It does not remove the risk.

## The checkpoint commit

Before a handoff, tagteam makes a commit of the changes in the task worktree.

- The commit uses `--no-verify` (no pre-commit and no commit-msg hook) and `commit.gpgsign=false`, so it cannot wait for a passphrase. Other git hooks, such as post-commit, still run. If git has no user identity, tagteam uses the name `tagteam`.
- tagteam does not make the commit if an `index.lock` exists, a rebase or merge is in progress, or the branch changed. The handoff file says that the commit did not happen and why.
- Files larger than 5 MiB are not committed. The handoff file lists them.
- The commit is on the task branch. tagteam never pushes it and never merges it.

## Agent processes

tagteam starts each agent with `posix_spawn`.

- The agent has its own process group. When tagteam stops the agent, it ends the whole group, so child processes also end.
- The agent starts with default signal handlers, an empty signal mask and no inherited file descriptors.
- The agent gets the whole environment of tagteam. A key in the `env` table of the agent entry replaces or adds a variable. tagteam also sets `TAGTEAM_RUN_ID`. A secret in the environment of tagteam is therefore visible to the agent.
- Each line from the agent has a size limit. tagteam drops the rest of a line that is too long.
- The project code uses no `strcpy` and no `sprintf`. The build uses strict warnings as errors and `_FORTIFY_SOURCE`. `make asan` runs the tests with AddressSanitizer and UBSan.

## Limits of this model

- tagteam checks the requests that an agent sends to it. It does not sandbox the agent program. A tool call that the agent runs without a request is not checked.
- The path check reads the file system at the time of the request. A change to a link between the check and the write is not detected.
- `--approve all` has no check.
- A real usage limit from Claude Code or Codex is not yet verified. The tests use the real message shapes on fake agents.
