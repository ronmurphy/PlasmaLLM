#!/usr/bin/env python3
"""Headless test of phone access (src/phonehost.*), without a phone or Tailscale.

It starts the preview window offscreen with the mock agent, phone access on,
and tests/fake_tailscale.py standing in for `tailscale`. Then small "phones"
(a stdlib WebSocket client, speaking ACP like DroidACP) connect from loopback
addresses the fake Tailscale knows as your devices or someone else's.

    python3 tests/phone_test.py            (after building)

PHONE_TEST_PORT picks the port (default 18766, so it doesn't meet a running
Plasma LLM on 8766). The window's output is kept in the temporary folder it
prints; that folder is removed when everything passed.
"""

import base64
import hashlib
import json
import re
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREVIEW = os.path.join(ROOT, "build", "bin", "plasmallm-preview")
PORT = int(os.environ.get("PHONE_TEST_PORT", "18766"))
# A 1×1 PNG, as the mock agent's "rawimage" sends it.
TINY_PNG = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="
OWN_PHONE, OWN_TABLET, STRANGER, TAGGED, UNKNOWN = "127.0.0.2", "127.0.0.5", "127.0.0.3", "127.0.0.4", "127.0.0.6"
UNANSWERED = "127.0.0.7"  # Tailscale can't say whose it is just now

passed = 0


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


class RpcError(Exception):
    def __init__(self, method, error):
        super().__init__(f"{method}: {error.get('message')} ({error.get('code')})")
        self.code = error.get("code")
        self.message = error.get("message", "")
        self.plasma = (error.get("data") or {}).get("plasmallm") or {}  # reason, sessionId


