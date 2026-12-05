#!/usr/bin/env python3
"""Headless test of companion protocol 25 (docs/device-own-tab.md): each
device follows its own tab in the window, so the laptop and a phone can show
two chats at once.

    python3 tests/own_tab_test.py            (after building)

Like tests/tabs_test.py, it runs the window with the mock agent through a
harness that drives it, in a throwaway home: two saved tabs (alpha and beta,
beta in front), phone access and the tablet's tools on. A phone and a tablet
on protocol 25, and for a while one on 24, connect as DroidACP would:
- each starts on the front tab and then follows the tab whose chat it opens;
  the laptop's front tab stays put, and a laptop switch moves neither (the
  one on 24 follows it, as before);
- a turn and a tablet action's approval in a tab in the back: the phone
  following it answers, the tablet hears it waits (permission_elsewhere);
- the tablet hears of a person's message in a chat it doesn't show
  (person_message), from the phone or the laptop, but not in its own;
- a new chat, or a chat no tab has, reuses the device's own tab when it's
  free, else opens in a new tab in the back (newTab); with sameTab
  (protocol 32) a new chat reuses it even in front on the laptop, though
  not while another device follows it;
- closing a tab a device follows moves it to the front tab, ending its turn.
The window is saved as a screenshot, own_tab.png in the run's folder.
"""

import json
import os
import re
import subprocess
import sys
import tempfile

os.environ.setdefault("PHONE_TEST_PORT", "18783")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHAT_A, CHAT_B, CHAT_C = "mock-alpha-chat", "mock-beta-chat", "mock-beta-docs"
TABLET_ENTRY = {"type": "acp", "name": "Test tablet", "serverId": "test:tablet-25"}

