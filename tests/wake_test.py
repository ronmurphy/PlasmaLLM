#!/usr/bin/env python3
"""Tests the agent's wake_me tool headless, with the mock agent calling it as
Claude would: the refusals, replacing and cancelling, and being woken by a
command finishing in a terminal tab, by a file appearing (during a turn, so
the message waits for the turn's end), and by time.

    python3 tests/wake_test.py

Four headless runs (tests/headless.sh, bash as the shell); needs a build with
the terminal module. Leaves the runs' folders when something fails.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
passed = 0
WOKE = "Plasma LLM woke you, as you asked with wake_me (this message was sent automatically): "


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def run(calls, timeout, screenshot=False):
    """Runs one prompt of tool calls; returns (work folder, the tools' answers, the prompts the agent got)."""
    work = tempfile.mkdtemp(prefix="plasmallm-wake-")
    prompt = "\n".join(f"tool {name} {json.dumps(args)}" for name, args in calls)
    args = [os.path.join(ROOT, "tests", "headless.sh"), "--prompt", prompt, "--auto-approve", "allow"]
    if screenshot:
        args += ["--screenshot", os.path.join(work, "shot.png")]
    env = dict(os.environ, WORK=work, TIMEOUT=str(timeout), SHELL="/bin/bash")
    subprocess.run(args, env=env, stdout=subprocess.DEVNULL, check=False)
    log = open(os.path.join(work, "preview.log"), errors="replace").read()
    names = "|".join(sorted({re.escape(name) for name, _ in calls}))
    said = re.findall(rf"`({names})` said: (.*?)(?=\n> |\n`(?:{names})`|\nDone\.|\nqml: |\Z)", log, re.S)
    # The window prints the chat after each turn: the prompts the agent got, in order.
    prompts = []
    for text in re.findall(r"^## You\n\n(.*?)(?=\n\n## |\n\n> |\nqml: |\Z)", log, re.S | re.M):
        if text not in prompts:
            prompts.append(text)
    errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror", line)]
    # The chat is printed after every turn, so a woken turn repeats the answers: keep the first.
    return work, [text.strip() for _, text in said][:len(calls)], prompts, errors


def main():
    works = []
    try:
        print("Asking, replacing, cancelling, and a command in a terminal tab")
        calls = [
            ("wake_me", {}),
            ("wake_me", {"terminal": "own"}),
            ("wake_me", {"minutes": 0.05}),
            ("wake_me", {"file": "out.txt"}),
            ("wake_me", {"cancel": True}),
            ("wake_me", {"cancel": True}),
            ("terminal_send", {"text": "sleep 6; echo built-ok\n", "terminal": "own", "wait_seconds": 0}),
            ("wake_me", {"terminal": "own", "note": "check the build", "minutes": 5}),
        ]
        work, answers, prompts, errors = run(calls, 40)
        works.append(work)
        check(len(answers) == len(calls), "every tool call was answered", answers)
        check("Say when to wake you" in answers[0], "nothing to wait for is refused", answers[0])
        check("You have no terminal tab" in answers[1], "a terminal tab that isn't there is refused", answers[1])
        check(re.match(r"You'll be woken in 3 seconds \(at [^)]+\):", answers[2]), "a wake in some minutes", answers[2])
        check(answers[3].startswith("You'll be woken when out.txt appears:"), "asking again replaces it: a file not there yet", answers[3])
        check(answers[4] == "Cancelled: you won't be woken.", "cancel", answers[4])
        check(answers[5].startswith("Nothing to cancel"), "cancel with nothing waiting", answers[5])
        check(answers[7].startswith("You'll be woken when the command in the terminal tab “Agent” finishes, or in 5 minutes (at "),
              "a command in its own terminal tab, with minutes as the limit", answers[7])
        woke = [p for p in prompts if p.startswith(WOKE)]
        check(len(woke) == 1, "it was woken once (the replaced and cancelled wakes never fired)", woke)
        check("the command in the terminal tab “Agent” finished.\nYour note: check the build" in woke[0],
              "by the command finishing, with its note", woke[0][:300])
        check("built-ok" in woke[0], "and the tab's last lines", woke[0][-300:])
        check(not errors, "no QML errors", errors)

        print("A file appearing during the turn")
        calls = [
            ("wake_me", {"file": "out.txt"}),
            ("terminal_send", {"text": "sleep 1; echo hi > out.txt\n", "terminal": "own", "wait_seconds": 8}),
        ]
        work, answers, prompts, errors = run(calls, 30)
        works.append(work)
        check(len(answers) == 2 and "hi > out.txt" in answers[1], "the file was written while the turn ran", answers)
        woke = [p for p in prompts if p.startswith(WOKE)]
        check(len(woke) == 1 and woke[0] == WOKE + "out.txt appeared.", "woken by it once the turn had ended", woke)
        turns = [p for p in prompts if p.startswith("tool ") or p.startswith(WOKE)]
        check(turns[-1].startswith(WOKE), "after the turn that asked", turns)
        check(not errors, "no QML errors", errors)

        print("The strip above the message box")
        work, answers, prompts, errors = run([("wake_me", {"minutes": 30})], 25, screenshot=True)
        works.append(work)
        check(os.path.exists(os.path.join(work, "shot.png")), "a screenshot while it waits (look at it)")

        print("Time")
        work, answers, prompts, errors = run([("wake_me", {"minutes": 0.05, "note": "time's up"})], 25)
        works.append(work)
        woke = [p for p in prompts if p.startswith(WOKE)]
        check(woke == [WOKE + "3 seconds passed.\nYour note: time's up"], "woken after the time, with its note", woke)
        check(not errors, "no QML errors", errors)
    except Exception as e:
        print(f"FAILED after {passed} checks: {e}\nThe runs' folders: {' '.join(works)}")
        sys.exit(1)
    print(f"All {passed} checks passed. The strip: {works[2]}/shot.png")
    for work in works[:2] + works[3:]:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
