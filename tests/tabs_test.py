#!/usr/bin/env python3
"""Tests, headless, the window's tabs (preview/Preview.qml, ProjectTab.qml):
one agent per project tab, restored after a restart, with phone access
following the tab in front.

    python3 tests/tabs_test.py

It runs the real window with the mock agent three times, through a harness
(plasmallm-preview --qml) that drives it, in a throwaway home:
1. two saved tabs (projects alpha and beta) come back; a phone (as in
   phone_test.py) follows the tab in front; markers, History, a second tab on
   a folder, closing tabs; then restart_app, which waits for the other tab;
2. the window after that restart: the same tabs, the restart notice;
3. a normal start while another Claude has beta's chat: beta's tab starts a
   new one.
The two tabs are saved as a screenshot, tabs.png in the run's folder.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

os.environ.setdefault("PHONE_TEST_PORT", "18768")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHAT_A, CHAT_B = "mock-alpha-chat", "mock-beta-chat"

HARNESS = """
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property var keys: ({})
    property var keyed: []
    property bool shotDone: false

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function go(name) { return FileUtils.exists("@WORK@/go-" + name); }
    function tab(i) { return win.tabList[i]; }
    function ready(i) { return win.tabList.length > i && tab(i).session.status === AgentSession.Ready && tab(i).session.sessionId.length > 0; }
    function answer(i) { tab(i).session.respondPermission(keys[tab(i).session.sessionId], "allow"); }
    function said(i, text) { return tab(i).session.chat.transcript().indexOf(text) >= 0; }
    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) find(d[i], test, found);
        return found;
    }
    // The pixel people above tab i's message box, and the pose of one.
    function strip(i) { return find(win.contentItem, o => ("people" in o) && ("chatTabs" in o) && o.session === tab(i).session, [])[0]; }
    function people(s) { return s ? find(s, o => ("modelData" in o) && typeof o.activate === "function", []) : []; }
    // The break room at the strip's end (TASKLIST item 31), if it shows.
    function room(s) { const r = s ? find(s, o => typeof o.openMenu === "function", [])[0] : null; return r && r.visible ? r : null; }
    function pose(cell) { const p = find(cell, o => ("pose" in o) && ("look" in o), [])[0]; return p ? p.pose : "?"; }
    // A menu's close item (a person's "Close the Tab", or the break room's ✕ for session).
    function closer(owner, session) {
        let menu = null;
        if (typeof owner.offerBreak === "function") {
            // The people share their strip's menu, set to the one it's for.
            let s = owner.parent;
            while (s && !(("people" in s) && ("chatTabs" in s))) s = s.parent;
            menu = s ? find(s, o => o.objectName === "personMenu", [])[0] : null;
            if (menu) menu.person = owner.modelData;
        } else {
            menu = find(owner, o => typeof o.itemAt === "function" && ("count" in o), [])[0];
        }
        for (let i = 0; menu && i < menu.count; ++i) {
            const item = menu.itemAt(i);
            if (session && item.modelData !== session) continue;
            const c = find(item, o => o.objectName === "closeTab", [])[0];
            if (c) return c;
        }
        return null;
    }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        listen(); // the tabs it opened at start
        steps = @STAGE@ === 1 ? fresh() : @STAGE@ === 2 ? afterRestart() : @STAGE@ === 3 ? otherClaude() : fromSingle();
    }
    // Remembers each tab's approval key, to answer it.
    function listen() {
        for (const t of win.tabList) {
            if (keyed.indexOf(t.session) < 0) {
                keyed.push(t.session);
                const session = t.session;
                session.permissionRequested.connect((key, title) => root.keys[session.sessionId] = key);
            }
        }
    }
    Connections {
        target: root.win
        function onTabListChanged() { root.listen(); }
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

    function fresh() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(win.tabList.length === 2 && tab(0).session.sessionId === "@CHAT_A@" && tab(1).session.sessionId === "@CHAT_B@",
                      "the two saved tabs come back, each with its own chat");
                check(tab(0).session !== tab(1).session && tab(0).session.running && tab(1).session.running, "each with its own agent");
                check(win.currentTab === tab(1), "the saved front tab is in front");
                check(win.title === "Fix the build — beta — Plasma LLM", "the window's title names its chat and project: " + win.title);
                check(win.phone.session === tab(1).session, "phone access follows the tab in front");
                say("ready");
            } },
            { until: () => go("phone-joined") }, // the phone sends a prompt
            { until: () => tab(1).activity === "approval", then: () => {
                check(true, "a tab waiting for an approval is marked");
                say("b-asking");
            } },
            { until: () => go("phone-asked"), then: () => {
                win.showTab(0);
                check(win.phone.session === tab(0).session, "another tab in front: phone access follows it");
                say("switched");
            } },
            { until: () => go("phone-switched"), then: () => { win.showTab(1); say("back"); } },
            { until: () => go("phone-back"), then: () => {
                check(win.currentTab === tab(0), "a phone opening a chat another tab has brings that tab to the front");
                win.showTab(1);
                answer(1);
            } },
            { until: () => tab(1).session.status === AgentSession.Ready && said(1, "All done."), then: () => {
                check(tab(1).activity === "", "a turn finished in front isn't marked");
                tab(0).session.onBreak = true;
                check(people(strip(1)).length === 1 && people(strip(1))[0].here && room(strip(1)) !== null,
                      "a tab on a break leaves the strip for the break room at its end");
                tab(0).session.sendPrompt("hello", []);
            } },
            { until: () => tab(0).activity === "approval", then: () => {
                check(true, "a tab in the back waiting for an approval is marked");
                check(!tab(0).session.onBreak && room(strip(1)) === null, "asking for an approval brings it back from the break room");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/tabs.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                const cells = people(strip(1));
                check(cells.length === 2 && cells[0].modelData === tab(0).session && cells[1].here,
                      "the pixel people above the message box: both tabs' agents, this tab's highlighted");
                check(pose(cells[0]) === "ask" && pose(cells[1]) === "sleep",
                      "each posed by what it's doing: alpha's hand up for the approval, beta asleep (" + pose(cells[0]) + ", " + pose(cells[1]) + ")");
                const persons = cells.map(c => find(c, o => ("pose" in o) && ("look" in o), [])[0]);
                check(persons[0].personId === tab(0).session.tabId && persons[1].personId === tab(1).session.tabId
                      && persons.every(p => p.animated) && persons[1].moving && persons[1].momentText.indexOf("sign zzz") >= 0,
                      "they move as on DroidACP (Show animations is on): each by its tab's id, beta's Zzz rising (" + persons[1].momentText + ")");
                cells[0].activate();
                check(win.currentTab === tab(0), "a click on alpha's person brings its tab to the front");
                win.showTab(1);
                answer(0);
            } },
            { until: () => tab(0).activity === "finished", then: () => {
                check(true, "a turn finished in the back is marked until seen");
                win.showTab(0);
                check(tab(0).activity === "", "seeing it clears the mark");
                check(win.title === "Roll some dice — alpha — Plasma LLM", "the title follows: " + win.title);
                win.showTab(1);
                check(win.chatTabs.show("@CHAT_A@", tab(1).session) && win.currentTab === tab(0),
                      "History opening a chat another tab has brings that tab to the front");
                check(!win.chatTabs.show("mock-elsewhere", tab(0).session), "other chats open as usual");
                win.openTab("@BETA@");
            } },
            { until: () => ready(2), then: () => {
                check(tab(2).session.sessionId !== "@CHAT_B@", "a second tab on a folder starts a new chat, not the first tab's");
                check(win.currentTab === tab(2), "a new tab comes to the front");
                // The break room's ✕, as on DroidACP (TASKLIST item 61).
                const leaving = tab(2).session;
                leaving.onBreak = true;
                const x = closer(room(strip(2)), leaving);
                check(strip(2).canClose && x !== null && x.text.indexOf("Close the Tab") === 0,
                      "the break room has a ✕ beside the person on a break");
                x.clicked();
                check(win.tabList.length === 2 && win.currentTab === tab(1) && win.tabList.every(t => t.session !== leaving),
                      "the ✕ closes that tab, and the one before it comes to the front");
                tab(1).session.sendPrompt("hello", []);
            } },
            { until: () => tab(1).activity === "approval", then: () => {
                const item = closer(people(strip(1))[1]);
                check(item !== null && item.text === "Close the Tab", "a person's menu offers Close the Tab");
                item.triggered();
                const asked = find(win, o => ("subtitle" in o) && o.title === "Close the Tab?", [])[0];
                check(win.tabList.length === 2 && asked && asked.visible,
                      "closing a tab whose agent is working asks first, from the person's menu too");
                asked.close();
                tab(0).session.sendPrompt('tool restart_app {"rebuild": false}', []);
            } },
            { until: () => win.pendingRestart !== null, then: () => {
                check(true, "restart_app waits for the other tab's agent");
                tab(1).session.onBreak = true; // kept across the restart
                answer(1); // then the window quits for the restart
            } },
        ];
    }

    function afterRestart() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(tab(0).session.sessionId === "@CHAT_A@" && tab(1).session.sessionId === "@CHAT_B@", "after the restart, the same tabs and chats");
                check(win.currentTab === tab(0), "the tab that restarted is in front");
                check(tab(1).session.onBreak && !tab(0).session.onBreak && people(strip(0)).length === 1 && room(strip(0)) !== null,
                      "a tab on a break is still in the break room after the restart");
                win.showTab(1);
                check(!tab(1).session.onBreak, "its tab coming to the front brings it back");
                win.showTab(0);
            } },
            { until: () => said(0, "Back after the restart."), then: () => {
                check(!said(1, "restarted"), "only that tab's agent is told of the restart");
                say("done");
                Qt.quit();
            } },
        ];
    }

    // A restart from a window before tabs: no saved tabs, --resume and --cwd.
    function fromSingle() {
        return [
            { until: () => ready(0) && said(0, "Back after the restart."), then: () => {
                check(win.tabList.length === 1 && tab(0).session.sessionId === "@CHAT_A@",
                      "a restart without saved tabs reopens that chat in one tab, not two");
                check(strip(0) && !strip(0).canClose, "the only tab can't be closed from its person's menu or the break room");
                say("done");
                Qt.quit();
            } },
        ];
    }

    function otherClaude() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(tab(0).session.sessionId === "@CHAT_A@", "a tab's chat reopens");
                check(tab(1).session.sessionId !== "@CHAT_B@" && said(1, "This tab's chat is open in another Claude (terminal Claude, in tmux window 3)"),
                      "but not while another Claude has it: a new chat, saying so");
                say("done");
                Qt.quit();
            } },
        ];
    }
}
"""

check = pt.check


def run_stage(work, stage, args, env, config="preview.conf"):
    harness = os.path.join(work, f"harness{stage}.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@STAGE@", str(stage)).replace("@ROOT@", ROOT).replace("@WORK@", work)
                .replace("@CHAT_A@", CHAT_A).replace("@CHAT_B@", CHAT_B).replace("@BETA@", os.path.join(work, "beta")))
    log = os.path.join(work, f"stage{stage}.log")
    out = open(log, "w")
    app = subprocess.Popen(["timeout", "120", pt.PREVIEW, "--config", os.path.join(work, config), "--verbose",
                            "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness] + args,
                           env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return app, log


def results(log):
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])
    return text


def phone_part(log):
    """Stage 1's phone: joins beta's chat, then follows the tabs."""
    pt.wait_for_log(log, "STEP ready")
    phone = pt.Phone(pt.OWN_PHONE, "phone")
    meta = phone.initialize(companion=True)["_meta"]["plasmallm"]
    check(meta["sessionId"] == CHAT_B, "a phone joins the chat of the tab in front", meta)
    phone.request("session/load", {"sessionId": CHAT_B, "cwd": meta["cwd"]})

    # The break room (protocol 19): alpha's person, in the back, there and back.
    state = phone.wait(lambda m: m.get("method") == "_plasmallm/state", what="state")["params"]
    alpha_tab = state["tabs"][0]["tabId"]
    check([t.get("title") for t in state["tabs"]] == ["Roll some dice", "Fix the build"],
          "the tab list has each tab's title, also one whose chat the chat list left out", state["tabs"])
    check(phone.request("_plasmallm/break", {"tabId": alpha_tab, "onBreak": True}) == {}, "a device sends a tab's person to the break room")
    away = phone.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["tabs"][0].get("onBreak"), what="alpha on a break")
    check(away["params"]["tabs"][0]["onBreak"] is True and "onBreak" not in away["params"]["tabs"][1] and away["params"]["sessionId"] == CHAT_B,
          "every device hears it in the tab list (protocol 19); the chat shown stays", away["params"]["tabs"])
    pt.expect_error("a tab that isn't there", lambda: phone.request("_plasmallm/break", {"tabId": "nope", "onBreak": True}), reason="no_tab")
    pt.expect_error("no onBreak", lambda: phone.request("_plasmallm/break", {"tabId": alpha_tab}), reason="invalid_params")
    phone.request("_plasmallm/break", {"tabId": alpha_tab, "onBreak": False})
    phone.wait(lambda m: m.get("method") == "_plasmallm/state" and "onBreak" not in m["params"]["tabs"][0], what="alpha back")
    check(True, "and brings it back")
    prompt = phone.send_request("session/prompt", {"sessionId": CHAT_B, "prompt": [{"type": "text", "text": "hello"}]})
    open(os.path.join(os.path.dirname(log), "go-phone-joined"), "w").close()

    pt.wait_for_log(log, "STEP b-asking")
    asked = phone.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    tool_call = asked["params"]["toolCall"]["toolCallId"]
    check(True, "and is asked for the approval")
    open(os.path.join(os.path.dirname(log), "go-phone-asked"), "w").close()

    pt.wait_for_log(log, "STEP switched")
    resolved = phone.wait(lambda m: m.get("method") == "_plasmallm/permission_resolved", what="permission_resolved")
    check(resolved["params"] == {"sessionId": CHAT_B, "toolCallId": tool_call}, "another tab in front: the approval asked is dropped", resolved)
    ended = phone.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"].get("state") == "ended", what="turn ended")
    check(ended["params"] == {"sessionId": CHAT_B, "state": "ended", "stopReason": "cancelled", "stillRunning": True},
          "the turn left ends for the phone, still running in its tab", ended)
    answer = phone.answer(prompt, "session/prompt")
    check(answer == {"stopReason": "cancelled", "_meta": {"plasmallm": {"stillRunning": True}}},
          "and so does the phone's prompt", answer)
    state = phone.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == CHAT_A, what="state for alpha")
    check(state["params"]["cwd"].endswith("/alpha") and not state["params"]["busy"], "then the state names the other tab's chat", state)
    tabs = [(t["sessionId"], t["busy"], t["front"]) for t in state["params"].get("tabs", [])]
    check(tabs == [(CHAT_A, False, True), (CHAT_B, True, False)] and state["params"]["tabs"][0]["cwd"].endswith("/alpha"),
          "and lists every tab's chat, with the one still working in the back (protocol 8)", state["params"].get("tabs"))
    activities = [t.get("activity") for t in state["params"].get("tabs", [])]
    check(activities == ["idle", "permission"], "each tab says what its agent is doing: beta waits for an approval (protocol 9)",
          state["params"].get("tabs"))
    phone.inbox.clear()  # what came before the switch back
    open(os.path.join(os.path.dirname(log), "go-phone-switched"), "w").close()

    pt.wait_for_log(log, "STEP back")
    state = phone.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == CHAT_B, what="state for beta")
    check(state["params"]["busy"], "back to beta, mid-turn", state)
    phone.inbox.clear()
    phone.request("session/load", {"sessionId": CHAT_B, "cwd": state["params"]["cwd"]})
    phone.wait(lambda m: m.get("method") == "session/request_permission", what="permission request again")
    check(True, "opening it again, the phone is asked for its approval again")
    phone.inbox.clear()
    alpha = os.path.join(os.path.dirname(log), "alpha")
    phone.request("session/load", {"sessionId": CHAT_A, "cwd": alpha})
    phone.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == CHAT_A, what="state for alpha")
    check(True, "the phone opens a chat a tab in the back has, and joins it there")
    open(os.path.join(os.path.dirname(log), "go-phone-back"), "w").close()
    return phone


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-tabs-")
    alpha, beta = os.path.join(work, "alpha"), os.path.join(work, "beta")
    sessions = os.path.join(work, "claude", "sessions")
    for folder in (alpha, beta, sessions):
        os.makedirs(folder)
    for folder in (alpha, beta):
        with open(os.path.join(folder, "hello.py"), "w") as f:
            f.write('def greet(name):\n    return f"Hello, {name}!"\n')
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {
            CHAT_A: {"cwd": alpha, "title": "Roll some dice", "updatedAt": "2026-11-25T16:00:00.000Z", "updates": [
                {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Roll some dice"}}]},
            CHAT_B: {"cwd": beta, "title": "Fix the build", "updatedAt": "2026-11-25T17:00:00.000Z", "updates": [
                {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Fix the build"}}]}}}, f)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": alpha, "chatId": CHAT_A, "title": "Roll some dice"},
                       {"folder": beta, "chatId": CHAT_B, "title": "Fix the build"}])
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={pt.PORT}\nautoStart=true\nresumeLastChat=true\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=1\ntabs={json.dumps(tabs)}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    other = None
    try:
        print("Two tabs, and a phone")
        # Alpha's chat isn't in the chat list (as past the pages read, with many chats): its tab keeps its saved title.
        app, log = run_stage(work, 1, [], dict(env, MOCK_LIST_HIDE=CHAT_A))
        try:
            phone = phone_part(log)
            app.wait(90)
        finally:
            if app.poll() is None:
                app.kill()
        text = results(log)
        check("PREVIEW restart waits for beta" in text and f"PREVIEW restarting for restart_app: {CHAT_A}" in text,
              "and restarts once it has finished")
        phone.close()
        with open(config) as f:
            saved = re.search(r"^tabs=(.*)$", f.read(), re.M).group(1)
        saved = json.loads(json.loads(saved))
        check([(t["folder"], t["chatId"]) for t in saved] == [(alpha, CHAT_A), (beta, CHAT_B)], "the tabs are saved", saved)
        check(saved[1].get("onBreak") is True and "onBreak" not in saved[0], "with beta's break", saved)

        print("After the restart")
        app, log = run_stage(work, 2, ["--resume", CHAT_A, "--cwd", alpha, "--after-restart"], env)
        app.wait(90)
        check("STEP done" in results(log), "the run finished")

        print("Another Claude has a tab's chat")
        other = subprocess.Popen(["sleep", "600"])
        with open(os.path.join(sessions, f"{other.pid}.json"), "w") as f:
            json.dump({"pid": other.pid, "procStart": pt.proc_start(other.pid), "sessionId": CHAT_B, "cwd": beta,
                       "name": "terminal Claude", "status": "idle", "tmux": "claude:@1.%6"}, f)
        app, log = run_stage(work, 3, [], env)
        app.wait(90)
        check("STEP done" in results(log), "the run finished")
        os.remove(os.path.join(sessions, f"{other.pid}.json"))

        print("A restart from a window before tabs")
        with open(os.path.join(work, "single.conf"), "w") as f:
            f.write("[%General]\nautoStart=true\nresumeLastChat=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n")
        app, log = run_stage(work, 4, ["--resume", CHAT_A, "--cwd", alpha, "--after-restart"], env, "single.conf")
        app.wait(90)
        check("STEP done" in results(log), "the run finished")
    except (AssertionError, TimeoutError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    finally:
        if other:
            other.kill()
    print(f"All {pt.passed} checks passed. The tabs: {work}/tabs.png")


if __name__ == "__main__":
    main()
