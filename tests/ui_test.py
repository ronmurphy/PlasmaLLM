#!/usr/bin/env python3
"""Tests the agent's test window (TASKLIST item 14): the ui_* tools
(src/agenttestwindow.*) and the window's side of them
(preview/agentinspector.*), headless, with the mock agent calling them as
Claude would.

    python3 tests/ui_test.py

Three runs of tests/headless.sh in a throwaway folder, with
PLASMALLM_UI_TOOLS=1 (the tools are otherwise only for a chat in the source
folder) and TMPDIR inside it, so the test windows are recognisably this
test's:
- the app's window, with a test window of the app: what ui_start refuses,
  reading the items (ids, roles, labels, in reading order), taps, typing and
  sending a prompt to the test window's mock agent, waiting, a screenshot, an
  item's details, scrolling, keys, and the errors (not_found, ambiguous,
  outside, bad_arguments, focus); then ui_stop;
- a test window of another QML file (a redesign, --qml): a long press, a
  click, a stale id, typing with Enter, scrolling a list, and its QML warning
  told to the agent;
- the app quitting with a test window open closes it, and its folder goes;
- and without PLASMALLM_UI_TOOLS, a chat outside the source folder isn't
  offered the tools.
The main window's screenshot (the tools' cards) is left as main.png in the
run's folder when something fails.
"""

import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
passed = 0

LAYOUT = """import QtQuick
import QtQuick.Controls

ApplicationWindow {
    visible: true
    width: 640
    height: 480
    title: "A redesign"
    property int clicks: 0
    property int broken: notDefinedAnywhere // a QML warning, for the agent to hear of

    Column {
        width: parent.width
        spacing: 4
        Button {
            text: "Big red button"
            onClicked: { clicks++; text = "Clicked " + clicks }
            onPressAndHold: text = "Long press seen"
        }
        TextField {
            width: 300
            placeholderText: "Your name"
            onAccepted: shown.text = "Accepted: " + text
        }
        Label {
            id: shown
            text: "Nothing yet"
        }
        ListView {
            width: 300
            height: 200
            clip: true
            model: 100
            delegate: Label {
                height: 24
                text: "Row " + String(index).padStart(3, "0")
            }
        }
    }
}
"""


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {str(detail)[:1500]}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def run(work, calls, ui_tools=True, timeout=150, tool_form="tool"):
    """One headless run of the app whose mock agent makes these calls; the
    answers, in order."""
    prompt = "\n".join(f"{tool_form} {name} {json.dumps(args)}" for name, args in calls)
    env = dict(os.environ, WORK=work, TIMEOUT=str(timeout), TMPDIR=os.path.join(work, "tmp"))
    env.pop("PLASMALLM_UI_TOOLS", None)
    if ui_tools:
        env["PLASMALLM_UI_TOOLS"] = "1"
    os.makedirs(env["TMPDIR"], exist_ok=True)
    if os.path.exists(os.path.join(work, "preview.log")):
        os.remove(os.path.join(work, "preview.log"))
    subprocess.run([os.path.join(ROOT, "tests", "headless.sh"), "--prompt", prompt, "--auto-approve", "allow",
                    "--screenshot", os.path.join(work, "main.png")],
                   env=env, stdout=subprocess.DEVNULL, check=False)
    log = open(os.path.join(work, "preview.log"), errors="replace").read()
    # The mock agent echoes each tool's text answers into its reply.
    said = re.findall(r"`(ui_\w+)` said: (.*?)(?=\n> |\n`ui_\w+` said|\nDone\.|\nqml: |\Z)", log, re.S)
    return said, log


def answers_by_call(said, calls):
    """The text answers grouped per call: a screenshot adds a second text."""
    grouped = []
    i = 0
    for name, _ in calls:
        texts = []
        while i < len(said) and said[i][0] == name and (not texts or said[i][1].startswith("Screenshot of the test window")
                                                        or said[i][1].startswith("New warnings")):
            texts.append(said[i][1].strip())
            i += 1
        grouped.append("\n".join(texts))
    return grouped


