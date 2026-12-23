#!/usr/bin/env python3
"""Headless test of the prompt cache (TASKLIST item 60, src/promptcache.cpp):
Plasma LLM reads a Claude chat's last request from Claude Code's transcript
(its time, the tokens it sent, and whether its cache lasts an hour or five
minutes), shows the minutes left as a meter under the tab's pixel person
(a block per 10 minutes, iced over when cold), and compacts a big chat that's idle until five minutes
before its cache would go cold, while the cache still holds it: once, never
for a small chat, a five-minute cache or one already cold, and never after a
compaction the transcript shows, or when it's too late by the time the app
gets to it. After a sleep that leaves time enough it still is. An agent waiting with wake_me for a file (or
a command), or for a time before the cache goes cold, is left alone; one
waiting longer, or for a device or a note, is compacted and still woken
after. A subagent's requests don't count.
Phones get it in each tab's state (companion protocol 26; after a
compaction too, from 27), and the Claude plan's use, the 5-hour session
and the week, for their usage bar (28).

    python3 tests/prompt_cache_test.py            (after building)

The window runs offscreen with the mock agent; the transcript is written by
the test, as Claude Code would. PROMPT_CACHE_TEST_PORT picks the port
(default 18791).
"""

import datetime
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
import compact_test as ct  # noqa: E402
from phone_test import OWN_PHONE, OWN_TABLET, Phone, check, wait_for_log  # noqa: E402

pt.PORT = ct.PORT = PORT = int(os.environ.get("PROMPT_CACHE_TEST_PORT", "18791"))
WARM = "Compacting the chat while its prompt cache is still warm"


def stamp(minutes_ago):
    when = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(minutes=minutes_ago)
    return when.strftime("%Y-%m-%dT%H:%M:%S.") + f"{when.microsecond // 1000:03d}Z"


def request(minutes_ago, read, written, ttl="1h", sidechain=False):
    """An assistant line as Claude Code writes it, with its request's usage."""
    return {"parentUuid": None, "isSidechain": sidechain, "type": "assistant", "timestamp": stamp(minutes_ago),
            "message": {"role": "assistant", "content": [{"type": "text", "text": "Done."}],
                        "usage": {"input_tokens": 4, "cache_creation_input_tokens": written, "cache_read_input_tokens": read,
                                  "cache_creation": {"ephemeral_5m_input_tokens": written if ttl == "5m" else 0,
                                                     "ephemeral_1h_input_tokens": written if ttl == "1h" else 0},
                                  "output_tokens": 12}}}


def boundary(minutes_ago):
    return {"parentUuid": None, "isSidechain": False, "type": "system", "subtype": "compact_boundary",
            "content": "Conversation compacted", "timestamp": stamp(minutes_ago),
            "compactMetadata": {"trigger": "manual", "preTokens": 150000}}


def write(path, lines):
    with open(path, "w") as f:
        f.write("".join(json.dumps(line, separators=(",", ":")) + "\n" for line in lines))


def cache_after(phone, sid, log, text="context 1000"):
    """A turn, then the cache as read after it (1.5 s later) and any compaction it sent."""
    before = open(log, errors="replace").read().count("prompt cache:")
    ct.prompt(phone, sid, text)
    end = time.time() + 6
    while time.time() < end and open(log, errors="replace").read().count("prompt cache:") == before:
        ct.read_more(phone, 0.3)
    ct.read_more(phone, 2.5)  # a compaction it starts, and its turn
    line = ct.last_log(log, "prompt cache:")
    match = re.search(r"prompt cache: (\{.*?\}) meters: (\[.*?\])", line)
    return (json.loads(match.group(1)), json.loads(match.group(2))) if match else ({}, None)


def app_log(phone, sid):
    """What the app's log says of the prompt cache, through the agent's read_log."""
    ct.prompt(phone, sid, "tool read_log " + json.dumps({"source": "app", "contains": "prompt cache", "lines": 5}))
    return ct.replies(phone)


def phone_cache(phone):
    """The cache in the newest state the phone got (protocol 26), or None."""
    states = [m for m in phone.inbox if m.get("method") == "_plasmallm/state"]
    return states[-1]["params"]["tabs"][0].get("cache") if states else None


