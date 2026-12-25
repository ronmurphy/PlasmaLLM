#!/usr/bin/env python3
"""A scripted ACP v1 agent for testing the Plasma LLM client without a real model.

During a prompt it exercises the client: streamed text and thoughts, a plan,
a read tool call, an edit with a diff that needs permission, and a command
with terminal output. Like Claude's adapter, it reads and edits files itself;
pass --client-fs to make it use the client's fs/read_text_file and
fs/write_text_file instead.

Sessions are saved (to $MOCK_ACP_STORE, default a file in the temp folder), so
session/list and session/load work across runs: a load replays the chat's
recorded updates before answering, as real agents do. Several mocks (one per
tab) can share the store: each saves only its own chats and keeps the others'.

A note from another tab's agent ("[Note from alpha] …", Plasma LLM's
note_send) is read, and one ending "ping" answered with "ping". Plasma LLM's
tour for a new agent ("[Welcome to Plasma LLM] …") gets a hello. The user's
message to every tab ("[To all tabs] …", the window's /all) or to some
("[To tabs: a, b] …", /msg) is acknowledged,
then read as usual. Plasma LLM's line about the pixel person's clothes on
the day's first message ("[Plasma LLM: a new day] …") is said back.
"env NAME" says that environment variable's value, or "(unset)".
"linkimage" sends pictures only pointed to on the laptop: tool links, a
SendUserFile and a reply naming files.
"rawimage" sends two tool results with a picture only in rawOutput, as
Codex's adapter does.

A prompt line like `tool screenshot {"target": "window"}` instead calls that
tool on the MCP server the client passed in session/new (as Claude Code would)
and shows the result as a tool call. `tablet screen {}` does the same on the
server named "tablet" (asking permission first for open_app and the actions,
tap, type, swipe, scroll and key, as Claude Code would); lines starting `tablet& ` run side by side, each 0.3 s after the last.
Such a prompt's `tool` lines go in order with them (e.g. a screenshot while a
tablet call runs). `app characters roll {}` calls the tool `roll` on the
server named "characters", an app's on a device (companion protocol 34);
`app& ` lines run side by side.

Run the preview against it:
    build/bin/plasmallm-preview --command "python3 $PWD/tests/mock_agent.py" --cwd /some/dir
"""

import base64
import contextlib
import copy
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import uuid
import zlib
from datetime import datetime, timezone

try:
    import fcntl
except ImportError:  # Windows
    fcntl = None

CLIENT_FS = "--client-fs" in sys.argv
# --no-http-mcp: an agent that takes MCP servers only over stdio (as Antigravity's `agy acp`), so the
# app's tools come through plasmallm-mcp-bridge.
HTTP_MCP = "--no-http-mcp" not in sys.argv
# --no-system-prompt: an agent that takes no systemPrompt (as Antigravity), so Plasma LLM's
# instructions come with a chat's first message, in a <system-reminder> block.
SYSTEM_PROMPT = "--no-system-prompt" not in sys.argv
# --antigravity-tools: sends tool calls as Antigravity's `agy acp` does (top-level
# `name`, no `_meta.claudeCode`, `mcp_<server>_<tool>`, `rawInput.CommandLine`).
ANTIGRAVITY_TOOLS = "--antigravity-tools" in sys.argv
# --list-all-cwds: session/list ignores params.cwd and returns chats from every
# folder, each with its own `cwd` (as Antigravity's `agy acp` 1.5.25 does).
LIST_ALL_CWDS = "--list-all-cwds" in sys.argv
# --title-whole-message: titles a chat by its whole first message, every text block, cut at 80
# characters (so Plasma LLM's instructions would be in it, unclosed), and says so in a
# session_info_update.
TITLE_WHOLE = "--title-whole-message" in sys.argv
REMINDER = "<system-reminder>"
# --agent-name NAME: another agent (a tab with another agent, in tests).
AGENT_NAME = sys.argv[sys.argv.index("--agent-name") + 1] if "--agent-name" in sys.argv[:-1] else "mock-agent"
# --resume: offers session/resume, which opens a saved chat without replaying it
# (as Claude's adapter does; from 0.115 on, its session/load replays everything).
RESUME = "--resume" in sys.argv
# --options: takes configOptions on session/new (sessionCapabilities.options), as Claude's adapter 0.119.
OPTIONS = "--options" in sys.argv
STORE_PATH = os.environ.get("MOCK_ACP_STORE") or os.path.join(tempfile.gettempdir(), "plasmallm-mock-acp-sessions.json")
PAGE_SIZE = 3  # small, so the client's paging gets exercised
# MOCK_LIST_HIDE: chat ids session/list leaves out, as if past the pages a client reads.
LIST_HIDE = set(filter(None, os.environ.get("MOCK_LIST_HIDE", "").split(",")))
NEW_DAY = "[Plasma LLM: a new day]"
TINY_PNG = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="

next_id = 1000
# The tablet tools Claude Code asks about first: those that change something.
TABLET_ACTIONS = {"open_app", "tap", "type", "swipe", "scroll", "key", "put_file"}
cancelled = False
current = None  # the open session's id
recording = None  # list the current prompt's updates are appended to
mcp_servers = {}  # session id -> the client's MCP servers (from session/new or session/load)


def load_store():
    try:
        with open(STORE_PATH) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {"sessions": {}}


@contextlib.contextmanager
def store_file_lock():
    """Holds the store for one read and write, as tabs run a mock each on the same store."""
    if fcntl is None:  # Windows: only this mock's own threads are kept apart
        yield
        return
    with open(STORE_PATH + ".lock", "a") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        try:
            yield
        finally:
            fcntl.flock(f, fcntl.LOCK_UN)


# The chats this mock has open (new, loaded or prompted): its copy of each is the newest.
# The others' come from the disk, where the other tabs' mocks save theirs.
mine = set()
store_lock = threading.Lock()  # busy and remote turns save from threads


def take_others(disk):
    for sid, session in disk["sessions"].items():
        if sid not in mine:
            store["sessions"][sid] = session


def save_store(store):
    """Writes this mock's chats into the store on disk, keeping the ones other mocks saved
    since it started (else the last to save would drop them), and takes those in."""
    with store_lock, store_file_lock():
        disk = load_store()
        for sid in mine:
            if sid in store["sessions"]:
                disk["sessions"][sid] = store["sessions"][sid]
        tmp = f"{STORE_PATH}.{os.getpid()}.tmp"  # one per mock, so none writes over another's
        with open(tmp, "w") as f:
            json.dump(disk, f)
        os.replace(tmp, STORE_PATH)
        take_others(disk)


def refresh_store():
    """Takes in the chats other mocks saved, before listing or loading."""
    with store_lock, store_file_lock():
        take_others(load_store())


store = load_store()


def now_iso():
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")


send_lock = threading.Lock()  # tablet& calls send from threads


def send(obj):
    with send_lock:
        sys.stdout.write(json.dumps(obj) + "\n")
        sys.stdout.flush()


def notify(method, params):
    send({"jsonrpc": "2.0", "method": method, "params": params})


def update(session_id, upd, record=True):
    notify("session/update", {"sessionId": session_id, "update": upd})
    if record and recording is not None:
        recording.append(upd)


def read_message():
    line = sys.stdin.readline()
    if not line:
        sys.exit(0)
    return json.loads(line)


def request(method, params):
    """Send a request to the client and wait for its response, handling other traffic."""
    global next_id
    next_id += 1
    my_id = next_id
    send({"jsonrpc": "2.0", "id": my_id, "method": method, "params": params})
    while True:
        msg = read_message()
        if "method" not in msg and msg.get("id") == my_id:
            return msg
        handle(msg)


CONFIG_OPTIONS = [
    {"id": "model", "name": "Model", "category": "model", "type": "select", "currentValue": "opus",
     "options": [{"value": "opus", "name": "Opus"}, {"value": "sonnet", "name": "Sonnet"}]},
    {"id": "effort", "name": "Effort", "category": "thought_level", "type": "select", "currentValue": "high",
     "options": [{"group": "levels", "name": "Levels", "options": [
         {"value": "low", "name": "Low"}, {"value": "high", "name": "High"}]}]},
    {"id": "fast", "name": "Fast mode", "type": "boolean", "currentValue": False},
]
# MOCK_MODE_OPTION=1: the permission mode as a config option too, as Claude's
# adapter offers it (options_test.py: it isn't remembered).
if os.environ.get("MOCK_MODE_OPTION"):
    CONFIG_OPTIONS.append({"id": "mode", "name": "Mode", "category": "mode", "type": "select", "currentValue": "default",
                           "options": [{"value": "default", "name": "Manual"},
                                       {"value": "bypassPermissions", "name": "Bypass permissions"}]})

REFUSE_NEXT_MODE = [False]  # "refuse-next-mode" in a prompt

# Each chat's own options, as Claude's adapter keeps a pick only for its chat
# (a reopened chat starts from the defaults again).
session_options = {}


def fit_effort(options):
    """Opus offers a "max" effort and Sonnet doesn't: one option changing another's choices."""
    model = next(o for o in options if o["id"] == "model")["currentValue"]
    effort = next(o for o in options if o["id"] == "effort")
    levels = [{"value": "low", "name": "Low"}, {"value": "high", "name": "High"}]
    if model == "opus":
        levels.append({"value": "max", "name": "Max"})
    effort["options"] = [{"group": "levels", "name": "Levels", "options": levels}]
    if effort["currentValue"] not in [level["value"] for level in levels]:
        effort["currentValue"] = "high"


def fresh_options():
    options = copy.deepcopy(CONFIG_OPTIONS)
    if ANTIGRAVITY_TOOLS:
        options.append({
            "id": "mode", "name": "Mode", "category": "mode", "type": "select",
            "currentValue": MODES["currentModeId"],
            "options": [{"value": m["id"], "name": m["name"]} for m in MODES["availableModes"]],
        })
    fit_effort(options)
    return options


MODES = {"currentModeId": os.environ.get("MOCK_MODE", "default"), "availableModes": [
    {"id": "default", "name": "Manual"}, {"id": "acceptEdits", "name": "Accept edits"},
    {"id": "plan", "name": "Plan"}, {"id": "bypassPermissions", "name": "Bypass permissions"}]
    + ([{"id": "auto", "name": "Auto"}] if ANTIGRAVITY_TOOLS else [])}

COMMANDS = [
    {"name": "review", "description": "Review the current changes"},
    {"name": "init", "description": "Create a CLAUDE.md", "input": {"hint": "optional notes"}},
]
# MOCK_REMOTE_CONTROL=1: offers /remote-control, answered as claude-agent-acp does.
if os.environ.get("MOCK_REMOTE_CONTROL"):
    COMMANDS.append({"name": "remote-control", "input": {"hint": "name"},
                     "description": "Continue this session from claude.ai/code or the Claude mobile app; `off` disconnects"})

