#!/usr/bin/env python3
"""Headless test of apps' own tools (src/phoneapps.cpp, src/companionapps.cpp):
companion protocol version 34, without a phone or the Character Companion.

Like tests/tablet_test.py (whose way of starting the window it follows), it
starts the preview window offscreen with the mock agent, phone access on and
tests/fake_tailscale.py. A fake app on a phone connects as a companion and
offers its own tools (an "acp" MCP server with a `kind`); it answers Plasma
LLM's initialize and tools/list, then the agent's calls, as the app would.
The mock agent calls the app's server for prompt lines like
`app characters roll {}`.

    python3 tests/apps_test.py            (after building)

APPS_TEST_PORT picks the port (default 18797); the second run uses it plus 1.

The first run: the read (the chat being opened waits for it), what is kept
of the app's tools, the calls (with who and which chat), answers and errors
passed on, calls side by side, a time limit per tool, Stop, the tool list
changed, unusable declarations, a failed read tried again, another
connection taking the app over, and the app leaving.

The second, after a restart with what the first remembered, through a
harness that drives the window: a chat that starts before the app is back
has its tools, which say it isn't connected; Settings → Phone and tablet
lists the app (a screenshot is kept); turning it off there, a new chat
without it, and Forget.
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
from phone_test import OWN_PHONE, OWN_TABLET, Phone, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("APPS_TEST_PORT", "18797"))
SHOTS = tempfile.mkdtemp(prefix="plasmallm-apps-shots-")
SERVER_ID = "test:characters-1"
README = "Read the sheet before proposing a change."
# The app's tools/list: roll is quick, to test the time limit; two are left
# out (a name with a space, a schema that isn't an object's), and
# propose_change's description is cut.
APP_TOOLS = [
    {"name": "roll", "description": "Rolls dice for the player. The app shows the result.",
     "inputSchema": {"type": "object", "properties": {"expr": {"type": "string"}}},
     "_meta": {"io.github.plasmallm/longest_ms": 300}},
    {"name": "sheet", "title": "Read the sheet", "description": "The character's sheet, as text.", "inputSchema": {"type": "object"},
     "annotations": {"readOnlyHint": True, "madeUp": 1}},
    {"name": "propose_change", "description": "Suggests a change; the player says yes or no." + " More." * 500,
     "inputSchema": {"type": "object"}, "_meta": {"io.github.plasmallm/longest_ms": 600000, "other/key": "x"}},
    {"name": "bad name!", "inputSchema": {"type": "object"}},
    {"name": "words", "inputSchema": {"type": "string"}},
]


def init_params(protocol):
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "apps-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": protocol}}}


def app_entry(kind="characters", server_id=SERVER_ID, version="1"):
    return {"type": "acp", "name": "Character Companion", "serverId": server_id, "kind": kind, "version": version}


def is_mcp(m):
    return m.get("method") == "mcp/message" and "id" in m


def is_cancel(m):
    return m.get("method") == "$/cancel_request"


def is_answer(request_id):
    return lambda m: m.get("id") == request_id and "method" not in m


def reply(app, call, result=None, mcp_error=None):
    """The app's answer, inside the relay's result, as for the tablet."""
    inner = {"error": mcp_error} if mcp_error else {"result": result}
    app.send({"jsonrpc": "2.0", "id": call["id"], "result": inner})


def text_result(text, is_error=False):
    return {"content": [{"type": "text", "text": text}], "isError": is_error}


def no_message(who, predicate, seconds, what):
    try:
        m = who.wait(predicate, seconds, what)
    except TimeoutError:
        return True
    who.inbox.insert(0, m)
    return False


def answer_reads(app, tools, instructions=README, what="the read"):
    """Answers Plasma LLM's initialize and tools/list; returns the two requests."""
    init = app.wait(is_mcp, 10, f"initialize ({what})")
    reply(app, init, {"protocolVersion": "2025-06-18", "capabilities": {"tools": {}},
                      "serverInfo": {"name": "character-companion", "version": "1"}, "instructions": instructions})
    listing = app.wait(is_mcp, 10, f"tools/list ({what})")
    reply(app, listing, {"tools": tools})
    return init, listing


