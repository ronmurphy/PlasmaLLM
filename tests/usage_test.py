#!/usr/bin/env python3
"""Tests, headless, the agent's view of its usage (TASKLIST 45,
src/agentusage.cpp): the context_check and week_check tools, and the warning
at 80 %, with the mock agent.

    python3 tests/usage_test.py

Two windows, side by side, each compacting at 250k tokens (the default):
- steer (an agent that takes messages into its turn, as Claude): at 100k
  nothing; past 80 % in the middle of a turn, the warning goes into that
  turn, once; context_check and week_check answer; the plan's 5-hour
  session past 80 % at a turn's very end goes with the next message, in it
  and as a line in the chat; a compaction re-arms the context's warning,
  which comes again at the next crossing; both tools are offered.
- plain (an agent that can't be steered): the warnings, the chat's and the
  plan's at once, wait for the next message, as one line in the chat; the
  app starts no turn of its own for them.

Each run's chat shows its last warning folded to one line of short facts.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property int finished: 0
    property real t0: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function text() { return s(0).chat.transcript(); }
    function send(t) { s(0).sendPrompt(t, []); }
    function findIn(item, match) {
        if (match(item)) return item;
        for (let k = 0; k < item.children.length; ++k) {
            const found = findIn(item.children[k], match);
            if (found) return found;
        }
        return null;
    }
    function shown(t) { return !!findIn(win.contentItem, c => c.visible && typeof c.text === "string" && c.text.indexOf(t) >= 0 && c.textFormat !== undefined); }
    function dump() {
        // The warnings, folded to one line in the chat (TASKLIST 45): the
        // short facts shown, the text hidden.
        console.log("FOLDED " + JSON.stringify(@FOLDED@.map(t => shown(t))));
        console.log("TRANSCRIPT " + JSON.stringify(text()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
        console.log("FINISHED " + finished);
    }

    Connections {
        target: root.win && root.win.tabList.length > 0 ? root.win.tabList[0].session : null
        function onTurnFinished(stopReason) { root.finished++; }
    }
    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = @STEPS@;
    }
    Timer {
        interval: 100; repeat: true; running: root.win !== null
        onTriggered: {
            const step = root.steps[root.stepIndex];
            if (step && (!step.until || step.until())) {
                root.stepIndex++;
                if (step.then) step.then();
            }
        }
    }
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); dump(); Qt.quit(); } }
}
"""

STEER = [
    "context 100000",                 # 1: 40 %, nothing
    "busy 1.5 210000",                # 2: past 80 % mid-turn: into the turn
    'tool context_check {}',          # 3
    "context 220000",                 # 4: still past: no second warning
    "plan 85 40",                     # 5: the session past 80 % at the turn's end
    "context 225000",                 # 6: ...goes with this message
    'tool week_check {}',             # 7
    "context 300000",                 # 8: past the point: compacted after it (a turn of the app's)
    "busy 1.5 230000",                # 9: a new crossing after the compaction: warned again
]
PLAIN = [
    "busy 1 100000",                  # 1: 40 %, nothing
    "plan 85 40 210000",              # 2: the chat and the plan's session past 80 %, but no steering: they wait
    "context 215000",                 # 3: ...and go with this one, together
]
# What each run's chat shows, then what it hides.
FOLDED = {
    "steer": ["told the agent: this chat is 92% full",
              "told the agent: the plan's 5-hour session is at 85%",
              "230k tokens, 92% of the way", "(all of the user's Claude use"],
    "plain": ["told the agent: this chat is 84% full · the plan's 5-hour session is at 85%",
              "210k tokens, 84% of the way"],
}


