#!/usr/bin/env python3
"""Headless test of the project journal (TASKLIST item 59, stage 2;
src/journal.cpp, src/agentjournal.cpp): journal_write files the agent's
"where I am" in ~/.local/share/plasmallm/journal/<project>-<hash>/<day>.md
with the tab, chat and time, private details taken out (git's user.name
too, the global one and the repository's own, whole and word by word, an
everyday word only as a name); journal_read reads
it back (newest, by words, every project's); the 80% warning asks for an
entry with journal_write, not a file of the agent's own; a turn that ends
without one gets one reminder, not two, and before the app's own compaction;
an entry written clears it; after a compaction the chat gets its last entry
back, into the running turn when Claude compacted by itself; a device's
new chat may ask for fewer of them (journalEntries, protocol 32); a new chat in
a worktree of the project (sharing its journal, keyed by the first commit,
so a renamed one carries on) starts with the journal's newest entry, though
no transcript is there; an agent toured before the journal existed is told
of it once; a message typed during the turn goes before the reminder; a
journal begun before a repository's first commit carries on after it; in a
project with no journal the agent is asked once for the first entry (the
folder is made with it), and the journal records the project's folder
(folders.txt; every known project's at the start too), so it carries on
after the history is rewritten (a new first commit, the old one kept); and
a different project made in the same folder starts its own, the other
journal left as it was.

    python3 tests/journal_test.py            (after building)

The window runs offscreen with the mock agent ("tool journal_write {...}",
"context N", MOCK_COMPACT); a phone, as in phone_test.py, drives the chat.
JOURNAL_TEST_PORT picks the port (default 18786).
"""

import glob
import hashlib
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

pt.PORT = PORT = int(os.environ.get("JOURNAL_TEST_PORT", "18786"))
MOCK = f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'mock_agent.py')}"
REMINDED = "You haven't written where you are with journal_write"
BACK = "your last entries in this project's journal"
NEW_CHAT = "This tab's last entries in this project's journal"
STEERED_BACK = "[From Plasma LLM] Your last entries in this project's journal"
NEWS = "new since your tour of Plasma LLM, journal_write"
USER = "quillon"  # the computer's user name, as the app is told
GIT_NAME = "Perrin Ashby McMoltrane"  # git's user.name in the test's own home: made up
LOCAL_NAME = "Rose Halvorsk"  # alpha's own user.name, made up, with an everyday word in it
NEWEST = "The newest entry from another tab"
START = "this project has no journal yet. When this first piece of work is done, start it"


def init_params():
    return {"protocolVersion": 1, "clientCapabilities": {}, "clientInfo": {"name": "journal-test", "version": "1"},
            "_meta": {"plasmallm": {"protocol": 22}}}