def ours(work):
    """Processes started from this run's TMPDIR (the test windows)."""
    out = subprocess.run(["pgrep", "-af", os.path.join(work, "tmp", "plasmallm-test-window-")],
                         capture_output=True, text=True).stdout
    return [line for line in out.splitlines() if "pgrep" not in line]


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-ui-")
    print(f"Working in {work}")
    layout = os.path.join(work, "layout.qml")
    with open(layout, "w") as f:
        f.write(LAYOUT)
    try:
        app_window(work)
        redesign(work, layout)
        quitting(work)
        gated(work)
    except Exception as e:
        print(f"FAILED after {passed} checks: {e}\nThe window's output and a screenshot: {work}")
        for sub in ("app", "redesign", "quit", "gated"):
            for line in ours(os.path.join(work, sub)):
                os.kill(int(line.split()[0]), 9)
        sys.exit(1)
    print(f"All {passed} checks passed.")
    shutil.rmtree(work, ignore_errors=True)


def app_window(work):
    work = os.path.join(work, "app")  # a run of its own, with no chats from the others
    os.makedirs(work)
    print("A test window of the app")
    calls = [
        ("ui_screen", {}),                                                            # 0
        ("ui_start", {"settings": {"phoneAccess": True}}),                            # 1
        ("ui_start", {"size": "10x10"}),                                              # 2
        ("ui_start", {"bogus": 1}),                                                   # 3
        ("ui_start", {}),                                                             # 4
        ("ui_start", {}),                                                             # 5
        ("ui_screen", {}),                                                            # 6
        ("ui_screen", {"role": "tab"}),                                               # 7
        ("ui_tap", {}),                                                               # 8
        ("ui_tap", {"x": 5000, "y": 10}),                                             # 9
        ("ui_tap", {"target": {"content_contains": "zzzz-nothing"}}),                 # 10
        ("ui_tap", {"target": {"role": "tab"}}),                                      # 11
        ("ui_tap", {"target": {"content_contains": "Viewer", "role": "tab"}}),       # 12
        ("ui_screen", {"content_contains": "Viewer", "role": "tab"}),                 # 13
        ("ui_type", {"text": "x", "target": {"content_contains": "Viewer", "role": "tab"}}),  # 14
        ("ui_type", {"text": "hello from the test", "target": {"role": "text_field"}}),       # 15
        ("ui_screen", {"content_contains": "hello from the test"}),                   # 16
        ("ui_type", {"text": 'tool todo_add {"text": "From the test window"}', "target": {"role": "text_field"},
                     "replace": True, "submit": True}),                               # 17
        ("ui_wait_for", {"target": {"content_contains": "From the test window"}, "timeout_ms": 10000}),  # 18
        ("ui_screen", {"screenshot": "small"}),                                       # 19
        ("ui_get_item", {"id": "0.1"}),                                               # 20
        ("ui_get_item", {"id": "9.9"}),                                               # 21
        ("ui_scroll", {"direction": "up", "amount": "bogus"}),                        # 22
        ("ui_scroll", {"direction": "up"}),                                           # 23
        ("ui_key", {"key": "ctrl+shift+bogus"}),                                      # 24
        ("ui_key", {"key": "escape"}),                                                # 25
        ("ui_wait_for", {"target": {"id": "0.1"}}),                                   # 26
        ("ui_wait_for", {"target": {"content_contains": "never-there"}, "timeout_ms": 300}),  # 27
        ("ui_stop", {}),                                                              # 28
        ("ui_stop", {}),                                                              # 29
    ]
    said, log = run(work, calls)
    a = answers_by_call(said, calls)
    check(len(said) >= len(calls) and all(a), "every call was answered", [name for name, _ in said])
    check("No test window is open: start one with ui_start." in a[0], "nothing to read before ui_start", a[0])
    check("can't be given phoneAccess" in a[1], "a test window never gets phone access", a[1])
    check("size is WIDTHxHEIGHT" in a[2], "a bad size is refused", a[2])
    check("Unknown argument bogus" in a[3], "and an unknown argument", a[3])
    check(a[4].startswith("The test window is open (1100x800, one tab)"), "it opens", a[4])
    check("already open" in a[5], "once", a[5])

    print("Reading it")
    tree = json.loads(a[6].split("\n")[0])
    check(tree["windows"][0]["title"].endswith("— test window"), "its title says it's the test window", tree["windows"])
    check(a[6].startswith('{"windows":[{"id":"0","title":'), "keys in reading order (id first)", a[6][:80])
    check(re.search(r'\{"id":"0","role":"window","label":"[^"]*test window"', a[6]), "the window is item 0", a[6][:300])
    check('"role":"text_field","label":"Ask the agent' in a[6], "the message box, named by its hint", a[6])
    check('"label":"Open a Project in a New Tab"' in a[6], "an icon button, named by its tooltip", a[6])
    tabs = json.loads(a[7])["items"]
    check({"Files", "Viewer", "Terminal"} <= {t.get("label") for t in tabs} and all("children" not in t for t in tabs),
          "a role filter gives a flat list", tabs)

    print("Errors")
    check(a[8].startswith("bad_arguments: Give a target, or x and y"), "a tap needs a target or a point", a[8])
    check(a[9].startswith("outside:"), "a point outside the window", a[9])
    check(a[10].startswith("not_found:"), "nothing matches", a[10])
    check(a[11].startswith("ambiguous:") and '"id":' in a[11], "several match: they're listed with ids", a[11])

    print("Acting")
    check(a[12] == 'Tapped "Viewer" (tab).', "a tap", a[12])
    check("checked" in json.loads(a[13])["items"][0]["state"], "the tab it tapped is the one showing", a[13])
    check(a[14].startswith(("focus:", "not_editable:")), "typing needs a text field", a[14])
    check(a[15].startswith('Typed 19 characters into "Ask the agent'), "typing into the message box", a[15])
    check('"value":"hello from the test"' in a[16], "what was typed is its value", a[16])
    check(a[17].startswith("Replaced the text in") and a[17].endswith("and pressed Enter."), "replacing it and sending", a[17])
    check('"found":[' in a[18], "the test window's mock agent did what the prompt said", a[18])
    check("Screenshot of the test window, 1100×800 px" in a[19], "a screenshot", a[19])
    shots = glob.glob(os.path.join(work, "cache", "plasmallm", "screenshots", "*test-window.png"))
    check(shots, "saved full size", shots)
    item = json.loads(a[20])
    check(item.get("bounds") and item.get("qml_type") and item.get("declared_in", "").endswith(".qml"),
          "an item's details: bounds, QML type, the file it's declared in", item)
    check(a[21].startswith("not_found: No item 9.9 in the last read"), "an id that wasn't read", a[21])
    check(a[22].startswith("bad_arguments:"), "a bad scroll amount", a[22])
    check(a[23].startswith(("Scrolled up", "Already at the top", "not_scrollable: Nothing in the window scrolls up and down")),
          "scrolling the biggest part (if anything scrolls)", a[23])
    check(a[24].startswith("bad_arguments: key is"), "an unknown key", a[24])
    check(a[25] == "Pressed Esc.", "a key", a[25])
    check(a[26].startswith("bad_arguments:") and "not an id" in a[26], "wait_for takes no id", a[26])
    check(a[27].startswith("not_found: Not on screen after 0."), "a wait that times out", a[27])
    check(a[28].startswith("Closed the test window."), "ui_stop", a[28])
    check(a[29] == "No test window is open.", "and again", a[29])
    check(not ours(work), "its process is gone", ours(work))
    check(not glob.glob(os.path.join(work, "tmp", "plasmallm-test-window-*")), "and its folder",
          os.listdir(os.path.join(work, "tmp")))