# MOCK_COMPACT=claude: offers /compact as claude-agent-acp does (it takes
# instructions); MOCK_COMPACT=plain: as codex-acp does (it takes none). Each
# /compact received is appended to MOCK_COMPACT_FILE, one JSON string a line.
if os.environ.get("MOCK_COMPACT") == "claude":
    COMMANDS.append({"name": "compact", "description": "Clear conversation history but keep a summary in context.",
                     "input": {"hint": "<optional custom summarization instructions>"}})
elif os.environ.get("MOCK_COMPACT") in ("plain", "plain-usage", "plain-usage-deferred", "plain-usage-nodrop"):
    COMMANDS.append({"name": "compact", "description": "summarize conversation to prevent hitting the context limit"})


COMPACT_SUMMARY = ("This session is being continued from a previous conversation that ran out of context. "
                   "The summary below covers the earlier portion of the conversation.\n\nSummary:\n"
                   "1. Primary Request and Intent: the user asked to test compacting.\n2. Pending Tasks: none.")


# The plan's use the updates report, as fractions: the 5-hour session and the
# week ("plan SESSION WEEK" sets them, in percent).
PLAN = [0.12, 0.15]


def claude_usage(used, cost=None, plan=True):
    """A usage_update as Claude's adapter sends it: the model, and the plan's use."""
    meta = {"_claude/model": "claude-opus-5-5"}
    if plan:
        now = int(time.time())
        meta["_claude/rateLimit"] = {"status": "allowed", "resetsAt": now + 3600, "rateLimitType": "five_hour",
                                     "unifiedWindows": {"five_hour": {"utilization": PLAN[0], "resetsAt": now + 3600, "status": "allowed"},
                                                        "seven_day": {"utilization": PLAN[1], "resetsAt": now + 5 * 86400, "status": "allowed"}}}
    out = {"sessionUpdate": "usage_update", "used": used, "size": 1000000, "_meta": meta}
    if cost is not None:
        out["cost"] = {"amount": cost, "currency": "USD"}
    return out


# The running cost "tokens" turns report (Claude's: a total since it started).
# The running cost, as Claude Code keeps it for the whole chat: a reopened
# chat brings back its total (MOCK_TOKENS_COST_START).
TOKENS_COST = [float(os.environ.get("MOCK_TOKENS_COST_START", "0"))]


def blank_png(width, height):
    """A grey PNG of that size, base64, as a screenshot tool sends it."""
    rows = b"".join(b"\x00" + b"\x80" * width for _ in range(height))

    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    png = (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
           + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b""))
    return base64.b64encode(png).decode()


# MOCK_COMPACT_SKILLS: the skills whose texts Claude attaches again after each
# compaction, as JSON: for each compaction in turn a list of [name, characters].
COMPACT_SKILLS = json.loads(os.environ.get("MOCK_COMPACT_SKILLS", "[]"))


def write_down_compaction(sid):
    """The compaction in the chat's transcript, as Claude Code writes it, with the skills' texts."""
    skills = [{"name": name, "path": "bundled:" + name, "content": "x" * size} for name, size in COMPACT_SKILLS.pop(0)]
    folder = os.path.join(os.path.expanduser("~"), ".claude", "projects",
                          re.sub(r"[^A-Za-z0-9]", "-", os.path.normpath(store["sessions"][sid]["cwd"])))
    os.makedirs(folder, exist_ok=True)
    line = {"isSidechain": False, "timestamp": now_iso(), "sessionId": sid}
    lines = [dict(line, type="system", subtype="compact_boundary", content="Conversation compacted",
                  compactMetadata={"trigger": "manual"}),
             dict(line, type="user", isCompactSummary=True, message={"role": "user", "content": "A summary."})]
    if skills:
        lines.append(dict(line, type="attachment", attachment={"type": "invoked_skills", "skills": skills}))
    # Neither counts: a subagent's skills, and a message that only names the record.
    lines.append(dict(line, type="attachment", isSidechain=True,
                      attachment={"type": "invoked_skills", "skills": [{"name": "subagent", "content": "x" * 90000}]}))
    lines.append(dict(line, type="user", message={"role": "user", "content": [{"type": "text", "text": "what is \"invoked_skills\"?"}]}))
    with open(os.path.join(folder, sid + ".jsonl"), "a") as f:
        f.write("".join(json.dumps(entry, separators=(",", ":")) + "\n" for entry in lines))


def compaction(sid, cid, trigger, pre, post):
    """Claude's compaction as a client without session.compaction sees it."""
    if COMPACT_SKILLS:
        write_down_compaction(sid)
    meta = {"claudeCode": {"toolName": "compact"}}
    update(sid, {"sessionUpdate": "tool_call", "toolCallId": cid, "title": "Compact conversation", "kind": "think",
                 "status": "in_progress", "_meta": meta})
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": cid, "status": "completed", "_meta": meta,
                 "rawOutput": {"trigger": trigger, "preTokens": pre, "postTokens": post, "durationMs": 76400}})
    update(sid, claude_usage(post, plan=False))


# Turns from "the Claude app" (Remote Control), which come with no prompt:
# a prompt line "remote <text>" plays one after the prompt ends; "remote-slow
# <text>" one that runs until Stop; "remote-nocost <text>" one whose result
# never comes; "remote-own" one Claude starts on its own (no user message).
pending_remote = []
remote_cancelled = False


def remote_turn(sid, kind, text):
    global remote_cancelled
    time.sleep(0.5)
    remote_cancelled = False
    if kind != "remote-own":
        message = {"sessionUpdate": "user_message_chunk", "messageId": str(uuid.uuid4()),
                   "content": {"type": "text", "text": text}}
        update(sid, message, record=False)
        # Saved with its id, as Claude Code does, so a reopened chat has it.
        store["sessions"][sid]["updates"].append(message)
        save_store(store)
    time.sleep(0.5)  # a turn takes a while, so a test sees it run
    chunk(sid, "agent_message_chunk", f"Answer for the Claude app: {text or 'on my own'}.")
    time.sleep(0.5)
    if kind == "remote-slow":
        for _ in range(300):
            if remote_cancelled:
                break
            time.sleep(0.1)
    if kind != "remote-nocost":
        update(sid, {"sessionUpdate": "usage_update", "used": 50000, "size": 200000,
                     "cost": {"amount": 0.5, "currency": "USD"}}, record=False)


def png_bytes(width, height):
    """A plain grey PNG of that size, without any imaging library."""
    import struct, zlib
    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    rows = b"".join(b"\x00" + b"\x80" * (width * 3) for _ in range(height))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + part(b"IDAT", zlib.compress(rows, 9)) + part(b"IEND", b""))


def chunk(session_id, kind, text):
    update(session_id, {"sessionUpdate": kind, "content": {"type": "text", "text": text}})
    time.sleep(0.02)


def read_file(sid, path):
    if CLIENT_FS:
        resp = request("fs/read_text_file", {"sessionId": sid, "path": path, "line": 1, "limit": 50})
        return resp.get("result", {}).get("content", "")
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def write_file(sid, path, content):
    if CLIENT_FS:
        request("fs/write_text_file", {"sessionId": sid, "path": path, "content": content})
    else:
        with open(path, "w") as f:
            f.write(content)