def start_app(stage, name, cwd, welcome=False, steering=True, welcome_offscreen=False):
    config = os.path.join(stage, name + ".conf")
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={PORT}\nautoStart=true\nshowAnimations=false\nresumeLastChat=false\n"
                f"notifyOnPermission=false\nnotifyOnFinish=false\nsidePanelVisible=false\nwelcomeAgents={str(welcome).lower()}\n")
    env = dict(os.environ, HOME=stage, XDG_DATA_HOME=os.path.join(stage, "data"), XDG_CONFIG_HOME=os.path.join(stage, "config"),
               XDG_CACHE_HOME=os.path.join(stage, "cache"), MOCK_ACP_STORE=os.path.join(stage, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(stage, "claude"), MOCK_COMPACT="claude",
               MOCK_COMPACT_FILE=os.path.join(stage, "compacts.txt"),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(pt.ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_FORCE_STDERR_LOGGING="1", USER=USER, MOCK_NO_STEERING="" if steering else cwd,
               PLASMALLM_WELCOME="1" if welcome_offscreen else "")
    env.pop("CLAUDE_CODE_AUTO_COMPACT_WINDOW", None)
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


def compacts(stage):
    try:
        with open(os.path.join(stage, "compacts.txt")) as f:
            return [json.loads(line) for line in f if line.strip()]
    except FileNotFoundError:
        return []


def read_more(phone, seconds):
    try:
        phone.wait(lambda m: False, seconds)
    except TimeoutError:
        pass


def turns(phone, sid):
    return [m["params"] for m in phone.inbox if m.get("method") == "_plasmallm/turn" and m["params"].get("sessionId") == sid]


def settled(phone, sid):
    """Every turn started has ended."""
    seq = turns(phone, sid)
    return sum(p["state"] == "started" for p in seq) <= sum(p["state"] == "ended" for p in seq)


def prompt(phone, sid, text, then=None):
    """Sends a prompt, waits for its turn, then for the app's turns after it
    (a reminder, a compaction), until 1.5 s pass with nothing running.
    `then`: a message sent while the first one's turn runs (as DroidACP
    does, which keeps it for the turn's end when the agent can't take it)."""
    phone.inbox.clear()
    asked = phone.send_request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": text}]})
    if then is not None:
        time.sleep(0.5)
        during = phone.send_request("_session/steering", {"sessionId": sid, "prompt": [{"type": "text", "text": then}]})
        outcome = phone.answer(during, "_session/steering").get("outcome")
        check(outcome == "waiting", "the message during the turn waits for its end", outcome)
    result = phone.answer(asked, "session/prompt")
    quiet_since, deadline = time.time(), time.time() + 30
    while time.time() - quiet_since < 1.5:
        if time.time() > deadline:
            raise TimeoutError("the app's turns never ended")
        seen = len(phone.inbox)
        read_more(phone, 0.3)
        if len(phone.inbox) != seen or not settled(phone, sid):
            quiet_since = time.time()
    return result


def answer(phone, tool):
    """This turn's answer from the tool (the mock repeats it as its reply)."""
    said = phone.texts("agent_message_chunk")
    return said.split(f"`{tool}` said: ", 1)[-1].rsplit("\nDone.", 1)[0].strip() if f"`{tool}` said: " in said else ""


def session(stage, sid):
    with open(os.path.join(stage, "store.json")) as f:
        return json.load(f)["sessions"].get(sid, {})


def user_texts(stage, sid):
    """Every text the agent got as the user's, its reminder blocks included, oldest first."""
    return [u["content"].get("text", "") for u in session(stage, sid).get("updates", [])
            if u.get("sessionUpdate") == "user_message_chunk"]


def reminders(stage, sid):
    return [t for t in user_texts(stage, sid) if REMINDED in t]


def transcript(log):
    with open(log, errors="replace") as f:
        text = f.read()
    return text[text.rfind("transcript:"):]


def journal_files(stage):
    """The day files (not pinned.md)."""
    return sorted(glob.glob(os.path.join(stage, "data", "plasmallm", "journal", "*", "[0-9]*.md")))


def git(*args, cwd):
    subprocess.run(["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid", *args], cwd=cwd, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def first_commit(folder):
    return subprocess.run(["git", "rev-list", "--max-parents=0", "HEAD"], cwd=folder, check=True, capture_output=True,
                          text=True).stdout.split()[-1][:8]


def chats_json(stage):
    return os.path.join(stage, "data", "plasmallm", "chats.json")


def first_run(stage, alpha, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("journal_write files an entry")
    text = (f"Done: the journal's store. Next: its tests. Mail test.person@example.com, key sk-abcdefghijklmnopqrstuv, "
            f"notes in {stage}/notes.txt, on {USER.capitalize()}'s laptop, not the quillons'. {GIT_NAME} wrote it; "
            f"ask PERRIN, ashby or Moltrane (perrin-ashby), not Ashbyton or Mc. {LOCAL_NAME} checked; ask Rose or halvorsk "
            f"about a rose by the white door.\n## 09:00 · not a heading of the app's")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": text}))
    said = answer(phone, "journal_write")
    check(said.startswith("Written in alpha's journal (") and "hands it back to this chat after a compaction" in said,
          "it answers where the entry went, and what happens to it", said)
    check("Private details were taken out" in said, "and that private details were taken out", said)
    files = journal_files(stage)
    check(len(files) == 1 and re.search(r"/journal/alpha-" + first_commit(alpha) + r"/\d{4}-\d\d-\d\d\.md$", files[0]),
          "one file: the day's, in the project's journal folder (its name, its first commit)", files)
    written = open(files[0]).read() if files else ""
    check(written.startswith("# alpha's journal, "), "the day's file starts with its title", written[:80])
    check(re.search(r"^## \d\d:\d\d · tab alpha · .+ · chat " + re.escape(sid) + "$", written, re.M),
          "the entry's heading: the time, the tab, the agent and the chat", written)
    check("(an email address)" in written and "(a key)" in written and "~/notes.txt" in written
          and "test.person@" not in written and "sk-abc" not in written and stage not in written,
          "the email, the key and the home folder's path are taken out", written)
    check("on (the user)'s laptop, not the quillons'." in written and "Quillon's" not in written,
          "and the computer's user name, as a whole word in any case", written)
    check("(the user) wrote it; ask (the user), (the user) or (the user) ((the user)-(the user)), not Ashbyton or Mc." in written
          and not re.search("perrin|moltrane", written, re.I),
          "and git's user.name: the whole name, and each word of 3 letters or more (McMoltrane's too)", written)
    check("(the user) checked; ask (the user) or (the user) about a rose by the white door." in written,
          "and the repository's own user.name; a name that's an everyday word only when written as a name", written)
    check("\n### 09:00 · not a heading" in written, "a line shaped like the app's heading is kept from splitting the entry", written)

    print("journal_read reads it back")
    prompt(phone, sid, "tool journal_read {}")
    said = answer(phone, "journal_read")
    check(said.startswith("The newest 1 of 1 entries in alpha's journal") and "Done: the journal's store." in said
          and "### 09:00 · not a heading" in said, "the newest entries, whole", said[:400])
    prompt(phone, sid, 'tool journal_read {"text": "STORE next"}')
    check(answer(phone, "journal_read").startswith("1 of 1 entries in alpha's journal match"), "by words, any case",
          answer(phone, "journal_read")[:200])
    prompt(phone, sid, 'tool journal_read {"text": "zebra"}')
    check(answer(phone, "journal_read").startswith('No entry in alpha\'s journal has every word of "zebra"'), "and says when none has them",
          answer(phone, "journal_read"))
    prompt(phone, sid, 'tool journal_read {"projects": "all"}')
    said = answer(phone, "journal_read")
    check("every project's journal" in said and " · alpha · tab alpha" in said, "every project's journal, each entry with its project",
          said[:400])

    print("The warning asks for an entry, then one reminder")
    prompt(phone, sid, "context 210000")
    check(reminders(stage, sid) == [], "past 80%: no reminder before the warning has gone")
    prompt(phone, sid, "context 211000")
    warned = [t for t in user_texts(stage, sid) if t.startswith("<system-reminder>") and "This chat's context is at about" in t]
    check(len(warned) == 1 and "with journal_write" in warned[0] and "not in a file of your own" in warned[0]
          and "hands it back to you after the compaction" in warned[0],
          "the warning, with the next message, asks for journal_write, not a file", warned)
    sent = reminders(stage, sid)
    check(len(sent) == 1 and sent[0].startswith("[From Plasma LLM] ") and "a notes file or the to-do list isn't read back" in sent[0]
          and "not the user's message or approval" in sent[0], "the turn ended without an entry: one reminder, a turn of the app's", sent)
    prompt(phone, sid, "context 212000")
    check(len(reminders(stage, sid)) == 1, "the next turn without one: no second reminder")
    prompt(phone, sid, "context 300000")
    check(len(compacts(stage)) == 1 and len(reminders(stage, sid)) == 1, "past the point: compacted, with no reminder again",
          (compacts(stage), len(reminders(stage, sid))))

    print("After the compaction, the chat's last entry comes back")
    prompt(phone, sid, "tool journal_read {\"limit\": 1}")
    back = [t for t in user_texts(stage, sid) if BACK in t]
    check(len(back) == 1 and "Done: the journal's store." in back[0] and back[0].startswith("<system-reminder>"),
          "with the next message, as a reminder block", back)
    check("Gave the agent back its journal entry of " in transcript(log), "the chat says so", transcript(log)[-600:])
    prompt(phone, sid, "context 120000")
    check(len([t for t in user_texts(stage, sid) if BACK in t]) == 1, "once")

    print("The reminder comes before the app's own compaction")
    prompt(phone, sid, "context 210000")
    phone.inbox.clear()
    prompt(phone, sid, "context 300000")
    check(len(reminders(stage, sid)) == 2 and len(compacts(stage)) == 2, "a new warning, no entry: reminded, then compacted",
          (len(reminders(stage, sid)), compacts(stage)))
    shown = transcript(log)
    check(shown.rfind(REMINDED) < shown.rfind("Compacting the chat"), "in the chat too: the reminder, then the compaction",
          shown[-1200:])

    print("An entry written clears it")
    prompt(phone, sid, "context 210000")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Second entry: the reminder works. Next: the panel."}))
    check(len(reminders(stage, sid)) == 2, "the warning's turn wrote one: no reminder")
    entries = re.findall(r"^## ", open(journal_files(stage)[0]).read(), re.M)
    check(len(entries) == 2, "the day's file has both entries", entries)

    print("Refusals")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "x" * 4100}))
    check(answer(phone, "journal_write").startswith("That's 4100 characters: keep an entry under 4000"), "a long entry",
          answer(phone, "journal_write")[:120])
    prompt(phone, sid, 'tool journal_write {"text": "  "}')
    check(answer(phone, "journal_write").startswith("Give the entry's text"), "an empty one", answer(phone, "journal_write"))

    print("Claude compacting by itself mid-turn: the entry goes into that turn")
    given_back = len([t for t in user_texts(stage, sid) if BACK in t])
    prompt(phone, sid, "busy 2\nautocompact")
    steered = [t for t in user_texts(stage, sid) if t.startswith(STEERED_BACK)]
    check(len(steered) == 1 and "Second entry: the reminder works." in steered[0] and "not the user's message" in steered[0]
          and "Done: the journal's store." not in steered[0],
          "the one written since the last compaction, steered in while the turn runs", steered)
    check("Steered: " + STEERED_BACK in phone.texts("agent_message_chunk"), "the agent got it in that turn",
          phone.texts("agent_message_chunk")[-300:])
    check("after it compacted the chat." in transcript(log), "the chat says so", transcript(log)[-600:])
    prompt(phone, sid, "context 1000")
    check(len([t for t in user_texts(stage, sid) if BACK in t]) == given_back, "and not again with the next message",
          [t[:80] for t in user_texts(stage, sid) if BACK in t])

    print("Those written since the last compaction come back, oldest first, 3 at most")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Extra entry A: too old to come back."}))
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Extra entry B: the oldest of three."}))
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Third entry: the cache badge."}))
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Fourth entry: the cold timer."}))
    prompt(phone, sid, "context 300000")
    prompt(phone, sid, "context 1000")
    back = [t for t in user_texts(stage, sid) if BACK in t]
    last = back[-1] if back else ""
    check(0 <= last.find("Extra entry B") < last.find("Third entry") < last.find("Fourth entry")
          and "Extra entry A" not in last and "Second entry" not in last and last.count("(this chat)") == 3,
          "the newest 3 of the 4 since, each marked as this chat's", last)
    check("Gave the agent back its last 3 journal entries (the newest from " in transcript(log), "the chat says so",
          transcript(log)[-600:])
    given_back = len(back)
    prompt(phone, sid, "context 300000")
    prompt(phone, sid, "context 1000")
    back = [t for t in user_texts(stage, sid) if BACK in t]
    last = back[-1] if back else ""
    check(len(back) == given_back + 1 and "Fourth entry" in last and last.count("(this chat)") == 1,
          "compacted again with none written since: just the newest", last)

    print("A new chat gets the tab's last 3, and after its compaction only what's new")
    usual = phone.request("session/new", {"cwd": alpha, "mcpServers": []})["sessionId"]
    prompt(phone, usual, "context 1000")
    recap = [t for t in user_texts(stage, usual) if NEW_CHAT in t]
    first = recap[0] if recap else ""
    check(len(recap) == 1 and 0 <= first.find("Extra entry B") < first.find("Third entry") < first.find("Fourth entry"),
          "the last 3 with its first message", first[:500])
    prompt(phone, usual, "context 300000")
    prompt(phone, usual, "context 1000")
    back = [t for t in user_texts(stage, usual) if BACK in t]
    last = back[-1] if back else ""
    check(len(back) == 1 and "Fourth entry" in last and "Third entry" not in last,
          "after its compaction, just the newest: it had the others", last[:500])

    print("A device's new chat asks for 2 of them (journalEntries, protocol 32)")
    fresh = phone.request("session/new", {"cwd": alpha, "mcpServers": [], "_meta": {"plasmallm": {"journalEntries": 2}}})["sessionId"]
    check(fresh != sid, "a new chat", fresh)
    prompt(phone, fresh, "context 1000")
    recap = [t for t in user_texts(stage, fresh) if NEW_CHAT in t]
    first = recap[0] if recap else ""
    check(len(recap) == 1 and 0 <= first.find("Third entry") < first.find("Fourth entry") and "Second entry" not in first,
          "its first message brings this tab's last 2, oldest first", first[:500])
    check(" started a new chat here. The last one is in History." in transcript(log), "the chat says a device started it",
          transcript(log)[-600:])
    prompt(phone, fresh, "context 300000")
    prompt(phone, fresh, "context 1000")
    back = [t for t in user_texts(stage, fresh) if BACK in t]
    last = back[-1] if back else ""
    check("Third entry" in last and "Fourth entry" in last and "Second entry" not in last, "and 2 again after its compaction, as the device asked",
          last[:500])
    pins_run(stage, alpha, phone, sid, fresh, log)
    return sid


def pins_run(stage, alpha, phone, sid, fresh, log):
    """Pinned notes (TASKLIST item 64): journal_write's pin and unpin, the
    journal's pinned.md, and the ticked ones with every hand-back."""
    print("Pinned notes: journal_write pins one")
    pins_file = os.path.join(os.path.dirname(journal_files(stage)[0]), "pinned.md")
    prompt(phone, fresh, "tool journal_write " + json.dumps({"text": "Keep the backend Qt-only. Mail rules@example.com", "pin": True}))
    said = answer(phone, "journal_write")
    check(said.startswith("Pinned as #1 in alpha's journal.") and "after each compaction" in said
          and "Private details were taken out" in said, "it answers with the note's number and what happens to it", said)
    written = open(pins_file).read() if os.path.exists(pins_file) else ""
    check(written.startswith("# alpha's pinned notes\n") and re.search(
        r"^## \[x\] 1 · \d{4}-\d\d-\d\d \d\d:\d\d · tab alpha · .+ · chat " + re.escape(fresh) + "$", written, re.M)
          and "Keep the backend Qt-only. Mail (an email address)" in written,
          "in the journal's pinned.md: ticked, numbered, when, by whom, private details out", written)
    check("pinned note #1 for every chat in this project" in transcript(log), "the chat says so", transcript(log)[-600:])
    prompt(phone, fresh, "tool journal_write " + json.dumps({"text": "Keep the backend Qt-only. Mail (an email address)", "pin": True}))
    check(answer(phone, "journal_write") == "Couldn't pin it: it's pinned already, as #1.", "the same again: refused",
          answer(phone, "journal_write"))
    prompt(phone, fresh, "tool journal_write " + json.dumps({"text": "y" * 1300, "pin": True}))
    check(answer(phone, "journal_write").startswith("Couldn't pin it: that's 1300 characters: keep a pinned note under 1200"),
          "a long one: refused", answer(phone, "journal_write")[:120])
    prompt(phone, fresh, "tool journal_write " + json.dumps({"text": "Never push on a Friday.\n## [x] not a note of its own", "pin": True}))
    check(answer(phone, "journal_write").startswith("Pinned as #2"), "a second one", answer(phone, "journal_write"))

    print("The ticked ones come back after a compaction, with the entries")
    prompt(phone, fresh, "context 300000")
    sent = compacts(stage)
    check(sent and "Keep every rule and decision the user gave, in their words, except those in the instruction files" in sent[-1]
          and sent[-1].endswith("or in the journal's pinned notes: those come back by themselves."),
          "the app's /compact asks to keep the user's rules in their words, but not the pinned ones again", sent[-1:])
    prompt(phone, fresh, "context 1000")
    back = [t for t in user_texts(stage, fresh) if BACK in t]
    last = back[-1] if back else ""
    check("Pinned notes in this project's journal" in last and last.find("Fourth entry") < last.find("### #1 · ")
          < last.find("Keep the backend Qt-only.") < last.find("### #2 · ") < last.find("Never push on a Friday.")
          < last.find("### [x] not a note of its own"),
          "both notes, after the entries, oldest first, numbered (a heading-shaped line kept in its note)", last[-700:])
    check("journal entries (the newest from " in transcript(log) and "and 2 pinned notes, after the compaction." in transcript(log),
          "the chat says so", transcript(log)[-600:])

    print("unpin unticks one: kept, not sent")
    prompt(phone, fresh, 'tool journal_write {"unpin": 2}')
    check(answer(phone, "journal_write").startswith("Unticked #2: no longer sent"), "it says so", answer(phone, "journal_write"))
    written = open(pins_file).read()
    check(re.search(r"^## \[ \] 2 · ", written, re.M) and "Never push on a Friday." in written, "the file keeps it, unticked",
          written[-300:])
    prompt(phone, fresh, 'tool journal_write {"unpin": 9}')
    check(answer(phone, "journal_write") == "Couldn't untick it: there's no pinned note #9.", "one that isn't there",
          answer(phone, "journal_write"))

    print("One written by hand in the file counts, numbered next")
    with open(pins_file, "a") as f:
        f.write("\n## [x] Write a test for every change.\nAnd look at the result.\n")
    prompt(phone, fresh, "tool journal_read {}")
    said = answer(phone, "journal_read")
    check(said.startswith("Pinned notes, sent to every chat here (2):") and "### #1 · " in said and "### #3\nWrite a test for "
          "every change.\nAnd look at the result." in said and "Never push" not in said,
          "journal_read starts with the ticked ones and their numbers", said[:600])

    print("A new chat's first message brings them")
    newer = phone.request("session/new", {"cwd": alpha, "mcpServers": []})["sessionId"]
    prompt(phone, newer, "context 1000")
    first = [t for t in user_texts(stage, newer) if "Pinned notes in this project's journal" in t]
    first = first[0] if first else ""
    check(first.find("Keep the backend Qt-only.") < first.find("Write a test for every change.") and first.find("#1") >= 0
          and "Never push" not in first and first.find("Write a test") < first.find(NEW_CHAT),
          "the ticked ones, before the journal's entries", first[:900])
    check("and 2 pinned notes" in transcript(log), "the chat says so", transcript(log)[-600:])

    print("What's ticked has a ceiling")
    with open(pins_file, "w") as f:
        f.write("# alpha's pinned notes\n" + "".join(f"\n## [x] {n} · 2026-12-01 10:00 · the user\n\n{str(n) * 1999}\n"
                                                    for n in range(1, 5)))
    prompt(phone, newer, "tool journal_write " + json.dumps({"text": "One more.", "pin": True}))
    check(answer(phone, "journal_write").startswith("Couldn't pin it: the ticked notes would come to more than 8000 characters"),
          "a note past it: refused", answer(phone, "journal_write")[:160])
    with open(pins_file, "a") as f:
        f.write("\n## [x] 5 · 2026-12-01 10:00 · the user\n\nOver the ceiling, ticked by hand.\n")
    prompt(phone, newer, "tool journal_read {}")
    said = answer(phone, "journal_read")
    check(said.startswith("Pinned notes, sent to every chat here (4):") and "Over the ceiling" not in said,
          "one ticked by hand past it isn't sent", said[:80])
    os.remove(pins_file)


def worktree_run(stage, tree, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("A new chat in a worktree starts with the journal's newest entry")
    prompt(phone, sid, "context 1000")
    newest = [t for t in user_texts(stage, sid) if NEWEST in t]
    check(len(newest) == 1 and "Fourth entry: the cold timer." in newest[0] and ", tab alpha · " in newest[0]
          and "Done: the journal's store." not in newest[0], "the newest entry, from the main folder's tab (no transcript here)",
          newest)
    check("journal_read its journal" in (newest[0] if newest else ""), "and how to read the rest", newest)
    check("Told the agent the journal's newest entry" in transcript(log), "the chat says so", transcript(log)[-600:])

    print("An agent toured before the journal existed is told of it, once")
    news = [t for t in user_texts(stage, sid) if NEWS in t]
    check(len(news) == 1 and news[0].startswith("<system-reminder>") and "not a notes file of your own" in news[0],
          "with the first message, a reminder block", news)
    with open(chats_json(stage)) as f:
        told = json.load(f)["folders"].get(tree, {})
    check(told.get("journalTold:claude-acp") == time.strftime("%Y-%m-%d"), "remembered for that folder and agent", told)

    print("Its entries go to the same journal, though renamed")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "From the worktree."}))
    check(answer(phone, "journal_write").startswith("Written in renamed's journal"), "the journal of the same first commit",
          answer(phone, "journal_write"))
    files = journal_files(stage)
    written = open(files[0]).read() if files else ""
    check(len(files) == 1 and "/renamed-" in files[0]
          and re.search(r"^## \d\d:\d\d · tab alpha-wt · .+ · chat " + re.escape(sid) + "$", written, re.M),
          "one journal for the repository's worktrees", (files, written[-300:]))
    check(len([t for t in user_texts(stage, sid) if NEWS in t]) == 1, "the journal's line came once")

    print("A message typed during the turn goes before the reminder")
    prompt(phone, sid, "context 210000")
    prompt(phone, sid, "busy 1.5", then="context 210500")
    said = user_texts(stage, sid)
    waited = [i for i, t in enumerate(said) if t == "context 210500"]
    reminded = [i for i, t in enumerate(said) if REMINDED in t]
    check(len(waited) == 1 and len(reminded) == 1 and waited[0] < reminded[0],
          "the user's message, then the reminder", [t[:60] for t in said[-6:]])