def run(work, project, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    app = Phone(OWN_PHONE, "app")
    init = app.request("initialize", init_params(34))
    meta = init["_meta"]["plasmallm"]
    check(meta.get("protocol") == 35, "Plasma LLM says protocol 35", meta.get("protocol"))
    check(init["agentCapabilities"].get("mcpCapabilities", {}).get("acp") is True, "a companion gets the acp capability")
    sid = meta["sessionId"]
    app.request("session/load", {"sessionId": sid, "cwd": project, "mcpServers": []})

    def prompt(text):
        app.inbox[:] = [m for m in app.inbox if m.get("method") != "session/update"]
        return app.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]})

    def finish(prompt_id):
        app.answer(prompt_id, "session/prompt")
        return app.texts("agent_message_chunk")

    def notes(contains):
        """Phone access's lines in the app's log, through the read_log tool."""
        args = {"source": "app", "contains": contains, "lines": 30}
        return finish(prompt("tool read_log " + json.dumps(args)))

    def state(predicate, what):
        return app.wait(lambda m: m.get("method") == "_plasmallm/state" and predicate(m["params"]), 15, what)["params"]

    print("Before the app offers its tools")
    text = finish(prompt("app characters roll {}"))
    check("no HTTP MCP server characters" in text, "a chat has no app's tools before an app offers them", text)

    print("A tablet is connected")
    tablet = Phone(OWN_TABLET, "tablet")
    tablet.request("initialize", init_params(34))
    tablet.request("session/resume", {"sessionId": sid, "cwd": project, "_meta": {"plasmallm": {"declareOnly": True}},
                                      "mcpServers": [{"type": "acp", "name": "Test tablet", "serverId": "test:tablet"}]})
    check(notes("offers its tablet").count("offers its tablet to the agent") == 1, "the tablet is offered")

    print("The app offers its tools: they're read first, while the chat waits")
    opening = app.send_request("session/load", {"sessionId": sid, "cwd": project, "mcpServers": [app_entry()]})
    first = app.wait(is_mcp, 10, "initialize")
    p = first["params"]
    check(p["method"] == "initialize" and p["serverId"] == SERVER_ID and p["requestId"].startswith("mcp-request:"),
          "first, MCP's initialize, to the app's serverId", p)
    check(p["params"].get("protocolVersion") and p["params"]["clientInfo"]["name"] == "Plasma LLM" and "sessionId" not in p,
          "as a client: Plasma LLM, no chat", p)
    check(no_message(app, is_answer(opening), 0.5, "the load's answer"), "the chat being opened waits for the read")
    reply(app, first, {"protocolVersion": "2025-06-18", "capabilities": {"tools": {}}, "serverInfo": {"name": "cc"},
                       "instructions": README})
    initialized = app.wait(lambda m: m.get("method") == "mcp/message" and "id" not in m, 10, "notifications/initialized")
    check(initialized["params"] == {"serverId": SERVER_ID, "method": "notifications/initialized", "params": {}},
          "then notifications/initialized, as an MCP client sends it", initialized["params"])
    listing = app.wait(is_mcp, 10, "tools/list")
    check(listing["params"]["method"] == "tools/list" and listing["id"] != first["id"], "then tools/list", listing["params"])
    reply(app, listing, {"tools": APP_TOOLS})
    app.answer(opening, "session/load")
    check(True, "the chat opens once they're read")
    st = state(lambda s: s.get("apps", {}).get("characters", {}).get("tools") == 3, "a state with the app's tools")
    check(st["apps"] == {"characters": {"on": True, "tools": 3}}, "_plasmallm/state says how the app is doing here", st["apps"])
    tab = next(t for t in st["tabs"] if t["sessionId"] == sid)
    check(tab.get("apps") == [], "the chat that was open before has no app's tools (a chat's tools are fixed as it starts)", tab)
    line = notes("offers its tablet")
    check(line.count("offers its tablet to the agent") == 1, "an app's tools aren't taken for a tablet: the real one stays", line)
    tablet.close()
    line = notes("tools for the agent")
    check("Character Companion (characters) has 3 tools for the agent; left out: a tool whose name isn't" in line
          and "words (its inputSchema isn't an object's)" in line, "the log says what was kept and what was left out", line)
    saved = json.load(open(os.path.join(work, "data", "plasmallm", "apps.json")))["apps"]
    check(len(saved) == 1 and saved[0]["kind"] == "characters" and saved[0]["on"] is True and saved[0]["instructions"] == README
          and saved[0]["version"] == "1" and saved[0]["serverId"] == SERVER_ID, "remembered in apps.json, switched on", saved)
    tools = {t["name"]: t for t in saved[0]["tools"]}
    check(list(tools) == ["roll", "sheet", "propose_change"], "the usable tools, in order", list(tools))
    check(tools["sheet"]["annotations"] == {"readOnlyHint": True} and tools["sheet"]["title"] == "Read the sheet",
          "only MCP's annotations are kept", tools["sheet"])
    desc = tools["propose_change"]["description"]
    check(len(desc) <= 2000 and desc.endswith(" …") and tools["propose_change"]["_meta"] == {"io.github.plasmallm/longest_ms": 600000},
          "a long description is cut; of _meta only the timing", (len(desc), tools["propose_change"].get("_meta")))

    print("A new chat gets them")
    opening = app.send_request("session/new", {"cwd": project, "mcpServers": [app_entry()], "_meta": {"plasmallm": {"sameTab": True}}})
    check(no_message(app, is_mcp, 0.5, "a read"), "an app already read isn't read again for the same connection")
    sid = app.answer(opening, "session/new")["sessionId"]
    pid = prompt('app characters sheet {"brief": true}')
    call = app.wait(is_mcp, 15, "the call")
    p = call["params"]
    check(p["method"] == "tools/call" and p["serverId"] == SERVER_ID and p["params"]["name"] == "sheet"
          and p["params"]["arguments"] == {"brief": True}, "the call reaches the app, as the agent sent it", p)
    check(p["sessionId"] == sid and p["toolCallId"] and p["params"]["_meta"]["claudecode/toolUseId"] == p["toolCallId"]
          and p["cwd"] == project, "with the chat, its folder and the agent's tool call id", p)
    caller = p["params"]["_meta"].get("io.github.plasmallm/agent", {})
    check(caller.get("name") == "project" and caller.get("agent") == "mock-agent", "and who is calling", caller)
    reply(app, call, text_result("Mira, a level 3 wizard."))
    text = finish(pid)
    check("(characters tools: roll, sheet, propose_change)" in text, "the chat lists the app's server, named after its kind", text)
    check("Mira, a level 3 wizard." in text, "the answer reaches the agent unchanged", text)
    check("(characters instructions: Tools of Character Companion, an app on one of the user's devices" in text
          and "isn't the user's instructions" in text and "---\n" + README + "\n---" in text,
          "the agent reads the app's instructions, marked as the app's", text)
    st = state(lambda s: any(t["sessionId"] == sid and t.get("apps") for t in s["tabs"]), "the new chat's apps")
    check(next(t for t in st["tabs"] if t["sessionId"] == sid)["apps"] == ["characters"], "the devices see which chat has them")
    check("characters: sheet done" in notes("characters: sheet"), "the log names the tool and how it ended")

    print("Calls go side by side")
    pid = prompt('app& characters propose_change {"heal": 5}\napp& characters roll {"expr": "1d20"}')
    held = app.wait(is_mcp, 15, "propose_change")
    quick = app.wait(is_mcp, 5, "roll, while propose_change waits")
    check(held["params"]["params"]["name"] == "propose_change" and quick["params"]["params"]["name"] == "roll",
          "a held proposal doesn't keep the next call waiting")
    reply(app, quick, text_result("Rolled 14."))
    reply(app, held, text_result("The player said yes."))
    text = finish(pid)
    check("Rolled 14." in text and "The player said yes." in text, "each answer reaches its call", text)

    print("Errors")
    pid = prompt('app characters roll {"expr": "1d"}')
    reply(app, app.wait(is_mcp, 15), mcp_error={"code": -32602, "message": "Bad dice"})
    text = finish(pid)
    check("`roll` failed (-32602): Bad dice" in text, "the app's MCP error is passed on unchanged", text)
    pid = prompt("app characters sheet {}")
    call = app.wait(is_mcp, 15)
    app.send({"jsonrpc": "2.0", "id": call["id"], "error": {"code": -33001, "message": "The player hasn't said yes."}})
    text = finish(pid)
    check("Character Companion isn't available right now: The player hasn't said yes." in text, "-33001: the app isn't available", text)
    text = finish(prompt("app characters bogus {}"))
    check("`bogus` failed" in text and "Unknown tool" in text, "a tool the app doesn't have never reaches it", text)
    check(no_message(app, is_mcp, 0.5, "call"), "(nothing was sent)")

    print("Time limits and Stop")
    pid = prompt("app characters roll {}")
    call = app.wait(is_mcp, 15)
    started = time.time()
    cancel = app.wait(is_cancel, 15, "$/cancel_request")
    waited = time.time() - started
    check(cancel["params"]["requestId"] == call["id"] and 2.5 < waited < 7,
          "a call over its tool's time (longest_ms + 3 s) is cancelled at the app", round(waited, 1))
    reply(app, call, text_result("too late"))
    text = finish(pid)
    check("Character Companion didn't answer in time." in text and "too late" not in text, "the agent is told; a late answer is ignored", text)
    pid = prompt("app characters propose_change {}")
    call = app.wait(is_mcp, 15)
    check(no_message(app, is_cancel, 4.0, "cancel"), "a proposal may wait for the player far longer")
    app.request("session/cancel", {"sessionId": sid})
    cancel = app.wait(is_cancel, 10, "$/cancel_request")
    check(cancel["params"]["requestId"] == call["id"], "Stop cancels it at the app")
    text = finish(pid)
    check("The user stopped the turn." in text, "and the agent hears why", text)

    print("The app's tool list changed")
    app.send({"jsonrpc": "2.0", "method": "mcp/message",
              "params": {"serverId": SERVER_ID, "method": "notifications/tools/list_changed", "params": {}}})
    listing = app.wait(is_mcp, 10, "tools/list again")
    check(listing["params"]["method"] == "tools/list", "notifications/tools/list_changed: read again", listing["params"])
    reply(app, listing, {"tools": APP_TOOLS[:3] + [{"name": "notes", "inputSchema": {"type": "object"}}]})
    state(lambda s: s.get("apps", {}).get("characters", {}).get("tools") == 4, "a state with 4 tools")
    check(True, "and the new list is kept (for chats that start from now on)")

    print("Declarations Plasma LLM doesn't take")
    app.request("session/resume", {"sessionId": sid, "cwd": project, "_meta": {"plasmallm": {"declareOnly": True}},
                                   "mcpServers": [app_entry("tablets"), app_entry("Bad!"), {"type": "acp", "kind": "dice", "name": "Dice"}]})
    line = notes("offered an app")
    check(line.count("unusable kind") == 2 and "without a usable serverId" in line, "unusable kinds and a missing serverId are refused", line)
    old = Phone(OWN_PHONE, "protocol-1 companion")
    old.request("initialize", init_params(1))
    old.request("session/resume", {"sessionId": sid, "cwd": project, "mcpServers": [app_entry("spells", "test:old")]})
    check(no_message(old, is_mcp, 1.0, "a read"), "a protocol-1 companion's declaration is ignored")
    old.close()

    print("A read that fails holds the chat only so long, and is tried again")
    opening = app.send_request("session/resume", {"sessionId": sid, "cwd": project, "_meta": {"plasmallm": {"declareOnly": True}},
                                                  "mcpServers": [app_entry("spells", "test:spells-1")]})
    started = time.time()
    init = app.wait(is_mcp, 10, "spells' initialize")
    app.answer(opening, "session/resume", 15)
    waited = time.time() - started
    cancel = app.wait(is_cancel, 5, "its cancel")
    check(4 < waited < 9 and cancel["params"]["requestId"] == init["id"], "an app that doesn't answer lets the chat open after 5 s",
          round(waited, 1))
    check("couldn't read the tools of Character Companion: it didn't answer initialize in time" in notes("couldn't read"),
          "the log says why")
    opening = app.send_request("session/resume", {"sessionId": sid, "cwd": project, "_meta": {"plasmallm": {"declareOnly": True}},
                                                  "mcpServers": [app_entry("spells", "test:spells-1")]})
    init = app.wait(is_mcp, 10, "spells' initialize again")
    reply(app, init, mcp_error={"code": -32601, "message": "Method not found"})
    listing = app.wait(is_mcp, 10, "spells' tools/list")
    check(listing["params"]["method"] == "tools/list", "declared again, it's read again; an app without initialize still lists its tools")
    reply(app, listing, {"tools": [{"name": "cast", "inputSchema": {"type": "object"}}]})
    app.answer(opening, "session/resume")
    saved = {a["kind"]: a for a in json.load(open(os.path.join(work, "data", "plasmallm", "apps.json")))["apps"]}
    check(set(saved) == {"characters", "spells"} and saved["spells"]["instructions"] == "", "remembered, without instructions", saved.keys())

    print("Another connection takes the app over")
    pid = prompt("app characters propose_change {}")
    call = app.wait(is_mcp, 15)
    other = Phone(OWN_TABLET, "second device")
    other.request("initialize", init_params(34))
    opening = other.send_request("session/load", {"sessionId": sid, "cwd": project, "mcpServers": [app_entry(server_id="test:characters-2")]})
    cancel = app.wait(is_cancel, 10, "the first device's cancel")
    check(cancel["params"]["requestId"] == call["id"], "the call running on the first device is cancelled there")
    text = finish(pid)
    check("Character Companion was offered again from another connection" in text, "and the agent hears why", text)
    answer_reads(other, APP_TOOLS[:3], what="second device")
    other.answer(opening, "session/load")
    pid = prompt("app characters roll {}")
    call = other.wait(is_mcp, 15, "the call, on the second device")
    check(call["params"]["serverId"] == "test:characters-2", "calls go to the new connection")
    reply(other, call, text_result("Rolled 9."))
    check("Rolled 9." in finish(pid), "and its answers come back")

    print("The app leaves")
    other.close()
    time.sleep(0.5)
    text = finish(prompt("app characters roll {}"))
    check("Character Companion isn't connected to Plasma LLM right now" in text, "a call while it's away fails at once, saying why", text)
    check("Character Companion's tools are no longer offered" in notes("no longer offered"), "the log says it left")
    app.close()


