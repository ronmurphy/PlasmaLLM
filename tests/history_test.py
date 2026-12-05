#!/usr/bin/env python3
"""Headless test of a chat's history for devices (companion protocol 22,
TASKLIST item 34): a device asks with session/load for its last N messages
(`_meta.plasmallm.history`) and gets whole turns, the latest state from
before the cut, and a cursor for earlier pages (`_plasmallm/history`), each
marked `earlier`; "all" gets everything with a total up front; a device that
doesn't say gets everything, as before. A page stops at about 4 MB. And the
pacing: a device's messages wait while the socket has much on its way, so a
pong comes back early during a 40 MB chat instead of after it.

    python3 tests/history_test.py            (after building)

The window runs offscreen with the mock agent, whose saved chats are made up
here; a phone (as in phone_test.py) opens them. HISTORY_TEST_PORT picks the
port (default 18776).
"""

import json
import os
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, Phone, RpcError, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("HISTORY_TEST_PORT", "18776"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"
TURNS = 60


def init_params():
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "history-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": 22}}}


def update(type_, **fields):
    return {"sessionUpdate": type_, **fields}


def text(t):
    return {"type": "text", "text": t}


def long_chat():
    """60 turns: a question, a tool call, an answer; the state changes on the way."""
    updates = [update("available_commands_update", availableCommands=[{"name": "old", "description": "old"}]),
               update("current_mode_update", currentModeId="default"),
               update("plan", entries=[{"content": "Old step", "priority": "high", "status": "pending"}])]
    for n in range(TURNS):
        updates.append(update("user_message_chunk", content=text(f"question {n}"), messageId=f"u{n}"))
        if n == 10:  # a message of two parts counts once
            updates.append(update("user_message_chunk", content={"type": "image", "mimeType": "image/png", "data": "iVBORw0KGgo="},
                                  messageId=f"u{n}"))
        updates.append(update("tool_call", toolCallId=f"t{n}", title=f"Read file {n}", kind="read", status="in_progress"))
        updates.append(update("tool_call_update", toolCallId=f"t{n}", status="completed"))
        updates.append(update("agent_message_chunk", content=text(f"answer {n}"), messageId=f"a{n}"))
        if n == 5:
            updates.append(update("session_info_update", title="Long chat"))
            updates.append(update("current_mode_update", currentModeId="acceptEdits"))
        if n == 30:
            updates.append(update("usage_update", used=12345, size=200000))
            updates.append(update("available_commands_update", availableCommands=[{"name": "new", "description": "new"}]))
        if n == 40:
            updates.append(update("plan", entries=[{"content": "Current step", "priority": "high", "status": "in_progress"}]))
    return updates


