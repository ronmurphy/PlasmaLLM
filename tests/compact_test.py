#!/usr/bin/env python3
"""Headless test of compacting the chat earlier (TASKLIST item 33): after a
turn that leaves the context past the setting (250K by default), Plasma LLM
sends the agent /compact with the user's instructions, as a turn of its own
with no message in the chat or on devices; once, until the context drops
below the point again; never after a Stop or with the setting off; plain
/compact for an agent whose command takes no instructions. Also the
compaction card's words, the plan's use and the cost (kept when a usage
update has none), the point the header shows (the app's, or Claude's own from
its settings.json), and the agent's tools compact_after_turn and chat_search
(Plasma LLM's record of the chat, or Claude's transcript; never the summary),
and code_map (docs/code-map.md: what the folder's code defines and who uses it).
And in the window's chat, a reopened compacted chat (without Claude's
summary) and the header (a harness run, with the screenshot compact-chat.png).

    python3 tests/compact_test.py            (after building)

The window runs offscreen with the mock agent (MOCK_COMPACT, "context N",
"autocompact"); a phone, as in phone_test.py, watches the chat.
COMPACT_TEST_PORT picks the port (default 18778).
"""

import calendar
import datetime
import json
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, Phone, check, wait_for_log  # noqa: E402

pt.PORT = PORT = int(os.environ.get("COMPACT_TEST_PORT", "18778"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"
INSTRUCTIONS = "Write the older part of this chat as a short list"  # the default's start
# Added to every /compact with instructions.
KEEP_RULES = ("Keep every rule and decision the user gave, in their words, except those in the instruction files loaded into every chat "
              "(like CLAUDE.md) or in the journal's pinned notes: those come back by themselves.")
SUMMARY = "This session is being continued from a previous conversation"


def init_params():
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "compact-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": 22}}}


def start_app(stage, name, cwd, compact="claude", settings="", agent_args=""):
    config = os.path.join(stage, name + ".conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=true\n"
                f"notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents=false\n{settings}")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), MOCK_COMPACT=compact,
               MOCK_COMPACT_FILE=os.path.join(stage, "compacts.txt"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    env.pop("CLAUDE_CODE_AUTO_COMPACT_WINDOW", None)
    log = os.path.join(stage, name + ".log")
    cmd = f"{MOCK} {agent_args}".strip()
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", cmd, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def stop_app(app):
    app.terminate()
    try:
        app.wait(15)
    except subprocess.TimeoutExpired:
        app.kill()


def compacts(stage):
    """The /compact commands the agent got, oldest first."""
    try:
        with open(os.path.join(stage, "compacts.txt")) as f:
            return [json.loads(line) for line in f if line.strip()]
    except FileNotFoundError:
        return []


def read_more(phone, seconds):
    """Reads what comes in the next `seconds` into the phone's inbox."""
    try:
        phone.wait(lambda m: False, seconds)
    except TimeoutError:
        pass


def turns(phone, sid):
    return [m["params"] for m in phone.inbox if m.get("method") == "_plasmallm/turn" and m["params"].get("sessionId") == sid]


def app_turn_ended(phone, sid):
    seq = turns(phone, sid)
    return any(p["state"] == "started" and p.get("by") == "app" and any(q["state"] == "ended" for q in seq[i + 1:])
               for i, p in enumerate(seq))


def prompt(phone, sid, text):
    """Sends a prompt and waits for its turn; then the next 1.5 s (a compaction comes in that time)."""
    phone.inbox.clear()
    result = phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]})
    end = time.time() + 1.5
    while time.time() < end or (any(p.get("by") == "app" for p in turns(phone, sid)) and not app_turn_ended(phone, sid)):
        if time.time() > end + 20:
            raise TimeoutError("the app's turn never ended")
        read_more(phone, 0.3)
    return result


def replies(phone):
    return phone.texts("agent_message_chunk")


def search_answer(phone, tool="chat_search"):
    """This turn's answer from the tool (the mock repeats it as its reply)."""
    return replies(phone).split(f"`{tool}` said: ", 1)[-1].rsplit("\nDone.", 1)[0].strip()


def senders(answer):
    return set(re.findall(r"^- (The user|You), message", answer, re.M))


def tool_cards(phone, name):
    return [u["update"] for u in phone.updates("tool_call")
            if u["update"].get("_meta", {}).get("claudeCode", {}).get("toolName") == name]


def last_log(log, label):
    """The last verbose line starting with `label` (each turn's end writes them)."""
    with open(log, errors="replace") as f:
        lines = [line for line in f.read().splitlines() if label in line]
    return lines[-1] if lines else ""


def transcript(log):
    with open(log, errors="replace") as f:
        text = f.read()
    return text[text.rfind("transcript:"):]