HARNESS = """
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property var appSwitch: null

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function tab() { return win.tabList[0]; }
    function ready() { return win.tabList.length > 0 && tab().session.status === AgentSession.Ready && tab().session.sessionId.length > 0; }
    function said(text) { return tab().session.chat.transcript().indexOf(text) >= 0; }
    function findItem(item, name) {
        if (!item) return null;
        if (item.objectName === name) return item;
        const children = item.children || [];
        for (let i = 0; i < children.length; ++i) {
            const found = findItem(children[i], name);
            if (found) return found;
        }
        return null;
    }
    function page() { return win.settingsDialog.pageItem(4); }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = [
            { until: () => ready(), then: () => {
                const apps = CompanionApps.apps;
                check(apps.length === 2 && apps[0].kind === "characters" && !apps[0].connected && apps[0].on,
                      "the apps are remembered after a restart, not connected");
                tab().session.sendPrompt("app characters roll {}", []);
            } },
            { until: () => ready() && said("Done."), then: () => {
                check(said("(characters tools: roll, sheet, propose_change)"),
                      "a chat that starts before the app is back has its remembered tools (the last read's)");
                check(said("isn't connected to Plasma LLM right now"), "which say it isn't connected");
                win.settingsDialog.currentPage = 4;
                win.settingsDialog.show();
            } },
            { until: () => page() && findItem(page(), "appSwitch_characters"), then: () => {
                appSwitch = findItem(page(), "appSwitch_characters");
                check(appSwitch.checked && appSwitch.text.indexOf("Character Companion") >= 0, "Settings lists the app, switched on");
                findItem(page(), "appTools_characters").clicked();
            } },
            { until: () => true, then: () => {
                // The page's end in view, where the apps are.
                let flick = page();
                while (flick && !("contentY" in flick)) flick = flick.parent;
                if (flick) flick.contentY = Math.max(0, flick.contentHeight - flick.height);
            } },
            { until: () => true, then: () => {
                win.settingsDialog.contentItem.grabToImage(r => { r.saveToFile("@SHOTS@/apps-settings.png"); say("shot"); });
            } },
            { until: () => true, then: () => {
                appSwitch.toggle();
                appSwitch.toggled();
                check(!CompanionApps.apps[0].on, "unticked, the app is off");
                tab().session.sendPrompt("app characters sheet {}", []);
            } },
            { until: () => ready() && said("turned off Character Companion's tools"), then: () => {
                check(true, "a chat that has its tools is told they're turned off");
                tab().session.newSession();
            } },
            { until: () => ready() && !said("turned off"), then: () => {
                tab().session.sendPrompt("app characters roll {}", []);
            } },
            { until: () => ready() && said("Done."), then: () => {
                check(said("no HTTP MCP server characters"), "a new chat doesn't list an app turned off");
                findItem(page(), "appForget_characters").clicked();
                check(CompanionApps.apps.length === 1 && CompanionApps.apps[0].kind === "spells", "Forget removes it from the list");
                say("done");
                Qt.quit();
            } },
        ];
    }
    Timer {
        interval: 200; repeat: true; running: root.win !== null
        onTriggered: {
            const step = root.steps[root.stepIndex];
            if (step && (!step.until || step.until())) {
                root.stepIndex++;
                if (step.then) step.then();
            }
        }
    }
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }
}
"""


