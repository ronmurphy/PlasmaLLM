#!/usr/bin/env python3
"""Tests, headless, the agent's go_to_definition, find_references and
find_implementations (docs/lsp-tools.md, the app's side), with the mock agent and src/lsp's
stand-in language server (src/lsp/tests/fake_lsp.py) in place of
rust-analyzer.

    python3 tests/lsp_tools_test.py

Three windows, side by side:
- answers: the tools are offered and answer as `path:line` text; a name
  not on its line is an error; a file no server serves, one whose server
  isn't installed and one whose Godot editor has another project open
  are answered by code_map instead; a change of the threads setting
  starts the server again; switched off in Settings, it stops and
  code_map answers, and switched back on it answers again; an edit through the app and a file a command
  wrote both reach the server (fileChanged, and the sweep at the turn's
  end); find_implementations is offered, answers what implements a trait
  and that nothing implements a function, and for a GDScript file (Godot
  doesn't answer it) gives code_map's "Extended by";
  nothing is left running after the window quits.
- crash: a server that crashes as it starts is reported in the tool's
  answer, and in the app's log with what it wrote to stderr.
- loading: a server still reading the project answers "still reading",
  which isn't an error, after about 45 seconds (src/lsp's wait).
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
FAKE = os.path.join(ROOT, "src", "lsp", "tests", "fake_lsp.py")
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property real waitUntil: 0

    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    // Each of the mock agent's tool turns ends with "Done.".
    function turns() { return (s(0).chat.transcript().match(/Done\./g) || []).length; }
    function send(text) { s(0).sendPrompt(text, []); }
    function dump() {
        console.log("TRANSCRIPT " + JSON.stringify(s(0).chat.transcript()));
        console.log("APPLOG " + JSON.stringify(s(0).log));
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
            if (step && Date.now() >= root.waitUntil && (!step.until || step.until())) {
                root.stepIndex++;
                if (step.then) step.then();
            }
        }
    }
    Timer { interval: @TIMEOUT@; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); dump(); Qt.quit(); } }
}
"""

DEF_ALPHA = 'tool go_to_definition {"path": "src/main.rs", "line": 6, "name": "alpha"}'