def big_chat(turns, answer_bytes):
    updates = []
    for n in range(turns):
        updates.append(update("user_message_chunk", content=text(f"big question {n}"), messageId=f"bu{n}"))
        # Lines of words, as a long reply has (one 300 KB word takes Qt's text layout minutes).
        line = "lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt\n"
        updates.append(update("agent_message_chunk", content=text(f"big answer {n}\n" + line * (answer_bytes // len(line))),
                              messageId=f"ba{n}"))
    return updates


def start_app(stage, cwd):
    config = os.path.join(stage, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents=false\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               MOCK_REPLAY_DELAY="0", CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(stage, "window.log")
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", MOCK, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def open_chat(phone, sid, cwd, history=None, timeout=120):
    """session/load; returns (the updates before the answer, in order, and the answer)."""
    params = {"sessionId": sid, "cwd": cwd, "mcpServers": []}
    if history is not None:
        params["_meta"] = {"plasmallm": {"history": history}}
    drain(phone)
    rid = phone.send_request("session/load", params)
    return collect_until_answer(phone, rid, "session/load", timeout)


def drain(phone, quiet=0.7):
    """Reads what's still coming (the agent's commands after a load), until it's quiet."""
    phone.inbox.clear()
    try:
        while True:
            phone.wait(lambda m: True, quiet, "anything")
    except TimeoutError:
        pass
    phone.inbox.clear()


def collect_until_answer(phone, rid, method, timeout=60):
    updates = []
    while True:
        m = phone.wait(lambda m: True, timeout, f"answer to {method}")
        if m.get("id") == rid and "method" not in m:
            if "error" in m:
                raise RpcError(method, m["error"])
            return updates, m["result"]
        if m.get("method") == "session/update":
            updates.append(m["params"]["update"])


def kinds(updates):
    return [u["sessionUpdate"] for u in updates]


def user_texts(updates):
    return [u["content"]["text"] for u in updates if u["sessionUpdate"] == "user_message_chunk" and u["content"]["type"] == "text"]


def plasma(u):
    return (u.get("_meta") or {}).get("plasmallm") or {}


def pong_after(source, sid, cwd, wait_s=2.0):
    """Opens the chat whole on a fresh connection that reads nothing for a while, then pings:
    how many bytes of messages came before the pong, and how many in all."""
    phone = Phone(source, "slow phone")
    phone.request("initialize", init_params())
    phone.send_request("session/load", {"sessionId": sid, "cwd": cwd, "mcpServers": [],
                                        "_meta": {"plasmallm": {"history": "all"}}})
    time.sleep(wait_s)  # the app sends; nobody reads
    phone._send_frame(0x9, b"are you there")
    before, total, ponged = 0, 0, False
    phone.sock.settimeout(60)
    while True:
        b1, b2 = phone._recv_exact(2)
        length = b2 & 0x7F
        if length == 126:
            length = struct_unpack(">H", phone._recv_exact(2))
        elif length == 127:
            length = struct_unpack(">Q", phone._recv_exact(8))
        payload = phone._recv_exact(length)
        opcode = b1 & 0x0F
        if opcode == 0xA and payload == b"are you there":
            ponged = True
            before = total
        elif opcode in (0x1, 0x0):
            total += length
            if b"\"result\"" in payload[:200] and ponged:
                break
        if ponged and total > before + 64 * 1024 * 1024:
            break
    phone.close()
    return before, total


def struct_unpack(fmt, data):
    import struct
    return struct.unpack(fmt, data)[0]


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-history-")
    alpha = os.path.join(stage, "alpha")
    for folder in (alpha, os.path.join(stage, "claude", "sessions")):
        os.makedirs(folder)
    stamp = "2026-11-28T12:00:00.000Z"
    store = {"sessions": {
        "hist-long": {"cwd": alpha, "title": "Long chat", "updates": long_chat(), "updatedAt": stamp},
        "hist-big": {"cwd": alpha, "title": "Big chat", "updates": big_chat(4, 3 * 1024 * 1024), "updatedAt": stamp},
        "hist-huge": {"cwd": alpha, "title": "Huge chat", "updates": big_chat(100, 400 * 1024), "updatedAt": stamp},
    }}
    with open(os.path.join(stage, "store.json"), "w") as f:
        json.dump(store, f)
    print(f"Working in {stage}")
    app, log = start_app(stage, alpha)
    try:
        wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
        phone = Phone(OWN_PHONE, "phone")
        phone.request("initialize", init_params())

        print("A device that doesn't say: the whole history, as before")
        updates, result = open_chat(phone, "hist-long", alpha)
        texts = user_texts(updates)
        check(len(texts) == TURNS and texts[0] == "question 0" and texts[-1] == f"question {TURNS - 1}",
              "every message comes", (len(texts), texts[:2], texts[-1:]))
        check("history" not in ((result.get("_meta") or {}).get("plasmallm") or {}), "and the answer says nothing of pages",
              result.get("_meta"))

        print("The last 10 messages")
        updates, result = open_chat(phone, "hist-long", alpha, history=10)
        history = result["_meta"]["plasmallm"]["history"]
        texts = user_texts(updates)
        check(texts == [f"question {n}" for n in range(55, 60)], "whole turns: the last five questions and their answers", texts)
        first_message = next(i for i, u in enumerate(updates) if u["sessionUpdate"] in ("user_message_chunk", "agent_message_chunk"))
        state = updates[:first_message]
        check(updates[first_message]["sessionUpdate"] == "user_message_chunk",
              "the page starts at a user's message, so no tool update loses its tool call", kinds(updates)[:first_message + 2])
        by_kind = {u["sessionUpdate"]: u for u in state}
        check(set(by_kind) == {"available_commands_update", "current_mode_update", "session_info_update", "usage_update", "plan"}
              and len(state) == 5, "before it, the latest state from before the cut, once each",
              [(u["sessionUpdate"], json.dumps(u)[:120]) for u in state])
        check(by_kind["session_info_update"]["title"] == "Long chat" and by_kind["current_mode_update"]["currentModeId"] == "acceptEdits"
              and [c["name"] for c in by_kind["available_commands_update"]["availableCommands"]] == ["all", "msg", "new"]
              and by_kind["plan"]["entries"][0]["content"] == "Current step" and by_kind["usage_update"]["used"] == 12345,
              "the title, mode, commands (Plasma LLM's /all and /msg first), plan and context bar as they were last", state)
        check(history.get("earlier") == 110 and history.get("before"),
              "the answer says how many messages came earlier (a two-part message counts once) and where", history)

        print("Earlier pages")
        rid = phone.send_request("_plasmallm/history", {"sessionId": "hist-long", "before": history["before"]})
        page, answer = collect_until_answer(phone, rid, "_plasmallm/history")
        check(user_texts(page) == [f"question {n}" for n in range(50, 55)] and all(plasma(u).get("earlier") is True for u in page),
              "the page before, whole turns, each marked earlier, then the answer", (user_texts(page), [plasma(u) for u in page[:2]]))
        check(answer.get("earlier") == 100 and answer.get("before"), "which says what's left", answer)
        seen, cursor, pages = len(user_texts(page)), answer["before"], 1
        while cursor:
            rid = phone.send_request("_plasmallm/history", {"sessionId": "hist-long", "before": cursor})
            page, answer = collect_until_answer(phone, rid, "_plasmallm/history")
            seen += len(user_texts(page))
            pages += 1
            check(page and page[0]["sessionUpdate"] in ("user_message_chunk", "available_commands_update"),
                  f"page {pages} starts at a turn (or the chat's start)", kinds(page)[:3]) if pages in (2, 11) else None
            cursor = answer.get("before")
        check(seen == 55 and answer.get("earlier") == 0 and "before" not in answer,
              "page by page down to the first message, nothing left", (seen, pages, answer))
        for bad in ({"sessionId": "hist-long", "before": "nonsense"}, {"sessionId": "hist-long", "before": "99:5"},
                    {"sessionId": "other", "before": history["before"]}):
            try:
                phone.request("_plasmallm/history", bad)
                check(False, "a bad cursor or another chat is refused", bad)
            except RpcError as e:
                check(e.plasma.get("reason") == "not_found", f"not_found for {bad['sessionId']} / {bad['before']}", e.plasma)

        print("The entire conversation")
        updates, result = open_chat(phone, "hist-long", alpha, history="all")
        history = result["_meta"]["plasmallm"]["history"]
        check(len(user_texts(updates)) == TURNS and plasma(updates[0]).get("history", {}).get("total") == 120,
              "everything, with the total up front on the first update", plasma(updates[0]))
        check(history == {"earlier": 0, "total": 120}, "and in the answer", history)

        print("A page stops at about 4 MB")
        updates, result = open_chat(phone, "hist-big", alpha, history=10)
        history = result["_meta"]["plasmallm"]["history"]
        check(user_texts(updates) == ["big question 3"] and history.get("earlier") == 6,
              "with 3 MB answers, the last turn only (but always one)", (user_texts(updates), history))
        phone.close()

        print("Pacing")
        before, total = pong_after(OWN_PHONE, "hist-huge", alpha)
        check(total > 30 * 1024 * 1024 and before < total / 4,
              "a 40 MB chat: the pong comes early, not behind the history", f"{before // 1024} KB of {total // 1024} KB before it")
    finally:
        app.terminate()
        try:
            app.wait(15)
        except subprocess.TimeoutExpired:
            app.kill()
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, TimeoutError, ConnectionError, RpcError, socket.timeout) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
