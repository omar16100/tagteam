#!/usr/bin/env python3
"""Copy real agent records into tests/fixtures/, with identifiers removed.

Run: uv run --no-project tools/extract_fixtures.py

The script reads Claude transcripts, Codex rollouts and agy transcripts and
logs on this machine. It writes one fixture file for each case. It replaces
IDs, home paths, email addresses and hosts, and it shortens long strings.
Read each output file before you commit it.
"""

import glob
import json
import os
import re
import sys
from pathlib import Path

HOME = os.path.expanduser("~")
OUT = Path(__file__).resolve().parent.parent / "tests" / "fixtures"
ID_KEYS = {
    "uuid", "parentUuid", "sessionId", "session_id", "requestId", "promptId",
    "messageId", "id", "turn_id", "root_turn_id", "conversation_id", "leafUuid",
}
MAX_STRING = 400
# Fields with work or account data get fixed, neutral values.
FIXED = {
    "cwd": "/home/user/src/app.tagteam/demo",
    "gitBranch": "tagteam/demo",
    "creator_user_id": "user-000000000000000000000000",
    "last_agent_message": "Done. The tests pass.",
}
FIXED_LIST = {"runtime_workspace_roots": ["/home/user/src/app.tagteam/demo"]}
# Time zone names show where the user lives. Asia/Shanghai has the same
# offset as the common UTC+8 zones, so the reset times stay correct.
TZ_NAMES = ("Asia/Singapore", "Asia/Kuala_Lumpur", "Asia/Manila", "Asia/Taipei", "Asia/Hong_Kong", "Australia/Perth")
KEEP_LONG = {"text", "message", "error", "content"}

_fake_ids: dict[str, str] = {}


def fake_id(value: str) -> str:
    if value not in _fake_ids:
        n = len(_fake_ids) + 1
        _fake_ids[value] = f"00000000-0000-4000-8000-{n:012d}"
    return _fake_ids[value]


def scrub_text(text: str) -> str:
    text = text.replace(HOME, "/home/user")
    text = re.sub(r"/Users/[A-Za-z0-9._-]+", "/home/user", text)
    text = re.sub(r"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}", "user@example.com", text)
    text = re.sub(r"\b[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\b", lambda m: fake_id(m.group(0)), text)
    text = re.sub(r"\[[0-9a-f:]{6,}\]:\d+", "[2001:db8::1]:443", text)
    text = re.sub(r"(sk-|ghp_|AIza|eyJ)[A-Za-z0-9._-]{10,}", "<redacted>", text)
    for name in TZ_NAMES:
        text = text.replace(name, "Asia/Shanghai")
    return text


def scrub(value, key=None):
    if key in FIXED and isinstance(value, str):
        return FIXED[key]
    if key in FIXED_LIST and isinstance(value, list):
        return FIXED_LIST[key]
    if isinstance(value, dict):
        return {k: scrub(v, k) for k, v in value.items()}
    if isinstance(value, list):
        return [scrub(v, key) for v in value]
    if isinstance(value, str):
        if key in ID_KEYS:
            return fake_id(value)
        value = scrub_text(value)
        limit = MAX_STRING * 4 if key in KEEP_LONG else MAX_STRING
        if len(value) > limit:
            value = value[:limit] + "...[cut]"
        return value
    return value


def write(rel: str, lines: list[str]) -> None:
    path = OUT / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("".join(line if line.endswith("\n") else line + "\n" for line in lines))
    print(f"wrote {path.relative_to(OUT.parent.parent)} ({len(lines)} line(s))")


def jline(obj) -> str:
    return json.dumps(scrub(obj), ensure_ascii=False)


def first(paths, predicate, limit=1):
    found = []
    for path in paths:
        try:
            with open(path, errors="replace") as handle:
                for raw in handle:
                    if predicate(raw):
                        found.append((path, raw))
                        if len(found) >= limit:
                            return found
                        break
        except OSError:
            continue
    return found


def by_mtime(pattern: str, recursive=False) -> list[str]:
    files = {os.path.realpath(f) for f in glob.glob(pattern, recursive=recursive)}
    return sorted(files, key=os.path.getmtime, reverse=True)


