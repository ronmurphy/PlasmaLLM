#!/usr/bin/env python3
"""Headless test of tabs with other agents (TASKLIST item 8, companion
protocol 15): the agent list a device asks for, a new tab with another agent
opened from a phone, showing and closing tabs, and the tab coming back with
its agent after a restart.

    python3 tests/agents_test.py            (after building)

The window runs offscreen with the mock agent as Claude, and the same mock
agent as "Mock Codex" (an agent of the user's own, in agents.json); the ACP
Registry is a small file of the test's own (PLASMALLM_AGENT_REGISTRY), so
nothing is fetched. AGENTS_TEST_PORT picks the port (default 18774).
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
from phone_test import OWN_PHONE, Phone, check, expect_error, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("AGENTS_TEST_PORT", "18774"))
SHOTS = tempfile.mkdtemp(prefix="plasmallm-agents-shots-")
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"

REGISTRY = {"version": "1.0.0", "agents": [
    {"id": "claude-acp", "name": "Claude Agent", "version": "1", "description": "Claude",
     "distribution": {"npx": {"package": "@agentclientprotocol/claude-agent-acp@1"}}},
    {"id": "codex-acp", "name": "Codex", "version": "2", "description": "OpenAI's",
     "distribution": {"npx": {"package": "@agentclientprotocol/codex-acp@2"}}},
    {"id": "antigravity-acp", "name": "Google Antigravity", "version": "1.5",
     "distribution": {"binary": {"linux-x86_64": {"archive": "https://example.invalid/a.zip", "cmd": "./agy_acp_server.par"}}}},
    # A download whose program, installed by the user, runs with the registry's arguments.
    {"id": "other-binary", "name": "Other Binary", "version": "3",
     "distribution": {"binary": {"linux-x86_64": {"archive": "https://example.invalid/b.zip", "cmd": "./dist/fake-agent",
                                                  "args": ["acp", "--quiet"]}}}},
    {"id": "zed-other", "name": "Another Agent", "version": "0.1",
     "distribution": {"uvx": {"package": "other-agent", "args": ["acp"]}}},
    {"id": "../bad", "name": "Bad id", "distribution": {"npx": {"package": "x"}}},
]}
LOCAL = {"agents": [
    {"id": "mock-codex", "name": "Mock Codex", "description": "The mock agent, as another agent",
     "command": f"{MOCK} --agent-name mock-codex"},
    {"id": "missing", "name": "Missing", "command": "/nonexistent/agent --acp"},
    {"id": "dies", "name": "Dies", "command": f'{sys.executable} -c "import sys; sys.exit(3)"'},
]}


def init_params():
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "agents-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": 15}}}


def latest_state(phone, predicate, what, timeout=20):
    """The newest _plasmallm/state that matches, waiting for one if needed."""
    end = time.time() + timeout
    while True:
        states = [m for m in phone.inbox if m.get("method") == "_plasmallm/state"]
        if states and predicate(states[-1]["params"]):
            return states[-1]["params"]
        left = end - time.time()
        if left <= 0:
            raise TimeoutError(f"no state where {what}: {states[-1]['params'] if states else None}")
        seen = [id(m) for m in phone.inbox]  # wait() looks in the inbox first: only a new one
        try:
            phone.inbox.append(phone.wait(lambda m: m.get("method") == "_plasmallm/state" and id(m) not in seen, left, what))
        except TimeoutError:
            continue


def system_bin(stage):
    """A folder for PATH with the few programs the window may run, linked from the system's."""
    folder = os.path.join(stage, "system-bin")
    if not os.path.isdir(folder):
        os.makedirs(folder)
        for program in ("sh", "bash", "env", "git", "python3"):
            found = shutil.which(program)
            if found:
                os.symlink(found, os.path.join(folder, program))
    return folder


def start_app(stage, log_name, cwd=None):
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"),
               PLASMALLM_AGENT_REGISTRY=os.path.join(stage, "registry.json"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1",
               # Only a few programs, never an agent the user has installed (a real `agy` would start a real
               # agent), plus those the test installs in its HOME's ~/.local/bin, which the app adds itself.
               PATH=system_bin(stage))
    log = os.path.join(stage, log_name)
    out = open(log, "w")
    args = [pt.PREVIEW, "--config", os.path.join(stage, "preview.conf"), "--verbose", "--command", MOCK]
    if cwd:
        args += ["--cwd", cwd]
    return subprocess.Popen(args, env=env, stdout=out, stderr=subprocess.STDOUT), log