def phone_plan(phone):
    """The plan's use in the newest state the phone got (protocol 28), or None."""
    states = [m for m in phone.inbox if m.get("method") == "_plasmallm/state"]
    return states[-1]["params"].get("plan") if states else None


def late_timer(app, phone, sid, log, path):
    """The compaction's timer fires after its time: the app is frozen as soon as it
    set the timer, until the cache has under a minute left."""
    phone.inbox.clear()
    before = open(log, errors="replace").read().count("prompt cache:")
    last = time.time() - (58 * 60 + 50)
    write(path, [request(58 + 50 / 60, 140000, 10000)])
    phone.request("session/prompt", {"sessionId": sid, "prompt": [{"type": "text", "text": "context 1000"}]})
    end = time.time() + 6
    while open(log, errors="replace").read().count("prompt cache:") == before:
        if time.time() > end:
            raise TimeoutError("the app didn't read the cache")
        time.sleep(0.02)
    app.send_signal(signal.SIGSTOP)
    try:
        time.sleep(max(0, last + 59 * 60 + 2 - time.time()))
    finally:
        app.send_signal(signal.SIGCONT)
    ct.read_more(phone, 3)


def build_clock(stage):
    """The preloaded library that moves the app's time of day on (clock_shift.c), and its file."""
    library, shift = os.path.join(stage, "clock_shift.so"), os.path.join(stage, "clock_shift")
    subprocess.run([os.environ.get("CC", "cc"), "-shared", "-fPIC", "-O1", "-o", library,
                    os.path.join(pt.ROOT, "tests", "clock_shift.c")], check=True)
    sleep_for(shift, 0)
    return library, shift


def sleep_for(shift, minutes):
    """Moves the app's time of day on, its timers not: the computer slept that long. Never back: the meter keeps the latest time."""
    with open(shift, "r+b" if os.path.exists(shift) else "wb") as f:
        f.write(struct.pack("=q", int(minutes * 60000)))


def short_sleep(phone, stage, sid, log, path, shift):
    """Asleep for most of the wait, awake again with 4 minutes of the cache left."""
    before = len(ct.compacts(stage))
    write(path, [request(40, 140000, 10000)])
    cache_after(phone, sid, log)
    check(len(ct.compacts(stage)) == before, "20 minutes left: not compacted yet", ct.compacts(stage))
    sleep_for(shift, 16)
    end = time.time() + 40  # the time is checked every 30 s
    while time.time() < end and len(ct.compacts(stage)) == before:
        ct.read_more(phone, 0.5)
    check(len(ct.compacts(stage)) == before + 1, "awake again with 4 minutes left: compacted, not when its timer would have run out",
          ct.compacts(stage))