def run_prompt(msg):
    global cancelled, recording
    cancelled = False
    params = msg["params"]
    sid = params["sessionId"]
    session = store["sessions"].setdefault(sid, {"cwd": os.getcwd(), "title": "", "updates": []})
    mine.add(sid)
    cwd = session["cwd"]
    prompt = params["prompt"]
    # Plasma LLM's line on the day's first message from a person: said back,
    # and saved with the turn as a block of its own (as Claude Code keeps it),
    # so a reopened chat replays it.
    new_day = [b for b in prompt if b.get("type") == "text" and b.get("text", "").startswith(NEW_DAY)]
    prompt = [b for b in prompt if b not in new_day and not (b.get("type") == "text" and b.get("text", "").startswith(REMINDER))]
    kinds = [b.get("type") for b in prompt]
    text = " ".join(b.get("text", "") for b in prompt if b.get("type") == "text").strip()
    if os.environ.get("MOCK_REMOTE_CONTROL") and (text == "/remote-control" or text.startswith("/remote-control ")):
        # The adapter's own answers, without a model turn or a saved message.
        if text.split(None, 1)[1:] == ["off"]:
            reply = "Remote Control is off. Run /remote-control to reconnect."
        elif os.environ.get("MOCK_REMOTE_FAIL"):
            reply = "Could not start Remote Control: not signed in to claude.ai"
        else:
            reply = ("Remote Control is active. Continue this session from claude.ai/code or the Claude mobile app:"
                     f"\n\nhttps://claude.ai/code/session_{sid}\n\nRun /remote-control off to disconnect.")
        update(sid, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": reply}}, record=False)
        return {"stopReason": "end_turn"}
    if os.environ.get("MOCK_COMPACT") and (text == "/compact" or text.startswith("/compact ")):
        # Not saved as a message (the adapter hides /compact on replay).
        if os.environ.get("MOCK_COMPACT_FILE"):
            with open(os.environ["MOCK_COMPACT_FILE"], "a") as f:
                f.write(json.dumps(text) + "\n")
        recording = session["updates"]  # the compaction's card, as the adapter replays it
        compact_mode = os.environ.get("MOCK_COMPACT")
        if compact_mode == "plain-usage":
            # An agent without Claude's compact tool call: drops usage_update.used during /compact.
            update(sid, {"sessionUpdate": "usage_update", "used": 15000, "size": 1048576})
            session["used"] = 15000
        elif compact_mode == "plain-usage-deferred":
            # As Antigravity (agy acp 1.5.25): reports the summarization call's
            # usage (>= before) during /compact and sends the smaller context on
            # the next turn's first usage_update.
            update(sid, {"sessionUpdate": "usage_update", "used": session.get("used", 0) + 5000, "size": 1048576})
            session["deferred_drop"] = 15000
        elif compact_mode == "plain-usage-nodrop":
            # /compact ends without dropping context (either now or on the next turn).
            update(sid, {"sessionUpdate": "usage_update", "used": session.get("used", 0) + 1000, "size": 1048576})
        else:
            compaction(sid, "compact-" + uuid.uuid4().hex[:8], "manual", session.get("used", 0), 15000)
            session["used"] = 15000
        # Its summary isn't sent now; a replay has it as the user's message.
        session["updates"].append({"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": COMPACT_SUMMARY}})
        return {"stopReason": "end_turn"}
    turn = sum(1 for u in session["updates"] if u.get("sessionUpdate") == "user_message_chunk") + 1
    t = lambda n: f"turn{turn}-t{n}"  # tool call ids must be unique within a session

    recording = session["updates"]
    # The user's message to every tab (Plasma LLM's /all): acknowledged, then
    # read like any other prompt.
    if text.startswith("[To all tabs] "):
        chunk(sid, "agent_message_chunk", "Got it, for all tabs.\n")
        text = text[len("[To all tabs] "):]
    elif text.startswith("[To tabs: ") and "] " in text:  # /msg: the tabs it named
        chunk(sid, "agent_message_chunk", f"Got it, for tabs {text[len('[To tabs: '):text.index('] ')]}.\n")
        text = text[text.index("] ") + 2:]
    # What a real agent saves of the user's turn, replayed on session/load.
    recording.append({"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": text}})
    take_reminders(msg["params"], session)
    if "deferred_drop" in session:
        dropped = session.pop("deferred_drop")
        session["used"] = dropped
        update(sid, {"sessionUpdate": "usage_update", "used": dropped, "size": 1048576})
    for block in new_day:
        recording.append({"sessionUpdate": "user_message_chunk", "content": block})
        chunk(sid, "agent_message_chunk", "(A new day, says Plasma LLM:" + block["text"][len(NEW_DAY):] + ")\n")
    if not session["title"]:
        session["title"] = (text[:57] + "…") if len(text) > 58 else text
    # Plasma LLM's tour for an agent new to the project: a hello.
    if text.startswith("[Welcome to Plasma LLM] "):
        chunk(sid, "agent_message_chunk", "Hello! Thanks for the tour.")
        return finish(sid, session, "end_turn")
    # "env NAME": the variable's value as the agent sees it, or "(unset)".
    if re.fullmatch(r"env [A-Za-z_][A-Za-z0-9_]*", text.strip()):
        chunk(sid, "agent_message_chunk", os.environ.get(text.split()[1], "(unset)"))
        return finish(sid, session, "end_turn")
    # "linkimage": pictures only pointed to on the laptop, as the adapters send
    # them: Codex's view_image (a resource_link), Claude's SendUserFile (its
    # files), a link to a file that isn't a picture, and a reply naming
    # pictures (one in the folder, one outside it, one on the web).
    if text.strip() == "linkimage":
        os.makedirs(os.path.join(cwd, "pics"), exist_ok=True)
        for where in (os.path.join(cwd, "pics", "cat.png"), os.path.join(os.path.dirname(cwd), "away.png")):
            with open(where, "wb") as f:
                f.write(base64.b64decode(TINY_PNG))
        with open(os.path.join(cwd, "pics", "notes.txt"), "w") as f:
            f.write("not a picture")
        with open(os.path.join(cwd, "pics", "wide.png"), "wb") as f:  # 3000 × 100, grey: scaled down for devices
            f.write(png_bytes(3000, 100))
        cat = os.path.join(cwd, "pics", "cat.png")
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": "View Image " + cat, "kind": "read", "status": "completed",
                     "content": [{"type": "content", "content": {"type": "resource_link", "name": cat, "uri": cat}}], "locations": [{"path": cat}]})
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(2), "title": "SendUserFile", "kind": "other", "status": "in_progress",
                     "rawInput": {"files": ["pics/cat.png"], "status": "normal"}, "_meta": {"claudeCode": {"toolName": "SendUserFile"}}})
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "completed",
                     "content": [{"type": "content", "content": {"type": "text", "text": "Sent 1 file."}}]})
        notes = "file://" + os.path.join(cwd, "pics", "notes.txt")
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(3), "title": "View notes", "kind": "read", "status": "completed",
                     "content": [{"type": "content", "content": {"type": "resource_link", "name": "notes.txt", "uri": notes}}]})
        chunk(sid, "agent_message_chunk", "Here it is: `pics/cat.png`, and not ../away.png")
        chunk(sid, "agent_message_chunk", " nor https://example.com/web.png. And `pics/wide.png`.")
        return finish(sid, session, "end_turn")
    # "rawimage": two tool results with a picture only in rawOutput, as
    # Codex's adapter sends an MCP result: once as JSON text, once as is.
    if text.strip() == "rawimage":
        for n, raw in ((1, {"result": {"content": [{"type": "text", "text": json.dumps(
                           {"content": [{"type": "text", "text": "Screenshot of the window."},
                                        {"type": "image", "data": TINY_PNG, "mimeType": "image/png"}]})}]}, "error": None}),
                       (2, {"result": {"content": [{"type": "image", "data": TINY_PNG, "mimeType": "image/png"}]}, "error": None})):
            # The first has its text in the tool_call, so the result without content keeps it (ACP).
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(n), "title": "mcp.plasmallm.screenshot", "kind": "execute",
                         "status": "in_progress", "rawInput": {"server": "plasmallm", "tool": "screenshot"},
                         **({"content": [{"type": "content", "content": {"type": "text", "text": "Taking a screenshot."}}]} if n == 1 else {})})
            done = {"sessionUpdate": "tool_call_update", "toolCallId": t(n), "status": "completed", "rawOutput": raw}
            if n == 2:
                done["content"] = [{"type": "content", "content": {"type": "text", "text": "A picture."}}]
            update(sid, done)
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")
    # Plasma LLM's message after a compaction the agent asked for, with its `then`.
    if text.startswith("Plasma LLM compacted the chat, as you asked"):
        chunk(sid, "agent_message_chunk", "Carrying on: " + text.split("carry on with: ", 1)[-1])
        return finish(sid, session, "end_turn")
    # Plasma LLM's own message (the scheduled restart's): answered briefly.
    if text.startswith("[From Plasma LLM] "):
        chunk(sid, "agent_message_chunk", "Noted, saving my work.")
        return finish(sid, session, "end_turn")

    for line in text.splitlines():
        kind, _, rest = line.partition(" ")
        if kind in ("remote", "remote-slow", "remote-nocost", "remote-own"):
            pending_remote.append((sid, kind, rest.strip()))
    if any(line.startswith("remote") for line in text.splitlines()):
        if "remote-now" in text:
            # A message typed in the Claude app while this prompt runs, after an
            # echo of the prompt itself (which the app must not show twice).
            echo_id = str(uuid.uuid4())
            for block in prompt:
                update(sid, {"sessionUpdate": "user_message_chunk", "messageId": echo_id, "content": block}, record=False)
            chunk(sid, "agent_message_chunk", "Working on it. ")
            update(sid, {"sessionUpdate": "user_message_chunk", "messageId": str(uuid.uuid4()),
                         "content": {"type": "text", "text": "Also, a message typed in the Claude app meanwhile."}},
                   record=False)
            update(sid, {"sessionUpdate": "user_message_chunk", "messageId": str(uuid.uuid4()),
                         "content": {"type": "image", "mimeType": "image/png", "data": "QXBwUGljdHVyZQ=="}},
                   record=False)
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")

    if "restart_app" in text and not text.startswith("tool ") and not text.startswith("ask-mcp"):
        chunk(sid, "agent_message_chunk", "Back after the restart.")
        return finish(sid, session, "end_turn")

    # "minified": an edit to a minified file, one line of 50,000 characters,
    # asking first (chat_layout_test.py).
    if text == "minified":
        path = os.path.join(cwd, "app.min.js")
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": "Edit app.min.js", "kind": "edit",
                     "status": "pending", "locations": [{"path": path}],
                     "content": [{"type": "diff", "path": path, "oldText": "var a=1;\n", "newText": "var a=" + "1" * 50000 + ";\n"}],
                     "rawInput": {"file_path": path}})
        perm = request("session/request_permission", {
            "sessionId": sid,
            "toolCall": {"toolCallId": t(1), "title": "Edit app.min.js", "kind": "edit"},
            "options": [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                        {"optionId": "reject", "name": "Reject", "kind": "reject_once"}],
        })
        allowed = perm.get("result", {}).get("outcome", {}).get("optionId", "").startswith("allow")
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1), "status": "completed" if allowed else "failed"})
        chunk(sid, "agent_message_chunk", "Edited app.min.js." if allowed else "Left app.min.js alone.")
        return finish(sid, session, "end_turn")

    # "ask-mcp-pair <name>": sends two identical permission requests side by side
    # before reading either reply, to test resolving waiting requests together.
    if text.startswith("ask-mcp-pair "):
        name = text.split(" ", 1)[1].strip()
        opts = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                {"optionId": "deny", "name": "Deny", "kind": "reject_once"}]
        global next_id
        ids = []
        for n in (1, 2):
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(n), "name": name, "title": "Run " + name,
                         "kind": "other", "status": "pending", "rawInput": {}})
            next_id += 1
            ids.append(next_id)
            send({"jsonrpc": "2.0", "id": next_id, "method": "session/request_permission", "params": {
                "sessionId": sid,
                "toolCall": {"sessionUpdate": "tool_call", "toolCallId": t(n), "name": name,
                             "status": "pending", "kind": "other", "title": "Run " + name, "rawInput": {}},
                "options": opts,
            }})
        replies = {}
        while len(replies) < 2:
            incoming = read_message()
            if "method" not in incoming and incoming.get("id") in ids:
                replies[incoming["id"]] = incoming
            else:
                handle(incoming)
        chosen = [replies[i].get("result", {}).get("outcome", {}).get("optionId", "cancelled") for i in ids]
        for n, c in enumerate(chosen, 1):
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(n),
                         "status": "completed" if c.startswith("allow") else "failed"})
        chunk(sid, "agent_message_chunk", "Permissions: " + ", ".join(chosen) + ".")
        return finish(sid, session, "end_turn")

    # "ask-mcp-title <title>": title-only MCP permission request (no top-level
    # name, Allow/Deny only), to test "Run mcp_<server>_<tool>" title parsing.
    if text.startswith("ask-mcp-title "):
        title = text.split(" ", 1)[1].strip()
        opts = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                {"optionId": "deny", "name": "Deny", "kind": "reject_once"}]
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": title,
                     "kind": "other", "status": "pending", "rawInput": {}})
        perm = request("session/request_permission", {
            "sessionId": sid,
            "toolCall": {"sessionUpdate": "tool_call", "toolCallId": t(1),
                         "status": "pending", "kind": "other", "title": title, "rawInput": {}},
            "options": opts,
        })
        chosen = perm.get("result", {}).get("outcome", {}).get("optionId", "cancelled")
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1),
                     "status": "completed" if chosen.startswith("allow") else "failed"})
        chunk(sid, "agent_message_chunk", "Permission: " + chosen + ".")
        return finish(sid, session, "end_turn")

    # "ask-cmd <title>|<commandLine>": Antigravity-style execute permission
    # request whose title may be truncated while rawInput.CommandLine holds the full command.
    if text.startswith("ask-cmd "):
        title, _, cmd = text.split(" ", 1)[1].partition("|")
        opts = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                {"optionId": "deny", "name": "Deny", "kind": "reject_once"}]
        raw_input = {"CommandLine": cmd} if cmd else {}
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "name": "run_command", "title": title,
                     "kind": "execute", "status": "pending", "rawInput": raw_input})
        perm = request("session/request_permission", {
            "sessionId": sid,
            "toolCall": {"sessionUpdate": "tool_call", "toolCallId": t(1), "name": "run_command",
                         "status": "pending", "kind": "execute", "title": title, "rawInput": raw_input},
            "options": opts,
        })
        chosen = perm.get("result", {}).get("outcome", {}).get("optionId", "cancelled")
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1),
                     "status": "completed" if chosen.startswith("allow") else "failed"})
        chunk(sid, "agent_message_chunk", "Permission: " + chosen + ".")
        return finish(sid, session, "end_turn")

    # "ask-mcp <name> [rawInputJson]" / "ask-mcp-always <name> [rawInputJson]":
    # one MCP permission request (Allow/Deny only, or with allow_always), for testing
    # auto-mode and persistent-allow rules.
    if text.startswith("ask-mcp ") or text.startswith("ask-mcp-always "):
        with_always = text.startswith("ask-mcp-always ")
        rest = text.split(" ", 1)[1].strip()
        name, _, raw = rest.partition(" ")
        raw_input = json.loads(raw) if raw.strip() else {}
        opts = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"}]
        if with_always:
            opts.append({"optionId": "allow_always", "name": "Always allow", "kind": "allow_always"})
        opts.append({"optionId": "deny", "name": "Deny", "kind": "reject_once"})
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "name": name, "title": "Run " + name,
                     "kind": "other", "status": "pending", "rawInput": raw_input})
        perm = request("session/request_permission", {
            "sessionId": sid,
            "toolCall": {"sessionUpdate": "tool_call", "toolCallId": t(1), "name": name,
                         "status": "pending", "kind": "other", "title": "Run " + name, "rawInput": raw_input},
            "options": opts,
        })
        chosen = perm.get("result", {}).get("outcome", {}).get("optionId", "cancelled")
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1),
                     "status": "completed" if chosen.startswith("allow") else "failed"})
        chunk(sid, "agent_message_chunk", "Permission: " + chosen + ".")
        return finish(sid, session, "end_turn")

    # "refuse-next-mode": the agent refuses the next mode change (set_mode, or
    # set_config_option for "mode") with an error, to test that the app
    # doesn't keep believing in a mode the agent didn't enter.
    if text == "refuse-next-mode":
        REFUSE_NEXT_MODE[0] = True
        chunk(sid, "agent_message_chunk", "I will refuse the next mode change.")
        return finish(sid, session, "end_turn")

    # "ask-like-antigravity": an MCP tool's approval as Antigravity asks (Allow and Deny only),
    # twice, so the app's "Always allow in this chat" can be tried in the window.
    if text == "ask-like-antigravity":
        answers = []
        for n in (1, 2):
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(n), "title": "Run mcp_plasmallm_note_send",
                         "kind": "other", "status": "pending", "rawInput": {"to": "all", "text": "hi"}})
            perm = request("session/request_permission", {
                "sessionId": sid,
                "toolCall": {"sessionUpdate": "tool_call", "toolCallId": t(n), "name": "mcp_plasmallm_note_send",
                             "status": "pending", "kind": "other", "title": "Run mcp_plasmallm_note_send",
                             "rawInput": {"to": "all", "text": "hi"}},
                "options": [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                            {"optionId": "deny", "name": "Deny", "kind": "reject_once"}],
            })
            answers.append(perm.get("result", {}).get("outcome", {}).get("optionId", "cancelled"))
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(n),
                         "status": "completed" if answers[-1] == "allow" else "failed"})
        chunk(sid, "agent_message_chunk", "Answers: " + ", ".join(answers) + ".")
        return finish(sid, session, "end_turn")

    # "context <tokens>": the context grows to that, reported as Claude's
    # adapter does (the plan's use, then the result's cost).
    # "plan SESSION WEEK [TOKENS]": the plan's use (percent) reported from now
    # on, and at once with the context as it is (or grown to TOKENS).
    if text.startswith("plan "):
        PLAN[:] = [int(n) / 100 for n in text.split()[1:3]]
        if len(text.split()) > 3:
            session["used"] = int(text.split()[3])
        update(sid, claude_usage(session.get("used", 0)))
        chunk(sid, "agent_message_chunk", f"The plan is at {text.split()[1]}% and {text.split()[2]}%.")
        return finish(sid, session, "end_turn")
    if text.startswith("context "):
        used = int(text.split()[1])
        session["used"] = used
        if ANTIGRAVITY_TOOLS:
            update(sid, {"sessionUpdate": "usage_update", "used": used, "size": 1048576})
            chunk(sid, "agent_message_chunk", f"The context is at {used} tokens.")
        else:
            update(sid, claude_usage(used))
            chunk(sid, "agent_message_chunk", f"The context is at {used} tokens.")
            update(sid, claude_usage(used, cost=1.25, plan=False), record=False)
        return finish(sid, session, "end_turn")
    # "tokens READ COMMAND PICTURES COST [THOUGHT]" (TASKLIST item 65): a turn as
    # Claude's adapter reports it, for the app's token log: a Read whose
    # result comes as rawOutput (and as content, the same text: counted
    # once) and a subagent's search with it, a command whose output comes
    # as terminal output (all, then a delta), PICTURES screenshots of 1500x1000 (2000 tokens each), the
    # running cost grown by COST, and the result's real counts by model (plus
    # thoughtTokens in usage when THOUGHT is given).
    if text.startswith("tokens "):
        parts = text.split()
        read, command, pictures = (int(n) for n in parts[1:4])
        TOKENS_COST[0] += float(parts[4])
        thought = int(parts[5]) if len(parts) > 5 else None
        if read:
            if ANTIGRAVITY_TOOLS:
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "name": "read_file", "title": "File notes.md",
                             "kind": "read", "status": "in_progress", "rawInput": {"Path": os.path.join(cwd, "notes.md")}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1), "name": "read_file", "status": "completed",
                             "rawOutput": "r" * read,
                             "content": [{"type": "content", "content": {"type": "text", "text": "r" * read}}]})
            else:
                meta = {"claudeCode": {"toolName": "Read"}}
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": "Read notes.md", "kind": "read",
                             "status": "pending", "_meta": meta, "rawInput": {"file_path": os.path.join(cwd, "notes.md")}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1), "status": "completed", "_meta": meta,
                             "rawOutput": "r" * read,
                             "content": [{"type": "content", "content": {"type": "text", "text": "r" * read}}]})
                # A subagent's search: in its own context, not the chat's.
                meta = {"claudeCode": {"toolName": "Grep", "parentToolUseId": "toolu_parent"}}
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(9), "title": "grep", "kind": "search",
                             "status": "pending", "_meta": meta, "rawInput": {"pattern": "x"}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(9), "status": "completed", "_meta": meta,
                             "rawOutput": "g" * 300})
        if command:
            if ANTIGRAVITY_TOOLS:
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(2), "name": "run_command", "title": "make",
                             "kind": "execute", "status": "in_progress", "rawInput": {"CommandLine": "make"}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "name": "run_command", "status": "completed",
                             "rawInput": {"CommandLine": "make"}, "rawOutput": {"output": "c" * command, "exit_code": 0}})
            else:
                meta = {"claudeCode": {"toolName": "Bash"}}
                half = command // 2
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(2), "title": "make", "kind": "execute",
                             "status": "in_progress", "_meta": meta, "rawInput": {"command": "make"}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2),
                             "_meta": {"terminal_output": {"terminal_id": t(2), "data": "c" * half}}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2),
                             "_meta": {"terminal_output_delta": {"terminal_id": t(2), "data": "c" * (command - half)}}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "completed", "_meta": meta})
        for n in range(pictures):
            if ANTIGRAVITY_TOOLS:
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(3 + n), "name": "mcp_plasmallm_screenshot",
                             "title": "Run mcp_plasmallm_screenshot", "kind": "other", "status": "in_progress", "rawInput": {}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(3 + n), "name": "mcp_plasmallm_screenshot",
                             "status": "completed",
                             "rawOutput": [{"type": "image", "source": {"type": "base64", "media_type": "image/png",
                                                                        "data": blank_png(1500, 1000)}}]})
            else:
                meta = {"claudeCode": {"toolName": "mcp__plasmallm__screenshot"}}
                update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(3 + n), "title": "screenshot", "kind": "other",
                             "status": "pending", "_meta": meta, "rawInput": {}})
                update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(3 + n), "status": "completed", "_meta": meta,
                             "rawOutput": [{"type": "image", "source": {"type": "base64", "media_type": "image/png",
                                                                        "data": blank_png(1500, 1000)}}]})
        session["used"] = 50000
        if ANTIGRAVITY_TOOLS:
            update(sid, {"sessionUpdate": "usage_update", "used": 50000, "size": 1048576}, record=False)
        else:
            update(sid, claude_usage(50000, cost=TOKENS_COST[0], plan=False), record=False)
        chunk(sid, "agent_message_chunk", "Counted.")
        main = {"inputTokens": 10, "outputTokens": 500, "cachedReadTokens": 20000, "cachedWriteTokens": 3000}
        if thought is not None:
            main["thoughtTokens"] = thought
        helper = {"inputTokens": 40, "outputTokens": 8, "cachedReadTokens": 0, "cachedWriteTokens": 0}
        result = finish(sid, session, "end_turn")
        result["usage"] = dict(main, totalTokens=sum(main.values()))

        # As claude-agent-acp shapes `_meta.quota` (like codex-acp's): cache
        # reads are cachedInputTokens there.
        def quota(counts):
            return {"totalTokens": sum(counts.values()), "inputTokens": counts["inputTokens"],
                    "cachedInputTokens": counts["cachedReadTokens"], "cachedWriteTokens": counts["cachedWriteTokens"],
                    "outputTokens": counts["outputTokens"], "reasoningOutputTokens": 0}
        result["_meta"] = {"quota": {"token_count": quota(main), "model_usage": [
            {"model": "claude-opus-5-5", "token_count": quota(main)}, {"model": "claude-haiku-4-5", "token_count": quota(helper)}]}}
        return result
    # "autocompact": Claude compacting by itself in the middle of a turn.
    if text == "autocompact":
        compaction(sid, t(1), "automatic", 367120, 18500)
        session["used"] = 18500
        chunk(sid, "agent_message_chunk", "Carrying on after compacting.")
        return finish(sid, session, "end_turn")

    # "paint": three tools of 1.5 s each, for the pixel people's `art`: an edit
    # of image.py (not art), a picture written (art), and a picture tool whose
    # kind says nothing (art). Phone_test checks what the devices are told.
    if text == "paint":
        calls = [("Edit image.py", "edit", os.path.join(cwd, "image.py")),
                 ("Write sprite.png", "edit", os.path.join(cwd, "sprite.png")),
                 ("mcp__studio__generate_image", "other", None)]
        for n, (title, kind, path) in enumerate(calls, start=1):
            call = {"sessionUpdate": "tool_call", "toolCallId": t(n), "title": title, "kind": kind, "status": "in_progress",
                    "rawInput": {"file_path": path} if path else {"prompt": "a cat"}}
            if path:
                call["locations"] = [{"path": path}]
            update(sid, call)
            time.sleep(1.5)
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(n), "status": "completed"})
        chunk(sid, "agent_message_chunk", "Painted.")
        return finish(sid, session, "end_turn")

    # "which options": the chat's model, effort and fast mode as the turn
    # sees them (options_test.py: saved picks are set before the first prompt).
    if text == "which options":
        options = {o["id"]: o["currentValue"] for o in session_options.get(sid, fresh_options())}
        chunk(sid, "agent_message_chunk", f"Options: model {options['model']}, effort {options['effort']}, "
                                          f"fast {'on' if options['fast'] else 'off'}.")
        return finish(sid, session, "end_turn")

    # "say <text>": a reply of just that text, e.g. one long enough to reach
    # the chat's edge (where a message's copy button sits).
    if text.startswith("say "):
        chunk(sid, "agent_message_chunk", text[len("say "):])
        return finish(sid, session, "end_turn")

    # "bash <command>": a command as Claude's adapter sends it: the tool_call
    # with no input, which updates then fill in (twice). Only the first text
    # block, so a note the app adds isn't run.
    # "ag-activity": short Antigravity-shaped tool calls (top-level `name`, no
    # `_meta.claudeCode`), so activity / activityDetail can be checked.
    if text == "ag-activity" or text.startswith("ag-activity "):
        calls = [
            ("mcp_tablet_tap", "Run mcp_tablet_tap", "other"),
            ("mcp_plasmallm_note_send", "Run mcp_plasmallm_note_send", "other"),
            ("mcp_plasmallm_pixel_person", "Run mcp_plasmallm_pixel_person", "other"),
            ("invoke_subagent", "Run invoke_subagent", "other"),
        ]
        for n, (name, title, kind) in enumerate(calls, start=1):
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(n), "name": name, "title": title, "kind": kind,
                         "status": "in_progress", "rawInput": {}})
            time.sleep(0.15)
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(n), "name": name, "status": "completed"})
        chunk(sid, "agent_message_chunk", "Activity checked.")
        return finish(sid, session, "end_turn")

    # "bash <command>": a command as Claude's adapter (or Antigravity) sends it.
    if text.startswith("bash "):
        command = next(b["text"] for b in prompt if b.get("type") == "text")[len("bash "):]
        cid = t(1)
        if ANTIGRAVITY_TOOLS:
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": cid, "name": "run_command", "title": command,
                         "kind": "execute", "status": "in_progress", "rawInput": {"CommandLine": command}})
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": cid, "name": "run_command", "title": command,
                         "kind": "execute", "status": "completed", "rawInput": {"CommandLine": command},
                         "rawOutput": {"output": "ok\n", "exit_code": 0}})
        else:
            meta = {"claudeCode": {"toolName": "Bash"}}
            update(sid, {"_meta": {**meta, "terminal_info": {"terminal_id": cid}}, "toolCallId": cid, "sessionUpdate": "tool_call",
                         "rawInput": {}, "status": "pending", "title": "Terminal", "kind": "execute", "name": "Bash",
                         "content": [{"type": "terminal", "terminalId": cid}]})
            update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "rawInput": {"command": command},
                         "title": command})
            update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update",
                         "rawInput": {"command": command, "description": "A command"}})
            update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed"})
        chunk(sid, "agent_message_chunk", "Ran it.")
        return finish(sid, session, "end_turn")

    # "multiline": a command of several lines, whose card title must stay on
    # its one line (markdown_test.qml checks the label).
    if text == "multiline":
        command = ("cd ~/src/tabLauncher; E=emulator-5554; adb -s $E shell input keyevent KEYCODE_BACK;\n"
                   "sleep 1; adb -s $E exec-out screencap -p > /tmp/shot.png")
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": command, "kind": "execute",
                     "status": "in_progress", "rawInput": {"command": command}})
        chunk(sid, "agent_message_chunk", "Running a command of two lines.")
        return finish(sid, session, "end_turn")

    # "progress {json}": a call to a progress-bar mod's tool (like
    # godot-progress), or Antigravity's update_steps when --antigravity-tools is on.
    progress_lines = [line[9:].strip() for line in text.splitlines() if line.startswith("progress ")]
    if progress_lines:
        for n, args in enumerate(progress_lines, 1):
            cid = t(100 + n)
            raw = json.loads(args)
            if ANTIGRAVITY_TOOLS:
                structured = isinstance(raw.get("steps"), list) and raw["steps"] and isinstance(raw["steps"][0], dict)
                tool = "update_steps" if structured else "mcp_godot-progress_progress"
                update(sid, {"toolCallId": cid, "sessionUpdate": "tool_call", "name": tool, "rawInput": raw,
                             "status": "in_progress", "title": f"Run {tool}", "kind": "other"})
                update(sid, {"toolCallId": cid, "sessionUpdate": "tool_call_update", "name": tool, "rawInput": raw,
                             "status": "completed"})
            else:
                update(sid, {"_meta": {"claudeCode": {"toolName": "mcp__godot-progress__progress"}}, "toolCallId": cid,
                             "sessionUpdate": "tool_call", "rawInput": raw, "status": "pending",
                             "title": "mcp__godot-progress__progress", "kind": "other", "content": []})
                update(sid, {"toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed",
                             "content": [{"type": "content", "content": {"type": "text", "text": "Shown."}}]})
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")

    # "app KIND TOOL {...}": a tool of an app on a device (companion protocol
    # 34), on the MCP server named KIND; "app& " lines run side by side, each
    # 0.3 s after the last.
    app_lines = [line for line in text.splitlines() if line.startswith(("app ", "app& "))]
    if app_lines:
        threads = []
        for n, line in enumerate(app_lines, 1):
            together, kind, rest = line.split(" ", 2)
            name, _, args = rest.strip().partition(" ")
            call = (sid, t(n), name, json.loads(args) if args.strip() else {}, kind, "claude", True)
            if together == "app&":
                threads.append(threading.Thread(target=call_client_tool, args=call))
                threads[-1].start()
                time.sleep(0.3)
            else:
                call_client_tool(*call)
        for thread in threads:
            thread.join()
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")

    # "tablet~": asked for as Antigravity asks (no Claude _meta, "Run mcp_tablet_tap").
    tablet_lines = [line for line in text.splitlines() if line.startswith(("tablet ", "tablet& ", "tablet~ "))]
    if tablet_lines:
        tablet_lines = [line for line in text.splitlines() if line.startswith(("tablet ", "tablet& ", "tablet~ ", "tool "))]
        threads = []
        for n, line in enumerate(tablet_lines, 1):
            together, _, rest = line.partition(" ")
            name, _, args = rest.strip().partition(" ")
            call = (sid, t(n), name, json.loads(args) if args.strip() else {}, "tablet" if together != "tool" else "plasmallm",
                    "antigravity" if together == "tablet~" else "claude")
            if together == "tablet&":
                threads.append(threading.Thread(target=call_client_tool, args=call))
                threads[-1].start()
                time.sleep(0.3)
            else:
                call_client_tool(*call)
        for thread in threads:
            thread.join()
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")

    # A note from another tab's agent (Plasma LLM's note_send): read; one
    # saying "ping" is answered with "ping", so two mocks keep it going.
    note = re.match(r"\[Notes? from ([^\]]+)\] ", text)
    if note:
        sender = note.group(1).split(", ")[0]
        body = text.split("\n\n", 1)[1] if "\n\n" in text else ""
        chunk(sid, "agent_message_chunk", f"Read the note from {sender}.")
        last = body.strip().splitlines()[-1] if body.strip() else ""
        if last.strip() == "ping":
            call_client_tool(sid, t(1), "note_send", {"to": sender, "text": "ping"})
        return finish(sid, session, "end_turn")

    # "tool? name {...}" also says in the chat which tools the server offers,
    # and an error's text; "tool! name {...}" also the server's instructions.
    # "fswrite PATH TEXT" writes a file of the project
    # through the client (fs/write_text_file, as an edit does), "touch PATH
    # TEXT" straight to the disk, as a command would, which the client
    # doesn't hear of ("\\n" in TEXT for a line break). "wait SECONDS"
    # pauses, e.g. so the app has read what a turn starts with. "edit PATH
    # TEXT" writes it as Claude's Edit does: a tool call with its diff. "run
    # COMMAND" is a command as Claude's adapter sends it (not run).
    tool_lines = [line for line in text.splitlines() if line.startswith(("tool ", "tool? ", "tool! ", "fswrite ", "touch ", "wait ", "edit ", "run "))]
    if tool_lines:
        for n, line in enumerate(tool_lines, 1):
            how, _, rest = line.partition(" ")
            name, _, args = rest.strip().partition(" ")
            if how == "wait":
                time.sleep(float(name))
                continue
            if how == "run":
                command, cid, meta = rest.strip(), t(n), {"claudeCode": {"toolName": "Bash"}}
                update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call", "rawInput": {}, "status": "pending",
                             "title": "Terminal", "kind": "execute"})
                update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "rawInput": {"command": command},
                             "title": command})
                update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed"})
                continue
            if how == "edit":
                path, new, cid = os.path.join(session.get("cwd") or os.getcwd(), name), args.replace("\\n", "\n") + "\n", t(n)
                old = open(path).read() if os.path.exists(path) else None
                with open(path, "w") as f:
                    f.write(new)
                update(sid, {"_meta": {"claudeCode": {"toolName": "Edit"}}, "toolCallId": cid, "sessionUpdate": "tool_call",
                             "title": f"Edit {name}", "kind": "edit", "status": "in_progress", "rawInput": {"file_path": path},
                             "locations": [{"path": path}]})
                update(sid, {"toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed",
                             "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
                continue
            args = args.replace("\\n", "\n") if how in ("fswrite", "touch") else args
            if how in ("fswrite", "touch"):
                path = os.path.join(session.get("cwd") or os.getcwd(), name)
                if how == "fswrite":
                    request("fs/write_text_file", {"sessionId": sid, "path": path, "content": args + "\n"})
                else:
                    with open(path, "w") as f:
                        f.write(args + "\n")
                continue
            call_client_tool(sid, t(n), name, json.loads(args) if args.strip() else {}, "plasmallm" if how in ("tool?", "tool!") else None,
                             show_instructions=how == "tool!")
        chunk(sid, "agent_message_chunk", "Done.")
        return finish(sid, session, "end_turn")

    if os.environ.get("MOCK_DEMO"):
        return demo_turn(sid, session, cwd, t)

    chunk(sid, "agent_thought_chunk", "The user wants a demo. ")
    chunk(sid, "agent_thought_chunk", "I'll read a file, edit one and run a command.")

    guide = "yes" if session.get("guide") else "no"
    for piece in ["Sure! Here is ", "a **plan** and some code:\n\n", "```python\n", "def greet(name):\n",
                  "    return f\"Hello, {name}!\"\n", "```\n\n",
                  f"Your prompt had blocks: `{', '.join(kinds)}`. Guide received: {guide}. Turn {turn}.\n"]:
        chunk(sid, "agent_message_chunk", piece)

    entries = [
        {"content": "Read the README", "priority": "high", "status": "in_progress"},
        {"content": "Update hello.py", "priority": "medium", "status": "pending"},
        {"content": "Run the script", "priority": "low", "status": "pending"},
    ]
    update(sid, {"sessionUpdate": "plan", "entries": entries})

    readme = os.path.join(cwd, "README.md")
    update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": "Read README.md", "kind": "read",
                 "status": "in_progress", "locations": [{"path": readme, "line": 1}], "rawInput": {"file_path": readme}})
    content = read_file(sid, readme)
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1), "status": "completed",
                 "content": [{"type": "content", "content": {"type": "text", "text": "```\n" + content[:200] + "\n```"}}]})
    chunk(sid, "agent_message_chunk", f"\n\nThe README has {len(content.splitlines())} lines.\n")

    entries[0]["status"] = "completed"
    entries[1]["status"] = "in_progress"
    update(sid, {"sessionUpdate": "plan", "entries": entries})

    hello = os.path.join(cwd, "hello.py")
    old = open(hello).read() if os.path.exists(hello) else None
    new = (old or "") + f"\n\ndef farewell_{turn}(name):\n    return f\"Goodbye, {{name}}!\"\n"
    update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(2), "title": "Edit hello.py", "kind": "edit",
                 "status": "pending", "locations": [{"path": hello}],
                 "content": [{"type": "diff", "path": hello, "oldText": old, "newText": new}],
                 "rawInput": {"file_path": hello}})
    perm = request("session/request_permission", {
        "sessionId": sid,
        "toolCall": {"toolCallId": t(2), "title": "Edit hello.py", "kind": "edit"},
        "options": [
            {"optionId": "allow", "name": "Allow", "kind": "allow_once"},
            {"optionId": "allow-always", "name": "Always allow edits", "kind": "allow_always"},
            {"optionId": "reject", "name": "Reject", "kind": "reject_once"},
        ],
    })
    outcome = perm.get("result", {}).get("outcome", {})
    if outcome.get("outcome") == "cancelled" or cancelled:
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "failed"})
        return finish(sid, session, "cancelled")
    if outcome.get("optionId", "").startswith("allow"):
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "in_progress"})
        time.sleep(0.3)
        write_file(sid, hello, new)
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "completed"})
    else:
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(2), "status": "failed",
                     "content": [{"type": "content", "content": {"type": "text", "text": "The user rejected this edit."}}]})

    entries[1]["status"] = "completed"
    entries[2]["status"] = "in_progress"
    update(sid, {"sessionUpdate": "plan", "entries": entries})

    update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(3), "title": "python3 hello.py", "kind": "execute",
                 "status": "in_progress", "rawInput": {"command": "python3 hello.py"},
                 "_meta": {"terminal_info": {"terminal_id": t(3)}}})
    time.sleep(float(os.environ.get("MOCK_COMMAND_SECONDS", "0.1")))
    output = "\x1b[32mHello, world!\x1b[0m\n" + "".join(f"line {i}\n" for i in range(1, 21))
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(3), "status": "completed",
                 "content": [{"type": "terminal", "terminalId": t(3)}],
                 "_meta": {"terminal_info": {"terminal_id": t(3)},
                           "terminal_output": {"terminal_id": t(3), "data": output},
                           "terminal_exit": {"terminal_id": t(3), "exit_code": 0, "signal": None}}})

    entries[2]["status"] = "completed"
    update(sid, {"sessionUpdate": "plan", "entries": entries})
    update(sid, {"sessionUpdate": "usage_update", "used": 42000 * turn, "size": 200000,
                 "cost": {"amount": 0.12 * turn, "currency": "USD"}})
    update(sid, {"sessionUpdate": "session_info_update", "title": session["title"]})
    image = os.path.join(cwd, "assets", "icon.png")
    if os.path.exists(image):
        chunk(sid, "agent_message_chunk", "\nHere is the project's icon: `assets/icon.png`.")
    chunk(sid, "agent_message_chunk", "\nAll done. See [the docs](https://agentclientprotocol.com).")
    return finish(sid, session, "end_turn")


