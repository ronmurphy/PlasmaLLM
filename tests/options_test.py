#!/usr/bin/env python3
"""Tests, headless, that each agent's picks are remembered (TASKLIST item 44).

    python3 tests/options_test.py

Claude's adapter keeps a model or effort picked in the app only for that
chat. The app saves each pick per agent and project folder (chats.json) and
sets it again on every new or reopened chat there, before its first prompt.
The real window runs with the mock agent in two tabs, driven by a harness
(plasmallm-preview --qml), in a throwaway home. The mock keeps options per
chat, offers a "max" effort only with Opus, and offers the permission mode
as an option too (MOCK_MODE_OPTION), as Claude's adapter does.
1. In alpha, the user picks effort Max, model Sonnet, fast mode, and the
   mode "Bypass permissions".
2. A new chat in alpha: Sonnet and fast mode again; effort stays High,
   since Sonnet doesn't offer Max; the mode isn't brought back.
3. The user picks Opus, reopens the first chat and sends a message at
   once: the agent sees Opus, Max and fast mode in that first turn.
4. Beta's new chat keeps the agent's defaults: picks are per folder.
"""

import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHATS = {"alpha": "mock-alpha-chat", "beta": "mock-beta-chat"}
check = pt.check

HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property string firstChat: ""
    property string secondChat: ""
    property string betaChat: ""

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function opt(i, id) { const o = s(i).configOptions.find(o => o.id === id); return o ? o.currentValue : undefined; }
    function opts(i) { return ["model", "effort", "fast", "mode"].map(id => id + "=" + opt(i, id)).join(" "); }
    function said(i, text) { return s(i).chat.transcript().indexOf(text) >= 0; }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = run();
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
    Timer { interval: 60000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }

    function run() {
        return [
            { until: () => ready(0) && ready(1), then: () => {
                check(opts(0) === "model=opus effort=high fast=false mode=default", "alpha starts with the agent's defaults: " + opts(0));
                root.firstChat = s(0).sessionId;
                root.betaChat = s(1).sessionId;
                s(0).setConfigOption("effort", "max");
                s(0).setConfigOption("model", "sonnet");
                s(0).setConfigOption("fast", true);
                s(0).setConfigOption("mode", "bypassPermissions");
            } },
            { until: () => opt(0, "model") === "sonnet" && opt(0, "effort") === "high" && opt(0, "mode") === "bypassPermissions", then: () => {
                check(opt(0, "fast") === true, "the picks are made; Sonnet put the effort back to High: " + opts(0));
                s(0).newSession();
            } },
            { until: () => ready(0) && s(0).sessionId !== root.firstChat, then: () => {
                root.secondChat = s(0).sessionId;
                check(opt(0, "model") === "sonnet" && opt(0, "fast") === true, "a new chat gets Sonnet and fast mode again: " + opts(0));
                check(opt(0, "effort") === "high", "not Max, which Sonnet doesn't offer: " + opts(0));
                check(s(0).log.indexOf("Not setting the saved effort (max): the agent doesn't offer it now") >= 0, "and the log says why");
                check(opt(0, "mode") === "default", "the permission mode isn't brought back: " + opts(0));
                s(0).setConfigOption("model", "opus");
                s(0).loadSession(root.firstChat);
                s(0).sendPrompt("which options", []);
            } },
            { until: () => ready(0) && said(0, "Options: model"), then: () => {
                check(s(0).sessionId === root.firstChat, "the first chat is open again");
                check(said(0, "Options: model opus, effort max, fast on."), "its first turn already had Opus, Max and fast mode: "
                      + s(0).chat.transcript().slice(-200));
                check(opts(0) === "model=opus effort=max fast=true mode=default", "and the pickers show them: " + opts(0));
                s(1).newSession();
            } },
            { until: () => ready(1) && s(1).sessionId !== root.betaChat, then: () => {
                check(opts(1) === "model=opus effort=high fast=false mode=default", "beta's folder keeps the defaults: " + opts(1));
                Qt.quit();
            } },
        ];
    }
}
"""


def main():
    work = tempfile.mkdtemp(prefix="plasmallm-options-")
    store = {"sessions": {}}
    tabs = []
    for name, chat in CHATS.items():
        folder = os.path.join(work, name)
        os.makedirs(folder)
        store["sessions"][chat] = {"cwd": folder, "title": f"Work on {name}", "updatedAt": "2026-11-29T10:00:00.000Z", "updates": [
            {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": f"Work on {name}"}}]}
        tabs.append({"folder": folder, "chatId": chat, "title": f"Work on {name}"})
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump(store, f)
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps(tabs))}\n")
    data = os.path.join(work, "data")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=data, XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work, MOCK_MODE_OPTION="1",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT))
    log = os.path.join(work, "window.log")
    try:
        with open(log, "w") as out:
            code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                                   "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                                   "--qml", harness],
                                  env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
        with open(log, errors="replace") as f:
            text = f.read()
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(status == "ok", what)
        errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors or timeouts", errors[:5])
        check(code == 0, "the window ended normally", code)

        with open(os.path.join(data, "plasmallm", "chats.json")) as f:
            folders = json.load(f)["folders"]
        saved = {k: v for k, v in folders.get(os.path.join(work, "alpha"), {}).items() if k.startswith("options:")}
        check(len(saved) == 1 and list(saved.values())[0] == {"effort": "max", "model": "opus", "fast": True},
              "chats.json keeps alpha's picks, per agent, without the mode", saved)
        check(not any(k.startswith("options:") for k in folders.get(os.path.join(work, "beta"), {})), "and nothing for beta")
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
