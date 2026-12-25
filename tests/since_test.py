#!/usr/bin/env python3
"""Tests, headless, "did I break it?": run_tests with `since`, and
test_setup's `prepare` and `folder` (docs/run-tests.md).

    python3 tests/since_test.py

The real window with the mock agent in two tabs, as in run_tests_test.py.
- alpha: failing tests run a second time here, then in a copy of the commit;
  each gets its verdict. The copy is prepared once, and again when the file
  it depends on differs; the project's folder isn't touched. What was edited
  in between, a stop on the way, and the copy going with its command.
- beta: its repository is in a subfolder (`folder`), with a worktree; a runner
  that ends at once when it's given a name it doesn't know (as pytest does);
  a command naming the project's folder by its full path.
- a copy nobody used for four weeks is gone.
Pictures of the card are saved in the run's folder (KEEP=1 keeps it).
"""

import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run_tests_test as rt  # noqa: E402

check = rt.check
js, tool = rt.js, rt.tool

# As run_tests_test's, and: `shaky` fails only when it runs for the first
# time in a folder; with strict.txt there, an unknown name ends the run.
RUNNER = r'''import os, sys, time
only = sys.argv[1:]
tests = [(line.rstrip("\n").split("|") + ["", "", "0"])[:4] for line in open("results.txt") if line.strip()]
if os.path.exists("strict.txt") and set(only) - {t[0] for t in tests}:
    print("ERROR: not found: " + ", ".join(sorted(set(only) - {t[0] for t in tests})))
    sys.exit(4)
bad = 0
for name, how, why, seconds in tests:
    if only and name not in only:
        continue
    time.sleep(float(seconds or 0))
    if how == "shaky":
        how = "ok" if os.path.exists("build/seen") else "FAIL"
        open("build/seen", "w").close()
    print(f"{how} {name}", flush=True)
    if how == "FAIL":
        bad = 1
        print(f"    {why}", flush=True)
sys.exit(bad)
'''
# The build needs what only the prepare command makes, as a CMake one does.
BUILD = 'import os, sys\nsys.exit(0 if os.path.exists("build/ready") else "not configured")\n'
PREPARE = 'import os\nos.makedirs("build", exist_ok=True)\nopen("build/ready", "a").write("prepared\\n")\n'

THERE = "mine|ok\nold|FAIL|app.py:2: broken for long\nboth|FAIL|app.py:3: the old reason\nshaky|ok\nslow|ok||6\n"
HERE = ("mine|FAIL|app.py:1: expected 4, got 5\\nold|FAIL|app.py:2: broken for long\\nboth|FAIL|app.py:3: a new reason\\n"
        "shaky|shaky|app.py:4: too late\\nnew|FAIL|app.py:5: not written yet")
FIXED = "mine|ok\\nold|FAIL|app.py:2: broken for long\\nboth|ok\\nshaky|ok\\nnew|ok\\nslow|FAIL|app.py:6: slow here"
SETUP = {"command": ["python3", "suite.py"], "only_arguments": ["suite.py", "{names}"], "build": ["python3", "build.py"],
         "prepare": ["python3", "prepare.py"], "prepare_when": ["lock.txt"]}
INSIDE = {"command": ["python3", "suite.py"], "only_arguments": ["suite.py", "{names}"], "folder": "app"}

