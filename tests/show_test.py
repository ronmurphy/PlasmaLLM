#!/usr/bin/env python3
"""Tests the agent's show and get_selection tools headless, with the mock
agent calling them as Claude would.

    python3 tests/show_test.py

Runs tests/headless.sh in a throwaway folder and checks the answers, the side
panel's state and a screenshot (left in the folder it prints when something
fails). Selecting text can't be done from the mock agent, so get_selection
is checked here without a selection; select in the real app to try that.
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


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-show-")
    project = os.path.join(work, "project")
    os.makedirs(os.path.join(project, "src", "sub"))
    with open(os.path.join(project, "src", "long.txt"), "w") as f:
        f.write("".join(f"line {n}\n" for n in range(1, 81)))
    with open(os.path.join(project, "src", "sub", "inner.txt"), "w") as f:
        f.write("inside\n")
    # The side panel starts closed, on the History tab, kept as a number (as
    # before 2026-12-02); show keeps the Viewer's name.
    with open(os.path.join(work, "preview.conf"), "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                "sidePanelVisible=false\nsidePanelTab=6\nsidePanelWidth=600\n")
    calls = [
        ("get_selection", {}),
        ("show", {}),
        ("show", {"file": "nope.txt"}),
        ("show", {"file": "/"}),
        ("show", {"file": "src/sub"}),
        ("show", {"tab": "todo"}),
        ("show", {"file": "src/long.txt", "line": 500}),
        ("show", {"file": os.path.join(project, "src", "long.txt"), "line": 40, "end_line": 44}),
        ("get_selection", {}),
    ]
    prompt = "\n".join(f"tool {name} {json.dumps(args)}" for name, args in calls)
    shot = os.path.join(work, "shot.png")
    env = dict(os.environ, WORK=work, TIMEOUT="40")
    print(f"Working in {work}")
    subprocess.run([os.path.join(ROOT, "tests", "headless.sh"), "--prompt", prompt, "--screenshot", shot],
                   env=env, stdout=subprocess.DEVNULL, check=False)
    log = open(os.path.join(work, "preview.log"), errors="replace").read()
    # The mock agent echoes each tool's answer into its reply.
    said = re.findall(r"`(show|get_selection)` said: (.*?)(?=\n> |\n`(?:show|get_selection)`|\nDone\.|\nqml: |\Z)", log, re.S)
    try:
        check(len(said) == len(calls), "every tool call was answered", [name for name, _ in said])
        answers = [text.strip() for _, text in said]
        print("get_selection")
        check(answers[0].startswith("Nothing is selected.") and "Viewer shows" not in answers[0],
              "with nothing selected and no file open", answers[0])
        check("Viewer shows src/long.txt." in answers[8], "and once the Viewer shows a file, it says which", answers[8])
        print("show: what it refuses")
        check("Say what to show" in answers[1], "nothing to show", answers[1])
        check("There is no file or folder" in answers[2], "a missing file", answers[2])
        check("outside the project" in answers[3], "a folder outside the project", answers[3])
        print("show: folders and tabs")
        check(answers[4] == "The user now sees the folder src/sub in the Files tab.", "a folder in the Files tab", answers[4])
        check(answers[5] == "The user now sees the todo tab of the side panel.", "a tab", answers[5])
        print("show: files")
        check("line 80" in answers[6] and "only 80 lines" in answers[6], "a line past the end shows the end", answers[6])
        check(answers[7] == "The user now sees src/long.txt, lines 40–44 in the Viewer (highlighted).",
              "an absolute path, with a range of lines", answers[7])
        conf = open(os.path.join(work, "preview.conf")).read()
        check("sidePanelVisible=true" in conf, "the closed side panel opened", conf)
        check("sidePanelTab=viewer" in conf, "and shows the Viewer at the end, kept by name", conf)
        check("Binding loop" not in log, "the tab's number read with no binding loop",
              [line for line in log.splitlines() if "Binding loop" in line][:3])
        check(os.path.exists(shot), "a screenshot was taken", shot)
    except Exception as e:
        print(f"FAILED after {passed} checks: {e}\nThe window's output and a screenshot: {work}")
        sys.exit(1)
    print(f"All {passed} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
