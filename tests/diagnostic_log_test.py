#!/usr/bin/env python3
"""Tests, headless, a chat's diagnostic log (the More menu's switch;
src/diagnosticlog.*), with the mock agent.

    python3 tests/diagnostic_log_test.py

Two windows, one after the other, on the same settings:
- the first switches the log on, runs a turn with a read, an edit asked
  for permission and a command, then one calling two of the app's tools
  and writing a file too long to keep whole, switches it off, sends one more
  message, and switches it on again before quitting. The log has every
  ACP message both ways, the app's own tool calls timed, its notes and the
  long string cut; the summary counts the turns, tools, commands and the
  permission; the agent's messages say when it went on and off, and
  app_status says it's on; the tab is saved with it on.
- the second, a restart: the tab comes back with its log on, in a new
  file, and the agent is told again.
"""

import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property int turnsDone: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function send(text) { s(0).sendPrompt(text, []); }
    function watch() {
        s(0).turnFinished.connect(() => root.turnsDone++);
        s(0).permissionRequested.connect(key => s(0).respondPermission(key, "allow"));
    }
    function dump() {
        console.log("TRANSCRIPT " + JSON.stringify(s(0).chat.transcript()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
        console.log("STATE " + JSON.stringify({ on: s(0).diagnosticLog, path: s(0).diagnosticLogPath }));
    }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = @STEPS@;
    }
    Timer {
        interval: 100; repeat: true; running: root.win !== null
        onTriggered: {
            const step = root.steps[root.stepIndex];
            if (step && (!step.until || step.until())) {
                root.stepIndex++;
                if (step.then) step.then();
            }
        }
    }
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); dump(); Qt.quit(); } }
}
"""

LONG = "x" * 20000
# A command as an agent writes them: its programs are grep, cut, python3, tail
# and git; not cd, nor the script's lines, the quoted pipe or the line
# continued.
COMMAND = r"""cd ~/x && n=$(grep -n 'a\|b' f | cut -d: -f1); python3 - <<'END' 2>&1 | tail -3
import json
for x in y: print(x)
END
git status \
  --short"""

STEPS = {
    "first": """[
        { until: () => ready(0), then: () => {
            watch();
            s(0).diagnosticLog = true;
            console.log("FIRSTPATH " + s(0).diagnosticLogPath);
            send("hello");
        } },
        { until: () => root.turnsDone === 1, then: () => send('tool app_status {}\\ntool read_log {"lines": 2}\\nfswrite big.txt """ + LONG + """') },
        { until: () => root.turnsDone === 2, then: () => { s(0).diagnosticLog = false; send("say bye"); } },
        { until: () => root.turnsDone === 3, then: () => { s(0).diagnosticLog = true; } },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
    "restart": """[
        { until: () => ready(0), then: () => { watch(); send("say hi again"); } },
        { until: () => root.turnsDone === 1, then: () => send(""" + json.dumps("bash " + COMMAND) + """) },
        { until: () => root.turnsDone === 2, then: () => { dump(); Qt.quit(); } },
    ]""",
}


def run(work, config, name):
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    harness = os.path.join(work, f"harness-{name}.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", STEPS[name]))
    log = os.path.join(work, f"window-{name}.log")
    with open(log, "w") as out:
        code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                               "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                               "--qml", harness], env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
    text = open(log, errors="replace").read()
    errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
              and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
    check(not errors, f"{name}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{name}: the window ended normally", code)
    return {
        "transcript": json.loads(re.search(r"TRANSCRIPT (.*)", text).group(1)),
        "applog": json.loads(re.search(r"APPLOG (.*)", text).group(1)),
        "state": json.loads(re.search(r"STATE (.*)", text).group(1)),
        "first_path": (re.search(r"FIRSTPATH (.*)", text) or [None, None])[1],
    }


def entries(path):
    with open(path) as f:
        return [json.loads(line) for line in f]