STEPS = f"""
    {{ until: () => ready(0) && ready(1), then: () => {{
        for (const i of [0, 1]) s(i).permissionRequested.connect(key => {{ if (i === 1 || root.asked.length === 1) s(i).respondPermission(key, "allow"); }});
        send(0, {js(tool("test_setup", **SETUP), tool("run_tests", since="HEAD"), tool("run_tests", since="nowhere"))});
        send(1, {js(tool("test_setup", folder="../alpha"), tool("test_setup", **INSIDE), tool("run_tests"), tool("run_tests", worktree="side"),
                    "touch app/results.txt one|FAIL|app.py:1: no\\ntwo|FAIL|app.py:2: no",
                    tool("run_tests"), tool("run_tests", since="HEAD"))});
    }} }},
    // The verdicts, from the last run's failures.
    {{ until: () => ready(0) && turns(0) === 1, then: () => send(0, {js(rt.results(HERE), tool("run_tests"), tool("run_tests", since="HEAD"))}) }},
    {{ until: () => ready(0) && turns(0) === 2, then: () => mark() }},
    {{ until: () => after(400), then: () => {{
        const c = lastCard(0), v = shown(0), told = {{}};
        for (const one of c.judged || []) told[one.name] = one.verdict;
        check(c.state === "judged" && JSON.stringify(told) === JSON.stringify({{mine: "broken", old: "failedThere", both: "failedThere", shaky: "nowAndThen", new: "notThere"}}),
              "the card has each test's verdict", JSON.stringify(c));
        check(v && /^The changes since [0-9a-f]{{7,}} broke 1 test$/.test(v.headline) && v.expanded, "and says what the changes broke", v ? v.headline : "no card");
        const marks = find(v, it => it.how !== undefined && it.where !== undefined, []).map(it => it.how || "-");
        check(marks.join(" ") === "failed failed passed failed failed - failed failed failed failed failed failed failed passed -",
              "a row for each test, a mark for each try, the broken one first", marks.join(" "));
        shot("judged.png");
        // Again, then against the commit before, which has another lock.txt;
        // then with files edited since the tests were seen failing.
        send(0, {js(tool("run_tests", since="HEAD"), tool("run_tests", since="HEAD~1"), "wait 1.1", rt.results(FIXED), tool("run_tests", since="HEAD"))});
    }} }},
    // Named ones, never seen failing: three runs in one call. Stopped in the last.
    {{ until: () => ready(0) && turns(0) === 3 && shotDone, then: () => send(0, {js(tool("run_tests", only=["slow"], since="HEAD"))}) }},
    {{ until: () => lastCard(0).state === "running" && lastCard(0).step === "there", then: () => mark() }},
    {{ until: () => after(800), then: () => {{
        check(/^Running slow on [0-9a-f]{{7,}}/.test(shown(0).headline), "the card says that they run on the commit", shown(0).headline);
        s(0).stopTests();
    }} }},
    {{ until: () => ready(0) && turns(0) === 4 && ready(1) && turns(1) === 1, then: () => {{
        check(setups.setups.length === 2 && setups.setups[0].copySize.length > 0, "the settings know the copy's size", JSON.stringify(setups.setups));
        // A command that would test the code here, there too.
        send(1, {js(tool("test_setup", command=["python3", "@WORK@/beta/app/suite.py"], only_arguments=["@WORK@/beta/app/suite.py", "{names}"]),
                    tool("run_tests", since="HEAD", only=["one"]))});
    }} }},
    {{ until: () => ready(1) && turns(1) === 2, then: () => {{ setups.remove(setups.setups[0].key); mark(); }} }},
    {{ until: () => after(700), then: () => finish() }},
"""