STEPS = {
    "answers": """[
        { until: () => ready(0), then: () => send([
            'tool? go_to_definition {"path": "src/main.rs", "line": 6, "name": "alpha"}',
            'tool find_references {"path": "src/main.rs", "line": 1, "name": "alpha"}',
            'tool go_to_definition {"path": "src/main.rs", "line": 2, "name": "gamma"}',
            'tool go_to_definition {"path": "notes.txt", "line": 1, "name": "alpha"}',
            'tool go_to_definition {"path": "src/view.gd", "line": 1, "name": "alpha"}',
            'tool go_to_definition {"path": "src/app.cpp", "line": 1, "name": "alpha"}',
            'tool find_references {"path": "src/main.rs", "line": 6}',
        ].join("\\n")) },
        // An edit through the app, of a file git ignores, so only
        // fileChanged can tell the server.
        { until: () => ready(0) && turns() === 1, then: () => send('fswrite hello.py print("hi")') },
        // A question in between, to tell the two apart in the server's log,
        // once the change has gone out (src/lsp gathers them for 100 ms).
        { until: () => ready(0) && turns() === 2, then: () => { root.waitUntil = Date.now() + 500; } },
        { then: () => send('""" + DEF_ALPHA + """') },
        // A file written as a command would: only the sweep finds it.
        { until: () => ready(0) && turns() === 3, then: () => send('touch src/lib.rs fn beta() {}') },
        { until: () => ready(0) && turns() === 4, then: () => { root.waitUntil = Date.now() + 2000; } },
        // The Settings' language-server threads changed: the server running
        // is started again, with the new share, for the next question.
        { then: () => { s(0).lspThreads = "allButOneCore"; send('""" + DEF_ALPHA + """'); } },
        { until: () => ready(0) && turns() === 5, then: () => { root.waitUntil = Date.now() + 500; } },
        // Switched off in Settings: the server stops, and code_map answers.
        { then: () => { s(0).lspServersOff = "rust-analyzer"; send('""" + DEF_ALPHA + """'); } },
        { until: () => ready(0) && turns() === 6, then: () => { root.waitUntil = Date.now() + 500; } },
        // And back on: it starts again for the next question.
        { then: () => { s(0).lspServersOff = ""; send('""" + DEF_ALPHA + """'); } },
        { until: () => ready(0) && turns() === 7, then: () => { root.waitUntil = Date.now() + 500; } },
        { then: () => send([
            'tool find_implementations {"path": "src/shapes.rs", "line": 1, "name": "Shape"}',
            'tool find_implementations {"path": "src/main.rs", "line": 1, "name": "alpha"}',
            'tool find_implementations {"path": "src/base.gd", "line": 1, "name": "Base"}',
        ].join("\\n")) },
        { until: () => ready(0) && turns() === 8, then: () => { root.waitUntil = Date.now() + 500; } },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
    "crash": """[
        { until: () => ready(0), then: () => send('""" + DEF_ALPHA + """') },
        { until: () => ready(0) && turns() === 1, then: () => { root.waitUntil = Date.now() + 500; } },
        { then: () => { dump(); Qt.quit(); } },
    ]""",
    "loading": """[
        { until: () => ready(0), then: () => send('""" + DEF_ALPHA + """') },
        { until: () => ready(0) && turns() === 1, then: () => { dump(); Qt.quit(); } },
    ]""",
}

FAKE_FLAGS = {"answers": [], "crash": ["--crash-on-init"], "loading": ["--status", "60000"]}

MAIN_RS = """fn alpha() -> i32 {
    1
}

fn main() {
    let x = alpha();
    println!("{}", x);
}
"""


def start(name):
    work = tempfile.mkdtemp(prefix=f"plasmallm-lsp-{name}-")
    folder = os.path.join(work, "alpha")
    os.makedirs(os.path.join(folder, "src"))
    files = {
        "src/main.rs": MAIN_RS,
        "notes.txt": "alpha, in plain text\n",
        "src/view.gd": "var alpha = 1\n",
        "project.godot": "config_version=5\n",
        "src/app.cpp": "auto copy = alpha;\n",
        ".gitignore": "hello.py\n",
        "src/shapes.rs": "trait Shape {}\nstruct Circle;\nimpl Shape for Circle {}\n",
        "src/base.gd": "class_name Base\n",
        "src/derived.gd": "class_name Derived\nextends Base\n",
    }
    hour_ago = time.time() - 3600
    for path, text in files.items():
        full = os.path.join(folder, path)
        with open(full, "w") as f:
            f.write(text)
        os.utime(full, (hour_ago, hour_ago))
    subprocess.run(["git", "init", "-q", folder], check=True)
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    # The stand-in Godot, an editor with another project open.
    other = os.path.join(work, "other")
    os.makedirs(other)
    godot = subprocess.Popen([sys.executable, FAKE, "--port", "0", "--project", other], stdout=subprocess.PIPE, text=True)
    godot_port = godot.stdout.readline().strip()
    fake = " ".join(['"%s"' % sys.executable, '"%s"' % FAKE, "--pid-file", os.path.join(work, "server.pid"),
                     "--log-file", os.path.join(work, "server.log"), "--count-file", os.path.join(work, "server.count")]
                    + FAKE_FLAGS[name])
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1",
               # Rust is the stand-in; clangd and qmlls "not installed"; Godot
               # an editor with another project open.
               PLASMALLM_LSP_RUST_ANALYZER=fake, PLASMALLM_LSP_CLANGD="", PLASMALLM_LSP_QMLLS="",
               PLASMALLM_LSP_GODOT_PORT=godot_port)
    timeout = 90000 if name == "loading" else 60000
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@STEPS@", STEPS[name]).replace("@TIMEOUT@", str(timeout)))
    print(f"{name}: working in {work}")
    out = open(os.path.join(work, "window.log"), "w")
    proc = subprocess.Popen(["timeout", str(timeout // 1000 + 30), pt.PREVIEW, "--config", config, "--verbose",
                             "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                             "--qml", harness],
                            env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return {"name": name, "work": work, "proc": proc, "out": out, "godot": godot, "other": other}


def finish(run):
    code = run["proc"].wait()
    run["out"].close()
    run["godot"].kill()
    run["godot"].wait()
    work = run["work"]
    with open(os.path.join(work, "window.log"), errors="replace") as f:
        text = f.read()
    # QML's own file:line, not the answers about the project's files.
    errors = [line for line in text.splitlines() if not line.startswith(("qml: TRANSCRIPT", "qml: APPLOG"))
              and re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|(?:^|[\s'(])(?:file://|/)\S+\.qml:\d+", line)]
    check(not errors, f"{run['name']}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{run['name']}: the window ended normally", code)
    found = re.search(r"TRANSCRIPT (.*)", text)
    check(found, f"{run['name']}: the harness gave the transcript")
    transcript = json.loads(found.group(1))
    applog = json.loads(re.search(r"APPLOG (.*)", text).group(1))
    # What each call said, and how its card ended, in order.
    said = re.findall(r"`(\w+)` said: (.*?)(?=\n`\w+` said: |\nDone\.|\Z)", transcript, re.S)
    cards = re.findall(r"> Tool \(\w+, (\w+)\): mcp__plasmallm__(\w+)", transcript)
    log_path = os.path.join(work, "server.log")
    server_log = open(log_path).read().split("\n") if os.path.exists(log_path) else []
    pid_path = os.path.join(work, "server.pid")
    pid = int(open(pid_path).read().strip()) if os.path.exists(pid_path) else None
    count_path = os.path.join(work, "server.count")
    starts = len(open(count_path).read().split()) if os.path.exists(count_path) else 0
    return {"starts": starts, "transcript": transcript, "applog": applog, "said": said, "cards": cards, "server_log": server_log, "pid": pid,
            "other": run["other"]}


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    # A zombie left for its parent counts as gone.
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().split(")")[-1].split()[0] != "Z"
    except OSError:
        return False


def check_answers(r):
    said, cards = r["said"], r["cards"]
    tools = re.search(r"\(plasmallm tools: (.*?)\)", r["transcript"])
    check(tools and "go_to_definition" in tools.group(1) and "find_references" in tools.group(1)
          and "find_implementations" in tools.group(1),
          "answers: the three tools are offered with a stand-in server", tools and tools.group(1))
    check(len(said) >= 14 and len(cards) >= 14, "answers: every call answered", (len(said), len(cards)))
    definition, references, not_there, text_file, gd, cpp, no_name, again = said[:8]
    check("src/main.rs:1" in definition[1] and cards[0] == ("completed", "go_to_definition"),
          "answers: go_to_definition gives the line it's defined on", definition)
    check("src/main.rs:1" in references[1] and "src/main.rs:6" in references[1] and cards[1][0] == "completed",
          "answers: find_references gives both places", references)
    check("gamma" in not_there[1] and "line 2" in not_there[1] and cards[2][0] == "failed",
          "answers: a name not on its line is an error that says so", not_there)
    check(text_file[1].startswith("No language server for this file (No language server serves .txt files)")
          and "code_map" in text_file[1] and "src/main.rs" in text_file[1] and cards[3][0] == "completed",
          "answers: a .txt file gets code_map's answer instead", text_file[1][:300])
    check(f"Godot has another project open ({r['other']}), not this one" in gd[1] and "src/main.rs" in gd[1]
          and cards[4][0] == "completed",
          "answers: a Godot editor with another project open is refused, and code_map answers", gd[1][:300])
    check("clangd isn't installed" in cpp[1] and "src/main.rs" in cpp[1], "answers: so does one not installed", cpp[1][:200])
    check(cards[6][0] == "failed" and "name" in no_name[1], "answers: a call without a name or column is refused", no_name)
    check("src/main.rs:1" in again[1], "answers: the server answers again in a later turn", again)
    # The server's log: the edit through the app (fileChanged), then the
    # question in between, then the file a command wrote (the sweep).
    log = r["server_log"]
    marks = [i for i, m in enumerate(log) if m == "textDocument/definition"]
    watched = [i for i, m in enumerate(log) if m == "workspace/didChangeWatchedFiles"]
    # The first turn's, the third's, the fifth's and the seventh's; the
    # others never reach it.
    check(len(marks) == 4, "answers: the server was asked the four definitions it could answer", log)
    between = marks[1]
    check(any(i < between for i in watched), "answers: an edit through the app reaches the server", log)
    check(any(i > between for i in watched), "answers: a file a command wrote reaches it at the turn's end", log)
    check("src/main.rs:1" in said[8][1], "answers: a change of the language-server threads setting starts the server again",
          said[8])
    check("switched off in Settings" in said[9][1] and "src/main.rs" in said[9][1] and cards[9][0] == "completed",
          "answers: a server switched off in Settings stops, and code_map answers", said[9][1][:300])
    check("src/main.rs:1" in said[10][1], "answers: switched back on, it answers again", said[10])
    # Started first, again for the threads, and again once back on.
    implementing, none, gd_base = said[11:14]
    check(implementing[1].startswith("1 implementation in 1 file:") and "src/shapes.rs:3:" in implementing[1]
          and cards[11] == ("completed", "find_implementations"),
          "answers: find_implementations gives what implements a trait", implementing)
    check(none[1].startswith("rust-analyzer found nothing implementing it there") and cards[12][0] == "completed",
          "answers: and says when nothing does, which is no error", none)
    check(gd_base[1].startswith("No language server answers this for this file (Godot doesn't answer where things are implemented)")
          and "Extended by (by name):" in gd_base[1] and "src/derived.gd" in gd_base[1] and cards[13][0] == "completed",
          "answers: a GDScript class gets code_map's \"Extended by\" instead", gd_base[1][:400])
    check(log.count("textDocument/implementation") == 2, "answers: the server was asked only the two Rust ones", log)
    check(r["starts"] == 3, "answers: the server was started three times", r["starts"])
    check("Language server: rust-analyzer was stopped" in r["applog"], "answers: the app's log says the server was stopped",
          [line for line in r["applog"].splitlines() if "Language server" in line][:3])
    check(r["pid"] and not alive(r["pid"]), "answers: no server left running after the window quit", r["pid"])


def check_crash(r):
    said, cards = r["said"], r["cards"]
    check(said and "crashed" in said[0][1] and cards and cards[0][0] == "failed",
          "crash: the tool's answer says the server crashed", said[:1])
    check("Language server: rust-analyzer crashed" in r["applog"] and "boom" in r["applog"],
          "crash: the app's log has it, with what it wrote to stderr",
          [line for line in r["applog"].splitlines() if "Language server" in line or "boom" in line][:4])
    check(r["pid"] and not alive(r["pid"]), "crash: nothing left running", r["pid"])


def check_loading(r):
    said, cards = r["said"], r["cards"]
    check(said and "still reading the project" in said[0][1] and "ask again in a minute" in said[0][1],
          "loading: a server still reading says so", said[:1])
    check(cards and cards[0][0] == "completed", "loading: and that's no error", cards[:1])
    check(r["pid"] and not alive(r["pid"]), "loading: nothing left running", r["pid"])


def main():
    try:
        runs = [start(name) for name in ("loading", "answers", "crash")]
        results = {run["name"]: finish(run) for run in runs}
        check_answers(results["answers"])
        check_crash(results["crash"])
        check_loading(results["loading"])
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