def stop_app(app):
    app.terminate()
    try:
        app.wait(15)
    except subprocess.TimeoutExpired:
        app.kill()


def qml_errors(log):
    with open(log, errors="replace") as f:
        return [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]


def first_run(stage, alpha, beta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    meta = phone.request("initialize", init_params())["_meta"]["plasmallm"]
    check(meta["protocol"] == 35, "PlasmaLLM speaks companion protocol 35", meta["protocol"])
    first = meta["tabs"][0]
    check(len(meta["tabs"]) == 1 and first["agentId"] == "claude-acp" and len(first["tabId"]) > 0,
          "each tab says its agent (Claude's tab: claude-acp) and has a tab id", meta["tabs"])
    claude_tab = first["tabId"]
    phone.request("session/load", {"sessionId": meta["sessionId"], "cwd": meta["cwd"], "mcpServers": []})

    print("The agent list")
    listed = phone.request("_plasmallm/agents", {})
    agents = {a["id"]: a for a in listed["agents"]}
    ids = [a["id"] for a in listed["agents"]]
    check(listed["defaultAgent"] == "claude-acp" and ids[0] == "claude-acp" and agents["claude-acp"]["isDefault"],
          "Claude first, the default", ids)
    check(ids[1:3] == ["codex-acp", "antigravity-acp"] and ids.index("mock-codex") < ids.index("zed-other"),
          "then the agents being made to work here, the user's own, and the rest", ids)
    check(agents["codex-acp"]["kind"] == "npx" and agents["codex-acp"]["featured"] and agents["codex-acp"]["tested"]
          and agents["antigravity-acp"]["tested"] and not agents["other-binary"]["tested"],
          "Codex runs with npx, featured, tried here, as Antigravity was; the others not yet", agents["codex-acp"])
    check(not agents["antigravity-acp"]["ready"] and "can't install" in agents["antigravity-acp"]["why"]
          and "its own “agy” command" in agents["antigravity-acp"]["why"],
          "a binary agent can't start yet, and says why, and what installing works", agents["antigravity-acp"])
    check(not agents["other-binary"]["ready"] and "its own “fake-agent” command" in agents["other-binary"]["why"],
          "another names its program, from the registry's download for this computer", agents["other-binary"])
    check(agents["mock-codex"]["ready"] and agents["mock-codex"]["kind"] == "command", "the user's own agent is ready", agents["mock-codex"])
    check(not agents["missing"]["ready"] and "isn't installed" in agents["missing"]["why"], "one whose command is missing isn't", agents["missing"])
    check("../bad" not in agents, "an entry with a strange id is left out")
    check(agents["zed-other"]["kind"] == "uvx", "uvx agents are listed too", agents["zed-other"])

    print("A new tab with another agent")
    expect_error("an agent Plasma LLM doesn't know", lambda: phone.request(
        "session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": "nope"}}}), reason="unknown_agent")
    expect_error("an agent that can't start opens no tab", lambda: phone.request(
        "session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": "antigravity-acp"}}}), reason="agent_unavailable")
    expect_error("nor in a folder that isn't there", lambda: phone.request(
        "session/new", {"cwd": beta + "-gone", "mcpServers": [], "_meta": {"plasmallm": {"agent": "mock-codex"}}}), reason="no_folder")
    check(len(latest_state(phone, lambda s: True, "any")["tabs"]) == 1, "still one tab")
    phone.inbox.clear()
    opened = phone.request("session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": "mock-codex"}}})
    chat = opened["sessionId"]
    state = latest_state(phone, lambda s: s["sessionId"] == chat, "the new tab's chat in front")
    tab = next(t for t in state["tabs"] if t["front"])
    check(len(state["tabs"]) == 2 and tab["agentId"] == "mock-codex" and tab["agent"]["name"] == "mock-codex" and tab["cwd"] == beta,
          "the tab opens in front, in that folder, running that agent", state["tabs"])
    codex_tab = tab["tabId"]
    check(opened.get("_meta", {}).get("plasmallm", {}).get("tabId") == codex_tab, "the answer names the new tab", opened.get("_meta"))
    check(tab["tabletTools"] is False, "each tab says whether it has the tablet's tools (not here: the setting is off)", tab)
    check(state["tabs"][0]["agentId"] == "claude-acp" and not state["tabs"][0]["front"], "Claude's tab stays, in the back", state["tabs"])

    listed = phone.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("sessionUpdate") == "available_commands_update",
                        what="the agent's commands")["params"]["update"]["availableCommands"]
    check([c["name"] for c in listed[:2]] == ["all", "msg"] and listed[1].get("input", {}).get("hint") == "tab names, then the message"
          and len(listed) > 2, "the device's commands start with Plasma LLM's /all and /msg, then the agent's (protocol 29)", listed[:3])
    reply = phone.request("session/prompt", {"sessionId": chat, "prompt": [{"type": "text", "text": "busy 1"}]})
    check(reply["stopReason"] == "end_turn", "the device talks to the new agent", reply)
    listing = phone.request("session/list", {"cwd": beta})
    check(any(s["sessionId"] == chat for s in listing.get("sessions", [])), "session/list goes to the agent of the tab in front", listing)

    print("Keys (Settings → Keys, keys.json): each agent starts with its own, and those for every agent")
    def env_of(session, name):
        phone.inbox.clear()
        phone.request("session/prompt", {"sessionId": session, "prompt": [{"type": "text", "text": "env " + name}]})
        return phone.texts("agent_message_chunk")
    check(env_of(chat, "MOCK_KEY") == "codex-only", "the other agent gets its own key, over the one for every agent")
    check(env_of(chat, "MOCK_SHARED") == "everyone", "and the key for every agent")
    phone.request("_plasmallm/show_tab", {"tabId": claude_tab})
    claude_chat = latest_state(phone, lambda s: s["tabs"][0]["front"], "Claude's tab in front")["sessionId"]
    check(env_of(claude_chat, "MOCK_KEY") == "shared", "Claude gets the shared one, not the other agent's")
    check(env_of(claude_chat, "MOCK_SHARED") == "everyone" and env_of(claude_chat, "MOCK_NONE") == "(unset)", "and nothing it wasn't given")

    print("/all and /msg from a phone (companion protocol 29)")
    state = latest_state(phone, lambda s: len(s["tabs"]) == 2 and all(t.get("name") for t in s["tabs"]), "the tabs' names")
    names = {t["agentId"]: t["name"] for t in state["tabs"]}
    check(names == {"claude-acp": os.path.basename(alpha), "mock-codex": os.path.basename(beta)}, "each tab says its name, for /msg", names)
    codex_name = names["mock-codex"]
    def prompt(text):
        return phone.request("session/prompt", {"sessionId": claude_chat, "prompt": [{"type": "text", "text": text}]})
    expect_error("/msg naming no tab is refused, listing the tabs", lambda: prompt("/msg nobody hello"),
                 contains=f"No tab is called “nobody”. The tabs: {names['claude-acp']}, {codex_name}.", reason="unknown_tab")
    expect_error("and one with nothing after the names", lambda: prompt(f"/msg {codex_name}"), reason="invalid_params")
    phone.inbox.clear()
    reply = prompt(f"/msg {codex_name.upper()}: env MOCK_SHARED")
    sent = reply.get("_meta", {}).get("plasmallm", {}).get("sent", {})
    check(reply["stopReason"] == "end_turn" and sent == {"to": [codex_name], "later": [], "text": f"Sent to {codex_name}."},
          "/msg goes to the tab it names (any case; a colon ends the names), and the answer says who got it", reply)
    check(not phone.texts("agent_message_chunk") and not phone.updates("user_message_chunk"), "the phone's own tab's agent doesn't get it")
    phone.request("_plasmallm/show_tab", {"tabId": codex_tab})
    latest_state(phone, lambda s: s["sessionId"] == chat and not s["tabs"][0]["front"], "the other agent's tab in front")
    def history():
        phone.inbox.clear()
        phone.request("session/load", {"sessionId": chat, "cwd": beta, "mcpServers": []})
        return phone.updates()
    end = time.time() + 20
    while "Got it, for tabs" not in "".join(u["update"].get("content", {}).get("text", "") for u in history()) and time.time() < end:
        time.sleep(0.3)
    marked = [u["update"] for u in phone.updates("user_message_chunk") if u["update"].get("_meta", {}).get("plasmallm", {}).get("to")]
    check(len(marked) == 1 and marked[0]["_meta"]["plasmallm"]["to"] == {"tabs": [codex_name]}
          and marked[0]["content"]["text"] == f"[To tabs: {codex_name}] env MOCK_SHARED",
          "its agent gets it as the user's message, marked for devices with the tabs it went to", marked)
    check(f"Got it, for tabs {codex_name}." in phone.texts("agent_message_chunk"), "and answers it")
    phone.request("_plasmallm/show_tab", {"tabId": claude_tab})
    # Both idle, so neither keeps it for later (a kept one would reach the
    # next tab of that name, below).
    latest_state(phone, lambda s: s["tabs"][0]["front"] and not any(t["busy"] for t in s["tabs"]), "Claude's tab in front again, both idle")
    reply = prompt("/all env MOCK_NONE")
    sent = reply.get("_meta", {}).get("plasmallm", {}).get("sent", {})
    check(sent.get("to") == [names["claude-acp"], codex_name] and sent.get("later") == [] and sent.get("text") == "Sent to all 2 tabs.",
          "/all from the phone goes to every tab, the phone's own too", reply)
    wait_for_reply = time.time() + 20
    while "Got it, for all tabs." not in phone.texts("agent_message_chunk") and time.time() < wait_for_reply:
        time.sleep(0.3)
    check(any(u["update"].get("_meta", {}).get("plasmallm", {}).get("to") == {"all": True} for u in phone.updates("user_message_chunk")),
          "and the phone sees it arrive in its own tab, marked as to all tabs")
    # DroidACP sends /msg as a plain prompt even while its tab works (not
    # as steering): taken then too, since it starts no turn there.
    latest_state(phone, lambda s: not any(t["busy"] for t in s["tabs"]), "both idle again")
    running = phone.send_request("session/prompt", {"sessionId": claude_chat, "prompt": [{"type": "text", "text": "hello from the phone"}]})
    phone.wait(lambda m: m.get("method") == "session/request_permission", what="the running prompt's permission request")
    try:
        reply = prompt(f"/msg {codex_name} env MOCK_NONE")
    except pt.RpcError as e:
        reply = {"error": str(e)}
    check(reply.get("_meta", {}).get("plasmallm", {}).get("sent", {}).get("to") == [codex_name],
          "/msg is taken while the phone's own prompt runs, not refused as busy", reply)
    phone.request("session/cancel", {"sessionId": claude_chat})
    check(phone.answer(running, "session/prompt")["stopReason"] == "cancelled", "and that prompt goes on until it's stopped")
    latest_state(phone, lambda s: not any(t["busy"] for t in s["tabs"]), "both idle after the cancel and the other tab's answer", timeout=30)

    print("Showing and closing tabs")
    phone.request("_plasmallm/show_tab", {"tabId": claude_tab})
    state = latest_state(phone, lambda s: s["tabs"][0]["front"], "Claude's tab in front")
    check(state["cwd"] == alpha, "show_tab brings a tab to the front", state["cwd"])
    expect_error("a tab that isn't there", lambda: phone.request("_plasmallm/show_tab", {"tabId": "nope"}), reason="no_tab")

    print("Download-only agents, once their own programs are installed")
    installed = os.path.join(stage, ".local", "bin")  # the app looks there itself, as a desktop launcher's PATH often lacks it
    os.makedirs(installed, exist_ok=True)
    for program, name, extra in (("agy", "fake-agy", "--list-all-cwds --antigravity-tools"), ("fake-agent", "fake-agent", "")):
        path = os.path.join(installed, program)
        with open(path, "w") as f:
            f.write(f'#!/bin/sh\necho "$@" > "{stage}/{program}-args"\nexec {MOCK} --agent-name {name} {extra}\n')
        os.chmod(path, 0o755)
    agents = {a["id"]: a for a in phone.request("_plasmallm/agents", {})["agents"]}
    check(agents["antigravity-acp"]["ready"] and "why" not in agents["antigravity-acp"]
          and agents["other-binary"]["ready"], "they're ready, without a restart", (agents["antigravity-acp"], agents["other-binary"]))
    agy_chat = ""
    for agent_id, program, args in (("antigravity-acp", "agy", "acp"), ("other-binary", "fake-agent", "acp --quiet")):
        phone.inbox.clear()
        opened = phone.request("session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": agent_id}}}, timeout=30)
        state = latest_state(phone, lambda s: s["sessionId"] == opened["sessionId"], "its tab's chat in front")
        tab = next(t for t in state["tabs"] if t["front"])
        ran = open(os.path.join(stage, f"{program}-args")).read().strip()
        check(tab["agentId"] == agent_id and ran == args,
              f"{agent_id} runs as “{program} {args}”" + (" (Antigravity's CLI, not its download)" if program == "agy" else ""),
              (tab["agentId"], ran))
        if agent_id == "antigravity-acp":
            agy_chat = opened["sessionId"]
            # Antigravity's session/list returns chats from every folder; both
            # the phone's session/list and the desktop History keep only beta's.
            phone.request("session/prompt", {"sessionId": agy_chat, "prompt": [{"type": "text", "text": "busy 0.1"}]})
            listed = phone.request("session/list", {"cwd": beta})["sessions"]
            listed_ids = [s["sessionId"] for s in listed]
            check(agy_chat in listed_ids and claude_chat not in listed_ids
                  and all(s.get("cwd") == beta for s in listed),
                  "session/list for devices filters out other folders' chats when an agent ignores cwd", listed)
            time.sleep(0.5)  # let refreshSessions finish and log PREVIEW sessions
            sessions_lines = [line for line in open(log, errors="replace") if "PREVIEW sessions:" in line]
            desktop = json.loads(sessions_lines[-1].split("PREVIEW sessions:", 1)[1].strip()) if sessions_lines else []
            desktop_ids = [s["sessionId"] for s in desktop]
            check(agy_chat in desktop_ids and claude_chat not in desktop_ids,
                  "desktop History filters out other folders' chats too", desktop)

            # Companion protocol 35: devices see both "in this chat" and "in this project"
            # as plain options when the agent has no allow_always (except restart_app).
            def ask_and_answer(session_id, text, choose_option):
                phone.inbox.clear()
                req = phone.send_request("session/prompt", {"sessionId": session_id, "prompt": [{"type": "text", "text": text}]})
                perm = phone.wait(lambda m: m.get("method") == "session/request_permission", what=f"permission for {text}")
                phone.send({"jsonrpc": "2.0", "id": perm["id"],
                            "result": {"outcome": {"outcome": "selected", "optionId": choose_option}}})
                phone.answer(req, "session/prompt")
                return perm["params"]["options"], phone.texts("agent_message_chunk")

            opts, reply_text = ask_and_answer(agy_chat, 'ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}',
                                              "plasmallm-allow-in-chat")
            opt_ids = [o["optionId"] for o in opts]
            check("plasmallm-allow-in-chat" in opt_ids and "plasmallm-allow-in-project" in opt_ids
                  and all(o["kind"] == "allow_always" for o in opts if o["optionId"].startswith("plasmallm-allow-"))
                  and "Permission: allow." in reply_text,
                  "device sees both allow-in-chat and allow-in-project options and answering chat rule allows it",
                  (opts, reply_text))
            phone.inbox.clear()
            phone.request("session/prompt", {"sessionId": agy_chat,
                                           "prompt": [{"type": "text", "text": 'ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}'}]})
            check(not any(m.get("method") == "session/request_permission" for m in phone.inbox)
                  and "Permission: allow." in phone.texts("agent_message_chunk"),
                  "saved chat rule auto-allows the next call without asking the device")

            restart_opts, _ = ask_and_answer(agy_chat, "ask-mcp mcp_plasmallm_restart_app {}", "deny")
            restart_ids = [o["optionId"] for o in restart_opts]
            check("plasmallm-allow-in-chat" not in restart_ids and "plasmallm-allow-in-project" not in restart_ids,
                  "restart_app is never offered always-allow at either scope", restart_opts)

            proj_opts, proj_reply = ask_and_answer(agy_chat, "ask-mcp mcp_other_server_run {}", "plasmallm-allow-in-project")
            check(any(o["optionId"] == "plasmallm-allow-in-project" and o["name"] == "Always allow mcp_other_server_run in this project"
                      for o in proj_opts) and "Permission: allow." in proj_reply,
                  "allow-in-project option carries its plain name and allows the call", (proj_opts, proj_reply))
            rules_path = os.path.join(stage, "data", "plasmallm", "allow-rules.json")
            with open(rules_path) as f:
                saved_rules = json.load(f)
            check(agy_chat in saved_rules.get("chats", {})
                  and any(p.get("folder") == beta and p.get("agent") == "antigravity-acp" for p in saved_rules.get("projects", [])),
                  "chat and project allow rules are written to allow-rules.json", saved_rules)
            check((os.stat(rules_path).st_mode & 0o777) == 0o600,
                  "allow-rules.json is created with mode 0600", oct(os.stat(rules_path).st_mode & 0o777))
        phone.request("_plasmallm/close_tab", {"tabId": tab["tabId"]})
        latest_state(phone, lambda s: len(s["tabs"]) == 2, "two tabs again")

    print("An agent that stops at once")
    phone.inbox.clear()
    error = expect_error("its new chat fails, saying why", lambda: phone.request(
        "session/new", {"cwd": alpha, "mcpServers": [], "_meta": {"plasmallm": {"agent": "dies"}}}, timeout=30),
                 contains="exited", reason="open_failed")
    state = latest_state(phone, lambda s: len(s["tabs"]) == 3, "three tabs")
    dead = next(t for t in state["tabs"] if t["agentId"] == "dies")
    check(error.plasma.get("tabId") == dead["tabId"], "and names the tab it opened, to offer closing it", error.plasma)
    check(dead["sessionId"] == "" and dead["front"], "its tab is there, in front, without a chat", dead)
    check(phone.request("_plasmallm/agents", {})["agents"][0]["id"] == "claude-acp", "and the device stays connected")
    phone.request("_plasmallm/close_tab", {"tabId": dead["tabId"]})
    state = latest_state(phone, lambda s: len(s["tabs"]) == 2, "two tabs")
    check(all(t["agentId"] != "dies" for t in state["tabs"]), "close_tab closes a tab, even one without a chat", state["tabs"])

    print("Closing a working tab")
    phone.request("_plasmallm/show_tab", {"tabId": codex_tab})
    latest_state(phone, lambda s: s["sessionId"] == chat, "Codex's tab in front")
    working = phone.send_request("session/prompt", {"sessionId": chat, "prompt": [{"type": "text", "text": "busy 20"}]})
    latest_state(phone, lambda s: s["busy"], "the agent working")
    expect_error("a working agent's tab isn't closed unasked", lambda: phone.request("_plasmallm/close_tab", {"tabId": codex_tab}),
                 reason="busy")
    phone.request("_plasmallm/close_tab", {"tabId": codex_tab, "force": True})
    state = latest_state(phone, lambda s: len(s["tabs"]) == 1, "one tab")
    check(state["tabs"][0]["agentId"] == "claude-acp", "with force: true it is closed, mid-turn", state["tabs"])
    try:
        phone.answer(working, "the cut turn", 15)
    except pt.RpcError:
        pass
    expect_error("the last tab stays", lambda: phone.request("_plasmallm/close_tab", {"tabId": claude_tab}), reason="last_tab")

    print("Saved for the next start")
    reopened = phone.request("session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": "mock-codex"}}})
    saved_chat = reopened["sessionId"]
    phone.request("session/prompt", {"sessionId": saved_chat, "prompt": [{"type": "text", "text": "busy 1"}]})
    phone.close()
    return saved_chat, agy_chat