def checks(work, alpha, beta):
    def answers(chat, name):
        said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\n## |\n> |\Z)", chat, re.S)
        return [text for tool_name, text in said if tool_name == name]

    def group(report, title):
        """The lines under a verdict's title."""
        found = re.search(title + r".*:\n((?:  .*\n?)+)", report)
        return found.group(1) if found else ""

    def git(folder, *words):
        return subprocess.run(["git", "-C", os.path.join(work, folder), *words], capture_output=True, text=True).stdout

    unchanged, nowhere, plain, first, second, older, edited, stopped = answers(alpha, "run_tests")
    commit = git("alpha", "rev-parse", "--short", "HEAD").strip()
    check("Nothing has changed since HEAD" in unchanged and "HEAD~1" in unchanged, "nothing changed: it says so and names the commit before", unchanged)
    check('no commit "nowhere"' in nowhere, "a commit that isn't there", nowhere)
    check("4 of 4 failed" in plain or "5 of 5 failed" in plain, "five fail here", plain)
    check("mine" in group(first, f"Passes on {commit}, fails with the changes since") and "expected 4, got 5" in first, "broken by the changes", first)
    there = group(first, f"Failed at {commit} too")
    check("old" in there and "both" in there and "there: app.py:3 > the old reason" in there and there.count("there:") == 1,
          "failed there too, with the other reason when it differs", first)
    check("shaky" in group(first, "Fails now and then"), "one that passes the second time isn't asked of the commit", first)
    check("new" in group(first, f"Not in {commit}"), "a test newer than the commit", first)
    check(f"Changed since {commit}: results.txt" in first, "the files changed since", first)
    check(first.count(".log") == 2 and f"on {commit}: " in first, "where both outputs are", first)
    check("mine" in group(second, f"Passes on {commit}"), "asked again: the same", second)
    check("Couldn't run" not in older and "mine" in older, "against an older commit", older)
    check("Passed this time: " in edited and "mine" in edited.split("Passed this time: ")[1] and "Files were changed" in edited
          and "old" in group(edited, f"Failed at {commit} too") and "now and then (" not in edited,
          "edited in between: a pass isn't called one that comes and goes", edited)
    check("The user stopped the run." in stopped and "slow" in group(stopped, f"Couldn't run at {commit}") and "stopped" in group(stopped, "Couldn't run"),
          "stopped on the way: it couldn't tell", stopped)

    copy = [c for c in os.listdir(os.path.join(work, "cache", "plasmallm", "tests")) if c.startswith("alpha-")][0]
    check(not os.path.exists(os.path.join(work, "cache", "plasmallm", "tests", copy, "base")) and git("alpha", "worktree", "list").count("\n") == 1,
          "removing the command removes its copy, from git's list too", git("alpha", "worktree", "list"))
    prepared = open(os.path.join(work, "prepared.txt")).read().split()
    check([os.path.basename(p) for p in prepared] == ["alpha"] * len(prepared) and os.path.join(work, "alpha") not in prepared,
          "the prepare command never runs in the project's folder", prepared)
    check(len(prepared) == 3, "it runs for a new copy, and when its file differs there (to the older commit and back)", prepared)
    check(git("alpha", "status", "--porcelain") == " M results.txt\n" and git("alpha", "stash", "list") == ""
          and git("alpha", "rev-parse", "--abbrev-ref", "HEAD").strip() == "work", "the project's folder is as it was", git("alpha", "status"))
    check(not os.path.exists(os.path.join(work, "cache", "plasmallm", "tests", "stale-00000000", "base")), "a copy unused for four weeks is gone")

    setups = answers(beta, "test_setup")
    check("inside the project" in setups[0], "a folder outside the project is refused", setups[0])
    check("# In app/" in setups[1], "the command runs in the folder inside", setups[1])
    here, side, _, strict, by_path = answers(beta, "run_tests")
    check("passed" in here and "1" in here, "it does", here)
    check("side" in side.splitlines()[0] and "2 passed" in side, "and in a worktree of that repository", side)
    commit = git("beta/app", "rev-parse", "--short", "HEAD").strip()
    check("one" in group(strict, f"Passes on {commit}") and "two" in group(strict, f"Not in {commit}"),
          "a runner that ends at an unknown name runs all its tests there", strict)
    check("full path" in group(by_path, f"Couldn't run at {commit}"), "a command with the project's full path isn't run there", by_path)


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-since-")
    print(f"working in {work}")
    alpha, beta = os.path.join(work, "alpha"), os.path.join(work, "beta")
    count = f'open({os.path.join(work, "prepared.txt")!r}, "a").write(os.getcwd() + "\\n")\n'
    git = rt.project(alpha, {"suite.py": RUNNER, "build.py": BUILD, "prepare.py": PREPARE + count, "app.py": "x = 1\n", "lock.txt": "1\n",
                             ".gitignore": "build/\n", "results.txt": THERE})
    with open(os.path.join(alpha, "lock.txt"), "w") as f:
        f.write("2\n")
    subprocess.run(git + ["commit", "-qam", "another lock"], check=True)
    subprocess.run(git + ["checkout", "-qb", "work"], check=True)
    os.makedirs(os.path.join(alpha, "build"))
    open(os.path.join(alpha, "build", "ready"), "w").close()

    os.makedirs(beta)
    git = rt.project(os.path.join(beta, "app"), {"suite.py": RUNNER, "app.py": "x = 1\n", "strict.txt": "", "results.txt": "one|ok\n"})
    side = os.path.join(work, "side")
    subprocess.run(git + ["worktree", "add", "-q", "-b", "side", side], check=True)
    with open(os.path.join(side, "results.txt"), "w") as f:
        f.write("one|ok\nthree|ok\n")

    # A copy from long ago, of a repository that has moved since.
    stale = os.path.join(work, "cache", "plasmallm", "tests", "stale-00000000", "base")
    os.makedirs(os.path.join(stale, "stale"))
    with open(os.path.join(stale, "stale", ".git"), "w") as f:
        f.write("gitdir: /nowhere/.git/worktrees/stale\n")
    with open(os.path.join(stale, "info.json"), "w") as f:
        json.dump({"commit": "abc1234", "usedAt": "2026-01-02T03:04:05"}, f)

    rt.window(work, [alpha, beta], STEPS.replace("@WORK@", work), checks, PLASMALLM_TESTS_ANSWER_MS="14000")


if __name__ == "__main__":
    main()
