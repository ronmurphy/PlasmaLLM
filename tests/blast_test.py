#!/usr/bin/env python3
"""Tests, headless, blast_radius in the app (docs/blast-radius.md, slice 3):
the check when a turn ends, what the chat shows (a line, or the card), what
the agent hears and its guard, the setting, the card's "Not a problem", and
the agent's blast_radius tool. With the mock agent, which changes files as a
command would ("touch").

    python3 tests/blast_test.py

Three windows, side by side, on a small Python project kept in git:
- agent (the default setting): a turn that changes no code shows nothing;
  one that changes code without breaking anything shows "No issues found
  for blast radius"; one that renames a function still called elsewhere
  shows the card and brings the agent a message from Plasma LLM listing it.
  The tool answers since the turn, the chat and a git commit, and refuses a
  bad commit name. Fixed and broken the same way again, the card shows the
  finding but the agent isn't told a second time. Marked "Not a problem",
  it's marked on both cards and kept for the project; broken again, only
  "No issues found…, leaving out 1…" is shown, and the tool leaves it out.
- me: the same break is only shown on the card, and the agent hears
  nothing; "Not a problem" and then Undo leave nothing kept.
- off: nothing is shown at all.
- docs (the default setting): the project's README names the function the
  turn renames: the card lists the README after the code's finding, and the
  agent's message asks it to update the doc (the other windows' messages
  don't).
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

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
    property real waitUntil: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function text() { return s(0).chat.transcript(); }
    // Each of the mock agent's tool turns ends with "Done.", and its answer
    // to a message from Plasma LLM is "Noted, saving my work.".
    function turns() { return (text().match(/Done\./g) || []).length; }
    function told() { return (text().match(/Noted, saving my work\./g) || []).length; }
    function notices() { return (text().match(/^> (info|warning|blast \(\w+\)): .*blast radius/gm) || []).length; }
    // The cards' findings, as the chat model has them.
    function cards() {
        const chat = s(0).chat, out = [];
        for (let i = 0; i < chat.count; ++i) {
            if (chat.data(chat.index(i, 0), ChatModel.KindRole) === "blast") {
                out.push(chat.data(chat.index(i, 0), ChatModel.ContentRole));
            }
        }
        return out;
    }
    // The card's "Not a problem" (or Undo) on the first card's first finding.
    function notAProblem(on) {
        s(0).blastNotAProblem(cards()[0][0].key, on);
        console.log("MARKED " + JSON.stringify(cards().map(c => c.map(f => f.notAProblem))));
    }
    function send(t) { s(0).sendPrompt(t, []); }
    function dump() {
        console.log("TRANSCRIPT " + JSON.stringify(text()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
    }
    // Waits a little after a turn, so a check that would show something has.
    function settle(ms) { root.waitUntil = Date.now() + ms; }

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
            if (step && Date.now() >= root.waitUntil && (!step.until || step.until())) {
                root.stepIndex++;
                if (step.then) step.then();
            }
        }
    }
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); dump(); Qt.quit(); } }
}
"""

# The mock writes each "touch" straight to the disk, as a command would. The
# pause first lets the app read the map the turn starts with.
RENAME = "wait 0.3\\ntouch lib.py def reload(path):\\\\n    return path"
FIX = "wait 0.3\\ntouch lib.py def load(path):\\\\n    return path"