class Phone:
    """A WebSocket ACP client, like DroidACP's bridge connection."""

    def __init__(self, source, name):
        self.name = name
        self.sock = socket.create_connection(("127.0.0.1", PORT), timeout=15, source_address=(source, 0))
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall((f"GET / HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                           f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            data = self.sock.recv(1)  # a byte at a time, to leave the first frame alone
            if not data:
                raise ConnectionError(f"{name}: closed during the handshake: {head.decode(errors='replace')}")
            head += data
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise ConnectionError(f"{name}: {head.decode(errors='replace')}")
        self.buf = b""
        self.next_id = 0
        self.inbox = []  # messages read but not asked for yet

    def close(self):
        try:
            self._send_frame(0x8, struct.pack(">H", 1000))
        except OSError:
            pass
        self.sock.close()

    def _recv_exact(self, n):
        while len(self.buf) < n:
            data = self.sock.recv(65536)
            if not data:
                raise ConnectionError(f"{self.name}: connection closed")
            self.buf += data
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def _send_frame(self, opcode, payload):
        header = bytes([0x80 | opcode])
        n = len(payload)
        if n < 126:
            header += bytes([0x80 | n])
        elif n < 65536:
            header += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            header += bytes([0x80 | 127]) + struct.pack(">Q", n)
        mask = os.urandom(4)
        self.sock.sendall(header + mask + bytes(c ^ mask[i % 4] for i, c in enumerate(payload)))

    def _read_message(self, timeout):
        self.sock.settimeout(timeout)
        message = b""
        while True:
            b1, b2 = self._recv_exact(2)
            length = b2 & 0x7F
            if length == 126:
                length = struct.unpack(">H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack(">Q", self._recv_exact(8))[0]
            payload = self._recv_exact(length)
            opcode = b1 & 0x0F
            if opcode == 0x8:
                raise ConnectionError(f"{self.name}: closed by Plasma LLM: {payload[2:].decode(errors='replace')}")
            if opcode == 0x9:
                self._send_frame(0xA, payload)
                continue
            if opcode == 0xA:
                continue
            message += payload
            if b1 & 0x80:
                return json.loads(message)

    def send(self, obj):
        self._send_frame(0x1, json.dumps(obj).encode())

    def wait(self, predicate, timeout=30, what="message"):
        """The first message (read earlier or now) that matches; the others are kept."""
        for i, m in enumerate(self.inbox):
            if predicate(m):
                return self.inbox.pop(i)
        end = time.time() + timeout
        while True:
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(f"{self.name}: no {what} within {timeout} s")
            try:
                m = self._read_message(left)
            except socket.timeout:
                raise TimeoutError(f"{self.name}: no {what} within {timeout} s") from None
            if predicate(m):
                return m
            self.inbox.append(m)

    def send_request(self, method, params):
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": self.next_id, "method": method, "params": params})
        return self.next_id

    def answer(self, request_id, method, timeout=60):
        m = self.wait(lambda m: m.get("id") == request_id and "method" not in m, timeout, f"answer to {method}")
        if "error" in m:
            raise RpcError(method, m["error"])
        return m["result"]

    def request(self, method, params, timeout=60):
        return self.answer(self.send_request(method, params), method, timeout)

    def initialize(self, companion=False):
        params = {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "phone-test", "version": "1"}}
        if companion:  # as DroidACP does with a PlasmaLLM profile
            params["_meta"] = {"plasmallm": {"protocol": 1}}
        return self.request("initialize", params)

    def updates(self, kind=None):
        """The session/updates read so far (and not taken by wait())."""
        out = [m["params"] for m in self.inbox if m.get("method") == "session/update"]
        return [u for u in out if kind is None or u["update"].get("sessionUpdate") == kind]

    def texts(self, kind):
        return "".join(u["update"]["content"].get("text", "") for u in self.updates(kind))


def http_get(source, path):
    s = socket.create_connection(("127.0.0.1", PORT), timeout=15, source_address=(source, 0))
    s.sendall(f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n".encode())
    data = b""
    while True:
        part = s.recv(65536)
        if not part:
            break
        data += part
    s.close()
    head, _, body = data.partition(b"\r\n\r\n")
    return int(head.split()[1]), json.loads(body or b"{}")


def wait_for_log(path, text, timeout=60):
    end = time.time() + timeout
    while time.time() < end:
        with open(path, errors="replace") as f:
            if text in f.read():
                return
        time.sleep(0.1)
    raise TimeoutError(f"the window's output never said {text!r}")


def expect_error(what, call, contains=None, reason=None):
    try:
        call()
    except (RpcError, ConnectionError) as e:
        check((contains is None or contains in str(e)) and (reason is None or getattr(e, "plasma", {}).get("reason") == reason),
              what, (str(e), getattr(e, "plasma", None)))
        return e
    raise AssertionError(f"{what}: no error")


def first_index(messages, predicate):
    return next((i for i, m in enumerate(messages) if predicate(m)), None)


def proc_start(pid):
    """Field 22 of /proc/<pid>/stat, as Claude Code's procStart."""
    with open(f"/proc/{pid}/stat") as f:
        return f.read().rsplit(")", 1)[1].split()[19]


def other_claude(sessions, process, chat, status="idle", proc_start_value=None, tmux="claude:@1.%6"):
    """A fake ~/.claude/sessions entry: `process` stands in for another Claude
    running `chat` in tmux window 3 (tmux's id @1, see tests/fake_tmux.py),
    reachable from the Claude app."""
    path = os.path.join(sessions, f"{process.pid}.json")
    with open(path, "w") as f:
        json.dump({"pid": process.pid, "procStart": proc_start_value or proc_start(process.pid), "sessionId": chat,
                   "cwd": "/somewhere", "name": "terminal Claude", "status": status, "tmux": tmux,
                   "kind": "interactive", "entrypoint": "cli", "bridgeSessionId": "session_test"}, f)
    return path


def run(work, project, other, log):
    print("Who may connect")
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    check(True, "listens on the Tailscale address, named after this computer")
    for source, who in [(STRANGER, "another account's device"), (TAGGED, "a tagged device"), (UNKNOWN, "a device Tailscale doesn't know")]:
        status, body = http_get(source, "/")
        check(status == 403, f"{who} is refused", (status, body))
    # After the window was busy, or with tailscaled slow: not a stranger, just
    # not checked, so the device is told to try again instead of refused.
    status, body = http_get(UNANSWERED, "/")
    check(status == 503 and "Try again" in body.get("error", ""),
          "a device Tailscale couldn't answer for is asked to try again, not refused", (status, body))
    expect_error("another account can't open a WebSocket", lambda: Phone(STRANGER, "stranger"), "403")
    status, body = http_get(OWN_PHONE, "/")
    check(status == 200 and body.get("name") == "Plasma LLM", "your phone is let in", body)

    print("Folders (like acp-bridge.js)")
    status, body = http_get(OWN_PHONE, "/droidacp/folders?path=" + urllib.parse.quote(project))
    check(status == 200 and body["folders"] == ["docs", "src"], "folder names, hidden ones left out", body)
    check(body["path"] == project and body["parent"] == work and body["cwd"] == project and body["separator"] == "/",
          "path, parent, cwd", body)
    status, body = http_get(OWN_PHONE, "/droidacp/folders")
    check(status == 200 and body["path"] == os.path.expanduser("~"), "no path: the home folder", body.get("path"))
    status, body = http_get(OWN_PHONE, "/droidacp/folders?path=" + urllib.parse.quote(project + "/nope"))
    check(status == 404 and "No such folder" in body["error"], "a missing folder is a 404", body)

    print("Joining the chat open on the computer")
    a = Phone(OWN_PHONE, "phone A")
    init = a.initialize()
    meta = init["_meta"]["plasmallm"]
    check(init["agentInfo"]["name"] == "mock-agent" and init["authMethods"] == [], "the agent's initialize, no sign-in", init)
    check(meta["cwd"] == project and meta["version"] and meta["protocol"] == 36,
          "_meta.plasmallm says the folder, app version and protocol version", meta)
    sid = a.request("session/new", {"cwd": project, "mcpServers": []})["sessionId"]
    state = a.wait(lambda m: m.get("method") == "_plasmallm/state", what="state")["params"]
    check(state["sessionId"] == sid and state["cwd"] == project and state["busy"] is False,
          "the first new chat is the chat open on the computer", (sid, state))
    tab = dict(state.get("tabs", [{}])[0])
    check(len(state.get("tabs", [])) == 1 and {k: tab.get(k) for k in ("sessionId", "cwd", "title", "busy", "front")}
          == {"sessionId": sid, "cwd": project, "title": state["title"], "busy": False, "front": True},
          "its tabs list that one chat, in front (protocol 8)", state.get("tabs"))
    check(tab.get("agent") == {"name": "mock-agent", "title": "Mock Agent"} and tab.get("model") == "Opus"
          and tab.get("activity") == "idle" and tab.get("detail") == "",
          "with its agent, model and activity, idle (protocol 9)", tab)
    b = Phone(OWN_TABLET, "tablet B")
    b.initialize()
    check(b.request("session/new", {"cwd": "", "mcpServers": []})["sessionId"] == sid,
          "a second device joins the same chat (an empty folder means the computer's)")
    wait_for_log(log, 'phones: ["pixel","tablet"]')
    check(True, "the window lists both devices")

    print("A prompt from the phone")
    prompt_id = a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "hello from the phone"}]})
    asked_a = a.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    asked_b = b.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    check(asked_a["params"]["toolCall"]["toolCallId"] == asked_b["params"]["toolCall"]["toolCallId"],
          "both devices are asked for permission")
    a.send({"jsonrpc": "2.0", "id": asked_a["id"], "result": {"outcome": {"outcome": "selected", "optionId": "allow"}}})
    resolved = b.wait(lambda m: m.get("method") == "_plasmallm/permission_resolved", what="permission_resolved")["params"]
    check(resolved["toolCallId"] == asked_b["params"]["toolCall"]["toolCallId"], "the other device hears it was answered")
    check(a.answer(prompt_id, "session/prompt")["stopReason"] == "end_turn", "the prompt is answered when the turn ends")
    is_ended = lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "ended"
    idle = first_index(a.inbox, lambda m: m.get("method") == "_plasmallm/state" and m["params"]["busy"] is False)
    early = first_index(a.inbox, is_ended)
    ended = a.wait(is_ended, what="turn ended")
    check(idle is not None and early is None and ended["params"]["stopReason"] == "end_turn",
          "the state says not busy before the answer, and the turn ends after it", (idle, early))
    check("Turn 1." in a.texts("agent_message_chunk") and a.updates("tool_call"), "the phone got the reply and tool calls live")
    check(a.texts("user_message_chunk") == "", "the phone isn't sent its own prompt back")
    b.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "ended", what="turn ended")
    check("hello from the phone" in b.texts("user_message_chunk") and "Turn 1." in b.texts("agent_message_chunk"),
          "the other device sees the prompt and the reply")
    started = first_index(b.inbox, lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "started")
    first_chunk = first_index(b.inbox, lambda m: m.get("method") == "session/update"
                              and m["params"]["update"].get("sessionUpdate") == "user_message_chunk")
    check(started is not None and started < first_chunk, "the other device hears the turn start, before the prompt", (started, first_chunk))
    check(b.inbox[started]["params"].get("by") == "user", "a prompt from a device was started by the user", b.inbox[started]["params"])
    busy = first_index(b.inbox, lambda m: m.get("method") == "_plasmallm/state" and m["params"]["busy"] is True)
    check(busy is not None and busy < started, "after the state says busy", (busy, started))
    prompt_ids = {u["update"].get("messageId") for u in b.updates("user_message_chunk")}
    check(len(prompt_ids) == 1 and None not in prompt_ids, "the prompt it sees carries a messageId", prompt_ids)
    wait_for_log(log, "hello from the phone")
    check(True, "the window shows the phone's prompt")

    print("Joining later")
    c = Phone(OWN_PHONE, "phone C")
    c.initialize()
    check(c.request("session/new", {"cwd": project, "mcpServers": []})["sessionId"] == sid, "a late joiner gets the open chat")
    check("hello from the phone" in c.texts("user_message_chunk") and "Turn 1." in c.texts("agent_message_chunk"),
          "with its history so far", c.texts("user_message_chunk"))
    check(len(c.updates("agent_message_chunk")) < len(a.updates("agent_message_chunk")),
          "streamed text comes merged", (len(c.updates("agent_message_chunk")), len(a.updates("agent_message_chunk"))))
    check({u["update"].get("messageId") for u in c.updates("user_message_chunk")} == prompt_ids,
          "the prompt in the history has the same messageId")
    c.close()

    print("The agent designs its pixel person (protocols 10 and 11)")
    check("person" not in tab, "no person in its tab until the agent has chosen", tab)
    b.inbox.clear()
    look = {"skin": "dark", "hair": "bun", "haircolor": "platinum", "accessories": ["crown"], "letter": "7"}
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "tool pixel_person " + json.dumps(look)}]}),
             "session/prompt")
    chosen = b.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["tabs"][0].get("person"), what="a state with a person")
    check(chosen["params"]["tabs"][0]["person"] == look, "every device hears the look it chose, in its tab, with no shirt for its agent's colour",
          chosen["params"]["tabs"][0])
    # As if it had chosen before shirts could be (protocol 10): it may add one.
    people = os.path.join(work, "config", "plasmallm", "people.json")
    entries = json.load(open(people))
    del entries["people"][0]["person"]["shirt"]
    with open(people, "w") as f:
        json.dump(entries, f)
    b.inbox.clear()
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": 'tool pixel_person {"shirt": "teal"}'}]}),
             "session/prompt")
    chosen = b.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["tabs"][0].get("person", {}).get("shirt"),
                    what="a state with a shirt")
    check(chosen["params"]["tabs"][0]["person"] == dict(look, shirt="teal"), "and the shirt it adds later (protocol 11)",
          chosen["params"]["tabs"][0])
    # Designing counts as the day's clothes: as if that was yesterday.
    entries = json.load(open(people))
    for key in ("chosen", "shirtChosen"):
        entries["people"][0][key] = "2026-01-01T09:00:00"
    with open(people, "w") as f:
        json.dump(entries, f)
    b.inbox.clear()
    clothes = {"accessories": ["santahat"], "bottom": "skirt", "bottomcolor": "denim"}
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "tool get_dressed " + json.dumps(clothes)}]}),
             "session/prompt")
    chosen = b.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["tabs"][0].get("person", {}).get("bottom"),
                    what="a state with a bottom")
    check(chosen["params"]["tabs"][0]["person"] == dict(look, shirt="teal", **clothes),
          "and today's clothes, with what's below the shirt and its colour (protocol 20)", chosen["params"]["tabs"][0])

    print("A tool's picture only in rawOutput, as Codex sends one (protocol 16)")
    b.inbox.clear()
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "rawimage"}]}), "session/prompt")
    def pictures(updates):
        done = [u["update"] for u in updates if u["update"].get("status") == "completed" and u["update"].get("rawOutput")]
        return [[c["content"]["type"] for c in u.get("content", [])] for u in done[-2:]]
    # The second tool's result, read but kept (an earlier turn's "Done." may still be on its way).
    second = b.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("sessionUpdate") == "tool_call_update"
                    and m["params"]["update"].get("rawOutput", {}).get("result", {}).get("content", [{}])[0].get("type") == "image",
                    what="the second tool's result")
    b.inbox.append(second)
    live = pictures(b.updates("tool_call_update"))
    check(live == [["text", "image"], ["text", "image"]],
          "each picture is in its tool's content too, from JSON text or as is, after the text the tool had", live)
    first = [u["update"] for u in b.updates("tool_call_update") if u["update"].get("rawOutput")][-2]
    check(first["content"][0]["content"]["text"] == "Taking a screenshot."
          and first["content"][1]["content"] == {"type": "image", "data": TINY_PNG, "mimeType": "image/png"} and "rawOutput" in first,
          "the picture itself, and rawOutput as it was", first["content"])
    c2 = Phone(OWN_PHONE, "phone C2")
    c2.initialize()
    c2.inbox.clear()
    c2.request("session/load", {"sessionId": sid, "cwd": project, "mcpServers": []})
    check(pictures(c2.updates("tool_call_update")) == [["text", "image"], ["text", "image"]], "and in the chat's history",
          pictures(c2.updates("tool_call_update")))
    c2.close()

    print("A picture in the user's message from a phone")
    picture = {"type": "image", "data": TINY_PNG, "mimeType": "image/png"}
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "say Got it."}, picture]}),
             "session/prompt")
    name = hashlib.sha1(base64.b64decode(TINY_PNG)).hexdigest() + ".png"
    end = time.time() + 10
    while True:  # the turn's end writes the window's transcript to the log
        with open(log, errors="replace") as f:
            shown = f.read()
        shown = shown[shown.rfind("transcript:"):]
        if "Got it." in shown.split("## You\n\nsay Got it.")[-1] or time.time() > end:
            break
        time.sleep(0.2)
    check(f"## You\n\nsay Got it.\n\nAttached: {name}" in shown and "![image]" not in shown,
          "the window's chat shows it as the message's attachment, not as Markdown it can't render", shown[-300:])

    print("Pictures only pointed to on the laptop (protocol 18)")
    b.inbox.clear()
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "linkimage"}]}), "session/prompt")
    image = {"type": "image", "data": TINY_PNG, "mimeType": "image/png"}
    def linked(phone):
        """Each linkimage tool's content types, as last sent, and the reply's image chunks."""
        tools = {}
        for u in phone.updates():
            u = u["update"]
            if u.get("sessionUpdate") in ("tool_call", "tool_call_update") and "content" in u:
                tools[u["toolCallId"]] = [c.get("content", {}).get("type", c.get("type")) for c in u["content"]]
        chunks = [u["update"] for u in phone.updates("agent_message_chunk")]
        turn = max((k.split("-")[0] for k in tools if k.endswith("-t3")), key=lambda k: int(k[4:]), default="")
        return {k.split("-")[-1]: v for k, v in tools.items() if k.startswith(turn + "-")}, chunks
    b.inbox.append(b.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("sessionUpdate") == "agent_message_chunk"
                          and m["params"]["update"]["content"].get("type") == "image", what="the reply's picture"))  # kept, for the checks
    b.request("_plasmallm/agents", {})  # reads what came before its answer
    tools, chunks = linked(b)
    check(tools.get("t1") == ["resource_link", "image"], "a tool's link to a picture comes with the picture", tools)
    check(tools.get("t2") == ["text", "image"], "SendUserFile's picture is in its result's content", tools)
    check(tools.get("t3") == ["resource_link"], "a link to a file that isn't a picture stays a link", tools)
    pictures = [c for c in chunks if c["content"].get("type") == "image"]
    texts = [i for i, c in enumerate(chunks) if c["content"].get("type") == "text" and "away.png" in c["content"].get("text", "")]
    check(len(pictures) == 2 and pictures[0]["content"] == image and texts and chunks.index(pictures[0]) > texts[0],
          "the pictures a reply names come after it; none from outside the folder or the web", [c["content"].get("mimeType") for c in pictures])
    if len(pictures) == 2:
        wide = base64.b64decode(pictures[1]["content"]["data"])
        size = struct.unpack(">II", wide[16:24]) if wide[:8] == b"\x89PNG\r\n\x1a\n" else None
        check(pictures[1]["content"]["mimeType"] == "image/png" and size == (2048, 68),
              "a big picture comes scaled down to 2048 pixels on its long side, still a PNG", (pictures[1]["content"]["mimeType"], size))
    c3 = Phone(OWN_PHONE, "phone C3")
    c3.initialize()
    c3.inbox.clear()
    c3.request("session/load", {"sessionId": sid, "cwd": project, "mcpServers": []})
    tools3, chunks3 = linked(c3)
    check(tools3.get("t1") == ["resource_link", "image"] and tools3.get("t2") == ["text", "image"]
          and sum(c["content"].get("type") == "image" for c in chunks3) == 2, "and all in the chat's history", (tools3, len(chunks3)))
    c3.close()

    print("Extra agent paths (Settings, and the agent's extra_paths)")
    def ask(text):  # a prompt from phone A, and what the agent said
        a.inbox.clear()
        a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]}), "session/prompt")
        return a.texts("agent_message_chunk")
    said = ask("tool extra_paths {}")
    check("- ~/nowhere-plasmallm-test (not there yet)" in said and "- ./made-later" in said,
          "the setting, one line split at \";\", as the agent sees it", said[-300:])
    said = ask('tool extra_paths {"add": "../away.png"}')
    check("Added ../away.png." in said and "- ../away.png" in said, "an agent adds a path, relative to the project folder", said[-300:])
    b.request("_plasmallm/agents", {})  # that reply names it too, so its picture follows: read it first
    b.inbox.clear()
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "linkimage"}]}), "session/prompt")
    b.request("_plasmallm/agents", {})  # reads what came before its answer
    named = [c for c in (u["update"] for u in b.updates("agent_message_chunk")) if c["content"].get("type") == "image"]
    check(len(named) == 3, "then the picture the reply names from there reaches the phones too",
          [(c.get("messageId"), c["content"].get("mimeType"), len(c["content"].get("data", ""))) for c in named])
    saved = ""
    for _ in range(50):
        saved = open(os.path.join(work, "preview.conf")).read()
        if "../away.png" in saved:
            break
        time.sleep(0.1)
    check("~/nowhere-plasmallm-test;./made-later;../away.png" in saved, "and the window saves it in its settings, one line",
          [line for line in saved.splitlines() if "extraAgentPaths" in line])
    said = ask('tool extra_paths {"remove": "../away.png"}')
    check("Took out ../away.png." in said and "- ../away.png" not in said, "an agent takes one out", said[-300:])

    print("A project's to-do list (protocol 17)")
    todo_path = os.path.join(project, "TASKLIST.md")
    with open(todo_path, "w") as f:
        f.write("# To do\n\n- [ ] Before any heading\n\n## Phone\n- [ ] Show the list\n  on the phone\n- [x] Agree on the shape\n\n"
                "```\n- [ ] not an item: in a fence\n```\n### Later\n* [ ] Tick from the phone\n")
    listed = b.request("_plasmallm/todo", {})
    check(listed["cwd"] == project and listed["path"] == todo_path and listed["exists"] is True
          and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d([+-]\d\d:\d\d|Z)", listed["modified"]),
          "no folder means the open chat's; with the file's path and ISO time", {k: listed.get(k) for k in ("cwd", "path", "modified")})
    check(listed["rows"] == [
        {"done": False, "text": "Before any heading", "section": None, "line": 3},
        {"heading": True, "level": 2, "text": "Phone"},
        {"done": False, "text": "Show the list\non the phone", "section": "Phone", "line": 6},
        {"done": True, "text": "Agree on the shape", "section": "Phone", "line": 8},
        {"heading": True, "level": 3, "text": "Later"},
        {"done": False, "text": "Tick from the phone", "section": "Later", "line": 14},
    ], "rows as the To do tab reads them: no # title, items with their section and first line, nothing in a fence", listed["rows"])
    check(listed["markdown"] == open(todo_path).read(), "and the file as it is")
    b.inbox.clear()
    with open(todo_path, "a") as f:
        f.write("- [ ] Added on the computer\n")
    changed = b.wait(lambda m: m.get("method") == "_plasmallm/todo_changed", timeout=10, what="todo_changed")
    check(changed["params"] == {"cwd": project}, "a device that read the list hears it changed", changed["params"])
    check(b.request("_plasmallm/todo", {"cwd": project})["rows"][-1]["text"] == "Added on the computer", "and reads it again")
    with open(os.path.join(project, "notes.txt"), "w") as f:
        f.write("another file")
    time.sleep(1.5)
    check(not any(m.get("method") == "_plasmallm/todo_changed" for m in b.inbox), "another file in the folder isn't a change")
    os.remove(os.path.join(project, "notes.txt"))
    missing = b.request("_plasmallm/todo", {"cwd": other})
    check(missing == {"cwd": other, "path": os.path.join(other, "TASKLIST.md"), "exists": False, "modified": None, "rows": [], "markdown": ""},
          "a folder without a list", missing)
    with open(os.path.join(other, "TASKLIST.md"), "w") as f:
        f.write("- [ ] New\n")
    created = b.wait(lambda m: m.get("method") == "_plasmallm/todo_changed" and m["params"]["cwd"] == other, timeout=10, what="todo_changed")
    check(created is not None, "and hears when one is made there")
    os.remove(os.path.join(other, "TASKLIST.md"))
    expect_error("a folder that isn't there", lambda: b.request("_plasmallm/todo", {"cwd": project + "/nope"}), reason="no_folder")
    with open(os.path.join(other, "TASKLIST.md"), "w") as f:
        f.write("- [ ] x\n" * 40000)
    expect_error("a list over 256 KB", lambda: b.request("_plasmallm/todo", {"cwd": other}), reason="too_big")
    os.remove(os.path.join(other, "TASKLIST.md"))

    print("Files from a device, and the journal (protocol 31)")
    saved = b.request("_plasmallm/put_file", {"path": "pics/shot.png", "data": TINY_PNG})
    shot = os.path.join(project, "pics", "shot.png")
    check(saved == {"path": shot, "bytes": len(base64.b64decode(TINY_PNG)), "replaced": False}
          and open(shot, "rb").read() == base64.b64decode(TINY_PNG),
          "a file saved in the chat's folder, its folder made, a relative path in the device's tab's folder", saved)
    expect_error("not over a file without overwrite", lambda: b.request("_plasmallm/put_file", {"path": shot, "data": "eA=="}),
                 reason="exists")
    again = b.request("_plasmallm/put_file", {"path": shot, "data": "eA==", "overwrite": True})
    check(again["replaced"] is True and open(shot, "rb").read() == b"x", "with overwrite, replaced", again)
    os.symlink(work, os.path.join(project, "away"))
    for what, path, reason in [("not out of the folder with ..", "../escape.txt", "outside_folder"),
                               ("not into a folder no chat is open in", os.path.join(work, "loose.txt"), "outside_folder"),
                               ("not through a link that leads out", "away/linked.txt", "outside_folder"),
                               ("not into a hidden folder", ".git/config", "hidden_path"),
                               ("not as a hidden file", "notes/.env", "hidden_path")]:
        expect_error(what, lambda: b.request("_plasmallm/put_file", {"path": path, "data": "eA=="}), reason=reason)
    os.remove(os.path.join(project, "away"))
    check(not os.path.exists(os.path.join(work, "escape.txt")) and not os.path.exists(os.path.join(work, "loose.txt"))
          and not os.path.exists(os.path.join(work, "linked.txt")) and not os.path.exists(os.path.join(project, "notes")),
          "and none of them wrote anything")
    expect_error("data that isn't base64", lambda: b.request("_plasmallm/put_file", {"path": "x.txt", "data": "!!"}),
                 reason="invalid_params")
    expect_error("no path", lambda: b.request("_plasmallm/put_file", {"data": "eA=="}), reason="invalid_params")
    shutil.rmtree(os.path.join(project, "pics"))

    print("Files to a device, and a folder's list (protocol 33)")
    logs = os.path.join(project, "logs")
    os.makedirs(os.path.join(logs, "old"))
    os.makedirs(os.path.join(project, ".hidden"))
    session = b"# Session 1\nLoot: a rope.\n"
    for path, data in [(os.path.join(logs, "session-1.md"), session), (os.path.join(logs, "old", "session-0.md"), b"# Session 0\n"),
                       (os.path.join(logs, ".secret"), b"x"), (os.path.join(project, ".hidden", "x.txt"), b"x"),
                       (os.path.join(work, "outside.txt"), b"x")]:
        with open(path, "wb") as f:
            f.write(data)
    os.symlink(work, os.path.join(logs, "away"))
    os.symlink(os.path.join(project, ".hidden", "x.txt"), os.path.join(logs, "sneaky.txt"))
    os.symlink(os.path.join(project, ".hidden"), os.path.join(logs, "sneaky"))
    os.symlink(os.path.join(logs, "session-1.md"), os.path.join(logs, "latest.md"))
    got = b.request("_plasmallm/get_file", {"path": "logs/session-1.md"})
    check(got["path"] == os.path.join(logs, "session-1.md") and base64.b64decode(got["data"]) == session
          and got["bytes"] == len(session) and got["offset"] == 0
          and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z", got["modified"]),
          "a device gets a file of the chat's folder, with its size and when it changed", {k: v for k, v in got.items() if k != "data"})
    part = b.request("_plasmallm/get_file", {"path": os.path.join(logs, "session-1.md"), "offset": 2, "length": 7})
    check(base64.b64decode(part["data"]) == session[2:9] and part["bytes"] == len(session) and part["offset"] == 2,
          "or a part of it, by offset and length", part)
    tail = b.request("_plasmallm/get_file", {"path": "logs/session-1.md", "offset": len(session) - 3, "length": 100})
    check(base64.b64decode(tail["data"]) == session[-3:], "a part past the end stops at the end", tail)
    linked = b.request("_plasmallm/get_file", {"path": "logs/latest.md"})
    check(base64.b64decode(linked["data"]) == session, "through a link that stays in the folder", linked["path"])
    for what, params, reason in [("not out of the folder with ..", {"path": "../outside.txt"}, "outside_folder"),
                                 ("not from a folder no chat is open in", {"path": os.path.join(work, "outside.txt")}, "outside_folder"),
                                 ("not through a link that leads out", {"path": "logs/away/outside.txt"}, "outside_folder"),
                                 ("not a hidden file", {"path": "logs/.secret"}, "hidden_path"),
                                 ("not through a link into a hidden folder", {"path": "logs/sneaky.txt"}, "hidden_path"),
                                 ("not a file that isn't there", {"path": "logs/none.md"}, "not_found"),
                                 ("not a folder", {"path": "logs"}, "invalid_params"),
                                 ("no path", {}, "invalid_params"),
                                 ("not a negative offset", {"path": "logs/session-1.md", "offset": -1}, "invalid_params"),
                                 ("not an offset past the end", {"path": "logs/session-1.md", "offset": 999}, "invalid_params"),
                                 ("not a length over 32 MB", {"path": "logs/session-1.md", "length": 32 * 1024 * 1024 + 1}, "invalid_params")]:
        expect_error(what, lambda: b.request("_plasmallm/get_file", params), reason=reason)
    expect_error("put_file isn't let through a link into a hidden folder either",
                 lambda: b.request("_plasmallm/put_file", {"path": "logs/sneaky/new.txt", "data": "eA=="}), reason="hidden_path")
    check(not os.path.exists(os.path.join(project, ".hidden", "new.txt")), "and wrote nothing there")
    with open(os.path.join(project, "big.bin"), "wb") as f:
        f.truncate(32 * 1024 * 1024 + 1)  # sparse: no 32 MB written
    expect_error("a file over 32 MB, whole", lambda: b.request("_plasmallm/get_file", {"path": "big.bin"}), reason="too_big")
    big = b.request("_plasmallm/get_file", {"path": "big.bin", "offset": 32 * 1024 * 1024 - 2, "length": 10})
    check(base64.b64decode(big["data"]) == b"\0\0\0" and big["bytes"] == 32 * 1024 * 1024 + 1, "but in parts, yes", big)
    os.remove(os.path.join(project, "big.bin"))

    listed = b.request("_plasmallm/list_files", {"path": "logs"})
    entries = {e["name"]: e for e in listed["entries"]}
    check(listed["path"] == logs and [e["name"] for e in listed["entries"]] == ["latest.md", "old", "session-1.md"]
          and listed["truncated"] is False,
          "list_files: a folder's files and folders, without hidden ones or links leading out or into one", listed)
    check(entries["session-1.md"] == {"name": "session-1.md", "type": "file", "bytes": len(session), "modified": got["modified"]}
          and entries["old"]["type"] == "folder" and "bytes" not in entries["old"],
          "each with its size and when it changed, as get_file says", entries)
    deep = b.request("_plasmallm/list_files", {"path": logs, "recursive": True})
    check([e["name"] for e in deep["entries"]] == ["latest.md", "old", "session-1.md", "old/session-0.md"],
          "recursive: the folders' files too, named from the folder asked for", deep)
    top = b.request("_plasmallm/list_files", {})
    check(top["path"] == project and "logs" in [e["name"] for e in top["entries"]]
          and not any(e["name"].startswith(".") for e in top["entries"]),
          "no path: the device's tab's folder", top)
    for what, params, reason in [("not a folder no chat is open in", {"path": work}, "outside_folder"),
                                 ("not a hidden folder", {"path": ".hidden"}, "hidden_path"),
                                 ("not a file", {"path": "logs/session-1.md"}, "invalid_params"),
                                 ("not a folder that isn't there", {"path": "nope"}, "not_found")]:
        expect_error("list_files: " + what, lambda: b.request("_plasmallm/list_files", params), reason=reason)
    shutil.rmtree(logs)
    shutil.rmtree(os.path.join(project, ".hidden"))
    os.remove(os.path.join(work, "outside.txt"))
    said = ask('tool journal_write {"text": "Where I am: testing the journal from a device."}')
    check("Written in" in said, "the agent writes in the journal", said[-200:])
    journal = b.request("_plasmallm/journal", {})
    check(journal["cwd"] == project and journal["project"] and journal["total"] >= 1
          and journal["entries"][0]["text"] == "Where I am: testing the journal from a device."
          and re.fullmatch(r"\d{4}-\d\d-\d\d", journal["entries"][0]["day"]) and journal["entries"][0]["chatId"] == sid,
          "a device reads the folder's journal, newest first, with its day, time and chat", journal)
    check(len(b.request("_plasmallm/journal", {"cwd": project, "limit": 1})["entries"]) == 1, "and only as many as it asks for")
    expect_error("the journal of a folder that isn't there", lambda: b.request("_plasmallm/journal", {"cwd": project + "/nope"}),
                 reason="no_folder")

    print("A companion (says so in initialize)")
    d = Phone(OWN_PHONE, "companion D")
    d_init = d.initialize(companion=True)
    meta = d_init["_meta"]["plasmallm"]
    check(meta["sessionId"] == sid and meta["busy"] is False, "initialize names the chat open on the computer", meta)
    check(meta.get("tabletTools") is False and "acp" not in d_init["agentCapabilities"].get("mcpCapabilities", {}),
          "the tablet setting is off, and protocol 1 gets no tablet capability", meta)
    d.request("session/load", {"sessionId": meta["sessionId"], "cwd": meta["cwd"]})
    check("hello from the phone" in d.texts("user_message_chunk") and "Turn 1." in d.texts("agent_message_chunk"),
          "it joins that chat with session/load, history and all")
    state = d.wait(lambda m: m.get("method") == "_plasmallm/state", what="state")["params"]
    check(state["sessionId"] == sid, "and the computer stays on it", state)
    d.close()

    print("The tablet tools, turned off")
    a.inbox.clear()
    a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "tablet apps {}"}]}),
             "session/prompt")
    check("no HTTP MCP server tablet" in a.texts("agent_message_chunk"), "the agent gets no tablet server",
          a.texts("agent_message_chunk"))
    b.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "ended", what="turn ended")

    print("A turn the app starts by itself")
    wake = a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": 'tool wake_me {"minutes": 0.05}'}]})
    a.answer(wake, "session/prompt")
    started = b.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "started"
                     and m["params"].get("by") == "app", what="the turn wake_me starts")["params"]
    check(started["sessionId"] == sid, "the turn wake_me starts says by: app", started)
    asked = a.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    a.send({"jsonrpc": "2.0", "id": asked["id"], "result": {"outcome": {"outcome": "selected", "optionId": "allow"}}})
    b.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "ended", what="turn ended")
    check(True, "and ends as any turn")

    print("Chats, modes and options")
    listed = a.request("session/list", {"cwd": project})
    check(sid in [s["sessionId"] for s in listed["sessions"]], "session/list goes to the agent")
    a.request("session/set_mode", {"sessionId": sid, "modeId": "plan"})
    b.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("currentModeId") == "plan",
           what="mode update")
    check(True, "a mode change shows on the other device")
    options = a.request("session/set_config_option", {"sessionId": sid, "configId": "model", "value": "sonnet"})
    check(any(o["id"] == "model" and o["currentValue"] == "sonnet" for o in options["configOptions"]), "set_config_option answers the options")

    print("Another chat (the computer follows)")
    b.inbox.clear()
    b_prompt = b.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "second turn"}]})
    b.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    a.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    e = expect_error("a second prompt from the same device is refused: busy",
                     lambda: b.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "and"}]}),
                     reason="busy")
    check(e.plasma.get("sessionId") == sid, "naming the chat", e.plasma)
    expect_error("a prompt from another device while a turn runs: busy",
                 lambda: a.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "and"}]}),
                 reason="busy")
    sid2 = a.request("session/new", {"cwd": project, "mcpServers": []})["sessionId"]
    check(sid2 != sid, "a later new chat is a new one")
    check(b.answer(b_prompt, "session/prompt")["stopReason"] == "cancelled",
          "a prompt still running on the chat that was left is answered (cancelled)")
    b.wait(lambda m: m.get("method") == "_plasmallm/permission_resolved", what="permission_resolved")
    check(True, "and its waiting permission request is dropped")
    ended = b.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "ended", what="turn ended")["params"]
    check(ended == {"sessionId": sid, "state": "ended", "stopReason": "cancelled"}, "the turn left behind ends (cancelled)", ended)
    b.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == sid2, what="state")
    check(True, "the other device hears the computer switched chats")
    e = expect_error("a prompt to the chat that was left is refused",
                     lambda: b.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "hi"}]}),
                     "another chat open", "not_open_chat")
    check(e.plasma.get("sessionId") == sid2, "naming the chat open now", e.plasma)
    a.inbox.clear()
    a.request("session/load", {"sessionId": sid, "cwd": project})
    check("hello from the phone" in a.texts("user_message_chunk"), "session/load of another chat replays it")
    b.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == sid, what="state")
    check(True, "the computer opened it too")
    a.inbox.clear()
    a.request("session/resume", {"sessionId": sid, "cwd": project})
    check(not a.updates("user_message_chunk") and not a.updates("agent_message_chunk"),
          "session/resume of the open chat: no replay", [u["update"]["sessionUpdate"] for u in a.updates()])
    e = expect_error("a chat the agent doesn't have is refused: not_found",
                     lambda: a.request("session/load", {"sessionId": "no-such-chat", "cwd": project}), reason="not_found")
    check(e.plasma.get("sessionId") == "no-such-chat", "naming the chat asked for", e.plasma)
    f = Phone(OWN_PHONE, "companion F")
    check(f.initialize(companion=True)["_meta"]["plasmallm"]["sessionId"] == sid, "and the computer stays on its chat")
    f.close()

    print("A chat open in another Claude")
    sessions = os.path.join(work, "claude", "sessions")
    # A saved chat besides sid, then back to sid.
    sid5 = a.request("session/new", {"cwd": project, "mcpServers": []})["sessionId"]
    a.answer(a.send_request("session/prompt", {"sessionId": sid5, "prompt": [{"type": "text", "text": 'progress {"title": "x"}'}]}),
             "session/prompt")
    a.request("session/load", {"sessionId": sid, "cwd": project})

    def load(chat, how=None):
        params = {"sessionId": chat, "cwd": project}
        if how:
            params["_meta"] = {"plasmallm": {"openElsewhere": how}}
        return lambda: a.request("session/load", params)

    def laptop_chat():
        g = Phone(OWN_PHONE, "companion G")
        chat = g.initialize(companion=True)["_meta"]["plasmallm"]["sessionId"]
        g.close()
        return chat

    sleeper = subprocess.Popen(["sleep", "600"])
    entry = other_claude(sessions, sleeper, sid5)
    e = expect_error("loading it is refused: open_elsewhere", load(sid5), reason="open_elsewhere")
    check(e.code == -32602 and e.plasma.get("sessionId") == sid and e.plasma.get("requested") == sid5,
          "naming the chat the computer stays on, and the one asked for", e.plasma)
    check(e.plasma.get("elsewhere") == {"name": "terminal Claude", "status": "idle", "tmuxWindow": "3", "remoteControl": True},
          "and where it's open", e.plasma.get("elsewhere"))
    check(laptop_chat() == sid, "the computer stays on its chat")
    other_claude(sessions, sleeper, sid5, tmux="claude:@4.%9")
    e = expect_error("in a tmux pane tmux doesn't know", load(sid5), reason="open_elsewhere")
    check("tmuxWindow" not in e.plasma.get("elsewhere", {}), "no window number is sent", e.plasma.get("elsewhere"))
    other_claude(sessions, sleeper, sid5, status="busy")
    e = expect_error("while it's busy, closing it is refused", load(sid5, "close"), reason="open_elsewhere")
    check(e.plasma["elsewhere"]["status"] == "busy" and sleeper.poll() is None, "and it keeps running", e.plasma)
    expect_error("and so is opening it anyway", load(sid5, "anyway"), reason="open_elsewhere")
    other_claude(sessions, sleeper, sid5)
    a.inbox.clear()
    a.request("session/load", {"sessionId": sid5, "cwd": project, "_meta": {"plasmallm": {"openElsewhere": "anyway"}}})
    check(laptop_chat() == sid5 and sleeper.poll() is None, "while it's idle, it can be opened anyway, leaving the other one running")
    a.request("session/load", {"sessionId": sid, "cwd": project})

    os.remove(entry)
    stubborn = subprocess.Popen([sys.executable, "-c", "import signal, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); "
                                 "print('ready', flush=True); time.sleep(600)"], stdout=subprocess.PIPE)
    stubborn.stdout.readline()
    entry = other_claude(sessions, stubborn, sid5)
    started = time.time()
    e = expect_error("a Claude that doesn't close: close_failed", load(sid5, "close"), reason="close_failed")
    check(e.code == -32603 and e.plasma.get("sessionId") == sid and e.plasma.get("requested") == sid5 and 9 < time.time() - started < 20,
          "after 10 s, naming the chat the computer stays on", (e.plasma, round(time.time() - started, 1)))
    check(laptop_chat() == sid, "which it does")
    stubborn.kill()
    stubborn.wait()
    os.remove(entry)

    entry = other_claude(sessions, sleeper, sid5)
    a.inbox.clear()
    a.request("session/load", {"sessionId": sid5, "cwd": project, "_meta": {"plasmallm": {"openElsewhere": "close"}}})
    check(sleeper.wait(5) == -15, "closing it ends the other Claude (SIGTERM)", sleeper.returncode)
    check(laptop_chat() == sid5 and "x" in json.dumps(a.updates()), "then opens the chat here, with its history")
    a.request("session/load", {"sessionId": sid, "cwd": project})
    os.remove(entry)

    me = subprocess.Popen(["sleep", "600"])
    entry = other_claude(sessions, me, sid5, proc_start_value="1")
    a.request("session/load", {"sessionId": sid5, "cwd": project})
    check(laptop_chat() == sid5, "an entry whose process start doesn't match (a reused pid) doesn't count")
    a.request("session/load", {"sessionId": sid, "cwd": project})
    me.kill()
    me.wait()
    os.remove(entry)

    print("The agent's devices tool, and wake_me on a device")
    a.inbox = [m for m in a.inbox if not is_ended(m)]

    def turn(text):  # a prompt from phone A, until its turn has ended
        a.answer(a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]}), "session/prompt")
        a.wait(is_ended, what="turn ended")
        # And a turn of the app's after it: the chat is past 80% here, so a
        # turn that took the warning and wrote no journal entry gets a reminder.
        try:
            a.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "started" and m["params"].get("by") == "app",
                   1.5, "the app's turn")
        except TimeoutError:
            return
        a.wait(is_ended, what="the app's turn ended")
    turn("tool devices {}")
    said = a.texts("agent_message_chunk")
    check(f"Phone access: Listening on laptop:{PORT} (Tailscale, your devices only); companion protocol 36." in said
          and "- pixel: phone-test 1, a plain ACP client, connected at" in said and "- tablet: phone-test 1" in said
          and "shows the chat in front here" in said,
          "the agent's devices tool lists the devices with their app, protocol and chat", said[-700:])
    turn('tool wake_me {"device": "leaves"}')
    check("when a device leaves" in a.texts("agent_message_chunk"), "wake_me can wait for a device to leave")
    g = Phone(OWN_TABLET, "tablet G")
    g.initialize()
    g.close()
    a.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("sessionUpdate") == "user_message_chunk"
           and "woke you" in m["params"]["update"]["content"].get("text", "") and "tablet left" in m["params"]["update"]["content"]["text"],
           what="the wake")
    check(True, "a device leaving wakes the agent")
    asked = a.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    a.send({"jsonrpc": "2.0", "id": asked["id"], "result": {"outcome": {"outcome": "selected", "optionId": "allow"}}})
    a.wait(is_ended, what="turn ended")
    turn("tool devices {}")
    last = a.texts("agent_message_chunk").rsplit("`devices` said:", 1)[-1]
    check("Latest to leave:" in last and re.search(r"- tablet at .*: it closed the connection", last),
          "and devices says who left, and why", last[-400:])

    print("A message while the agent works (protocol 23)")
    h = Phone(OWN_TABLET, "tablet H")
    h.initialize()
    h.request("session/load", {"sessionId": sid, "cwd": project})
    a.inbox.clear()
    h.inbox.clear()
    early = a.request("_session/steering", {"sessionId": sid, "prompt": [{"type": "text", "text": "too early"}]})
    check(early == {"outcome": "promptRequired", "reason": "noRunningTurn"}, "out of a turn, it's for session/prompt", early)
    busy = a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "busy 30"}]})
    h.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"]["state"] == "started", what="turn started")
    h.wait(lambda m: m.get("method") == "session/update" and "Working for 30 seconds." in m["params"]["update"].get("content", {}).get("text", ""),
           what="the turn's first words")
    outcome = h.request("_session/steering", {"sessionId": sid, "prompt": [{"type": "text", "text": "Also check the docs"}]})
    check(outcome == {"outcome": "injected"}, "during a turn, another device's message goes into it", outcome)
    seen = a.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("sessionUpdate") == "user_message_chunk",
                  what="the message")["params"]["update"]
    check(seen["content"].get("text") == "Also check the docs" and seen.get("_meta", {}).get("plasmallm", {}).get("steered") is True
          and seen.get("messageId", "").startswith("plasmallm-"),
          "the other devices get it, marked as sent while it worked", seen)
    a.wait(lambda m: m.get("method") == "session/update" and "Steered: Also check the docs" in m["params"]["update"].get("content", {}).get("text", ""),
           what="the agent reading it")
    check("Also check the docs" not in h.texts("user_message_chunk"), "the device that sent it isn't sent it back")
    a.request("session/cancel", {"sessionId": sid})
    check(a.answer(busy, "session/prompt")["stopReason"] == "cancelled", "the turn goes on until stopped")
    a.wait(is_ended, what="turn ended")
    h.inbox.clear()
    h.request("session/load", {"sessionId": sid, "cwd": project})
    kept = [u["update"] for u in h.updates("user_message_chunk") if u["update"]["content"].get("text") == "Also check the docs"]
    check(len(kept) == 1 and kept[0].get("_meta", {}).get("plasmallm", {}).get("steered") is True, "the chat's history keeps it, marked", kept)
    h.close()

    print("Making art: the pixel people's `art`")
    a.inbox.clear()
    painting = a.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "paint"}]})
    a.answer(painting, "session/prompt")
    seen = [(t.get("activity"), t.get("detail")) for m in a.inbox if m.get("method") == "_plasmallm/state"
            for t in m["params"].get("tabs", [])[:1] if t.get("activity") not in ("thinking", "replying", "idle")]
    check(("edit", "Edit image.py") in seen and ("art", "Write sprite.png") in seen and ("art", "generate image · studio") in seen,
          "an edit of image.py is an edit; writing a picture and a picture tool are art", seen)

    print("Another folder")
    sid3 = a.request("session/new", {"cwd": other, "mcpServers": []})["sessionId"]
    state = a.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == sid3, what="state")["params"]
    check(state["cwd"] == other, "a new chat in another folder switches the computer's folder", state)
    wait_for_log(log, "phone opened folder " + other)
    check(True, "the window remembers that folder")
    expect_error("a folder that doesn't exist is refused",
                 lambda: a.request("session/new", {"cwd": other + "/nope", "mcpServers": []}), "No such folder", "no_folder")
    expect_error("other methods are refused", lambda: a.request("terminal/create", {"sessionId": sid3}), "-32601", "unsupported")
    e = Phone(OWN_PHONE, "companion E")
    check(e.initialize(companion=True)["_meta"]["plasmallm"]["sessionId"] == sid3, "a companion connecting now hears of that chat")
    sid4 = e.request("session/new", {"cwd": other, "mcpServers": []})["sessionId"]
    check(sid4 != sid3, "and its first new chat is a new one", (sid3, sid4))
    e.close()

    print("A new chat's folder made (protocol 31)")
    made = lambda cwd: {"cwd": cwd, "mcpServers": [], "_meta": {"plasmallm": {"createFolder": True}}}
    expect_error("not outside the home folder", lambda: a.request("session/new", made(other + "/made")), "only inside the home folder",
                 "no_folder")
    hidden = os.path.join(os.path.expanduser("~"), f".plasmallm-phone-test-{os.getpid()}")
    expect_error("not in a hidden folder", lambda: a.request("session/new", made(hidden + "/x")), reason="no_folder")
    check(not os.path.exists(other + "/made") and not os.path.exists(hidden), "and neither was made")
    home_test = os.path.join(os.path.expanduser("~"), f"plasmallm-phone-test-{os.getpid()}")
    try:
        character = os.path.join(home_test, "Character")
        sid5 = a.request("session/new", made(character))["sessionId"]
        state = a.wait(lambda m: m.get("method") == "_plasmallm/state" and m["params"]["sessionId"] == sid5, what="state")["params"]
        check(os.path.isdir(character) and state["cwd"] == character, "inside the home folder, it's made and the chat opens there",
              state)
    finally:
        shutil.rmtree(home_test, ignore_errors=True)

    a.close()
    b.close()
    wait_for_log(log, "phones: []")
    check(True, "the window notices the devices left")


