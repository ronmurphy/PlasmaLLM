#!/usr/bin/env python3
"""Headless test of switching the model and effort at a compaction (TASKLIST
item 68, the user's sketch B): the agent suggests it with compact_after_turn's
`model`, `effort` and `why`; a card in the chat asks, and nothing changes
until the user picks:

- "Compact now and switch": the app's /compact, then the switch (model
  first, then effort), then the agent hears of it with the next message;
- "Switch at the next compaction": waits, and switches after the turn the
  agent compacted in by itself;
- "Keep …": nothing changes; and a model the menu doesn't have is refused.

And for devices (companion protocol 30): the card as _plasmallm/model_switch
on every change of state, a device's answer (_plasmallm/model_switch_answer,
with not_pending and invalid_params), the card in the history of a device
that joins later with its latest state, and none for a device on 29.

    python3 tests/switch_test.py            (after building)

The window runs offscreen with the mock agent (models Opus and Sonnet,
efforts Low and High, Max on Opus only), driven by a harness (--qml) that
presses the card's buttons; the screenshot is switch-card.png.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, Phone, RpcError, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("SWITCH_TEST_PORT", "18792"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"


def start_app(stage, cwd):
    config = os.path.join(stage, "phone.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=true\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents=false\ntellLastChat=false\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), MOCK_COMPACT="claude",
               MOCK_COMPACT_FILE=os.path.join(stage, "compacts.txt"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    env.pop("CLAUDE_CODE_AUTO_COMPACT_WINDOW", None)
    log = os.path.join(stage, "phone.log")
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", MOCK, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def init(phone, protocol):
    params = {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "switch-test", "version": "1"},
              "_meta": {"plasmallm": {"protocol": protocol}}}
    return phone.request("initialize", params)["_meta"]["plasmallm"]["sessionId"]


def cards(phone):
    return [m["params"] for m in phone.inbox if m.get("method") == "_plasmallm/model_switch"]


def settle(phone, seconds=1.0):
    try:
        phone.wait(lambda m: False, seconds)
    except TimeoutError:
        pass


def turn(phone, sid, text):
    """A prompt and its turn's end, then what comes in the next second."""
    phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]})
    settle(phone)


def refused(phone, params):
    try:
        phone.request("_plasmallm/model_switch_answer", params)
    except RpcError as e:
        return e.plasma.get("reason", "")
    return ""


