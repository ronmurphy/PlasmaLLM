#!/usr/bin/env python3
"""Headless test of the tour an agent new to a project gets (the setting
"Give an agent new to a project a short tour"): sent once per agent and
folder, after the chat's first turn (Claude's adapter names a chat after its
first message, which should be the user's), never again after a restart,
separately for another agent in the same folder, and not at all with the
setting off;
and in the chat, as one line that opens on a click (a harness run, with
screenshots tour-closed.png and tour-open.png).

    python3 tests/welcome_test.py            (after building)

The window runs offscreen with the mock agent, which answers the tour with a
hello; PLASMALLM_WELCOME=1 lets an offscreen window send it. A phone (as in
phone_test.py) watches the chats. WELCOME_TEST_PORT picks the port
(default 18775).
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, Phone, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("WELCOME_TEST_PORT", "18775"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"
WELCOME = "[Welcome to Plasma LLM]"


def init_params():
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "welcome-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": 15}}}


def start_app(stage, name, cwd, welcome=True):
    config = os.path.join(stage, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=true\n"
                f"notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents={'true' if welcome else 'false'}\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), PLASMALLM_WELCOME="1",
               PLASMALLM_AGENT_REGISTRY=os.path.join(stage, "registry.json"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(stage, name + ".log")
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", MOCK, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def stop_app(app):
    app.terminate()
    try:
        app.wait(15)
    except subprocess.TimeoutExpired:
        app.kill()


def history(phone, sid, cwd):
    """The chat's user messages and replies, as a device opening it gets them."""
    # A request first reads what's still on its way (a live turn's updates).
    phone.request("_plasmallm/agents", {})
    phone.inbox.clear()
    phone.request("session/load", {"sessionId": sid, "cwd": cwd, "mcpServers": []})
    return phone.texts("user_message_chunk"), phone.texts("agent_message_chunk")


def welcomed(stage):
    with open(os.path.join(stage, "data", "plasmallm", "chats.json")) as f:
        return {folder: {k: v for k, v in entry.items() if k.startswith("welcomed:")}
                for folder, entry in json.load(f).get("folders", {}).items()}


def wait_until(what, fn, timeout=20):
    end = time.time() + timeout
    while True:
        value = fn()
        if value:
            return value
        if time.time() > end:
            raise TimeoutError(f"never: {what}")
        time.sleep(0.3)


def answered(phone, sid, cwd):
    """The chat's history once the agent has answered the tour."""
    said, replied = history(phone, sid, cwd)
    return (said, replied) if "Hello! Thanks for the tour." in replied else None


def prompt_when_free(phone, sid, text, timeout=20):
    """session/prompt, once the app's own turn (the tour's) has ended: its
    answer can show before the turn does, and a prompt then is refused."""
    end = time.time() + timeout
    while True:
        try:
            return phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]})
        except pt.RpcError as e:
            if "busy with a turn" not in str(e) or time.time() > end:
                raise
            time.sleep(0.3)


def welcomed_safe(stage):
    try:
        return welcomed(stage)
    except (OSError, ValueError):
        return {}


