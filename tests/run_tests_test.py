#!/usr/bin/env python3
"""Tests, headless, run_tests and test_setup in the app (docs/run-tests.md):
the approval, the answer, results that come later, taking turns, stopping,
and the chat's card. src/testrun/tests checks the running and the reading.

    python3 tests/run_tests_test.py

The real window runs with the mock agent in two tabs, driven by a harness
(plasmallm-preview --qml), in a throwaway home. Each project's test runner
is a small script that prints what results.txt says, so a turn can change
how the tests go.
- setup: without a command, run_tests asks for one; a shell command is
  refused without asking the user; the user's No sets up nothing, their Yes
  is kept outside the project; a changed command asks again, another way of
  reading the output doesn't. The agent asks for leave for each tool, as
  Claude does in Manual mode; the app answers those, and asks itself.
- results: newly failing, already failing, fixed, skipped, named runs, and
  the last result again.
- later: a slow run answers "still running", then its result starts a turn,
  or goes into the turn that runs; a wake_me asked for meanwhile stays.
- turns: beta's whole run waits for alpha's, its named one doesn't; notes_read
  and restart_app say whose tests run.
- stop: the card's button, the agent's `stop`, and the user stopping the turn.
Pictures of the card are saved in the run's folder (kept when a check fails,
or with KEEP=1).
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

RUNNER = r'''import sys, time
only = sys.argv[1:]
for line in open("results.txt"):
    name, how, why, seconds = (line.rstrip("\n").split("|") + ["", "", "0"])[:4]
    if not name or (only and name not in only):
        continue
    time.sleep(float(seconds or 0))
    print(f"{how} {name}" + (f" ({why})" if how == "skip" and why else ""), flush=True)
    if how == "FAIL":
        print(f"    {why}", flush=True)
'''

SETUP = {"command": ["python3", "suite.py"], "only_arguments": ["suite.py", "{names}"]}
FIRST = "one|ok\\ntwo|FAIL|app.py:2: expected 4, got 5\\nthree|skip|needs the sample files"
SECOND = "one|FAIL|app.py:1: no such name\\ntwo|FAIL|app.py:2: expected 4, got 5\\nthree|ok"
THIRD = "one|ok\\ntwo|FAIL|app.py:2: expected 4, got 5\\nthree|ok"
PASSING = "one|ok\\ntwo|ok\\nthree|ok"
SLOW = "one|ok||0.6\\ntwo|FAIL|app.py:2: expected 4, got 5|0.6\\nthree|ok||0.6\\nfour|ok||0.8"

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property real since: 0
    property bool shotDone: true
    property var asked: []
    property var kept: null // both chats' text before a new one is opened
    property string oldChat
    property int before: 0
    TestSetups { id: setups }

    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok || detail === undefined ? "" : " | " + detail)); }
    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function text(i) { return s(i).chat.transcript(); }
    function turns(i) { return (text(i).match(/Done\.|Done working\.|Noted, saving my work\./g) || []).length; }
    function send(i, t) { s(i).sendPrompt(t, []); }
    function after(ms) { return Date.now() - since >= ms; }
    function mark() { root.since = Date.now(); }
    function cards(i) {
        const chat = s(i).chat, out = [];
        for (let k = 0; k < chat.count; ++k) {
            if (chat.data(chat.index(k, 0), ChatModel.KindRole) === "tests") {
                out.push(chat.data(chat.index(k, 0), ChatModel.ContentRole)[0]);
            }
        }
        return out;
    }
    function lastCard(i) { const c = cards(i); return c.length ? c[c.length - 1] : ({}); }
    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        for (let i = 0; i < item.children.length; ++i) find(item.children[i], test, found);
        return found;
    }
    function shown(i) { return find(win.tabList[i], it => it.newlyFailing !== undefined && it.headline !== undefined, []).pop(); }
    function shot(name) {
        shotDone = false;
        win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.shotDone = true; });
    }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = run();
    }
    Connections {
        target: root.win && root.win.tabList.length > 0 ? root.win.tabList[0].session : null
        function onPermissionRequested(key, title) { root.asked.push({key: key, title: title}); }
    }
    Timer {
        interval: 50
        running: root.win !== null
        repeat: true
        onTriggered: {
            const step = root.steps[root.stepIndex];
            if (step && (!step.until || step.until())) {
                root.stepIndex++;
                stuck.restart();
                if (step.then) step.then();
            }
        }
    }
    // The longest step is a slow run of about 3 s.
    Timer {
        id: stuck
        interval: 15000
        running: true
        onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); finish(); }
    }
    function finish() {
        console.log("TRANSCRIPT " + JSON.stringify(root.kept || [text(0), text(1)]));
        console.log("APPLOG " + JSON.stringify(s(0).log));
        Qt.quit();
    }
    function run() { return [
@STEPS@
    ]; }
}
"""


