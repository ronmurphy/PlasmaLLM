#!/usr/bin/env python3
"""Tests, headless, that a long chat with a very tall row opens without
freezing the window (package/contents/ui/ChatPane.qml, MessageDelegate.qml).

    python3 tests/chat_layout_test.py

A new chat row measured far too tall until its layouts had run, and the
chat's ListView, placing rows by that height, could drop and remake the same
rows forever. A command whose output has one very long line did it, in a tab
brought to the front or in a chat opened at start. Two runs of the real
window with the mock agent, in a throwaway home:
1. two saved tabs, the long chat in the back: it creates no rows there; then
   brought to the front: the long output's card starts closed (and isn't laid
   out), a short one open; clicked, it stays closed and its output opens in
   the Viewer, which the next long card's replaces; a long reply's row,
   scrolled away from and back to, is made again, tall; then sent to the back
   again;
2. the long chat in front from the start; then an edit to a minified file
   (one line of 50,000 characters): its approval card cuts the line, with a
   button showing the whole diff in the Viewer, and its tool card starts
   closed; then a message and its reply with a word of 300 KB with no spaces
   (in prose, and one of 100 KB in a code block), which froze the window for
   minutes: Qt's word wrap on it, and the search for picture paths in it,
   in QML and C++. They show in seconds, wrapped anywhere only where the long
   word is, and keep the whole text.
The window must keep ticking. The long chat is saved as chat-layout-closed.png
(the long card closed), chat-layout.png (a long card in the Viewer),
chat-layout-approval.png (the minified edit's approval) and
chat-layout-long-word.png (the long word's reply) in the run's folder.
"""

import json
import os
import random
import re
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHAT_A, CHAT_B = "mock-short-chat", "mock-long-chat"