def first_commit_run(stage, gamma, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("A repository with no commit yet: a journal by its path")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "Before the first commit."}))
    check(answer(phone, "journal_write").startswith("Written in gamma's journal"), "written", answer(phone, "journal_write"))
    by_path = os.path.join(stage, "data", "plasmallm", "journal", "gamma-" + hashlib.sha1(gamma.encode()).hexdigest()[:8])
    check(os.path.isdir(by_path), "in a folder named by the path's hash", journal_files(stage))

    print("After the first commit, it carries on, renamed by the commit")
    git("commit", "-q", "--allow-empty", "-m", "start", cwd=gamma)
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "After the first commit."}))
    by_commit = os.path.join(stage, "data", "plasmallm", "journal", "gamma-" + first_commit(gamma))
    files = [f for f in journal_files(stage) if "/gamma-" in f]
    written = open(files[0]).read() if files else ""
    check(len(files) == 1 and files[0].startswith(by_commit + "/") and not os.path.exists(by_path),
          "the folder is renamed by the first commit", files)
    check("Before the first commit." in written and "After the first commit." in written, "with both entries in it", written)
    prompt(phone, sid, "tool journal_read {}")
    check(answer(phone, "journal_read").startswith("The newest 2 of 2 entries in gamma's journal"), "journal_read finds both",
          answer(phone, "journal_read")[:200])


