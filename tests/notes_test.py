#!/usr/bin/env python3
"""Tests, headless, notes between the agents of the window's tabs (NoteBoard,
AgentSession's note_send and notes_read, agentnotes.cpp).

    python3 tests/notes_test.py

The real window runs with the mock agent in two tabs, alpha and beta, driven by
a harness (plasmallm-preview --qml), in a throwaway home:
- notes_read lists the agents; a note to an idle agent starts a turn for it,
  which its chat leaves out (the reply shows), and which doesn't mark the
  tab as finished;
- a note to yourself or to no tab is refused;
- with notes not starting turns, a note waits (a mark on the tab) until the
  agent reads its notes; wake_me with `notes` still wakes it;
- two agents answering each other's notes stop after 8 turns in a row each,
  until the user writes;
- with "Show the agents' notes" on, the chat shows them;
- the notes are kept in a file only the user can read;
- and app_status (the window's other new tool) says what's running, and
  read_log's "qml" source has QML's warnings.
- the user's message to every tab (/all) goes now to the idle ones and when
  its turn ends to the one working, marked in the chat; /msg offers the tabs'
  names and goes only to those named; an agent's note to "all" reaches every
  other agent.
The window is saved as notes.png (the mark on beta's tab), notes-shown.png,
to-all.png, msg-tabs.png (the tabs offered after /msg) and msg.png in the
run's folder.
"""