HARNESS = """
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property bool shotDone: false

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function go(name) { return FileUtils.exists("@WORK@/go-" + name); }
    function tab(i) { return win.tabList[i]; }
    function ready(i) { return win.tabList.length > i && tab(i).session.status === AgentSession.Ready && tab(i).session.sessionId.length > 0; }
    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) find(d[i], test, found);
        return found;
    }
    // The pixel people above tab i's message box, and tab i's button in the tab bar.
    function strip(i) { return find(win.contentItem, o => ("people" in o) && ("chatTabs" in o) && o.session === tab(i).session, [])[0]; }
    function people(s) { return s ? find(s, o => ("modelData" in o) && typeof o.activate === "function", []) : []; }
    function tabButton(i) { return find(win.contentItem, o => ("checked" in o) && ("tab" in o) && o.tab === tab(i), [])[0]; }
    function shown(item, source) { return find(item, o => o.source === source && o.visible, []).length; }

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
    Timer { interval: 150000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }

    function run() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(win.currentTab === tab(1), "beta's tab is in front");
                say("ready");
            } },
            { until: () => go("switch"), then: () => {
                win.showTab(0);
                check(win.currentTab === tab(0), "the laptop brings alpha's tab to the front");
                say("switched");
            } },
            { until: () => go("laptop-beta"), then: () => {
                tab(1).session.sendPrompt("say Hello from the laptop", []);
                say("laptop-beta");
            } },
            // The marks for the devices following a tab (TASKLIST item 61).
            { until: () => go("marks"), then: () => {
                const phoneOn = tab(1).devices, tabletOn = tab(0).devices;
                check(phoneOn.length === 1 && !phoneOn[0].tablet && tabletOn.length === 1 && tabletOn[0].tablet,
                      "the window knows which device follows which tab: " + JSON.stringify([tabletOn, phoneOn]));
                check(tab(1).devicesText === phoneOn[0].name + " follows this tab", "the tooltip names it: " + tab(1).devicesText);
                check(tab(1).activity === "" && !tab(1).unread,
                      "a turn that ended in a tab in the back gets no green dot when a phone following the tab saw it");
                // One icon for phones and tablets alike, with a green dot (item 62).
                const dots = item => find(item, o => o.objectName === "deviceDot" && o.visible && o.parent.visible, []).length;
                check([0, 1].every(i => shown(tabButton(i), "smartphone") === 1 && shown(tabButton(i), "tablet") === 0 && dots(tabButton(i)) === 1),
                      "the tab bar shows a phone with a green dot on both tabs, the tablet's too");
                const cells = people(strip(0));
                check(cells.length === 2 && [0, 1].every(i => shown(cells[i], "smartphone") === 1 && shown(cells[i], "tablet") === 0 && dots(cells[i]) === 1),
                      "so do their pixel people");
                check(cells[1].label.indexOf(tab(1).devicesText) > 0, "and the person's tooltip");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/marks.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                shotDone = false;
                // Settings, Pixel people: "Pixel people only".
                win.settings.showTabBar = false;
            } },
            { until: () => !tabButton(0).visible, then: () => {
                const cells = people(strip(0));
                const names = cells.map(c => find(c, o => ("elide" in o) && o.visible && o.text === c.tabItem.projectName, []).length);
                check(strip(0).named && names.join() === "1,1", "pixel people only: no tab bar, and each person carries its tab's name");
                check(find(strip(0), o => o.icon && o.icon.name === "tab-new" && o.visible, []).length === 1, "with a + for a new tab at the strip's end");
                const header = find(win.contentItem, o => ("restartHere" in o) && o.session === tab(0).session, [])[0];
                check(header && header.restartHere, "and the window's restart in the header's More menu");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/people_only.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                shotDone = false;
                win.settings.showTabBar = true;
                check(tabButton(0).visible && !strip(0).named, "the tab bar comes back");
                say("marks");
            } },
            { until: () => go("laptop-alpha"), then: () => {
                tab(0).session.sendPrompt("say Seen by the tablet", []);
                say("laptop-alpha");
            } },
            { until: () => go("close"), then: () => {
                check(win.tabList.length === 4 && win.currentTab === tab(0),
                      "the devices' chats opened in tabs in the back: alpha's is still in front (" + win.tabList.length + " tabs)");
                win.closeTab(2, true);
                check(win.tabList.length === 3 && win.currentTab === tab(0), "the laptop closes the tablet's tab; alpha's stays in front");
                say("closed");
            } },
            { until: () => go("shot"), then: () => {
                check(tab(0).title !== "Roll some dice", "after a fresh start the tab drops the last chat's title: " + tab(0).title);
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/own_tab.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => { say("done"); Qt.quit(); } },
        ];
    }
}
"""

check = pt.check


def init(phone, protocol=25):
    """initialize as DroidACP does with a PlasmaLLM profile; its _meta.plasmallm."""
    return phone.request("initialize", {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "own-tab-test", "version": "1"},
                                        "_meta": {"plasmallm": {"protocol": protocol}}})["_meta"]["plasmallm"]


def is_state(m, test=lambda s: True):
    return m.get("method") == "_plasmallm/state" and test(m["params"])


def is_turn(m, state, tab_id=None):
    return (m.get("method") == "_plasmallm/turn" and m["params"].get("state") == state
            and (tab_id is None or m["params"].get("tabId") == tab_id))


def is_note(m, method, test=lambda p: True):
    return m.get("method") == method and test(m["params"])


def no_message(who, predicate, seconds, what):
    """True when nothing matching arrives within `seconds`; a match is kept."""
    try:
        m = who.wait(predicate, seconds, what)
    except TimeoutError:
        return True
    who.inbox.insert(0, m)
    return False


def front_index(state):
    return [t["front"] for t in state["tabs"]].index(True)


def go(work, name):
    open(os.path.join(work, "go-" + name), "w").close()