def run(app, stage, alpha, log, shift):
    wait_for_log(log, "phone access: Listening on laptop:%d" % PORT)
    phone = Phone(OWN_PHONE, "phone")
    sid = phone.request("initialize", ct.init_params())["_meta"]["plasmallm"]["sessionId"]
    folder = os.path.join(stage, ".claude", "projects", ct.encode_cwd(alpha))
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, sid + ".jsonl")

    print("Warm: the minutes left, from the transcript's last request")
    write(path, [request(90, 0, 120000), request(30, 140000, 10000)])
    cache, badges = cache_after(phone, sid, log)
    cold_in = (cache.get("coldAt", 0) / 1000 - time.time()) / 60
    check(29 <= cold_in <= 30.1 and cache.get("ttl") == 3600 and cache.get("tokens") == 150004,
          "an hour's cache, its 150K tokens, cold in 30 minutes", (cache, cold_in))
    check(badges == ["3"], "the meter under the pixel person: 3 blocks of 10 minutes", badges)
    check(ct.compacts(stage) == [], "not compacted: there's time yet")
    check(phone_cache(phone) == {"coldAt": cache.get("coldAt"), "ttl": 3600, "tokens": 150004},
          "phones get it too, in the tab's state (protocol 26)", phone_cache(phone))

    print("Cooling and cold")
    write(path, [request(52, 140000, 10000)])
    cache, badges = cache_after(phone, sid, log)
    check(badges == ["1"] and ct.compacts(stage) == [], "8 minutes left: 1 block, not compacted yet", (badges, ct.compacts(stage)))
    write(path, [request(120, 140000, 10000)])
    cache, badges = cache_after(phone, sid, log)
    check(badges == ["cold"], "two hours on: iced over", badges)
    check(ct.compacts(stage) == [], "already cold: no compaction (it would send the whole chat anyway)")

    print("The timer fires too late")
    late_timer(app, phone, sid, log, path)
    said = app_log(phone, sid)
    check(ct.compacts(stage) == [] and "too late to compact first" in said,
          "the cache as good as cold by then: not compacted (the app's log says so)", (ct.compacts(stage), said[-400:]))

    print("Not while the agent waits with wake_me for a file, or for a time before cold")
    write(path, [request(56, 140000, 10000)])
    cache_after(phone, sid, log, 'tool wake_me {"file": "out.txt", "minutes": 180}')
    said = app_log(phone, sid)
    check(ct.compacts(stage) == [] and "waits with wake_me for a command or a file: not compacted" in said,
          "4 minutes left, but it's in the middle of a task: not compacted, whatever its timer (the app's log says so)",
          (ct.compacts(stage), said[-400:]))
    cache_after(phone, sid, log, 'tool wake_me {"minutes": 2}')
    said = app_log(phone, sid)
    check(ct.compacts(stage) == [] and "wake_me wakes the agent before that: not compacted" in said,
          "woken in 2 minutes, before it goes cold: not compacted", (ct.compacts(stage), said[-400:]))

    print("Compacted while still warm")
    ct.prompt(phone, sid, 'tool wake_me {"cancel": true}')
    ct.read_more(phone, 4)
    sent = ct.compacts(stage)
    check(len(sent) == 1 and sent[0].startswith("/compact " + ct.INSTRUCTIONS), "the wait cancelled: /compact, with the user's instructions",
          sent)
    shown = ct.transcript(log)
    check(WARM + ": idle for 56 min, and its 150k tokens would be sent in full" in shown, "the chat says why", shown[-700:])
    check(ct.app_turn_ended(phone, sid), "as a turn of the app's own")
    ct.read_more(phone, 3)
    check(len(ct.compacts(stage)) == 1, "once: the transcript not showing it doesn't bring another", ct.compacts(stage))

    print("After the compaction, as Claude writes it down")
    compaction = boundary(1)
    write(path, [request(56, 140000, 10000), compaction])
    cache, badges = cache_after(phone, sid, log)
    compacted_at = int(datetime.datetime.fromisoformat(compaction["timestamp"].replace("Z", "+00:00")).timestamp() * 1000)
    check(cache.get("compacted") is True and cache.get("tokens") == 0 and badges == ["cold"]
          and cache.get("coldAt") == compacted_at,
          "compacted since its last request: iced over from the compaction on, not the plain bar of a full meter "
          "(the next message sends only the summary)", (cache, badges))
    check(phone_cache(phone) == {"coldAt": cache.get("coldAt"), "ttl": 300, "tokens": 0, "compacted": True},
          "phones get it cold too (protocol 27)", phone_cache(phone))
    write(path, [request(56, 140000, 10000), boundary(1), request(0.5, 0, 9000)])
    cache, badges = cache_after(phone, sid, log)
    check(badges == ["6"] and cache.get("tokens") == 9004, "its next request: a small chat, warm again (6 blocks)", (cache, badges))
    check((phone_cache(phone) or {}).get("tokens") == 9004, "and phones get the new one", phone_cache(phone))

    print("Compacted when the agent waits past cold")
    write(path, [request(56, 140000, 10000)])
    cache_after(phone, sid, log, 'tool wake_me {"minutes": 180}')
    check(len(ct.compacts(stage)) == 2, "a 3-hour timer, 4 minutes left: compacted", ct.compacts(stage))
    write(path, [request(56, 140000, 10000)])
    cache_after(phone, sid, log, 'tool wake_me {"minutes": 3.9}')
    check(len(ct.compacts(stage)) == 3, "a timer ending just as it goes cold: compacted too", ct.compacts(stage))
    ct.prompt(phone, sid, 'tool wake_me {"cancel": true}')
    check("Cancelled: you won't be woken." in ct.replies(phone), "the timer was still on after it", ct.replies(phone)[-300:])
    write(path, [request(56, 140000, 10000)])
    cache_after(phone, sid, log, 'tool wake_me {"device": "leaves", "note": "look at the tablet"}')
    check(len(ct.compacts(stage)) == 4, "waiting for a device, with no timer: compacted", ct.compacts(stage))
    write(path, [request(56, 140000, 10000), boundary(0)])
    phone.inbox.clear()
    tablet = Phone(OWN_TABLET, "tablet")
    tablet.initialize()
    tablet.close()
    woke = phone.wait(lambda m: m.get("method") == "session/update"
                      and m["params"]["update"].get("sessionUpdate") == "user_message_chunk"
                      and "woke you" in m["params"]["update"]["content"].get("text", ""), what="the wake")
    check("Your note: look at the tablet" in woke["params"]["update"]["content"]["text"],
          "and still woken after the compaction, with its own note", woke)
    # The mock agent asks for permission in that turn, as in any plain one.
    # Stopped there: finished, its context would pass the user's own point.
    phone.wait(lambda m: m.get("method") == "session/request_permission", what="permission request")
    phone.send({"jsonrpc": "2.0", "method": "session/cancel", "params": {"sessionId": sid}})
    end = time.time() + 20
    while not ct.app_turn_ended(phone, sid):
        if time.time() > end:
            raise TimeoutError("the wake's turn never ended")
        ct.read_more(phone, 0.3)

    print("Left alone")
    write(path, [request(56, 40000, 10000)])
    cache, badges = cache_after(phone, sid, log)
    check(len(ct.compacts(stage)) == 4, "a 50K chat: not compacted (Settings: from 100K)", ct.compacts(stage))
    write(path, [request(4, 140000, 10000, ttl="5m")])
    cache, badges = cache_after(phone, sid, log)
    check(cache.get("ttl") == 300 and badges == ["1"], "a five-minute cache: 1 block", (cache, badges))
    check(len(ct.compacts(stage)) == 4, "and not compacted: it would be at every pause", ct.compacts(stage))
    write(path, [request(30, 0, 150000), request(0.2, 9000, 500, sidechain=True)])
    cache, badges = cache_after(phone, sid, log)
    check(badges == ["3"] and cache.get("tokens") == 150004, "a subagent's later request doesn't count: its cache is its own",
          (cache, badges))
    write(path, [request(30, 140000, 10000, ttl="none")])
    cache, badges = cache_after(phone, sid, log)
    check(cache.get("ttl") == 300, "a request that only read the cache, with no other: five minutes, Anthropic's default", cache)

    print("The plan's use, for the phone's usage bar (protocol 28)")
    check(phone_plan(phone) is not None and phone_plan(phone).get("session") == 12 and phone_plan(phone).get("week") == 15,
          "phones get the plan's use from Claude's replies: the 5-hour session and the week, in percent", phone_plan(phone))
    ct.prompt(phone, sid, "plan 30 85")
    ct.read_more(phone, 2)
    plan = phone_plan(phone) or {}
    now = time.time() * 1000
    check(plan.get("session") == 30 and plan.get("week") == 85, "a new state when they change", plan)
    check(abs(plan.get("sessionResetsAt", 0) - (now + 3600 * 1000)) < 60000
          and abs(plan.get("weekResetsAt", 0) - (now + 5 * 86400 * 1000)) < 60000,
          "with when each resets, in ms", plan)

    # Last, as the app's clock stays ahead after it.
    print("The computer sleeps for a while")
    short_sleep(phone, stage, sid, log, path, shift)


def main():
    stage = tempfile.mkdtemp(prefix="plasmallm-cache-")
    alpha = os.path.join(stage, "alpha")
    os.makedirs(alpha)
    log = None
    try:
        library, shift = build_clock(stage)
        os.environ.update(LD_PRELOAD=library, CLOCK_SHIFT_FILE=shift)
        app, log = ct.start_app(stage, "cache", alpha)
        del os.environ["LD_PRELOAD"]
        try:
            run(app, stage, alpha, log, shift)
        finally:
            ct.stop_app(app)
        with open(log, errors="replace") as f:
            errors = [line for line in f.read().splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors", errors[:5])
    except Exception as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        print(f"The window's output: {log}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")
    shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    main()
