#!/usr/bin/env python3
"""Tests the Journal side tab (package/contents/ui/JournalView.qml, TASKLIST
item 59) headless: this project's entries by day, newest first ("Today, …",
"Yesterday"); a search by words; every project's, each with its project; an
entry appended to a day's file on disk shows by itself (the journal's file
watcher), and an older day's file edited too (files are kept in memory while
unchanged); a drag on an entry's text selects it, and a click asks for the
entry's day file at its heading's line; a page at a time, with a button for
the next; entries as Markdown (raw HTML escaped, lists indented less, a long
one cut between two lines); and a search with no match says so.

    python3 tests/journal_view_test.py

Runs the real JournalView via plasmallm-preview --qml, in a throwaway home,
with journal files written beforehand (the project is a git repository, so
its journal is keyed by its first commit).
"""

import datetime
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

HARNESS = """
import QtQuick
import QtQuick.Window
import QtTest
import io.github.plasmallm.backend
import "file:@UI@" as UI

Window {
    id: win
    width: 420; height: 520; visible: true
    AgentSession { id: session; workingDirectory: "@PROJECT@" }
    UI.JournalView { id: view; anchors.fill: parent; session: session; active: true
                     onOpenRequested: (path, line) => { win.opened = path; win.openedLine = line; } }

    // Its mouse clicks and drags (it runs no tests itself).
    TestCase { id: mouse; when: false }

    property string opened
    property int openedLine: 0
    property int step: 0

    function find(item, test) {
        if (!item) return null;
        if (test(item)) return item;
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) { const r = find(d[i], test); if (r) return r; }
        return null;
    }
    function rows() { return view.rows.map(r => r.type === "day" ? "[" + r.label + "]" : r.type === "pins" ? "[pins]"
                                            : r.type === "pin" ? "#" + r.number : r.time).join(" "); }
    function sentLabel() { const l = find(list(), o => o.objectName === "journalPinsSent"); return l ? l.text : ""; }
    function ticks() { return findAll(list(), o => o.objectName === "journalPinTick" && o.visible); }
    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok ? "" : ": " + detail)); }
    function search(text) { win.find(view, o => ("placeholderText" in o)).text = text; }
    function list() { return find(view, o => o.objectName === "journalList"); }
    function placeholder() { return find(view, o => ("explanation" in o) && ("icon" in o)); }
    function shown(o) { return o.getText(0, o.length).replace(new RegExp("[\\u2028\\u2029]", "g"), "\\n"); }
    function entryText(words) { return findAll(list(), o => o.objectName === "journalText" && shown(o).indexOf(words) >= 0)[0]; }
    function more() { return find(list(), o => o.objectName === "journalMore"); }
    function findAll(item, test, out) {
        out = out || [];
        if (!item) return out;
        if (test(item)) out.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) findAll(d[i], test, out);
        return out;
    }

    readonly property var steps: [
        { run: () => {},
          later: () => { check(rows() === "[@TODAY@] 18:52 18:52 09:15 [Yesterday] 21:40", "this project's entries, by day, newest first", rows());
                         check(list().count === 6, "all of them in the list", list().count);
                         check(view.rows[1].source === "tab alpha 2 · Claude" && view.rows[1].text === "Same minute, written later."
                               && view.rows[2].text.startsWith("Panel built."),
                               "each with its tab, agent and text; of one minute, the later first", JSON.stringify(view.rows.slice(1, 3)));
                         const md = entryText("recap built");
                         const text = md ? shown(md) : "";
                         check(view.markdown(view.rows[5].text).startsWith("**Done**\n\n") && text.startsWith("Done\n")
                               && text.indexOf("named <date time> bold and <x>.") >= 0 && text.indexOf("\\\\") < 0 && text.indexOf("#") < 0,
                               "as Markdown: its heading a bold line, raw HTML escaped, not in code", JSON.stringify(text));
                         const cut = findAll(list(), o => o.objectName === "journalCut" && o.visible);
                         const box = md ? md.parent.height : 0;
                         check(cut.length === 1 && box < md.implicitHeight
                               && md.positionToRectangle(md.positionAt(0, box + 1)).y >= box - 1,
                               "a long one shows its first lines, cut between two, and fades out", cut.length + " " + box);
                         const item = md ? md.positionToRectangle(text.indexOf("step 1")) : null;
                         check(item && item.x > 0 && item.x < 30, "its lists indented less than Qt's 40 px", item && item.x); } },
        { run: () => search("PANEL next"),
          later: () => check(rows() === "[@TODAY@] 18:52" && view.rows[1].text.startsWith("Panel built."), "a search by words, any case", rows()) },
        { run: () => { search(""); view.allProjects = true; },
          later: () => { check(rows() === "[@TODAY@] 18:52 18:52 09:15 [Yesterday] 21:40 10:00", "every project's entries", rows());
                         const other = view.rows.find(r => r.project === "beta");
                         check(other && other.time === "10:00", "with the other project's", JSON.stringify(other)); } },
        { run: () => { view.allProjects = false; console.log("STEP write"); },
          later: () => { check(rows() === "[@TODAY@] 20:05 18:52 18:52 09:15 [Yesterday] 21:40",
                               "an entry added to the day's file on disk shows by itself", rows());
                         check(view.rows[6].text.indexOf("The RECAP built") >= 0,
                               "and an older day's file edited (read again, though kept in memory)", view.rows[6].text.slice(0, 40)); } },
        // A drag on the 09:15 entry's text selects it; a click shows the entry.
        { run: () => mouse.mouseDrag(entryText("Recap setting done."), 2, 5, 80, 0),
          later: () => check(entryText("Recap setting done.").selectedText !== "" && win.opened === "",
                             "a drag on its text selects, to copy", entryText("Recap setting done.").selectedText + " | " + win.opened) },
        { run: () => mouse.mouseClick(entryText("Recap setting done."), 5, 5),
          later: () => check(win.opened.endsWith("/@TODAYFILE@") && win.openedLine === @LINE@, "a click asks for its day's file at its heading", win.opened + ":" + win.openedLine) },
        // A page at a time (300 in the app; 2 here), then "Show more".
        { run: () => { view.pageSize = 2; view.restart(); },
          later: () => check(rows() === "[@TODAY@] 20:05 18:52" && more().visible && more().text === "Show 2 Older Entries",
                             "a page at a time, then a button for the next", rows() + " | " + more().visible + " " + more().text) },
        { run: () => more().clicked(),
          later: () => check(rows() === "[@TODAY@] 20:05 18:52 18:52 09:15" && more().text === "Show 1 Older Entry",
                             "it shows the next page", rows() + " | " + more().text) },
        { run: () => more().clicked(),
          later: () => check(rows() === "[@TODAY@] 20:05 18:52 18:52 09:15 [Yesterday] 21:40" && !more().visible,
                             "until none is left, and goes", rows() + " | " + more().visible) },
        { run: () => search("zebra"),
          later: () => check(list().count === 0 && placeholder().visible && placeholder().text.indexOf("zebra") >= 0,
                             "no match: says so", list().count + " " + placeholder().text) },
        // Pinned notes (item 64): the journal's pinned.md, written on disk now.
        { run: () => { search(""); view.pageSize = 300; view.restart(); console.log("STEP pins"); },
          later: () => { check(rows().startsWith("[pins] #1 #2 #3 [@TODAY@] 20:05"), "the pinned notes first, in the file's order", rows());
                         check(sentLabel() === "2 of 3 sent · about 8 tokens", "what's sent, and about how much", sentLabel());
                         const boxes = ticks();
                         check(boxes.length === 3 && boxes[0].checked && !boxes[1].checked && boxes[2].checked,
                               "each with its tick box", boxes.map(b => b.checked).join());
                         check(view.pinHeading(view.rows[1]).startsWith("#1 · 1 Dec 10:00 · tab alpha · Claude"),
                               "its number, when and by whom", view.pinHeading(view.rows[1])); } },
        { run: () => mouse.mouseClick(ticks()[1]),
          later: () => check(view.pinData.pins[1].ticked && sentLabel().startsWith("3 of 3 sent"), "a click ticks one, in the file",
                             JSON.stringify(view.pinData.pins[1]) + " " + sentLabel()) },
        { run: () => search("FRIDAY"),
          later: () => check(rows() === "[pins] #2", "a search finds notes too", rows()) },
        { run: () => { search(""); view.allProjects = true; },
          later: () => check(rows().indexOf("[pins]") < 0, "every project's journal: no pinned notes (they're each project's)", rows()) },
        { run: () => { view.allProjects = false; view.pinsFolded = true; },
          later: () => check(rows().startsWith("[pins] [@TODAY@]"), "folded: only their heading", rows()) },
        { run: () => { view.pinsFolded = false; view.removePin(3); },
          later: () => check(rows().startsWith("[pins] #1 #2 [@TODAY@]") && view.pinError === "", "removed: gone from the file", rows()) },
        { run: () => view.removePin(7),
          later: () => check(view.pinError === "there's no pinned note #7", "one that isn't there: says why", view.pinError) },
    ]

    Timer {
        id: runner; interval: 800; running: true
        onTriggered: { win.steps[win.step].run(); later.start(); }
    }
    Timer {
        id: later; interval: 1200
        onTriggered: {
            win.steps[win.step].later();
            if (++win.step < win.steps.length) { runner.interval = 10; runner.start(); }
            else { console.log("CHECK done"); Qt.quit(); }
        }
    }
}
"""