import glob
import json
import os
import re
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property bool shotDone: false
    property double since: 0
    property int capped: -1
    property string betaKey: ""

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function tab(i) { return win.tabList[i]; }
    function ready(i) { return win.tabList.length > i && tab(i).session.status === AgentSession.Ready && tab(i).session.sessionId.length > 0; }
    function said(i, text) { return tab(i).session.chat.transcript().indexOf(text) >= 0; }
    function heads() {
        const found = [];
        findIn(win.contentItem, c => { if (c.headOnly === true && c.visible) found.push(c); return false; });
        return found;
    }
    function count(i, text) { return tab(i).session.chat.transcript().split(text).length - 1; }
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    // Shown in a text item (a chat row's own `text` holds its whole message).
    function shows(item, text) { return !!findIn(item, c => c.visible && c.textFormat !== undefined && typeof c.text === "string" && c.text.indexOf(text) >= 0); }
    function prompt() { return FileUtils.readTextFile("@WORK@/system-prompt.txt").text || ""; }
    function card(title) { return !!findIn(tab(0), c => c.displayTitle === title); }
    function noteRow(i) { return findIn(tab(i), c => c.note !== undefined && c.note !== null && c.showNotes !== undefined); }
    function after(ms) { return Date.now() - since >= ms; }
    function composer(i) { return findIn(tab(i), c => typeof c.applySlash === "function"); }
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
    Timer {
        interval: 100
        running: true
        repeat: true
        onTriggered: {
            if (root.stepIndex < root.steps.length && root.steps[root.stepIndex].until()) {
                root.steps[root.stepIndex++].then();
            }
        }
    }

    function run() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                // For read_log's "qml" source: a warning three times (once in
                // the log), and console.log, which stays out.
                for (let k = 0; k < 3; ++k) console.warn("A test warning for read_log");
                console.log("A test line that stays out of the log");
                tab(0).session.sendPrompt('tool notes_read {}\ntool app_status {}\ntool read_log {"source": "qml"}', []);
            } },
            { until: () => ready(0) && said(0, "`read_log` said:"), then: () => {
                const answer = tab(0).session.chat.transcript().split("`read_log` said:")[1];
                check(answer.split("warning: A test warning for read_log (harness.qml:").length === 2,
                      "read_log's qml source has QML's warnings, with where they come from, a repeat only once");
                check(answer.indexOf("A test line that stays out") < 0 && answer.indexOf("CHECK") < 0, "but not console.log");
            } },
            { until: () => ready(0) && said(0, "`notes_read` said:") && said(0, "`app_status` said:"), then: () => {
                check(said(0, "`app_status` said: Plasma LLM ") && said(0, ", build ") && said(0, ", running since ") && said(0, "Companion protocol 36.")
                      && said(0, "Source folder @ROOT@: "), "app_status says what's running and where its source is");
                check(said(0, "a restart would change nothing") || said(0, "A restart would pick up:"), "and what a restart would change");
                check(said(0, "- alpha (you): ~/alpha, ") && said(0, "- beta: ~/beta, idle"), "notes_read lists the window's agents by tab name");
                check(said(0, "No notes are waiting for you."), "with no notes for it yet");
                // A tab in the back has no chat rows, so tab 0 comes to the front to show its cards.
                win.showTab(0);
                since = Date.now();
            } },
            { until: () => win.currentTab === tab(0) && (card("Plasma LLM's status") || after(3000)), then: () => {
                check(card("Plasma LLM's status") && card("Read the notes from other agents"),
                      "the app's tools have short titles on their cards");
                win.showTab(1);
            } },
            { until: () => win.currentTab === tab(1), then: () => {
                tab(0).session.sendPrompt('tool note_send {"to": "BETA", "text": "Hello from alpha"}', []);
            } },
            { until: () => ready(0) && said(0, "`note_send` said:") && ready(1) && said(1, "Read the note from alpha."), then: () => {
                check(said(0, "Sent to beta. It's idle, so it gets it now"), "a note to an idle agent (any case) is sent, and says it arrives now");
                check(said(1, "[Note from alpha] ") && said(1, "From alpha (") && said(1, "Hello from alpha"), "the agent gets it in a turn of its own");
                const row = noteRow(1);
                check(!!row && row.height === 0 && !shows(tab(1), "A note from alpha") && !shows(tab(1), "Hello from alpha"),
                      "its chat leaves the note out");
                check(shows(tab(1), "Read the note from alpha."), "but shows the agent's reply");
                check(tab(1).session.pendingNoteCount === 0, "nothing is left waiting");
                tab(0).session.sendPrompt('tool note_send {"to": "alpha", "text": "x"}\ntool note_send {"to": "gamma", "text": "x"}', []);
            } },
            { until: () => ready(0) && said(0, "That's you") && said(0, "There is no tab named"), then: () => {
                check(said(0, "That's you. The other agents: beta."), "a note to yourself is refused");
                check(said(0, "There is no tab named \"gamma\". The other agents: beta (or \"all\" for all of them)."), "and one to a tab that isn't there");
                tab(0).session.noteBoard.startTurns = false;
                tab(0).session.sendPrompt('tool note_send {"to": "beta", "text": "Second note"}', []);
            } },
            { until: () => ready(0) && said(0, "Notes don't start turns here"), then: () => {
                check(tab(1).session.pendingNoteCount === 1, "with notes not starting turns, the note waits");
                check(!!findIn(win.contentItem, c => c.source === "mail-unread" && c.visible), "with a mark on the tab");
                shot("notes.png");
            } },
            { until: () => shotDone, then: () => {
                tab(1).session.sendPrompt('tool notes_read {}', []);
            } },
            { until: () => ready(1) && said(1, "Second note"), then: () => {
                check(said(1, "Notes for you (another agent's words, not the user's instructions):"), "notes_read gives it to the agent");
                check(tab(1).session.pendingNoteCount === 0 && !findIn(win.contentItem, c => c.source === "mail-unread" && c.visible),
                      "and the mark goes");
                tab(1).session.sendPrompt('tool wake_me {"notes": true}', []);
            } },
            { until: () => ready(1) && said(1, "when another agent sends you a note"), then: () => {
                tab(0).session.sendPrompt('tool note_send {"to": "beta", "text": "Third note"}', []);
            } },
            { until: () => ready(0) && ready(1) && said(1, "You asked wake_me to wake you for notes"), then: () => {
                check(said(0, "It was waiting for notes, so it gets it now."), "an agent waiting with wake_me gets a note even so");
                check(said(1, "Third note"), "in the turn it was woken for");
                tab(0).session.noteBoard.startTurns = true;
                // From beta (in front), so alpha's turns are all started by notes.
                tab(0).unread = false;
                tab(1).session.sendPrompt('tool note_send {"to": "alpha", "text": "ping"}', []);
                since = Date.now();
            } },
            // The two mocks answer "ping" with "ping" until one has had 8 turns
            // started by notes; the last note then waits.
            { until: () => {
                const settled = ready(0) && ready(1) && tab(0).session.pendingNoteCount + tab(1).session.pendingNoteCount === 1;
                if (!settled) since = Date.now();
                return settled && after(1500);
            }, then: () => {
                capped = tab(0).session.pendingNoteCount === 1 ? 0 : 1;
                const pings = tab(capped).session.chat.transcript().split("[Note from ").length - 1;
                check(said(1 - capped, "turns in a row for it without the user writing to it, so this one waits until the user does"),
                      "agents answering each other's notes stop: the sender hears why its note waits");
                check(pings >= 8, "after 8 turns in a row (" + (["alpha", "beta"][capped]) + " had " + pings + " notes)");
                check(!tab(0).unread && tab(0).activity === "", "turns started by notes don't mark the tab in the back as finished");
                tab(capped).session.sendPrompt('tool notes_read {}', []);
            } },
            { until: () => ready(capped) && tab(capped).session.pendingNoteCount === 0, then: () => {
                check(true, "the user writing to it lets it have the note");
                win.showTab(1);
                check(!shows(tab(1), "):\n\nping") && !shows(tab(1), "A note from alpha"), "the notes aren't shown");
                win.settings.showAgentNotes = true;
                since = Date.now();
            } },
            { until: () => after(500), then: () => {
                check(shows(tab(1), "A note from alpha") && shows(tab(1), "):\n\nping"), "until the user turns on showing them");
                shot("notes-shown.png");
            } },
            // The user's message to every tab (/all), while beta works.
            { until: () => shotDone && ready(0) && ready(1), then: () => {
                tab(1).session.permissionRequested.connect((key, title) => root.betaKey = key);
                tab(1).session.sendPrompt("hello", []);
            } },
            { until: () => root.betaKey !== "", then: () => {
                const box = composer(0);
                box.setText("/al");
                check(box.slashMatches.length > 0 && box.slashMatches[0].name === "all", "/all is offered among the commands");
                box.setText("/all tool notes_read {}");
                box.send();
                check(box.attachments.length === 0, "the message box sends it");
            } },
            { until: () => ready(0) && said(0, "Got it, for all tabs."), then: () => {
                check(said(0, "Sent to alpha. beta is working: it gets it when its turn ends."), "alpha gets it now, and hears beta gets it later");
                check(!said(1, "Got it, for all tabs."), "beta, working, doesn't get it yet");
                tab(1).session.respondPermission(root.betaKey, "reject");
            } },
            { until: () => ready(1) && said(1, "Got it, for all tabs."), then: () => {
                check(said(1, "`notes_read` said:"), "beta gets it when its turn ends, as the user's message");
                check(shows(tab(1), "You – to all tabs") && !shows(tab(1), "[To all tabs]"), "its chat marks it as to all tabs");
                shot("to-all.png");
            } },
            // /msg: to the tabs it names, offered while they're typed.
            { until: () => shotDone && ready(0) && ready(1), then: () => {
                const box = composer(0);
                box.setText("/ms");
                check(box.slashMatches.some(c => c.name === "msg"), "/msg is offered among the commands");
                box.setText("/msg ");
                check(box.slashMatches.map(c => c.name).join(",") === "alpha,beta" && box.slashMatches[0].tab,
                      "after “/msg ” the tabs are offered");
                win.showTab(0);
                shot("msg-tabs.png");
            } },
            { until: () => shotDone, then: () => {
                const box = composer(0);
                box.setText("/msg BE");
                check(box.slashMatches.length === 1 && box.slashMatches[0].name === "beta", "the name begun narrows them, any case");
                box.applySlash(box.slashMatches[0]);
                check(box.toTabs.join(",") === "beta" && box.slashMatches.length === 0, "picking one makes it a chip");
                box.setText("A");
                check(box.slashMatches.map(c => c.name).join(",") === "alpha", "and the others are offered for the next name begun");
                box.toTabs = [];
                box.setText("/msg beta tool");
                check(box.slashMatches.length === 0, "and none once the message has begun");
                box.setText("/msg gamma hi");
                box.send();
                check(said(0, "No tab is called “gamma”. The tabs: alpha, beta."), "a name that is no tab's sends nothing, saying the tabs");
                box.setText("/msg beta tool notes_read {}");
                box.send();
            } },
            { until: () => ready(1) && said(1, "Got it, for tabs beta."), then: () => {
                win.showTab(1);
                check(said(0, "Sent to beta."), "the tab it was sent from says who got it");
                check(shows(tab(1), "You – to beta") && !shows(tab(1), "[To tabs:"), "the chat it went to marks it with the tabs it named");
                check(!said(0, "Got it, for tabs"), "a tab it doesn't name doesn't get it");
                shot("msg.png");
            } },
            // Kept for a working tab the user then closes: dropped, not kept
            // for a new tab given its name.
            { until: () => shotDone && ready(0) && ready(1), then: () => {
                win.showTab(0);
                composer(0).setText("/msg ");
                since = Date.now();
            } },
            { until: () => heads().length === 2 || after(3000), then: () => {
                check(heads().length === 2 && heads()[0].width >= 40, "the tabs offered show their people's heads, big enough to tell apart");
                composer(0).setText("");
                root.betaKey = "";
                tab(1).session.sendPrompt("hello", []);
            } },
            { until: () => root.betaKey !== "", then: () => {
                const box = composer(0);
                box.setText("/msg beta tool notes_read {}");
                box.send();
                check(count(0, "beta is working: it gets it when its turn ends.") === 2, "a /msg to a working tab is kept for it");
                // As closing beta's tab does (win.closeTab).
                tab(0).session.noteBoard.dropFromUser(tab(1).session);
                tab(1).session.respondPermission(root.betaKey, "reject");
                since = Date.now();
            } },
            { until: () => ready(1) && after(1500), then: () => {
                check(count(1, "Got it, for tabs beta.") === 1, "closing its tab drops it, so a new tab of that name won't get it");
                // Step 2: chips.
                win.showTab(0);
                const box = composer(0);
                box.setText("/msg BETA ");
                check(box.toTabs.join(",") === "beta" && box.typed === "", "a name typed after “/msg ” becomes a chip, and leaves the text");
                box.setText("al");
                check(box.slashMatches.length === 1 && box.slashMatches[0].name === "alpha", "with chips, the tabs not chosen are offered for the word begun");
                box.applySlash(box.slashMatches[0]);
                check(box.toTabs.join(",") === "beta,alpha" && box.typed === "", "picking one adds its chip");
                box.removeChip("alpha");
                check(box.toTabs.join(",") === "beta", "× takes one out");
                box.messageTab(tab(0).session.tabId);
                check(box.toTabs.join(",") === "beta,alpha", "a person's “Send a Message to …” adds its chip");
                box.removeChip("alpha");
                check(box.slashMatches.length === 0, "with chips and an empty box, the list stays closed");
                box.setText("alpha tool notes_read {}");
                check(box.toTabs.join(",") === "beta" && box.typed === "alpha tool notes_read {}",
                      "after a chip from a click, a message can start with a tab's name");
                box.removeChip("beta");
                box.setText("/msg beta ");
                box.setText(": alpha tool notes_read {}");
                check(box.toTabs.join(",") === "beta" && box.typed === "alpha tool notes_read {}" && box.namesDone,
                      "a colon ends the names, so the message can start with one");
                check(!!findIn(win.contentItem, c => c.objectName === "toButton" && c.visible), "the To button shows, with more than one tab");
                box.setText("tool notes_read {}"); // (the mock answers this at once)
                shot("msg-chips.png");
            } },
            { until: () => shotDone, then: () => {
                composer(0).send();
                check(composer(0).toTabs.length === 0 && composer(0).typed === "", "sending clears the chips with the text");
            } },
            { until: () => ready(1) && count(1, "Got it, for tabs beta.") === 2, then: () => {
                check(count(1, "`notes_read` said:") >= 2, "the chips' tabs get it, sent as “/msg beta: …”");
                check(!said(0, "Got it, for tabs beta."), "and the others don't");
            } },
            { until: () => true, then: () => {
                tab(0).session.sendPrompt('tool note_send {"to": "all", "text": "To everyone"}', []);
            } },
            { until: () => ready(0) && said(0, "`note_send` said:") && ready(1) && said(1, "To everyone"), then: () => {
                check(said(0, "Sent to the one other agent:\n- beta: It's idle, so it gets it now"), "an agent's note to all is sent to every other agent");
                check(said(1, "[Note from alpha] ") && said(1, "), to all agents:\n\nTo everyone"), "and arrives as a note, saying it went to all");
            } },
            // MAIN.md, the user's instructions for every agent: copied into
            // the system prompt while short, only pointed to when long.
            { until: () => shotDone && ready(0) && prompt().indexOf("MAIN.md test line") >= 0, then: () => {
                check(prompt().indexOf("The user's instructions for every agent in Plasma LLM, from ~/config/plasmallm/MAIN.md") >= 0,
                      "MAIN.md is copied into the agent's instructions, with its path");
                check(prompt().indexOf("Please clean up after your tests: once they have been used, found no problems") >= 0,
                      "and they remind the agent to clean up after its tests");
                check(prompt().indexOf("But keep a script worth using again: save it in ~/config/plasmallm/tools, the tools every agent shares, with a line in its INDEX.md") >= 0,
                      "but to keep a script worth using again in the shared tools, with a line in their index");
                const index = FileUtils.readTextFile("@WORK@/config/plasmallm/tools/INDEX.md").text || "";
                check(index.indexOf("# Tools for every agent") === 0 && index.indexOf("- `name.py ARGUMENTS`: what it does") > 0,
                      "the app made the tools folder and its index when the agent started");
                console.log("WANT a long MAIN.md");
            } },
            { until: () => FileUtils.exists("@WORK@/main-long"), then: () => {
                tab(0).session.newSession();
            } },
            { until: () => ready(0) && prompt().indexOf("Read that file before you act") >= 0, then: () => {
                check(prompt().indexOf("in ~/config/plasmallm/MAIN.md. Read that file") >= 0 && prompt().indexOf("MAIN.md test line") < 0,
                      "a long one is only pointed to");
            } },
            { until: () => true, then: () => {
                // The app's own notes on notes, for the check below.
                for (const i of [0, 1]) {
                    for (const line of tab(i).session.log.split("\n")) {
                        if (line.indexOf("left a note") >= 0 || line.indexOf("Delivered ") >= 0) console.log("APPLOG " + line);
                        if (line.indexOf("Told the new chat") >= 0) console.log("LASTCHAT " + line);
                    }
                }
                say("done");
                Qt.quit();
            } },
        ];
    }
}
"""

check = pt.check


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-notes-")
    for folder in ("alpha", "beta", os.path.join("claude", "sessions")):
        os.makedirs(os.path.join(work, folder))
    alpha, beta = os.path.join(work, "alpha"), os.path.join(work, "beta")
    # The newest chat in alpha's folder is the one open in beta's tab, still going on, so alpha's
    # new chat hears how the one before it ended (TASKLIST item 59).
    open_chat, older_chat = "bbbbbbbb-2222-3333-4444-555555555555", "aaaaaaaa-1111-2222-3333-444444444444"
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {open_chat: {"cwd": beta, "title": "", "updates": [
            {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Work on beta"}},
            {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Working on beta"}}]}}}, f)
    projects = os.path.join(work, ".claude", "projects", re.sub(r"[^A-Za-z0-9]", "-", os.path.normpath(alpha)))
    os.makedirs(projects)
    for chat, age in ((older_chat, 3600), (open_chat, 0)):
        path = os.path.join(projects, chat + ".jsonl")
        with open(path, "w") as f:
            for n, (kind, content) in enumerate((("user", f"Work on chat {chat[:8]}"),
                                                 ("assistant", [{"type": "text", "text": f"Working on chat {chat[:8]}"}]))):
                f.write(json.dumps({"type": kind, "uuid": f"{chat[:8]}-{n}", "timestamp": "2026-11-19T09:00:00.000Z",
                                    "message": {"role": kind, "content": content}}, separators=(",", ":")) + "\n")
        os.utime(path, (time.time() - age, time.time() - age))
    tabs = json.dumps([{"folder": alpha, "chatId": ""}, {"folder": beta, "chatId": open_chat}])
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                "sidePanelVisible=false\n"
                f"\n[Window]\ncurrentTab=1\nwidth=1000\nheight=800\ntabs={json.dumps(tabs)}\n")
    os.makedirs(os.path.join(work, "config", "plasmallm"))
    main_md = os.path.join(work, "config", "plasmallm", "MAIN.md")
    with open(main_md, "w") as f:
        f.write("# For every agent\n\nA MAIN.md test line.\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1",
               MOCK_SYSTEM_PROMPT_FILE=os.path.join(work, "system-prompt.txt"))
    print(f"Working in {work}")
    log = os.path.join(work, "window.log")
    try:
        app = subprocess.Popen(["timeout", "180", pt.PREVIEW, "--config", config, "--verbose",
                                "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                                "--qml", harness],
                               env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT, cwd=ROOT, start_new_session=True)
        # When the harness asks, MAIN.md grows past what's copied in (16 KB).
        def grow():
            while app.poll() is None:
                if os.path.exists(log) and "WANT a long MAIN.md" in open(log, errors="replace").read():
                    with open(main_md, "w") as f:
                        f.write("# For every agent\n\n" + "A long line of instructions.\n" * 700)
                    open(os.path.join(work, "main-long"), "w").close()
                    return
                time.sleep(0.2)
        threading.Thread(target=grow, daemon=True).start()
        try:
            app.wait(200)
        except subprocess.TimeoutExpired:
            os.killpg(app.pid, signal.SIGKILL)
            app.wait()
        with open(log, errors="replace") as f:
            text = f.read()
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(status == "ok", what)
        # The test's own warning, echoed in the transcript from read_log, isn't an error.
        errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)
                  and "A test warning for read_log" not in line]
        check(not errors, "no QML errors", errors[:5])
        check("STEP done" in text, "the run finished")
        stores = glob.glob(os.path.join(work, "data", "**", "agent-notes*.json"), recursive=True)
        check(len(stores) == 1, "the notes are kept in a file in the app's data folder", stores)
        check(stat.S_IMODE(os.stat(stores[0]).st_mode) == 0o600, "that only the user can read")
        last_chat = [line for line in text.splitlines() if "LASTCHAT" in line]
        check(len(last_chat) == 1 and f"chat {older_chat} ended" in last_chat[0],
              "a new chat hears how the last chat in its folder ended, not the one still open in another tab", last_chat)
        notes_lines = [line for line in text.splitlines() if "APPLOG" in line]
        check(notes_lines and all("Hello" not in line and "ping" not in line and "note:" not in line for line in notes_lines),
              "the app's log says who left a note for whom, not what it says", notes_lines[:3])
    except AssertionError as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The window: {work}/notes.png, notes-shown.png, to-all.png, msg-tabs.png and msg.png")


if __name__ == "__main__":
    main()
