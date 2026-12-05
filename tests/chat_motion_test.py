#!/usr/bin/env python3
"""Tests the chat's animations headless, with the mock agent: new rows (your
message, thinking, the reply, tool and permission cards) ease in once, while
a reopened chat's rows and rows with "Show animations" off appear at once.

    python3 tests/chat_motion_test.py

Three runs of the real ChatPane via plasmallm-preview --qml, in a throwaway
home: a turn, the same chat reopened, and a turn with animations off.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# MODE: "live", "reopen" or "off". Each row is looked at 40 ms after it is
# added (or, when reopening, after the chat is shown), and again at the end.
HARNESS = """
import QtQuick
import QtQuick.Window
import io.github.plasmallm.backend
import "file:@UI@" as UI

Window {
    id: win
    width: 700; height: 600; visible: true
    readonly property string mode: "@MODE@"

    AgentSession {
        id: session
        command: "python3 @ROOT@/tests/mock_agent.py"
        workingDirectory: "@PROJECT@"
        resumeLastChat: win.mode === "reopen"
        onPermissionRequested: (key, title) => session.respondPermission(key, "allow")
        onStatusChanged: if (status === AgentSession.Ready) win.ready()
        onReplayingChanged: if (!replaying) shownLater.start()
    }
    UI.ChatPane {
        id: pane
        anchors.fill: parent
        session: session
        config: ({ showAnimations: win.mode !== "off", showThinking: true })
    }
    Component.onCompleted: session.start()

    property var list: null
    property int looked: 0
    property var eased: []
    property var plain: []
    property bool sent: false

    function find(item, test) {
        if (!item) return null;
        if (test(item)) return item;
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) { const r = find(d[i], test); if (r) return r; }
        return null;
    }
    function ready() {
        list = list || find(pane, o => ("stickToEnd" in o));
        if (win.mode === "reopen") return;
        if (!sent) { sent = true; session.sendPrompt("hello"); }
        else if (!session.busy) finish.start();
    }
    // Rows added since the last look: eased in if still faded 40 ms later.
    function look() {
        for (; looked < list.count; ++looked) {
            const row = list.itemAtIndex(looked);
            if (!row) { plain.push(looked + ":none"); continue; }
            (row.opacity < 0.95 ? eased : plain).push(looked + ":" + row.kind);
        }
    }
    Connections {
        target: win.list
        function onCountChanged() { if (!session.replaying) lookLater.restart(); }
    }
    Timer { id: lookLater; interval: 40; onTriggered: win.look() }
    Timer { id: shownLater; interval: 40; onTriggered: { win.look(); finish.start(); } }
    Timer {
        id: finish; interval: 800
        onTriggered: {
            win.look();
            let faded = [];
            for (let i = 0; i < win.list.count; ++i) {
                const row = win.list.itemAtIndex(i);
                if (row && row.opacity < 1) faded.push(i + ":" + row.kind);
            }
            console.log("RESULT rows=" + win.list.count + " eased=" + win.eased.join(",") + " plain=" + win.plain.join(",") + " faded=" + faded.join(","));
            Qt.quit();
        }
    }
}
"""

passed = 0


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def run(work, mode):
    project = os.path.join(work, "project")
    harness = os.path.join(work, f"harness-{mode}.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@UI@", os.path.join(ROOT, "package", "contents", "ui"))
                .replace("@ROOT@", ROOT).replace("@PROJECT@", project).replace("@MODE@", mode))
    env = dict(os.environ, HOME=work, XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               MOCK_ACP_STORE=os.path.join(work, "store.json"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    result = subprocess.run(["timeout", "40", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                             "--config", os.path.join(work, "preview.conf"), "--qml", harness],
                            env=env, capture_output=True, text=True, cwd=ROOT)
    log = result.stdout + result.stderr
    with open(os.path.join(work, f"{mode}.log"), "w") as f:
        f.write(log)
    errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    m = re.search(r"RESULT rows=(\d+) eased=(\S*) plain=(\S*) faded=(\S*)", log)
    if not m:
        raise AssertionError(f"the {mode} run gave no result (see {work}/{mode}.log)")
    split = lambda s: [x for x in s.split(",") if x]
    return int(m.group(1)), split(m.group(2)), split(m.group(3)), split(m.group(4)), errors


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-chatmotion-")
    project = os.path.join(work, "project")
    os.makedirs(project)
    with open(os.path.join(project, "README.md"), "w") as f:
        f.write("# Test project\n\nA small project.\n")
    with open(os.path.join(project, "hello.py"), "w") as f:
        f.write("def greet(name):\n    return name\n")
    try:
        print("A turn")
        rows, eased, plain, faded, errors = run(work, "live")
        kinds = {x.split(":")[1] for x in eased}
        check(rows >= 5, "the turn added rows", rows)
        check(not plain, "every new row eased in", plain)
        check({"user", "agent", "tool", "permission"} <= kinds, "your message, the reply, tool and permission cards", sorted(kinds))
        check(not faded, "and all were fully shown afterwards", faded)
        check(not errors, "no QML errors", errors[:5])
        # The app's notices, such as blast_radius's line after the edit.
        notices = sum(1 for x in eased if x.endswith(":notice"))

        print("The same chat reopened")
        rows2, eased, plain, faded, errors = run(work, "reopen")
        # Less the permission requests and the app's notices, which a saved
        # chat doesn't keep.
        check(rows2 >= rows - 1 - notices, "its rows are back", (rows2, rows, notices))
        check(not eased, "they appear at once", eased)
        check(not faded, "none left faded", faded)
        check(not errors, "no QML errors", errors[:5])

        print("Animations off")
        shutil.rmtree(os.path.join(work, "store.json"), ignore_errors=True)
        rows3, eased, plain, faded, errors = run(work, "off")
        check(rows3 >= 5 and not eased and not faded, "new rows appear at once", (rows3, eased, faded))
        check(not errors, "no QML errors", errors[:5])
    except AssertionError as e:
        print(f"FAILED after {passed} checks: {e}\nThe runs' folder: {work}")
        sys.exit(1)
    print(f"All {passed} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