def redesign(work, layout):
    work = os.path.join(work, "redesign")  # a run of its own, with no chats from the others
    os.makedirs(work)
    print("A test window of another QML file")
    calls = [
        ("ui_start", {"qml": layout, "size": "640x480"}),                              # 0
        ("ui_screen", {}),                                                            # 1
        ("ui_tap", {"target": {"content_contains": "Big red button"}, "long": True}),  # 2
        ("ui_wait_for", {"target": {"content_contains": "Long press seen"}}),          # 3
        ("ui_tap", {"target": {"content_contains": "Long press seen"}}),              # 4
        ("ui_screen", {}),                                                            # 5
        ("ui_tap", {"target": {"id": "0.0.0"}}),                                      # 6
        ("ui_tap", {"target": {"id": "0.0.0"}}),                                      # 7
        ("ui_type", {"text": "Ada", "target": {"content_contains": "Your name"}, "submit": True}),  # 8
        ("ui_wait_for", {"target": {"content_contains": "Accepted: Ada"}}),            # 9
        ("ui_scroll", {"direction": "down", "target": {"content_contains": "Row 001"}}),  # 10
        ("ui_wait_for", {"target": {"content_contains": "Row 000"}, "gone": True, "timeout_ms": 1000}),  # 11
        ("ui_screen", {"content_contains": "Row 00"}),                                # 12
        ("ui_stop", {}),                                                              # 13
    ]
    said, log = run(work, calls)
    a = answers_by_call(said, calls)
    check(len(said) >= len(calls) and all(a), "every call was answered", [name for name, _ in said])
    check("layout.qml" in a[0] or "640x480" in a[0], "it opens with that file", a[0])
    check("A redesign" in a[1] and '{"id":"0.0.0","role":"button","label":"Big red button"' in a[1], "its items", a[1])
    check('"role":"scroll","state":["scrollable"]' in a[1], "a list that scrolls", a[1])
    check(a[1].count("Big red button") == 1, "a button's own text isn't listed again", a[1])
    check(a[2] == 'Long-pressed "Big red button" (button).', "a long press", a[2])
    check('"found":[' in a[3], "seen by the button", a[3])
    check(a[4] == 'Tapped "Long press seen" (button).', "a click", a[4])
    check('"label":"Clicked 1"' in a[5], "counted", a[5])
    check(a[6] == 'Tapped "Clicked 1" (button).', "a tap by id", a[6])
    check(a[7].startswith("stale: Item 0.0.0 has changed"), "an id whose item changed since the read", a[7])
    check(a[8].startswith('Typed 3 characters into "Your name" (text_field) and pressed Enter.'), "typing with Enter", a[8])
    check('"found":[' in a[9], "the field took it", a[9])
    check(a[10].startswith("Scrolled down a page in"), "scrolling the list a row is in", a[10])
    check(a[11].startswith("Gone"), "the first row went", a[11])
    check("Row 000" not in a[12] and "Row 00" in a[12], "and others came", a[12])
    check(any("notDefinedAnywhere" in text for text in a), "its QML warning was told to the agent", a)
    check(not ours(work), "it closed")


def quitting(work):
    work = os.path.join(work, "quit")  # a run of its own, with no chats from the others
    os.makedirs(work)
    print("The app quitting with a test window open")
    said, log = run(work, [("ui_start", {})], timeout=60)
    check(said and said[0][1].startswith("The test window is open"), "it opened", said)
    check(not ours(work), "the test window closed with the app", ours(work))
    check(not glob.glob(os.path.join(work, "tmp", "plasmallm-test-window-*")), "and its folder went",
          os.listdir(os.path.join(work, "tmp")))


def gated(work):
    work = os.path.join(work, "gated")  # a run of its own, with no chats from the others
    os.makedirs(work)
    print("Only for Plasma LLM's own folder")
    said, log = run(work, [("ui_start", {})], ui_tools=False, timeout=40, tool_form="tool?")
    listed = re.search(r"\(plasmallm tools: (.*?)\)", log)
    check(listed and "ui_start" not in listed.group(1) and "read_log" in listed.group(1),
          "a chat elsewhere isn't offered the tools", listed.group(1) if listed else log[-2000:])
    check(not ours(work), "and no test window started")


if __name__ == "__main__":
    main()
