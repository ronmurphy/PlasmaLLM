#!/usr/bin/env python3
"""Tests, headless, the code tools following the agent into a git worktree
of the project (TASKLIST 53; src/workplaces.*, src/git/), with the mock
agent.

    python3 tests/worktrees_test.py

A project "alpha" on branch main, with a second worktree "alpha-two" on
branch two that has a function main hasn't, and another repository "beta".
In one window:
- the chat's start tells the agent of the two worktrees;
- code_map in the tab's folder doesn't find the function, and names the
  other worktree;
- after a command that starts with `cd` into the worktree, code_map reads
  that one, and says so on its first line; `worktree` picks the main one
  back, by its branch; a worktree that isn't one is an error;
- a turn that only goes to the worktree gets no blast notice;
- an edit in the worktree that breaks a use is found at the turn's end, the
  card saying which worktree, last;
- an edit back in the tab's folder, in a turn that started in the worktree,
  is checked against its last commit, and says so;
- the blast_radius tool on a worktree the turn didn't start in checks it
  against its last commit, and says what it checked;
- after an edit in another repository, code_map's answer says so.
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
    property real t0: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    // Each of the mock agent's tool turns ends with "Done.".
    function turns() { return (s(0).chat.transcript().match(/Done\./g) || []).length; }
    function send(text) { s(0).sendPrompt(text, []); }
    function dump() {
        console.log("TRANSCRIPT " + JSON.stringify(s(0).chat.transcript()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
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


def steps(work):
    two, alpha, beta = (os.path.join(work, name) for name in ("alpha-two", "alpha", "beta"))
    prompts = [
        'tool code_map {"name": "only_there"}',
        "run cd ../alpha-two && ls",
        'tool code_map {"name": "only_there"}',
        'tool code_map {"name": "shared", "worktree": "main"}\ntool code_map {"name": "shared", "worktree": "nope"}',
        # Breaks use.py's call, in the worktree the turn starts in. The wait
        # lets the app read that worktree's map first: an edit before that
        # counts as before (docs/blast-radius.md), as in blast_test.
        f"wait 0.3\nedit {two}/extra.py def renamed():\\n    return 3",
        # Breaks app.py's call, in the tab's folder: no map from this turn's
        # start there.
        f"edit {alpha}/lib.py def shared():\\n    return 1",
        'tool blast_radius {"worktree": "two"}',
        f"edit {beta}/x.py y = 2",
        'tool code_map {"name": "shared"}',
    ]
    out = ["{ until: () => ready(0), then: () => send(%s) }," % json.dumps(prompts[0])]
    for n, prompt in enumerate(prompts[1:], 1):
        out.append("{ until: () => ready(0) && turns() === %d, then: () => send(%s) }," % (n, json.dumps(prompt)))
    # The last turn's end, and a moment for the blast checks' cards.
    out.append("{ until: () => ready(0) && turns() === %d, then: () => {} }," % len(prompts))
    out.append("{ until: () => { if (!root.t0) root.t0 = Date.now(); return Date.now() - root.t0 > 1500; }, then: () => { dump(); Qt.quit(); } },")
    return "[\n" + "\n".join(out) + "\n]"


def git(folder, *args):
    subprocess.run(["git", "-C", folder, *args], check=True, capture_output=True)


def write(folder, files):
    hour_ago = time.time() - 3600
    for path, text in files.items():
        full = os.path.join(folder, path)
        with open(full, "w") as f:
            f.write(text)
        os.utime(full, (hour_ago, hour_ago))


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-worktrees-")
    try:
        alpha, two, beta = (os.path.join(work, name) for name in ("alpha", "alpha-two", "beta"))
        os.makedirs(alpha)
        os.makedirs(beta)
        ident = ["-c", "user.name=Test", "-c", "user.email=test@example.invalid"]
        subprocess.run(["git", "init", "-q", "-b", "main", alpha], check=True)
        write(alpha, {"lib.py": "def shared():\n    return 1\n\ndef only_main():\n    return 2\n",
                      "app.py": "from lib import shared, only_main\nshared()\nonly_main()\n"})
        git(alpha, "add", ".")
        git(alpha, *ident, "commit", "-q", "-m", "one")
        git(alpha, "worktree", "add", "-q", "-b", "two", two)
        write(two, {"extra.py": "def only_there():\n    return 3\n", "use.py": "from extra import only_there\nonly_there()\n"})
        git(two, "add", ".")
        git(two, *ident, "commit", "-q", "-m", "two")
        subprocess.run(["git", "init", "-q", beta], check=True)
        config = os.path.join(work, "preview.conf")
        with open(config, "w") as f:
            f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\nblastRadius=me\n"
                    f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': alpha}]))}\n")
        env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
                   XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
                   CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
                   PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
                   PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
                   PLASMALLM_LSP_CLANGD="", PLASMALLM_LSP_QMLLS="", PLASMALLM_LSP_RUST_ANALYZER="",
                   QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
        harness = os.path.join(work, "harness.qml")
        with open(harness, "w") as f:
            f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", steps(work)))
        log = os.path.join(work, "window.log")
        with open(log, "w") as out:
            code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                                   "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                                   "--qml", harness], env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
        text = open(log, errors="replace").read()
        errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
                  and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
        check(not errors, "no QML errors or timeouts", errors[:5])
        check(code == 0, "the window ended normally", code)
        transcript = json.loads(re.search(r"TRANSCRIPT (.*)", text).group(1))
        applog = json.loads(re.search(r"APPLOG (.*)", text).group(1))
        said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\Z)", transcript, re.S)
        cards = re.findall(r"> Tool \(\w+, (\w+)\): mcp__plasmallm__(\w+)", transcript)
        blasts = re.findall(r"^> blast \(\w+\): ((?:[^\n]*)(?:\n(?!\n)[^\n]*)*)", transcript, re.M)

        # In session/new's systemPrompt, as the mock takes one; else the first message.
        start = next((line for line in applog.splitlines() if "session/new" in line or "session/prompt" in line), "")
        check("This project has 2 git worktrees: ~/alpha (branch main), ~/alpha-two (branch two)" in start,
              "the chat's start tells the agent of the worktrees", start[:200])
        check(len(said) == 6 and len(cards) == 6, "every tool call answered", (len(said), cards))
        main_miss, followed, by_branch, nope, blast_tool, elsewhere = (s[1] for s in said)
        check("only_there" in main_miss and "From the worktree" not in main_miss
              and "The project has another worktree, ~/alpha-two (branch two): the worktree argument reads it." in main_miss,
              "code_map in the tab's folder doesn't find it, and names the other worktree", main_miss[:400])
        check(followed.startswith("From the worktree ~/alpha-two (branch two), where you've been working; the worktree argument "
                                  "picks another.\n") and "extra.py" in followed,
              "after a cd into the worktree, code_map reads it and says so first", followed[:300])
        check(not by_branch.startswith("From") and "lib.py" in by_branch, "worktree: main reads the tab's folder again", by_branch[:200])
        check(cards[3][0] == "failed" and 'No worktree of this project is "nope"' in nope, "a worktree that isn't one is an error", nope[:200])
        check(len(blasts) == 2, "the two edits' turns each have a blast card", blasts)
        check("No code changed" not in transcript, "a worktree only gone to, with nothing changed, gets no notice",
              re.findall(r"^> info: .*", transcript, re.M))
        in_two = next((b for b in blasts if "use.py" in b), "")
        # The card keeps its heading first and the findings next (as phones read it): the worktree is a note after.
        check(in_two.startswith("blast radius has found:") and in_two.endswith(
                  "\nFrom the worktree ~/alpha-two (branch two), where you've been working; the worktree argument picks another."),
              "an edit in the worktree the turn started in is checked there, the card saying which last", in_two[-300:])
        in_main = next((b for b in blasts if "app.py" in b), "")
        check(in_main.startswith("blast radius has found, since HEAD (") and "only_main" in in_main
              and in_main.endswith("\nIn the project's folder, since its last commit, as this turn's start wasn't read there."),
              "an edit in the tab's folder, in a turn that started in the worktree, against its last commit", in_main[:300])
        check(blast_tool.startswith("From the worktree ~/alpha-two (branch two), since its last commit, as this turn's start "
                                    "wasn't read there.\n")
              and "use.py" in blast_tool and "Checked by name:" in blast_tool,
              "blast_radius on another worktree: against its last commit, saying what it checked", blast_tool[:500])
        check(elsewhere.startswith("You last edited in ~/beta, which isn't this project or one of its worktrees: this is from ~/alpha.")
              and "lib.py" in elsewhere,
              "after an edit in another repository, code_map says so", elsewhere[:300])
    except (AssertionError, subprocess.CalledProcessError, AttributeError, KeyError, IndexError, ValueError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {work})")
        sys.exit(1)
    shutil.rmtree(work, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
