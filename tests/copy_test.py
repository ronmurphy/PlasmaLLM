#!/usr/bin/env python3
"""Headless test of right-click → Copy in the chat (package/contents/ui/
CopyMenu.qml) and of closing the only file open in the Viewer.

    python3 tests/copy_test.py            (after building)

The real window with the mock agent, in a throwaway home, with a saved chat:
your message, a reply with a link and a code block, a command and an edit.
The test right-clicks each, picks from the menu with the mouse, and looks at
the clipboard: the selection, a link, a code block, a whole message as
written, a command and its output, a diff. Then it opens a file, copies from
it, and closes it with the header's button: the only one, and one of two.
copy-menu.png and copy-viewer.png are saved in the run's folder.
"""

import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import check  # noqa: E402

ROOT = pt.ROOT
CHAT = "mock-copy-chat"
REPLY = "See [the docs](https://example.org/docs) for **more**.\n\n```python\nprint(1)\nprint(2)\n```\n\nThat's all."

HARNESS = """
import QtQuick
import QtTest
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property int step: 0
    property bool waiting: false

    // Its mouse clicks (it runs no tests itself).
    TestCase { id: mouse; when: false }
    // Reads the clipboard.
    TextEdit { id: pasted; textFormat: TextEdit.PlainText }

    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok ? "" : ": " + detail)); }
    function tab() { return win.tabList[0]; }
    function clipboard() { pasted.clear(); pasted.paste(); return pasted.text; }
    function findIn(item, match) {
        if (!item || item.visible === false) return null;
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    function viewer() { return findIn(tab(), c => c.openText !== undefined && c.chatTextKey !== undefined); }
    // The chat's text with these words, as drawn.
    function textOf(words) { return findIn(tab(), c => c.getText !== undefined && c.linkAt !== undefined && c.getText(0, c.length).indexOf(words) >= 0); }
    property var target: null
    function menu() { return target ? mouse.findChild(target, "copyMenu") : null; }
    function labels() {
        const m = menu(), out = [];
        for (let k = 0; m && k < m.count; ++k) out.push(m.actionAt(k).text);
        return out.join(", ");
    }
    function rightClick(item, x, y) { target = item; mouse.mouseClick(item, x, y, Qt.RightButton); }
    function pick(label) {
        const m = menu();
        for (let k = 0; m && k < m.count; ++k) if (m.actionAt(k).text === label) { mouse.mouseClick(m.itemAt(k)); return; }
        check(false, "the menu has " + label, labels());
    }
    function shot(name) { win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.waiting = false; }); waiting = true; }

    // Each: a right-click (where), the menu it should show, what's picked, what's then on the clipboard.
    property var copies: [
        { what: "your message", at: () => rightClick(textOf("Where are the docs?"), 5, 5), menu: "Copy Message", pick: "Copy Message", get: "Where are the docs?" },
        { what: "a selection in a reply", at: () => { const t = textOf("for more"); t.select(0, 12); rightClick(t, t.width - 5, 5); },
          menu: "Copy, Copy Message", pick: "Copy", get: "See the docs", shot: "copy-menu.png" },
        { what: "a link", at: () => { const t = textOf("for more"); t.deselect(); const r = t.positionToRectangle(6); rightClick(t, r.x + 2, r.y + r.height / 2); },
          menu: "Copy Link, Copy Message", pick: "Copy Link", get: "https://example.org/docs" },
        { what: "a reply, as written", at: () => rightClick(textOf("That's all."), 5, 5), menu: "Copy Message", pick: "Copy Message", get: @REPLY@ },
        { what: "a code block", at: () => rightClick(textOf("print(1)"), 5, 5), menu: "Copy Code, Copy Message", pick: "Copy Code", get: "print(1)\\nprint(2)" },
        { what: "a command", at: () => rightClick(findIn(tab(), c => c.text === "`ls -la`" && c.elide !== undefined), 5, 5), on: () => target.parent, menu: "Copy Command", pick: "Copy Command", get: "ls -la" },
        { what: "its output", at: () => rightClick(textOf("hello.py"), 5, 5), menu: "Copy Code", pick: "Copy Code", get: "hello.py" },
        { what: "a diff", at: () => rightClick(findIn(tab(), c => typeof c.text === "string" && c.text === "+ new line" && c.elide !== undefined), 5, 5),
          on: () => findIn(tab(), c => c.fullText !== undefined), menu: "Copy Diff", pick: "Copy Diff", has: "+new line" },
    ]
    function copySteps(c) {
        const out = [
            { run: c.at, later: () => { if (c.shot) { const p = menu().itemAt(0).mapToItem(target, 0, 0);
                                        check(p.x >= target.width - 10 - menu().width && p.y >= 0 && p.y < 40, "the menu opens at the pointer", p); }
                                        if (c.on) target = c.on();
                                        check(labels() === c.menu, "right-click on " + c.what + ": " + c.menu, labels()); if (c.shot) shot(c.shot); } },
            { run: () => pick(c.pick), later: () => check(c.has ? clipboard().indexOf(c.has) >= 0 : clipboard() === c.get, c.pick + " copies it", JSON.stringify(clipboard())) },
            { run: () => {}, later: () => check(!menu(), "and the menu is gone", labels()) },
        ];
        return out;
    }
    function closeButton() { return findIn(viewer(), c => c.objectName === "viewerClose"); }
    property var steps: [].concat(...copies.map(copySteps), [
        { run: () => tab().session && findIn(tab(), c => c.openText !== undefined && c.chatTextKey !== undefined) || win.width,
          later: () => {} },
        { run: () => { const side = findIn(tab(), c => c.viewerTab !== undefined); side.currentTab = side.viewerTab; viewer().open("@WORK@/project/one.txt", 0); },
          later: () => { check(viewer().textContent === "first file\\n" && closeButton(), "one file open: a button closes it", viewer().openFiles.join());
                         shot("copy-viewer.png"); } },
        { run: () => rightClick(textOf("first file"), 5, 5), later: () => check(labels() === "Copy All", "right-click in the Viewer", labels()) },
        { run: () => pick("Copy All"), later: () => check(clipboard() === "first file\\n", "copies the file's text", clipboard()) },
        { run: () => mouse.mouseClick(closeButton()),
          later: () => check(viewer().openFiles.length === 0 && viewer().kind === "none" && !closeButton(), "closed: no file open, and no button", viewer().openFiles.join()) },
        { run: () => { viewer().open("@WORK@/project/one.txt", 0); viewer().open("@WORK@/project/two.txt", 0); }, later: () => {} },
        { run: () => mouse.mouseClick(closeButton()),
          later: () => check(viewer().currentPath.endsWith("one.txt") && viewer().openFiles.length === 1, "one of two closed: the other shows", viewer().currentPath) },
    ])

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
    }
    property bool started: false
    property bool ran: false
    Timer {
        interval: 250
        running: true
        repeat: true
        onTriggered: {
            if (!root.started) {
                root.started = win.tabList.length > 0 && tab().session.status === AgentSession.Ready && !tab().session.replaying && !!textOf("That's all.");
                return;
            }
            if (root.waiting) return;
            if (root.step >= root.steps.length) { console.log("STEP done"); Qt.quit(); return; }
            const s = root.steps[root.step];
            if (!root.ran) { root.ran = true; s.run(); } else { root.ran = false; root.step++; s.later(); }
        }
    }
    Timer { interval: 45000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.step); Qt.quit(); } }
}
"""


