#!/usr/bin/env python3
"""Tests, headless, the user's scheduled restart of the window (AdminRestart,
/restart): the agents are told first, and those it cuts carry on after it.

    python3 tests/restart_test.py

The real window runs with the mock agent in three tabs, driven by a harness
(plasmallm-preview --qml), in a throwaway home, with the time ten times as
fast (PLASMALLM_ADMIN_RESTART_SPEED) and a fake cmake on PATH:
1. /restart while beta works: the build fails, so it's called off, and the
   agents hear so (beta in the middle of its turn); then started and called
   off by the user; then the full countdown of 2 minutes: alpha (idle) gets
   the first warning as a new turn, beta (working, its adapter takes
   messages during a turn) every warning in the middle of its turn, gamma
   (working, its adapter can't) the first one when its turn ends; the idle
   ones aren't woken for the later ones (1 minute, "39 seconds", "19
   seconds"); then the build again, and the restart, which cuts beta's turn;
2. the window started again (--admin-restart): every tab's chat back, and
   only beta told to carry on.
The countdown is saved as restart.png in the run's folder.
"""

import json
import os
import re
import stat
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHATS = {"alpha": "mock-alpha-chat", "beta": "mock-beta-chat", "gamma": "mock-gamma-chat"}
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property var marks: ({})

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function tab(i) { return win.tabList[i]; }
    function ready(i) { return win.tabList.length > i && tab(i).session.status === AgentSession.Ready && tab(i).session.sessionId.length > 0 && !tab(i).session.replaying; }
    function working(i) { return tab(i).session.status === AgentSession.Prompting; }
    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) find(d[i], test, found);
        return found;
    }
    function count(i, text) { return tab(i).session.chat.transcript().split(text).length - 1; }
    // How often each tab's chat says `text` now, to compare with later.
    function mark(name, text) { marks[name] = [0, 1, 2].map(i => count(i, text)); }
    function since(name, text) { return [0, 1, 2].map(i => count(i, text) - marks[name][i]); }
    property var restart: win ? win.adminRestart : null

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = @STAGE@ === 1 ? countdown() : afterRestart();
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
    Timer { interval: 100000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }

    readonly property string first: "Plasma LLM restarts in 2 minutes"
    readonly property var later: ({ minute: "Plasma LLM restarts soon: in 1 minute", s39: "Plasma LLM restarts in 39 seconds",
                                    s19: "Plasma LLM restarts in 19 seconds" })
    readonly property string safe: "Please get to a safe place to stop and make any needed memory or recordings of your work."

    function countdown() {
        return [
            { until: () => ready(0) && ready(1) && ready(2), then: () => {
                check(["alpha", "beta", "gamma"].every((name, i) => tab(i).projectName === name), "three tabs: alpha, beta, gamma");
                check(!restart.active, "no restart scheduled at first");
                tab(1).session.sendPrompt("busy 60", []);
            } },
            // /restart in beta's message box, while beta works: the first build fails.
            { until: () => working(1), then: () => {
                mark("a", "");
                tab(1).session.requestAdminRestart("2");
                check(restart.active, "/restart schedules a restart");
            } },
            { until: () => !restart.active && restart.failure.length > 0, then: () => {
                check(restart.failure.indexOf("error: the build broke") >= 0, "a failed build calls it off, with the build's output: " + restart.failure);
            } },
            { until: () => count(1, "Steered: [From Plasma LLM] The restart of Plasma LLM is called off: Plasma LLM's build failed") === 1, then: () => {
                check(count(1, "Steered: [From Plasma LLM] " + first) === 1, "beta, working, got the warning in the middle of its turn");
                check(working(1), "and is still working");
                check(true, "and hears it's called off, as the build failed");
            } },
            { until: () => ready(0) && ready(2) && count(0, "Noted, saving my work.") === 1 && count(2, "Noted, saving my work.") === 1, then: () => {
                check(count(0, "## You\n\n[From Plasma LLM] " + first) === 1 && count(2, "## You\n\n[From Plasma LLM] " + first) === 1,
                      "alpha and gamma, idle, got it as a new turn");
                check(count(0, "called off") === 0 && count(2, "called off") === 0, "and aren't woken to hear it's called off");
                check(count(0, safe) === 1, "the warning asks for a safe place to stop");
                restart.clearFailure();
                // Scheduled again, and called off by the user.
                check(restart.start(2), "scheduled again");
                check(!restart.start(2), "only one at a time");
            } },
            { until: () => count(1, "Steered: [From Plasma LLM] " + first) === 2, then: () => {
                tab(1).session.requestAdminRestart("cancel");
                check(!restart.active, "/restart cancel calls it off");
            } },
            { until: () => count(1, "Steered: [From Plasma LLM] The restart of Plasma LLM is called off: the user called it off") === 1, then: () => {
                check(true, "beta hears the user called it off");
                tab(1).session.cancel();
            } },
            { until: () => ready(0) && ready(1) && ready(2), then: () => {
                // The full countdown: alpha idle, beta and gamma working.
                tab(1).session.sendPrompt("busy 60", []);
                tab(2).session.sendPrompt("busy 2", []);
            } },
            { until: () => working(1) && working(2), then: () => {
                mark("c", first);
                for (const key in later) mark(key, later[key]);
                check(restart.start(2), "the full countdown starts");
                check(restart.secondsLeft === 120, "2 minutes left: " + restart.secondsLeft);
            } },
            { until: () => since("c", first)[1] >= 2, then: () => {
                check(count(1, "Steered: [From Plasma LLM] " + first) === 3, "beta gets the first warning in its turn");
                check(working(2) && since("c", first)[2] === 0, "gamma, whose adapter can't take it now, doesn't get it during its turn");
            } },
            { until: () => since("c", first)[2] === 1 && ready(2), then: () => {
                check(true, "gamma gets it once its turn ends");
                check(since("c", first)[0] === 1, "alpha got it as a new turn");
            } },
            { until: () => restart.secondsLeft <= 55, then: () => {
                const strip = find(win.contentItem, o => o.item && ("restart" in o.item) && ("motion" in o.item), [])[0];
                check(strip && strip.visible && strip.height > 20 && strip.item.text.indexOf("Plasma LLM restarts in 0:5") === 0,
                      "the window shows the countdown: " + (strip ? strip.item.text : "none"));
                win.contentItem.grabToImage(r => r.saveToFile("@WORK@/restart.png"));
            } },
            { until: () => since("minute", later.minute)[1] >= 2 },
            { until: () => since("s39", later.s39)[1] >= 2 },
            { until: () => since("s19", later.s19)[1] >= 2, then: () => {
                check(count(1, "Steered: [From Plasma LLM] " + later.minute) === 1, "beta: soon, in 1 minute");
                check(count(1, "Steered: [From Plasma LLM] " + later.s39) === 1, "beta: at 40 seconds, 39 seconds left");
                check(count(1, "Steered: [From Plasma LLM] " + later.s19) === 1, "beta: at 20 seconds, 19 seconds left");
                check(count(1, safe) >= 6, "each asks for a safe place to stop");
                const late = Object.keys(later).map(key => since(key, later[key]));
                check(late.every(n => n[0] === 0 && n[2] === 0), "the idle ones aren't woken for the later warnings: " + JSON.stringify(late));
            } },
            { until: () => win.adminRestarted, then: () => {
                check(win.cutTabs.length === 1 && win.cutTabs[0] === tab(1), "the restart cuts beta's turn only");
                say("restarting");
            } },
        ];
    }

    function afterRestart() {
        const back = "[From Plasma LLM] Plasma LLM restarted, as the user scheduled";
        return [
            { until: () => ready(0) && ready(1) && ready(2), then: () => {
                check(["alpha", "beta", "gamma"].every((name, i) => tab(i).session.sessionId === "mock-" + name + "-chat"),
                      "every tab's chat is back");
            } },
            { until: () => count(1, back) === 1 && ready(1) && count(1, "Noted, saving my work.") > 0, then: () => {
                check(true, "beta, whose turn was cut, is told to carry on");
                root.marks.wait = Date.now();
            } },
            { until: () => Date.now() - root.marks.wait > 1500, then: () => {
                check(count(0, back) === 0 && count(2, back) === 0, "alpha and gamma, which had finished, aren't");
                check(!restart.active && restart.failure.length === 0, "no restart on its way");
                say("done");
                Qt.quit();
            } },
        ];
    }
}
"""

FAKE_CMAKE = """#!/bin/sh
# A stand-in for cmake --build: the first build fails.
log="@WORK@/cmake.log"
calls=$(cat "$log" 2>/dev/null | wc -l)
echo "$*" >> "$log"
if [ "$calls" -eq 0 ]; then
    echo "[1/2] Building CXX object src/thing.cpp.o"
    echo "error: the build broke"
    exit 1