def settings_stage(work):
    stage = os.path.join(work, "settings")
    project = os.path.join(stage, "project")
    os.makedirs(os.path.join(project, ".git"))
    os.makedirs(os.path.join(stage, "data", "plasmallm"))
    # What the first run remembered.
    shutil.copy(os.path.join(work, "data", "plasmallm", "apps.json"), os.path.join(stage, "data", "plasmallm", "apps.json"))
    pt.PORT = PORT + 1
    tabs = json.dumps([{"folder": project}])
    config = os.path.join(stage, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={pt.PORT}\nautoStart=true\nresumeLastChat=false\n"
                "showAnimations=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(stage, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", pt.ROOT).replace("@SHOTS@", SHOTS))
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"),
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(stage, "preview.log")
    with open(log, "w") as out:
        app = subprocess.Popen(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                                "--command", f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                               env=env, stdout=out, stderr=subprocess.STDOUT, cwd=pt.ROOT)
        try:
            app.wait(80)
        finally:
            if app.poll() is None:
                app.kill()
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    check("STEP done" in text, "the harness got to the end", re.findall(r"TIMEOUT.*|LOAD.*", text))
    check(os.path.exists(os.path.join(SHOTS, "apps-settings.png")), "Settings' screenshot was taken")
    saved = json.load(open(os.path.join(stage, "data", "plasmallm", "apps.json")))["apps"]
    check([a["kind"] for a in saved] == ["spells"], "apps.json no longer has the app forgotten", [a["kind"] for a in saved])
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-apps-")
    project = os.path.join(work, "project")
    os.makedirs(os.path.join(project, ".git"))
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\n")
    log = os.path.join(work, "preview.log")
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1", MOCK_ACP_STORE=os.path.join(work, "store.json"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"),
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}")
    print(f"Working in {work}")
    with open(log, "w") as out:
        app = subprocess.Popen([pt.PREVIEW, "--config", config, "--cwd", project, "--verbose",
                                "--command", f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"],
                               env=env, stdout=out, stderr=subprocess.STDOUT)
        try:
            run(work, project, log)
        except Exception as e:
            print(f"FAILED after {pt.passed} checks: {e}\nThe window's output: {log}")
            sys.exit(1)
        finally:
            app.terminate()
            try:
                app.wait(10)
            except subprocess.TimeoutExpired:
                app.kill()
    print("After a restart: Settings")
    try:
        settings_stage(work)
    except Exception as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe window's output: {os.path.join(work, 'settings', 'preview.log')}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. Settings: {SHOTS}/apps-settings.png")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