def tool(name, **arguments):
    return f"tool {name} {json.dumps(arguments)}"


def js(*lines):
    """A prompt's lines as a JavaScript string ("\\n" inside a line is the mock's)."""
    return json.dumps("\n".join(lines))


def results(text):
    return f"touch results.txt {text}"


STEPS = f"""
    // Setup: none, a shell, the user's No, their Yes.
    {{ until: () => ready(0) && ready(1), then: () => send(0, {js(tool("run_tests"), tool("test_setup"), tool("test_setup", command=["sh", "-c", "python3 suite.py"]))}) }},
    {{ until: () => ready(0) && turns(0) === 1, then: () => {{
        check(asked.length === 0, "nothing was asked for a missing or refused command", asked.length);
        send(0, {js(tool("test_setup", **SETUP))});
    }} }},
    {{ until: () => asked.length === 1, then: () => {{
        check(/^run this project's tests with this command/.test(asked[0].title), "the app asks the user itself", asked[0].title);
        shot("approval.png");
    }} }},
    {{ until: () => shotDone, then: () => s(0).respondPermission(asked[0].key, "reject") }},
    {{ until: () => ready(0) && turns(0) === 2, then: () => send(0, {js(tool("run_tests"), tool("test_setup", **SETUP))}) }},
    {{ until: () => asked.length === 2, then: () => s(0).respondPermission(asked[1].key, "allow") }},
    // Results: the first run, then what changed.
    {{ until: () => ready(0) && turns(0) === 3, then: () => send(0, {js(results(FIRST), tool("run_tests"))}) }},
    {{ until: () => ready(0) && turns(0) === 4, then: () => send(0, {js(results(SECOND), "wait 1.1", "touch app.py x = 2", tool("run_tests"))}) }},
    {{ until: () => ready(0) && turns(0) === 5, then: () => {{ mark(); }} }},
    {{ until: () => after(400), then: () => {{
        const c = lastCard(0), v = shown(0);
        check(c.state === "failed" && c.newlyFailing.length === 1 && c.newlyFailing[0].name === "one" && c.newlyFailing[0].rel === "app.py"
              && c.newlyFailing[0].line === 1, "the card has the new failure and its line", JSON.stringify(c));
        check(c.stillFailing.length === 1 && c.stillFailing[0].name === "two" && c.fixed.length === 0, "and the one that failed already", JSON.stringify(c));
        check(v && v.headline === "2 of 3 tests failed" && v.expanded, "the card says how many failed, opened", v ? v.headline : "no card");
        shot("failed.png");
    }} }},
    {{ until: () => shotDone, then: () => send(0, {js(results(THIRD), tool("run_tests"), tool("run_tests", only=["two"]), tool("run_tests", only=["--evil"]), tool("run_tests", last=True))}) }},
    {{ until: () => ready(0) && turns(0) === 6, then: () => send(0, {js(tool("test_setup", watch=["SCRIPT ERROR"]), tool("test_setup", command=["python3", "other.py"]))}) }},
    {{ until: () => asked.length === 3, then: () => {{
        check(/changed command/.test(asked[2].title), "a changed command asks again, a watched line doesn't", asked[2].title);
        s(0).respondPermission(asked[2].key, "reject");
    }} }},
    // Beta's project has a command too; both pass.
    {{ until: () => ready(0) && turns(0) === 7, then: () => {{
        s(1).permissionRequested.connect(key => s(1).respondPermission(key, "allow"));
        send(1, {js(results(PASSING), tool("test_setup", **SETUP), tool("run_tests"))});
    }} }},
    {{ until: () => ready(1) && turns(1) === 1, then: () => {{
        check(lastCard(1).state === "passed", "all passed: the card says so", JSON.stringify(lastCard(1)));
        // Later: a slow run, its result in a turn of its own. The wake stays.
        send(0, {js(results(SLOW), tool("run_tests"), "touch app.py x = 3", tool("wake_me", minutes=30))});
    }} }},
    {{ until: () => lastCard(0).state === "running" && lastCard(0).done >= 2, then: () => {{
        check(lastCard(0).done >= 2 && lastCard(0).failed === 1 && lastCard(0).total >= 3, "the card counts them as they end", JSON.stringify(lastCard(0)));
        shot("running.png");
        // Meanwhile beta: a whole run waits, a named one doesn't; and who runs.
        send(1, {js(tool("run_tests", only=["one"]), tool("notes_read"), tool("run_tests"), tool("restart_app", rebuild=False))});
    }} }},
    {{ until: () => lastCard(1).state === "waiting", then: () => {{
        check(/^the tests of the tab alpha \\(running for \\d+ s\\)$/.test(lastCard(1).ahead), "beta's card says whose run is ahead", lastCard(1).ahead);
    }} }},
    {{ until: () => ready(0) && turns(0) === 9 && ready(1) && turns(1) >= 2 && lastCard(1).state === "passed", then: () => {{
        check(s(0).wakeDescription.length > 0, "the wake asked for meanwhile stays", s(0).wakeDescription);
        s(0).cancelWake();
        // Into the turn that runs.
        send(0, {js("busy 5", tool("run_tests"))});
    }} }},
    {{ until: () => ready(0) && turns(0) === 10, then: () => {{
        const said = text(0).slice(text(0).lastIndexOf("Working for 5 seconds"));
        check(said.indexOf("The tests you started with run_tests have ended") > 0, "a result goes into the turn that runs", said.slice(0, 900));
        // The card's Stop.
        send(0, {js(tool("run_tests"))});
    }} }},
    {{ until: () => ready(0) && turns(0) === 11 && lastCard(0).state === "running", then: () => s(0).stopTests() }},
    {{ until: () => ready(0) && turns(0) === 12, then: () => {{
        check(lastCard(0).state === "stopped", "the card's Stop ends the run", JSON.stringify(lastCard(0)));
        // The agent's own.
        send(0, {js(tool("run_tests"), tool("run_tests", stop=True), tool("run_tests", stop=True))});
    }} }},
    {{ until: () => ready(0) && turns(0) === 13, then: () => send(0, {js("busy 9", tool("run_tests"))}) }},
    // The user stops the turn: its run ends too, and nobody is told.
    {{ until: () => lastCard(0).state === "running" && text(0).split("Still running after").length > 5, then: () => s(0).cancel() }},
    {{ until: () => ready(0) && lastCard(0).state === "stopped", then: () => mark() }},
    {{ until: () => after(1200), then: () => {{
        check(ready(0) && turns(0) === 13, "stopping the turn ends its run without a word to the agent", turns(0));
        // Another chat opened: the run it had is ended, so beta's needn't wait.
        send(0, {js(tool("run_tests"))});
    }} }},
    {{ until: () => ready(0) && turns(0) === 14 && lastCard(0).state === "running", then: () => {{
        root.kept = [text(0), text(1)];
        root.oldChat = s(0).sessionId;
        s(0).newSession();
    }} }},
    {{ until: () => ready(0) && s(0).sessionId !== root.oldChat, then: () => {{ root.before = turns(1); send(1, {js(tool("run_tests"))}); }} }},
    {{ until: () => ready(1) && turns(1) > root.before, then: () => {{
        const said = text(1).slice(text(1).lastIndexOf("`run_tests` said: "));
        check(said.indexOf("Waiting for") < 0 && /passed/.test(said), "another chat opened ends the run of the one before", said.slice(0, 300));
        check(text(0).indexOf("run_tests") < 0, "and the new chat hears nothing of it", text(0));
        // Settings' list of the commands, and Remove.
        check(setups.setups.length === 2 && setups.setups[0].command === "python3 suite.py", "the settings list both projects' commands", JSON.stringify(setups.setups));
        win.settingsDialog.show();
        mark();
    }} }},
    {{ until: () => after(700), then: () => {{
        let list = win.settingsDialog.pageItem(0); // in the window's own scroller
        while (list && !(list.contentY !== undefined && list.contentHeight > list.height)) list = list.parent;
        if (list) list.contentY = (list.contentHeight - list.height) * 0.5; // where the commands are
        mark();
    }} }},
    {{ until: () => after(300), then: () => {{
        shotDone = false;
        win.settingsDialog.contentItem.grabToImage(r => {{ r.saveToFile("@WORK@/settings.png"); root.shotDone = true; }});
    }} }},
    {{ until: () => shotDone, then: () => {{
        win.settingsDialog.close();
        setups.remove(setups.setups[1].key);
        root.before = turns(1);
        send(1, {js(tool("run_tests"))});
    }} }},
    {{ until: () => ready(1) && turns(1) > root.before, then: () => {{
        check(text(1).slice(text(1).lastIndexOf("`run_tests` said: ")).indexOf("No test command is set up") > 0 && setups.setups.length === 1,
              "a command removed there can't run", text(1).slice(-300));
        finish();
    }} }},
"""