def main():
    if not os.path.exists(PREVIEW):
        sys.exit(f"Build first: {PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-phone-")
    project = os.path.join(work, "project")
    other = os.path.join(work, "other")
    for folder in ["src", "docs", ".git"]:
        os.makedirs(os.path.join(project, folder))
    os.makedirs(other)
    with open(os.path.join(project, "README.md"), "w") as f:
        f.write("# Test project\n")
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\n"
                # In quotes, as QSettings writes it: unquoted, ";" would start a comment.
                "extraAgentPaths=\"~/nowhere-plasmallm-test;./made-later\"\n")
    log = os.path.join(work, "preview.log")
    os.makedirs(os.path.join(work, "claude", "sessions"))  # other Claudes, as Claude Code lists them
    # The app's own data (chats.json: each folder's last chat) stays in the run's folder, not the user's.
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1", MOCK_ACP_STORE=os.path.join(work, "store.json"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}")
    print(f"Working in {work}")
    with open(log, "w") as out:
        app = subprocess.Popen([PREVIEW, "--config", config, "--cwd", project, "--verbose",
                                "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}"],
                               env=env, stdout=out, stderr=subprocess.STDOUT)
        try:
            run(work, project, other, log)
        except Exception as e:
            print(f"FAILED after {passed} checks: {e}\nThe window's output: {log}")
            sys.exit(1)
        finally:
            app.terminate()
            try:
                app.wait(10)
            except subprocess.TimeoutExpired:
                app.kill()
    print(f"All {passed} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