HARNESS = """
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property int ticks: 0
    property bool shotDone: false

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function tab(i) { return win.tabList[i]; }
    function ready(i) { return win.tabList.length > i && tab(i).session.status === AgentSession.Ready && !tab(i).session.replaying; }
    // A tab's chat list (ChatPane's ListView) and the rows it has created.
    function chatList(i) {
        const find = item => {
            if (item.stickToEnd !== undefined && item.positionViewAtEnd) return item;
            for (let k = 0; k < item.children.length; ++k) {
                const found = find(item.children[k]);
                if (found) return found;
            }
            return null;
        };
        return find(tab(i));
    }
    function rows(i) {
        const list = chatList(i);
        const made = [];
        for (let k = 0; k < list.contentItem.children.length; ++k) {
            const c = list.contentItem.children[k];
            if (c.toolCallId !== undefined) made.push(c);
        }
        return made;
    }
    // The first item under item that matches.
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    // Tab i's tool card for a call, if its row is made.
    function card(i, id) {
        const row = rows(i).find(r => r.toolCallId === id);
        return row ? findIn(row, c => c.toggle !== undefined && c.openByDefault !== undefined) : null;
    }
    // Scrolls up from the end, as the user would, until a card's row is made.
    function bringIntoView(i, id) {
        const list = chatList(i);
        list.stickToEnd = false;
        for (let k = list.count - 1; k >= 0 && !card(i, id); --k) {
            list.positionViewAtIndex(k, ListView.Contain);
        }
    }
    function viewer(i) { return findIn(tab(i), c => c.openText !== undefined && c.chatTextKey !== undefined); }
    function said(i, text) { return tab(i).session.chat.transcript().indexOf(text) >= 0; }
    function shows(item, text) { return !!findIn(item, c => c.visible && typeof c.text === "string" && c.text.indexOf(text) >= 0); }
    function lastRowInView(i) {
        const list = chatList(i);
        const last = rows(i).find(r => r.index === list.count - 1);
        return !!last && last.y + last.height <= list.contentY + list.height + 2 && last.y + last.height > list.contentY;
    }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = @STAGE@ === 1 ? inTheBack() : inFront();
    }
    Timer {
        interval: 100
        running: true
        repeat: true
        onTriggered: {
            root.ticks++;
            console.log("TICK " + root.ticks);
            if (root.stepIndex < root.steps.length && root.steps[root.stepIndex].until()) {
                root.steps[root.stepIndex++].then();
            }
        }
    }
    property double since: 0
    function after(ms) { return Date.now() - since >= ms; }

    function inTheBack() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(rows(1).length === 0, "a tab in the back that was never shown lays out no rows");
                say("switching");
                win.showTab(1);
                since = Date.now();
            } },
            { until: () => after(1500) && lastRowInView(1), then: () => {
                say("switched");
                const made = rows(1).length;
                check(made > 0 && made < 40, "brought to the front, it creates only the rows near its end (" + made + " of " + chatList(1).count + ")");
                check(true, "and shows its end");
                const short = card(1, "last");
                check(short && short.expanded && shows(short, "hello.py"), "a short output's card starts open");
                bringIntoView(1, "long");
                const long = card(1, "long");
                check(long && !long.expanded && shows(long, "3 lines"), "a long one starts closed, saying how many lines it has");
                check(!shows(long, "xxxxxxxxxx"), "and its output isn't laid out");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/chat-layout-closed.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                shotDone = false;
                card(1, "long").toggle();
                const v = viewer(1), side = findIn(tab(1), c => c.viewerTab !== undefined);
                check(!card(1, "long").expanded && !shows(card(1, "long"), "xxxxxxxxxx"), "clicked, a long card stays closed in the chat");
                check(v.showingChatText && v.chatTextTitle === "cat data.json" && v.textContent.startsWith("ok\n" + "x".repeat(5200))
                      && side.currentTab === side.viewerTab, "and its output opens in the Viewer, without the fences");
                card(1, "long2").toggle();
                check(v.textContent.indexOf("line 60") >= 0 && v.textContent.indexOf("xxxxxxxxxx") < 0
                      && v.openFiles.filter(p => p === v.chatTextKey).length === 1, "the next long card replaces it there");
                since = Date.now();
            } },
            { until: () => after(800), then: () => {
                // Away from the end, as the user scrolls, so the list drops the
                // long reply's row...
                chatList(1).stickToEnd = false;
                chatList(1).positionViewAtBeginning();
                since = Date.now();
            } },
            { until: () => after(800), then: () => {
                check(!rows(1).find(r => r.text.indexOf("A long reply") >= 0), "scrolled to the top, the long reply's row is dropped");
                // ...and makes it again, tall, at the end.
                chatList(1).positionViewAtEnd();
                since = Date.now();
            } },
            { until: () => after(1500) && lastRowInView(1), then: () => {
                check(!!rows(1).find(r => r.text.indexOf("A long reply") >= 0), "scrolled back, it is made again, and the end shows");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/chat-layout.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                win.showTab(0);
                since = Date.now();
            } },
            { until: () => after(1500), then: () => {
                const made = rows(1).length;
                check(made < 40, "sent to the back, it doesn't create all its rows (" + made + ")");
                say("done");
                Qt.quit();
            } },
        ];
    }

    function permissionCard(i) {
        for (const r of rows(i)) {
            const c = findIn(r, c => c.requestKey !== undefined && c.showDetails !== undefined);
            if (c) return c;
        }
        return null;
    }
    function toolCardTitled(i, title) {
        for (const r of rows(i)) {
            const c = findIn(r, c => c.toggle !== undefined && c.openByDefault !== undefined && c.title === title);
            if (c) return c;
        }
        return null;
    }
    function button(item, text) { return findIn(item, c => c.visible && c.text === text && c.clicked !== undefined); }

    function inFront() {
        return [
            { until: () => ready(1) && lastRowInView(1), then: () => {
                const made = rows(1).length;
                check(made > 0 && made < 40, "opened in front, it creates only the rows near its end (" + made + ")");
                // An edit to a minified file: one line of 50,000 characters.
                tab(1).session.sendPrompt("minified", []);
            } },
            { until: () => permissionCard(1) !== null, then: () => {
                const perm = permissionCard(1);
                perm.showDetails = true;
                since = Date.now();
            } },
            { until: () => after(500), then: () => {
                const perm = permissionCard(1);
                check(shows(perm, "1111 … (") && shows(perm, "more characters)"),
                      "asked to approve it, the diff's long line is cut, saying how much more there is");
                const full = button(perm, "Show the full diff");
                check(!!full, "with a button to see it in full");
                full.clicked();
                const v = viewer(1);
                check(v.showingChatText && v.chatTextLanguage === "diff" && v.textContent.indexOf("+var a=" + "1".repeat(50000) + ";") >= 0,
                      "which shows the whole diff in the Viewer");
                shotDone = false;
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/chat-layout-approval.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                tab(1).session.respondPermission(permissionCard(1).requestKey, "allow");
            } },
            { until: () => ready(1) && toolCardTitled(1, "Edit app.min.js") && lastRowInView(1), then: () => {
                const card = toolCardTitled(1, "Edit app.min.js");
                check(!card.expanded && card.opensAside, "its tool card counts the long line by its length: it starts closed");
                tab(1).session.sendPrompt('tool screenshot {"target": "window"}', []);
            } },
            { until: () => ready(1) && said(1, "`screenshot` said:"), then: () => {
                const size = Math.round(win.contentItem.width) + "×" + Math.round(win.contentItem.height) + " px";
                check(said(1, "Plasma LLM window, " + size), "the agent's window screenshot shows the whole window, tab bar too (" + size + ")");
                tab(0).session.sendPrompt('tool screenshot {"target": "window"}', []);
            } },
            { until: () => ready(0) && said(0, "`screenshot` "), then: () => {
                check(said(0, "this chat's tab isn't the one in front"), "but not for a tab in the back");
                // A message and its reply ("say") with a word of 300 KB with
                // no spaces, which froze the window for minutes: in prose,
                // and one of 100 KB in a code block.
                tab(1).session.sendPrompt("say " + longReply, []);
                since = Date.now();
            } },
            { until: () => ready(1) && said(1, "A last paragraph") && lastRowInView(1), then: () => {
                const took = Date.now() - since;
                check(took < 8000, "a reply with a 300 KB word shows in seconds, the window ticking (" + took + " ms)");
                const reply = rows(1).find(r => r.kind === "agent" && r.text.indexOf("Here is the blob") >= 0);
                check(!!reply && reply.text === longReply, "the reply keeps the whole text, for copying");
                const edits = findAll(reply, c => c.wrapMode !== undefined && c.selectByMouse !== undefined && typeof c.text === "string");
                const edit = part => edits.find(c => c.text.indexOf(part) >= 0);
                check(edit("Here is the blob") && edit("Here is the blob").wrapMode === TextEdit.WrapAnywhere,
                      "its paragraph with the long word is wrapped anywhere");
                check(edit("A paragraph before") && edit("A paragraph before").wrapMode === TextEdit.Wrap
                      && edit("A last paragraph") && edit("A last paragraph").wrapMode === TextEdit.Wrap,
                      "the paragraphs around it keep their word wrap");
                check(edit("0123456789abcdef") && edit("0123456789abcdef").wrapMode === TextEdit.WrapAnywhere,
                      "and so is the code block with one");
                shotDone = false;
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/chat-layout-long-word.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                // The message itself, above the tall reply.
                const list = chatList(1);
                list.stickToEnd = false;
                list.positionViewAtIndex(list.count - 2, ListView.Beginning);
                since = Date.now();
            } },
            { until: () => after(800), then: () => {
                const mine = rows(1).find(r => r.kind === "user" && r.text.indexOf("Here is the blob") >= 0);
                const edit = mine ? findIn(mine, c => c.wrapMode !== undefined && c.selectByMouse !== undefined
                                                      && typeof c.text === "string" && c.text.indexOf("Here is the blob") >= 0) : null;
                check(edit && edit.wrapMode === TextEdit.WrapAnywhere && mine.text === "say " + longReply,
                      "the user's message with it is wrapped anywhere too, and kept whole");
                say("done");
                Qt.quit();
            } },
        ];
    }
    readonly property string longReply: "A paragraph before it, wrapped by words as usual.\n\nHere is the blob: "
        + "QXBwUGljdHVyZQ".repeat(21429) + " and that's all.\n\n```\n" + "0123456789abcdef".repeat(6250)
        + "\n```\n\nA last paragraph, wrapped by words."
    function findAll(item, match) {
        let found = match(item) ? [item] : [];
        for (let k = 0; k < item.children.length; ++k) {
            found = found.concat(findAll(item.children[k], match));
        }
        return found;
    }
}
"""

