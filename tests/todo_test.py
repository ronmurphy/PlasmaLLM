#!/usr/bin/env python3
"""Tests the To do tab's list and its animations headless: hiding and showing
the done items (scattered rows, and a heading whose items are all done), and
ticking an item with Hide done on. Checks the rows after each step, and that
the removed rows are still there just after (sliding away), which Qt stops
doing when the list is reset or changes size at that moment. And that a row
that changes height while rows fade in doesn't leave the rows below it where
they were (Qt keeps a row where its animation started).

    python3 tests/todo_test.py

Runs the real TodoView in a small window (so the list needs a scrollbar until
the done items are hidden), via plasmallm-preview --qml, in a throwaway home.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

TASKLIST = """# To do

## Now
- [ ] **1. Make the coffee**: grind the beans, warm the cup, pour the water slowly over the grounds, then wait four minutes
- [x] **2. Done one**
- [ ] **3. Feed the cat**
- [x] **4. Done two**
- [x] **5. Done three**
- [ ] **6. Water the plants**

## All done here
- [x] **7. Done four**

## Later
- [ ] **8. Read a book**
- [x] **9. Done five**
"""

# Each step runs, then the checks after it run 60 ms later (rows still
# sliding) and 1.2 s later (all settled). Rows are written as the first two
# characters of their text: "No" for the heading "Now", "1." for item 1.
HARNESS = """
import QtQuick
import QtQuick.Window
import io.github.plasmallm.backend
import "file:@UI@" as UI

Window {
    id: win
    width: 360; height: 330; visible: true
    AgentSession { id: session; workingDirectory: "@PROJECT@" }
    UI.TodoView { id: view; anchors.fill: parent; session: session }

    property var todo: null
    property var list: null
    property int step: 0

    function find(item, test) {
        if (!item) return null;
        if (test(item)) return item;
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) { const r = find(d[i], test); if (r) return r; }
        return null;
    }
    function label(row) { return String(row.text).replace(/\\*\\*/g, "").slice(0, 2).trim(); }
    function rows() {
        let s = [];
        for (let i = 0; i < list.count; ++i) { const it = list.itemAtIndex(i); s.push(it ? label(it) : "?"); }
        return s.join(" ");
    }
    // Rows the list has removed but still shows (in their remove animation).
    function leaving() {
        let s = [];
        const k = list.contentItem.children;
        for (let i = 0; i < k.length; ++i) if (("ticked" in k[i]) && k[i].index < 0) s.push(label(k[i]));
        return s.join(" ");
    }
    // Rows that don't start where the one above them ends.
    function misplaced() {
        let s = [];
        for (let i = 1; i < list.count; ++i) {
            const a = list.itemAtIndex(i - 1), b = list.itemAtIndex(i);
            if (a && b && Math.abs(b.y - (a.y + a.height)) > 0.5) s.push(label(b) + " at " + b.y + " instead of " + (a.y + a.height));
        }
        return s.join(", ");
    }
    property real firstHeight: 0
    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok ? "" : ": " + detail)); }
    function tick(name) {
        for (let i = 0; i < list.count; ++i) {
            const it = list.itemAtIndex(i);
            if (it && label(it) === name) {
                // What the checkbox does when clicked.
                const message = todo.setDone(i, true);
                it.ticked = !message;
                return;
            }
        }
        check(false, "tick " + name, "not found");
    }

    readonly property var steps: [
        { run: () => {},
          soon: () => {},
          later: () => check(rows() === "No 1. 2. 3. 4. 5. 6. Al 7. La 8. 9.", "all rows at first", rows()) },
        { run: () => { todo.hideDone = true; },
          // Only rows in sight are animated; the last ones are below the window.
          soon: () => check(leaving().startsWith("2. 4. 5. Al 7."), "hiding the done items slides them away (with the emptied heading)", leaving()),
          later: () => { check(rows() === "No 1. 3. 6. La 8.", "then only the open items are left", rows());
                         check(leaving() === "", "and the slid rows are gone", leaving()); } },
        { run: () => tick("3."),
          soon: () => check(leaving() === "3.", "a ticked item slides away", leaving()),
          later: () => { check(rows() === "No 1. 6. La 8.", "and leaves the list", rows());
                         check(view.lastChangeShown, "the Ticked / Undo strip shows after the slide", view.lastChangeShown); } },
        { run: () => { todo.hideDone = false; },
          soon: () => check(leaving() === "", "showing them again removes nothing", leaving()),
          later: () => check(rows() === "No 1. 2. 3. 4. 5. 6. Al 7. La 8. 9.", "the done items are back in their places", rows()) },
        { run: () => { todo.hideDone = true; },
          soon: () => {},
          later: () => check(rows() === "No 1. 6. La 8.", "hidden again", rows()) },
        // Item 1 rewraps to more lines while the done items fade in.
        { run: () => { win.firstHeight = list.itemAtIndex(1).height; todo.hideDone = false; },
          soon: () => { win.width = 250; },
          later: () => { check(list.itemAtIndex(1).height > win.firstHeight, "a narrower list makes item 1 taller", list.itemAtIndex(1).height + " <= " + win.firstHeight);
                         check(misplaced() === "", "each row starts where the one above ends, though one grew while they faded in", misplaced()); } },
        { run: () => { view.animate = false; todo.hideDone = true; },
          soon: () => check(leaving() === "", "with animations off, rows go at once", leaving()),
          later: () => check(rows() === "No 1. 6. La 8.", "and the list is right", rows()) },
    ]

    Timer {
        id: runner; interval: 1000; running: true
        onTriggered: {
            if (!win.todo) {
                win.todo = win.find(view, o => ("hideDone" in o) && ("doneCount" in o));
                win.list = win.find(view, o => ("rowWidth" in o));
            }
            win.steps[win.step].run();
            soon.start();
        }
    }
    Timer { id: soon; interval: 60; onTriggered: { win.steps[win.step].soon(); later.start(); } }
    Timer {
        id: later; interval: 1140
        onTriggered: {
            win.steps[win.step].later();
            if (++win.step < win.steps.length) { runner.interval = 10; runner.start(); }
            else { console.log("CHECK done"); Qt.quit(); }
        }
    }
}
"""


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-todo-")
    project = os.path.join(work, "project")
    os.makedirs(project)
    with open(os.path.join(project, "TASKLIST.md"), "w") as f:
        f.write(TASKLIST)
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@UI@", os.path.join(ROOT, "package", "contents", "ui")).replace("@PROJECT@", project))
    env = dict(os.environ, HOME=work, XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    result = subprocess.run(["timeout", "40", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                             "--config", os.path.join(work, "preview.conf"), "--qml", harness],
                            env=env, capture_output=True, text=True, cwd=ROOT)
    log = result.stdout + result.stderr
    checks = re.findall(r"CHECK (ok|FAIL) (.*)", log)
    errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    for status, what in checks:
        print(f"  {status:4} {what}")
    failed = [what for status, what in checks if status == "FAIL"]
    if errors:
        print("QML errors:\n  " + "\n  ".join(errors[:10]))
    if failed or errors or "CHECK done" not in log or not checks:
        print(f"FAILED; the run's folder: {work}")
        sys.exit(1)
    print(f"All {len(checks)} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