# MOCK_DEMO=1: a tidy turn for the README's screenshots, on the weather-cli
# project scripts/readme_screenshots.sh makes: a plan, a read, three edits
# and the tests passing. Each edit: file, the text it replaces, the new text.
DEMO_EDITS = [
    ("weather.py",
     'def report(city):\n    days = FORECAST[city]\n    return "\\n".join(f"{day}: {temp} °C" for day, temp in days)\n',
     'def to_units(celsius, units="c"):\n    """A temperature in Celsius, shown in the units asked for."""\n    if units == "f":\n'
     '        return f"{round(celsius * 9 / 5 + 32)} °F"\n    return f"{celsius} °C"\n\n\n'
     'def report(city, units="c"):\n    days = FORECAST[city]\n'
     '    return "\\n".join(f"{day}: {to_units(temp, units)}" for day, temp in days)\n'),
    ("weather.py",
     '    args = parser.parse_args()\n    print(report(args.city))\n',
     '    parser.add_argument("--units", choices=["c", "f"], default="c",\n'
     '                        help="c for Celsius (the default), f for Fahrenheit")\n'
     '    args = parser.parse_args()\n    print(report(args.city, args.units))\n'),
    ("tests/test_weather.py",
     'def test_three_days():\n    assert len(report("Oslo").splitlines()) == 3\n',
     'def test_three_days():\n    assert len(report("Oslo").splitlines()) == 3\n\n\n'
     'def test_fahrenheit():\n    assert report("Lisbon", "f").splitlines()[1] == "Tue: 68 °F"\n'),
]