def devices_part(work, log, alpha, beta):
    pt.wait_for_log(log, "STEP ready")

    print("Each device starts on the front tab")
    phone = pt.Phone(pt.OWN_PHONE, "phone")
    meta = init(phone)
    alpha_id, beta_id = meta["tabs"][0]["tabId"], meta["tabs"][1]["tabId"]
    check(meta["protocol"] >= 27 and meta["sessionId"] == CHAT_B and meta["tabId"] == beta_id,
          "a device on 25 starts on the front tab's chat, with its tabId", {k: meta.get(k) for k in ("protocol", "sessionId", "tabId")})
    check([t["devices"] for t in meta["tabs"]] == [0, 1], "each tab says how many devices follow it, this one included", meta["tabs"])
    result = phone.request("session/load", {"sessionId": CHAT_B, "cwd": beta, "mcpServers": []})
    check(result["_meta"]["plasmallm"]["tabId"] == beta_id and "newTab" not in result["_meta"]["plasmallm"],
          "it opens that chat in that tab, not a new one", result["_meta"]["plasmallm"].get("tabId"))

    tablet = pt.Phone(pt.OWN_TABLET, "tablet")
    init(tablet)
    result = tablet.request("session/load", {"sessionId": CHAT_A, "cwd": alpha, "mcpServers": [TABLET_ENTRY]})
    check(result["_meta"]["plasmallm"]["tabId"] == alpha_id and "newTab" not in result["_meta"]["plasmallm"],
          "a second device opens the chat of a tab in the back, and follows that tab")
    state = tablet.wait(lambda m: is_state(m, lambda s: s["sessionId"] == CHAT_A), what="the tablet's state")["params"]
    check(state["tabId"] == alpha_id and front_index(state) == 1, "the laptop's front tab stays where it was", state["tabs"])
    state = phone.wait(lambda m: is_state(m, lambda s: [t["devices"] for t in s["tabs"]] == [1, 1]), what="the phone's state")["params"]
    check(state["sessionId"] == CHAT_B and state["tabId"] == beta_id, "the phone stays on beta's chat; both tabs have a device")

    older = pt.Phone(pt.OWN_PHONE, "phone on 24")
    meta = init(older, 24)
    check(meta["sessionId"] == CHAT_B and "tabId" not in meta and all("devices" not in t for t in meta["tabs"]),
          "a device on 24 shows the front tab's chat, without tabId or devices", meta)

    print("The laptop switches tabs")
    phone.inbox.clear()
    tablet.inbox.clear()
    go(work, "switch")
    pt.wait_for_log(log, "STEP switched")
    state = phone.wait(lambda m: is_state(m, lambda s: front_index(s) == 0), what="the switch")["params"]
    check(state["sessionId"] == CHAT_B and state["tabId"] == beta_id, "a switch on the laptop doesn't move the phone", state)
    check([t["devices"] for t in state["tabs"]] == [2, 1], "the device on 24 moved with it, the others didn't", state["tabs"])
    state = tablet.wait(lambda m: is_state(m, lambda s: front_index(s) == 0), what="the switch")["params"]
    check(state["sessionId"] == CHAT_A and state["tabId"] == alpha_id, "nor the tablet")
    state = older.wait(lambda m: is_state(m, lambda s: s["sessionId"] == CHAT_A), what="the 24 device's new chat")["params"]
    check("tabId" not in state, "the device on 24 follows the front tab, as before")
    check(not [m for m in phone.inbox if m.get("method") in ("_plasmallm/turn", "_plasmallm/permission_resolved")],
          "the phone's chat goes on: nothing ended for it", phone.inbox)
    older.close()

    print("A tablet action waits for approval in a tab the tablet doesn't show")
    phone.inbox.clear()
    tablet.inbox.clear()
    prompt = phone.send_request("session/prompt", {"sessionId": CHAT_B, "prompt": [{"type": "text", "text": "tablet tap {}"}]})
    started = tablet.wait(lambda m: is_turn(m, "started", beta_id), what="beta's turn")["params"]
    check(started["sessionId"] == CHAT_B and started["by"] == "user", "every device on 25 hears every tab's turns, with tabId", started)
    told = tablet.wait(lambda m: is_note(m, "_plasmallm/person_message"), what="person_message")["params"]
    check(told == {"sessionId": CHAT_B, "tabId": beta_id, "text": "tablet tap {}"},
          "the tablet hears the phone's message in a chat it doesn't show", told)
    asked = phone.wait(lambda m: m.get("method") == "session/request_permission", what="the tap's approval")
    tool_call = asked["params"]["toolCall"]["toolCallId"]
    check(asked["params"]["sessionId"] == CHAT_B, "the phone following that tab is asked to approve the tap")
    elsewhere = tablet.wait(lambda m: is_note(m, "_plasmallm/permission_elsewhere"), what="permission_elsewhere")["params"]
    check(elsewhere == {"sessionId": CHAT_B, "toolCallId": tool_call, "reason": "driven_device"},
          "the tablet hears that one of its actions waits for approval elsewhere", elsewhere)
    check(no_message(tablet, lambda m: m.get("method") == "session/request_permission", 1, "an approval"), "but isn't asked itself")
    phone.send({"jsonrpc": "2.0", "id": asked["id"], "result": {"outcome": {"outcome": "selected", "optionId": "reject"}}})
    resolved = tablet.wait(lambda m: is_note(m, "_plasmallm/permission_resolved"), what="permission_resolved")["params"]
    check(resolved == {"sessionId": CHAT_B, "toolCallId": tool_call}, "the phone rejects it, and the tablet hears it's settled", resolved)
    check(phone.answer(prompt, "session/prompt")["stopReason"] == "end_turn", "the phone's turn ends")
    tablet.wait(lambda m: is_turn(m, "ended", beta_id), what="beta's turn ending")
    phone.wait(lambda m: is_turn(m, "ended", beta_id), what="beta's turn ending")

    print("The laptop types in the tabs")
    tablet.inbox.clear()
    phone.inbox.clear()
    go(work, "laptop-beta")
    told = tablet.wait(lambda m: is_note(m, "_plasmallm/person_message"), what="person_message")["params"]
    check(told == {"sessionId": CHAT_B, "tabId": beta_id, "text": "say Hello from the laptop"},
          "the tablet hears the laptop's message in a chat it doesn't show", told)
    phone.wait(lambda m: is_turn(m, "ended", beta_id), what="beta's turn ending")
    check("Hello from the laptop" in phone.texts("agent_message_chunk"), "the phone following that tab sees the answer")
    tablet.wait(lambda m: is_turn(m, "ended", beta_id), what="beta's turn ending")
    go(work, "marks")
    pt.wait_for_log(log, "STEP marks")
    tablet.inbox.clear()
    phone.inbox.clear()
    go(work, "laptop-alpha")
    tablet.wait(lambda m: is_turn(m, "ended", alpha_id), what="alpha's turn ending")
    check(tablet.texts("user_message_chunk") == "say Seen by the tablet" and "Seen by the tablet" in tablet.texts("agent_message_chunk"),
          "the tablet sees the laptop's message in its own chat")
    check(not [m for m in tablet.inbox if m.get("method") == "_plasmallm/person_message"], "so isn't told of it again")
    phone.wait(lambda m: is_turn(m, "ended", alpha_id), what="alpha's turn ending")
    check(not phone.updates(), "the phone hears that alpha's turn ran, but none of its chat", phone.updates())

    print("New chats and other chats")
    phone.inbox.clear()
    result = phone.request("session/new", {"cwd": beta, "mcpServers": []})
    fresh = result["sessionId"]
    check(fresh not in (CHAT_A, CHAT_B) and result["_meta"]["plasmallm"]["tabId"] == beta_id and "newTab" not in result["_meta"]["plasmallm"],
          "a new chat reuses the device's own tab, free in the back", result["_meta"]["plasmallm"].get("tabId"))
    state = phone.wait(lambda m: is_state(m, lambda s: s["sessionId"] == fresh), what="the new chat's state")["params"]
    check(len(state["tabs"]) == 2 and front_index(state) == 0, "no tab is added, and alpha's stays in front", state["tabs"])

    result = tablet.request("session/new", {"cwd": alpha, "mcpServers": [TABLET_ENTRY]})
    tablet_chat, tablet_tab = result["sessionId"], result["_meta"]["plasmallm"]["tabId"]
    check(tablet_tab not in (alpha_id, beta_id) and result["_meta"]["plasmallm"].get("newTab") is True,
          "a device whose tab is the laptop's front one gets a new tab for a new chat (newTab)", result["_meta"]["plasmallm"])
    state = tablet.wait(lambda m: is_state(m, lambda s: s["sessionId"] == tablet_chat), what="the tablet's new tab")["params"]
    check(state["tabId"] == tablet_tab and len(state["tabs"]) == 3 and front_index(state) == 0 and state["tabs"][2]["devices"] == 1,
          "in the back: alpha's tab stays in front", state["tabs"])

    result = phone.request("session/load", {"sessionId": CHAT_C, "cwd": beta, "mcpServers": []})
    check(result["_meta"]["plasmallm"]["tabId"] == beta_id and "newTab" not in result["_meta"]["plasmallm"],
          "a chat no tab has opens in the device's own tab when it's free")
    state = phone.wait(lambda m: is_state(m, lambda s: s["sessionId"] == CHAT_C), what="the docs chat's state")["params"]
    check(len(state["tabs"]) == 3 and front_index(state) == 0, "still three tabs, alpha's in front", state["tabs"])

    result = phone.request("session/load", {"sessionId": CHAT_A, "cwd": alpha, "mcpServers": []})
    check(result["_meta"]["plasmallm"]["tabId"] == alpha_id, "the phone joins the chat of the front tab")
    result = phone.request("session/load", {"sessionId": CHAT_B, "cwd": beta, "mcpServers": []})
    other_tab = result["_meta"]["plasmallm"]["tabId"]
    history = json.dumps(result["_meta"]["plasmallm"].get("history", {})) + phone.texts("user_message_chunk")
    check(other_tab not in (alpha_id, beta_id, tablet_tab) and result["_meta"]["plasmallm"].get("newTab") is True and "Fix the build" in history,
          "from the laptop's front tab, a chat no tab has opens in a new tab (newTab), with its history", result["_meta"]["plasmallm"].get("tabId"))
    state = phone.wait(lambda m: is_state(m, lambda s: s["sessionId"] == CHAT_B and s.get("tabId") == other_tab), what="the phone's new tab")["params"]
    check(len(state["tabs"]) == 4 and front_index(state) == 0, "in the back too", state["tabs"])

    print("The laptop closes the tablet's tab")
    tablet.inbox.clear()
    phone.inbox.clear()
    prompt = tablet.send_request("session/prompt", {"sessionId": tablet_chat, "prompt": [{"type": "text", "text": "hello"}]})
    asked = tablet.wait(lambda m: m.get("method") == "session/request_permission", what="the edit's approval")
    tool_call = asked["params"]["toolCall"]["toolCallId"]
    phone.wait(lambda m: is_turn(m, "started", tablet_tab), what="the tablet's turn")
    check(state["tabs"][2]["tabId"] == tablet_tab, "the tablet's turn waits for its approval in the third tab")
    go(work, "close")
    pt.wait_for_log(log, "STEP closed")
    resolved = tablet.wait(lambda m: is_note(m, "_plasmallm/permission_resolved"), what="permission_resolved")["params"]
    check(resolved == {"sessionId": tablet_chat, "toolCallId": tool_call}, "the closed tab's approval is settled", resolved)
    answer = tablet.answer(prompt, "session/prompt")
    check(answer == {"stopReason": "cancelled"}, "the tablet's prompt ends, not still running", answer)
    ended = tablet.wait(lambda m: is_turn(m, "ended", tablet_tab), what="the turn ending")["params"]
    check(ended == {"sessionId": tablet_chat, "tabId": tablet_tab, "state": "ended", "stopReason": "cancelled"},
          "and so does its turn, for everyone who heard it start", ended)
    phone.wait(lambda m: is_turn(m, "ended", tablet_tab), what="the turn ending")
    state = tablet.wait(lambda m: is_state(m, lambda s: s["sessionId"] == CHAT_A), what="the tablet's next tab")["params"]
    check(state["tabId"] == alpha_id and len(state["tabs"]) == 3 and [t["devices"] for t in state["tabs"]] == [1, 0, 1],
          "the tablet now follows the front tab; the phone stays on its own", state["tabs"])

    print("Start fresh in the device's own tab (sameTab, protocol 32)")
    result = phone.request("session/load", {"sessionId": CHAT_A, "cwd": alpha, "mcpServers": []})
    check(result["_meta"]["plasmallm"]["tabId"] == alpha_id, "the phone joins the front tab, which the tablet follows too")
    fresh_meta = {"plasmallm": {"sameTab": True, "journalEntries": 2}}
    result = tablet.request("session/new", {"cwd": alpha, "mcpServers": [TABLET_ENTRY], "_meta": fresh_meta})
    check(result["_meta"]["plasmallm"]["tabId"] not in (alpha_id, beta_id, other_tab) and result["_meta"]["plasmallm"].get("newTab") is True,
          "with another device on that tab, sameTab still opens a new tab (newTab)", result["_meta"]["plasmallm"])
    tablet_chat = result["sessionId"]
    tablet.wait(lambda m: is_state(m, lambda s: s["sessionId"] == tablet_chat), what="the tablet's new tab")
    phone.inbox.clear()
    result = phone.request("session/new", {"cwd": alpha, "mcpServers": [], "_meta": fresh_meta})
    fresh = result["sessionId"]
    check(fresh != CHAT_A and result["_meta"]["plasmallm"]["tabId"] == alpha_id and "newTab" not in result["_meta"]["plasmallm"],
          "alone on it, sameTab starts fresh in its own tab, though it's in front on the laptop", result["_meta"]["plasmallm"])
    state = phone.wait(lambda m: is_state(m, lambda s: s["sessionId"] == fresh), what="the fresh chat's state")["params"]
    check(state["tabs"][front_index(state)]["tabId"] == alpha_id and len(state["tabs"]) == 4, "no tab added; alpha's stays in front",
          state["tabs"])

    go(work, "shot")
    phone.close()
    tablet.close()


