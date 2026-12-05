#!/usr/bin/env python3
"""Tests the agents' pixel people headless, with the mock agent calling the
pixel_person tool as Claude would:
- a new chat offers the tool and asks for a choice in its instructions while
  the agent hasn't chosen;
- the tool's checks;
- the choice is kept: a second call is refused, and the next chat neither
  offers the tool nor asks;
- a look from before shirts could be chosen (protocol 11) may add a shirt,
  once, and nothing else;
- Settings' "Let It Choose Again" (with a screenshot), after which a new
  chat offers it again;
- get_dressed: shirt, accessories, letter and bottom once a day (designing counts),
  the line the day's first message brings the agent (never shown in the
  chat), and the setting "dailyClothes";
- the drawing: every pose of a few looks, pixel for pixel as DroidACP's own
  preview tool draws them from PlasmaLLM's copy of sprites.txt (when
  DroidACP's folder is there: DROIDACP_DIR, default a DroidACP folder next to this one),
  still and at moments covering every frame of the thinking dots and the Zzz
  and a blink, for two tabs (whose ids set each one's clock); and the look an
  agent has before it chooses;
- a pixel person in a window moves only when animated, shown, and in a pose
  that moves, and is still otherwise.
A phone hearing of the choice (`person` in its tabs) is in tests/phone_test.py;
the strip of people in the window, in tests/tabs_test.py.

    python3 tests/people_test.py

Four headless runs (tests/headless.sh) and a QML harness of the Settings
page, sharing one throwaway home. Leaves the folder when something fails.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DROIDACP_DIR = os.environ.get("DROIDACP_DIR", os.path.join(os.path.dirname(ROOT), "DroidACP"))
passed = 0
ASKS = "You don't have a pixel person yet"
ASKS_SHIRT = "can now have a shirt colour of your own"
ASKED_LOOK = {"skin": "Medium", "hair": "spiky", "haircolor": "teal", "accessories": ["roundglasses", "headphones"], "letter": "p"}
SAVED_LOOK = {"skin": "medium", "hair": "spiky", "haircolor": "teal", "accessories": ["roundglasses", "headphones"], "letter": "P",
              "shirt": "agent"}


def check(condition, what, detail=None):
    global passed
    if not condition:
        raise AssertionError(what + (f": {detail}" if detail is not None else ""))
    passed += 1
    print(f"  ok  {what}")


def run(work, calls, name, screenshot=None, listing=False, conf=None, reopen=False, skip=0):
    """One headless run with a prompt of tool calls; returns (the tools' answers, the system prompt, QML errors, the log).
    With `listing`, the mock agent also says which tools the app offers, and an error's text. `conf` adds lines to the
    window's settings; `reopen` keeps them from the last run, so the window reopens its chat (`skip`: the answers already in
    it, which its replay shows first)."""
    how = "tool?" if listing else "tool"
    prompt = "\n".join(f"{how} {tool} {json.dumps(args)}" for tool, args in calls)
    system_prompt = os.path.join(work, f"system-prompt-{name}.txt")
    args = [os.path.join(ROOT, "tests", "headless.sh"), "--prompt", prompt, "--auto-approve", "allow"]
    if screenshot:
        args += ["--screenshot", screenshot]
    # The window reopens its tabs' chats (preview.conf), so without it a run
    # starts a new chat; the config folder, with people.json, stays.
    if os.path.exists(os.path.join(work, "preview.conf")) and not reopen:
        os.remove(os.path.join(work, "preview.conf"))
    if conf:
        with open(os.path.join(work, "preview.conf"), "w") as f:
            f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n" + conf + "\n")
    env = dict(os.environ, WORK=work, TIMEOUT="30", MOCK_SYSTEM_PROMPT_FILE=system_prompt)
    subprocess.run(args, env=env, stdout=subprocess.DEVNULL, check=False)
    log = open(os.path.join(work, "preview.log"), errors="replace").read()
    said = re.findall(r"`(?:pixel_person|get_dressed)` said: (.*?)(?=\n> |\n`(?:pixel_person|get_dressed)`|\nDone\.|\nqml: |\Z)",
                      log, re.S)
    errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror", line)]
    text = open(system_prompt).read() if os.path.exists(system_prompt) else ""
    # The chat is printed after the turn: keep the first answers.
    return [answer.strip() for answer in said][skip:skip + len(calls)], text, errors, log


def people(work):
    path = os.path.join(work, "config", "plasmallm", "people.json")
    return json.load(open(path))["people"] if os.path.exists(path) else []


# Settings' Pixel people page as the window shows it, scrolled to its end (their looks).
HARNESS = """
import QtQuick
import QtQuick.Window
import "file:@UI@" as UI