fi
sleep 0.3
echo "ninja: no work to do."
"""


def run_stage(work, stage, args, env):
    harness = os.path.join(work, f"harness{stage}.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@STAGE@", str(stage)).replace("@ROOT@", ROOT).replace("@WORK@", work))
    log = os.path.join(work, f"stage{stage}.log")
    with open(log, "w") as out:
        code = subprocess.run(["timeout", "150", pt.PREVIEW, "--config", os.path.join(work, "preview.conf"), "--verbose",
                               "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                               "--qml", harness] + args,
                              env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors or timeouts", errors[:5])
    check(code == 0, "the window ended normally", code)
    return text


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-restart-")
    bin_dir = os.path.join(work, "bin")
    os.makedirs(bin_dir)
    cmake = os.path.join(bin_dir, "cmake")
    with open(cmake, "w") as f:
        f.write(FAKE_CMAKE.replace("@WORK@", work))
    os.chmod(cmake, os.stat(cmake).st_mode | stat.S_IXUSR)
    store = {"sessions": {}}
    tabs = []
    for name, chat in CHATS.items():
        folder = os.path.join(work, name)
        os.makedirs(folder)
        store["sessions"][chat] = {"cwd": folder, "title": f"Work on {name}", "updatedAt": "2026-11-26T16:00:00.000Z", "updates": [
            {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": f"Work on {name}"}}]}
        tabs.append({"folder": folder, "chatId": chat, "title": f"Work on {name}"})
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump(store, f)
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=1\ntabs={json.dumps(json.dumps(tabs))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PATH=bin_dir + os.pathsep + os.environ.get("PATH", ""),
               MOCK_NO_STEERING=os.path.join(work, "gamma"), PLASMALLM_ADMIN_RESTART_SPEED="10",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    try:
        print("The countdown")
        text = run_stage(work, 1, [], env)
        check("STEP restarting" in text, "the time ran out")
        check("PREVIEW restarting as the user scheduled; cut: beta" in text, "and the window quit for the restart")
        with open(os.path.join(work, "cmake.log")) as f:
            builds = f.read().splitlines()
        check(len(builds) == 4 and all(b.startswith("--build ") and " -j " in b for b in builds),
              "built at each start and again at the end, leaving threads free", builds)
        with open(config) as f:
            saved = json.loads(json.loads(re.search(r"^tabs=(.*)$", f.read(), re.M).group(1)))
        check([t.get("interrupted", False) for t in saved] == [False, True, False], "the tabs are saved, beta's as cut", saved)

        print("After the restart")
        text = run_stage(work, 2, ["--admin-restart"], env)
        check("STEP done" in text, "the run finished")
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The countdown: {work}/restart.png")


if __name__ == "__main__":
    main()