def encode_cwd(cwd):
    return re.sub(r"[^A-Za-z0-9]", "-", os.path.normpath(cwd))


def first_run(stage, alpha, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("Below the point")
    prompt(phone, sid, "context 100000")
    check(compacts(stage) == [], "a turn that leaves 100K: no compaction")
    point = last_log(log, "compaction point:")
    check("compaction point: 250000 app" in point, "the header's point: the app's 250K, nearer than Claude's own (367K)", point)
    check('"session":12' in point and '"week":15' in point, "and the plan's use, as Claude's adapter reports it", point)
    check("$1.25" in last_log(log, "commands:"), "the chat's cost, from the turn's result", last_log(log, "commands:"))

    print("Past it")
    prompt(phone, sid, "context 300000")
    sent = compacts(stage)
    check(len(sent) == 1 and sent[0].startswith("/compact " + INSTRUCTIONS) and "chat_search" in sent[0],
          "after a turn past 250K, the app sends /compact with the user's instructions", sent)
    check(sent[0].endswith(" " + KEEP_RULES) and sent[0].count(KEEP_RULES) == 1,
          "and a line asking to keep the user's rules in their words (item 64)", sent[0][-120:])
    check(app_turn_ended(phone, sid), "as a turn of its own (by: app), which devices see start and end", turns(phone, sid))
    said = phone.texts("user_message_chunk")
    check("/compact" not in said, "with no message of its own in the chat or on devices", said[:200])
    check(len(tool_cards(phone, "compact")) == 1, "devices see the agent's compaction")
    usage = last_log(log, "commands:")
    check("usage: 15000 / 1000000 $1.25" in usage, "the context is 15K after it, and the cost stays (the update had none)", usage)
    shown = transcript(log)
    check("Compacting the chat: its context passed 250k tokens (Settings)." in shown, "the chat says why", shown[-800:])
    check("Compacted the chat: 300k → 15k tokens, in 1 min 16 s" in shown, "and the card says what it did", shown[-800:])

    print("Once, until the context is below the point again")
    prompt(phone, sid, "context 120000")
    check(len(compacts(stage)) == 1, "a turn that leaves 120K: no compaction")
    prompt(phone, sid, "context 260000")
    check(len(compacts(stage)) == 2, "past 250K again: another one")

    print("Claude compacting by itself")
    prompt(phone, sid, "autocompact")
    check(len(compacts(stage)) == 2, "no /compact from the app after it")
    shown = transcript(log)
    check("The agent compacted the chat: 367k → 19k tokens, in 1 min 16 s" in shown, "the card says the agent did it", shown[-600:])

    print("The agent asks for one")
    prompt(phone, sid, 'tool compact_after_turn {"instructions": "Keep the plan"}')
    check("The chat will be compacted when this turn ends" in replies(phone), "compact_after_turn says when", replies(phone)[-300:])
    sent = compacts(stage)
    check(len(sent) == 3 and sent[-1] == "/compact Keep the plan " + KEEP_RULES,
          "and at the turn's end, /compact with its instructions (and the line about the user's rules)", sent[-1:])
    check("Compacting the chat, as the agent asked." in transcript(log), "the chat says the agent asked")
    prompt(phone, sid, 'tool compact_after_turn {}')
    sent = compacts(stage)
    check(len(sent) == 4 and sent[-1].startswith("/compact " + INSTRUCTIONS), "without instructions: the user's", sent[-1:])

    print("chat_search, from Plasma LLM's record of the chat")
    prompt(phone, sid, 'tool chat_search {"text": "CONTEXT 300000"}')
    found = search_answer(phone)
    check(found.startswith("2 matching messages, newest first:") and "- You, message 4 of 14:\n  The context is at 300000 tokens." in found
          and "- The user, message 3 of 14:\n  context 300000" in found, "finds the messages, any case, newest first", found)
    check("chat_search {" not in found, "but not the running turn's (its prompt has the words)", found)
    prompt(phone, sid, 'tool chat_search {"text": "context 300000", "who": "user"}')
    found = search_answer(phone)
    check("- The user, message 3 of" in found and senders(found) == {"The user"}, "only the user's", found)
    prompt(phone, sid, 'tool chat_search {"text": "context at", "who": "agent", "limit": 2}')
    found = search_answer(phone)
    check("messages match; the newest 2:" in found and len(re.findall(r"^- ", found, re.M)) == 2 and senders(found) == {"You"},
          "only the agent's, at most 2", found)
    prompt(phone, sid, 'tool chat_search {"text": "zebra"}')
    check(search_answer(phone).startswith("No message in this chat"), "says when nothing matches", search_answer(phone))

    print("chat_search, from Claude's transcript (the whole chat, across compactions)")
    folder = os.path.join(stage, ".claude", "projects", encode_cwd(alpha))
    os.makedirs(folder, exist_ok=True)
    lines = [
        {"type": "user", "timestamp": "2026-11-20T10:00:00.000Z", "message": {"role": "user", "content": "The magic number is 4711."}},
        {"type": "assistant", "timestamp": "2026-11-20T10:00:05.000Z",
         "message": {"role": "assistant", "content": [{"type": "text", "text": "Noted: the magic number."}]}},
        {"type": "user", "isCompactSummary": True, "message": {"role": "user", "content": SUMMARY + ": the magic number is 4711."}},
        {"type": "user", "isSidechain": True, "message": {"role": "user", "content": "A subagent's magic number"}},
        # The running turn's prompt, which Claude writes first.
        {"type": "user", "message": {"role": "user", "content": [{"type": "text", "text": 'tool chat_search {"text": "magic number"}'}]}},
    ]
    with open(os.path.join(folder, sid + ".jsonl"), "w") as f:
        f.write("".join(json.dumps(line, separators=(",", ":")) + "\n" for line in lines))  # as Claude Code writes it
    prompt(phone, sid, 'tool chat_search {"text": "magic number"}')
    found = search_answer(phone)
    check("2 matching messages" in found and "4711" in found and "Noted: the magic number." in found,
          "finds the words from before the compactions", found[:500])
    check(SUMMARY not in found and "subagent" not in found, "but not in the summary or a subagent's chat", found[:500])
    check(re.search(r"The user, message 1 of 2, 2026-11-2\d \d\d:\d\d", found), "with when it was said", found[:300])

    print("chat_search over the project's chats (TASKLIST item 59)")
    older = os.path.join(folder, "aaaaaaaa-1111-2222-3333-444444444444.jsonl")
    long_reply = "Bluebird it is. " + "More about the release plan. " * 40 + "The end of the reply."
    with open(older, "w") as f:
        f.write("".join(json.dumps(line, separators=(",", ":")) + "\n" for line in [
            {"type": "user", "uuid": "11112222-0000-0000-0000-000000000000", "timestamp": "2026-11-19T09:00:00.000Z",
             "message": {"role": "user", "content": "Let's call the release Bluebird."}},
            {"type": "assistant", "uuid": "33334444-0000-0000-0000-000000000000", "timestamp": "2026-11-19T09:00:05.000Z",
             "message": {"role": "assistant", "content": [{"type": "text", "text": long_reply}]}},
        ]))
    # Last written after its own messages, before this chat's (2026-11-20).
    written = calendar.timegm((2026, 11, 19, 10, 0, 0))
    os.utime(older, (written, written))
    prompt(phone, sid, 'tool chat_search {"text": "bluebird", "chats": "project"}')
    found = search_answer(phone)
    check(found.startswith("2 matching messages, in 1 of this project's 2 chats, newest first:")
          and "- The agent, 2026-11-19 " in found and 'chat "Let\'s call the release Bluebird." [ref aaaaaaaa:33334444]' in found
          and "The end of the reply." not in found and found.endswith("A whole message: chat_search with its ref."),
          "finds them in another chat of the project, short, with a ref", found[:600])
    prompt(phone, sid, 'tool chat_search {"text": "magic 4711", "chats": "project"}')
    found = search_answer(phone)
    check("in 1 of this project's 2 chats" in found and ", this chat [ref " in found, "and in this chat, said so", found[:400])
    prompt(phone, sid, 'tool chat_search {"text": "bluebird", "chats": "project", "limit": 1}')
    found = search_answer(phone)
    check(found.startswith("2 messages match, in 1 of this project's 2 chats; the newest 1:") and "[ref aaaaaaaa:33334444]" in found,
          "keeps the newest, counts the rest", found[:300])
    prompt(phone, sid, 'tool chat_search {"text": "magic", "chats": "project", "limit": 1}')
    found = search_answer(phone)
    check(found.startswith("The newest matching message, newest first (from this project's newest chat; the other chat can't hold"
                           " newer ones, so it wasn't searched):") and "Noted: the magic number." in found,
          "and stops when the older chats can't change the answer", found[:300])
    prompt(phone, sid, 'tool chat_search {"ref": "aaaaaaaa:33334444"}')
    found = search_answer(phone)
    check(found.startswith("The agent, 2026-11-19 ") and found.endswith("The end of the reply."), "a ref gives the whole message", found[-200:])
    prompt(phone, sid, 'tool chat_search {"ref": "aaaaaaaa:99999999"}')
    check(search_answer(phone).startswith("No message with ref"), "and says when there's none", search_answer(phone))
    os.remove(os.path.join(folder, sid + ".jsonl"))

    print("code_map, of the chat's folder")
    with open(os.path.join(alpha, "greet.py"), "w") as f:
        f.write("def greet():\n    print('hi')\n\n\ndef unused_helper():\n    pass\n")
    with open(os.path.join(alpha, "hello.py"), "w") as f:
        f.write("from greet import greet\n\n\ndef main():\n    greet()\n")
    prompt(phone, sid, 'tool code_map {}')
    found = search_answer(phone, "code_map")
    check(found.startswith("Code map: 3 definitions in 2 code files.") and "- def greet (greet.py:1): 1 use" in found,
          "an overview of the code", found[:400])
    prompt(phone, sid, 'tool code_map {"name": "greet"}')
    found = search_answer(phone, "code_map")
    check("def greet is defined at greet.py:1" in found and "- hello.py: 1 (in main: 5)" in found, "where a name is defined and used", found[:400])
    prompt(phone, sid, 'tool code_map {"file": "greet.py"}')
    found = search_answer(phone, "code_map")
    check("Defines 2:" in found and "Used by 1 file:\n- hello.py" in found, "what a file defines and who uses it", found[:400])
    prompt(phone, sid, 'tool code_map {"unused": true}')
    found = search_answer(phone, "code_map")
    check("- line 5: def unused_helper" in found and "def greet" not in found, "the suspects", found[:400])

    print("compact_after_turn's then: the agent carries on by itself after the compaction")
    prompt(phone, sid, 'tool compact_after_turn {"then": "Run the tests again."}')
    check("then Plasma LLM sends you your `then`" in replies(phone), "it says the agent carries on afterwards", replies(phone)[-300:])
    check(len(compacts(stage)) == 5, "compacted at the turn's end", compacts(stage)[-1:])
    deadline = time.time() + 15
    while "Carrying on: Run the tests again." not in replies(phone) and time.time() < deadline:
        read_more(phone, 0.3)
    check("Carrying on: Run the tests again." in replies(phone), "then sent its `then` as a turn of its own", replies(phone)[-300:])
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"][sid]["updates"]
    sent = [u["content"]["text"] for u in updates if u.get("sessionUpdate") == "user_message_chunk" and u["content"].get("type") == "text"]
    check(sent[-1] == "Plasma LLM compacted the chat, as you asked with compact_after_turn (this message was sent automatically). "
          "You said you'd carry on with: Run the tests again.", "in these words", sent[-1:])
    prompt(phone, sid, "say Hello")
    read_more(phone, 1.5)
    check("Carrying on" not in replies(phone), "once only", replies(phone)[-200:])
    prompt(phone, sid, 'tool compact_after_turn {}')
    check("Afterwards it's the user's turn" in replies(phone) and len(compacts(stage)) == 6, "without it: the user's turn after")
    read_more(phone, 1.5)
    check("Carrying on" not in replies(phone), "and nothing sent", replies(phone)[-200:])

    print("A new chat hears how the last one here ended (TASKLIST item 59)")
    fresh = phone.request("session/new", {"cwd": alpha, "mcpServers": []})["sessionId"]
    prompt(phone, fresh, "say Hello again")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(fresh, {}).get("updates", [])
    sent = [u["content"]["text"] for u in updates if u.get("sessionUpdate") == "user_message_chunk" and u["content"].get("type") == "text"]
    note = next((t for t in sent if "How the last chat in this folder ended" in t), "")
    check(note.startswith("<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: How the last chat in this folder ended (chat aaaaaaaa,")
          and "- The user: Let's call the release Bluebird." in note and "- The agent: Bluebird it is." in note
          and 'chat_search with chats: "project"' in note, "its first message brings the last chat's end", note[:600])
    check("Told the agent how the last chat here ended" in transcript(log), "and the chat says so")
    prompt(phone, fresh, "say Once more")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(fresh, {}).get("updates", [])
    check(sum("How the last chat in this folder ended" in u.get("content", {}).get("text", "") for u in updates) == 1,
          "only the first message")
    os.remove(older)
    phone.request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})  # the chat the next runs reopen
    read_more(phone, 1)
    phone.close()
    return sid