def demo_turn(sid, session, cwd, t):
    say = lambda text: chunk(sid, "agent_message_chunk", text)
    chunk(sid, "agent_thought_chunk", "Fahrenheit as an option, with Celsius staying the default. ")
    chunk(sid, "agent_thought_chunk", "One conversion helper keeps every line of the report the same, then a test for it.")
    entries = [{"content": c, "priority": "medium", "status": "pending"}
               for c in ("Read weather.py", "Add --units and one conversion helper", "Add a Fahrenheit test", "Run the tests")]

    def step(n):
        for i, entry in enumerate(entries):
            entry["status"] = "completed" if i < n else "in_progress" if i == n else "pending"
        update(sid, {"sessionUpdate": "plan", "entries": entries})

    step(0)
    path = os.path.join(cwd, "weather.py")
    update(sid, {"sessionUpdate": "tool_call", "toolCallId": t(1), "title": "Read weather.py", "kind": "read", "status": "in_progress",
                 "locations": [{"path": path, "line": 1}], "rawInput": {"file_path": path},
                 "_meta": {"claudeCode": {"toolName": "Read"}}})
    content = read_file(sid, path)
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": t(1), "status": "completed",
                 "content": [{"type": "content", "content": {"type": "text", "text": "```\n" + content + "```"}}]})
    say("Temperatures are formatted in one place, `report()`, so a helper there and a flag in `main()` are enough.\n\n")
    step(1)
    for n, (name, old, new) in enumerate(DEMO_EDITS, 2):
        if name.startswith("tests/"):
            step(2)
        path, cid = os.path.join(cwd, name), t(n)
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": cid, "title": f"Edit {name}", "kind": "edit", "status": "in_progress",
                     "locations": [{"path": path}], "rawInput": {"file_path": path, "old_string": old, "new_string": new},
                     "_meta": {"claudeCode": {"toolName": "Edit"}}})
        with open(path) as f:
            text = f.read()
        write_file(sid, path, text.replace(old, new, 1))
        time.sleep(0.2)
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": cid, "status": "completed",
                     "content": [{"type": "diff", "path": path, "oldText": old, "newText": new}]})
    step(3)
    cid, command = t(9), "python3 -m pytest -q"
    meta = {"claudeCode": {"toolName": "Bash"}, "terminal_info": {"terminal_id": cid}}
    update(sid, {"sessionUpdate": "tool_call", "toolCallId": cid, "title": command, "kind": "execute", "status": "in_progress",
                 "rawInput": {"command": command, "description": "Run the tests"}, "_meta": meta})
    time.sleep(0.4)
    output = ("....                                                                     [100%]\n"
              "\x1b[32m\x1b[1m4 passed\x1b[0m\x1b[32m in 0.02s\x1b[0m\n")
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": cid, "status": "completed",
                 "content": [{"type": "terminal", "terminalId": cid}],
                 "_meta": {**meta, "terminal_output": {"terminal_id": cid, "data": output},
                           "terminal_exit": {"terminal_id": cid, "exit_code": 0, "signal": None}}})
    step(len(entries))
    update(sid, {"sessionUpdate": "usage_update", "used": 31840, "size": 1000000, "cost": {"amount": 0.21, "currency": "USD"}})
    update(sid, {"sessionUpdate": "session_info_update", "title": "Fahrenheit option"})
    session["title"] = "Fahrenheit option"
    say("Done: `python3 weather.py Lisbon --units f` shows the forecast in Fahrenheit, and Celsius stays the default.\n\n"
        "- **weather.py**: a `--units` option (`c` or `f`) and one helper, `to_units()`, that every line of the report goes through.\n"
        "- **tests/test_weather.py**: a test that 20 °C in Lisbon shows as 68 °F.\n\n"
        "All 4 tests pass.")
    return finish(sid, session, "end_turn")


