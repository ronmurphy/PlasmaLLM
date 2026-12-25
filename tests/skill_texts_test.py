"""Headless test of the line about skill texts after a compaction (src/skilltexts.cpp,
AgentSession::tellSkillTexts): Claude Code attaches the texts of the skills a chat loaded
again after every compaction, and only a new chat drops them.

The window runs with the mock agent, which writes each compaction in the chat's transcript as
Claude Code does (MOCK_COMPACT_SKILLS). The line shows when they come to 10k tokens or more,
once, and again when they grow as much; its link starts a new chat, but not while the agent works.

    python3 tests/skill_texts_test.py

skill-texts.png is saved in the run's folder.
"""
import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402
from phone_test import check  # noqa: E402

ROOT = pt.ROOT
BIG = [["review", 4000], ["doctor", 28000], ["claude-api", 12000]]  # 11k of the 15k tokens the mock compacts to
SKILLS = [[["review", 4000]], BIG, BIG, BIG + [["charts", 44000]], []]

HARNESS = """
import QtQuick
import QtTest
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property int step: 0
    property bool ran: false
    property bool waiting: false
    property bool started: false
    property string chat: ""
    property int ticks: 0

    TestCase { id: mouse; when: false }

    function check(ok, what, detail) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what + (ok ? "" : ": " + detail)); }
    function session() { return win.tabList[0].session; }
    function all(item, match, out) {
        if (!item || item.visible === false) return out;
        if (match(item)) out.push(item);
        for (let k = 0; k < item.children.length; ++k) all(item.children[k], match, out);
        return out;
    }
    function lines() { return all(win.tabList[0], c => c.getText !== undefined && c.linkAt !== undefined && c.getText(0, c.length).indexOf("the texts of skills") >= 0, []).map(c => c.getText(0, c.length)); }
    function links() { return all(win.tabList[0], c => c.objectName === "newChatLink", []); }
    function send(text) { session().sendPrompt(text, []); }
    function shot(name) { waiting = true; win.contentItem.grabToImage(r => { r.saveToFile("@WORK@/" + name); root.waiting = false; }); }

    // Each: what's done, how long to wait after the agent is ready again (or not: `now`), what to look at.
    property var steps: [
        { run: () => send("/compact"), later: () => { check(lines().length === 0, "1k tokens of skill texts: nothing said", lines()); } },
        { run: () => send("/compact"), later: () => {
            const l = lines();
            check(l.length === 1 && l[0].startsWith("About 11k of these 15k tokens are the texts of skills used earlier (doctor, claude-api, review)."),
                  "11k: a line, the biggest skill first", l);
            check(l.length === 1 && l[0].endsWith("Claude brings them back at every compaction. A new chat starts without them and gets the journal."),
                  "it says why, and what helps", l);
            check(links().length === 1 && links()[0].text === "Start a new chat" && links()[0].enabled, "with a link", links().length);
            shot("skill-texts.png"); } },
        { run: () => send("/compact"), later: () => { check(lines().length === 1, "the same ones again: not said again", lines()); } },
        { run: () => send("/compact"), later: () => { const l = lines(); check(l.length === 2 && l[1].startsWith("About 22k tokens of this chat are the texts") && l[1].indexOf("(charts, doctor, claude-api, review)") > 0, "11k more: said again", l); } },
        { run: () => { root.chat = session().sessionId; send("busy 3"); }, now: true, later: () => {
            const l = links();
            check(session().busy && l.length === 2 && !l[1].enabled, "while the agent works, the link is off", [session().busy, l.length]);
            mouse.mouseClick(l[1]);
            check(session().busy && session().sessionId === root.chat, "and a click on it stops nothing", session().sessionId); } },
        { run: () => {}, later: () => { check(links()[1].enabled, "on again when it's done", ""); mouse.mouseClick(links()[1]); } },
        { run: () => {}, later: () => {
            check(session().sessionId !== "" && session().sessionId !== root.chat, "a click starts a new chat", session().sessionId);
            check(lines().length === 0 && links().length === 0, "without the line", lines()); } },
        { run: () => send("/compact"), later: () => { check(lines().length === 0, "a compaction with no skill texts: nothing said", lines()); } }
    ]
    Component.onCompleted: {
        const component = Qt.createComponent("file:@ROOT@/preview/Preview.qml");
        if (component.status !== Component.Ready) {
            console.log("LOAD " + component.errorString());
            Qt.quit();
            return;
        }
        win = component.createObject(null);
    }
    Timer {
        interval: 200
        running: true
        repeat: true
        onTriggered: {
            if (!root.started) {
                root.started = win.tabList.length > 0 && session().status === AgentSession.Ready && !session().replaying;
                return;
            }
            if (root.waiting) return;
            if (root.step >= root.steps.length) { console.log("STEP done"); Qt.quit(); return; }
            const s = root.steps[root.step];
            if (!root.ran) { root.ran = true; root.ticks = 0; s.run(); return; }
            // The transcript is read 2 s after the compaction.
            if (!s.now && session().status !== AgentSession.Ready) { root.ticks = 0; return; }
            if (++root.ticks < (s.now ? 3 : 15)) return;
            root.ran = false;
            root.step++;
            s.later();
        }
    }
    Timer { interval: 55000; running: true; onTriggered: { console.log("TIMEOUT at step " + root.step); Qt.quit(); } }
}
"""


def main():
    if not os.path.exists(pt.PREVIEW):
        sys.exit(f"Build first: {pt.PREVIEW} is missing")
    work = tempfile.mkdtemp(prefix="plasmallm-skills-")
    project = os.path.join(work, "project")
    os.makedirs(project)
    config = os.path.join(work, "preview.conf")
    tabs = json.dumps([{"folder": project, "chatId": "", "title": ""}])
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nresumeLastChat=false\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"sidePanelVisible=false\n\n[Window]\ncurrentTab=0\nwidth=760\nheight=800\ntabs={json.dumps(tabs)}\n")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work))
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               MOCK_COMPACT="claude", MOCK_COMPACT_SKILLS=json.dumps(SKILLS),
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    log = os.path.join(work, "window.log")
    with open(log, "w") as out:
        subprocess.run(["timeout", "70", pt.PREVIEW, "--config", config, "--verbose",
                        "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}", "--qml", harness],
                       env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT)
    with open(log, errors="replace") as f:
        text = f.read()
    try:
        for status, what in re.findall(r"CHECK (ok|FAIL) (.*)", text):
            check(status == "ok", what)
        errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|TIMEOUT|LOAD |qml:.*[Ee]rror|\.qml:\d+", line)]
        check(not errors, "no QML errors", errors[:5])
        check("STEP done" in text, "the run finished")
    except AssertionError as e:
        print(f"FAILED after {pt.passed} checks: {e}\nThe run's folder: {work}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed. Picture: {work}/skill-texts.png")


if __name__ == "__main__":
    main()