def second_run(stage, alpha, sid, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone again")
    meta = phone.request("initialize", init_params())["_meta"]["plasmallm"]
    check(meta["sessionId"] == sid, "after a restart, the same chat")
    phone.request("_plasmallm/agents", {})
    phone.inbox.clear()
    phone.request("session/load", {"sessionId": sid, "cwd": alpha, "mcpServers": []})
    said = phone.texts("user_message_chunk")
    check("context 300000" in said and SUMMARY not in said,
          "its replay leaves out Claude's summaries (the agent's replay has them as the user's messages)", said[-600:])
    cards = [u["update"] for u in phone.updates("tool_call_update") if u["update"].get("rawOutput", {}).get("trigger")]
    check(len(cards) == 7, "and has the compactions", len(cards))
    before = len(compacts(stage))
    prompt(phone, sid, 'tool chat_search {"text": "Primary Request"}')
    check(search_answer(phone).startswith("No message in this chat"), "chat_search leaves the summaries out", search_answer(phone))
    check(len(compacts(stage)) == before, "and reopening the chat compacts nothing")

    print("Stopped: no compaction")
    phone.inbox.clear()
    # The context passes the point during the turn, then the user stops it.
    phone.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "busy 5 300000"}]})
    phone.wait(lambda m: m.get("method") == "session/update" and m["params"]["update"].get("used") == 300000, 15, "the usage")
    phone.send({"jsonrpc": "2.0", "method": "session/cancel", "params": {"sessionId": sid}})
    phone.wait(lambda m: m.get("method") == "_plasmallm/turn" and m["params"].get("state") == "ended", 15, "turn ended")
    read_more(phone, 1.5)
    check(len(compacts(stage)) == before, "a stopped turn is never followed by a compaction")
    phone.close()