Window {
    id: win
    width: 760; height: 620; visible: true
    UI.ConfigPeople { id: page; anchors.fill: parent }

    function find(item, test, found) {
        if (!item) return found;
        if (test(item)) found.push(item);
        const d = item.data;
        if (d) for (let i = 0; i < d.length; ++i) find(d[i], test, found);
        return found;
    }
    function buttons() { return find(page, o => o.text === "Let It Choose Again" && ("clicked" in o), []); }
    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok ? "" : ": " + detail)); }

    Timer {
        interval: 1500; running: true
        onTriggered: {
            const f = page.flickable;
            f.contentY = Math.max(0, f.contentHeight - f.height);
            const rows = win.buttons();
            win.check(rows.length === 2, "Settings lists both pixel people, each with a button", rows.length);
            const own = rows.filter(b => b.parent.modelData && b.parent.modelData.folder === "@PROJECT@");
            const labels = win.find(page, o => typeof o.text === "string" && o.text.startsWith("Mock Agent in "), []);
            win.check(labels.length === 1 && labels[0].text.indexOf("medium skin, spiky teal hair, roundglasses, headphones, a navy shirt with the letter P") > 0,
                      "the mock agent's, in plain words", labels.map(l => l.text).join(" | "));
            shot.own = own;
            shot.start();
        }
    }
    Timer {
        id: shot; interval: 300
        property var own: []
        onTriggered: page.grabToImage(result => {
            result.saveToFile("@SHOT@");
            if (own.length === 1) own[0].clicked();
            else win.check(false, "the project's row", own.length);
            after.start();
        })
    }
    Timer {
        id: after; interval: 500
        onTriggered: {
            const rows = win.buttons();
            win.check(rows.length === 1 && rows[0].parent.modelData.agent === "other-agent", "letting it choose again takes its row away", rows.length);
            console.log("CHECK done");
            Qt.quit();
        }
    }
}
"""


# Sheets of every pose for some looks, still and at moments, and an unstarted agent's look.
SPRITES = """
import QtQuick
import io.github.plasmallm.backend

Item {
    PixelPeople { id: people }
    AgentSession { id: session; workingDirectory: "@PROJECT@" }
    Component.onCompleted: {
        const looks = @LOOKS@;
        for (let i = 0; i < looks.length; ++i)
            console.log("SHEET " + i + " " + people.saveSheet("@WORK@/sheet-" + i + ".png", [looks[i]], 8));
        const moments = @MOMENTS@;
        for (let k = 0; k < moments.length; ++k)
            for (let i = 0; i < @MOVING_LOOKS@; ++i)
                console.log("MOMENT " + i + " " + k + " " + people.saveSheet("@WORK@/sheet-" + i + "-at-" + k + ".png", [looks[i]], 8,
                                                                         moments[k][0], moments[k][1]));
        console.log("PROBLEMS " + JSON.stringify(people.spriteProblems()));
        console.log("LOOK " + JSON.stringify(session.pixelLook));
        console.log("ACTIVITY " + session.activity + " | " + session.activityText);
        Qt.quit();
    }
}
"""

LOOKS = [
    # Mine: a chosen shirt, Claude's bar.
    {"skin": "medium-dark", "hair": "bun", "haircolor": "blue", "accessories": ["roundglasses", "bowtie"], "letter": "P", "shirt": "navy", "agent": "claude"},
    # Gemini's four colours, as stripes on the shirt and the bar.
    {"skin": "light", "hair": "long", "haircolor": "pink", "accessories": ["crown", "earring"], "letter": "7", "shirt": "", "agent": "gemini"},
    # A near-black agent (the bar's grey outline), bald, no letter.
    {"skin": "dark", "hair": "bald", "haircolor": "brown", "accessories": ["sunglasses", "scarf"], "letter": "", "shirt": "", "agent": "codex"},
    # A light shirt (a dark letter), an agent nobody knows.
    {"skin": "pale", "hair": "ponytail", "haircolor": "platinum", "accessories": ["cap"], "letter": "A", "shirt": "white", "agent": "unknown"},
    # Below the shirt (2026-11-28): a skirt in a colour of its own, holiday hats.
    {"skin": "medium", "hair": "curly", "haircolor": "black", "accessories": ["santahat", "rednose"], "letter": "N", "shirt": "red",
     "agent": "claude", "bottom": "skirt", "bottomcolor": "green"},
    # A dress is the shirt's colour: Gemini's stripes run down it.
    {"skin": "light", "hair": "bob", "haircolor": "ginger", "accessories": ["antlers"], "letter": "", "shirt": "", "agent": "gemini",
     "bottom": "dress", "bottomcolor": "red"},
    # Shorts, and a colour that isn't a shirt's.
    {"skin": "dark", "hair": "short", "haircolor": "grey", "accessories": ["partyhat", "earmuffs"], "letter": "3", "shirt": "purple",
     "agent": "codex", "bottom": "shorts", "bottomcolor": "denim"},
    # Pants in khaki.
    {"skin": "pale", "hair": "buzz", "haircolor": "auburn", "accessories": [], "letter": "K", "shirt": "teal", "agent": "unknown",
     "bottomcolor": "khaki"},
]


# A pixel person in a window: moving only when animated, shown and in a pose that moves.
ANIMATION = """
import QtQuick
import QtQuick.Window
import io.github.plasmallm.backend

