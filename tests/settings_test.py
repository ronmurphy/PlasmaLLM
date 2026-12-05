#!/usr/bin/env python3
"""Tests, headless, Settings in areas (TASKLIST item 40).

    python3 tests/settings_test.py

Settings has five pages (Agents, Chat, Tools, Pixel people, Phone and
tablet), one file each in package/contents/ui (Config*.qml), listed in
Preview.qml's settingsWindow, with a list on the left and a search.

First, from the files, the three places a setting goes in agree: each key a
page has (cfg_…) is on one page only, the window's keys are exactly the
pages' keys, each is in main.xml (the list of settings and their defaults),
and the window stores and uses it; and the window lists every page.
Then the window, with the mock agent: Settings opens with all its pages
loaded and showing the saved values; Apply saves changes made on two
pages; a language server's switch, unticked and applied, reaches the
tab's session; the search finds a page by a check box's words, by a form label and
by its name, and says when nothing matches. Screenshots are saved in the
run's folder.
"""

import glob
import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phone_test as pt  # noqa: E402

ROOT = pt.ROOT
UI = os.path.join(ROOT, "package", "contents", "ui")
check = pt.check

# main.xml entries the app keeps itself, which no Settings page shows.
NOT_ON_A_PAGE = {"recentDirectories", "sidePanelVisible", "sidePanelWidth", "sidePanelTab", "showHiddenFiles"}


def read(path):
    with open(path) as f:
        return f.read()


def static_checks():
    pages = {}
    for path in sorted(glob.glob(os.path.join(UI, "Config*.qml"))):
        keys = re.findall(r"^\s*property\s+(?:alias|\w+)\s+cfg_(\w+)", read(path), re.M)
        if keys:
            pages[os.path.basename(path)] = keys
    owners = {}
    for page, keys in pages.items():
        for key in keys:
            owners.setdefault(key, []).append(page)
    twice = {k: v for k, v in owners.items() if len(v) > 1}
    check(not twice, "each setting is on one page only", twice)

    preview = read(os.path.join(ROOT, "preview", "Preview.qml"))
    window_keys = re.search(r"readonly property var keys: \[(.*?)\]", preview, re.S)
    window_keys = set(re.findall(r'"(\w+)"', window_keys.group(1)))
    check(window_keys == set(owners), "the window's keys are the pages' keys",
          {"not on a page": window_keys - set(owners), "not in the window": set(owners) - window_keys})

    xml = set(re.findall(r'<entry name="(\w+)"', read(os.path.join(ROOT, "package", "contents", "config", "main.xml"))))
    check(set(owners) <= xml, "every page's setting is in main.xml", set(owners) - xml)
    check(xml - set(owners) == NOT_ON_A_PAGE, "and main.xml has no setting missing from the pages", xml - set(owners) - NOT_ON_A_PAGE)

    stored = set(re.findall(r"^\s*property\s+\w+\s+(\w+)\s*:", preview.split("Settings {", 1)[1].split("\n    }", 1)[0], re.M))
    check(set(owners) <= stored, "the window's Settings store every setting", set(owners) - stored)
    # Read as config.x in the QML (the window's own ones in preview/: Preview.qml
    # and each tab's ProjectTab.qml).
    used_in = "".join(read(p) for p in glob.glob(os.path.join(UI, "*.qml")) + glob.glob(os.path.join(ROOT, "preview", "*.qml"))
                      if not os.path.basename(p).startswith("Config"))
    unused = [k for k in owners if not re.search(r"\bconfig\." + k + r"\b", used_in)]
    check(not unused, "every setting is used (config.…)", unused)

    window_pages = re.findall(r'\{ name: i18n\("([^"]+)"\), icon: "([^"]+)", source: "([^"]+)" \}', preview)
    check(len(window_pages) == 5 and sorted(p[2] for p in window_pages) == sorted(pages),
          "the window lists all the Config*.qml pages", {"window": window_pages, "pages": sorted(pages)})
    return sorted(owners)


