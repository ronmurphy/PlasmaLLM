// Renders chat prose the way MarkdownView does (Utils.splitMarkdown, then
// Qt's MarkdownText) and checks the text that ends up on screen.
// Also that a multi-line title (a command's card) fits its one-line label.
//
//     QT_QPA_PLATFORM=offscreen /usr/lib/qt6/bin/qml tests/markdown_test.qml
//
// Prints "ok"/"FAIL" per case and exits with 1 when one fails.
import QtQuick
import "../package/contents/ui/utils.js" as Utils

Item {
    id: root

    // [markdown, what the rendered text must contain, what it must not contain]
    readonly property var cases: [
        ['named "Pasted image <date time>". Files in Dolphin become attachments.',
         ['named "Pasted image <date time>". Files in Dolphin become attachments.'], []],
        ["- one <x>\n- two\n- three",
         ["one <x>", "two", "three"], []],
        ["The change is in `src/a.cpp`, `src/b.h` and `ui/C.qml`. It isn't <committed> yet.",
         ["The change is in src/a.cpp, src/b.h and ui/C.qml. It isn't <committed> yet."], []],
        ["Keep `a<b>c` and ``x `<y>` z`` as code.",
         ["Keep a<b>c and x `<y>` z as code."], []],
        ["Press <kbd>Ctrl</kbd>+V, line<br>break, H<sub>2</sub>O.",
         ["Press Ctrl+V, line", "break, H2O."], ["<kbd>", "<br>", "<sub>"]],
        ["See <https://example.org/a?b=1> and if a < b then 2 > 1.",
         ["See https://example.org/a?b=1 and if a < b then 2 > 1."], []],
        ["Already escaped \\<tag> stays one.",
         ["Already escaped <tag> stays one."], ["\\"]],
        ["<!-- hidden? --> shown",
         ["<!-- hidden? --> shown"], []],
        ["<div>block</div>\n\nafter",
         ["<div>block</div>", "after"], []],
        ["Make it <b>bold</b>, then <b>never closed, then </i> stray. The end.",
         ["Make it bold, then <b>never closed, then </i> stray. The end."], []],
        ["one<br/>two<BR />three",
         ["one", "two", "three"], ["<br"]],
    ]

    // The Journal tab's entries (one Text each, Utils.escapeOutsideCode):
    // raw HTML escaped in prose, fenced code as it is.
    readonly property var wholeCases: [
        ["Named <date time>.\n\n```cpp\nif (a <b> c) {}\n```\n\nafter <x>",
         ["Named <date time>.", "if (a <b> c) {}", "after <x>"], ["\\", "```"]],
        ["~~~\n<open>\n~~~\nthen <b>bold</b> and <i>open",
         ["<open>", "then bold and <i>open"], ["\\", "<b>"]],
    ]

    TextEdit {
        id: view
        textFormat: TextEdit.MarkdownText
    }
    Text {
        id: title
        width: 200
        elide: Text.ElideMiddle
        maximumLineCount: 1
    }

    Component.onCompleted: {
        let failed = 0;
        for (const [markdown, wanted, unwanted] of cases) {
            const segments = Utils.splitMarkdown(markdown);
            view.text = segments.map(s => s.text).join("\n\n");
            const shown = view.getText(0, view.length).replace(new RegExp("[\\u2028\\u2029]", "g"), "\n");
            const missing = wanted.filter(w => shown.indexOf(w) < 0);
            const extra = unwanted.filter(u => shown.indexOf(u) >= 0);
            if (missing.length || extra.length) {
                failed++;
                console.log("FAIL", JSON.stringify(markdown), "\n  shown:", JSON.stringify(shown),
                            missing.length ? "\n  missing: " + JSON.stringify(missing) : "",
                            extra.length ? "\n  shouldn't show: " + JSON.stringify(extra) : "");
            } else {
                console.log("ok  ", JSON.stringify(markdown));
            }
        }
        for (const [markdown, wanted, unwanted] of wholeCases) {
            view.text = Utils.escapeOutsideCode(markdown);
            const shown = view.getText(0, view.length).replace(new RegExp("[\\u2028\\u2029]", "g"), "\n");
            const missing = wanted.filter(w => shown.indexOf(w) < 0);
            const extra = unwanted.filter(u => shown.indexOf(u) >= 0);
            if (missing.length || extra.length) {
                failed++;
                console.log("FAIL", JSON.stringify(markdown), "\n  shown:", JSON.stringify(shown));
            } else {
                console.log("ok  ", JSON.stringify(markdown));
            }
        }
        // A card's title with a line break (a multi-line command) is shortened
        // to its label's width, not drawn past it.
        title.text = Utils.oneLine("cd ~/src/tabLauncher; adb -s emulator-5554 shell input keyevent KEYCODE_BACK;\nsleep 1; adb shell screencap");
        if (title.paintedWidth > title.width || title.lineCount !== 1) {
            failed++;
            console.log("FAIL a multi-line title runs past its label:", title.paintedWidth, ">", title.width);
        } else {
            console.log("ok   a multi-line title fits its label");
        }
        // MCP tools' card titles, in both of Claude's adapters' forms.
        const titles = [["mcp__plasmallm__read_log", "read log · plasmallm"], ["plasmallm: read_log", "read log · plasmallm"],
                        ["ls -la", "ls -la"], ["git commit -m \"fix: tabs\"", "git commit -m \"fix: tabs\""]];
        for (const [raw, shown] of titles) {
            if (Utils.toolTitle(raw) !== shown) {
                failed++;
                console.log("FAIL tool title", JSON.stringify(raw), "shown as", JSON.stringify(Utils.toolTitle(raw)));
            } else {
                console.log("ok   tool title", JSON.stringify(raw));
            }
        }
        const total = cases.length + wholeCases.length + 1 + titles.length;
        console.log(failed ? failed + " of " + total + " failed" : "All " + total + " passed");
        Qt.exit(failed ? 1 : 0);
    }
}