def off_run(stage, beta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, setting off")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    # An older chat here, which this new chat would hear about, but that setting is off too.
    folder = os.path.join(stage, ".claude", "projects", encode_cwd(beta))
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "cccccccc-1111-2222-3333-444444444444.jsonl"), "w") as f:
        f.write(json.dumps({"type": "user", "uuid": "cccc1111", "timestamp": "2026-11-19T09:00:00.000Z",
                            "message": {"role": "user", "content": "An older chat in beta."}}, separators=(",", ":")) + "\n")
    before = len(compacts(stage))
    prompt(phone, sid, "context 300000")
    check(len(compacts(stage)) == before, "with the setting off, no compaction past 250K")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    check(updates and not any("How the last chat in this folder ended" in u.get("content", {}).get("text", "") for u in updates)
          and "Told the new chat" not in open(log, errors="replace").read(),
          "and with \"Tell a new chat how the last one here ended\" off, a new chat hears nothing of the last one")
    point = last_log(log, "compaction point:")
    check("compaction point: 367000 agent" in point, "the header's point: Claude's own, its 400K window from settings.json less its reserve",
          point)
    prompt(phone, sid, 'tool compact_after_turn {}')
    check(len(compacts(stage)) == before + 1, "but the agent can still ask for one")
    phone.close()


