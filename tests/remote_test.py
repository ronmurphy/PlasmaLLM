#!/usr/bin/env python3
"""Tests, headless, Remote Control (the agent's /remote-control) in the
window: the switch in the message box's options, turns that come from the
Claude app, and Remote Control coming back after a restart.

    python3 tests/remote_test.py

It runs the real window with the mock agent (MOCK_REMOTE_CONTROL=1, which
answers /remote-control as claude-agent-acp does and plays turns "from the
Claude app") three times, through a harness (plasmallm-preview --qml), in a
throwaway home:
1. turning it on and off (the switch, and typed), its link; turns from the
   Claude app and Claude's own: shown as working, then done; Stop; a turn
   whose result never comes; a message from the app during our own turn;
   a phone sees those turns like any other;
2. after restart_app: the restart notice first, then Remote Control on again;
3. a start where Remote Control can't be turned on: tried once.
The options with Remote Control on are saved as remote.png in the run's
folder, and a reopened chat with a remote message as remote-message.png.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import struct
import time
import zlib

os.environ.setdefault("PHONE_TEST_PORT", "18769")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
CHAT = "mock-alpha-chat"
URL = f"https://claude.ai/code/session_{CHAT}"
FROM_APP = "Also, a message typed in the Claude app meanwhile."
APP_PICTURE = "QXBwUGljdHVyZQ=="  # the mock's picture "from the Claude app"

HARNESS = """
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property var finished: []
    property var statusTexts: []
    property bool shotDone: false
    property double mark: 0

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function say(what) { console.log("STEP " + what); }
    function go(name) { return FileUtils.exists("@WORK@/go-" + name); }
    function tab() { return win.tabList[0]; }
    function s() { return tab().session; }
    function ready() { return win.tabList.length > 0 && s().status === AgentSession.Ready && s().sessionId.length > 0 && !s().replaying; }
    function transcript() { return s().chat.transcript(); }
    function said(text) { return transcript().indexOf(text) >= 0; }
    function count(text) { return transcript().split(text).length - 1; }
    function find(item, name) {
        if (!item) return null;
        if (item.objectName === name) return item;
        for (const child of item.children) {
            const found = find(child, name);
            if (found) return found;
        }
        return null;
    }

    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
        steps = @STAGE@ === 1 ? switching() : @STAGE@ === 2 ? afterRestart() : @STAGE@ === 3 ? cantTurnOn() : startedByAgent();
    }
    Connections {
        target: win && win.tabList.length > 0 ? root.s() : null
        function onTurnFinished(stopReason) { root.finished = root.finished.concat([stopReason]); }
        function onStatusChanged() { root.statusTexts = root.statusTexts.concat([root.s().statusMessage]); }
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
    Timer { interval: 100000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.stepIndex); Qt.quit(); } }

    function switching() {
        return [
            { until: () => ready() && s().remoteControlAvailable, then: () => {
                check(!s().remoteControl && s().remoteControlUrl === "" && !tab().remoteWanted, "Remote Control is offered, and off");
                say("ready");
            } },
            { until: () => go("phone-joined"), then: () => {
                check(s().setRemoteControl(true) && s().remoteControlChanging, "the switch sends the command");
            } },
            { until: () => s().remoteControl && ready(), then: () => {
                check(s().remoteControlUrl === "@URL@", "on, with the chat's link: " + s().remoteControlUrl);
                check(said("> info: Remote Control is on. Carry on with this chat in the Claude app, or in your browser: @URL@")
                      && !said("Remote Control is active") && !said("## You\\n\\n/remote-control"),
                      "a notice says it is on, with the link, instead of the agent's answer; the command isn't shown");
                check(tab().remoteWanted, "the tab remembers it");
                const on = find(win.contentItem, "remoteControlOn");
                check(on && on.visible, "the message box shows it is on");
                on.clicked(); // opens the options
            } },
            { until: () => find(win.contentItem, "remoteControlSwitch") !== null, then: () => {
                const sw = find(win.contentItem, "remoteControlSwitch");
                check(sw.checked && sw.enabled, "the options' switch is on");
                root.mark = Date.now();
            } },
            { until: () => Date.now() - mark > 700, then: () => { // once the options have faded in
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/remote.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => {
                const sw = find(win.contentItem, "remoteControlSwitch");
                sw.toggle();
                sw.toggled();
                check(!sw.checked && s().remoteControlChanging && !sw.enabled, "switched off, it waits for the agent");
            } },
            { until: () => !s().remoteControl && ready(), then: () => {
                check(said("> info: Remote Control is off.") && !tab().remoteWanted && s().remoteControlUrl === "", "off, and forgotten");
                s().sendPrompt("/remote-control", []);
            } },
            { until: () => s().remoteControl && ready(), then: () => {
                check(said("## You\\n\\n/remote-control") && tab().remoteWanted, "typed, it works too (and is shown, as typed)");
                s().sendPrompt("remote Hi from the app", []);
            } },
            { until: () => said("## You (remote message)\\n\\nHi from the app"), then: () => {
                check(s().status === AgentSession.Prompting && s().busy && tab().activity === "working",
                      "a message from the Claude app: the chat shows it and is working");
                check(s().statusMessage === "Working on a message from the Claude app…", "saying where it came from: " + s().statusMessage);
                check(said("## You (remote message)\\n\\nHi from the app") && said("## You\\n\\nremote Hi from the app"),
                      "marked as a remote message, unlike the prompt before it");
                check(!s().turnStartedByApp(), "a person's turn");
                check(!s().setRemoteControl(false), "Remote Control can't be switched meanwhile");
                // A command typed meanwhile waits for the turn to end (TASKLIST item 41).
                check(s().sendPrompt("/meanwhile", []) && s().waitingMessages.length === 1, "a command typed meanwhile waits");
                s().dropWaiting(s().waitingMessages[0].id);
            } },
            { until: () => ready() && said("Answer for the Claude app: Hi from the app."), then: () => {
                check(finished[finished.length - 1] === "end_turn" && finished.length >= 5, "it ends at its result: " + finished);
                s().sendPrompt("remote-own", []);
            } },
            { until: () => ready() && said("Answer for the Claude app: on my own."), then: () => {
                check(statusTexts.indexOf("Working…") >= 0 && s().turnStartedByApp(), "a turn Claude starts on its own is one too");
                s().sendPrompt("remote-slow Keep going", []);
            } },
            { until: () => said("Answer for the Claude app: Keep going."), then: () => s().cancel() },
            { until: () => ready(), then: () => {
                check(finished[finished.length - 1] === "cancelled" && said("> info: Stopped."), "Stop stops it: " + finished);
                s().sendPrompt("remote-nocost Quiet one", []);
            } },
            { until: () => said("Answer for the Claude app: Quiet one."), then: () => { root.mark = Date.now(); } },
            { until: () => ready(), then: () => {
                check(Date.now() - mark > 1000 && finished[finished.length - 1] === "end_turn",
                      "a turn whose result never comes ends once quiet: " + (Date.now() - mark) + " ms");
                s().sendPrompt("remote-now", ["@WORK@/dot.png"]);
            } },
            { until: () => ready() && said("Done.") && said("@FROM_APP@"), then: () => {
                check(count("## You\\n\\nremote-now") === 1, "our own prompt isn't shown twice when echoed");
                check(transcript().indexOf("Working on it.") < transcript().indexOf("@FROM_APP@"),
                      "a message from the app during our own turn is shown (it used to be left out)");
                say("done");
                Qt.quit();
            } },
        ];
    }

    function afterRestart() {
        return [
            { until: () => ready() && s().remoteControl, then: () => {
                check(s().sessionId === "@CHAT@" && s().remoteControlUrl === "@URL@", "after the restart, Remote Control is on again");
                check(transcript().indexOf("Back after the restart.") >= 0
                      && transcript().indexOf("Back after the restart.") < transcript().indexOf("Remote Control is on"),
                      "after the restart notice, which goes first");
                root.mark = Date.now();
            } },
            { until: () => Date.now() - mark > 1500, then: () => {
                check(count("Remote Control is on") === 1, "turned on once");
                check(said("## Agent\\n\\nBack after the restart.\\n\\n> info: Remote Control is on") && !said("Remote Control is active"),
                      "its notice is a row of its own, not run into the reply before it");
                check(said("## You (remote message)\\n\\nHi from the app") && !said("## You (remote message)\\n\\nremote Hi"),
                      "a reopened chat still marks the remote message, and only it");
                win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/remote-message.png"); root.shotDone = true; });
            } },
            { until: () => shotDone, then: () => say("restored") },
            { until: () => go("phone-loaded"), then: () => {
                say("done");
                Qt.quit();
            } },
        ];
    }

    // Claude's adapter from 0.119 starts Remote Control with a chat when Claude
    // Code asks for it, and says so in a notice.
    function startedByAgent() {
        return [
            { until: () => ready() && s().remoteControl, then: () => {
                check(s().remoteControlUrl === "https://claude.ai/code/session_mock",
                      "Remote Control the agent started with a new chat turns the switch on, with its link: " + s().remoteControlUrl);
                check(!tab().remoteWanted, "without counting as the user's choice");
                say("done");
                Qt.quit();
            } },
        ];
    }

    function cantTurnOn() {
        return [
            { until: () => ready() && said("Could not start Remote Control"), then: () => { root.mark = Date.now(); } },
            { until: () => Date.now() - mark > 2000, then: () => {
                check(!s().remoteControl && !s().remoteControlChanging && count("Could not start Remote Control") === 1,
                      "when it can't be turned on, it is tried once");
                check(tab().remoteWanted, "and still wanted, for next time");
                say("done");
                Qt.quit();
            } },
        ];
    }
}
"""

check = pt.check


def run_stage(work, stage, args, env, config="preview.conf"):
    harness = os.path.join(work, f"harness{stage}.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@STAGE@", str(stage)).replace("@ROOT@", ROOT).replace("@WORK@", work)
                .replace("@CHAT@", CHAT).replace("@URL@", URL).replace("@FROM_APP@", FROM_APP))
    log = os.path.join(work, f"stage{stage}.log")
    out = open(log, "w")
    app = subprocess.Popen(["timeout", "120", pt.PREVIEW, "--config", os.path.join(work, config), "--verbose",
                            "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness] + args,
                           env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    return app, log


def results(log):
    with open(log, errors="replace") as f:
        text = f.read()
    for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors", errors[:5])
    check("STEP done" in text, "the run finished")
    return text


def in_order(events, wanted):
    """Whether `wanted` comes in `events` in that order (others in between)."""
    i = 0
    for event in events:
        if i < len(wanted) and event == wanted[i]:
            i += 1
    return i == len(wanted)


def user_event(update):
    """A user_message_chunk as "user <text>" or "picture …", with " [remote]"
    when it carries the remote flag (protocol 6)."""
    content = update["content"]
    if content.get("type") == "image":
        event = "picture " + ("from the app" if content["data"] == APP_PICTURE else "of the prompt")
    else:
        event = "user " + content.get("text", "")
    return event + (" [remote]" if update.get("_meta", {}).get("plasmallm", {}).get("remote") is True else "")


def phone_part(log):
    """Stage 1's phone: in the chat all along, it notes what it hears."""
    pt.wait_for_log(log, "STEP ready")
    phone = pt.Phone(pt.OWN_PHONE, "phone")
    meta = phone.initialize(companion=True)["_meta"]["plasmallm"]
    phone.request("session/load", {"sessionId": CHAT, "cwd": meta["cwd"]})
    phone.inbox.clear()
    open(os.path.join(os.path.dirname(log), "go-phone-joined"), "w").close()
    heard = []
    end = time.time() + 90
    while time.time() < end:
        try:
            heard.append(phone._read_message(0.5))
        except (TimeoutError, OSError):
            pass
        with open(log, errors="replace") as f:
            if "STEP done" in f.read():
                break
    phone.close()
    events, answer_ids = [], []
    for m in heard:
        p = m.get("params", {})
        if m.get("method") == "_plasmallm/turn":
            events.append(f"turn {p['state']} {p.get('by') or p.get('stopReason')}")
        elif m.get("method") == "session/update" and p["update"].get("sessionUpdate") == "user_message_chunk":
            events.append(user_event(p["update"]))
        elif m.get("method") == "session/update" and p["update"].get("sessionUpdate") == "agent_message_chunk":
            text = p["update"]["content"].get("text", "")
            if "Remote Control is" in text or "Answer for the Claude app" in text:
                events.append("agent " + text.split(".")[0])
            if "Remote Control is" in text:
                answer_ids.append(p["update"].get("messageId", ""))
    users = [e for e in events if e.startswith("user ")]
    check(in_order(events, ["turn started app", "agent Remote Control is active", "turn ended end_turn"]),
          "the phone sees the switch's turn, by the app", events[:6])
    check(answer_ids and all(i.startswith("plasmallm-remote-control-") for i in answer_ids)
          and len(set(answer_ids)) == len(answer_ids),
          "with the answer under an id of its own each time (protocol 7)", answer_ids)
    check(users.count("user /remote-control") == 1 and "user /remote-control off" not in users,
          "but not the switch's command; only the typed one", users)
    check(in_order(events, ["user remote Hi from the app", "turn ended end_turn", "turn started user", "user Hi from the app [remote]",
                            "agent Answer for the Claude app: Hi from the app", "turn ended end_turn"]),
          "a message from the Claude app is a turn for the phone too, by a person", events)
    check(in_order(events, ["user remote-own", "turn ended end_turn", "turn started app", "agent Answer for the Claude app: on my own",
                            "turn ended end_turn"]),
          "and one Claude starts on its own, by the app")
    check(in_order(events, ["user remote-slow Keep going", "turn ended end_turn", "turn started user", "turn ended cancelled"]),
          "Stop ends it for the phone")
    check(in_order(events, ["user remote-now", f"user {FROM_APP} [remote]", "turn ended end_turn"]),
          "a message from the app during a turn reaches the phone too")
    check(events.count("user remote-now") == 1 and events.count("picture of the prompt") == 1,
          "but not the agent's echo of the prompt, its picture included", events[-12:])
    check(in_order(events, ["user remote-now", "picture of the prompt", f"user {FROM_APP} [remote]", "picture from the app [remote]", "turn ended end_turn"]),
          "while a picture sent from the app meanwhile is passed on")
    states = [m["params"]["busy"] for m in heard if m.get("method") == "_plasmallm/state"]
    check(True in states and states[-1] is False, "busy while they run, then not", states)


