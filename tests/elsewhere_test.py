#!/usr/bin/env python3
"""Tests, headless, that the laptop never starts a second Claude on a chat
another Claude has open (src/livesessions.*): reopening the folder's last chat
at start, and History's question. (Phone access's side is in phone_test.py.)

    python3 tests/elsewhere_test.py

It runs the real HistoryView with the mock agent via plasmallm-preview --qml,
in a throwaway home. A fake ~/.claude/sessions (CLAUDE_CONFIG_DIR) says a
sleeping process is a Claude in tmux window 3 with the saved chat open
(tests/fake_tmux.py knows that window's number). The
History question is saved as a screenshot, history.png in the run's folder.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAVED = "mock-saved-chat"

# Steps: open the saved chat (an explicit load isn't checked), restart the
# agent so it reopens the last chat by itself (it must not: a new chat), then
# pick the saved chat in History (the question), then "Close It There and
# Open Here".
HARNESS = """
import QtQuick
import QtQuick.Window
import io.github.plasmallm.backend
import "file:@UI@" as UI

Window {
    id: win
    width: 460; height: 420; visible: true
    property int step: 0

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    Component.onCompleted: session.start()

    AgentSession {
        id: session
        command: "python3 @ROOT@/tests/mock_agent.py"
        workingDirectory: "@PROJECT@"
        resumeLastChat: true
        onStatusChanged: if (status === AgentSession.Ready) win.ready()
    }
    UI.HistoryView {
        id: history
        anchors.fill: parent
        session: session
    }

    function ready() {
        if (step === 0 && session.sessionId.length === 0) {
            return;
        }
        if (step === 0) {
            step = 1;
            session.loadSession("@SAVED@");
        } else if (step === 1 && session.sessionId === "@SAVED@") {
            check(true, "an explicit load opens it");
            step = 2;
            session.stop();
            session.startChat();
        } else if (step === 2 && session.sessionId.length > 0) {
            check(session.sessionId !== "@SAVED@", "at start, the last chat isn't reopened while another Claude has it");
            step = 3;
            history.active = true;
            poll.start();
        } else if (step === 4 && session.sessionId === "@SAVED@") {
            check(true, "Close It There and Open Here opens it");
            console.log("DONE");
            Qt.quit();
        }
    }

    // Waits for History's list, then picks the saved chat.
    Timer {
        id: poll
        interval: 200; repeat: true
        onTriggered: {
            const row = history.rows.find(r => r.sessionId === "@SAVED@");
            if (!row) return;
            stop();
            check(row.openElsewhere, "History marks it as open in another Claude");
            history.open(row);
            check(history.confirmId === "@SAVED@", "picking it asks first");
            check(history.confirmInfo.describe === "terminal Claude, in tmux window 3, reachable from the Claude app"
                  && history.confirmInfo.busy === false, "naming where it's open: " + history.confirmInfo.describe);
            shoot.start();
        }
    }
    Timer {
        id: shoot
        interval: 400
        onTriggered: history.grabToImage(r => {
            r.saveToFile("@WORK@/history.png");
            win.step = 4;
            history.takeOver(history.rows.find(r => r.sessionId === "@SAVED@"));
        })
    }
    Timer { interval: 30000; running: true; onTriggered: { console.log("TIMEOUT at step " + win.step); Qt.quit(); } }
}
"""

passed = 0


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def proc_start(pid):
    with open(f"/proc/{pid}/stat") as f:
        return f.read().rsplit(")", 1)[1].split()[19]


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-elsewhere-")
    project = os.path.join(work, "project")
    sessions = os.path.join(work, "claude", "sessions")
    os.makedirs(project)
    os.makedirs(sessions)
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {SAVED: {"cwd": project, "title": "Roll some dice", "updatedAt": "2026-11-25T16:00:00.000Z", "updates": [
            {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Roll some dice"}},
            {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Rolled a 17."}}]}}}, f)
    other = subprocess.Popen(["sleep", "600"])
    with open(os.path.join(sessions, f"{other.pid}.json"), "w") as f:
        json.dump({"pid": other.pid, "procStart": proc_start(other.pid), "sessionId": SAVED, "cwd": project,
                   "name": "terminal Claude", "status": "idle", "tmux": "claude:@1.%6", "bridgeSessionId": "session_test"}, f)
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@UI@", os.path.join(ROOT, "package", "contents", "ui")).replace("@ROOT@", ROOT)
                .replace("@PROJECT@", project).replace("@SAVED@", SAVED).replace("@WORK@", work))
    env = dict(os.environ, HOME=work, XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               MOCK_ACP_STORE=os.path.join(work, "store.json"), CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    try:
        result = subprocess.run(["timeout", "60", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                                 "--config", os.path.join(work, "preview.conf"), "--qml", harness],
                                env=env, capture_output=True, text=True, cwd=ROOT)
        log = result.stdout + result.stderr
        with open(os.path.join(work, "run.log"), "w") as f:
            f.write(log)
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", log):
            check(status == "ok", what)
        check("DONE" in log, "the run finished", re.findall(r"TIMEOUT.*", log))
        try:
            code = other.wait(5)
        except subprocess.TimeoutExpired:
            code = None
        check(code == -15, "the other Claude was asked to end (SIGTERM)", code)
        errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors", errors[:5])
    except AssertionError as e:
        print(f"FAILED after {passed} checks: {e}\nThe run's folder: {work}")
        other.kill()
        sys.exit(1)
    print(f"All {passed} checks passed. The question: {work}/history.png")


if __name__ == "__main__":
    main()
