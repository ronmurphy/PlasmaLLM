#!/usr/bin/env python3
"""Headless test of opening a chat with session/resume:
Claude's adapter from 0.115 on replays a chat's whole history on session/load,
from before every compaction too, which took minutes for a long chat. With an
agent that offers session/resume, Plasma LLM opens the chat with it (nothing
replayed) and shows Claude's own transcript from the last compaction on: the
messages, the thinking, and the tool calls with their titles, diffs and
results. Without the transcript, the chat opens empty but works.

    python3 tests/resume_test.py            (after building)

The window runs offscreen with the mock agent (`--resume`), and
PLASMALLM_RESUME_CHATS=1 stands in for the adapter's version. A phone (as in
phone_test.py) opens the chats and gets what the window shows.
RESUME_TEST_PORT picks the port (default 18780).
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import OWN_PHONE, Phone, check, wait_for_log  # noqa: E402
import history_test as ht  # noqa: E402

pt.PORT = ht.PORT = PORT = int(os.environ.get("RESUME_TEST_PORT", "18780"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')} --resume --options"
CHAT, BARE = "c0ffee00-0000-4000-8000-000000000001", "c0ffee00-0000-4000-8000-000000000002"


def encode(cwd):
    return "".join(c if c.isascii() and c.isalnum() else "-" for c in cwd)


def entry(kind, uuid, parent, content, **more):
    message = {"role": kind, "content": content}
    return {"parentUuid": parent, "isSidechain": False, "type": kind, "message": message, "uuid": uuid,
            "timestamp": "2026-12-22T10:00:00.000Z", **more}


def transcript(cwd):
    """Before a compaction, the compaction, then a turn with thinking, tools and an answer."""
    lines = [
        entry("user", "u1", None, "Old question before the compaction"),
        entry("assistant", "a1", "u1", [{"type": "text", "text": "Old answer before the compaction"}]),
        {"parentUuid": None, "logicalParentUuid": "a1", "isSidechain": False, "type": "system", "subtype": "compact_boundary",
         "content": "Conversation compacted", "isMeta": False, "uuid": "b1", "timestamp": "2026-12-22T10:01:00.000Z"},
        entry("user", "s1", "b1", "This session is being continued from a previous conversation. Summary: …", isCompactSummary=True),
        {"type": "attachment", "uuid": "x1", "parentUuid": "s1", "attachment": {"type": "text", "content": "not shown"}},
        entry("user", "u2", "x1", "New question after the compaction"),
        entry("assistant", "a2", "u2", [{"type": "thinking", "thinking": "Thinking it over", "signature": "sig"}]),
        entry("assistant", "a3", "a2", [{"type": "tool_use", "id": "toolu_bash", "name": "Bash",
                                         "input": {"command": "ls -la", "description": "List files"}}]),
        entry("user", "r1", "a3", [{"type": "tool_result", "tool_use_id": "toolu_bash",
                                    "content": "file.txt\nnotes.md\n<system-reminder>For the model only</system-reminder>"}],
              toolUseResult={"stdout": "file.txt\nnotes.md"}),
        entry("assistant", "a4", "r1", [{"type": "tool_use", "id": "toolu_edit", "name": "Edit",
                                         "input": {"file_path": os.path.join(cwd, "src", "a.cpp"),
                                                   "old_string": "int a = 1;", "new_string": "int a = 2;"}}]),
        entry("user", "r2", "a4", [{"type": "tool_result", "tool_use_id": "toolu_edit", "content": "The file was updated."}]),
        entry("assistant", "a5", "r2", [{"type": "tool_use", "id": "toolu_read", "name": "Read",
                                         "input": {"file_path": os.path.join(cwd, "missing.txt")}}]),
        entry("user", "r3", "a5", [{"type": "tool_result", "tool_use_id": "toolu_read", "is_error": True,
                                    "content": "File does not exist."}]),
        entry("user", "m1", "r3", "<system-reminder>meta, not shown</system-reminder>", isMeta=True),
        entry("assistant", "a6", "m1", [{"type": "text", "text": "New answer after the compaction."}]),
        entry("assistant", "a6", "m1", [{"type": "text", "text": "New answer after the compaction."}]),  # written twice
        {"type": "custom-title", "customTitle": "Resumed chat", "sessionId": CHAT},
    ]
    # Compact, as Claude Code writes it.
    return "\n".join(json.dumps(line, separators=(",", ":")) for line in lines) + "\n"


def start_app(stage, cwd):
    config = os.path.join(stage, "preview.conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents=false\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               MOCK_REPLAY_DELAY="0", CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), PLASMALLM_RESUME_CHATS="1",
               MOCK_SESSION_META_LOG=os.path.join(stage, "methods.jsonl"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1")
    log = os.path.join(stage, "window.log")
    app = subprocess.Popen([pt.PREVIEW, "--config", config, "--verbose", "--command", MOCK, "--cwd", cwd],
                           env=env, stdout=open(log, "w"), stderr=subprocess.STDOUT)
    return app, log


def logged(stage):
    path = os.path.join(stage, "methods.jsonl")
    return [json.loads(line) for line in open(path)] if os.path.exists(path) else []


def methods(stage):
    return [entry["method"] for entry in logged(stage)]


def run(stage, cwd, log):
    wait_for_log(log, "phone access: Listening")
    phone = Phone(OWN_PHONE, "phone")
    phone.request("initialize", ht.init_params())

    print("A chat compacted once, opened with session/resume")
    updates, _ = ht.open_chat(phone, CHAT, cwd)
    check(methods(stage)[-1:] == ["session/resume"] and "session/load" not in methods(stage),
          "the agent is asked with session/resume, not session/load", methods(stage))
    texts = ht.user_texts(updates)
    said = [u["content"]["text"] for u in updates if u["sessionUpdate"] == "agent_message_chunk"]
    check(not any("before the compaction" in t for t in texts + said), "nothing from before the compaction", texts + said)
    check(not any("Mock" in t or "Summary" in t for t in texts + said), "nor the summary, nor the agent's own replay", texts + said)
    check(texts == ["New question after the compaction"], "the question after it, and not the meta reminder", texts)
    check(said == ["New answer after the compaction."], "the answer once, though the transcript has it twice", said)
    thoughts = [u["content"]["text"] for u in updates if u["sessionUpdate"] == "agent_thought_chunk"]
    check(thoughts == ["Thinking it over"], "the thinking", thoughts)
    calls = {u["toolCallId"]: u for u in updates if u["sessionUpdate"] == "tool_call"}
    check(calls.get("toolu_bash", {}).get("title") == "ls -la" and calls["toolu_bash"].get("kind") == "execute",
          "a command's card is titled by the command", calls.get("toolu_bash"))
    edit = calls.get("toolu_edit", {})
    check(edit.get("title") == "Edit src/a.cpp" and edit.get("kind") == "edit"
          and (edit.get("content") or [{}])[0].get("type") == "diff" and edit["content"][0].get("newText") == "int a = 2;",
          "an edit's card has its diff, its path from the project folder", edit)
    check(calls.get("toolu_read", {}).get("title") == "Read missing.txt", "a read's card", calls.get("toolu_read"))
    ends = {}
    for u in updates:
        if u["sessionUpdate"] == "tool_call_update":
            ends.setdefault(u["toolCallId"], {}).update(u)
    check(ends.get("toolu_bash", {}).get("status") == "completed"
          and "notes.md" in json.dumps(ends["toolu_bash"].get("content")), "a command's card ends with its output", ends.get("toolu_bash"))
    check("For the model only" not in json.dumps(updates), "without the reminders Claude Code added for the model")
    check(ends.get("toolu_read", {}).get("status") == "failed" and "does not exist" in json.dumps(ends["toolu_read"].get("content")),
          "a failed tool's card says so, with its error", ends.get("toolu_read"))
    check("updated" not in json.dumps(ends.get("toolu_edit", {}).get("content", "")), "an edit's card keeps its diff, not the result's text",
          ends.get("toolu_edit"))

    print("Then it works as usual")
    rid = phone.send_request("session/prompt", {"sessionId": CHAT, "prompt": [{"type": "text", "text": "[From Plasma LLM] hello"}]})
    ht.collect_until_answer(phone, rid, "session/prompt")
    check(True, "a prompt after it is answered")

    print("A chat with no transcript")
    updates, _ = ht.open_chat(phone, BARE, cwd)
    check(methods(stage)[-1] == "session/resume" and ht.user_texts(updates) == [],
          "opens with session/resume too, with nothing to show", ht.user_texts(updates))
    rid = phone.send_request("session/prompt", {"sessionId": BARE, "prompt": [{"type": "text", "text": "[From Plasma LLM] hello"}]})
    ht.collect_until_answer(phone, rid, "session/prompt")
    check(True, "and works")

    print("A new chat starts in Manual, as with Claude's adapter 0.100")
    news = [e for e in logged(stage) if e["method"] == "session/new"]
    check(news and news[0].get("configOptions") == [{"configId": "mode", "value": "default"}],
          "the window's first chat asks for it (0.119 would start in Auto)", news[:1])
    os.makedirs(os.path.join(cwd, ".claude"), exist_ok=True)
    with open(os.path.join(cwd, ".claude", "settings.local.json"), "w") as f:
        json.dump({"permissions": {"defaultMode": "acceptEdits"}}, f)
    phone.request("session/new", {"cwd": cwd, "mcpServers": []})
    news = [e for e in logged(stage) if e["method"] == "session/new"]
    check(len(news) >= 2 and news[-1].get("configOptions") is None,
          "but not when Claude's settings name the mode a chat starts in", news[-1:])
    phone.close()


def main():
    stage = tempfile.mkdtemp(prefix="plasmallm-resume-")
    print("Working in", stage)
    cwd = os.path.join(stage, "project")
    os.makedirs(os.path.join(cwd, "src"))
    os.makedirs(os.path.join(stage, "claude", "sessions"))
    folder = os.path.join(stage, ".claude", "projects", encode(cwd))
    os.makedirs(folder)
    with open(os.path.join(folder, CHAT + ".jsonl"), "w") as f:
        f.write(transcript(cwd))
    # The mock's own saved chats: its replay must not be what's shown.
    mock_replay = [{"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Mock replay question"}},
                   {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "Mock replay answer"}}]
    with open(os.path.join(stage, "store.json"), "w") as f:
        json.dump({"sessions": {sid: {"cwd": cwd, "title": "Resumed chat", "updatedAt": "2026-12-22T10:05:00.000Z",
                                      "updates": mock_replay} for sid in (CHAT, BARE)}}, f)
    app, log = start_app(stage, cwd)
    ok = False
    try:
        run(stage, cwd, log)
        ok = True
    finally:
        app.terminate()
        try:
            app.wait(15)
        except subprocess.TimeoutExpired:
            app.kill()
        if ok and os.environ.get("KEEP") is None:
            shutil.rmtree(stage, ignore_errors=True)
        elif not ok:
            print("The window's output:", log)
    if not ok:
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
