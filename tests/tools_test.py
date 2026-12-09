#!/usr/bin/env python3
"""Tests, headless, the safeguards on the app's own tools (TASKLIST item 43).

    python3 tests/tools_test.py

Every tool of the "plasmallm" server sits in
one group ("read", "seen" or "asks", agenttoolrules.cpp) with a readOnlyHint
that agrees, and what the agent reads (the server's instructions, the tools'
descriptions, the chat's instructions and the welcome tour) names only tools
it can call. AgentSession::toolProblems() says what's wrong; this runs the
window with the mock agent and checks it in each setup the tool list depends
on: screenshots of the desktop or none, restart_app on or off, the terminal,
notes, phone access, and (a second run) the test window's ui_* tools and
the language-server tools (go_to_definition, find_references). A
third run has the agent ask before each of the app's tools, as Claude's
adapter does in Manual mode: the app answers itself for the "read" and
"seen" tools, and asks the user about the rest.
"""

import datetime
import json
import os
import re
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
    property int turnsDone: 0
    property var seenActivities: []
    property string lastPermKey: ""
    property var permKeys: []

    AllowRules { id: allowRules }

    function findAll(item, match, out) {
        if (!item) return out;
        if (match(item)) out.push(item);
        const kids = item.children || [];
        for (let i = 0; i < kids.length; ++i) findAll(kids[i], match, out);
        return out;
    }

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function problems(what) { const p = s(0).toolProblems(); check(p.length === 0, what + ": " + (p.length ? p.join("; ") : "no problems")); }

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
        return @STEPS@;
    }
    function setups() {
        return [
            { until: () => ready(0), then: () => {
                check(s(0).toolGroup("note_send") === "asks" && s(0).toolGroup("code_map") === "read"
                      && s(0).toolGroup("wake_me") === "seen" && s(0).toolGroup("no_such_tool") === "",
                      "tools have groups, an unknown one none");
                problems("the window as it starts (@SETUP@)");
                s(0).screenshotAccess = "desktop";
                problems("screenshots of the desktop allowed");
                s(0).screenshotAccess = "off";
                problems("screenshots off");
                s(0).canRestartApp = !s(0).canRestartApp;
                problems("restart_app and app_status " + (s(0).canRestartApp ? "on" : "off"));
                s(0).terminalAvailable = !s(0).terminalAvailable;
                problems("the terminal tools " + (s(0).terminalAvailable ? "on" : "off"));
                s(0).noteBoard = null;
                problems("no notes (a chat without tabs)");
                s(0).phoneHost = null;
                problems("no phone access");
                Qt.quit();
            } },
        ];
    }
    // Claude asks before each of the app's tools (MOCK_ASK_APP_TOOLS, as in
    // Manual mode): the app answers for "read" and "seen" tools itself.
    function asking() {
        const tool = call => s(0).appToolOf(call);
        return [
            { until: () => ready(0), then: () => {
                check(tool({_meta: {claudeCode: {toolName: "mcp__plasmallm__code_map", mcpServer: {name: "plasmallm"}}}}) === "code_map"
                      && tool({name: "mcp_plasmallm_todo_add"}) === "todo_add" && tool({title: "mcp__plasmallm__wake_me"}) === "wake_me",
                      "the app's tools are known by Claude's, Antigravity's and a plain title's name");
                check(tool({_meta: {claudeCode: {toolName: "Bash"}}, title: "mcp__plasmallm__code_map"}) === ""
                      && tool({title: "echo mcp__plasmallm__code_map && rm -r ."}) === ""
                      && tool({_meta: {claudeCode: {toolName: "mcp__plasmallm__code_map", mcpServer: {name: "other"}}}}) === ""
                      && tool({_meta: {claudeCode: {toolName: "mcp__tablet__tap"}}}) === "",
                      "but not a command naming one, another server's tool or the tablet's");
                s(0).sendPrompt('tool code_map {"name": "main"}\ntool todo_add {"text": "Tried the tools"}\n'
                                + 'tool go_to_definition {"path": "main.rs", "line": 1, "name": "main"}\n'
                                + 'tool note_send {"to": "all", "text": "Hello"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                const log = s(0).log;
                check(log.indexOf("Allowed without asking (the app's own tool, changes nothing): mcp__plasmallm__code_map") >= 0,
                      "code_map ran without asking");
                check(log.indexOf("Allowed without asking (the app's own tool, seen in the app): mcp__plasmallm__todo_add") >= 0,
                      "todo_add ran without asking");
                check(log.indexOf("Allowed without asking (the app's own tool, changes nothing): mcp__plasmallm__go_to_definition") >= 0,
                      "go_to_definition ran without asking");
                check(log.indexOf("note_send") >= 0 && log.indexOf("Allowed without asking (the app's own tool, changes nothing): mcp__plasmallm__note_send") < 0
                      && log.indexOf("seen in the app): mcp__plasmallm__note_send") < 0, "note_send asks the user");
                s(0).respondPermission("1", "reject");
            } },
            { until: () => ready(0) && s(0).status === AgentSession.Ready && s(0).chat.transcript().indexOf("wasn't allowed") >= 0, then: () => {
                check(s(0).chat.transcript().indexOf("Tried the tools") >= 0, "the to-do item was added");
                Qt.quit();
            } },
        ];
    }
    // Antigravity-shaped tool calls (top-level `name`, no `_meta.claudeCode`,
    // `mcp_<server>_<tool>`, `rawInput.CommandLine`, `update_steps`).
    function antigravity() {
        function hasActivity(act, detail) {
            return root.seenActivities.some(a => a[0] === act && (detail === undefined || a[1] === detail));
        }
        return [
            { until: () => ready(0), then: () => {
                check(s(0).appToolOf({_meta: {claudeCode: {toolName: "mcp__plasmallm__read_log"}}}) === "read_log"
                      && s(0).appToolOf({name: "mcp_plasmallm_read_log"}) === "read_log"
                      && s(0).appToolOf({title: "Run mcp_plasmallm_read_log"}) === "read_log",
                      "appToolOf reads Claude, Antigravity and title shapes");
                s(0).turnFinished.connect(() => root.turnsDone++);
                s(0).permissionRequested.connect((key, title) => { root.lastPermKey = key; root.permKeys.push(key); });
                s(0).activityChanged.connect(() => root.seenActivities.push([s(0).activity, s(0).activityDetail]));
                s(0).diagnosticLog = true;
                console.log("DIAGPATH " + s(0).diagnosticLogPath);
                s(0).sendPrompt("ag-activity", []);
            } },
            { until: () => root.turnsDone === 1, then: () => {
                check(hasActivity("tablet", "tap · tablet"), "Antigravity tablet tool shows tablet activity");
                check(hasActivity("note", ""), "Antigravity note_send shows note activity without leaking details");
                check(hasActivity("art", "pixel person · plasmallm"), "Antigravity pixel_person shows art activity");
                check(hasActivity("subagent"), "Antigravity invoke_subagent shows subagent activity");
                s(0).sendPrompt('progress {"title": "Build", "steps": ["One", "Two"], "done": 1}', []);
            } },
            { until: () => root.turnsDone === 2, then: () => {
                const entries = s(0).planEntries;
                check(s(0).planTitle === "Build" && entries.length === 2
                      && entries[0].status === "completed" && entries[1].status === "in_progress",
                      "Antigravity progress MCP tool fills the plan");
                s(0).sendPrompt('progress {"steps": [{"title": "Build", "status": "done"}, {"title": "Test", "status": "in_progress"}, {"title": "Skip", "status": "skipped"}, {"title": "Fail", "status": "failed"}]}', []);
            } },
            { until: () => root.turnsDone === 3, then: () => {
                const entries = s(0).planEntries;
                check(entries.length === 4 && entries[0].content === "Build" && entries[0].status === "completed"
                      && entries[1].content === "Test" && entries[1].status === "in_progress"
                      && entries[2].content === "Skip" && entries[2].status === "completed"
                      && entries[3].content === "Fail" && entries[3].status === "pending",
                      "Antigravity update_steps fills the plan");
                s(0).sendPrompt("tokens 4000 2000 1 0.10", []);
            } },
            { until: () => root.turnsDone === 4, then: () => {
                s(0).sendPrompt("bash git status && grep -n foo bar", []);
            } },
            { until: () => root.turnsDone === 5, then: () => {
                s(0).sendPrompt('tool context_check {}\ntool read_log {"source": "protocol", "lines": 50}', []);
            } },
            { until: () => root.turnsDone === 6, then: () => {
                const transcript = s(0).chat.transcript();
                check(transcript.indexOf("screenshot (plasmallm)") >= 0 && transcript.indexOf("read_file") >= 0
                      && transcript.indexOf("run_command") >= 0,
                      "context_check shows Antigravity tool names and readable MCP labels");
                // read_log's answer is shown in the tool output; it must filter out its own mcp_plasmallm_read_log traffic.
                const m = transcript.match(/matching log lines[^\n]*[\s\S]*$/);
                check(m !== null && m[0].indexOf("mcp_plasmallm_read_log") < 0,
                      "read_log filters out Antigravity's own mcp_plasmallm_read_log lines");
                // Auto mode via configOptions: without allow_always, auto allows
                // note_send (including title-only "Run mcp_...") while still asking
                // for spoofed prefixes, other "asks" tools (terminal_send,
                // terminal_preference, extra_paths, restart_app), other servers,
                // and agents with allow_always.
                s(0).setConfigOption("mode", "auto");
            } },
            { until: () => s(0).configOptions.some(o => o.id === "mode" && o.currentValue === "auto"), then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}', []);
            } },
            { until: () => root.turnsDone === 7, then: () => {
                check(s(0).pendingPermissionCount === 0 && s(0).chat.transcript().indexOf("Permission: allow.") >= 0,
                      "auto mode auto-allows plasmallm note_send when agent has no allow_always");
                s(0).sendPrompt("ask-mcp-title Run mcp_plasmallm_note_send", []);
            } },
            { until: () => root.turnsDone === 8, then: () => {
                check(s(0).pendingPermissionCount === 0,
                      "auto mode auto-allows title-only Run mcp_plasmallm_note_send");
                s(0).sendPrompt("ask-mcp mcp_plasmallm_evil_do_anything {}", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode refuses a spoofed mcp_plasmallm_* tool not in the real list");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 9, then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_terminal_send {"terminal": "own", "text": "ls\\n"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode still asks for terminal_send even into agent's own terminal");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 10, then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_terminal_preference {"choice": "own"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode still asks for terminal_preference");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 11, then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_extra_paths {"add": "/tmp"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode still asks for extra_paths");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 12, then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_restart_app {}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode still asks for restart_app");
                // Unknown synthetic plasmallm-allow-* option must be ignored, leaving the permission pending.
                s(0).respondPermission(root.lastPermKey, "plasmallm-allow-bogus");
                check(s(0).pendingPermissionCount === 1, "unknown plasmallm-allow-* option is ignored and not sent to agent");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 13, then: () => {
                s(0).sendPrompt('ask-mcp mcp_other_server_run {}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode never auto-allows another MCP server's tool");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 14, then: () => {
                s(0).sendPrompt('ask-mcp-always mcp_plasmallm_note_send {"to": "all", "text": "hi"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "auto mode leaves agents that offer allow_always unchanged");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 15, then: () => {
                // Switch away from auto with a lone current_mode_update (no config_option_update):
                // configOptions mode must stay in sync so auto-allow stops immediately.
                s(0).setMode("default");
            } },
            { until: () => s(0).configOptions.some(o => o.id === "mode" && o.currentValue === "default"), then: () => {
                s(0).sendPrompt('ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "lone current_mode_update away from auto stops auto-allowing");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 16, then: () => {
                root.permKeys = [];
                s(0).sendPrompt("ask-mcp-pair mcp_other_server_run", []);
            } },
            { until: () => s(0).pendingPermissionCount === 2, then: () => {
                const menuBtns = root.findAll(win.contentItem, c => c.objectName === "alwaysAllowMenuButton" && c.visible, []);
                const separateProj = root.findAll(win.contentItem, c => typeof c.text === "string" && c.text.indexOf("in this project") >= 0 && c.visible, []);
                check(menuBtns.length >= 1 && menuBtns[0].text === "Always allow mcp_other_server_run ▾" && separateProj.length === 0,
                      "PermissionCard folds chat and project allow into one Always allow ▾ menu button");
                // Answering the first waiting request with in-project resolves both side-by-side requests.
                s(0).respondPermission(root.permKeys[0], "plasmallm-allow-in-project");
            } },
            { until: () => root.turnsDone === 17, then: () => {
                const rules = allowRules.rulesForProject(s(0).projectDir, s(0).agentId);
                check(s(0).pendingPermissionCount === 0 && s(0).chat.transcript().indexOf("Permissions: allow, allow.") >= 0
                      && rules.length === 1 && rules[0].label === "mcp_other_server_run",
                      "allow-in-project saves the rule and resolves waiting requests for the same tool");
                allowRules.removeProject(s(0).projectDir, s(0).agentId, rules[0].key);
                check(allowRules.rulesForProject(s(0).projectDir, s(0).agentId).length === 0,
                      "removing a project rule clears it from AllowRules");
                s(0).sendPrompt("ask-mcp mcp_other_server_run {}", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "after removing the project rule, the tool asks again");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 18, then: () => {
                // Command rules read rawInput.CommandLine, not a truncated title, and cover its start.
                s(0).sendPrompt("ask-cmd Run git...|git status --short", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                const menuBtns = root.findAll(win.contentItem, c => c.objectName === "alwaysAllowMenuButton" && c.visible, []);
                check(menuBtns.length === 1 && menuBtns[0].text === "Always allow git status … ▾",
                      "a command's Always allow names how it starts", menuBtns.map(b => b.text));
                s(0).respondPermission(root.lastPermKey, "plasmallm-allow-in-project");
            } },
            { until: () => root.turnsDone === 19, then: () => {
                const rules = allowRules.rulesForProject(s(0).projectDir, s(0).agentId);
                check(rules.some(r => r.label === "git status …"), "the project rule is saved by its start",
                      JSON.stringify(rules));
                s(0).sendPrompt("ask-cmd Run git...|git status --porcelain", []);
            } },
            { until: () => root.turnsDone === 20, then: () => {
                check(s(0).pendingPermissionCount === 0, "another command with the same start is allowed without asking");
                s(0).sendPrompt("ask-cmd Run git...|git log --oneline", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "a command with another start, behind the same truncated title, still asks");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 21, then: () => {
                s(0).sendPrompt("ask-cmd Run git...|git status && git log -1", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                const menuBtns = root.findAll(win.contentItem, c => c.objectName === "alwaysAllowMenuButton" && c.visible, []);
                check(menuBtns.length === 1 && menuBtns[0].text === "Always allow git status …, git log … ▾",
                      "a chained command asks for every part's start", menuBtns.map(b => b.text));
                s(0).respondPermission(root.lastPermKey, "plasmallm-allow-in-chat");
            } },
            { until: () => root.turnsDone === 22, then: () => {
                const rules = allowRules.rulesForChat(s(0).sessionId);
                check(rules.some(r => r.label === "git log …") && rules.some(r => r.label === "git status …"),
                      "each part's start is saved as its own rule", JSON.stringify(rules));
                s(0).sendPrompt("ask-cmd Run git...|git log -3 | git status", []);
            } },
            { until: () => root.turnsDone === 23, then: () => {
                check(s(0).pendingPermissionCount === 0, "parts allowed in the chat and in the project together are allowed");
                s(0).sendPrompt("ask-cmd Run git...|git status && rm -rf build", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                const menuBtns = root.findAll(win.contentItem, c => c.objectName === "alwaysAllowMenuButton" && c.visible, []);
                check(menuBtns.length === 1 && menuBtns[0].text === "Always allow this command ▾",
                      "a command with rm is offered only as written, and asks", menuBtns.map(b => b.text));
                s(0).respondPermission(root.lastPermKey, "plasmallm-allow-in-chat");
            } },
            { until: () => root.turnsDone === 24, then: () => {
                s(0).sendPrompt("ask-cmd Run git...|git status && rm -rf build", []);
            } },
            { until: () => root.turnsDone === 25, then: () => {
                check(s(0).pendingPermissionCount === 0, "the same command as written is then allowed without asking");
                s(0).sendPrompt("ask-cmd Run git...|git status && rm -rf other", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "but not another rm");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 26, then: () => {
                s(0).sendPrompt("ask-cmd Run python3...|python3 -c 'print(1)'", []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                const menuBtns = root.findAll(win.contentItem, c => c.objectName === "alwaysAllowMenuButton" && c.visible, []);
                const always = root.findAll(win.contentItem, c => typeof c.text === "string" && c.text.indexOf("Always allow") === 0 && c.visible, []);
                check(menuBtns.length === 0 && always.length === 0, "a script written into the command gets no Always allow",
                      always.map(b => b.text));
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 27, then: () => {
                s(0).sendPrompt("refuse-next-mode", []); // the mock refuses the next mode change
            } },
            { until: () => root.turnsDone === 28, then: () => {
                s(0).setConfigOption("mode", "auto");
            } },
            { until: () => s(0).chat.transcript().indexOf("Could not change the setting") >= 0, then: () => {
                check(s(0).configOptions.some(o => o.id === "mode" && o.currentValue === "default"),
                      "a switch to auto the agent refused is undone in the options");
                s(0).sendPrompt('ask-mcp mcp_plasmallm_note_send {"to": "all", "text": "hi"}', []);
            } },
            { until: () => s(0).pendingPermissionCount === 1, then: () => {
                check(true, "and the app doesn't believe in that auto: note_send still asks");
                s(0).respondPermission(root.lastPermKey, "deny");
            } },
            { until: () => root.turnsDone === 29, then: () => {
                Qt.quit();
            } },
        ];
    }
}
"""


def run(setup, extra_env, steps="setups()", least=8, agent_args=""):
    work = tempfile.mkdtemp(prefix="plasmallm-tools-")
    folder = os.path.join(work, "alpha")
    os.makedirs(folder)
    with open(os.path.join(folder, "TASKLIST.md"), "w") as f:
        f.write("# To do\n\n- [ ] **1. Something**: to do.\n")
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1", **extra_env)
    print(f"{setup}: working in {work}")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@SETUP@", setup).replace("@STEPS@", steps))
    log = os.path.join(work, "window.log")
    cmd = f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}"
    if agent_args:
        cmd += " " + agent_args
    with open(log, "w") as out:
        code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                               "--command", cmd, "--qml", harness],
                              env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
    with open(log, errors="replace") as f:
        text = f.read()
    found = re.findall(r"CHECK (ok|FAIL) (.*)", text)
    check(len(found) >= least, f"{setup}: the harness ran its checks", len(found))
    for status, what in found:
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, f"{setup}: no QML errors or timeouts", errors[:5])
    check(code == 0, f"{setup}: the window ended normally", code)
    return work, text


def check_antigravity_logs(work, text):
    day = os.path.join(work, "data", "plasmallm", "tokens", datetime.date.today().isoformat() + ".jsonl")
    check(os.path.exists(day), "Antigravity token log written", day)
    lines = [json.loads(line) for line in open(day)]
    token_turn = next((line for line in lines if "read_file" in line.get("tools", {})), None)
    check(token_turn is not None
          and "run_command" in token_turn["tools"]
          and "mcp_plasmallm_screenshot" in token_turn["tools"],
          "token log records Antigravity tool names instead of bare kinds", lines)
    m = re.search(r"DIAGPATH (\S+)", text)
    check(m is not None, "diagnostic log path reported")
    summary_path = re.sub(r"\.jsonl$", ".md", m.group(1))
    summary = open(summary_path).read() if os.path.exists(summary_path) else ""
    check("read_file" in summary and "run_command" in summary and "mcp_plasmallm_screenshot" in summary,
          "diagnostic log summary names Antigravity tools", summary)
    check("git 11" in summary and "grep 1" in summary and "make 1" in summary and "rm 3" in summary,
          "diagnostic log summary counts programs from rawInput.CommandLine", summary)


# src/lsp's stand-in language server as rust-analyzer, and the others not
# installed, so go_to_definition and find_references are offered whatever
# this computer has. Without these, the real servers aren't switched on yet,
# and the tools aren't offered.
LSP = {"PLASMALLM_LSP_RUST_ANALYZER": f'"{sys.executable}" "{os.path.join(ROOT, "src", "lsp", "tests", "fake_lsp.py")}"',
       "PLASMALLM_LSP_CLANGD": "", "PLASMALLM_LSP_QMLLS": "", "PLASMALLM_LSP_GODOT_PORT": ""}


def main():
    try:
        run("the usual tools", {})
        run("with the test window's ui_* tools and a language server", {"PLASMALLM_UI_TOOLS": "1", **LSP})
        run("Claude asking before each tool", {"MOCK_ASK_APP_TOOLS": "1", **LSP}, "asking()", 7)
        work, text = run("Antigravity tool names", {"MOCK_ASK_APP_TOOLS": "1"}, "antigravity()", 28,
                         agent_args="--no-http-mcp --no-system-prompt --antigravity-tools")
        check_antigravity_logs(work, text)
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