def second_run(stage, beta, saved_chat, agy_chat, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone again")
    meta = phone.request("initialize", init_params())["_meta"]["plasmallm"]
    state = latest_state(phone, lambda s: any(t["agentId"] == "mock-codex" and t["sessionId"] for t in s["tabs"]),
                         "Mock Codex's tab back with its chat", 30) if not any(
        t["agentId"] == "mock-codex" and t["sessionId"] for t in meta["tabs"]) else meta
    codex = next(t for t in state["tabs"] if t["agentId"] == "mock-codex")
    check(codex["cwd"] == beta and codex["agent"]["name"] == "mock-codex", "after a restart the tab comes back with its agent", codex)
    check(codex["sessionId"] == saved_chat, "and its chat", (codex["sessionId"], saved_chat))
    with open(os.path.join(stage, "data", "plasmallm", "chats.json")) as f:
        folders = json.load(f).get("folders", {})
    entry = folders.get(beta, {})
    check(entry.get("last:mock-codex") == saved_chat and entry.get("last") != saved_chat,
          "a folder's last chat is kept per agent, so Claude never tries to open Codex's", entry)

    # A look at the tab bar: the other agent's tab says which agent it has.
    front = next(t for t in state["tabs"] if t["front"])
    phone.request("session/load", {"sessionId": front["sessionId"], "cwd": front["cwd"], "mcpServers": []})
    phone.inbox.clear()
    asked = phone.send_request("session/prompt", {"sessionId": front["sessionId"],
                                                  "prompt": [{"type": "text", "text": 'tool screenshot {"target": "window"}'}]})
    phone.answer(asked, "session/prompt")
    found = re.search(r"\(file://(/[^)]+\.png)\)", phone.texts("agent_message_chunk"))
    check(found is not None, "a screenshot of the window, for a look")
    if found:
        shutil.copy(found.group(1), os.path.join(SHOTS, "agent-tabs.png"))

    # Saved allow rules survive a restart: the project rule applies to a brand new
    # Antigravity chat in beta, while the chat rule applies only to the reopened agy_chat.
    phone.inbox.clear()
    fresh_agy = phone.request("session/new", {"cwd": beta, "mcpServers": [], "_meta": {"plasmallm": {"agent": "antigravity-acp"}}}, timeout=30)
    fresh_sid = fresh_agy["sessionId"]
    fresh_tab = next(t for t in latest_state(phone, lambda s: s["sessionId"] == fresh_sid, "new agy tab in front")["tabs"] if t["front"])
    phone.inbox.clear()
    phone.request("session/prompt", {"sessionId": fresh_sid, "prompt": [{"type": "text", "text": "ask-mcp mcp_other_server_run {}"}]})
    check(not any(m.get("method") == "session/request_permission" for m in phone.inbox)
          and "Permission: allow." in phone.texts("agent_message_chunk"),
          "after a restart, project rule auto-allows a new chat of the same agent in that project")
    phone.inbox.clear()
    req = phone.send_request("session/prompt", {"sessionId": fresh_sid,
                                                "prompt": [{"type": "text", "text": 'ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}'}]})
    perm = phone.wait(lambda m: m.get("method") == "session/request_permission", what="chat rule does not apply to another chat")
    phone.send({"jsonrpc": "2.0", "id": perm["id"], "result": {"outcome": {"outcome": "selected", "optionId": "deny"}}})
    phone.answer(req, "session/prompt")
    check(True, "chat rule does not leak to another chat in the same project")
    phone.request("session/load", {"sessionId": agy_chat, "cwd": beta, "mcpServers": []})
    phone.inbox.clear()
    phone.request("session/prompt", {"sessionId": agy_chat,
                                   "prompt": [{"type": "text", "text": 'ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}'}]})
    check(not any(m.get("method") == "session/request_permission" for m in phone.inbox)
          and "Permission: allow." in phone.texts("agent_message_chunk"),
          "after a restart, chat rule still auto-allows the reopened chat")
    # Corrupt allow-rules.json is moved aside to .bad and logged instead of overwritten.
    rules_path = os.path.join(stage, "data", "plasmallm", "allow-rules.json")
    bad_path = rules_path + ".bad"
    with open(rules_path, "w") as f:
        f.write("{corrupt json")
    phone.inbox.clear()
    req = phone.send_request("session/prompt", {"sessionId": agy_chat,
                                                "prompt": [{"type": "text", "text": "ask-mcp mcp_third_server_run {}"}]})
    perm = phone.wait(lambda m: m.get("method") == "session/request_permission", what="permission after corrupt allow-rules.json")
    phone.send({"jsonrpc": "2.0", "id": perm["id"],
                "result": {"outcome": {"outcome": "selected", "optionId": "plasmallm-allow-in-chat"}}})
    phone.answer(req, "session/prompt")
    check(os.path.exists(bad_path) and open(bad_path).read() == "{corrupt json"
          and (os.stat(rules_path).st_mode & 0o777) == 0o600
          and "allow-rules.json could not be read" in open(log, errors="replace").read(),
          "corrupt allow-rules.json is moved to .bad, logged, and replaced with mode 0600",
          (os.path.exists(bad_path), oct(os.stat(rules_path).st_mode & 0o777) if os.path.exists(rules_path) else None))

    # A data folder that can't be written: the rule still holds for the rest of the run
    # (kept in memory), and the failure is logged.
    data_dir = os.path.dirname(rules_path)
    ask_fourth = {"sessionId": agy_chat, "prompt": [{"type": "text", "text": "ask-mcp mcp_fourth_server_run {}"}]}
    os.chmod(data_dir, 0o555)
    try:
        phone.inbox.clear()
        req = phone.send_request("session/prompt", ask_fourth)
        perm = phone.wait(lambda m: m.get("method") == "session/request_permission", what="permission with a read-only data folder")
        phone.send({"jsonrpc": "2.0", "id": perm["id"],
                    "result": {"outcome": {"outcome": "selected", "optionId": "plasmallm-allow-in-chat"}}})
        phone.answer(req, "session/prompt")
        phone.inbox.clear()
        phone.request("session/prompt", ask_fourth)
        check(not any(m.get("method") == "session/request_permission" for m in phone.inbox)
              and "Permission: allow." in phone.texts("agent_message_chunk")
              and "Could not open" in open(log, errors="replace").read(),
              "a rule that can't be saved (read-only folder) still holds in memory, and the failure is logged")
    finally:
        os.chmod(data_dir, 0o755)
    phone.request("_plasmallm/close_tab", {"tabId": fresh_tab["tabId"]})
    phone.close()


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-agents-")
    alpha, beta = os.path.join(stage, "alpha"), os.path.join(stage, "beta")
    for folder in (alpha, beta, os.path.join(stage, "claude", "sessions"), os.path.join(stage, "config", "plasmallm")):
        os.makedirs(folder)
    with open(os.path.join(stage, "registry.json"), "w") as f:
        json.dump(REGISTRY, f)
    with open(os.path.join(stage, "config", "plasmallm", "agents.json"), "w") as f:
        json.dump(LOCAL, f)
    with open(os.path.join(stage, "config", "plasmallm", "keys.json"), "w") as f:  # Settings → Keys
        json.dump({"keys": [{"agent": "mock-codex", "name": "MOCK_KEY", "value": "codex-only"},
                            {"agent": "all", "name": "MOCK_SHARED", "value": "everyone"},
                            {"agent": "all", "name": "MOCK_KEY", "value": "shared"}]}, f)
    with open(os.path.join(stage, "preview.conf"), "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\n")
    print(f"Working in {stage}")
    failed = None
    app, log = start_app(stage, "first.log", cwd=alpha)
    try:
        saved_chat, agy_chat = first_run(stage, alpha, beta, log)
        time.sleep(1)  # the window saves its tabs
    except Exception as e:
        failed = e
    finally:
        stop_app(app)
    if not failed:
        errors = qml_errors(log)
        check(not errors, "no QML errors", errors[:5])
        print("After a restart")
        app, log = start_app(stage, "second.log")
        try:
            second_run(stage, beta, saved_chat, agy_chat, log)
        except Exception as e:
            failed = e
        finally:
            stop_app(app)
    if failed:
        print(f"FAILED after {pt.passed} checks: {failed}")
        print(f"The window's output: {log}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The tab bar: {os.path.join(SHOTS, 'agent-tabs.png')}")


if __name__ == "__main__":
    main()