def steps(prompts, app_turns_before=()):
    """Each prompt once the one before has finished, and the app's turns
    after it: a compaction, or the journal's reminder after a turn that got a
    warning and wrote no entry (len(prompts) stands for the end)."""
    out = ["{ until: () => ready(0), then: () => send(%s) }," % json.dumps(prompts[0])]
    done = 1
    for n, prompt in enumerate(prompts[1:], 1):
        done += list(app_turns_before).count(n)
        out.append("{ until: () => ready(0) && finished === %d, then: () => send(%s) }," % (done, json.dumps(prompt)))
        done += 1
    done += list(app_turns_before).count(len(prompts))
    out.append("{ until: () => ready(0) && finished === %d, then: () => {} }," % done)
    out.append("{ until: () => { if (!root.t0) root.t0 = Date.now(); return Date.now() - root.t0 > 2500; }, then: () => { dump(); Qt.quit(); } },")
    return "[\n" + "\n".join(out) + "\n]"


def start(name, prompts, app_turns_before=()):
    work = tempfile.mkdtemp(prefix=f"plasmallm-usage-{name}-")
    folder = os.path.join(work, "alpha")
    os.makedirs(folder)
    with open(os.path.join(folder, "README.md"), "w") as f:
        f.write("A project.\n")
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work, MOCK_COMPACT="claude",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    if name == "plain":
        env["MOCK_NO_STEERING"] = folder
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", steps(prompts, app_turns_before))
                .replace("@FOLDED@", json.dumps(FOLDED[name])))
    out = open(os.path.join(work, "window.log"), "w")
    proc = subprocess.Popen(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                             "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                            env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return {"name": name, "work": work, "proc": proc, "out": out}


def finish(run):
    code = run["proc"].wait()
    run["out"].close()
    text = open(os.path.join(run["work"], "window.log"), errors="replace").read()
    errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
              and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
    check(not errors, f"{run['name']}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{run['name']}: the window ended normally", code)
    store = json.load(open(os.path.join(run["work"], "store.json")))
    prompts = [u["content"]["text"] for s in store["sessions"].values() for u in s["updates"]
               if u.get("sessionUpdate") == "user_message_chunk" and u["content"].get("type") == "text"]
    return {"transcript": json.loads(re.search(r"TRANSCRIPT (.*)", text).group(1)),
            "applog": json.loads(re.search(r"APPLOG (.*)", text).group(1)),
            "finished": int(re.search(r"FINISHED (\d+)", text).group(1)), "prompts": prompts,
            "folded": json.loads(re.search(r"FOLDED (.*)", text).group(1))}


CONTEXT = "This chat's context is at about "
REMINDED = "[From Plasma LLM] You haven't written where you are with journal_write"


def with_message(prompts, text):
    """The block that went with that message (the mock saves the app's reminder blocks after it)."""
    at = prompts.index(text)
    return prompts[at + 1] if at + 1 < len(prompts) else ""


def check_steer(r):
    t = r["transcript"]
    steered = re.findall(r"Steered: \[From Plasma LLM\] (.*)", t)
    check(len(steered) == 2, "steer: two context warnings into running turns (before and after the compaction)", steered)
    first = steered[0] if steered else ""
    check(first.startswith(CONTEXT + "210k tokens, 84% of the way to 250k, where Plasma LLM compacts it (the user's setting), "
                           "after the first turn that ends past it, not before.")
          and "Write down where you are now with journal_write" in first and "not in a file of your own" in first
          and "not the user's message or approval" in first,
          "steer: the first says how full, where it's compacted, and what to do", first[:300])
    check(len(steered) == 2 and steered[1].startswith(CONTEXT + "230k tokens, 92%"), "steer: the second, after the compaction", steered[1:])
    # Each shows twice: the app's message in the chat, and the mock's echo.
    warnings = re.findall(re.escape(CONTEXT) + r"\d+k tokens, \d+% of the way", t)
    check(len(warnings) == len(steered) * 2, "steer: no other context warning (once per crossing)", warnings)
    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\Z)", t, re.S)
    context = next((s for n, s in said if n == "context_check"), "")
    check(context.startswith("This chat's context is at about 210k tokens of the model's 1.0M window.")
          and "84% of the way to 250k tokens, where Plasma LLM compacts it (the user's setting), after the first turn that ends "
          "past it, not before. About 40k left." in context
          and "Past 80%" in context, "steer: context_check says how full and how far", context[:400])
    week = next((s for n, s in said if n == "week_check"), "")
    check("- The 5-hour session: 85%, resets " in week and ", in 59 min." in week and "- The week: 40%, resets on " in week
          and "\n\nThe 5-hour session is past 80%: finish the step you're on" in week, "steer: week_check gives both windows and their resets", week[:400])
    told = re.findall(r"^> info: Told the agent: (.*)", t, re.M)
    check(len(told) == 1 and told[0].startswith("The Claude plan's 5-hour session is at 85% (all of the user's Claude use; it resets ")
          and "Finish the step you're on and write down where you are with journal_write" in told[0],
          "steer: the plan's warning, at a turn's end, shows as a line in the chat", told)
    # Every tab gets it at once: it says it isn't this chat's compaction.
    check(len(told) == 1 and re.search(r"It's the plan's limit, shared by every chat, not this chat's context, which is at \d+% "
                                       r"of where it gets compacted\.", told[0]) is not None,
          "steer: the plan's warning says it isn't about this chat's context", told)
    carried = with_message(r["prompts"], "context 225000")
    check(carried.startswith("<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: The Claude plan's "
                             "5-hour session is at 85%") and carried.endswith("</system-reminder>"),
          "steer: and went to the agent with the next message, in a reminder block", carried)
    check(not any("The Claude plan's week" in p for p in r["prompts"]) and "plan's week is at" not in t,
          "steer: the week, at 40%, isn't warned of")
    check(r["folded"] == [True, True, False, False],
          "steer: the chat shows both warnings folded to one line of short facts, their text hidden", r["folded"])
    reminded = [p for p in r["prompts"] if p.startswith(REMINDED)]
    check(len(reminded) == 2, "steer: a journal reminder after each context warning's turn without an entry, once each, "
          "none after the plan's (it would spend what's left)", reminded)
    check(r["finished"] == len(STEER) + 3, "steer: no turn of the app's but the compaction and those reminders", r["finished"])
    # The mock's stderr, in the app's log, lists the app's tools it was given.
    tools = (re.search(r"MCP server plasmallm .*?tools: ([^\n]*)", r["applog"]) or [None, ""])[1].split(", ")
    check("context_check" in tools and "week_check" in tools, "steer: both tools are offered (Claude reports the plan)", tools)
    check("Compacting the chat at 300k tokens" in r["applog"], "steer: the chat was compacted past the point")