def entry(time_, source, chat, text):
    return f"\n## {time_} · {source} · chat {chat}\n\n{text}\n"


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-journalview-")
    project = os.path.join(work, "alpha")
    os.makedirs(project)
    git = ["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid"]
    subprocess.run(git + ["init", "-q", "-b", "main"], cwd=project, check=True)
    subprocess.run(git + ["commit", "-q", "--allow-empty", "-m", "start"], cwd=project, check=True)
    first = subprocess.run(["git", "rev-list", "--max-parents=0", "HEAD"], cwd=project, check=True, capture_output=True,
                           text=True).stdout.split()[-1][:8]
    today, yesterday = datetime.date.today(), datetime.date.today() - datetime.timedelta(days=1)
    journals = os.path.join(work, "data", "plasmallm", "journal")
    mine, theirs = os.path.join(journals, "alpha-" + first), os.path.join(journals, "beta-0123abcd")
    os.makedirs(mine)
    os.makedirs(theirs)
    today_file = os.path.join(mine, f"{today}.md")
    with open(today_file, "w") as f:
        f.write(f"# alpha's journal, {today}\n" + entry("09:15", "tab alpha 2 · Claude", "c2", "Recap setting done.")
                + entry("18:52", "tab alpha · Claude", "c1", "Panel built. Next: its tests.")
                + entry("18:52", "tab alpha 2 · Claude", "c2", "Same minute, written later."))
    with open(os.path.join(mine, f"{yesterday}.md"), "w") as f:
        f.write(f"# alpha's journal, {yesterday}\n" + entry("21:40", "tab alpha · Claude", "c0",
                                                                     "### Done\n\nThe recap built, named `<date time>` <b>bold</b> and <x>.\n\n"
                                                                     + "".join(f"- step {n}\n" for n in range(1, 9))))
    with open(os.path.join(theirs, f"{yesterday}.md"), "w") as f:
        f.write(f"# beta's journal, {yesterday}\n" + entry("10:00", "tab beta · Claude", "c9", "Beta's work."))
    # The entry the click checks (09:15, after the live 20:05 and 18:52) has its heading on line 3.
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@UI@", os.path.join(ROOT, "package", "contents", "ui")).replace("@PROJECT@", project)
                .replace("@TODAY@", "Today, " + today.strftime("%-d %B")).replace("@TODAYFILE@", f"{today}.md")
                .replace("@LINE@", "3"))
    env = dict(os.environ, HOME=work, XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1", LC_TIME="C")
    app = subprocess.Popen(["timeout", "60", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                            "--config", os.path.join(work, "preview.conf"), "--qml", harness],
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=ROOT)
    log = []
    for line in app.stdout:
        log.append(line)
        if "STEP write" in line:  # another tab's agent writes
            time.sleep(0.1)
            with open(today_file, "a") as f:
                f.write(entry("20:05", "tab alpha · Claude", "c1", "Live entry."))
            # The same size: only its time says it changed.
            older = os.path.join(mine, f"{yesterday}.md")
            with open(older) as f:
                text = f.read()
            with open(older, "w") as f:
                f.write(text.replace("The recap built", "The RECAP built"))
        if "STEP pins" in line:
            with open(os.path.join(mine, "pinned.md"), "w") as f:
                f.write("# alpha's pinned notes\n\n## [x] 1 · 2026-12-01 10:00 · tab alpha · Claude · chat c1\n\nQt only.\n"
                        "\n## [ ] 2 · 2026-12-02 11:00 · the user\n\nNo pushes on a Friday.\n"
                        "\n## [x] Tests for every change.\n")
    app.wait()
    log = "".join(log)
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