def journal_dir(stage, name, folder):
    return os.path.join(stage, "data", "plasmallm", "journal", name + "-" + first_commit(folder))


def recorded(journal):
    try:
        with open(os.path.join(journal, "folders.txt")) as f:
            return [line.strip() for line in f if line.strip() and not line.startswith("#")]
    except FileNotFoundError:
        return []


def start_run(stage, delta, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("A project with no journal: the agent is asked for the first entry")
    prompt(phone, sid, "context 1000")
    asked = [t for t in user_texts(stage, sid) if START in t]
    check(len(asked) == 1 and asked[0].startswith("<system-reminder>") and "how it's built and checked" in asked[0],
          "with the chat's first message, in a reminder block", asked)
    journal = journal_dir(stage, "delta", delta)
    check(not os.path.exists(journal), "no folder is made before the entry", os.listdir(os.path.dirname(journal)))
    check("This project has no journal yet: asked the agent for its first entry." in transcript(log), "the chat says so",
          transcript(log)[-600:])
    with open(chats_json(stage)) as f:
        told = json.load(f)["folders"].get(delta, {})
    check(told.get("journalAsked:claude-acp") == os.path.basename(journal), "remembered for that folder, agent and journal", told)
    prompt(phone, sid, "context 2000")
    check(len([t for t in user_texts(stage, sid) if START in t]) == 1, "asked once in a chat")
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "First entry: delta's store."}))
    check(answer(phone, "journal_write").startswith("Written in delta's journal"), "the first entry is written",
          answer(phone, "journal_write"))
    check(recorded(journal) == [delta], "and the journal records the project's folder", recorded(journal))

    print("Every known project's journal records its folder, once a run")
    alpha_journal = glob.glob(os.path.join(stage, "data", "plasmallm", "journal", "renamed-*"))[0]
    deadline = time.time() + 10
    while recorded(alpha_journal) != [os.path.join(stage, "alpha")] and time.time() < deadline:
        time.sleep(0.2)
    check(recorded(alpha_journal) == [os.path.join(stage, "alpha")], "alpha's, though its tab isn't open (its main folder)",
          recorded(alpha_journal))