class StdioMcp:
    """A stdio MCP server the client gave (no "type", a command): started once, then one JSON line each way.
    Requests get ids of its own, as concurrent calls share it."""

    def __init__(self, server):
        env = dict(os.environ, **{e["name"]: e["value"] for e in server.get("env") or []})
        self.proc = subprocess.Popen([server["command"], *(server.get("args") or [])], env=env,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.lock = threading.Lock()
        self.pending = {}  # our id -> [Event, response]
        self.next = 1
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.proc.stdout:
            try:
                message = json.loads(line)
            except ValueError:  # not a message: skipped, so the next answers still arrive
                continue
            slot = self.pending.pop(message.get("id"), None)
            if slot:
                slot[1] = message
                slot[0].set()

    def request(self, message):
        with self.lock:
            slot = None
            if "id" in message:
                slot = [threading.Event(), None]
                self.pending[self.next] = slot
                message = {**message, "id": self.next}
                self.next += 1
            self.proc.stdin.write(json.dumps(message).encode() + b"\n")
            self.proc.stdin.flush()
        if slot is None:
            return "stdio", None
        if not slot[0].wait(60):
            return "stdio", None
        return "stdio", slot[1]


stdio_mcp = {}  # (session id, server name) -> StdioMcp


def mcp_request(server, message, sid=None):
    """Sends one JSON-RPC message to an MCP server, over HTTP or stdio; returns (status, parsed body or None)."""
    if "command" in server:
        key = (sid, server["name"])
        if key not in stdio_mcp or stdio_mcp[key].proc.poll() is not None:
            try:
                stdio_mcp[key] = StdioMcp(server)
            except OSError:  # its command isn't there
                return "stdio", None
        status, response = stdio_mcp[key].request(message)
        if response is not None and "id" in message:
            response = {**response, "id": message["id"]}
        return status, response
    headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    for h in server.get("headers") or []:
        headers[h["name"]] = h["value"]
    req = urllib.request.Request(server["url"], data=json.dumps(message).encode(), headers=headers, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            status, body = resp.status, resp.read()
    except urllib.error.HTTPError as e:
        return e.code, None
    except OSError:  # no server there, or a timeout
        return None, None
    try:
        return status, (json.loads(body) if body else None)
    except ValueError:  # not JSON
        return status, None


def no_answer(status):
    """Why an MCP request has no answer, for the chat."""
    return "no answer" + (" over stdio" if status == "stdio" else f" (HTTP {status})" if status else " (no connection)")


def mcp_selftest(server):
    """Requests the server must refuse; writes the HTTP statuses to stderr."""
    import http.client
    import urllib.parse
    url = urllib.parse.urlparse(server["url"])
    auth = {h["name"]: h["value"] for h in server.get("headers") or []}
    body = json.dumps({"jsonrpc": "2.0", "id": 9, "method": "ping"})

    def status(method, path, headers, data=None):
        conn = http.client.HTTPConnection(url.hostname, url.port, timeout=10)
        conn.request(method, path, body=data, headers=headers)
        resp = conn.getresponse()
        resp.read()
        conn.close()
        return resp.status

    results = {
        "no token": status("POST", url.path, {"Content-Type": "application/json"}, body),
        "wrong token": status("POST", url.path, {"Authorization": "Bearer nope"}, body),
        "GET": status("GET", url.path, auth),
        "wrong path": status("POST", "/other", auth, body),
        "browser origin": status("POST", url.path, {**auth, "Origin": "http://example.com"}, body),
        "ping": status("POST", url.path, {**auth, "Content-Type": "application/json"}, body),
    }
    sys.stderr.write("mock agent: MCP selftest " + json.dumps(results) + "\n")
    sys.stderr.flush()


def call_client_tool(sid, tool_id, name, args, server_name=None, style="claude", show_instructions=False, threaded=False):
    """Calls a tool on the client's MCP server, shown as a tool call like Claude's adapter does
    (with show_instructions, the server's instructions said in the chat first)."""
    # An agent without HTTP takes only the stdio servers (no "type", as ACP has them).
    servers = [s for s in mcp_servers.get(sid, []) if (s.get("type") == "http" if HTTP_MCP else "command" in s)
               and (server_name is None or s.get("name") == server_name)]
    if not servers:
        chunk(sid, "agent_message_chunk", f"The client gave me no {'HTTP' if HTTP_MCP else 'stdio'} MCP server {server_name or ''}.\n")
        return
    server = servers[0]
    # A server that fails or doesn't answer is said in the chat, and the turn goes on, as Claude Code does.
    init_status, init = mcp_request(server, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
        "protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "mock-agent", "version": "0"}}}, sid)
    if not init or "result" not in init:
        chunk(sid, "agent_message_chunk", f"The MCP server {server['name']} didn't start: {no_answer(init_status)}.\n")
        return
    status, _ = mcp_request(server, {"jsonrpc": "2.0", "method": "notifications/initialized"}, sid)
    list_status, listed = mcp_request(server, {"jsonrpc": "2.0", "id": 2, "method": "tools/list"}, sid)
    if not listed or "result" not in listed:
        chunk(sid, "agent_message_chunk", f"The MCP server {server['name']} gave no tools: {no_answer(list_status)}.\n")
        return
    names = [tool["name"] for tool in listed["result"]["tools"]]
    via = f"HTTP {status}" if status != "stdio" else "stdio"
    sys.stderr.write(f"mock agent: MCP server {init['result']['serverInfo']['name']} "
                     f"(notification -> {via}), tools: {', '.join(names)}\n")
    sys.stderr.flush()
    if os.environ.get("MOCK_MCP_SELFTEST") and status != "stdio":
        mcp_selftest(server)
    if server_name:  # so tests can see the list in the chat
        chunk(sid, "agent_message_chunk", f"\n({server_name} tools: {', '.join(names)})\n")
    if show_instructions:
        chunk(sid, "agent_message_chunk", f"\n({server_name} instructions: {init['result'].get('instructions', '')})\n")
    if ANTIGRAVITY_TOOLS and style == "claude":
        style = "antigravity"
    tool_name = f"mcp__{server['name']}__{name}" if style == "claude" else f"mcp_{server['name']}_{name}"
    # MOCK_ASK_APP_TOOLS=1: asks for the app's own tools too, as Claude's adapter does in Manual mode.
    # A busy turn's thread can't wait for the answer: the main loop reads it.
    asks = not threaded and ((server["name"] == "tablet" and name in TABLET_ACTIONS)
                             or (server["name"] == "plasmallm" and bool(os.environ.get("MOCK_ASK_APP_TOOLS"))))
    if style == "claude":
        claude_meta = {"claudeCode": {"toolName": tool_name}}
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": tool_id, "title": tool_name, "_meta": claude_meta,
                     "kind": "other", "status": "pending" if asks else "in_progress", "rawInput": args})
    else:
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": tool_id, "name": tool_name, "title": f"Run {tool_name}",
                     "kind": "other", "status": "pending" if asks else "in_progress", "rawInput": args})
    if asks:
        # Like Claude's adapter: the request names the tool and its MCP server. Antigravity's names
        # it "mcp_tablet_tap" (as it was seen on 2026-11-28), without _meta.
        tool_call = ({"toolCallId": tool_id, "title": tool_name, "kind": "other", "rawInput": args,
                      "_meta": {"claudeCode": {"toolName": tool_name, "mcpServer": {"name": server["name"], "source": "dynamic"}}}}
                     if style == "claude" else
                     {"sessionUpdate": "tool_call", "toolCallId": tool_id, "name": f"mcp_{server['name']}_{name}", "args": args,
                      "status": "pending", "kind": "other", "title": f"Run mcp_{server['name']}_{name}", "rawInput": args})
        # Claude's adapter also offers "Always Allow"; Antigravity only Allow and Deny.
        always = [{"optionId": "allow_always", "name": "Always Allow", "kind": "allow_always"}] if style == "claude" else []
        perm = request("session/request_permission", {
            "sessionId": sid,
            "toolCall": tool_call,
            "options": always + [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                                 {"optionId": "reject" if style == "claude" else "deny",
                                  "name": "Reject" if style == "claude" else "Deny", "kind": "reject_once"}],
        })
        if not perm.get("result", {}).get("outcome", {}).get("optionId", "").startswith("allow"):
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tool_id, "status": "failed"})
            chunk(sid, "agent_message_chunk", f"\n`{name}` wasn't allowed.\n")
            return
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tool_id, "status": "in_progress"})
    # Claude Code sends its tool use id (the ACP tool call id) in _meta.
    call_status, response = mcp_request(server, {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                                                 "params": {"name": name, "arguments": args,
                                                            "_meta": {"claudecode/toolUseId": tool_id}}}, sid)
    if not response:
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tool_id, "status": "failed", "content": [
            {"type": "content", "content": {"type": "text", "text": no_answer(call_status)}}]})
        chunk(sid, "agent_message_chunk", f"\n`{name}` failed: {no_answer(call_status)}.\n")
        return
    if "error" in response:
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tool_id, "status": "failed", "content": [
            {"type": "content", "content": {"type": "text", "text": response["error"]["message"]}}]})
        if server_name:
            chunk(sid, "agent_message_chunk", f"\n`{name}` failed ({response['error']['code']}): {response['error']['message']}\n")
        return
    result = response["result"]
    content = []
    for block in result.get("content", []):
        if block["type"] == "image":
            content.append({"type": "content", "content": {"type": "image", "data": block["data"], "mimeType": block["mimeType"]}})
        elif block["type"] == "text":
            content.append({"type": "content", "content": {"type": "text", "text": block["text"]}})
    update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tool_id,
                 "status": "failed" if result.get("isError") else "completed", "content": content})
    # Echo text results (cut) so tests can read them in the transcript; the
    # test window's whole, as its tests read its JSON.
    for block in result.get("content", []):
        if block["type"] == "text":
            text = block["text"] if name.startswith("ui_") else block["text"][:1500]
            chunk(sid, "agent_message_chunk", f"\n`{name}` said: " + text + "\n")