def project(folder, files):
    """A git repository with these files, committed; how to run git in it."""
    os.makedirs(folder)
    for path, text in files.items():
        with open(os.path.join(folder, path), "w") as f:
            f.write(text)
    git = ["git", "-C", folder, "-c", "user.name=Test", "-c", "user.email=test@example.invalid", "-c", "commit.gpgsign=false"]
    subprocess.run(["git", "init", "-q", folder], check=True)
    subprocess.run(git + ["add", "."], check=True)
    subprocess.run(git + ["commit", "-q", "-m", "start"], check=True)
    return git


def window(work, folders, steps, checks, **environment):
    """Runs the window with a tab for each folder through the steps, then the
    checks of what the tabs' chats say. Shared with since_test.py."""
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\nblastRadius=off\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder} for folder in folders]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               MOCK_ASK_APP_TOOLS="1",  # as Claude in Manual mode: the app answers for its own tools
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1", **environment)
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@STEPS@", steps).replace("@ROOT@", ROOT).replace("@WORK@", work))
    log = os.path.join(work, "window.log")
    with open(log, "w") as out:
        code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                               "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                              env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
    with open(log, errors="replace") as f:
        text = f.read()
    try:
        errors = [line for line in text.splitlines() if not re.match(r"qml: (TRANSCRIPT|APPLOG|CHECK)", line)
                  and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
        for how, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(how == "ok", what)
        check(not errors, "no QML errors or timeouts", errors[:5])
        check(code == 0, "the window ended normally", code)
        checks(work, *json.loads(re.search(r"TRANSCRIPT (.*)", text).group(1)))
    except AssertionError as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run is kept in {work}")
        sys.exit(1)
    if os.environ.get("KEEP"):
        print(f"kept: {work}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-runtests-")
    print(f"working in {work}")
    folders = [os.path.join(work, name) for name in ("alpha", "beta")]
    for folder in folders:
        project(folder, {"suite.py": RUNNER, "app.py": "x = 1\n", "results.txt": "one|ok\n"})
    window(work, folders, STEPS, checks, PLASMALLM_TESTS_ANSWER_MS="700")


def checks(work, alpha, beta):
    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\nDone working\.|\n## |\n> |\Z)", alpha, re.S)
    runs = [s for name, s in said if name == "run_tests"]
    setups = [s for name, s in said if name == "test_setup"]
    check("No test command is set up" in runs[0] and "test_setup" in runs[0], "without a command, run_tests asks for one", runs[0])
    check("No test command is set up" in setups[0], "test_setup alone says there's none", setups[0])
    check("shell" in setups[1], "a shell's command line is refused", setups[1])
    check("didn't allow" in setups[2] and "No test command is set up" in runs[1], "the user's No sets up nothing", (setups[2], runs[1]))
    check("The user approved it" in setups[3] and "python3 suite.py {names}" in setups[3], "their Yes does", setups[3])
    kept = json.load(open(os.path.join(work, "data", "plasmallm", "test-setups.json")))
    check([os.path.basename(k) for k in kept] == ["alpha"] and kept[os.path.realpath(os.path.join(work, "alpha"))]["setup"]["program"] == "python3",
          "it's kept in the app's folder, by project", kept)
    check(not subprocess.run(["git", "-C", os.path.join(work, "alpha"), "status", "--porcelain", "--untracked-files=all"],
                             capture_output=True, text=True).stdout.count("??"), "nothing is written in the project")

    first, second, third, two, evil, last = runs[2:8]
    check("1 of 3 failed" in first and "app.py:2" in first and "expected 4, got 5" in first and "three" in first and "needs the sample files" in first,
          "the first run: the failure with its line and reason, and the skipped one", first)
    check("Newly failing" in second and second.index("one") < second.index("Already failing") < second.index("two >"),
          "the second: what is new, then what failed already", second)
    check("app.py" in second.split("Changed since the last run:")[-1], "and the files changed since the first", second)
    check("Fixed" in third and "one" in third.split("Fixed")[1].splitlines()[0], "the third says what was fixed", third)
    check("two" in two and "one" not in two.split("Full output")[0].replace("none", ""), "a named run is about that test only", two)
    check("--evil" in evil or "name" in evil.lower(), "a name that looks like an option is refused", evil)
    check("not run again" in last and "two" in last, "the last result again", last)
    check("the commands are the ones the user approved" in setups[4] and "SCRIPT ERROR" in setups[4], "a watched line is added without asking", setups[4])
    check("didn't allow" in setups[5], "a changed command the user refused changes nothing", setups[5])

    check("Still running after" in runs[8] and "Plasma LLM sends you the result" in runs[8], "a slow run answers that it still runs", runs[8])
    messages = re.findall(r"(?<!Steered: )\[From Plasma LLM\] The tests you started with run_tests have ended\. (.*?)(?=\n## |\n> |\Z)", alpha, re.S)
    check(len(messages) == 3, "three results came later (its own turn, into a turn, the user's Stop)", len(messages))
    check("not the user's message or approval" in messages[0] and "1 of 4 failed" in messages[0], "the first of them has the result", messages[0])
    check("Edited while they ran" in messages[0] and "app.py" in messages[0].split("Edited while they ran")[1],
          "and the file edited while they ran", messages[0])
    check("The user stopped the run" in messages[2], "the user's Stop is told as theirs", messages[2])
    stopped = [s for s in runs if "stopped" in s.lower()]
    check(stopped and "You have no tests running." in [r.strip() for r in runs],
          "the agent's own stop is answered with what was found, a second one with nothing to stop", runs[-4:])

    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\n## |\n> |\Z)", beta, re.S)
    named = [s for name, s in said if name == "run_tests"]
    check("passed" in named[0] and "3" in named[0], "beta: all passed", named[0])
    check("1 passed" in named[1] or "passed" in named[1], "beta: a named run doesn't wait for alpha's", named[1])
    check("Waiting for the tests of the tab alpha" in named[2], "beta: a whole run does, and says for whom", named[2])
    notes = [s for name, s in said if name == "notes_read"]
    check(re.search(r"- alpha: .*, tests running", notes[0]), "notes_read says whose tests run", notes[0])


if __name__ == "__main__":
    main()