def rewritten_run(stage, delta, old, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("After the history is rewritten, the journal is found by its record")
    prompt(phone, sid, "context 1000")
    said = user_texts(stage, sid)
    check(any("First entry: delta's store." in t for t in said), "a new chat gets the entry from before the rewrite",
          [t[:80] for t in said])
    check(not any(START in t for t in said), "and isn't asked for a first entry")
    check("Found this project's journal by its folder" in transcript(log), "the chat says so", transcript(log)[-600:])
    journal = journal_dir(stage, "delta", delta)
    check(os.path.isdir(journal) and not os.path.exists(old), "the journal is renamed by the new first commit",
          os.listdir(os.path.dirname(journal)))
    check(recorded(journal) == [delta], "with its record", recorded(journal))
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "After the rewrite."}))
    files = glob.glob(os.path.join(journal, "*.md"))
    written = open(files[0]).read() if files else ""
    check(len(files) == 1 and "First entry: delta's store." in written and "After the rewrite." in written,
          "and both entries are in one journal", (files, written[-300:]))


def write_run(stage, folder, text, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": text}))
    check(answer(phone, "journal_write").startswith("Written in "), "written", answer(phone, "journal_write"))
    return sid


def replaced_run(stage, eps, old, log):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", init_params())["_meta"]["plasmallm"]["sessionId"]

    print("Another project made in the same folder starts its own journal")
    prompt(phone, sid, "context 1000")
    said = user_texts(stage, sid)
    check(not any("The old project's entry." in t for t in said), "the other project's entries aren't handed to it",
          [t[:80] for t in said])
    check(len([t for t in said if START in t]) == 1, "its agent is asked for a first entry: a new journal")
    check("This folder had another project's journal (eps-" in transcript(log), "the chat says so", transcript(log)[-600:])
    files = glob.glob(os.path.join(old, "*.md"))
    check(len(files) == 1 and "The old project's entry." in open(files[0]).read(), "the other journal is kept as it was", files)
    check(recorded(old) == [], "without this folder in its record", recorded(old))
    prompt(phone, sid, "tool journal_write " + json.dumps({"text": "The new project's entry."}))
    journal = journal_dir(stage, "eps", eps)
    files = glob.glob(os.path.join(journal, "*.md"))
    written = open(files[0]).read() if files else ""
    check(journal != old and len(files) == 1 and "The new project's entry." in written and "old project" not in written,
          "the new project's entry goes to its own journal", (journal, files))
    check(recorded(journal) == [eps], "which records the folder", recorded(journal))


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    stage = tempfile.mkdtemp(prefix="plasmallm-journal-")
    alpha, tree, gamma = os.path.join(stage, "alpha"), os.path.join(stage, "alpha-wt"), os.path.join(stage, "gamma")
    delta, eps = os.path.join(stage, "delta"), os.path.join(stage, "eps")
    for folder in (alpha, gamma, delta, eps, os.path.join(stage, "claude"), os.path.join(stage, "config", "plasmallm")):
        os.makedirs(folder)
    with open(os.path.join(stage, ".gitconfig"), "w") as f:
        f.write(f"[user]\n\tname = {GIT_NAME}\n")
    git("init", "-q", "-b", "main", cwd=gamma)
    git("init", "-q", "-b", "main", cwd=delta)
    git("commit", "-q", "--allow-empty", "-m", "start", cwd=delta)
    git("init", "-q", "-b", "main", cwd=eps)
    git("commit", "-q", "--allow-empty", "-m", "old project", cwd=eps)
    git("init", "-q", "-b", "main", cwd=alpha)
    git("config", "user.name", LOCAL_NAME, cwd=alpha)
    with open(os.path.join(alpha, "README.md"), "w") as f:
        f.write("alpha\n")
    git("add", "README.md", cwd=alpha)
    git("commit", "-q", "-m", "start", cwd=alpha)
    git("worktree", "add", "-q", "-b", "side", tree, cwd=alpha)
    print(f"Working in {stage}")
    log = None
    ok = False
    try:
        print("A chat in alpha")
        app, log = start_app(stage, "first", alpha)
        try:
            first_run(stage, alpha, log)
        finally:
            stop_app(app)
        print("A chat in its worktree, the journal renamed, the agent toured before the journal")
        hashed = glob.glob(os.path.join(stage, "data", "plasmallm", "journal", "alpha-*"))
        os.rename(hashed[0], re.sub(r"alpha-([0-9a-f]{8})$", r"renamed-\1", hashed[0]))
        with open(chats_json(stage)) as f:
            memory = json.load(f)
        memory.setdefault("folders", {}).setdefault(tree, {})["welcomed:claude-acp"] = "2026-11-01"
        with open(chats_json(stage), "w") as f:
            json.dump(memory, f)
        app, log = start_app(stage, "worktree", tree, welcome=True, steering=False)
        try:
            worktree_run(stage, tree, log)
        finally:
            stop_app(app)
        print("A chat in gamma, a repository with no commit yet")
        app, log = start_app(stage, "fresh", gamma)
        try:
            first_commit_run(stage, gamma, log)
        finally:
            stop_app(app)
        print("A chat in delta, a project with no journal yet; alpha's journal without its record")
        os.remove(os.path.join(glob.glob(os.path.join(stage, "data", "plasmallm", "journal", "renamed-*"))[0], "folders.txt"))
        app, log = start_app(stage, "start", delta, welcome=True, welcome_offscreen=True)
        try:
            start_run(stage, delta, log)
        finally:
            stop_app(app)
        print("delta's history rewritten: a new first commit")
        old = journal_dir(stage, "delta", delta)
        git("checkout", "-q", "--orphan", "fresh", cwd=delta)
        git("commit", "-q", "--allow-empty", "-m", "again", cwd=delta)
        git("branch", "-q", "-D", "main", cwd=delta)
        git("branch", "-q", "-m", "main", cwd=delta)
        check(journal_dir(stage, "delta", delta) != old, "the first commit changed")
        app, log = start_app(stage, "rewritten", delta, welcome=True, welcome_offscreen=True)
        try:
            rewritten_run(stage, delta, old, log)
        finally:
            stop_app(app)
        print("A chat in eps, then another project made in its folder")
        app, log = start_app(stage, "eps", eps, welcome=True, welcome_offscreen=True)
        try:
            write_run(stage, eps, "The old project's entry.", log)
        finally:
            stop_app(app)
        old = journal_dir(stage, "eps", eps)
        shutil.rmtree(os.path.join(eps, ".git"))
        git("init", "-q", "-b", "main", cwd=eps)
        git("commit", "-q", "--allow-empty", "-m", "new project", cwd=eps)
        check(journal_dir(stage, "eps", eps) != old, "a new first commit, the old one gone")
        app, log = start_app(stage, "replaced", eps, welcome=True, welcome_offscreen=True)
        try:
            replaced_run(stage, eps, old, log)
        finally:
            stop_app(app)
        for name in ("first", "worktree", "fresh", "start", "rewritten", "eps", "replaced"):
            with open(os.path.join(stage, name + ".log"), errors="replace") as f:
                errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
            check(not errors, f"no QML errors ({name} run)", errors[:5])
        ok = True
    except Exception as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        print(f"The window's output: {log}")
        sys.exit(1)
    finally:
        if ok:
            shutil.rmtree(stage, ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