def claude() -> None:
    files = []
    for d in glob.glob(f"{HOME}/.claude*/projects"):
        files += glob.glob(f"{d}/*/*.jsonl")
    files = sorted({os.path.realpath(f) for f in files}, key=os.path.getmtime, reverse=True)
    wanted = {
        "claude/transcript-fable-limit-time.jsonl": lambda d, t: "Fable limit" in t and " at " not in t.split("resets", 1)[-1],
        "claude/transcript-fable-limit-date.jsonl": lambda d, t: "Fable limit" in t and " at " in t.split("resets", 1)[-1],
        "claude/transcript-weekly-limit.jsonl": lambda d, t: "weekly limit" in t,
    }
    done = set()
    for path in files:
        if len(done) == len(wanted):
            break
        with open(path, errors="replace") as handle:
            for raw in handle:
                if '"isApiErrorMessage":true' not in raw or "rate_limit" not in raw:
                    continue
                d = json.loads(raw)
                content = (d.get("message") or {}).get("content")
                text = content[0].get("text", "") if isinstance(content, list) and content else ""
                for rel, test in wanted.items():
                    if rel not in done and test(d, text):
                        write(rel, [jline(d)])
                        done.add(rel)
    # A normal assistant text line (negative case).
    hit = first(files, lambda r: '"type":"assistant"' in r and '"isApiErrorMessage"' not in r and '"type":"text"' in r)
    if hit:
        d = json.loads(hit[0][1])
        d["message"]["content"] = [{"type": "text", "text": "I read the files first. Then I run the tests."}]
        write("claude/transcript-normal-assistant.jsonl", [jline(d)])


def codex() -> None:
    files = by_mtime(f"{HOME}/.codex/sessions/**/*.jsonl", recursive=True)
    for path in files:
        limit_line = None
        with open(path, errors="replace") as handle:
            lines = handle.readlines()
        for raw in lines:
            if "usage_limit_exceeded" in raw and '"task_complete"' in raw:
                limit_line = raw
                break
        if limit_line:
            meta = json.loads(lines[0])
            write("codex/rollout-session-meta.jsonl", [jline(meta)])
            write("codex/rollout-usage-limit.jsonl", [jline(json.loads(limit_line))])
            break
    for path in files:
        with open(path, errors="replace") as handle:
            for raw in handle:
                if '"task_complete"' in raw and '"error"' not in raw:
                    write("codex/rollout-task-complete-ok.jsonl", [jline(json.loads(raw))])
                    return


def agy() -> None:
    # Extra agy HOME directories (one for each profile), separated by ":".
    extra = [h for h in os.environ.get("TAGTEAM_FIXTURE_AGY_HOMES", "").split(":") if h]
    bases = [f"{HOME}/.gemini/antigravity-cli"] + [f"{h}/.gemini/antigravity-cli" for h in extra]
    transcripts = []
    for base in bases:
        transcripts += by_mtime(f"{base}/brain/*/.system_generated/logs/transcript.jsonl")
    cases = {
        "agy/transcript-capacity-transient.jsonl": lambda d: d.get("source") == "SYSTEM" and "temporarily at capacity" in str(d.get("error", "")),
        "agy/transcript-model-exhausted.jsonl": lambda d: d.get("source") == "SYSTEM" and "exhausted your capacity on this model" in str(d.get("error", "")),
        "agy/transcript-tool-output-quota.jsonl": lambda d: d.get("source") == "MODEL" and "Command output" in str(d.get("content", "")) and "quota reached" in str(d.get("content", "")),
        "agy/transcript-user-input.jsonl": lambda d: d.get("source") == "USER_EXPLICIT" and d.get("type") == "USER_INPUT",
    }
    done = set()
    for path in transcripts:
        if len(done) == len(cases):
            break
        with open(path, errors="replace") as handle:
            for raw in handle:
                try:
                    d = json.loads(raw)
                except json.JSONDecodeError:
                    continue
                for rel, test in cases.items():
                    if rel not in done and test(d):
                        if rel.endswith("tool-output-quota.jsonl"):
                            # Keep only the command header and the quota lines.
                            content = d["content"]
                            start = content.find("Command exited")
                            keep = []
                            for line in content[start:].splitlines():
                                keep.append(line)
                                if line.startswith("AGY_ERROR"):
                                    break
                            d["content"] = "\n".join(keep)
                        write(rel, [jline(d)])
                        done.add(rel)
    logs = []
    for base in bases:
        logs += by_mtime(f"{base}/log/*.log")
    for path in logs:
        with open(path, errors="replace") as handle:
            hits = [scrub_text(r.rstrip("\n")) for r in handle if "errorreport.go" in r and "Individual quota reached" in r]
        if hits:
            write("agy/log-individual-quota.log", hits[:2])
            break


def main() -> int:
    claude()
    codex()
    agy()
    return 0


if __name__ == "__main__":
    sys.exit(main())