def check_plain(r):
    t = r["transcript"]
    check("Steered:" not in t, "plain: nothing goes into a turn")
    told = re.findall(r"^> info: Told the agent: (.*)", t, re.M)
    check(len(told) == 1 and told[0].startswith(CONTEXT + "210k tokens, 84% of the way to 250k")
          and "The Claude plan's 5-hour session is at 85%" in told[0],
          "plain: both warnings show when they go, together, with the next message", told)
    carried = with_message(r["prompts"], "context 215000")
    check(carried.startswith("<system-reminder>") and CONTEXT + "210k tokens" in carried
          and "The Claude plan's 5-hour session is at 85%" in carried, "plain: in that message to the agent", carried)
    check(r["folded"] == [True, False], "plain: the chat shows them as one line of short facts, their text hidden", r["folded"])
    reminded = [p for p in r["prompts"] if p.startswith(REMINDED)]
    check(len(reminded) == 1, "plain: one journal reminder after the turn that took them", reminded)
    check(r["finished"] == len(PLAIN) + 1, "plain: the app started no turn of its own for them but that", r["finished"])


def main():
    # The journal's reminders after the context warnings' turns (1 and 8;
    # plain's 2), not the plan's (5), and the compaction after 7.
    runs = [start("steer", STEER, app_turns_before=(2, 8, 9)), start("plain", PLAIN, app_turns_before=(3,))]
    try:
        results = {run["name"]: finish(run) for run in runs}
        check_steer(results["steer"])
        check_plain(results["plain"])
    except (AssertionError, AttributeError, KeyError, ValueError) as e:
        print(f"FAILED after {pt.passed} checks: {e!r}\n(kept: {', '.join(run['work'] for run in runs)})")
        sys.exit(1)
    for run in runs:
        shutil.rmtree(run["work"], ignore_errors=True)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