def png_dot():
    """A 1×1 PNG."""
    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
            + part(b"IDAT", zlib.compress(b"\x00\xff\x80\x00\xff")) + part(b"IEND", b""))


def history_part(log):
    """Stage 2's phone: a reopened chat's history marks the remote messages."""
    pt.wait_for_log(log, "STEP restored")
    phone = pt.Phone(pt.OWN_PHONE, "phone")
    meta = phone.initialize(companion=True)["_meta"]["plasmallm"]
    phone.request("session/load", {"sessionId": CHAT, "cwd": meta["cwd"]})
    users = [user_event(u["update"]) for u in phone.updates("user_message_chunk")]
    phone.close()
    open(os.path.join(os.path.dirname(log), "go-phone-loaded"), "w").close()
    check("user Hi from the app [remote]" in users and "user Keep going [remote]" in users
          and "user remote Hi from the app" in users and not any(u.startswith("user Plasma LLM restarted") and u.endswith("[remote]") for u in users),
          "a phone opening the chat gets the remote flag in its history, only on those messages", users)


def saved_tabs(config):
    with open(config) as f:
        saved = re.search(r"^tabs=(.*)$", f.read(), re.M).group(1)
    return json.loads(json.loads(saved))


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-remote-")
    alpha = os.path.join(work, "alpha")
    sessions = os.path.join(work, "claude", "sessions")
    for folder in (alpha, sessions):
        os.makedirs(folder)
    with open(os.path.join(work, "dot.png"), "wb") as f:  # a 1×1 picture to attach
        f.write(png_dot())
    with open(os.path.join(work, "store.json"), "w") as f:
        json.dump({"sessions": {
            CHAT: {"cwd": alpha, "title": "Roll some dice", "updatedAt": "2026-11-25T16:00:00.000Z", "updates": [
                {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "Roll some dice"}}]}}}, f)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": alpha, "chatId": CHAT, "title": "Roll some dice"}])
    with open(config, "w") as f:
        f.write(f"[%General]\nphoneAccess=true\nphonePort={pt.PORT}\nautoStart=true\nresumeLastChat=true\n"
                "notifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(tabs)}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), MOCK_REMOTE_CONTROL="1", PLASMALLM_REMOTE_TURN_QUIET_MS="1500",
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    try:
        print("Switching it, and turns from the Claude app")
        app, log = run_stage(work, 1, [], env)
        try:
            phone_part(log)
            app.wait(90)
        finally:
            if app.poll() is None:
                app.kill()
        results(log)
        saved = saved_tabs(config)
        check(saved[0].get("remote") is True and saved[0]["chatId"] == CHAT, "the tab is saved with Remote Control on", saved)

        print("After a restart")
        app, log = run_stage(work, 2, ["--resume", CHAT, "--cwd", alpha, "--after-restart"], env)
        try:
            history_part(log)
            app.wait(90)
        finally:
            if app.poll() is None:
                app.kill()
        results(log)

        print("When it can't be turned on")
        app, log = run_stage(work, 3, [], dict(env, MOCK_REMOTE_FAIL="1"))
        app.wait(90)
        results(log)
        check(saved_tabs(config)[0].get("remote") is True, "still saved as wanted")

        print("Started by the agent with a new chat")
        with open(os.path.join(work, "auto.conf"), "w") as f:
            f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n")
        app, log = run_stage(work, 4, ["--cwd", alpha], dict(env, MOCK_REMOTE_AUTO="1"), "auto.conf")
        app.wait(90)
        results(log)
    except (AssertionError, TimeoutError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. The options: {work}/remote.png")


if __name__ == "__main__":
    main()
