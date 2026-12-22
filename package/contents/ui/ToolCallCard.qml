import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// A tool call reported by the agent: what it is doing, its status, the files
// it touches, and its output (diffs, terminal output, text).
Rectangle {
    id: card

    property AgentSession session
    property string kind
    property string status
    property string title
    property var locations: []
    property var content: []
    property string rawInput
    property string rawOutput
    property int added: 0
    property int removed: 0
    // ms since epoch; 0 when unknown (replayed history)
    property real startedAt: 0
    property real finishedAt: 0

    signal openFileRequested(string path, int line)
    // A long card's details, shown in the side panel's Viewer instead.
    signal openTextRequested(string title, string text, string language)

    // Long calls show how long they took (live while running), so a test
    // suite reads differently from a quick search.
    property real now: Date.now()
    readonly property bool running: status === "in_progress" || status === "pending"
    // Claude's adapter leaves some tools "pending" while they run; the clock
    // icon then only means "waiting" when an approval request is open.
    readonly property bool spinning: status === "in_progress"
                                     || (status === "pending" && !!session && session.busy && session.pendingPermissionCount === 0)
    readonly property real elapsed: startedAt <= 0 ? 0 : (finishedAt > 0 ? finishedAt : (running ? now : startedAt)) - startedAt
    Timer {
        interval: 1000
        repeat: true
        running: card.running && card.startedAt > 0 && card.visible
        onTriggered: card.now = Date.now()
    }

    readonly property bool hasDiff: content.some(c => c.type === "diff")
    readonly property bool hasImage: content.some(c => c.type === "image")
    // What the card shows as its title (see MessageDelegate.toolTitle).
    property string displayTitle: Utils.toolTitle(title)
    readonly property bool hasDetails: content.length > 0 || rawInput.length > 0 || rawOutput.length > 0
    // How long the details are: their lines, and the lines they take on
    // screen (a long line wraps into several).
    readonly property var size: {
        let lines = 0, screenLines = 0, cut = false;
        const add = text => {
            if (text) {
                for (const line of text.split("\n")) {
                    if (line.startsWith("```")) {
                        continue; // the fences around a command's output aren't shown
                    }
                    lines += 1;
                    screenLines += Math.max(1, Math.ceil(line.length / 100));
                }
            }
        };
        for (const c of content) {
            if (c.type === "diff") {
                // DiffView shows 40 lines at first.
                const diffLines = c.lines || [];
                lines += diffLines.length;
                for (let k = 0; k < diffLines.length; ++k) {
                    const length = (diffLines[k].t || "").length;
                    cut = cut || length > Utils.diffLineLimit;
                    if (k < 40) {
                        screenLines += Math.max(1, Math.ceil(Math.min(length, Utils.diffLineLimit) / 100));
                    }
                }
            } else if (c.type === "text") {
                add(c.text);
            } else if (c.type === "terminal") {
                add(c.output);
            }
        }
        if (content.length === 0) {
            add(rawInput);
            add(rawOutput);
        }
        return { lines: lines, screenLines: screenLines, cut: cut };
    }
    // A diff with lines too long to show whole is read in the Viewer.
    readonly property bool long: size.screenLines > 20 || size.cut
    // Long details open in the Viewer, not in the chat (pictures stay here).
    readonly property bool opensAside: long && !hasImage
    // Short edits, commands and failures open by default, and pictures; long
    // details and reads and searches stay closed until clicked.
    readonly property bool openByDefault: hasImage || ((hasDiff || kind === "execute" || status === "failed") && !long)
    // Opened or closed by hand, kept by the chat (toolCallId → open), as rows
    // are remade when scrolled back to.
    property var openState: null
    property string toolCallId
    // The details as one text for the Viewer, and the language to color it as.
    function detailsText() {
        const parts = [];
        let language = "";
        for (const c of content) {
            if (c.type === "text") {
                const fenced = /^```(\S*)\n([\s\S]*?)\n?```\s*$/.exec(c.text || "");
                parts.push(fenced ? fenced[2] : (c.text || ""));
                language = language || (fenced ? fenced[1] : "");
            } else if (c.type === "terminal") {
                parts.push(c.output || "");
            } else if (c.type === "diff") {
                parts.push(Utils.diffText(c.path, c.lines, c.truncated, n => i18np("%1 unchanged line", "%1 unchanged lines", n),
                                          i18n("(The diff is too long to show in full.)")));
                language = language || "diff";
            }
        }
        if (content.length === 0) {
            for (const raw of [rawInput, rawOutput]) {
                if (raw) {
                    parts.push(raw);
                }
            }
            language = "json";
        }
        return { text: parts.join("\n\n"), language: language };
    }
    property bool expanded: openState && toolCallId && openState[toolCallId] !== undefined ? openState[toolCallId] : openByDefault
    function toggle() {
        if (opensAside) {
            const details = detailsText();
            openTextRequested(displayTitle.replace(/`/g, ""), details.text, details.language);
            return;
        }
        expanded = !expanded;
        if (openState && toolCallId) {
            openState[toolCallId] = expanded;
        }
    }

    readonly property color base: Kirigami.Theme.textColor

    radius: Kirigami.Units.cornerRadius
    color: Qt.rgba(base.r, base.g, base.b, 0.03)
    border.width: 1
    border.color: status === "failed" ? Kirigami.Theme.negativeTextColor : Qt.rgba(base.r, base.g, base.b, 0.15)
    implicitHeight: column.implicitHeight + Kirigami.Units.smallSpacing * 2

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: Utils.toolIcon(card.kind, card.title)
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                Layout.leftMargin: Kirigami.Units.smallSpacing
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: Utils.oneLine(card.displayTitle)
                elide: Text.ElideMiddle
                maximumLineCount: 1
                font: card.kind === "execute" ? Kirigami.Theme.fixedWidthFont : Kirigami.Theme.defaultFont
            }
            QQC2.Label {
                visible: card.added > 0 || card.removed > 0
                text: "<font color=\"" + Kirigami.Theme.positiveTextColor + "\">+" + card.added + "</font> "
                      + "<font color=\"" + Kirigami.Theme.negativeTextColor + "\">−" + card.removed + "</font>"
                textFormat: Text.StyledText
                font: Kirigami.Theme.smallFont
            }
            QQC2.Label {
                // What a closed card holds.
                visible: !card.expanded && card.hasDetails && !card.hasDiff && card.size.lines > 0
                text: i18np("%1 line", "%1 lines", card.size.lines)
                font: Kirigami.Theme.smallFont
                opacity: 0.7
            }
            QQC2.Label {
                visible: card.elapsed >= 2000
                text: Utils.formatDuration(card.elapsed)
                font: Kirigami.Theme.smallFont
                opacity: 0.7
            }
            QQC2.BusyIndicator {
                visible: card.spinning
                running: visible
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }
            Kirigami.Icon {
                visible: !card.spinning
                source: card.status === "completed" ? "emblem-ok-symbolic"
                      : card.status === "failed" ? "dialog-error"
                      : "chronometer"
                color: card.status === "completed" ? Kirigami.Theme.positiveTextColor
                     : card.status === "failed" ? Kirigami.Theme.negativeTextColor
                     : Kirigami.Theme.disabledTextColor
                isMask: card.status !== "failed"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }
            Kirigami.Icon {
                visible: card.hasDetails
                source: card.opensAside ? "view-right-new" : card.expanded ? "arrow-down" : "arrow-right"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                Layout.rightMargin: Kirigami.Units.smallSpacing
            }

            TapHandler {
                enabled: card.hasDetails
                onTapped: card.toggle()
            }
            HoverHandler {
                cursorShape: card.hasDetails ? Qt.PointingHandCursor : Qt.ArrowCursor
            }
            CopyMenu {
                whole: card.displayTitle.replace(/`/g, "")
                wholeLabel: card.kind === "execute" ? i18n("Copy Command") : i18n("Copy Title")
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: 0
            visible: card.locations.length > 0 && !card.hasDiff

            Repeater {
                model: card.locations
                delegate: QQC2.ToolButton {
                    required property var modelData
                    text: FileUtils.displayPath(modelData.path, card.session ? card.session.workingDirectory : "")
                          + (modelData.line > 0 ? ":" + modelData.line : "")
                    icon.name: FileUtils.iconName(modelData.path)
                    font: Kirigami.Theme.smallFont
                    onClicked: card.openFileRequested(modelData.path, modelData.line || 0)
                }
            }
        }

        // Closed, the details aren't made at all (they stay in the chat's
        // model): a long output costs nothing and doesn't make the row tall.
        Loader {
            Layout.fillWidth: true
            active: card.expanded && card.hasDetails
            visible: active

            sourceComponent: ColumnLayout {
                spacing: Kirigami.Units.smallSpacing

                Repeater {
                    model: card.content
                    delegate: ToolContentView {
                        required property var modelData
                        Layout.fillWidth: true
                        entry: modelData
                        session: card.session
                        onOpenFileRequested: (path, line) => card.openFileRequested(path, line)
                        onOpenTextRequested: (title, text, language) => card.openTextRequested(title, text, language)
                    }
                }

                CodeBlock {
                    Layout.fillWidth: true
                    visible: card.content.length === 0 && card.rawInput.length > 0
                    code: card.rawInput
                    language: "json"
                    showHeader: false
                }
                CodeBlock {
                    Layout.fillWidth: true
                    visible: card.content.length === 0 && card.rawOutput.length > 0
                    code: card.rawOutput
                    language: card.rawOutput.startsWith("{") || card.rawOutput.startsWith("[") ? "json" : ""
                    showHeader: false
                }
            }
        }
    }
}