Window {
    id: win
    width: 240; height: 100; visible: true
    property var seen: ({})
    property int step: 0
    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }

    PixelPerson {
        id: thinker
        width: 64; height: 72
        activity: "thinking"; personId: "3f9c1a7b"; animated: true
        onMomentTextChanged: win.seen[momentText] = true
    }
    PixelPerson { id: still; x: 80; width: 64; height: 72; activity: "thinking"; personId: "3f9c1a7b" }
    PixelPerson { id: empty; x: 160; width: 64; height: 72; activity: "stopped"; animated: true }

    Timer {
        interval: 2300; running: true
        onTriggered: {
            const dots = Object.keys(win.seen).filter(m => m.indexOf("sign dots") >= 0);
            win.check(thinker.moving && dots.length >= 3, "animated and shown, the thinking person moves: " + Object.keys(win.seen).join(" | "));
            win.check(!still.moving && still.momentText === "still", "without animation, it's still");
            win.check(!empty.moving, "nothing moves for an empty chair, so no timer runs");
            thinker.visible = false;
            win.check(!thinker.moving, "hidden, it stops");
            thinker.visible = true;
            win.check(thinker.moving, "shown again, it moves again");
            thinker.animated = false;
            win.check(!thinker.moving && thinker.momentText === "still", "animation turned off, it's still at once");
            thinker.animated = true;
            thinker.activity = "idle";
            win.check(thinker.moving && thinker.momentText.indexOf("sign zzz") >= 0, "asleep, its Zzz moves: " + thinker.momentText);
            console.log("CHECK done");
            Qt.quit();
        }
    }
}
"""


def animation(work):
    """The ANIMATION harness's output."""
    harness = os.path.join(work, "animation.qml")
    with open(harness, "w") as f:
        f.write(ANIMATION)
    env = dict(os.environ, HOME=os.path.join(work, "home"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    result = subprocess.run(["timeout", "30", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                             "--config", os.path.join(work, "animation.conf"), "--qml", harness],
                            env=env, capture_output=True, text=True, cwd=ROOT)
    return result.stdout + result.stderr


def same_pixels(a, b):
    """Whether two pictures are the same, pixel for pixel. (ImageChops.difference(...).getbbox() can't say: on RGBA it looks
    at the difference's alpha only, which is 0 for two opaque pictures.)"""
    return a.size == b.size and a.convert("RGBA").tobytes() == b.convert("RGBA").tobytes()


def fnv1a32(text):
    """A person's clock offset from its tab's id, as DroidACP and PlasmaLLM have it."""
    h = 0x811c9dc5
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def moments():
    """(now ms, tabId) pairs: half-second steps over 4 s, which pass every frame of the dots (2 a second, 4 frames) and of the
    Zzz (1 a second, 4 frames), plus one in a blink (150 ms of every 4000), for two tabs."""
    base = 1795900000000
    out = []
    for tab in ("a", "3f9c1a7b"):
        phase = fnv1a32(tab)
        start = base - (base + phase) % 4000 + 400  # clear of a blink
        out += [(start + k * 500, tab) for k in range(8)]
        out.append((start - 400 + 4000 + 60, tab))  # 60 ms into the next blink
    return out


MOVING_LOOKS = 2  # the first looks, drawn at every moment too


def sprite_options(path):
    """The option ids of sprites.txt, in its order: skins, hair styles, hair colours and glyphs."""
    skins, hairs, colours, glyphs, section = [], [], [], [], None
    for line in open(path, encoding="utf-8"):
        w = line.split()
        if not w or w[0].startswith("#"):
            continue
        if w[0] in ("palette", "option", "agent", "face", "hair", "accessory", "bottom", "part", "pose", "sign", "glyph"):
            section = (w[0], w[1] if len(w) > 1 else "")
            if w[0] == "hair":
                hairs.append(w[1])
            if w[0] == "glyph":
                glyphs.append(w[1])
        elif section == ("option", "skin") and len(w) == 2:
            skins.append(w[0])
        elif section == ("option", "haircolor") and len(w) == 2:
            colours.append(w[0])
    return skins, hairs, colours, glyphs


def default_look(seed, path):
    """DroidACP's PixelPeople.defaultLook: Java's String.hashCode of the folder picks the look."""
    skins, hairs, colours, glyphs = sprite_options(path)
    h = 17
    units = seed.encode("utf-16-le")
    for i in range(0, len(units), 2):
        h = (h * 31 + int.from_bytes(units[i:i + 2], "little")) & 0xFFFFFFFF
    n = h & 0x7FFFFFFF
    styles = [hair for hair in hairs if hair != "bald"]
    natural = [c for c in ["black", "dark-brown", "brown", "auburn", "ginger", "blond", "platinum", "grey"] if c in colours]
    return {"skin": skins[n % len(skins)], "hair": styles[(n // 7) % len(styles)], "haircolor": natural[(n // 53) % len(natural)]}


def sprites(work, project):
    """Draws LOOKS' sheets and reads an unstarted agent's look; returns the harness's output."""
    harness = os.path.join(work, "sprites.qml")
    with open(harness, "w") as f:
        f.write(SPRITES.replace("@PROJECT@", project).replace("@WORK@", work).replace("@LOOKS@", json.dumps(LOOKS))
                .replace("@MOMENTS@", json.dumps(moments())).replace("@MOVING_LOOKS@", str(MOVING_LOOKS)))
    env = dict(os.environ, HOME=os.path.join(work, "home"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    result = subprocess.run(["timeout", "30", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                             "--config", os.path.join(work, "sprites.conf"), "--qml", harness],
                            env=env, capture_output=True, text=True, cwd=ROOT)
    return result.stdout + result.stderr


def droidacp_sheet(work, index, look, moment=None):
    """DroidACP's preview tool drawing `look` from PlasmaLLM's copy of sprites.txt, still or at `moment` (now ms, tabId); None
    without DroidACP."""
    tool = os.path.join(DROIDACP_DIR, "tools", "pixelpeople", "preview.py")
    if not os.path.exists(tool):
        return None
    # The tool reads sprites.txt from where DroidACP keeps it, relative to its folder.
    tree = os.path.join(work, "droidacp")
    resources = os.path.join(tree, "core", "src", "main", "resources", "com", "droidacp", "core", "people")
    os.makedirs(resources, exist_ok=True)
    shutil.copy(os.path.join(ROOT, "src", "people", "sprites.txt"), resources)
    out = os.path.join(work, f"droidacp-{index}.png" if moment is None else f"droidacp-{index}-at-{moment[0]}-{moment[1]}.png")
    args = [f"skin={look['skin']}", f"hair={look['hair']}", f"haircolor={look['haircolor']}", "acc=" + ",".join(look["accessories"]),
            f"letter={look['letter']}", f"agent={look['agent']}", "scale=1", "cols=8"]
    if look["shirt"]:
        args.append(f"shirt={look['shirt']}")
    for key in ("bottom", "bottomcolor"):
        if look.get(key):
            args.append(f"{key}={look[key]}")
    if moment is not None:
        args += [f"now={moment[0]}", f"tab={moment[1]}"]
    subprocess.run([sys.executable, "-I", tool, out] + args, cwd=tree, capture_output=True, check=True)
    return out


def settings(work, project, shot):
    """Settings' pixel people, with the run's home; returns the harness's CHECK lines and QML errors."""
    harness = os.path.join(work, "settings.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@UI@", os.path.join(ROOT, "package", "contents", "ui"))
                .replace("@PROJECT@", project).replace("@SHOT@", shot))
    env = dict(os.environ, HOME=os.path.join(work, "home"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_DATA_HOME=os.path.join(work, "data"), XDG_CACHE_HOME=os.path.join(work, "cache"),
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    result = subprocess.run(["timeout", "30", os.path.join(ROOT, "build", "bin", "plasmallm-preview"),
                             "--config", os.path.join(work, "settings.conf"), "--qml", harness],
                            env=env, capture_output=True, text=True, cwd=ROOT)
    log = result.stdout + result.stderr
    errors = [line for line in log.splitlines() if re.search(r"TypeError|ReferenceError|qml:.*[Ee]rror|\.qml:\d+", line)]
    return re.findall(r"CHECK (ok|FAIL) (.*)", log), "CHECK done" in log, errors


NEW_DAY = "[Plasma LLM: a new day]"
SAID_NEW_DAY = "(A new day, says Plasma LLM:"


def set_entry(work, **fields):
    """Changes the mock agent's entry in people.json (None removes a field)."""
    path = os.path.join(work, "config", "plasmallm", "people.json")
    entries = people(work)
    for entry in entries:
        if entry["agent"] == "mock-agent":
            for key, value in fields.items():
                if value is None:
                    entry.pop(key, None)
                else:
                    entry[key] = value
    with open(path, "w") as f:
        json.dump({"people": entries}, f)


def mine(work):
    return next(entry for entry in people(work) if entry["agent"] == "mock-agent")


def new_day(work):
    """get_dressed: once a day, the new day's line, and the setting."""
    today = time.strftime("%Y-%m-%d")
    print("The day it designed its look: get_dressed offered, but not again today")
    answers, prompt, errors, log = run(work, [("get_dressed", {"shirt": "red"})], "dress-same-day", listing=True)
    listed = re.search(r"\(plasmallm tools: ([^)]*)\)", log)
    check(not errors, "no QML errors", errors)
    check(listed and "get_dressed" in listed.group(1), "get_dressed is offered", listed and listed.group(1))
    check(answers and answers[0].startswith("You chose today's clothes already (dark skin, bald, crown)"),
          "designing the look counts as today's clothes", answers)
    check(SAID_NEW_DAY not in log, "and no new day's line on a day it chose")

    print("The setting off")
    set_entry(work, chosen="2026-01-02T03:04:05")
    answers, prompt, errors, log = run(work, [("get_dressed", {"shirt": "red"})], "dress-off", listing=True, conf="dailyClothes=false")
    listed = re.search(r"\(plasmallm tools: ([^)]*)\)", log)
    check(listed and "get_dressed" not in listed.group(1), "get_dressed isn't offered", listed and listed.group(1))
    check("`get_dressed` failed (-32602): Unknown tool: get_dressed" in log, "and a call to it is refused")
    check(SAID_NEW_DAY not in log and "newDay" not in mine(work), "nor is the new day's line sent", mine(work))

    print("A new day: not on a new chat's first message, which names the chat")
    answers, prompt, errors, log = run(work, [("get_dressed", {"skin": "pale"})], "dress-first-message")
    check(answers and answers[0].startswith("get_dressed changes only shirt, accessories, letter, bottom and bottomcolor"), "skin and hair stay", answers)
    check(SAID_NEW_DAY not in log and "newDay" not in mine(work), "the line waits for the chat's next message", mine(work))

    print("A new day: the chat's next message")
    calls = [
        ("get_dressed", {"skin": "pale"}),
        ("get_dressed", {"shirt": "plaid"}),
        ("get_dressed", {"accessories": ["crown", "cap", "scarf"]}),
        ("get_dressed", {"letter": "%"}),
        ("get_dressed", {}),
        ("get_dressed", {"bottom": "kilt"}),
        ("get_dressed", {"bottomcolor": "plaid"}),
        ("get_dressed", {"shirt": "Teal", "accessories": ["santahat"], "letter": "q", "bottom": "Shorts", "bottomcolor": "khaki"}),
        ("get_dressed", {"letter": "none"}),
    ]
    answers, prompt, errors, log = run(work, calls, "dress-new-day", screenshot=os.path.join(work, "shots", "dressed.png"), reopen=True,
                                       skip=1)
    check(not errors, "no QML errors", errors)
    check("(A new day, says Plasma LLM: A new day: if you like, choose today's clothes for your pixel person with get_dressed" in log
          and "You're wearing: dark skin, bald, crown.)" in log, "the next message brings the agent the line, with what it wears",
          log[log.find(SAID_NEW_DAY) - 40:][:400])
    check(len(answers) == len(calls), "every call was answered", answers)
    check(answers[0].startswith("get_dressed changes only shirt, accessories, letter, bottom and bottomcolor"), "skin and hair stay", answers[0])
    check(answers[1].startswith('Unknown shirt "plaid"'), "a shirt that can't be drawn", answers[1])
    check(answers[2] == "At most 2 accessories.", "at most two accessories", answers[2])
    check(answers[3].startswith("The letter on your shirt is one of A to Z"), "a letter that can't be drawn", answers[3])
    check(answers[4].startswith("Nothing to change"), "nothing given, nothing changed (and it still may)", answers[4])
    check(answers[5].startswith('Unknown bottom "kilt": choose one of pants, shorts, skirt, dress'), "a bottom that can't be drawn",
          answers[5])
    check(answers[6].startswith('Unknown bottomcolor "plaid"'), "a bottom colour that can't be drawn", answers[6])
    check(answers[7].startswith("Dressed for today: dark skin, bald, santahat, a teal shirt with the letter Q, khaki shorts."),
          "dressed, in plain words", answers[7])
    check(answers[8].startswith("You chose today's clothes already (dark skin, bald, santahat, a teal shirt with the letter Q, khaki shorts)"),
          "once a day", answers[8])
    entry = mine(work)
    check(entry["person"] == {"skin": "dark", "hair": "bald", "accessories": ["santahat"], "letter": "Q", "shirt": "teal", "bottom": "shorts",
                              "bottomcolor": "khaki"},
          "the clothes are kept; skin and hair as they were", entry["person"])
    check(entry.get("dressed", "").startswith(today) and entry.get("newDay") == today and entry["chosen"].startswith("2026-01-02"),
          "with the day it dressed and had the line", entry)
    check(NEW_DAY not in log, "the chat doesn't show the line as the user's", log[log.find(NEW_DAY) - 200:][:400])

    print("Reopened the same day")
    answers, prompt, errors, log = run(work, [("get_dressed", {"shirt": "red"})], "dress-reopened", reopen=True)
    check(not errors, "no QML errors", errors)
    check(log.count(SAID_NEW_DAY) == 1, "the line isn't sent twice in a day (the reply to it is replayed, once)", log.count(SAID_NEW_DAY))
    check(NEW_DAY not in log, "the replayed message doesn't show the line", log[log.find(NEW_DAY) - 200:][:400])
    # The replayed chat has the earlier refusal; this turn adds one.
    check(log.count("`get_dressed` said: You chose today's clothes already (dark skin, bald, santahat") == 2
          and mine(work)["person"]["shirt"] == "teal", "still once a day: the red shirt is refused", mine(work)["person"])


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-people-")
    project = os.path.join(work, "project")
    shots = os.path.join(work, "shots")
    os.makedirs(shots)
    try:
        print("Drawing the people as DroidACP does")
        os.makedirs(project, exist_ok=True)
        out = sprites(work, project)
        check(all(f"SHEET {i} true" in out for i in range(len(LOOKS))), "every pose of each look is drawn", out[-500:])
        try:
            from PIL import Image
        except ImportError:
            Image = None
        compared = 0
        for i, look in enumerate(LOOKS):
            theirs = droidacp_sheet(work, i, look) if Image else None
            if theirs is None:
                continue
            ours = Image.open(os.path.join(work, f"sheet-{i}.png")).convert("RGBA")
            theirs = Image.open(theirs).convert("RGBA")
            check(same_pixels(ours, theirs),
                  f"look {i + 1} ({look['agent']}): pixel for pixel as DroidACP's preview draws it", (ours.size, theirs.size))
            compared += 1
        if not compared:
            print("  --  not compared with DroidACP's drawing: its preview tool or Pillow isn't here")
        problems = re.search(r"PROBLEMS (\[.*\])", out)
        check(problems and json.loads(problems.group(1)) == [], "sprites.txt's frames and blink read without problems",
              problems and problems.group(1))
        check(all(f"MOMENT {i} {k} true" in out for i in range(MOVING_LOOKS) for k in range(len(moments()))),
              "and at each moment", out[-500:])
        if compared:
            differ, same = 0, 0
            for i in range(MOVING_LOOKS):
                still = Image.open(os.path.join(work, f"sheet-{i}.png")).convert("RGBA")
                for k, moment in enumerate(moments()):
                    ours = Image.open(os.path.join(work, f"sheet-{i}-at-{k}.png")).convert("RGBA")
                    theirs = Image.open(droidacp_sheet(work, i, LOOKS[i], moment)).convert("RGBA")
                    if same_pixels(ours, theirs):
                        same += 1
                    else:
                        check(False, f"look {i + 1} at {moment[0]} for tab {moment[1]}: pixel for pixel as DroidACP's preview draws it")
                    moved = not same_pixels(ours, still)
                    differ += moved
                    if k % 9 == 8:  # each tab's moment in a blink
                        check(moved, f"look {i + 1} blinks for tab {moment[1]} at {moment[0]}")
            total = MOVING_LOOKS * len(moments())
            check(same == total, f"at {total} moments (every frame of the dots and the Zzz, and a blink, for two tabs), pixel for pixel as "
                  "DroidACP's preview draws them")
            check(differ >= total // 2, "and they move: most moments differ from the still people", f"{differ} of {total}")
        upstream = os.path.join(DROIDACP_DIR,
                                "core", "src", "main", "resources", "com", "droidacp", "core", "people", "sprites.txt")
        if os.path.exists(upstream) and open(upstream, "rb").read() != open(os.path.join(ROOT, "src", "people", "sprites.txt"), "rb").read():
            print("  --  note: DroidACP's sprites.txt has changed since PlasmaLLM's copy (src/people/sprites.txt); copy it again")
        check([fnv1a32(t) for t in ("", "a", "godotproj", "DroidACP")] == [0x811c9dc5, 0xe40c292c, 0x8990f585, 0x497f4093],
              "the test's clock offsets are DroidACP's (fnv1a32 of the tab's id)")

        print("A pixel person moving in a window")
        moved = animation(work)
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", moved):
            if what != "done":
                check(status == "ok", what)
        check("CHECK done" in moved, "the moving person's run finished", moved[-800:])
        look = json.loads(re.search(r"LOOK (\{.*\})", out).group(1))
        expected = default_look(project, os.path.join(ROOT, "src", "people", "sprites.txt"))
        check({k: look[k] for k in expected} == expected and look["letter"] == "P" and look["shirt"] == "" and look["agent"] == "unknown"
              and look["accessories"] == [] and look["name"] == "project",
              "before it chooses, an agent has DroidACP's default look for its folder, with the folder's letter", (look, expected))
        check("ACTIVITY stopped | not running" in out, "an agent that isn't running: stopped, in words")

        print("A first chat: the tool, its checks, and the choice kept")
        calls = [
            ("pixel_person", {"skin": "purple", "hair": "short"}),
            ("pixel_person", {"skin": "medium", "hair": "short", "haircolor": "blond", "accessories": ["glasses", "cap", "crown"]}),
            ("pixel_person", {"skin": "medium", "hair": "short", "haircolor": "blond", "hat": "top"}),
            ("pixel_person", {"skin": "medium", "hair": "curly"}),
            ("pixel_person", {"skin": "medium", "hair": "curly", "haircolor": "blond", "letter": "%"}),
            ("pixel_person", {"skin": "medium", "hair": "curly", "haircolor": "blond", "shirt": "plaid"}),
            ("pixel_person", ASKED_LOOK),
            ("pixel_person", {"skin": "dark", "hair": "bald"}),
        ]
        answers, prompt, errors, log = run(work, calls, "first", screenshot=os.path.join(shots, "chat.png"))
        check(not errors, "no QML errors", errors)
        check(ASKS in prompt and "pixel_person tool" in prompt, "the chat's instructions ask the agent to design one", prompt[-400:])
        check(len(answers) == len(calls), "every call was answered", answers)
        check(answers[0].startswith('Unknown skin "purple": choose one of pale, light, medium-light'), "an unknown skin, with the choices", answers[0])
        check(answers[1] == "At most 2 accessories.", "at most two accessories", answers[1])
        check(answers[2].startswith('Unknown option "hat"'), "an option that isn't one", answers[2])
        check(answers[3].startswith("Choose a haircolor: one of black, dark-brown"), "hair needs a colour", answers[3])
        check(answers[4].startswith("The letter on your shirt is one of A to Z"), "a letter that can't be drawn", answers[4])
        check(answers[5].startswith('Unknown shirt "plaid": choose one of red, orange, yellow') and '"agent"' in answers[5],
              "a shirt that can't be drawn", answers[5])
        check(answers[6].startswith("Saved: medium skin, spiky teal hair, roundglasses, headphones, the letter P on the shirt."),
              "a good choice is saved, in plain words", answers[6])
        check(answers[7].startswith("You already chose your pixel person for this project (on ") and "spiky teal hair" in answers[7],
              "a second choice is refused, saying what it chose", answers[7])
        saved = people(work)
        check(len(saved) == 1 and saved[0]["agent"] == "mock-agent" and saved[0]["agentTitle"] == "Mock Agent"
              and saved[0]["folder"] == project and saved[0]["person"] == SAVED_LOOK,
              "kept once, for the agent and the project folder, tidied (lower case, a capital letter), its agent's shirt", saved)

        print("A new chat: neither offered nor asked")
        answers, prompt, errors, log = run(work, [("pixel_person", {"skin": "dark", "hair": "bald"})], "second", listing=True)
        listed = re.search(r"\(plasmallm tools: ([^)]*)\)", log)
        check(prompt and ASKS not in prompt, "its instructions don't ask", prompt[-300:])
        check(listed and "todo_add" in listed.group(1) and "pixel_person" not in listed.group(1), "the tool isn't offered",
              listed and listed.group(1))
        check("`pixel_person` failed (-32602): Unknown tool: pixel_person" in log, "and a call to it is refused")
        check(people(work)[0]["person"] == SAVED_LOOK, "the choice is unchanged")

        print("A look from before shirts: a shirt, once")
        entries = people(work)
        del entries[0]["person"]["shirt"]
        with open(os.path.join(work, "config", "plasmallm", "people.json"), "w") as f:
            json.dump({"people": entries}, f)
        calls = [
            ("pixel_person", {"skin": "dark", "hair": "bald", "shirt": "red"}),
            ("pixel_person", {"shirt": "plaid"}),
            ("pixel_person", {"shirt": "Navy"}),
            ("pixel_person", {"shirt": "red"}),
        ]
        answers, prompt, errors, log = run(work, calls, "shirt", listing=True)
        listed = re.search(r"\(plasmallm tools: ([^)]*)\)", log)
        check(ASKS_SHIRT in prompt and ASKS not in prompt, "its instructions offer a shirt, not a new look", prompt[-500:])
        check(listed and "pixel_person" in listed.group(1), "the tool is offered", listed and listed.group(1))
        check(len(answers) == len(calls), "every call was answered", answers)
        check(answers[0].startswith("Your look is kept (medium skin, spiky teal hair") and "only the shirt can be added" in answers[0],
              "anything but the shirt is refused", answers[0])
        check(answers[1].startswith('Unknown shirt "plaid"'), "a shirt that can't be drawn", answers[1])
        check(answers[2].startswith("Saved: medium skin, spiky teal hair, roundglasses, headphones, a navy shirt with the letter P."),
              "the shirt is added", answers[2])
        check(answers[3].startswith("You already chose your pixel person"), "once", answers[3])
        check(people(work)[0]["person"] == dict(SAVED_LOOK, shirt="navy"), "the rest of the look is kept", people(work))

        print("Settings: let it choose again")
        entries = people(work) + [{"agent": "other-agent", "agentTitle": "Other Agent", "folder": os.path.join(work, "elsewhere"),
                                   "chosen": "2026-01-02T03:04:05", "person": {"skin": "pale", "hair": "bob", "haircolor": "red",
                                                                               "accessories": [], "letter": ""}}]
        with open(os.path.join(work, "config", "plasmallm", "people.json"), "w") as f:
            json.dump({"people": entries}, f)
        shot = os.path.join(shots, "settings.png")
        checks, done, errors = settings(work, project, shot)
        for status, what in checks:
            check(status == "ok", what)
        check(done and checks and not errors, "the Settings page ran without QML errors", errors[:5])
        check(os.path.exists(shot), "a screenshot of Settings' pixel people", shot)
        check([entry["agent"] for entry in people(work)] == ["other-agent"], "only the other agent's is left in the file", people(work))

        print("The next chat: offered again")
        answers, prompt, errors, log = run(work, [("pixel_person", {"skin": "dark", "hair": "bald", "accessories": ["crown"]})], "third",
                                           listing=True)
        listed = re.search(r"\(plasmallm tools: ([^)]*)\)", log)
        check(ASKS in prompt, "its instructions ask again", prompt[-300:])
        check(listed and "pixel_person" in listed.group(1), "the tool is offered again", listed and listed.group(1))
        check(answers and answers[0].startswith("Saved: dark skin, bald, crown."), "and it can choose anew (bald needs no colour)", answers)

        new_day(work)
    except AssertionError as e:
        print(f"FAILED after {passed} checks: {e}\nThe runs' folder: {work}")
        sys.exit(1)
    print(f"All {passed} checks passed. Screenshots: {shots}/chat.png and settings.png")


if __name__ == "__main__":
    main()
