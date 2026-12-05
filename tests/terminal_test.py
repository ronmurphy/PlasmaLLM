#!/usr/bin/env python3
"""Tests the Terminal tab and the agent's terminal tools (terminal_send,
terminal_read, terminal_preference) headless, with the mock agent calling
them as Claude would.

    python3 tests/terminal_test.py

Runs tests/headless.sh in a throwaway folder with bash as the shell; needs a
build with the terminal module (Linux or macOS). Leaves the screenshot in the
folder it prints when something fails.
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
    work = tempfile.mkdtemp(prefix="plasmallm-terminal-")
    with open(os.path.join(work, "preview.conf"), "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                "sidePanelVisible=true\nsidePanelWidth=700\n")
    calls = [
        ("terminal_send", {"text": "echo too-soon\n"}),
        ("terminal_preference", {"choice": "yours"}),
        ("terminal_send", {"text": "echo hello-from-agent; seq 3\n", "wait_seconds": 5}),
        ("terminal_send", {"text": "sleep 2; echo slept\n", "wait_seconds": 15}),
        ("terminal_read", {"terminal": "own"}),
        ("terminal_send", {"text": "pwd\n", "terminal": "own"}),
        ("terminal_read", {"lines": 2}),
        ("terminal_preference", {"choice": "own", "remember": "everywhere"}),
        ("terminal_preference", {}),
    ]
    prompt = "\n".join(f"tool {name} {json.dumps(args)}" for name, args in calls)
    shot = os.path.join(work, "shot.png")
    env = dict(os.environ, WORK=work, TIMEOUT="90", SHELL="/bin/bash")
    print(f"Working in {work}")
    subprocess.run([os.path.join(ROOT, "tests", "headless.sh"), "--side-tab", "8", "--prompt", prompt,
                    "--screenshot", shot], env=env, stdout=subprocess.DEVNULL, check=False)
    log = open(os.path.join(work, "preview.log"), errors="replace").read()
    # The mock agent echoes each tool's answer into its reply.
    said = re.findall(r"`(terminal_\w+)` said: (.*?)(?=\n> |\n`terminal_|\nDone\.|\nqml: |\Z)", log, re.S)
    try:
        check(len(said) == len(calls), "every tool call was answered", [name for name, _ in said])
        answers = [text.strip() for _, text in said]
        print("Choosing where the agent types")
        check("hasn't chosen yet" in answers[0] and "terminal_preference" in answers[0],
              "before a choice, terminal_send says to ask the user", answers[0][:120])
        check("Saved for this project" in answers[1], "terminal_preference saves the answer", answers[1])
        chats = json.load(open(os.path.join(work, "data", "plasmallm", "chats.json")))
        folders = chats["folders"]
        project = os.path.join(work, "project")
        print("Typing in your terminal")
        check('"Terminal" (the user\'s tab)' in answers[2], "it types in the user's tab", answers[2][:80])
        check("hello-from-agent\n1\n2\n3\n" in answers[2], "and gets the output, the whole screen", answers[2])
        check("\nslept\n" in answers[3], "it waits for a command to finish", answers[3][-120:])
        print("Its own terminal")
        check("no terminal tab yet" in answers[4], "reading its own tab before there is one", answers[4])
        check('"Agent" (your own tab)' in answers[5] and f"\n{project}\n" in answers[5],
              "terminal: own opens its own tab in the project", answers[5])
        check(answers[6].count("\n") == 3 and "slept" in answers[6], "terminal_read keeps to `lines`", answers[6])
        print("Remembering the choice")
        check(folders[project].get("agentTerminal") is None, "\"everywhere\" clears the project's own choice",
              folders[project])
        conf = open(os.path.join(work, "preview.conf")).read()
        check("agentTerminal=own" in conf, "and becomes the setting", conf)
        check("tab of your own" in answers[8] and "all projects" in answers[8], "terminal_preference reports it",
              answers[8])
    except Exception as e:
        print(f"FAILED after {passed} checks: {e}\nThe window's output and a screenshot: {work}")
        sys.exit(1)
    print(f"All {passed} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