def first_run(stage, alpha, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    time.sleep(2)  # time enough for a tour that shouldn't come yet
    said, _ = history(phone, sid, alpha)
    check(WELCOME not in said, "a new chat waits for the user's first message", said[:120])
    phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "busy 0.2"}]})
    said, replied = wait_until("the agent answered the tour", lambda: answered(phone, sid, alpha))
    check(said.startswith("busy 0.2") and said.count(WELCOME) == 1, "then the tour comes, once, after the first turn", said[:120])
    check("Hello! Thanks for the tour." in replied, "and the agent answers it", replied)
    for words in ("todo_add", "note_send", "wake_me", "pixel_person", "chats: \"project\"", "MAIN.md", "phrases.md", "one agent per tab", "clean up after your tests", "keep a script worth using again"):
        check(words in said, f"the tour mentions {words}")
    check('"tablet"' not in said, "but not the tablet, whose tools this chat doesn't have", said)
    check(welcomed_safe(stage).get(alpha) == {"welcomed:claude-acp": time.strftime("%Y-%m-%d")},
          "remembered for that folder and agent", welcomed_safe(stage))
    with open(os.path.join(stage, "data", "plasmallm", "chats.json")) as f:
        told = json.load(f)["folders"].get(alpha, {}).get("journalTold:claude-acp")
    check(told == time.strftime("%Y-%m-%d") and "journal_write" in said,
          "the tour tells of the journal, so the agent isn't told again later", told)

    print("Another agent in the same folder")
    opened = phone.request("session/new", {"cwd": alpha, "mcpServers": [], "_meta": {"plasmallm": {"agent": "mock-codex"}}})
    phone.request("session/prompt", {"sessionId": opened["sessionId"], "prompt": [{"type": "text", "text": "busy 0.2"}]})
    said, replied = wait_until("Mock Codex answered its tour", lambda: answered(phone, opened["sessionId"], alpha))
    check(WELCOME in said, "gets its own tour: it's new there too", said[:80])
    check(set(welcomed_safe(stage).get(alpha, {})) == {"welcomed:claude-acp", "welcomed:mock-codex"}, "remembered for each agent",
          welcomed_safe(stage))

    print("An agent without HTTP MCP (as Antigravity): the app's tools through plasmallm-mcp-bridge")
    opened = phone.request("session/new", {"cwd": alpha, "mcpServers": [], "_meta": {"plasmallm": {"agent": "no-tools"}}})
    phone.request("session/prompt", {"sessionId": opened["sessionId"], "prompt": [{"type": "text", "text": "busy 0.2"}]})
    said, replied = wait_until("No Tools answered its tour", lambda: answered(phone, opened["sessionId"], alpha))
    tour = said[said.find(WELCOME):]
    for words in ("todo_add", "note_send", "pixel_person"):
        check(words in tour, f"its tour lists {words}: it has the app's tools", tour[:400])
    check("isn't installed" not in tour, "and doesn't say the bridge is missing", tour[:400])
    prompt_when_free(phone, opened["sessionId"], 'tool! todo_add {"text": "Bridged item"}')

    def called():
        _, replied = history(phone, opened["sessionId"], alpha)
        return replied if any(w in replied for w in ("`todo_add` said:", "`todo_add` failed", "gave me no")) else None

    replied = wait_until("No Tools called todo_add", called)
    check("(plasmallm tools: " in replied and "pixel_person" in replied, "it lists the app's tools over stdio", replied[-600:])
    check("`todo_add` said:" in replied, "and its call comes back through the bridge", replied[-600:])
    # The server's own instructions (what Claude reads) keep the full guide; only the in-chat copy is brief.
    check("(plasmallm instructions: Tools of Plasma LLM" in replied and "When one search answers the question" in replied,
          "the server's instructions keep the full wording of the guide", replied[:600])
    with open(os.path.join(alpha, "TASKLIST.md")) as f:
        check("Bridged item" in f.read(), "the item is in the folder's to-do list")

    print("An agent without systemPrompt (as Antigravity): the app's instructions with the chat's first message")
    sessions = json.load(open(os.path.join(stage, "store.json")))["sessions"]
    # The journal's first-entry ask (journal_test.py) is a reminder of its own.
    def instructions(session_id):
        return [u["content"]["text"] for u in sessions[session_id]["updates"]
                if u.get("sessionUpdate") == "user_message_chunk" and u["content"].get("text", "").startswith("<system-reminder>")
                and "this project has no journal yet" not in u["content"]["text"]]

    sent = instructions(opened["sessionId"])
    check(len(sent) == 1 and "You are running inside Plasma LLM" in sent[0] and "TASKLIST.md" in sent[0]
          and "Tools of Plasma LLM, the desktop app the user is chatting with you in." in sent[0]
          and sent[0].rstrip().endswith("</system-reminder>"),
          "it got them once, the guide, to-do list and tool instructions, in a reminder block",
          [s[:200] for s in sent])
    check("code_map outlines files" in sent[0] and "When one search answers the question" not in sent[0],
          "and the guide in them is the brief wording (it's sent again after each compaction)", sent[0][-500:])
    check(not instructions(sid), "an agent that takes systemPrompt doesn't")
    said, _ = history(phone, opened["sessionId"], alpha)
    check("system-reminder" not in said and "busy 0.2" in said, "the chat and devices show the message without them", said[:300])
    # Its agent titles chats by the whole first message, cut short (the instructions in it, unclosed).
    raw = sessions[opened["sessionId"]]["title"]
    listed = {s["sessionId"]: s.get("title") for s in phone.request("session/list", {"cwd": alpha})["sessions"]}
    check("<system-reminder>" in raw and listed.get(opened["sessionId"]) == "busy 0.2",
          "a title with them in it reaches devices' chat list without them", (raw[:60], listed.get(opened["sessionId"])))
    other = Phone(OWN_PHONE, "title check")
    tabs = other.request("initialize", init_params())["_meta"]["plasmallm"]["tabs"]
    other.close()
    titles = [t.get("title") for t in tabs if t.get("sessionId") == opened["sessionId"]]
    check(titles == ["busy 0.2"], "and the tab's title, from the agent's session_info_update, too", titles)
    phone.close()
    return sid, opened["sessionId"]


