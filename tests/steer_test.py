#!/usr/bin/env python3
"""Tests, headless, a message sent while the agent works (TASKLIST item 41).

    python3 tests/steer_test.py

The real window runs with the mock agent in two tabs, driven by a harness
(plasmallm-preview --qml), in a throwaway home: alpha's agent takes
messages into its turn (ACP's steering, as Claude's adapter does), beta's
can't (MOCK_NO_STEERING).
1. While alpha works, Send and Stop are both there; a message goes into
   its turn, shown as "You – while it worked", and the turn goes on. A
   command waits instead, in the strip above the message box.
2. While beta works, messages wait there: one dropped, one taken back into
   the message box, and the rest sent together when the turn ends, shown
   then as the user's.
3. Alpha's chat reopened: the message sent into its turn is still marked.
The window is saved as steer.png (beta's waiting messages) and
steer-alpha.png (alpha's message in its turn) in the run's folder.
"""

import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHATS = {"alpha": "mock-alpha-chat", "beta": "mock-beta-chat"}
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property string clearedChat

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function tab(i) { return win.tabList[i]; }
    function s(i) { return tab(i).session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function working(i) { return s(i).status === AgentSession.Prompting; }
    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) find(d[i], test, found);
        return found;
    }
    function said(i, text) { return s(i).chat.transcript().indexOf(text) >= 0; }
    function count(i, text) { return s(i).chat.transcript().split(text).length - 1; }
    function composer(i) { return find(tab(i), it => it.attachments !== undefined && typeof it.setText === "function", [])[0]; }
    function input(i) { return find(composer(i), it => it.placeholderText !== undefined && it.cursorPosition !== undefined, [])[0]; }
    function button(i, text) { return find(composer(i), it => it.text === text && it.clicked !== undefined && it.visible, [])[0]; }
    function waitingId(i, text) { const m = s(i).waitingMessages.find(m => m.text === text); return m ? m.id : ""; }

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
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }

    function run() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(s(0).canSteer && !s(1).canSteer, "alpha's agent takes messages during a turn, beta's can't");
                win.showTab(0);
                check(button(0, "Send") !== undefined && button(0, "Stop") === undefined, "idle: Send, no Stop");
                s(0).sendPrompt("busy 30", []);
                s(1).sendPrompt("busy 3", []);
            } },
            { until: () => working(0) && working(1) && said(0, "Working for 30 seconds.") && said(1, "Working for 3 seconds."), then: () => {
                check(button(0, "Send") !== undefined && button(0, "Stop") !== undefined, "working: Send and Stop both");
                check(input(0).placeholderText.indexOf("while it works") >= 0, "the message box says it can be told something: " + input(0).placeholderText);
                check(input(1).placeholderText.indexOf("sent when the turn ends") >= 0, "beta's says it waits: " + input(1).placeholderText);
                // Typed and sent with Enter's function, as the user does.
                composer(0).setText("Also look at the README");
                composer(0).send();
                check(input(0).text === "", "the message box is emptied");
                check(said(0, "## You (while it worked)\n\nAlso look at the README"), "shown at once, marked as sent while it worked");
                check(s(0).waitingMessages.length === 0, "nothing waits");
                // A command waits, even for an agent that takes messages.
                check(s(0).sendPrompt("/mock-command", []) && s(0).waitingMessages.length === 1, "a command waits for the turn to end");
                s(0).dropWaiting(s(0).waitingMessages[0].id);
                check(s(0).waitingMessages.length === 0, "and can be dropped");
                // Beta: three wait; one dropped, one taken back.
                win.showTab(1);
                check(s(1).sendPrompt("say Then write the tests", []) && s(1).sendPrompt("Drop me", []) && s(1).sendPrompt("Change me", []),
                      "beta takes three messages meanwhile");
                check(s(1).waitingMessages.length === 3 && !said(1, "say Then write the tests"), "they wait, out of the chat");
                const strip = find(composer(1), it => typeof it.text === "string" && it.text.indexOf("Waiting for the turn to end: ") === 0 && it.visible, []);
                check(strip.length === 3 && strip[0].text === "Waiting for the turn to end: say Then write the tests",
                      "listed above the message box: " + strip.map(l => l.text));
                s(1).dropWaiting(waitingId(1, "Drop me"));
                s(1).takeBackWaiting(waitingId(1, "Change me"));
                check(s(1).waitingMessages.length === 1 && input(1).text === "Change me", "one dropped, one back in the message box");
                win.contentItem.grabToImage(r => r.saveToFile("@WORK@/steer.png"));
            } },
            { until: () => said(0, "Steered: Also look at the README"), then: () => {
                check(working(0), "alpha read it in its turn, and goes on");
                check(count(0, "Also look at the README") === 2, "shown once, and the mock's answer");
                win.showTab(0);
            } },
            { then: () => {
                win.contentItem.grabToImage(r => r.saveToFile("@WORK@/steer-alpha.png"));
            } },
            { until: () => said(1, "Done working.") && said(1, "## You\n\nsay Then write the tests"), then: () => {
                check(s(1).waitingMessages.length === 0, "beta's turn ended: the waiting message went");
                const t = s(1).chat.transcript();
                check(t.indexOf("Done working.") < t.indexOf("## You\n\nsay Then write the tests"), "shown after the turn's end, as the user's");
                check(count(1, "Drop me") === 0 && count(1, "## You\n\nChange me") === 0, "not the dropped one, nor the one taken back");
            } },
            { until: () => ready(1) && said(1, "## Agent\n\nThen write the tests"), then: () => {
                check(true, "and the agent answered it in a turn of its own");
                s(0).cancel();
            } },
            { until: () => ready(0), then: () => {
                s(0).loadSession(s(0).sessionId);
            } },
            { until: () => ready(0) && said(0, "Working for 30 seconds."), then: () => {
                check(said(0, "## You (while it worked)\n\nAlso look at the README"), "reopened, alpha's chat still marks it: " + s(0).chat.transcript().slice(-400));
                check(count(0, "## You\n\nbusy 30") === 1, "and the prompt before it isn't");
                // Claude's adapter from 0.119 refuses a typed /clear: it's a new chat here.
                root.clearedChat = s(1).sessionId;
                composer(1).setText("/clear");
                composer(1).send();
                check(input(1).text === "", "a typed /clear empties the message box");
            } },
            { until: () => ready(1) && s(1).sessionId !== "" && s(1).sessionId !== root.clearedChat, then: () => {
                check(!said(1, "/clear") && !said(1, "Then write the tests"), "and starts a new chat, instead of going to the agent");
                Qt.quit();
            } },
        ];
    }
}
"""


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-steer-")
    store = {"sessions": {}}
    tabs = []
    for name, chat in CHATS.items():
        folder = os.path.join(work, name)
        os.makedirs(folder)
        store["sessions"][chat] = {"cwd": folder, "title": f"Work on {name}", "updatedAt": "2026-11-28T16:00:00.000Z", "updates": [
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
               MOCK_NO_STEERING=os.path.join(work, "beta"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work))
    log = os.path.join(work, "window.log")
    try:
        with open(log, "w") as out:
            code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                                   "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                                   "--qml", harness],
                                  env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
        with open(log, errors="replace") as f:
            text = f.read()
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(status == "ok", what)
        errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors or timeouts", errors[:5])
        check(code == 0, "the window ended normally", code)
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The window: {work}/steer.png")


if __name__ == "__main__":
    main()