def prompts(log):
    """The text of each session/prompt the app sent, in order."""
    out = []
    for e in log:
        msg = e.get("msg") or {}
        if e["type"] == "acp-out" and msg.get("method") == "session/prompt":
            out.append(" ".join(b.get("text", "") for b in msg["params"]["prompt"] if b.get("type") == "text"))
    return out


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-diaglog-")
    try:
        folder = os.path.join(work, "alpha")
        os.makedirs(folder)
        with open(os.path.join(folder, "README.md"), "w") as f:
            f.write("# Alpha\n\nA project.\n")
        config = os.path.join(work, "preview.conf")
        with open(config, "w") as f:
            f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                    f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
        logs_dir = os.path.join(work, "data", "plasmallm", "diagnostics", "alpha")

        first = run(work, config, "first")
        logs = sorted(glob.glob(os.path.join(logs_dir, "*.jsonl")))
        check(len(logs) == 2 and first["first_path"] == logs[0], "first: two logs, one each time it was switched on",
              (logs, first["first_path"]))
        check(all(os.path.exists(p[:-len(".jsonl")] + ".md") for p in logs), "first: each with its summary next to it")
        log = entries(logs[0])
        check(all("t" in e and "type" in e for e in log), "first: every line is JSON with its time and type")
        types = {e["type"] for e in log}
        check({"start", "acp-out", "acp-in", "app", "tool-call", "tool-answer", "end"} <= types,
              "first: ACP both ways, the app's notes and tool calls, a start and an end", sorted(types))
        said = prompts(log)
        check(len(said) == 2 and "switched on this chat's diagnostic log" in said[0] and logs[0].split("/")[-1] in said[0],
              "first: the agent's first message says the log is on, and where", said[:1])
        check("switched on" not in said[1], "first: and only that once", said[1][:200])
        answers = {e["tool"]: e for e in log if e["type"] == "tool-answer"}
        check(set(answers) == {"app_status", "read_log"} and all(a["ms"] >= 0 and not a["error"] for a in answers.values()),
              "first: the app's two tool calls answered, timed", {k: (v["ms"], v["error"]) for k, v in answers.items()})
        check("This chat's diagnostic log is on" in answers["app_status"]["text"], "first: app_status says the log is on",
              answers["app_status"]["text"][-200:])
        write = [e for e in log if e["type"] == "acp-in" and (e.get("msg") or {}).get("method") == "fs/write_text_file"]
        content = write[0]["msg"]["params"]["content"] if write else ""
        check(len(content) < 5000 and "[cut: 20001 characters in all]" in content, "first: a string too long to keep is cut, saying how long",
              content[-60:])
        check(not any("say bye" in p for p in said), "first: nothing after it was switched off", said)
        summary = open(logs[0][:-len(".jsonl")] + ".md").read()
        for want, what in [("# Diagnostic log: alpha", "its project"),
                           ("Plasma LLM (%s, build " % re.search(r'#define PLASMALLM_VERSION "([^"]*)"', open(os.path.join(
                               ROOT, "build", "generated", "plasmallm-build.h")).read()).group(1), "the build that wrote it"),
                           ("2 turns, started by: person 2", "the turns"),
                           ("| read | 1 | 0 |", "the agent's read"),
                           ("| edit | 1 | 0 |", "its edit"),
                           ("| execute | 1 | 0 |", "its command"),
                           ("| app_status | 1 | 0 |", "the app's tools"),
                           ("1 command line. By program (each part of a line, cd left out): python3 1.", "the commands run"),
                           ("1 answered: allow 1", "the permission"),
                           ("Context: 42,000 of 200,000 tokens", "the context"),
                           ("The chat's cost: 0.12 USD in all, 0.00 USD more than when the log first heard it (after its first turn).", "the cost"),
                           (", ended.", "that it ended")]:
            check(want in summary, f"first: the summary has {what}", want)
        check(any("switched off this chat's diagnostic log" in line for line in first["applog"].splitlines() if "session/prompt" in line),
              "first: the next message after it was switched off says so")
        check("Diagnostic log on:" in first["transcript"] and "Diagnostic log off." in first["transcript"],
              "first: the chat shows when it went on and off")
        check(first["state"]["on"] is True and first["state"]["path"] == logs[1], "first: on again at the end, in the second file",
              first["state"])
        saved = open(config).read()
        check('\\"diagnosticLog\\":true' in saved, "first: the tab is saved with its log on")

        second = run(work, config, "restart")
        logs = sorted(glob.glob(os.path.join(logs_dir, "*.jsonl")))
        check(len(logs) == 3 and second["state"]["path"] == logs[2], "restart: the tab comes back with its log on, in a new file",
              (len(logs), second["state"]))
        said = prompts(entries(logs[2]))
        check(len(said) == 2 and "switched on this chat's diagnostic log" in said[0] and "switched on" not in said[1],
              "restart: and the agent is told again, once", said)
        summary = open(logs[2][:-len(".jsonl")] + ".md").read()
        commands = re.search(r"## Commands run\n\n(.*)", summary).group(1)
        check(commands.startswith("1 command line.") and all(f" {p} 1" in commands for p in ("grep", "cut", "python3", "tail", "git"))
              and not re.search(r" (cd|import|for|status|--short|b'?) \d", commands),
              "restart: a command sent as Claude's adapter does is counted once, by the programs it runs", commands)
    except (AssertionError, subprocess.TimeoutExpired, AttributeError, KeyError, IndexError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {work})")
        sys.exit(1)
    shutil.rmtree(work, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