HARNESS = r"""
import QtQuick
import io.github.plasmallm.backend

Item {
    id: root
    property var win: null
    property var steps: []
    property int stepIndex: 0
    property var d: null

    function check(ok, what) { console.log("CHECK " + (ok ? "ok" : "FAIL") + " " + what); }
    function s(i) { return win.tabList[i].session; }
    function ready(i) { return win.tabList.length > i && s(i).status === AgentSession.Ready && s(i).sessionId.length > 0 && !s(i).replaying; }
    function loaded() { for (let i = 0; i < 5; ++i) if (!d.pageItem(i)) return false; return true; }
    function shot(name) { d.contentItem.grabToImage(r => r.saveToFile("@WORK@/" + name + ".png")); }
    function shown() { return d.matching.map((m, i) => m ? d.pages[i].name : null).filter(n => n).join(", "); }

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
        const keys = @KEYS@;
        return [
            { until: () => ready(0), then: () => {
                root.d = win.settingsDialog;
                d.show();
            } },
            { until: () => loaded(), then: () => {
                check(d.pages.map(p => p.name).join(", ") === "Agents, Chat, Tools, Pixel people, Phone and tablet", "five pages: " + d.pages.map(p => p.name).join(", "));
                const wrong = [];
                for (const key of keys) {
                    if (key === "workingDirectory") continue;
                    const page = [0, 1, 2, 3, 4].map(i => d.pageItem(i)).find(p => ("cfg_" + key) in p);
                    if (!page || page["cfg_" + key] !== win.settings[key]) wrong.push(key);
                }
                check(wrong.length === 0, "every page shows the saved values" + (wrong.length ? ": not " + wrong.join(", ") : ""));
                check(d.pageItem(0).cfg_workingDirectory === s(0).workingDirectory, "and Agents the tab's folder");
                const build = find(d.contentItem, o => o.objectName === "buildNumber");
                check(build && /^Plasma LLM \d+\.\d+\.\d+\nbuild (b\d+\+? [0-9a-f]{7,}|dev)$/.test(build.text),
                      "under the pages, the build number: " + (build && build.text));
                shot("agents");
            } },
            { then: () => {
                root.thinking = win.settings.showThinking;
                d.pageItem(1).cfg_showThinking = !root.thinking;
                d.pageItem(4).cfg_phonePort = 9123;
                d.apply();
                check(win.settings.showThinking === !root.thinking && win.settings.phonePort === 9123, "Apply saves changes on Chat and Phone and tablet");
                d.currentPage = 4;
            } },
            { then: () => shot("devices") },
            { then: () => {
                // A language server's switch: unticked, it's listed as off,
                // and Apply passes that to the tab's session.
                const rust = find(d.pageItem(2), o => o.text === "Rust (rust-analyzer)" && "checked" in o);
                check(rust && rust.checked, "Tools has a ticked switch for Rust's language server");
                if (!rust) return;
                rust.toggle();
                rust.toggled();
                check(d.pageItem(2).cfg_lspServersOff === "rust-analyzer", "unticking it lists it as off: " + d.pageItem(2).cfg_lspServersOff);
                d.apply();
                check(win.settings.lspServersOff === "rust-analyzer" && s(0).lspServersOff === "rust-analyzer",
                      "Apply saves it, and the tab's session hears of it: " + s(0).lspServersOff);
                rust.toggle();
                rust.toggled();
                d.apply();
                check(win.settings.lspServersOff === "" && s(0).lspServersOff === "", "ticked again, none is off");
            } },
            { then: () => {
                d.pageItem(1).cfg_showThinking = root.thinking;
                d.apply();
                settingsSearch("tailscale");
                check(shown() === "Phone and tablet" && d.currentPage === 4, "searching “tailscale” finds Phone and tablet: " + shown());
                settingsSearch("clothes");
                check(shown() === "Pixel people" && d.currentPage === 3, "“clothes” (a check box) finds Pixel people and opens it: " + shown());
                settingsSearch("Notify me");
                check(shown() === "Chat" && d.currentPage === 1, "“Notify me” (a form label) finds Chat: " + shown());
                settingsSearch("rust-analyzer");
                check(shown() === "Tools", "“rust-analyzer” (a language server's switch) finds Tools: " + shown());
                settingsSearch("tools");
                check(d.matching[2], "“tools” finds the Tools page by its name: " + shown());
            } },
            { then: () => shot("search") },
            { then: () => {
                settingsSearch("zzqqxx");
                check(shown() === "", "nothing matches “zzqqxx”");
            } },
            { then: () => shot("no-match") },
            { then: () => {
                settingsSearch("");
                check(shown().split(", ").length === 5, "an empty search shows every page again");
                d.close();
            } },
            { until: () => !d.visible, then: () => {
                check(d.matching.every(m => m), "closing clears the search");
                Qt.quit();
            } },
        ];
    }
    property bool thinking: false
    // As the user types it: through the search field, which the window owns.
    function settingsSearch(text) {
        const field = find(d.contentItem, o => o.placeholderText === "Search…");
        if (field) field.text = text;
        else check(false, "the search field is there");
    }
    function find(item, test) {
        if (!item) return null;
        if (test(item)) return item;
        const c = item.children;
        for (let i = 0; c && i < c.length; ++i) { const f = find(c[i], test); if (f) return f; }
        return null;
    }
}
"""