def second_run(stage, alpha, sid, no_tools_sid, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone again")
    meta = phone.request("initialize", init_params())["_meta"]["plasmallm"]
    before = welcomed_safe(stage)
    time.sleep(3)  # time enough for a tour that shouldn't come
    front = next(t for t in meta["tabs"] if t["front"])
    said, _ = history(phone, front["sessionId"], front["cwd"])
    check(said.count(WELCOME) == 1, "after a restart, no second tour: the chat still has the one", said.count(WELCOME))
    check(welcomed_safe(stage) == before, "and the record is as it was", welcomed_safe(stage))
    # Reopened from the agent's own record of it (the mocks share theirs), which has them.
    said, _ = history(phone, no_tools_sid, alpha)
    check("busy 0.2" in said and "system-reminder" not in said,
          "reopened, the agent's replay of its first message comes without the instructions", said[:300])
    phone.close()


def third_run(stage, gamma, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, setting off")
    meta = phone.request("initialize", init_params())["_meta"]["plasmallm"]
    phone.request("session/prompt", {"sessionId": meta["sessionId"], "prompt": [{"type": "text", "text": "busy 0.2"}]})
    time.sleep(3)
    said, _ = history(phone, meta["sessionId"], gamma)
    check(WELCOME not in said, "with the setting off, no tour", said[:120])
    check(not welcomed_safe(stage).get(gamma), "and nothing remembered, so it comes once the setting is on", welcomed_safe(stage))
    phone.close()


# The window's chat, driven by a harness (plasmallm-preview --qml).
HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property int stage: 0
    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    function shown(text) { return !!findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.text.indexOf(text) >= 0 && c.textFormat !== undefined); }
    function card() { return findIn(win.contentItem, c => typeof c.stateKey === "string" && c.stateKey.startsWith("tour:")); }
    function shot(name, next) { win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.stage = next; }); }

    Component.onCompleted: win = Qt.createComponent("file:@ROOT@/preview/Preview.qml").createObject(null)
    Timer {
        interval: 200; running: true; repeat: true
        onTriggered: {
            const tab = root.win && root.win.currentTab;
            if (root.stage === 0 && tab && tab.session.status === AgentSession.Ready && tab.session.sessionId.length > 0) {
                root.stage = 6;
                tab.session.sendPrompt("busy 0.2", []);
            } else if (root.stage === 6 && tab && tab.session.chat.transcript().indexOf("Hello! Thanks for the tour.") >= 0 && root.card()) {
                root.stage = 1;
                root.check(root.shown("gave the agent a short tour"), "the chat shows the tour as one line");
                root.check(!root.shown("This message was sent automatically") && !root.shown("[Welcome to Plasma LLM]"),
                           "closed, without its words or its mark");
                root.check(root.shown("Hello! Thanks for the tour."), "the agent's answer shows as usual");
                root.shot("tour-closed.png", 2);
            } else if (root.stage === 2) {
                root.stage = 3;
                root.card().expanded = true;
            } else if (root.stage === 3) {
                root.stage = 4;
                root.check(root.shown("This message was sent automatically") && !root.shown("[Welcome to Plasma LLM]"),
                           "opened, it shows the tour, without its mark");
                root.shot("tour-open.png", 5);
            } else if (root.stage === 5) {
                console.log("CHECK done");
                Qt.quit();
            }
        }
    }
}
"""


def chat_run(stage):
    """The tour in the window's chat; returns the harness's CHECK lines and QML errors."""
    delta = os.path.join(stage, "delta")
    os.makedirs(delta)
    work = os.path.join(stage, "chat")
    os.makedirs(work)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": delta, "chatId": ""}])
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nshowAnimations=false\nnotifyOnPermission=false\n"
                f"notifyOnFinish=false\nsidePanelVisible=false\n\n[Window]\nwidth=900\nheight=700\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", pt.ROOT).replace("@WORK@", stage))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), PLASMALLM_WELCOME="1",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(work, "window.log")
    result = subprocess.run(["timeout", "60", pt.PREVIEW, "--config", config, "--command", MOCK, "--qml", harness],
                            env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT, cwd=pt.ROOT)
    text = open(log, errors="replace").read()
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    return re.findall(r"CHECK (ok|FAIL) (.*)", text), "CHECK done" in text, errors, log


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-welcome-")
    alpha, gamma = os.path.join(stage, "alpha"), os.path.join(stage, "gamma")
    for folder in (alpha, gamma, os.path.join(stage, "claude", "sessions"), os.path.join(stage, "config", "plasmallm")):
        os.makedirs(folder)
    with open(os.path.join(stage, "registry.json"), "w") as f:
        json.dump({"agents": []}, f)
    with open(os.path.join(stage, "config", "plasmallm", "agents.json"), "w") as f:
        json.dump({"agents": [{"id": "mock-codex", "name": "Mock Codex", "command": f"{MOCK} --agent-name mock-codex"},
                              {"id": "no-tools", "name": "No Tools",
                               "command": f"{MOCK} --agent-name no-tools --no-http-mcp --no-system-prompt --title-whole-message"}]}, f)
    print(f"Working in {stage}")
    log = None
    try:
        app, log = start_app(stage, "first", alpha)
        try:
            sid, no_tools_sid = first_run(stage, alpha, log)
        finally:
            stop_app(app)
        print("After a restart")
        app, log = start_app(stage, "second", alpha)
        try:
            second_run(stage, alpha, sid, no_tools_sid, log)
        finally:
            stop_app(app)
        print("With the setting off")
        app, log = start_app(stage, "third", gamma, welcome=False)
        try:
            third_run(stage, gamma, log)
        finally:
            stop_app(app)
        print("In the window's chat")
        checks, done, errors, log = chat_run(stage)
        for status, what in checks:
            check(status == "ok", what)
        check(done, "the chat run finished", log)
        check(not errors, "no QML errors (chat run)", errors[:5])
        for name in ("first", "second", "third"):
            with open(os.path.join(stage, name + ".log"), errors="replace") as f:
                errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
            check(not errors, f"no QML errors ({name} run)", errors[:5])
    except Exception as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        print(f"The window's output: {log}")
        sys.exit(1)
    # Kept only when a check failed, to look into.
    shutil.rmtree(stage, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