check = pt.check


def long_chat():
    """A chat like the one that froze: many rows, then a command whose output
    has one 5200-character line, then two short rows."""
    rand = random.Random(7)

    def words(n):
        return " ".join("".join(rand.choice("abcdefghij") for _ in range(rand.randint(2, 9))) for _ in range(n))

    def command(tid, title, output):
        return [{"sessionUpdate": "tool_call", "toolCallId": tid, "title": f"`{title}`", "kind": "execute", "status": "pending",
                 "rawInput": {"command": title}, "content": [], "locations": []},
                {"sessionUpdate": "tool_call_update", "toolCallId": tid, "status": "completed",
                 "content": [{"type": "content", "content": {"type": "text", "text": f"```console\n{output}\n```"}}]}]
    updates = []
    for i in range(40):
        updates.append({"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": words(rand.randint(10, 120))}})
        updates += command(f"t{i}", words(4), "\n".join(words(rand.randint(3, 12)) for _ in range(rand.randint(1, 30))))
    updates += command("long", "cat data.json", "ok\n" + "x" * 5200 + "\ndone")
    updates += command("long2", "seq 60", "\n".join(f"line {n}" for n in range(1, 61)))
    # A reply can't be closed: a very tall row made at the end.
    updates.append({"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text":
                    "A long reply:\n\n```json\n" + "y" * 5200 + "\n```"}})
    updates += command("last", "ls", "hello.py")
    updates.append({"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Done."}})
    return updates


