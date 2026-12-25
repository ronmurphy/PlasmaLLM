import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// One chat row. The required properties are the ChatModel roles.
Item {
    id: msg

    required property int index
    required property string kind
    required property string text
    required property var images
    required property var attachments
    required property string toolCallId
    required property string toolKind
    required property string toolStatus
    required property string title
    required property var locations
    required property var content
    required property string rawInput
    required property string rawOutput
    required property string requestKey
    required property var options
    required property bool resolved
    required property string outcome
    required property string outcomeKind
    required property string severity
    required property int added
    required property int removed
    required property var timestamp
    required property real startedAt
    required property real finishedAt
    // A user message typed elsewhere (the Claude app over Remote Control).
    required property bool remote
    // A user message sent while the agent worked, into its turn.
    required property bool steered

    property AgentSession session
    property bool showThinking: true
    // Notes between the window's agents are theirs: the chat leaves them out
    // unless the user turned on showing them.
    property bool showNotes: false
    // A note from another agent (AgentSession::deliverNotes): a message from
    // the app starting "[Note from X] " or "[Notes from X, Y] ".
    readonly property var note: kind === "user" ? /^\[Notes? from ([^\]\n]+)\] /.exec(text) : null
    // The user's message to every tab (/all) or to the tabs it named (/msg),
    // as AgentSession::tabsText words it for the agents.
    readonly property var toTabs: kind === "user" ? /^\[To (?:all tabs|tabs: ([^\]\n]+))\] /.exec(text) : null
    // A message Plasma LLM sent the agent by itself: "[From Plasma LLM] …"
    // (the scheduled restart's warnings, the usage warning, blast radius,
    // the code map's answer), and the wake_me and restart_app messages,
    // which start with the app's name instead (AgentSession::deliverWake,
    // ProjectTab's restart message). Shown with the app's badge (AppBadge),
    // never as the user's. By the text, so a reopened chat shows them so too.
    readonly property bool fromApp: kind === "user" && (text.startsWith("[From Plasma LLM] ")
        || text.startsWith("Plasma LLM woke you, as you asked with wake_me") || text.startsWith("Plasma LLM restarted, as you asked with restart_app"))
    // Its words, without the "[From Plasma LLM] " start.
    readonly property string appText: !fromApp ? "" : text.startsWith("[From Plasma LLM] ") ? text.slice("[From Plasma LLM] ".length) : text
    // The app's own violet, for its badge and the border of what it sent
    // (purple, #9b59b6, is the user's message sent while the agent worked).
    readonly property color appColor: "#a580e0"
    // The tour an agent new to the project gets (AgentSession::welcomeText):
    // one line, opened by a click, as it's the app's words, not the user's.
    readonly property bool tour: kind === "user" && text.startsWith("[Welcome to Plasma LLM] ")
    // What blast_radius found, as told to the agent (AgentSession::
    // blastReport): one line, as the card above it lists the same.
    readonly property bool blastTold: fromApp && text.startsWith("[From Plasma LLM] Plasma LLM checks what each of your turns changed (blast_radius)")
    // The warning at 80% of the chat's room or of the Claude plan
    // (AgentSession::usageWarnings, TASKLIST item 45), sent while the agent
    // worked (a message from the app) or with the user's next message (a
    // notice, "Told the agent: …"): folded to one line of short facts, like
    // blastTold, as it's the app's words to the agent. DroidACP keys on the
    // same two starts (docs/companion-protocol.md).
    readonly property string usageBody: fromApp ? appText
        : kind === "notice" && text.startsWith("Told the agent: ") ? text.slice("Told the agent: ".length) : ""
    readonly property bool usageTold: usageBody.startsWith("This chat's context is at about ") || usageBody.startsWith("The Claude plan's ")
    readonly property string usageTitle: {
        if (!usageTold) {
            return "";
        }
        const facts = Utils.usageFacts(usageBody);
        if (!facts) {
            return i18n("told the agent about its usage");
        }
        const parts = [];
        if (facts.chat >= 0) {
            parts.push(i18n("this chat is %1% full", facts.chat));
        }
        for (const span of facts.plan) {
            parts.push(i18n("the plan's %1 is at %2%", span.name, span.percent));
        }
        return i18n("told the agent: %1", parts.join(" · "));
    }
    // The code map's answer to the agent's repeated search (AgentSession::
    // sendSearchAnswer, TASKLIST item 56): one line of short facts, and what
    // came of it as the agent went on (outcome, set by the app: "followed",
    // "searchedAgain" or "notUsed", then "searchAgrees" or "searchMore",
    // "lspAgrees" or "lspDisagrees", joined by commas).
    readonly property bool searchTold: fromApp && text.startsWith("[From Plasma LLM] You searched for ")
    readonly property string searchTitle: {
        if (!searchTold) {
            return "";
        }
        const facts = Utils.searchFacts(text);
        if (!facts) {
            return i18n("Plasma LLM gave the agent the code map's answer");
        }
        const parts = [facts.name];
        if (facts.place) {
            parts.push(facts.place);
        } else if (facts.places > 0) {
            parts.push(i18np("defined once", "defined %1 times", facts.places));
        }
        if (facts.uses > 0) {
            parts.push(i18np("%1 use", "%1 uses", facts.uses) + " " + i18np("in 1 file", "in %1 files", facts.files));
        } else if (facts.named > 0) {
            parts.push(i18np("named in 1 file", "named in %1 files", facts.named));
        } else if (facts.unused) {
            parts.push(i18n("no other uses"));
        }
        return i18n("code_map's answer: %1", parts.join(" · "));
    }
    // The reminder to look at several things at once (AgentSession::
    // lookStepEnded, TASKLIST item 75): folded, as the others.
    readonly property bool looksTold: fromApp && /^Your last \d+ steps each looked at one thing\./.test(appText)
    // How the agent's tests went, told after its call was answered
    // (AgentSession::testsFinished): folded, as their card above says the same.
    readonly property bool testsTold: fromApp && appText.startsWith("The tests you started with run_tests ")
    // The folded line: the title and the tag in one label that wraps, so a
    // narrow chat shows all of it on two lines instead of cutting it off.
    // The tag's spaces don't break, so it moves to the next line whole
    // rather than leaving its "✓" behind.
    readonly property string searchLine: {
        const escape = t => t.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
        const tag = searchOutcome ? " · <font color=\"" + searchOutcome.color + "\">" + escape(searchOutcome.text).replace(/ /g, "&nbsp;") + "</font>" : "";
        return escape(searchTitle) + tag;
    }
    readonly property var searchOutcome: {
        if (!searchTold || !outcome) {
            return null;
        }
        const keys = outcome.split(",");
        const words = [];
        let color = Kirigami.Theme.disabledTextColor;
        if (keys.includes("followed")) {
            words.push(i18n("✓ followed"));
            color = Kirigami.Theme.positiveTextColor;
        } else if (keys.includes("searchedAgain")) {
            words.push(i18n("↻ searched anyway"));
            color = Kirigami.Theme.neutralTextColor;
        } else if (keys.includes("notUsed")) {
            words.push(i18n("not used"));
        }
        if (keys.includes("searchAgrees")) {
            words.push(i18n("search agrees"));
        } else if (keys.includes("searchMore")) {
            words.push(i18n("search found more"));
        }
        if (keys.includes("lspAgrees")) {
            words.push(i18n("language server agrees"));
        } else if (keys.includes("lspDisagrees")) {
            words.push(i18n("✗ language server disagrees"));
            color = Kirigami.Theme.negativeTextColor;
        }
        return words.length > 0 ? {text: words.join(" · "), color: color} : null;
    }
    // Tool cards opened or closed by hand (toolCallId → open), kept by the chat.
    property var cardStates: null

    // A tool call's title as shown on its card and permission request: MCP
    // names ("mcp__<server>__<tool>") made readable, Plasma LLM's own tools
    // described.
    readonly property string toolTitle: {
        if (kind !== "tool" && kind !== "permission") {
            return title;
        }
        let input = {};
        try {
            input = rawInput ? JSON.parse(rawInput) : {};
        } catch (e) {
            input = {};
        }
        switch (Utils.appToolName(title)) {
        case "screenshot":
            return input.target === "desktop" ? i18n("Screenshot of the desktop") : i18n("Screenshot of this window");
        case "read_log":
            return input.contains ? i18n("Read the log (“%1”)", input.contains) : i18n("Read the log");
        case "restart_app":
            return input.rebuild === false ? i18n("Restart Plasma LLM") : i18n("Rebuild and restart Plasma LLM");
        case "note_send":
            return input.to ? i18n("A note to %1", input.to) : i18n("A note to another agent");
        case "notes_read":
            return i18n("Read the notes from other agents");
        case "app_status":
            return i18n("Plasma LLM's status");
        case "devices":
            return i18n("Connected devices");
        case "run_tests":
            return input.stop ? i18n("Stops the tests") : input.last ? i18n("The last test results")
                : input.only && input.only.length > 0 ? i18n("Runs some of the tests: %1", String(input.only)) : i18n("Runs the tests");
        case "test_setup":
            return i18n("Sets up the project's tests");
        case "pixel_person":
            return i18n("Designs its pixel person");
        case "get_dressed":
            return i18n("Chooses today's clothes");
        // The agent's test window (ui_start): a copy of the app it tries changes on.
        case "ui_start":
            return i18n("Starts a test window");
        case "ui_stop":
            return i18n("Closes the test window");
        case "ui_screen":
            return input.content_contains ? i18n("Looks for “%1” in the test window", input.content_contains) : i18n("Reads the test window");
        case "ui_get_item":
            return i18n("Reads an item in the test window");
        case "ui_tap": {
            const what = input.target ? input.target.content_contains || input.target.id || "" : "";
            return what ? i18n("Taps “%1” in the test window", what) : i18n("Taps in the test window");
        }
        case "ui_type":
            return i18n("Types in the test window");
        case "ui_scroll":
            return i18n("Scrolls the test window");
        case "ui_key":
            return input.key ? i18n("Presses %1 in the test window", input.key) : i18n("Presses a key in the test window");
        case "ui_wait_for": {
            const what = input.target ? input.target.content_contains || input.target.role || "" : "";
            return input.gone ? i18n("Waits for “%1” to go in the test window", what) : i18n("Waits for “%1” in the test window", what);
        }
        }
        // The tablet's shared folder; put_file's approval names the laptop
        // file and its size (as the devices' does, PhoneHost::withFileTitle).
        switch (Utils.tabletFileTool(title)) {
        case "list_files":
            return i18n("Lists the tablet's shared folder");
        case "get_file":
            return input.name ? i18n("Copies “%1” from the tablet", input.name) : i18n("Copies a file from the tablet");
        case "put_file": {
            const raw = (input.path || "").replace(/^~(?=\/|$)/, FileUtils.homePath());
            const path = raw ? FileUtils.absolutePath(raw, session ? session.workingDirectory : "") : "";
            if (!path) {
                return i18n("Copies a file to the tablet");
            }
            return FileUtils.exists(path) && !FileUtils.isDir(path)
                ? i18n("Copies %1 (%2) to the tablet", FileUtils.displayPath(path), FileUtils.formatSize(FileUtils.fileSize(path)))
                : i18n("Copies %1 to the tablet (there's no such file)", FileUtils.displayPath(path));
        }
        }
        return Utils.toolTitle(title);
    }

    // Image files the agent names in its reply (e.g. `docs/shot.png`) that
    // exist, shown under the message; at most four.
    readonly property var mentionedImages: {
        if (kind !== "agent" || !session) {
            return [];
        }
        const out = [];
        for (const p of Utils.imagePathsIn(text)) {
            const abs = FileUtils.absolutePath(p, session.workingDirectory);
            const url = FileUtils.fileUrl(abs).toString();
            if (out.indexOf(url) === -1 && images.indexOf(url) === -1 && FileUtils.fileKind(abs) === "image") {
                out.push(url);
                if (out.length === 4) {
                    break;
                }
            }
        }
        return out;
    }

    signal openFileRequested(string path, int line)
    signal openTextRequested(string title, string text, string language)

    function handleLink(link) {
        if (link.startsWith("file:")) {
            msg.openFileRequested(FileUtils.localPath(link), 0);
        } else {
            Qt.openUrlExternally(link);
        }
    }

    // Not loader.item.visible: that is false in a tab in the back (or a closed
    // popup), and rows of no height there made the list create every row.
    implicitHeight: loader.item ? loader.item.implicitHeight : 0
    // A new row's layouts give its text a width only within its first frame,
    // so until then it can measure many times too tall. The chat's ListView
    // places rows by that height; a row then shrinking by more than its cache
    // made it drop and remake the same rows forever (a frozen window). So a
    // new row counts as at most a screenful until that frame is over.
    property bool settled: false
    height: settled ? implicitHeight
                    : Math.min(implicitHeight, ListView.view && ListView.view.height > 0 ? ListView.view.height : Kirigami.Units.gridUnit * 30)
    Timer {
        running: true
        interval: 0
        onTriggered: msg.settled = true
    }

    // A new row eases in (ChatPane decides which are new): it fades in and
    // rises a little. A transform, so the list's layout isn't touched.
    function introduce() {
        intro.start();
    }
    transform: Translate {
        id: lift
    }
    ParallelAnimation {
        id: intro
        NumberAnimation { target: msg; property: "opacity"; from: 0; to: 1; duration: 300; easing.type: Easing.OutCubic }
        NumberAnimation { target: lift; property: "y"; from: Kirigami.Units.gridUnit; to: 0; duration: 300; easing.type: Easing.OutCubic }
    }

    HoverHandler {
        id: hover
    }

    Loader {
        id: loader
        width: parent.width
        sourceComponent: {
            switch (msg.kind) {
            case "user":
                return msg.note ? (msg.showNotes ? noteComponent : null) : msg.tour || msg.blastTold || msg.usageTold || msg.searchTold || msg.looksTold || msg.testsTold ? tourComponent : userComponent;
            case "agent":
                return agentComponent;
            case "thought":
                return msg.showThinking ? thoughtComponent : null;
            case "tool":
                return toolComponent;
            case "permission":
                return permissionComponent;
            case "notice":
                return msg.usageTold ? tourComponent : noticeComponent;
            case "blast":
                return blastComponent;
            case "tests":
                return testsComponent;
            case "switch":
                return switchComponent;
            }
            return null;
        }
    }

    Component {
        id: userComponent

        Rectangle {
            // A message from the Claude app in Claude's orange, so it stands
            // out, and one sent while the agent worked in purple (also on
            // devices: docs/companion-protocol.md); the app's own in violet.
            readonly property color tint: msg.fromApp ? msg.appColor : msg.remote ? "#d97757" : msg.steered ? "#9b59b6" : Kirigami.Theme.highlightColor
            radius: Kirigami.Units.cornerRadius
            color: Qt.rgba(tint.r, tint.g, tint.b, 0.10)
            border.width: 1
            border.color: Qt.rgba(tint.r, tint.g, tint.b, 0.30)
            implicitHeight: userColumn.implicitHeight + Kirigami.Units.largeSpacing * 2

            ColumnLayout {
                id: userColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Kirigami.Units.largeSpacing
                spacing: Kirigami.Units.smallSpacing

                QQC2.Label {
                    visible: !msg.fromApp
                    text: msg.remote ? i18n("You – remote message") : msg.steered ? i18n("You – while it worked") : msg.toTabs ? i18n("You – to %1", msg.toTabs[1] || i18n("all tabs")) : i18n("You")
                    font.weight: Font.DemiBold
                    opacity: 0.7
                }
                RowLayout {
                    visible: msg.fromApp
                    spacing: Kirigami.Units.smallSpacing

                    AppBadge {
                        color: msg.appColor
                    }
                    QQC2.Label {
                        text: i18n("sent automatically")
                        font: Kirigami.Theme.smallFont
                        opacity: 0.7
                    }
                }
                TextEdit {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: msg.toTabs ? msg.text.slice(msg.toTabs[0].length) : msg.fromApp ? msg.appText : msg.text
                    textFormat: TextEdit.PlainText
                    wrapMode: Utils.hasLongWord(text) ? TextEdit.WrapAnywhere : TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    color: Kirigami.Theme.textColor
                    selectionColor: Kirigami.Theme.highlightColor
                    selectedTextColor: Kirigami.Theme.highlightedTextColor
                    font: Kirigami.Theme.defaultFont

                    CopyMenu {
                        whole: parent.text
                        wholeLabel: i18n("Copy Message")
                    }
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    visible: msg.attachments.length > 0
                    Repeater {
                        model: msg.attachments
                        delegate: AttachmentChip {
                            required property var modelData
                            path: modelData.path
                            onClicked: msg.openFileRequested(modelData.path, 0)
                        }
                    }
                }
            }
        }
    }

    Component {
        id: agentComponent

        Item {
            implicitWidth: agentColumn.implicitWidth
            implicitHeight: agentColumn.implicitHeight

            ColumnLayout {
                id: agentColumn
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: Kirigami.Units.smallSpacing

                MarkdownView {
                    Layout.fillWidth: true
                    // Clear of the copy button, which would otherwise cover
                    // the end of a first line that runs to the edge.
                    Layout.rightMargin: copyButton.implicitWidth
                    visible: msg.text.length > 0
                    text: msg.text
                    copyLabel: i18n("Copy Message")
                    onLinkActivated: link => msg.handleLink(link)
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    visible: msg.images.length > 0 || msg.mentionedImages.length > 0
                    Repeater {
                        model: msg.images.concat(msg.mentionedImages)
                        delegate: Image {
                            required property string modelData
                            source: modelData
                            asynchronous: true
                            fillMode: Image.PreserveAspectFit
                            width: Math.min(sourceSize.width, Kirigami.Units.gridUnit * 20, msg.width)
                            height: sourceSize.width > 0 ? width * sourceSize.height / sourceSize.width : 0
                            TapHandler {
                                onTapped: msg.openFileRequested(FileUtils.localPath(parent.source), 0)
                            }
                            HoverHandler {
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                    }
                }
            }

            // Shown in the top-right corner on hover, beside the text (which
            // keeps that room free) rather than above it, so consecutive agent
            // messages stay compact.
            QQC2.ToolButton {
                id: copyButton
                anchors.top: parent.top
                anchors.right: parent.right
                visible: msg.text.length > 0 && (hover.hovered || hovered)
                icon.name: "edit-copy"
                text: i18n("Copy message")
                display: QQC2.AbstractButton.IconOnly
                implicitHeight: Kirigami.Units.gridUnit * 1.5
                implicitWidth: implicitHeight
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
                onClicked: FileUtils.copyToClipboard(msg.text)
            }
        }
    }

    Component {
        id: thoughtComponent

        ColumnLayout {
            id: thought
            property bool expanded: false
            spacing: Kirigami.Units.smallSpacing
            opacity: 0.75

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing

                Kirigami.Icon {
                    source: "help-hint"
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                }
                QQC2.Label {
                    text: i18n("Thinking")
                    font.italic: true
                    font.weight: Font.DemiBold
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    visible: !thought.expanded
                    // One line, so its start is enough (a long thought
                    // would be laid out whole only to be cut).
                    text: msg.text.slice(0, 500).replace(/\s+/g, " ").trim()
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    font.italic: true
                    opacity: 0.8
                }
                Item {
                    Layout.fillWidth: thought.expanded
                }
                Kirigami.Icon {
                    source: thought.expanded ? "arrow-down" : "arrow-right"
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                }

                TapHandler {
                    onTapped: thought.expanded = !thought.expanded
                }
                HoverHandler {
                    cursorShape: Qt.PointingHandCursor
                }
            }

            MarkdownView {
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing
                visible: thought.expanded
                text: msg.text
                onLinkActivated: link => msg.handleLink(link)
            }
        }
    }

    Component {
        id: toolComponent

        ToolCallCard {
            session: msg.session
            kind: msg.toolKind
            status: msg.toolStatus
            title: msg.title
            locations: msg.locations
            content: msg.content
            rawInput: msg.rawInput
            rawOutput: msg.rawOutput
            added: msg.added
            removed: msg.removed
            displayTitle: msg.toolTitle
            startedAt: msg.startedAt
            finishedAt: msg.finishedAt
            toolCallId: msg.toolCallId
            openState: msg.cardStates
            onOpenFileRequested: (path, line) => msg.openFileRequested(path, line)
            onOpenTextRequested: (title, text, language) => msg.openTextRequested(title, text, language)
        }
    }

    Component {
        id: permissionComponent

        PermissionCard {
            session: msg.session
            requestKey: msg.requestKey
            title: msg.toolTitle
            kind: msg.toolKind
            content: msg.content
            rawInput: msg.rawInput
            options: msg.options
            resolved: msg.resolved
            outcome: msg.outcome
            outcomeKind: msg.outcomeKind
            onOpenFileRequested: (path, line) => msg.openFileRequested(path, line)
            onOpenTextRequested: (title, text, language) => msg.openTextRequested(title, text, language)
        }
    }

    Component {
        id: blastComponent

        BlastCard {
            session: msg.session
            text: msg.text
            findings: msg.content
            told: msg.outcome
            onOpenFileRequested: (path, line) => msg.openFileRequested(path, line)
        }
    }

    Component {
        id: testsComponent

        TestsCard {
            session: msg.session
            details: msg.content.length > 0 ? msg.content[0] : ({})
            cardStates: msg.cardStates
            stateKey: "tests:" + msg.requestKey
            onOpenFileRequested: (path, line) => msg.openFileRequested(path, line)
        }
    }

    Component {
        id: switchComponent

        SwitchCard {
            session: msg.session
            requestKey: msg.requestKey
            agent: msg.title
            details: msg.content.length > 0 ? msg.content[0] : ({})
            phase: msg.severity
            outcome: msg.outcome
            resolved: msg.resolved
        }
    }

    // The tour, and blast_radius's message to the agent: one line, opened by a click.
    Component {
        id: tourComponent

        Rectangle {
            id: tourCard
            readonly property color base: Kirigami.Theme.textColor
            // Kept by the chat, like a tool card's, while the row is remade.
            readonly property string stateKey: "tour:" + msg.index
            property bool expanded: msg.cardStates && msg.cardStates[stateKey] !== undefined ? msg.cardStates[stateKey] : false

            radius: Kirigami.Units.cornerRadius
            color: Qt.rgba(base.r, base.g, base.b, 0.03)
            border.width: 1
            // Each of these is the app's words to the agent: its violet.
            border.color: Qt.rgba(msg.appColor.r, msg.appColor.g, msg.appColor.b, 0.45)
            implicitHeight: tourColumn.implicitHeight + Kirigami.Units.smallSpacing * 2

            ColumnLayout {
                id: tourColumn
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Kirigami.Units.smallSpacing
                spacing: Kirigami.Units.smallSpacing

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing

                    AppBadge {
                        color: msg.appColor
                        Layout.leftMargin: Kirigami.Units.smallSpacing
                    }
                    Kirigami.Icon {
                        source: msg.blastTold ? "dialog-warning" : msg.usageTold ? "dialog-information" : msg.searchTold || msg.looksTold ? "edit-find" : msg.testsTold ? "system-run" : "help-contents"
                        Layout.preferredWidth: Kirigami.Units.iconSizes.small
                        Layout.preferredHeight: Kirigami.Units.iconSizes.small
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: msg.blastTold ? i18n("told the agent what blast radius found")
                            : msg.usageTold ? msg.usageTitle
                            : msg.searchTold ? msg.searchLine
                            : msg.looksTold ? i18n("reminded the agent to look at several things at once")
                            : msg.testsTold ? i18n("told the agent how its tests went")
                            : i18n("gave the agent a short tour")
                        textFormat: msg.searchTold ? Text.StyledText : Text.PlainText
                        wrapMode: msg.searchTold ? Text.Wrap : Text.NoWrap
                        elide: msg.searchTold ? Text.ElideNone : Text.ElideRight
                        maximumLineCount: msg.searchTold ? 4 : 1
                    }
                    Kirigami.Icon {
                        source: tourCard.expanded ? "arrow-down" : "arrow-right"
                        Layout.preferredWidth: Kirigami.Units.iconSizes.small
                        Layout.preferredHeight: Kirigami.Units.iconSizes.small
                        Layout.rightMargin: Kirigami.Units.smallSpacing
                    }

                    TapHandler {
                        onTapped: {
                            tourCard.expanded = !tourCard.expanded;
                            if (msg.cardStates) {
                                msg.cardStates[tourCard.stateKey] = tourCard.expanded;
                            }
                        }
                    }
                    HoverHandler {
                        cursorShape: Qt.PointingHandCursor
                    }
                }
                TextEdit {
                    Layout.fillWidth: true
                    Layout.leftMargin: Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing * 2
                    visible: tourCard.expanded
                    text: msg.usageTold ? msg.usageBody : msg.fromApp ? msg.appText : msg.text.slice("[Welcome to Plasma LLM] ".length)
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    color: Kirigami.Theme.textColor
                    selectionColor: Kirigami.Theme.highlightColor
                    selectedTextColor: Kirigami.Theme.highlightedTextColor
                    font: Kirigami.Theme.defaultFont

                    CopyMenu {
                        whole: parent.text
                    }
                }
            }
        }
    }

    Component {
        id: noteComponent

        ColumnLayout {
            spacing: Kirigami.Units.smallSpacing

            RowLayout {
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                Kirigami.Icon {
                    source: "mail-message"
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: msg.note[0].startsWith("[Notes") ? i18n("Notes from %1", msg.note[1]) : i18n("A note from %1", msg.note[1])
                    wrapMode: Text.Wrap
                    opacity: 0.75
                }
            }
            TextEdit {
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing
                // The notes, without the app's words to the agent before them.
                text: msg.text.slice(Math.max(0, msg.text.indexOf("\n\n") + 2))
                textFormat: TextEdit.PlainText
                wrapMode: Utils.hasLongWord(text) ? TextEdit.WrapAnywhere : TextEdit.Wrap
                readOnly: true
                selectByMouse: true
                color: Kirigami.Theme.textColor
                selectionColor: Kirigami.Theme.highlightColor
                selectedTextColor: Kirigami.Theme.highlightedTextColor
                font: Kirigami.Theme.defaultFont

                CopyMenu {
                    whole: parent.text
                }
            }
        }
    }

    Component {
        id: noticeComponent

        RowLayout {
            id: noticeRow
            readonly property color tone: msg.severity === "error" ? Kirigami.Theme.negativeTextColor
                                        : msg.severity === "warning" ? Kirigami.Theme.neutralTextColor
                                        : Kirigami.Theme.textColor
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: msg.severity === "error" ? "dialog-error" : msg.severity === "warning" ? "dialog-warning" : "dialog-information"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                Layout.alignment: Qt.AlignTop
            }
            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true

                TextEdit {
                    id: noticeText
                    // Links clickable (Remote Control's), the rest as plain text.
                    readonly property bool hasLink: /https?:\/\//.test(msg.text)
                    Layout.fillWidth: true
                    text: !hasLink ? msg.text
                          : msg.text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                                    .replace(/(https?:\/\/[^\s<]+)/g, "<a href=\"$1\">$1</a>").replace(/\n/g, "<br>")
                    textFormat: hasLink ? TextEdit.RichText : TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    color: noticeRow.tone
                    opacity: msg.severity === "info" ? 0.75 : 1
                    selectionColor: Kirigami.Theme.highlightColor
                    selectedTextColor: Kirigami.Theme.highlightedTextColor
                    font: Kirigami.Theme.defaultFont
                    onLinkActivated: link => msg.handleLink(link)
                    CopyMenu {
                        whole: msg.text
                    }
                    HoverHandler {
                        cursorShape: noticeText.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.IBeamCursor
                    }
                }
                // Not while the agent works: a new chat would stop it.
                Kirigami.LinkButton {
                    objectName: "newChatLink"
                    visible: msg.outcome === "new-chat"
                    enabled: visible && !!msg.session && !msg.session.busy
                    opacity: enabled ? 1 : 0.5
                    text: i18n("Start a new chat")
                    onClicked: msg.session.newSession()
                }
            }
        }
    }
}
