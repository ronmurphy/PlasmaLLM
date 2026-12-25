#!/usr/bin/env python3
"""Tests, headless, the code map's answer to a repeated search (TASKLIST 56,
src/agentsearchanswer.cpp, src/searchanswers.cpp), with the mock agent's busy
turns (an agent that takes messages into its turn, as Claude).

    python3 tests/search_answer_test.py

Two windows, side by side, on a small Python project:
- on: the first search for save_store gets nothing; the second (`grep -rn
  "def save_store"`) gets the code map's short answer in the running turn,
  shown folded with its outcome: the agent read the definition's lines
  (followed), and the search's own hit agrees. A search for it in the next
  turn gets nothing (once per chat); a name the agent asked code_map about
  gets nothing; four names searched twice in one turn get three answers
  (the cap). Each answer is a line in the answers file, with what came of
  it, and each turn's searches and code_map calls too; Settings' counts
  read them.
- off: the setting off: no answers, but the searches are still counted.
"""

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
    property int finished: 0
    property real t0: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function text() { return s(0).chat.transcript(); }
    function send(t) { s(0).sendPrompt(t, []); }
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    function shown(t) { return !!findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.text.indexOf(t) >= 0 && c.textFormat !== undefined); }
    // Right after the first turn, while its rows are still in view.
    // The texts shown next to the first item whose text starts so: a row's
    // badge and heading.
    function labelsNear(start) {
        const item = findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.textFormat !== undefined && c.text.startsWith(start));
        if (!item) return null;
        const out = [];
        const collect = parent => { for (let k = 0; k < parent.children.length; ++k) { const c = parent.children[k]; if (!c.visible) continue; if (typeof c.text === "string") out.push(c.text); collect(c); } };
        collect(item.parent);
        return out;
    }
    function logFolded() {
        console.log("FOLDED " + JSON.stringify(@FOLDED@.map(t => shown(t))));
        console.log("BADGE " + JSON.stringify(labelsNear("code_map's answer: ")));
    }
    property real t1: 0
    function after(ms) { if (!t1) t1 = Date.now(); if (Date.now() - t1 < ms) return false; t1 = 0; return true; }
    function dump() {
        // The answers, folded to one line in the chat with what came of
        // them: the short facts and the tag shown, the text hidden.
        console.log("COUNTS " + JSON.stringify(SearchAnswers.counts(7)));
        console.log("TRANSCRIPT " + JSON.stringify(text()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
        console.log("FINISHED " + finished);
        console.log("WAKEROW " + JSON.stringify(labelsNear("Plasma LLM woke you")));
    }

    Connections {
        target: root.win && root.win.tabList.length > 0 ? root.win.tabList[0].session : null
        function onTurnFinished(stopReason) { root.finished++; }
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

STORE_PY = "def save_store(data):\n    return data\n\n\ndef load_store():\n    return {}\n\n\ndef drop_store():\n    pass\n\n\n" \
    "def keep_store():\n    pass\n\n\ndef list_store():\n    return []\n\n\ndef read_store():\n    return None\n"
APP_PY = "from store import save_store, load_store, drop_store, keep_store, list_store, read_store\n\n\ndef main():\n" \
    "    save_store({})\n    save_store(load_store())\n    drop_store()\n    keep_store()\n    list_store()\n    read_store()\n"
CLI_PY = "import store\n\nstore.save_store(1)\n"


def busy(seconds, *lines):
    return "\n".join([f"busy {seconds}", *lines])


FIRST = busy(4,
             "run grep -rn save_store . => ./app.py:1:from store import save_store\\n./app.py:5:    save_store({})\\n"
             "./store.py:1:def save_store(data):\\n./cli.py:3:store.save_store(1)",
             'run grep -rn "def save_store" . => ./store.py:1:def save_store(data):',
             "wait 1.5",
             "run sed -n 1,20p store.py",
             "run grep -rn save_store app.py => 5:    save_store({})\\n6:    save_store(load_store())",
             'run grep -rn "some text" .')
STEPS_ON = [
    FIRST,
    busy(2, "run grep -rn save_store .", "run grep -rn save_store src"),          # 2: once per chat
    'tool code_map {"name": "read_store"}',                                       # 3: asked about it
    busy(5, *[f"run grep -rnw {name} ." for name in ("read_store", "read_store", "load_store", "load_store", "drop_store",
                                                      "drop_store", "keep_store", "keep_store", "list_store", "list_store")],
         "wait 2"),                                                               # 4: three at most
]
# A wake-up, sent by the app as wake_me's is: shown as the app's, not the user's.
STEPS_OFF = [FIRST, "APP:Plasma LLM woke you, as you asked with wake_me (this message was sent automatically): 3 minutes passed."]
FOLDED = {
    "on": ["code_map's answer: save_store · store.py:1 · 3 uses in 2 files",
           "✓&nbsp;followed&nbsp;·&nbsp;search&nbsp;agrees", "so here is the code map's answer"],
    "off": ["code_map's answer: save_store"],
}


def steps(prompts):
    out = ["{ until: () => ready(0), then: () => send(%s) }," % json.dumps(prompts[0]),
           "{ until: () => ready(0) && finished === 1 && after(700), then: () => logFolded() },"]
    for n, prompt in enumerate(prompts[1:], 1):
        call = "s(0).sendAppPrompt(%s)" % json.dumps(prompt[4:]) if prompt.startswith("APP:") else "send(%s)" % json.dumps(prompt)
        out.append("{ until: () => ready(0) && finished === %d, then: () => %s }," % (n, call))
    out.append("{ until: () => ready(0) && finished === %d, then: () => {} }," % len(prompts))
    out.append("{ until: () => { if (!root.t0) root.t0 = Date.now(); return Date.now() - root.t0 > 1500; }, then: () => { dump(); Qt.quit(); } },")
    return "[\n" + "\n".join(out) + "\n]"


def start(name, prompts, settings=""):
    work = tempfile.mkdtemp(prefix=f"plasmallm-search-{name}-")
    folder = os.path.join(work, "alpha")
    os.makedirs(folder)
    for file, text in (("store.py", STORE_PY), ("app.py", APP_PY), ("cli.py", CLI_PY)):
        with open(os.path.join(folder, file), "w") as f:
            f.write(text)
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                + ("searchAnswers=false\n" if name == "off" else "") + settings
                + f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", steps(prompts)).replace("@FOLDED@", json.dumps(FOLDED[name])))
    out = open(os.path.join(work, "window.log"), "w")
    # The mock answers the wake-up with its demo turn, whose edit asks.
    proc = subprocess.Popen(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose", "--auto-approve", "allow",
                             "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                            env=env, stdout=out, stderr=subprocess.STDOUT, cwd=folder)
    return {"name": name, "work": work, "proc": proc, "out": out}


def finish(run):
    code = run["proc"].wait()
    run["out"].close()
    text = open(os.path.join(run["work"], "window.log"), errors="replace").read()
    errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
              and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
    check(not errors, f"{run['name']}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{run['name']}: the window ended normally", code)
    answers = os.path.join(run["work"], "data", "plasmallm", "codemap-answers.jsonl")
    lines = [json.loads(line) for line in open(answers)] if os.path.exists(answers) else []
    return {"transcript": json.loads(re.search(r"TRANSCRIPT (.*)", text).group(1)),
            "applog": json.loads(re.search(r"APPLOG (.*)", text).group(1)),
            "folded": json.loads(re.search(r"FOLDED (.*)", text).group(1)),
            "badge": json.loads(re.search(r"BADGE (.*)", text).group(1)),
            "wakeRow": json.loads(re.search(r"WAKEROW (.*)", text).group(1)),
            "counts": json.loads(re.search(r"COUNTS (.*)", text).group(1)), "lines": lines}


def check_on(r):
    t = r["transcript"]
    steered = re.findall(r"Steered: \[From Plasma LLM\] You searched for (\S+) again, so here is the code map's answer: (.*)", t)
    names = [name for name, _ in steered]
    # The last three come from one turn, in whichever order the map answered.
    check(names[:1] == ["save_store"] and sorted(names[1:]) == ["drop_store", "keep_store", "load_store"],
          "on: answered at the second search for a name; once per chat; not for one asked of code_map; three in a turn", names)
    first = steered[0][1] if steered else ""
    check(first.startswith("`save_store` (def) is defined at store.py:1-2 and used 3 times in 2 files: app.py, cli.py (by name)."),
          "on: the code map's short answer, where and who uses it", first)
    answers = [line for line in r["lines"] if line["kind"] == "answer"]
    check([a["name"] for a in answers][:1] == ["save_store"] and sorted(a["name"] for a in answers[1:]) == ["drop_store", "keep_store", "load_store"],
          "on: each answer is a line in the file", [a["name"] for a in answers])
    a = answers[0] if answers else {}
    check(a.get("followed") is True and a.get("searchedAgain") is True and a.get("search") == "agrees"
          and a.get("defs") == [{"file": "store.py", "line": 1, "lastLine": 2}] and a.get("usedIn") == 2 and a.get("tab") == "alpha",
          "on: save_store's line: followed (a read of its lines), searched again, the search agrees", a)
    later = answers[1:]
    check(all(not x["followed"] and not x["searchedAgain"] and x["search"] == "" for x in later),
          "on: the others: not used, their searches gave no lines to compare", later)
    turns = [line for line in r["lines"] if line["kind"] == "turn"]
    check([(x["searches"], x["codeMap"]) for x in turns] == [(4, 0), (2, 0), (0, 1), (10, 0)],
          "on: each turn's searches by hand and code_map calls", [(x["searches"], x["codeMap"]) for x in turns])
    check(r["folded"] == [True, True, False], "on: the chat shows the answer folded, with what came of it, its text hidden", r["folded"])
    check(r["badge"] is not None and "Plasma LLM" in r["badge"], "on: the folded answer has the app's badge", r["badge"])
    c = r["counts"]
    check((c["answers"], c["followed"], c["searchedAgain"], c["notUsed"], c["searchAgrees"], c["codeMap"], c["searches"]) == (4, 1, 0, 3, 1, 1, 16),
          "on: Settings' counts read the file", c)


def check_off(r):
    check("You searched for" not in r["transcript"], "off: no answer with the setting off")
    check(not [line for line in r["lines"] if line["kind"] == "answer"] and [line["searches"] for line in r["lines"]] == [4],
          "off: the searches are still counted", r["lines"])
    check(r["folded"] == [False], "off: nothing folded in the chat", r["folded"])
    row = r["wakeRow"] or []
    check("Plasma LLM" in row and "sent automatically" in row and "You" not in row,
          "off: a wake-up shows the app's badge, not \"You\"", row)


def main():
    runs = [start("on", STEPS_ON), start("off", STEPS_OFF)]
    try:
        results = {run["name"]: finish(run) for run in runs}
        check_on(results["on"])
        check_off(results["off"])
    except (AssertionError, AttributeError, KeyError, ValueError, IndexError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {', '.join(run['work'] for run in runs)})")
        sys.exit(1)
    for run in runs:
        shutil.rmtree(run["work"], ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