# "busy N": a turn that works for N seconds without asking anything, in a
# thread, so the loop below can take messages into it meanwhile
# (_session/steering, as claude-agent-acp does) and Stop. A folder named in
# MOCK_NO_STEERING (os.pathsep between) gets an agent that can't take them.
busy_turns = {}  # session id -> {"cancel": threading.Event()}
STEERING = "--no-steering" not in sys.argv and os.getcwd() not in [p for p in os.environ.get("MOCK_NO_STEERING", "").split(os.pathsep) if p]


def busy_turn(msg, seconds, context=None):
    global recording
    params = msg["params"]
    sid = params["sessionId"]
    session = store["sessions"].setdefault(sid, {"cwd": os.getcwd(), "title": "", "updates": []})
    mine.add(sid)
    text = prompt_text(params)
    recording = session["updates"]
    recording.append({"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": text}})
    take_reminders(params, session)
    if not session["title"]:
        session["title"] = text
        if TITLE_WHOLE:
            whole = " ".join(b.get("text", "") for b in params.get("prompt") or [] if b.get("type") == "text")
            session["title"] = whole[:80] + "…"
            update(sid, {"sessionUpdate": "session_info_update", "title": session["title"]}, record=False)
    turn = busy_turns[sid]
    chunk(sid, "agent_message_chunk", f"Working for {seconds:g} seconds.\n")
    if context is not None:  # "busy N <tokens>": the context grows to that first
        session["used"] = context
        update(sid, claude_usage(context))
    end = time.monotonic() + seconds
    for n, line in enumerate(text.splitlines()[1:], 1):  # its tools, while it works
        if not turn["cancel"].is_set():
            busy_tool(sid, line.strip(), n)
    while time.monotonic() < end and not turn["cancel"].is_set():
        time.sleep(0.05)
    stop = "cancelled" if turn["cancel"].is_set() else "end_turn"
    if stop == "end_turn":
        chunk(sid, "agent_message_chunk", "Done working.")
    del busy_turns[sid]
    send({"jsonrpc": "2.0", "id": msg["id"], "result": finish(sid, session, stop)})