def plain_run(stage, gamma, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, plain /compact")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    before = len(compacts(stage))
    prompt(phone, sid, "context 300000")
    sent = compacts(stage)[before:]
    check(sent == ["/compact"], "an agent whose /compact takes no input gets it plain (as codex-acp)", sent)
    phone.close()


def plain_usage_run(stage, zeta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, non-Claude /compact")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    before = len(compacts(stage))
    # First turn crosses compactAt: triggers plain /compact with usage_update only (no Claude compact card).
    prompt(phone, sid, "context 300000")
    sent = compacts(stage)[before:]
    check(sent == ["/compact"], "non-Claude agent gets plain /compact", sent)
    check("Compacted the chat: 300k → 15k tokens" in transcript(log),
          "chat shows token drop notice even without Claude's compact tool call", transcript(log)[-600:])
    day = os.path.join(stage, "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    comp_lines = [json.loads(line) for line in open(day) if json.loads(line).get("chat") == sid and "compaction" in json.loads(line)]
    check(len(comp_lines) == 1 and comp_lines[0]["compaction"].get("by") == "app"
          and comp_lines[0]["compaction"].get("before") == 300000 and comp_lines[0]["compaction"].get("after") == 15000,
          "token log records non-Claude compaction so tool counts reset", comp_lines)
    # Next turn after compaction gets Plasma LLM's instructions again (once only, hidden in <system-reminder>).
    prompt(phone, sid, "say After compact")
    prompt(phone, sid, "say Second after compact")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    reminders = [u["content"]["text"] for u in updates
                 if u.get("sessionUpdate") == "user_message_chunk"
                 and "You are running inside Plasma LLM" in u["content"].get("text", "")]
    check(len(reminders) == 2 and "repeated after the compaction" in reminders[1]
          and all("Tools of Plasma LLM, the desktop app the user is chatting with you in." in r for r in reminders),
          "agent without systemPrompt gets instructions and tool guide again once after compaction", [r[:120] for r in reminders])
    check("repeated after the compaction" not in transcript(log),
          "repeated instructions stay hidden from the chat")
    phone.close()


def plain_usage_deferred_run(stage, eta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, deferred non-Claude /compact")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    # Full Antigravity compaction chain: 1M window using the 250k setting,
    # 80% warning asking for journal_write, /compact without a hint, deferred
    # drop on the next turn, and immediate hand-back of instructions + 3 journal entries.
    prompt(phone, sid, 'tool journal_write {"text": "Entry 1: initial setup."}')
    prompt(phone, sid, 'tool journal_write {"text": "Entry 2: tool names fixed."}')
    prompt(phone, sid, 'tool journal_write {"text": "Entry 3: session list filter."}')
    before = len(compacts(stage))
    prompt(phone, sid, "context 210000")
    check("compaction point: 250000 app" in last_log(log, "compaction point:"),
          "Antigravity 1M window uses the app's 250k setting", last_log(log, "compaction point:"))
    check(compacts(stage)[before:] == [], "at 84% of 250k: not compacted yet", compacts(stage)[before:])
    # Next turn gets the 80% warning asking for journal_write (no steering),
    # writes the 4th entry (clearing the journal reminder), then crosses 250k.
    prompt(phone, sid, 'tool journal_write {"text": "Entry 4: saved at the 80% warning."}')
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    warned = [u["content"]["text"] for u in updates
              if u.get("sessionUpdate") == "user_message_chunk"
              and "This chat's context is at about 210k" in u["content"].get("text", "")]
    check(len(warned) == 1 and "with journal_write" in warned[0] and "250k" in warned[0],
          "at 80% of 250k, non-steering agent gets the journal_write warning on the next turn", warned)
    # /compact reports summarization usage (> before); drop arrives on the next turn's first usage_update.
    prompt(phone, sid, "context 300000")
    sent = compacts(stage)[before:]
    check(sent == ["/compact"], "deferred-drop agent gets plain /compact", sent)
    check("Compacted the chat:" not in transcript(log),
          "no compaction notice before the context actually drops", transcript(log)[-400:])
    day = os.path.join(stage, "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    comp_before = [json.loads(line) for line in open(day) if json.loads(line).get("chat") == sid and "compaction" in json.loads(line)]
    check(len(comp_before) == 0, "no compaction logged before the drop arrives", comp_before)
    # Very next turn carries the repeated instructions and the last 3 journal entries
    # immediately (not a turn late) and brings the dropped usage_update (15k).
    prompt(phone, sid, "say After deferred compact")
    check("Compacted the chat: 300k → 15k tokens" in transcript(log),
          "deferred drop shows compaction notice with original before-tokens", transcript(log)[-600:])
    check("Gave the agent back its last 3 journal entries" in transcript(log),
          "chat notes the last 3 journal entries went back after compaction", transcript(log)[-600:])
    comp_after = [json.loads(line) for line in open(day) if json.loads(line).get("chat") == sid and "compaction" in json.loads(line)]
    check(len(comp_after) == 1 and comp_after[0]["compaction"].get("by") == "app"
          and comp_after[0]["compaction"].get("before") == 300000 and comp_after[0]["compaction"].get("after") == 15000,
          "token log records deferred compaction once the drop arrives", comp_after)
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    reminders = [u["content"]["text"] for u in updates
                 if u.get("sessionUpdate") == "user_message_chunk"
                 and "You are running inside Plasma LLM" in u["content"].get("text", "")]
    check(len(reminders) == 2 and "repeated after the compaction" in reminders[1]
          and "Tools of Plasma LLM, the desktop app the user is chatting with you in." in reminders[1],
          "very next prompt after /compact carries repeated instructions and tool guide immediately", [r[:120] for r in reminders])
    journal_backs = [u["content"]["text"] for u in updates
                     if u.get("sessionUpdate") == "user_message_chunk"
                     and "your last entries in this project's journal" in u["content"].get("text", "")]
    check(len(journal_backs) == 1
          and 0 <= journal_backs[0].find("Entry 2") < journal_backs[0].find("Entry 3") < journal_backs[0].find("Entry 4")
          and "Entry 1" not in journal_backs[0],
          "very next prompt after /compact hands back the newest 3 journal entries oldest first", journal_backs)
    # A second turn after the deferred drop does not re-send instructions or journal again.
    prompt(phone, sid, "say Second turn after deferred compact")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    reminders = [u["content"]["text"] for u in updates
                 if u.get("sessionUpdate") == "user_message_chunk"
                 and "You are running inside Plasma LLM" in u["content"].get("text", "")]
    journal_backs = [u["content"]["text"] for u in updates
                     if u.get("sessionUpdate") == "user_message_chunk"
                     and "your last entries in this project's journal" in u["content"].get("text", "")]
    check(len(reminders) == 2 and len(journal_backs) == 1,
          "deferred drop does not re-send instructions or journal a second time", (len(reminders), len(journal_backs)))
    # Jumping straight past 250k without an earlier warning must not fire a stale
    # pre-compaction warning on the first turn after /compact before the deferred drop.
    prompt(phone, sid, "context 300000")
    prompt(phone, sid, "say After jump compact")
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    stale = [u["content"]["text"] for u in updates
             if u.get("sessionUpdate") == "user_message_chunk"
             and "This chat's context is at about 30" in u["content"].get("text", "")]
    check(len(stale) == 0, "no stale pre-compaction usage warning fires after a deferred-drop /compact", stale)
    phone.close()


def plain_usage_nodrop_run(stage, theta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, no-drop /compact")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    before = len(compacts(stage))
    prompt(phone, sid, "context 300000")
    sent = compacts(stage)[before:]
    check(sent == ["/compact"], "no-drop agent gets plain /compact", sent)
    # Next turn still reports high usage (no drop at all).
    prompt(phone, sid, "context 310000")
    prompt(phone, sid, 'tool read_log {"source": "app", "lines": 50}')
    check("Compacted the chat:" not in transcript(log),
          "no compaction notice when context never drops", transcript(log)[-400:])
    check("/compact ended with no drop in the context seen" in search_answer(phone, "read_log"),
          "log notes /compact ended with no context drop", search_answer(phone, "read_log")[-400:])
    day = os.path.join(stage, "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    comp_lines = [json.loads(line) for line in open(day) if json.loads(line).get("chat") == sid and "compaction" in json.loads(line)]
    check(len(comp_lines) == 0, "token log does not record a compaction without a drop", comp_lines)
    with open(os.path.join(stage, "store.json")) as f:
        updates = json.load(f)["sessions"].get(sid, {}).get("updates", [])
    rearmed = [u["content"]["text"] for u in updates
               if u.get("sessionUpdate") == "user_message_chunk"
               and "This chat's context is at about 310k" in u["content"].get("text", "")]
    check(len(rearmed) >= 1, "after a no-drop /compact, context warning re-arms on the next high usage_update", rearmed)
    phone.close()


def none_run(stage, delta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone, no /compact")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    before = len(compacts(stage))
    prompt(phone, sid, "context 300000")
    check(len(compacts(stage)) == before, "an agent without /compact: nothing is sent")
    point = last_log(log, "compaction point:")
    check("compaction point: 367000 agent" in point, "and the header shows Claude's own point", point)
    prompt(phone, sid, 'tool compact_after_turn {}')
    check("offers no /compact" in replies(phone), "compact_after_turn says it can't", replies(phone)[-300:])
    phone.close()


# The window's chat, driven by a harness (plasmallm-preview --qml): a
# reopened chat that was compacted, then a turn that brings the usage.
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
    function shown(text) { return !!findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.text.indexOf(text) >= 0); }
    function shot(name, next) { win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.stage = next; }); }

    Component.onCompleted: win = Qt.createComponent("file:@ROOT@/preview/Preview.qml").createObject(null)
    Timer {
        interval: 200; running: true; repeat: true
        onTriggered: {
            const tab = root.win && root.win.currentTab;
            if (root.stage === 0 && tab && tab.session.status === AgentSession.Ready && tab.session.sessionId === "@CHAT@"
                    && tab.session.chat.transcript().indexOf("Carrying on") >= 0) {
                root.stage = 1;
                tab.session.sendPrompt("context 120000", []);
            } else if (root.stage === 1 && tab.session.status === AgentSession.Ready && tab.session.contextUsed === 120000) {
                root.stage = 2;
                root.check(root.shown("Compacted the chat: 300k → 15k tokens, in 1 min 16 s"), "the compaction card says what it did");
                root.check(!root.shown("Primary Request and Intent") && !root.shown("This session is being continued"),
                           "Claude's summary isn't shown as the user's message");
                root.check(root.shown("120k / 250k · Plan 12% · week 15%"), "the header: the context to the point, and the plan's use");
                root.shot("compact-chat.png", 3);
            } else if (root.stage === 3) {
                console.log("CHECK done");
                Qt.quit();
            }
        }
    }
}
"""

CHAT = "compacted-chat-1"


def chat_run(stage):
    """A compacted chat in the window; returns the harness's CHECK lines and QML errors."""
    work = os.path.join(stage, "chat")
    epsilon = os.path.join(work, "epsilon")
    os.makedirs(epsilon)
    meta = {"claudeCode": {"toolName": "compact"}}
    updates = [
        {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "context 300000"}},
        {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "The context is at 300000 tokens."}},
        {"sessionUpdate": "tool_call", "toolCallId": "c1", "title": "Compact conversation", "kind": "think", "status": "in_progress",
         "_meta": meta},
        {"sessionUpdate": "tool_call_update", "toolCallId": "c1", "status": "completed", "_meta": meta,
         "rawOutput": {"trigger": "manual", "preTokens": 300000, "postTokens": 15000, "durationMs": 76400}},
        {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text":
            SUMMARY + " that ran out of context.\n\nSummary:\n1. Primary Request and Intent: test compacting.\n2. Pending Tasks: none."}},
        {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Go on"}},
        {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Carrying on after compacting."}},
    ]
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {CHAT: {"cwd": epsilon, "title": "A compacted chat", "updates": updates}}}, f)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": epsilon, "chatId": CHAT, "title": "A compacted chat"}])
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=true\nshowAnimations=false\nnotifyOnPermission=false\nwelcomeAgents=false\n"
                f"notifyOnFinish=false\nsidePanelVisible=false\n\n[Window]\nwidth=900\nheight=640\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", pt.ROOT).replace("@WORK@", stage).replace("@CHAT@", CHAT))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), MOCK_COMPACT="claude",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    env.pop("CLAUDE_CODE_AUTO_COMPACT_WINDOW", None)
    log = os.path.join(work, "window.log")
    subprocess.run(["timeout", "60", pt.PREVIEW, "--config", config, "--command", MOCK, "--qml", harness],
                   env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT, cwd=pt.ROOT)
    text = open(log, errors="replace").read()
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    return re.findall(r"CHECK (ok|FAIL) (.*)", text), "CHECK done" in text, errors, log


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-compact-")
    folders = {name: os.path.join(stage, name) for name in ("alpha", "beta", "gamma", "delta", "zeta", "eta", "theta")}
    for folder in list(folders.values()) + [os.path.join(stage, "claude"), os.path.join(stage, "config", "plasmallm")]:
        os.makedirs(folder)
    # Claude's own point: the user's 400K window, less its reserve.
    with open(os.path.join(stage, "claude", "settings.json"), "w") as f:
        json.dump({"modelSettings": {"claude-opus-5-5": {"autoCompactWindow": 400000}}}, f)
    print(f"Working in {stage}")
    log = None
    try:
        runs = [("first", "alpha", "claude", "", "", lambda log: first_run(stage, folders["alpha"], log)),
                ("second", "alpha", "claude", "", "", None),
                ("off", "beta", "claude", "compactAt=0\ntellLastChat=false\n", "", lambda log: off_run(stage, folders["beta"], log)),
                ("plain", "gamma", "plain", "", "", lambda log: plain_run(stage, folders["gamma"], log)),
                ("plain-usage", "zeta", "plain-usage", "tellLastChat=false\n", "--no-system-prompt --antigravity-tools",
                 lambda log: plain_usage_run(stage, folders["zeta"], log)),
                ("plain-usage-deferred", "eta", "plain-usage-deferred", "tellLastChat=false\n",
                 "--no-http-mcp --no-system-prompt --no-steering --antigravity-tools",
                 lambda log: plain_usage_deferred_run(stage, folders["eta"], log)),
                ("plain-usage-nodrop", "theta", "plain-usage-nodrop", "tellLastChat=false\n", "--no-system-prompt --antigravity-tools",
                 lambda log: plain_usage_nodrop_run(stage, folders["theta"], log)),
                ("none", "delta", "", "", "", lambda log: none_run(stage, folders["delta"], log))]
        sid = None
        for name, folder, compact, settings, agent_args, run in runs:
            print({"first": "A chat in alpha", "second": "After a restart", "off": "With the setting off",
                   "plain": "An agent whose /compact takes nothing",
                   "plain-usage": "An agent without systemPrompt or Claude's compact card",
                   "plain-usage-deferred": "An agent whose post-compaction usage drop comes on the next turn",
                   "plain-usage-nodrop": "An agent whose /compact ends with no context drop",
                   "none": "An agent without /compact"}[name])
            app, log = start_app(stage, name, folders[folder], compact, settings, agent_args)
            try:
                if name == "first":
                    sid = run(log)
                elif name == "second":
                    second_run(stage, folders["alpha"], sid, log)
                else:
                    run(log)
            finally:
                stop_app(app)
        print("In the window's chat")
        checks, done, errors, log = chat_run(stage)
        for status, what in checks:
            check(status == "ok", what)
        check(done, "the chat run finished", log)
        check(not errors, "no QML errors (chat run)", errors[:5])
        for name, *_ in runs:
            with open(os.path.join(stage, name + ".log"), errors="replace") as f:
                errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
            check(not errors, f"no QML errors ({name} run)", errors[:5])
    except Exception as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        print(f"The window's output: {log}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
