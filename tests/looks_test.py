#!/usr/bin/env python3
"""Tests, headless, the reminder to look at several things at once (TASKLIST
75, src/agentlooks.cpp, SearchAnswers::looksIn), with the mock agent's busy
turns and a usage report at each step's start and end, as Claude's adapter
sends them.

    python3 tests/looks_test.py

Two windows, side by side. On, a turn for each:
- told: three steps in a row with one look each (a sed, a git log, a grep)
  bring the reminder into the turn, shown folded; a subagent's calls between
  don't count.
- capped: fifteen such steps, Reads too, bring three, no more.
- not told: two looks, then a step that does something else, looks at three
  things in one command or makes two calls, over and over.
- small: the same steps in a chat under 80k tokens.
Off: the setting off, the first turn brings nothing.
"""

import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
import search_answer_test as sa  # noqa: E402

check = pt.check
TOLD = r"Steered: \[From Plasma LLM\] Your last 3 steps each looked at one thing\. Every step reads this whole chat again, about (\d+)k tokens, " \
    r"which costs about as much as (\d+)k tokens of results\."


class Steps:
    """The lines of a busy turn, its context growing with each step."""

    def __init__(self, seconds, used):
        self.lines, self.used = [f"busy {seconds} {used}"], used

    def step(self, *calls):
        self.used += 100
        self.lines += [f"usage {self.used}", *calls]
        self.used += 100
        self.lines += [f"usage {self.used}", "wait 0.05"]
        return self

    def text(self):
        return "\n".join(self.lines)


LOOK = "run grep -rn save_store src"
QUOTED = 'run grep -rn "a > b" src'  # a look: its > writes no file
# Steps that aren't one look: each comes after two that are.
OTHERS = [["run sed -i s/a/b/ store.py"], ["run cat store.py > copy.py"], ["run find . -name '*.pyc' -delete"], ["run python3 app.py"],
          ["run git commit -m 'save > load'"], ["run cat store.py; cat app.py; head -5 cli.py"], [LOOK, "read app.py 1 20"],
          ["run for f in *.py; do cat $f; done"], ["run ls | xargs rm"]]


def turns():
    told = Steps(1, 194000).step("run cd /tmp && sed -n 1,20p store.py 2>/dev/null")
    told.step("run rtk git log --oneline -5 | head", "subrun python3 tests/run_all.py").step(QUOTED)
    capped = Steps(1, 120000)
    for n in range(15):
        capped.step("read store.py 1 20" if n % 3 == 1 else LOOK)
    capped.lines.append("wait 0.5")
    others = Steps(1, 120000)
    for calls in OTHERS:
        others.step(LOOK).step(QUOTED).step(*calls)
    small = Steps(1, 40000)
    for _ in range(6):
        small.step(LOOK)
    return [t.text() for t in (told, capped, others, small)]


def main():
    sa.FOLDED["looks"] = ["reminded the agent to look at several things at once", "Every step reads this whole chat again"]
    sa.FOLDED["looks-off"] = sa.FOLDED["looks"][:1]
    runs = [sa.start("looks", turns()), sa.start("looks-off", turns()[:1], "lookReminders=false\n")]
    try:
        r, off = [sa.finish(run) for run in runs]
        parts = re.split(r"Working for \d+ seconds\.", r["transcript"])[1:]
        found = [re.findall(TOLD, part) for part in parts]
        check(len(parts) == 4, "four turns", len(parts))
        check(found[0] == [("194", "5")], "told: once, after three steps with one look each, with the chat's size", found[0])
        check(r["folded"] == [True, False], "told: folded to one line in the chat, its text hidden", r["folded"])
        check(len(found[1]) == 3, "capped: three in a turn, no more", len(found[1]))
        check(found[2] == [], "not told: a step that does more, combines three or makes two calls starts the count again", found[2])
        check(found[3] == [], "small: nothing under 80k tokens", found[3])
        check(str(r["applog"]).count("Reminded the agent to look") == 4, "each is in the app's log")
        check(not re.findall(TOLD, off["transcript"]) and "Working for" in off["transcript"] and off["folded"] == [False],
              "off: no reminder with the setting off", off["folded"])
    except (AssertionError, AttributeError, KeyError, ValueError, IndexError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {', '.join(run['work'] for run in runs)})")
        sys.exit(1)
    for run in runs:
        shutil.rmtree(run["work"], ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