STEPS = {
    "agent": """[
        { until: () => ready(0), then: () => send('wait 0.3\\ntouch notes.txt hello') },
        { until: () => ready(0) && turns() === 1, then: () => settle(1500) },
        { then: () => { console.log("AFTER_NOTES " + notices()); send('wait 0.3\\ntouch other.py x = 1') } },
        { until: () => ready(0) && turns() === 2 && notices() === 1, then: () => send('""" + RENAME + """') },
        // The agent hears it as a message of its own, and answers.
        { until: () => ready(0) && turns() === 3 && told() === 1, then: () => send('tool blast_radius {}') },
        { until: () => ready(0) && turns() === 4, then: () => send([
            'tool blast_radius {"since": "chat"}',
            'tool blast_radius {"since": "HEAD"}',
            'tool blast_radius {"since": "--output=x"}',
        ].join("\\n")) },
        { until: () => ready(0) && turns() === 5, then: () => send('""" + FIX + """') },
        { until: () => ready(0) && turns() === 6 && notices() === 3, then: () => send('""" + RENAME + """') },
        { until: () => ready(0) && turns() === 7 && notices() === 4, then: () => settle(1000) },
        { then: () => { notAProblem(true); send('""" + FIX + """') } },
        { until: () => ready(0) && turns() === 8 && notices() === 5, then: () => send('""" + RENAME + """') },
        { until: () => ready(0) && turns() === 9 && notices() === 6, then: () => send('tool blast_radius {"since": "HEAD"}') },
        { until: () => ready(0) && turns() === 10, then: () => settle(1500) },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
    "me": """[
        { until: () => ready(0), then: () => send('""" + RENAME + """') },
        { until: () => ready(0) && turns() === 1 && notices() === 1, then: () => settle(1500) },
        { then: () => { notAProblem(true); notAProblem(false); dump(); Qt.quit(); } },
    ]""",
    "docs": """[
        { until: () => ready(0), then: () => send('""" + RENAME + """') },
        { until: () => ready(0) && turns() === 1 && notices() === 1 && told() === 1, then: () => settle(1000) },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
    "off": """[
        { until: () => ready(0), then: () => send('wait 0.3\\ntouch other.py x = 1') },
        { until: () => ready(0) && turns() === 1, then: () => send('""" + RENAME + """') },
        { until: () => ready(0) && turns() === 2, then: () => settle(1500) },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
}

FILES = {
    "lib.py": "def load(path):\n    return path\n",
    "main.py": "from lib import load\n\nprint(load('x'))\n",
    "README.md": "A small project.\n",
}
# The docs window's README names the function its turn renames.
DOCS_README = "A small project.\n\n`load()` reads a path.\n"


def start(name):
    work = tempfile.mkdtemp(prefix=f"plasmallm-blast-{name}-")
    folder = os.path.join(work, "alpha")
    os.makedirs(folder)
    hour_ago = time.time() - 3600
    files = dict(FILES, **({"README.md": DOCS_README} if name == "docs" else {}))
    for path, text in files.items():
        full = os.path.join(folder, path)
        with open(full, "w") as f:
            f.write(text)
        os.utime(full, (hour_ago, hour_ago))
    git = ["git", "-C", folder, "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "-c", "commit.gpgsign=false"]
    subprocess.run(["git", "init", "-q", folder], check=True)
    subprocess.run(git + ["add", "."], check=True)
    subprocess.run(git + ["commit", "-q", "-m", "start"], check=True)
    config = os.path.join(work, "preview.conf")
    setting = "" if name in ("agent", "docs") else f"blastRadius={name}\n"
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n" + setting
                + f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", STEPS[name]))
    print(f"{name}: working in {work}")
    out = open(os.path.join(work, "window.log"), "w")
    proc = subprocess.Popen(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                             "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                             "--qml", harness],
                            env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return {"name": name, "work": work, "proc": proc, "out": out}


def finish(run):
    code = run["proc"].wait()
    run["out"].close()
    with open(os.path.join(run["work"], "window.log"), errors="replace") as f:
        text = f.read()
    errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
              and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
    check(not errors, f"{run['name']}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{run['name']}: the window ended normally", code)
    found = re.search(r"TRANSCRIPT (.*)", text)
    check(found, f"{run['name']}: the harness gave the transcript")
    transcript = json.loads(found.group(1))
    applog = json.loads(re.search(r"APPLOG (.*)", text).group(1))
    after_notes = re.search(r"AFTER_NOTES (\d+)", text)
    marked = [json.loads(m) for m in re.findall(r"MARKED (.*)", text)]
    kept_path = os.path.join(run["work"], "data", "plasmallm", "blast-not-a-problem.json")
    kept = json.load(open(kept_path)) if os.path.exists(kept_path) else None
    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\Z)", transcript, re.S)
    cards = re.findall(r"> Tool \(\w+, (\w+)\): mcp__plasmallm__(\w+)", transcript)
    return {"transcript": transcript, "applog": applog, "said": said, "cards": cards, "marked": marked, "kept": kept,
            "after_notes": int(after_notes.group(1)) if after_notes else None}


def notices(transcript):
    """The lines ("info") and cards ("blast (told)", "blast (me)", …) blast_radius showed."""
    return re.findall(r"^> (info|warning|blast \(\w+\)): ((?:No issues found|blast radius has found)[^\n]*(?:\n(?!\n)[^\n]*)*)",
                      transcript, re.M)


def app_messages(transcript):
    return re.findall(r"\[From Plasma LLM\] Plasma LLM checks what each of your turns changed.*?(?=\n## |\Z)", transcript, re.S)


def check_agent(r):
    t = r["transcript"]
    tools = re.search(r"\(plasmallm tools: (.*?)\)", t)
    check(r["after_notes"] == 0, "agent: a turn that changed no code shows nothing", r["after_notes"])
    shown = notices(t)
    check(len(shown) == 6, "agent: six things shown (no issues, a card, no issues, the card again, no issues twice)", shown)
    check(shown[0] == ("info", "No issues found for blast radius"), "agent: code changed, nothing broken: one line", shown[:1])
    check(shown[1][0] == "blast (told)" and "main.py > load > 3" in shown[1][1],
          "agent: the rename's card, saying the agent was told", shown[1:2])
    told = app_messages(t)
    check(len(told) == 1, "agent: the agent was told once", len(told))
    message = told[0] if told else ""
    check("main.py > load > 3" in message and "(by name)" in message and "lib.py" in message,
          "agent: the message names the file, the name and the line", message[:400])
    check("not the user's message or approval" in message and "You won't hear of these again" in message,
          "agent: and says it's from Plasma LLM, not the user", message[:400])
    check("Told the agent what blast_radius found" in r["applog"], "agent: the log says so")
    check("A doc still naming" not in message, "agent: with no doc in the findings, the message says nothing of docs", message[-400:])
    said = r["said"]
    check(len(said) >= 4 and [c[1] for c in r["cards"][:4]] == ["blast_radius"] * 4, "agent: four tool calls answered", r["cards"])
    turn, chat, head, bad = said[:4]
    check(turn[1].strip() == "No code changed since this turn started.", "agent: since the turn, nothing changed yet", turn)
    check("blast radius has found:" in chat[1] and "main.py > load > 3" in chat[1], "agent: since the chat, the rename's finding", chat[1][:300])
    check("since HEAD (" in head[1] and "main.py > load > 3" in head[1], "agent: since HEAD, the same, from git", head[1][:300])
    check(r["cards"][3][0] == "failed" and bad[1].strip(), "agent: a bad commit name is an error", bad)
    check(shown[2] == ("info", "No issues found for blast radius"), "agent: after the fix, no issues", shown[2:3])
    check(shown[3][0] == "blast (known)" and "main.py > load > 3" in shown[3][1],
          "agent: broken the same way again, the card shows it, and says the agent heard before", shown[3:4])
    check(r["marked"] == [[[True], [True]]], "agent: \"Not a problem\" marks it on both cards", r["marked"])
    check(all("Not a problem: main.py > load" in c[1] for c in shown[1:4:2]), "agent: and the transcript says so", shown[1:4:2])
    kept = r["kept"] or {}
    check(len(kept) == 1 and [k.split("\n")[:2] for k in list(kept.values())[0]] == [["main.py", "load"]],
          "agent: it's kept for the project", kept)
    check("the user marked main.py > load > " in r["applog"], "agent: the log says so")
    check(shown[4] == ("info", "No issues found for blast radius"), "agent: fixed again, no issues", shown[4:5])
    check(shown[5] == ("info", "No issues found for blast radius, leaving out 1 you marked as not a problem"),
          "agent: broken again, it's left out, and the line says so", shown[5:6])
    check(len(said) >= 5 and "No issues found for blast radius since HEAD" in said[4][1]
          and "(1 the user marked as not a problem is left out.)" in said[4][1],
          "agent: the tool leaves it out too, and says so", said[4:5])


def check_me(r):
    shown = notices(r["transcript"])
    check(len(shown) == 1 and shown[0][0] == "blast (me)" and "main.py > load > 3" in shown[0][1],
          "me: the break is shown on the card, saying only to the user", shown)
    check(not app_messages(r["transcript"]), "me: and the agent isn't told")
    check(r["marked"] == [[[True]], [[False]]], "me: \"Not a problem\", then Undo", r["marked"])
    check(r["kept"] == {}, "me: after Undo nothing is kept", r["kept"])


def check_docs(r):
    shown = notices(r["transcript"])
    card = shown[0][1] if shown else ""
    lines = card.splitlines()
    check(len(shown) == 1 and shown[0][0] == "blast (told)" and len(lines) > 2
          and lines[1].startswith("main.py > load > 3") and lines[2].startswith("README.md > load > 3")
          and "this doc still says load" in lines[2],
          "docs: the card lists the README after the code's finding", card[:400])
    told = app_messages(r["transcript"])
    message = told[0] if told else ""
    check("README.md > load > 3" in message and "A doc still naming something removed: update it, unless it's a record of "
          "the change." in message, "docs: the agent's message names the doc, and asks it to update it", message[-500:])


def check_off(r):
    check(not notices(r["transcript"]) and not app_messages(r["transcript"]), "off: nothing shown, nothing told",
          notices(r["transcript"]))


def main():
    try:
        runs = [start(name) for name in ("agent", "me", "docs", "off")]
        results = {run["name"]: finish(run) for run in runs}
        check_agent(results["agent"])
        check_me(results["me"])
        check_docs(results["docs"])
        check_off(results["off"])
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
    # Kept only when a check failed, to look into.
    for run in runs:
        shutil.rmtree(run["work"], ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