def text_chunk(kind, text):
    return {"sessionUpdate": kind, "content": {"type": "text", "text": text}}


def tool(tid, title, kind, content, raw):
    return [{"sessionUpdate": "tool_call", "toolCallId": tid, "title": title, "kind": kind, "status": "pending", "rawInput": raw, "content": [], "locations": []},
            {"sessionUpdate": "tool_call_update", "toolCallId": tid, "status": "completed", "content": [content]}]


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-copy-")
    project = os.path.join(work, "project")
    os.makedirs(project)
    os.makedirs(os.path.join(work, "claude", "sessions"))
    for name, text in (("one.txt", "first file\n"), ("two.txt", "second file\n")):
        with open(os.path.join(project, name), "w") as f:
            f.write(text)
    updates = [text_chunk("user_message_chunk", "Where are the docs?")]
    updates += tool("run", "`ls -la`", "execute", {"type": "content", "content": {"type": "text", "text": "```console\nhello.py\n```"}}, {"command": "ls -la"})
    updates += tool("edit", "Edit one.txt", "edit", {"type": "diff", "path": os.path.join(project, "one.txt"), "oldText": "old line\n", "newText": "new line\n"}, {})
    updates.append(text_chunk("agent_message_chunk", REPLY))
    store = os.path.join(work, "store.json")
    with open(store, "w") as f:
        json.dump({"sessions": {CHAT: {"cwd": project, "title": "Copying", "updatedAt": "2026-12-22T17:00:00.000Z", "updates": updates}}}, f)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": project, "chatId": CHAT, "title": "Copying"}])
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"sidePanelVisible=true\nsidePanelWidth=420\n\n[Window]\ncurrentTab=0\nwidth=1111\nheight=900\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work).replace("@REPLY@", json.dumps(REPLY)))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=store, MOCK_REPLAY_DELAY="0",
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    log = os.path.join(work, "window.log")
    with open(log, "w") as out:
        subprocess.run(["timeout", "60", pt.PREVIEW, "--config", config, "--verbose",
                        "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                       env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    with open(log, errors="replace") as f:
        text = f.read()
    try:
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(status == "ok", what)
        errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|TIMEOUT|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors", errors[:5])
        check("STEP done" in text, "the run finished")
    except AssertionError as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. Pictures: {work}/copy-menu.png and copy-viewer.png")


if __name__ == "__main__":
    main()