def phone_run(stage):
    """The card on a device on 30: its states, a device's answers, the history; nothing on 29."""
    alpha = os.path.join(stage, "alpha")
    os.makedirs(alpha)
    app, log = start_app(stage, alpha)
    try:
        wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
        phone = Phone(OWN_PHONE, "phone")
        sid = init(phone, 30)
        old = Phone(OWN_PHONE, "old phone")
        init(old, 29)

        turn(phone, sid, 'tool compact_after_turn {"model": "sonnet", "effort": "low", "why": "The rest is renaming."}')
        shown = cards(phone)
        check(len(shown) == 1 and shown[0]["state"] == "ask", "a device on 30 gets the card, asking", shown)
        card = shown[0] if shown else {}
        check(card.get("sessionId") == sid and card.get("key") == "switch-1" and card.get("agent"), "for its chat, with a key and the agent", card)
        check((card.get("model"), card.get("effort"), card.get("target"), card.get("current"), card.get("why"), card.get("outcome")) ==
              ("Sonnet", "Low", "Sonnet at Low", "Opus at High", "The rest is renaming.", ""), "the fields as agreed", card)
        settle(old, 0.5)
        check(not cards(old), "a device on 29 gets nothing")

        print("A device answers")
        check(refused(phone, {"sessionId": sid, "key": "switch-1", "choice": "maybe"}) == "invalid_params", "a choice other than now, later or keep: invalid_params")
        check(refused(phone, {"sessionId": "no-such-chat", "key": "switch-1", "choice": "keep"}) == "not_open_chat", "a chat no tab has: not_open_chat")
        phone.inbox.clear()
        rid = phone.send_request("_plasmallm/model_switch_answer", {"sessionId": sid, "key": "switch-1", "choice": "later"})
        answer = phone.wait(lambda m: m.get("id") == rid and "method" not in m, 10, "the answer")
        check(answer.get("result") == {}, "later: answered {}", answer)
        check([c["state"] for c in cards(phone)] == ["waiting"], "after the new state, which comes first", cards(phone))
        check(refused(phone, {"sessionId": sid, "key": "switch-1", "choice": "now"}) == "not_pending", "now, while it waits: not_pending")
        check(refused(phone, {"sessionId": sid, "key": "switch-0", "choice": "keep"}) == "not_pending", "a card that isn't there: not_pending")

        print("A newer suggestion")
        phone.inbox.clear()
        turn(phone, sid, 'tool compact_after_turn {"model": "sonnet"}')
        states = [(c["key"], c["state"]) for c in cards(phone)]
        check(states == [("switch-1", "replaced"), ("switch-2", "ask")], "the waiting one replaced, the new one asks", states)
        newer = [c for c in cards(phone) if c["key"] == "switch-2"]
        check(newer and newer[0]["effort"] == "" and newer[0]["target"] == "Sonnet", "no effort named: effort \"\", target just the model", newer)
        phone.inbox.clear()
        check(phone.request("_plasmallm/model_switch_answer", {"sessionId": sid, "key": "switch-2", "choice": "now"}) == {}, "now: answered")
        deadline = time.time() + 20
        while time.time() < deadline and not any(c["state"] in ("done", "failed") for c in cards(phone)):
            settle(phone, 0.5)
        states = [c["state"] for c in cards(phone)]
        check(states[:1] == ["compacting"] and "switching" in states and states[-1] == "done", "compacting, switching, done", states)
        final = cards(phone)[-1] if cards(phone) else {}
        check(final.get("outcome", "").startswith("Switched to Sonnet after compacting, as you approved"), "with the computer's words", final)

        print("A device that joins later")
        def history(device, protocol):
            init(device, protocol)
            device.inbox.clear()
            rid = device.send_request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
            device.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the history")
            return [m for m in device.inbox if m.get("method") in ("session/update", "_plasmallm/model_switch")]

        late = Phone(OWN_PHONE, "late phone")
        shown = history(late, 30)
        kept = [(m["params"]["key"], m["params"]["state"]) for m in shown if m["method"] == "_plasmallm/model_switch"]
        check(kept == [("switch-1", "replaced"), ("switch-2", "done")], "finds both cards in the history, each in its latest state", kept)
        at = next((i for i, m in enumerate(shown) if m["method"] == "_plasmallm/model_switch"), -1)
        before = [m["params"]["update"] for m in shown[:at]]
        check(at > 0 and any(u.get("sessionUpdate") == "tool_call" for u in before[-3:]), "at its place: after the tool call that asked",
              [u.get("sessionUpdate") for u in before[-3:]])
        older = Phone(OWN_PHONE, "late old phone")
        check(not [m for m in history(older, 29) if m["method"] == "_plasmallm/model_switch"], "a device on 29 finds none")
        for p in (phone, old, late, older):
            p.close()
    finally:
        app.terminate()
        try:
            app.wait(15)
        except subprocess.TimeoutExpired:
            app.kill()
    with open(log, errors="replace") as f:
        errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors (phone run)", errors[:5])

def restart_run(stage):
    """A suggestion outlives a restart: asking, then approved for later, then done at the agent's own compaction."""
    alpha = os.path.join(stage, "alpha")
    os.makedirs(alpha)

    def opened():
        app, log = start_app(stage, alpha)
        wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
        phone = Phone(OWN_PHONE, "phone")
        sid = init(phone, 30)
        phone.inbox.clear()
        rid = phone.send_request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
        phone.wait(lambda m: m.get("id") == rid and "method" not in m, 30, "the history")
        return app, log, phone, sid

    def stopped(app, phone):
        phone.close()
        app.terminate()
        try:
            app.wait(15)
        except subprocess.TimeoutExpired:
            app.kill()

    app, log, phone, sid = opened()
    try:
        turn(phone, sid, 'tool compact_after_turn {"model": "sonnet", "effort": "low", "why": "The rest is renaming."}')
        check([c["state"] for c in cards(phone)] == ["ask"], "before the restart: asking", cards(phone))
    finally:
        stopped(app, phone)

    app, log, phone, first = opened()
    try:
        check(first == sid, "the same chat reopened", (first, sid))
        shown = cards(phone)
        check([c["state"] for c in shown] == ["ask"], "after a restart: the card is back, still asking", shown)
        card = shown[-1] if shown else {}
        check((card.get("target"), card.get("current"), card.get("why")) == ("Sonnet at Low", "Opus at High", "The rest is renaming."),
              "with what it suggested, and what runs now", card)
        check(phone.request("_plasmallm/model_switch_answer", {"sessionId": sid, "key": card.get("key"), "choice": "later"}) == {},
              "and can be answered: later")
    finally:
        stopped(app, phone)

    app, log, phone, sid = opened()
    try:
        check([c["state"] for c in cards(phone)] == ["waiting"], "after another restart: still waiting", cards(phone))
        phone.inbox.clear()
        turn(phone, sid, "autocompact")
        deadline = time.time() + 20
        while time.time() < deadline and not any(c["state"] in ("done", "failed") for c in cards(phone)):
            settle(phone, 0.5)
        states = [c["state"] for c in cards(phone)]
        check(states[-1:] == ["done"], "switched after the agent's own compaction", states)
    finally:
        stopped(app, phone)

    app, log, phone, sid = opened()
    try:
        check(not cards(phone), "once done, it's gone from the next start", cards(phone))
    finally:
        stopped(app, phone)
    with open(log, errors="replace") as f:
        errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors (restart run)", errors[:5])


HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property int stage: 0
    property int waited: 0
    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    function shown(text) { return !!findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.text.indexOf(text) >= 0); }
    function shownCount(text) {
        let n = 0;
        const walk = item => {
            if (item.visible && typeof item.text === "string" && item.text === text) ++n;
            for (let k = 0; k < item.children.length; ++k) walk(item.children[k]);
        };
        walk(win.contentItem);
        return n;
    }
    function press(text) {
        const button = findIn(win.contentItem, c => c.visible && c.text === text && typeof c.clicked === "function");
        root.check(!!button, "the card has " + text);
        if (button) button.clicked();
    }
    function option(id) {
        const found = tab().session.configOptions.find(o => o.id === id);
        return found ? found.currentValue : "";
    }
    function tab() { return root.win.currentTab; }
    function chat() { return tab().session.chat.transcript(); }
    function count(text) { return chat().split(text).length - 1; }
    function ready() { return tab().session.status === AgentSession.Ready; }
    // A reply that pushes the card up out of view.
    readonly property string longReply: "say " + Array.from({length: 60}, (_, i) => "Line " + (i + 1)).join("\n\n")
    function shot(name, next) { win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.stage = next; }); }

    Component.onCompleted: win = Qt.createComponent("file:@ROOT@/preview/Preview.qml").createObject(null)
    Timer {
        interval: 200; running: true; repeat: true
        onTriggered: {
            if (++root.waited > 300) {
                console.log("CHECK FAIL stage " + root.stage + " timed out: " + root.chat().slice(-600));
                Qt.quit();
                return;
            }
            const t = root.win && root.win.currentTab;
            if (root.stage === 0 && t && t.session.status === AgentSession.Ready && t.session.sessionId.length > 0) {
                root.stage = 1;
                t.session.sendPrompt('tool compact_after_turn {"model": "sonnet", "effort": "low", "why": "The rest is renaming."}', []);
            } else if (root.stage === 1 && root.ready() && root.count("switch (ask)") === 1) {
                root.stage = 2;
                root.check(root.shown("suggests going on with another model"), "the card asks");
                root.check(root.shown("Sonnet at Low"), "it names the model and effort");
                root.check(root.shown("Why: The rest is renaming."), "and why");
                root.check(root.shown("Keep Opus at High"), "keeping names what runs now");
                root.check(root.option("model") === "opus" && root.option("effort") === "high", "nothing changed yet");
                root.check(root.chat().indexOf("a card in the chat asks") >= 0, "the agent is told the user decides");
                root.check(!root.shown("suggests going on with Sonnet at Low, after compacting. Why: The rest is renaming."),
                           "the strip above the box stays hidden while the card is in view");
                t.session.sendPrompt(root.longReply, []);
            } else if (root.stage === 2 && root.ready() && root.count("Line 60") >= 2) {
                root.stage = 20;
                root.check(root.shown("suggests going on with Sonnet at Low, after compacting. Why: The rest is renaming."),
                           "once a long reply pushes the card out of view, the strip asks");
                root.shot("switch-card.png", 3);
            } else if (root.stage === 3) {
                root.stage = 4;
                root.press("Compact now and switch");
            } else if (root.stage === 4 && root.ready() && root.count("switch (done)") === 1) {
                root.stage = 5;
                root.check(root.option("model") === "sonnet" && root.option("effort") === "low", "now: Sonnet at Low, after compacting");
                root.check(root.shown("Switched to Sonnet at Low after compacting, as you approved"), "the card says so in one line");
                root.check(root.chat().indexOf("Compacted the chat") >= 0, "the chat was compacted first");
                root.check(!root.shown("Compact now and switch"), "its buttons are gone");
                root.check(!root.shown("after compacting. Why:"), "and the strip");
                t.session.sendPrompt('tool compact_after_turn {"model": "opus", "effort": "max"}', []);
            } else if (root.stage === 5 && root.ready() && root.count("switch (ask)") === 1) {
                root.stage = 50;
                root.check(root.shown("Opus at Max"), "a level only the other model has is offered");
                t.session.sendPrompt(root.longReply, []);
            } else if (root.stage === 50 && root.ready() && root.count("Line 60") >= 4) {
                root.stage = 6;
                root.press("Later"); // the strip's
            } else if (root.stage === 6 && root.count("switch (waiting)") === 1) {
                root.stage = 7;
                root.check(root.shownCount("Switches to Opus at Max at the next compaction.") >= 2, "the card and the strip wait"); // the card once, the strip twice (its text and its label)
                root.check(root.shown("Cancel"), "with a Cancel");
                root.check(root.option("model") === "sonnet", "nothing changed yet");
                root.shot("switch-waiting.png", 8);
            } else if (root.stage === 8) {
                root.stage = 9;
                t.session.sendPrompt("autocompact", []);
            } else if (root.stage === 9 && root.ready() && root.count("switch (done)") === 2) {
                root.stage = 10;
                root.check(root.option("model") === "opus" && root.option("effort") === "max", "after the agent's own compaction: Opus at Max");
                t.session.sendPrompt('tool compact_after_turn {"model": "Sonnet"}', []);
            } else if (root.stage === 10 && root.ready() && root.count("switch (ask)") === 1) {
                root.stage = 11;
                root.press("Keep Opus at Max");
            } else if (root.stage === 11 && root.count("switch (kept)") === 1) {
                root.stage = 12;
                root.check(root.shown("Kept Opus at Max."), "keeping: one line");
                root.check(root.option("model") === "opus", "and nothing changed");
                t.session.sendPrompt('tool compact_after_turn {"model": "gpt"}', []);
            } else if (root.stage === 12 && root.ready() && root.chat().indexOf("compact_after_turn` said: ") >= 0
                       && root.chat().lastIndexOf("No single model called") > root.chat().lastIndexOf("switch (kept)")) {
                root.stage = 13;
                root.check(root.chat().indexOf("It has: Opus, Sonnet.") >= 0, "a model the menu lacks: refused, naming the ones it has");
                root.check(root.count("switch (") === 3, "and no card");
                console.log("CHECK done");
                Qt.quit();
            }
        }
    }
}
"""


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-switch-")
    print(f"Working in {stage}")
    print("On a device")
    phone_run(os.path.join(stage, "phone"))
    print("Across restarts")
    restart_run(os.path.join(stage, "restart"))
    print("In the window")
    work = os.path.join(stage, "chat")
    alpha = os.path.join(work, "alpha")
    os.makedirs(alpha)
    store = os.path.join(work, "store.json")
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": alpha}])
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nshowAnimations=false\nnotifyOnPermission=false\nwelcomeAgents=false\n"
                f"notifyOnFinish=false\nsidePanelVisible=false\ntellLastChat=false\n\n[Window]\nwidth=900\nheight=700\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", pt.ROOT).replace("@WORK@", stage))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=store,
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), MOCK_COMPACT="claude",
               MOCK_COMPACT_FILE=os.path.join(work, "compacts.txt"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    env.pop("CLAUDE_CODE_AUTO_COMPACT_WINDOW", None)
    log = os.path.join(work, "window.log")
    subprocess.run(["timeout", "120", pt.PREVIEW, "--config", config, "--command", MOCK, "--qml", harness],
                   env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT, cwd=pt.ROOT)
    text = open(log, errors="replace").read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    check("CHECK done" in text, "the run finished", log)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])
    try:
        with open(os.path.join(work, "compacts.txt")) as f:
            compacts = [json.loads(line) for line in f if line.strip()]
    except FileNotFoundError:
        compacts = []
    check(len(compacts) == 1 and compacts[0].startswith("/compact"), "one /compact from the app (\"now\"), none for the others", compacts)
    with open(store) as f:
        saved = f.read()
    check("this chat switched to Sonnet at Low, as you suggested and the user approved" in saved, "the agent heard of the first switch")
    check("this chat switched to Opus at Max" in saved, "and of the second")
    print(f"All {pt.passed} checks passed. Screenshot: {os.path.join(stage, 'switch-card.png')}")


if __name__ == "__main__":
    main()