def run_window(work, env):
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work))
    log = os.path.join(work, "window.log")
    out = open(log, "w")
    app = subprocess.Popen(["timeout", "170", pt.PREVIEW, "--config", os.path.join(work, "preview.conf"), "--verbose",
                            "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                           env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return app, log


def results(log):
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])
    return text


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-own-tab-")
    alpha, beta = os.path.join(work, "alpha"), os.path.join(work, "beta")
    for folder in (alpha, beta, os.path.join(work, "claude", "sessions")):
        os.makedirs(folder)
    for folder in (alpha, beta):
        with open(os.path.join(folder, "hello.py"), "w") as f:
            f.write('def greet(name):\n    return f"Hello, {name}!"\n')

    def chat(cwd, title, at):
        return {"cwd": cwd, "title": title, "updatedAt": at,
                "updates": [{"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": title}}]}
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {CHAT_A: chat(alpha, "Roll some dice", "2026-11-25T16:00:00.000Z"),
                                CHAT_B: chat(beta, "Fix the build", "2026-11-25T17:00:00.000Z"),
                                CHAT_C: chat(beta, "Write the docs", "2026-11-24T10:00:00.000Z")}}, f)
    tabs = json.dumps([{"folder": alpha, "chatId": CHAT_A, "title": "Roll some dice"},
                       {"folder": beta, "chatId": CHAT_B, "title": "Fix the build"}])
    with open(os.path.join(work, "preview.conf"), "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={pt.PORT}\ntabletTools=true\nautoStart=true\nresumeLastChat=true\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nshowAnimations=false\n"
                f"\n[Window]\ncurrentTab=1\ntabs={json.dumps(tabs)}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    app, log = run_window(work, env)
    try:
        devices_part(work, log, alpha, beta)
        app.wait(60)
        check("STEP done" in results(log), "the run finished")
    except (AssertionError, TimeoutError, ConnectionError, pt.RpcError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    finally:
        if app.poll() is None:
            app.kill()
    print(f"All {pt.passed} checks passed. The window: {work}/own_tab.png")


if __name__ == "__main__":
    main()
