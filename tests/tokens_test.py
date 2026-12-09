#!/usr/bin/env python3
"""Tests, headless, the token log (TASKLIST item 65, src/tokenlog.cpp): each
turn's real counts and tools' results in <data>/plasmallm/tokens/<day>.jsonl,
and what context_check makes of them, with the mock agent's "tokens" turns
and a stand-in for RTK (tests/fake_rtk.py).

    python3 tests/tokens_test.py

One window, compacting at 250k tokens (the default):
- two turns with a Read (its result as rawOutput and as content: counted
  once), a subagent's search (kept apart), a command's output (terminal output, all then a delta) and a
  screenshot (1500x1000: 2000 tokens), each with the agent's real counts by
  model and its running cost;
- compact_after_turn, then the app's /compact turn (a line marked as one,
  with the command's name);
- one more such turn, and context_check: the chat's measured counts and cost,
  what tools added since the compaction by tool, and RTK's day in the project.

Then a second window reopens the chat, as after a restart, with the agent's
running total brought back ($0.40): the first turn has only that total, not a
cost of its own, the next its own again, and context_check says so. Both
windows switch off the adapter's own idle compaction (the app has its own).
"""

import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
import usage_test as ut  # noqa: E402

ROOT = pt.ROOT
check = pt.check

PROMPTS = [
    "tokens 4000 2000 1 0.10",        # 0
    "tokens 8000 0 0 0.25 1200",      # 1: also reports thoughtTokens
    'tool compact_after_turn {}',     # 2: then the app's /compact turn
    "tokens 1000 400 1 0.05",         # 3
    'tool context_check {}',          # 4
]


REOPENED = [
    "tokens 1000 0 0 0.05",           # 0: only the chat's total, $0.45
    "tokens 1000 0 0 0.05",           # 1: its own $0.05
    'tool context_check {}',          # 2
]