def live_checks(keys):
    work = tempfile.mkdtemp(prefix="plasmallm-settings-")
    folder = os.path.join(work, "alpha")
    os.makedirs(folder)
    config = os.path.join(work, "preview.conf")
    with open(config, "w") as f:
        f.write("[%General]\nautoStart=true\nnotifyOnPermission=false\nnotifyOnFinish=false\n"
                f"\n[Window]\ncurrentTab=0\ntabs={json.dumps(json.dumps([{'folder': folder}]))}\n")
    env = dict(os.environ, HOME=work, XDG_DATA_HOME=os.path.join(work, "data"), XDG_CONFIG_HOME=os.path.join(work, "config"),
               XDG_CACHE_HOME=os.path.join(work, "cache"), MOCK_ACP_STORE=os.path.join(work, "store.json"),
               CLAUDE_CONFIG_DIR=os.path.join(work, "claude"), TMPDIR=work,
               PLASMALLM_TMUX_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tmux.py')}",
               PLASMALLM_TAILSCALE_COMMAND=f"{sys.executable} {os.path.join(ROOT, 'tests', 'fake_tailscale.py')}",
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1")
    print(f"Working in {work}")
    harness = os.path.join(work, "harness.qml")
    with open(harness, "w") as f:
        f.write(HARNESS.replace("@ROOT@", ROOT).replace("@WORK@", work).replace("@KEYS@", json.dumps(keys)))
    log = os.path.join(work, "window.log")
    with open(log, "w") as out:
        code = subprocess.run(["timeout", "90", pt.PREVIEW, "--config", config, "--verbose",
                               "--command", f"{sys.executable} {os.path.join(ROOT, 'tests', 'mock_agent.py')}",
                               "--qml", harness],
                              env=env, stdout=out, stderr=subprocess.STDOUT, cwd=ROOT).returncode
    text = read(log)
    found = re.findall(r"CHECK (ok|FAIL) (.*)", text)
    check(len(found) >= 11, "the harness ran its checks", len(found))
    for status, what in found:
        check(status == "ok", what)
    errors = [line for line in text.splitlines() if re.search(r"TypeError|ReferenceError|LOAD |TIMEOUT|qml:.*[Ee]rror|\.qml:\d+", line)]
    check(not errors, "no QML errors or timeouts", errors[:5])
    check(code == 0, "the window ended normally", code)
    for name in ["agents", "devices", "search", "no-match"]:
        check(os.path.getsize(os.path.join(work, name + ".png")) > 5000, f"screenshot {name}.png")
    saved = read(config)
    check("phonePort=9123" in saved, "the port is in the settings file")


def main():
    try:
        keys = static_checks()
        live_checks(keys)
    except (AssertionError, subprocess.TimeoutExpired) as e:
        print(f"FAILED after {pt.passed} checks: {e}")
        sys.exit(1)
    print(f"All {pt.passed} checks passed.")


if __name__ == "__main__":
    main()