def busy_tool(sid, line, n):
    """A busy turn's line after the first: "run COMMAND => OUTPUT" a command as Claude's adapter sends it, with
    what it printed ("\\n" for a line break; it isn't run), "tool NAME JSON" one of the client's tools, "read PATH OFFSET LIMIT" Claude's Read, "wait
    SECONDS" a pause, "autocompact" Claude compacting by itself, "usage TOKENS" a request to the model starting or
    ending, "subrun COMMAND" a subagent's command."""
    how, _, rest = line.partition(" ")
    cid = f"busy-{time.monotonic_ns()}-t{n}"
    if how == "wait":
        time.sleep(float(rest))
    elif how == "tool":  # one of the client's, as a "tool" turn calls it
        name, _, args = rest.partition(" ")
        call_client_tool(sid, cid, name, json.loads(args) if args.strip() else {}, None, threaded=True)
    elif how == "autocompact":  # Claude compacting by itself in the middle of the turn
        compaction(sid, cid, "automatic", 367120, 18500)
        store["sessions"][sid]["used"] = 18500
    elif how == "usage":
        update(sid, claude_usage(int(rest)))
    elif how in ("run", "subrun"):
        command, _, output = rest.partition(" => ")
        meta = {"claudeCode": {"toolName": "Bash", **({"parentToolUseId": "toolu_agent"} if how == "subrun" else {})}}
        update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call", "rawInput": {}, "status": "pending",
                     "title": "Terminal", "kind": "execute"})
        update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "rawInput": {"command": command},
                     "title": command})
        if output:
            update(sid, {"_meta": {"claudeCode": {"toolName": "Bash", "toolResponse": {"stdout": output.replace("\\n", "\n"),
                                                                                          "stderr": ""}}},
                         "toolCallId": cid, "sessionUpdate": "tool_call_update"})
        update(sid, {"_meta": meta, "toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed"})
    elif how == "read":
        path, offset, limit = rest.split()
        update(sid, {"_meta": {"claudeCode": {"toolName": "Read"}}, "toolCallId": cid, "sessionUpdate": "tool_call",
                     "title": f"Read {path}", "kind": "read", "status": "pending",
                     "rawInput": {"file_path": path, "offset": int(offset), "limit": int(limit)}})
        update(sid, {"toolCallId": cid, "sessionUpdate": "tool_call_update", "status": "completed"})


def finish(sid, session, stop_reason):
    global recording
    recording = None
    session["updatedAt"] = now_iso()
    save_store(store)
    return {"stopReason": stop_reason}


def prompt_text(params):
    """The prompt's text, without Plasma LLM's new day line and instructions."""
    return " ".join(b.get("text", "") for b in params.get("prompt") or []
                    if b.get("type") == "text" and not b.get("text", "").startswith((NEW_DAY, REMINDER))).strip()


def take_reminders(params, session):
    """Plasma LLM's instructions sent with a first message: saved with the turn, as a real agent
    would (so replays must drop them), and counted as the guide."""
    blocks = [b for b in params.get("prompt") or [] if b.get("type") == "text" and b.get("text", "").startswith(REMINDER)]
    for block in blocks:
        session["updates"].append({"sessionUpdate": "user_message_chunk", "content": block})
        if "You are running inside Plasma LLM" in block["text"]:
            session["guide"] = True



def log_session_meta(method, params):
    """With MOCK_SESSION_META_LOG: what the client starts or reopens a chat
    with (its _meta), one JSON line each."""
    if os.environ.get("MOCK_SESSION_META_LOG"):
        with open(os.environ["MOCK_SESSION_META_LOG"], "a") as f:
            f.write(json.dumps({"method": method, "_meta": params.get("_meta"), "configOptions": params.get("configOptions")}) + "\n")

def handle(msg):
    global cancelled, current, remote_cancelled
    method = msg.get("method")
    mid = msg.get("id")
    params = msg.get("params") or {}
    if method == "initialize":
        send({"jsonrpc": "2.0", "id": mid, "result": {
            "protocolVersion": 1,
            "agentCapabilities": {"loadSession": True, "mcpCapabilities": {"http": HTTP_MCP, "sse": False},
                                  "promptCapabilities": {"image": True, "audio": False, "embeddedContext": True},
                                  "sessionCapabilities": {"close": {}, "list": {}, **({"resume": {}} if RESUME else {}),
                                                          **({"options": {}} if OPTIONS else {}),
                                                          **({"systemPrompt": {"mode": {"override": {}}}} if SYSTEM_PROMPT else {})}},
            "authMethods": [],
            "agentInfo": {"name": AGENT_NAME, "title": AGENT_NAME.replace("-", " ").title(), "version": "0.0.2"},
            **({"_meta": {"steering": {"supported": True}}} if STEERING else {}),
        }})
    elif method == "session/new":
        log_session_meta(method, params)
        sid = "mock-" + uuid.uuid4().hex[:12]
        current = sid
        mine.add(sid)
        mcp_servers[sid] = params.get("mcpServers") or []
        store["sessions"][sid] = {"cwd": params["cwd"], "title": "", "updates": [], "updatedAt": now_iso(),
                                  "guide": bool(params.get("systemPrompt"))}
        if os.environ.get("MOCK_SYSTEM_PROMPT_FILE") and params.get("systemPrompt"):
            with open(os.environ["MOCK_SYSTEM_PROMPT_FILE"], "w") as f:
                f.write("".join(b.get("text", "") for b in params["systemPrompt"].get("content", [])))
        # Like Claude Code, a chat is only saved once it has a message.
        session_options[sid] = fresh_options()
        modes = MODES
        for entry in (params.get("configOptions") or []) if OPTIONS else []:
            if entry.get("configId") == "mode":
                modes = dict(MODES, currentModeId=entry.get("value"))
        send({"jsonrpc": "2.0", "id": mid, "result": {"sessionId": sid, "modes": modes, "configOptions": session_options[sid]}})
        update(sid, {"sessionUpdate": "available_commands_update", "availableCommands": COMMANDS}, record=False)
        if os.environ.get("MOCK_REMOTE_AUTO"):
            # As Claude's adapter 0.119 when Claude Code starts Remote Control with the chat.
            update(sid, {"sessionUpdate": "notice", "severity": "info", "title": "Remote Control connected",
                         "description": "Continue this session from claude.ai/code or the Claude mobile app: "
                                        "https://claude.ai/code/session_mock\nRun /remote-control off to disconnect."}, record=False)
    elif method == "session/load" or (method == "session/resume" and RESUME):
        log_session_meta(method, params)
        sid = params.get("sessionId")
        refresh_store()  # it may be a chat another tab's mock saved since this one started
        session = store["sessions"].get(sid)
        if not session or not session.get("updates"):
            send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32002, "message": "Resource not found",
                                                        "data": {"details": f"No saved session {sid}"}}})
            return
        current = sid
        mine.add(sid)
        mcp_servers[sid] = params.get("mcpServers") or []
        session["guide"] = session.get("guide") or bool(params.get("systemPrompt"))
        for upd in session["updates"] if method == "session/load" else []:
            update(sid, upd, record=False)
            time.sleep(float(os.environ.get("MOCK_REPLAY_DELAY", "0.002")))
        session_options[sid] = fresh_options()
        send({"jsonrpc": "2.0", "id": mid, "result": {"modes": MODES, "configOptions": session_options[sid]}})
        update(sid, {"sessionUpdate": "available_commands_update", "availableCommands": COMMANDS}, record=False)
    elif method == "session/list":
        cwd = None if LIST_ALL_CWDS else params.get("cwd")
        refresh_store()  # with the chats other tabs' mocks saved
        rows = [{"sessionId": sid, "cwd": s["cwd"], "title": s.get("title") or None, "updatedAt": s.get("updatedAt")}
                for sid, s in list(store["sessions"].items())
                if s.get("updates") and (cwd is None or s["cwd"] == cwd) and sid not in LIST_HIDE]
        rows.sort(key=lambda r: r["updatedAt"] or "", reverse=True)
        offset = int((params.get("cursor") or "offset:0").split(":")[1])
        page = rows[offset:offset + PAGE_SIZE]
        result = {"sessions": page}
        if offset + PAGE_SIZE < len(rows):
            result["nextCursor"] = f"offset:{offset + PAGE_SIZE}"
        send({"jsonrpc": "2.0", "id": mid, "result": result})
    elif method == "session/prompt" and prompt_text(params).strip() == "quota":
        # As Claude's adapter 0.119 fails a turn over the plan's limit.
        send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32003, "message": "Quota exceeded", "data": {
            "resetsAt": "2026-12-22T23:30:00Z", "errorKind": "rate_limit", "rateLimit": {"status": "rejected"}}}})
    elif method == "session/prompt" and re.fullmatch(r"busy \d+(\.\d+)?( \d+)?", prompt_text(params).split("\n")[0]):
        busy_turns[params["sessionId"]] = {"cancel": threading.Event()}
        words = prompt_text(params).split("\n")[0].split()
        threading.Thread(target=busy_turn, args=(msg, float(words[1]), int(words[2]) if len(words) > 2 else None),
                         daemon=True).start()
    elif method == "_session/steering" and STEERING:
        sid = params.get("sessionId")
        text = prompt_text(params)
        if sid in busy_turns and not busy_turns[sid]["cancel"].is_set():
            send({"jsonrpc": "2.0", "id": mid, "result": {"outcome": "injected"}})
            # Into the running turn: saved with it, and no echo (as the adapter).
            if recording is not None:
                recording.append({"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": text}})
            chunk(sid, "agent_message_chunk", "\nSteered: " + text + "\n")
        elif ((params.get("_meta") or {}).get("steering") or {}).get("idleBehavior") == "promptRequired":
            send({"jsonrpc": "2.0", "id": mid, "result": {"outcome": "promptRequired", "reason": "noRunningTurn"}})
        else:
            send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32603, "message": "the mock starts no turn of its own"}})
    elif method == "session/prompt":
        result = run_prompt(msg)
        send({"jsonrpc": "2.0", "id": mid, "result": result})
        while pending_remote:
            threading.Thread(target=remote_turn, args=pending_remote.pop(0), daemon=True).start()
    elif method == "session/cancel":
        cancelled = True
        remote_cancelled = True
        if params.get("sessionId") in busy_turns:
            busy_turns[params["sessionId"]]["cancel"].set()
    elif method in ("session/set_mode", "session/set_config_option") and REFUSE_NEXT_MODE[0] and (
            method == "session/set_mode" or params.get("configId") == "mode"):
        REFUSE_NEXT_MODE[0] = False
        send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32000, "message": "The mode can't be changed now."}})
    elif method == "session/set_mode":
        send({"jsonrpc": "2.0", "id": mid, "result": {}})
        update(params["sessionId"], {"sessionUpdate": "current_mode_update", "currentModeId": params["modeId"]},
               record=False)
    elif method == "session/set_config_option":
        options = session_options.setdefault(params.get("sessionId"), fresh_options())
        for option in options:
            if option["id"] == params["configId"]:
                option["currentValue"] = params["value"]
        fit_effort(options)
        send({"jsonrpc": "2.0", "id": mid, "result": {"configOptions": options}})
    elif method == "session/close":
        send({"jsonrpc": "2.0", "id": mid, "result": {}})
    elif mid is not None and method is not None:
        send({"jsonrpc": "2.0", "id": mid, "error": {"code": -32601, "message": f"unknown method {method}"}})


def main():
    sys.stderr.write(f"mock agent ready (store: {STORE_PATH})\n")
    sys.stderr.flush()
    while True:
        handle(read_message())


if __name__ == "__main__":
    main()