def start(work=None, chat="", prompts=PROMPTS, app_turns_before=(3,), cost_start=0.0):
    if work is None:
        work = tempfile.mkdtemp(prefix="plasmallm-tokens-")
        os.makedirs(os.path.join(work, "alpha"))
        with open(os.path.join(work, "alpha", "README.md"), "w") as f:
            f.write("A project.\n")
    folder = os.path.join(work, "alpha")
    config = os.path.join(work, "preview.conf")
    tab = {"folder": folder, "chatId": chat} if chat else {"folder": folder}
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([tab]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work, MOCK_COMPACT="claude",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               PLASMALLM_RTK_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_rtk.py')}",
               FAKE_RTK_LOG=os.path.join(work, "rtk.log"), MOCK_TOKENS_COST_START=str(cost_start),
               MOCK_SESSION_META_LOG=os.path.join(work, "session-meta.log"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(ut.HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", ut.steps(prompts, app_turns_before=app_turns_before))
                .replace("@FOLDED@", "[]"))
    out = open(os.path.join(work, "window.log"), "w")
    proc = subprocess.Popen(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                             "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                            env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return {"name": "tokens", "work": work, "folder": folder, "proc": proc, "out": out}


def check_run(run, r):
    day = os.path.join(run["work"], "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    check(os.path.exists(day), "a day's file in <data>/plasmallm/tokens", day)
    lines = [json.loads(line) for line in open(day)]
    check(len(lines) == 6, "a line for each turn, the app's /compact too", len(lines))
    check(len(lines) == 6 and lines[5].get("tools", {}).get("mcp__plasmallm__context_check", {}).get("chars", 0) > 500,
          "context_check's own answer, measured as its result", lines[5:])
    first = lines[0]
    check(first.get("project") == run["folder"] and first.get("agent") == "claude-acp" and len(first.get("chat", "")) > 0
          and first.get("by") == "person" and first.get("stop") == "end_turn" and isinstance(first.get("ms"), int),
          "a line names its project, chat, agent, who started the turn and how it ended", {k: first.get(k) for k in
                                                                                         ("project", "agent", "by", "stop", "ms")})
    check((first.get("input"), first.get("output"), first.get("cacheRead"), first.get("cacheWrite")) == (10, 500, 20000, 3000)
          and "thought" not in first,
          "the turn's real counts, as the agent gave them", first)
    check(lines[1].get("thought") == 1200 and lines[1].get("output") == 500,
          "thoughtTokens logged as its own thought field, not folded into output", lines[1])
    check(first.get("models") == {"claude-opus-5-5": {"input": 10, "output": 500, "cacheRead": 20000, "cacheWrite": 3000},
                                  "claude-haiku-4-5": {"input": 40, "output": 8, "cacheRead": 0, "cacheWrite": 0}},
          "and by model", first.get("models"))
    check(first.get("cost") == 0.1 and lines[1].get("cost") == 0.25, "each turn's cost, from the agent's running total",
          [line.get("cost") for line in lines])
    check(first.get("context") == 50000, "the context as the turn ended", first.get("context"))
    check(first.get("tools") == {"Read": {"calls": 1, "chars": 4000}, "Bash": {"calls": 1, "chars": 2000},
                                 "mcp__plasmallm__screenshot": {"calls": 1, "chars": 0, "images": 1, "imageTokens": 2000}},
          "tools by size: the Read's result once, the command's whole output, the picture by its pixels", first.get("tools"))
    check(first.get("subagentTools") == {"Grep": {"calls": 1, "chars": 300}},
          "a subagent's tools apart: in its own context, not the chat's", first.get("subagentTools"))
    compacted = [line for line in lines if "compaction" in line]
    check(len(compacted) == 1 and compacted[0].get("by") == "compaction" and compacted[0].get("command") == "/compact"
          and compacted[0]["compaction"] == {"by": "app", "before": 50000, "after": 15000, "ms": 76400},
          "the app's /compact turn: marked as the command, with the compaction's facts", compacted)
    check(compacted and compacted[0].get("cost") == 0 and lines[4].get("costIncludesCompaction") is True
          and sum("costIncludesCompaction" in line for line in lines) == 1,
          "the /compact's cost, reported with the next turn: that turn's line says so", [line.get("cost") for line in lines])
    check(not any("command" in line for line in lines if line is not compacted[0]),
          "other turns: no command", [line.get("command") for line in lines])
    check(lines[2].get("by") == "person" and "Bash" not in json.dumps(lines[2].get("tools", {})),
          "compact_after_turn's turn: its own tool only", lines[2].get("tools"))

    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\Z)", r["transcript"], re.S)
    context = next((s for n, s in said if n == "context_check"), "")
    check(context.startswith("This chat's context is at about 50k tokens"), "context_check: how full first", context[:200])
    check("Measured in this chat (3 turns, the agent's own counts; this turn's come when it ends): 60k tokens read from the "
          "prompt cache, 9k written to it, 30 sent new, 3k written by the model; $0.40 at API prices." in context,
          "context_check: the chat's measured counts and cost, added up (including thought tokens)", context)
    check("What tools' results added since the last compaction: about 2k tokens (estimated from their size, about 4 "
          "characters a token):\n- screenshot (plasmallm): 85%, about 2k (1 call, 1 picture)\n- Read: 11%, about 250 (1 call)\n"
          "- Bash: 4%, about 100 (1 call)" in context,
          "context_check: tools since the compaction only, biggest first", context)
    check("RTK, in this project today (every chat in it, by RTK's own count): command output of about 58k tokens reached the "
          "agents as 40k, 18k (31%) kept out." in context, "context_check: RTK's day in this project", context)
    calls = [json.loads(line) for line in open(os.path.join(run["work"], "rtk.log"))]
    check(len(calls) == 1 and calls[0] == {"args": ["gain", "-p", "--daily", "--format", "json"], "cwd": run["folder"]},
          "RTK asked once, about the project's folder", calls)


def check_reopened(run, r, chat):
    day = os.path.join(run["work"], "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    lines = [json.loads(line) for line in open(day)][6:]
    check(len(lines) == 3 and all(line.get("chat") == chat for line in lines), "reopened: a line for each turn, in the same chat",
          [line.get("chat") for line in lines])
    check(len(lines) == 3 and "cost" not in lines[0] and lines[0].get("costTotal") == 0.45,
          "reopened: the first turn has only the chat's total, not a cost of its own", lines[:1])
    check(len(lines) == 3 and lines[1].get("cost") == 0.05 and "costTotal" not in lines[1], "reopened: the next turn its own again",
          lines[1:2])
    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\Z)", r["transcript"], re.S)
    context = [s for n, s in said if n == "context_check"][-1:] or [""]
    check("; $0.45 at API prices, not counting 1 turn just after the chat was reopened (the agent gives only the chat's "
          "total then)." in context[0], "reopened: context_check leaves that turn's cost out, and says so", context[0])


def main():
    run = start()
    try:
        r = ut.finish(run)
        check_run(run, r)
        day = os.path.join(run["work"], "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
        chat = json.loads(open(day).readline())["chat"]
        run = start(run["work"], chat, REOPENED, (), cost_start=0.40)
        r = ut.finish(run)
        check_reopened(run, r, chat)
        # Claude's adapter compacts an idle chat by itself (0.115); the app has
        # its own, so it switches the adapter's off, starting and reopening.
        metas = [json.loads(line) for line in open(os.path.join(run["work"], "session-meta.log"))]
        off = {"claudeCode": {"options": {"settings": {"idleCompaction": False}}}}
        check([m["method"] for m in metas] == ["session/new", "session/load"] and all(m["_meta"] == off for m in metas),
              "the adapter's own idle compaction switched off, for a new chat and a reopened one", metas)
    except (AssertionError, AttributeError, KeyError, ValueError, OSError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {run['work']})")
        sys.exit(1)
    shutil.rmtree(run["work"], ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