def run_stage(work, stage, env):
    with open(os.path.join(work, f"harness{stage}.qml"), "w") as f:
        f.write(HARNESS.replace("@STAGE@", str(stage)).replace("@ROOT@", ROOT).replace("@WORK@", work))
    alpha, beta = os.path.join(work, "alpha"), os.path.join(work, "beta")
    tabs = json.dumps([{"folder": alpha, "chatId": CHAT_A, "title": "Roll some dice"},
                       {"folder": beta, "chatId": CHAT_B, "title": "A long chat"}])
    config = os.path.join(work, f"preview{stage}.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                "showThinking=true\nsidePanelVisible=true\nsidePanelWidth=420\n"
                f"\n[Window]\ncurrentTab={0 if stage == 1 else 1}\nwidth=1111\nheight=990\ntabs={json.dumps(tabs)}\n")
    log = os.path.join(work, f"stage{stage}.log")
    app = subprocess.Popen(["timeout", "120", pt.PREVIEW, "--config", config, "--verbose",
                            "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                            "--qml", os.path.join(work, f"harness{stage}.qml")],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT, cwd=ROOT,
                           start_new_session=True)  # so a frozen window can be killed with timeout
    # The window ticks ten times a second; a freeze stops the ticks.
    last, changed = None, time.time()
    while app.poll() is None:
        time.sleep(0.5)
        with open(log, errors="replace") as f:
            ticks = re.findall(r"TICK (\d+)", f.read())
        tick = ticks[-1] if ticks else None
        if tick != last:
            last, changed = tick, time.time()
        elif time.time() - changed > (30 if tick is None else 10):
            os.killpg(app.pid, signal.SIGKILL)
            app.wait()
            check(False, "the window keeps responding", f"no tick for {round(time.time() - changed)} s (after tick {tick})")
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])
    check("STEP done" in text, "the run finished")


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-chat-layout-")
    for folder in ("alpha", "beta", os.path.join("claude", "sessions")):
        os.makedirs(os.path.join(work, folder))
    store = os.path.join(work, "store.json")
    with open(store, "w") as f:
        json.dump({"sessions": {
            CHAT_A: {"cwd": os.path.join(work, "alpha"), "title": "Roll some dice", "updatedAt": "2026-11-25T16:00:00.000Z", "updates": [
                {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Roll some dice"}},
                {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Rolled a 4."}}]},
            CHAT_B: {"cwd": os.path.join(work, "beta"), "title": "A long chat", "updatedAt": "2026-11-25T17:00:00.000Z",
                     "updates": long_chat()}}}, f)
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=store, MOCK_REPLAY_DELAY="0",
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    try:
        print("The long chat in a tab in the back")
        run_stage(work, 1, env)
        print("The long chat in front from the start")
        run_stage(work, 2, env)
    except AssertionError as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The long chat: {work}/chat-layout-closed.png, chat-layout.png, chat-layout-approval.png"
          " and chat-layout-long-word.png")


if __name__ == "__main__":
    main()
