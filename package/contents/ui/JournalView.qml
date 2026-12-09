import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// The project journal (TASKLIST item 59): where the agents were, in their
// own words (journal_write), newest first, by day, with a search; this
// project's or every project's. A click shows the entry in its day's file
// in the Viewer; the files are the user's to edit, in their own editor.
// Above them, this project's pinned notes (item 64): decisions and rules
// that go to every chat here while ticked.
ColumnLayout {
    id: journal

    required property AgentSession session
    property bool active: false

    signal openRequested(string path, int line)

    property bool allProjects: false
    property var entries: []
    // How many match the search: "Show more" adds pageSize at a time.
    property int found: 0
    property int pageSize: 300
    property int shown: pageSize
    property string folder: ""
    // Something changed while the tab was hidden: read again when shown.
    property bool stale: true
    // This project's pinned notes: {pins, tickedChars, maxTickedChars, maxPinChars, file}.
    property var pinData: ({ pins: [], tickedChars: 0, maxTickedChars: 0, maxPinChars: 0, file: "" })
    property bool pinsFolded: false
    // Why the last change to a note didn't happen ("" when it did).
    property string pinError: ""

    function refresh() {
        if (!session) {
            return;
        }
        if (!active) {
            stale = true;
            return;
        }
        stale = false;
        const result = session.journalEntries(searchField.text, allProjects, shown);
        entries = result.entries;
        found = result.found;
        folder = session.journalFolder();
        pinData = session.journalPins();
    }

    // The user's changes to the notes; what went wrong shows above the list.
    function setTicked(number, ticked) {
        pinError = session.setJournalPinTicked(number, ticked);
        refresh();
    }
    function removePin(number) {
        pinError = session.removeJournalPin(number);
        refresh();
    }

    // The notes the search finds (every word, any case), in the file's order.
    readonly property var shownPins: {
        if (allProjects) {
            return [];
        }
        const words = searchField.text.toLowerCase().split(/\s+/).filter(word => word !== "");
        return pinData.pins.filter(pin => words.every(word => (pin.text + " " + pin.source).toLowerCase().indexOf(word) >= 0));
    }
    readonly property int tickedCount: pinData.pins.filter(pin => pin.ticked).length

    // Another search or list: from its newest page again.
    function restart() {
        shown = pageSize;
        refresh();
    }

    onActiveChanged: {
        if (active) {
            refresh();
        }
    }
    onAllProjectsChanged: restart()
    onSessionChanged: restart()

    Connections {
        target: journal.session
        function onJournalChanged() {
            journal.refresh();
        }
        function onWorkingDirectoryChanged() {
            journal.restart();
        }
    }

    // "Today, 2 December", "Yesterday", "Monday, 30 November", "2 October 2025".
    function dayLabel(day) {
        const date = new Date(day + "T00:00:00");
        if (isNaN(date.getTime())) {
            return day;
        }
        const today = new Date();
        today.setHours(0, 0, 0, 0);
        const days = Math.round((today - date) / 86400000);
        if (days === 0) {
            return i18nc("the journal's entries of today, <date>", "Today, %1", Qt.formatDate(date, "d MMMM"));
        }
        if (days === 1) {
            return i18nc("the journal's entries of yesterday", "Yesterday");
        }
        if (days > 1 && days < 7) {
            return Qt.formatDate(date, "dddd, d MMMM");
        }
        return Qt.formatDate(date, date.getFullYear() === today.getFullYear() ? "d MMMM" : "d MMMM yyyy");
    }

    // "#3 · 9 Dec 10:20 · tab plasmaLLM · Claude": a pinned note's number, when and by whom.
    function pinHeading(pin) {
        const date = new Date(pin.day + "T00:00:00");
        const when = isNaN(date.getTime()) ? "" : Qt.formatDate(date, "d MMM") + " " + pin.time;
        return ["#" + pin.number].concat(when ? [when] : []).concat(pin.source ? [pin.source] : []).join(" · ");
    }

    // An entry's Markdown for its row: its own headings as bold lines (each
    // a paragraph, not run into the next line), so they don't outweigh the
    // day's and the entry's; raw HTML escaped, as in the chat.
    function markdown(text) {
        return Utils.escapeOutsideCode(text, prose => prose.replace(/^ {0,3}#{1,6}[ \t]+(.+?)[ \t#]*$/gm, "**$1**\n"));
    }

    // The pinned notes (a heading row, then each unless folded), then a
    // heading row for each day and its entries.
    readonly property var rows: {
        const out = [];
        if (shownPins.length > 0) {
            out.push({ type: "pins" });
            if (!pinsFolded) {
                for (const pin of shownPins) {
                    out.push(Object.assign({ type: "pin" }, pin));
                }
            }
        }
        let day = "";
        for (const entry of entries) {
            if (entry.day !== day) {
                day = entry.day;
                out.push({ type: "day", label: dayLabel(day) });
            }
            out.push(Object.assign({ type: "entry" }, entry));
        }
        return out;
    }

    // Today's file, else this project's newest one: what "Edit" opens.
    readonly property string todayFile: folder ? folder + "/" + Qt.formatDate(new Date(), "yyyy-MM-dd") + ".md" : ""
    // (entries in the binding: read again with them, as the disk isn't watched here)
    readonly property bool hasToday: todayFile !== "" && entries.length >= 0 && FileUtils.exists(todayFile)
    readonly property string newestFile: {
        const own = entries.find(entry => entry.file.startsWith(folder + "/"));
        return own ? own.file : "";
    }
    readonly property string editFile: hasToday ? todayFile : newestFile

    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        Kirigami.SearchField {
            id: searchField
            Layout.fillWidth: true
            placeholderText: i18n("Search the journal…")
            onTextChanged: searchDelay.restart()
            Keys.onEscapePressed: text = ""
        }
        QQC2.ComboBox {
            id: scope
            // Set, as the To do tab's: from its items it loops.
            implicitWidth: Kirigami.Units.gridUnit * 8
            implicitHeight: searchField.implicitHeight
            model: [i18n("This project"), i18n("All projects")]
            currentIndex: journal.allProjects ? 1 : 0
            onActivated: index => journal.allProjects = index === 1
        }
    }

    Kirigami.InlineMessage {
        objectName: "journalPinError"
        Layout.fillWidth: true
        Layout.leftMargin: Kirigami.Units.smallSpacing
        Layout.rightMargin: Kirigami.Units.smallSpacing
        type: Kirigami.MessageType.Warning
        visible: journal.pinError !== ""
        text: journal.pinError !== "" ? i18n("Not done: %1.", journal.pinError) : ""
        showCloseButton: true
        onVisibleChanged: if (!visible) journal.pinError = ""
    }

    Timer {
        id: searchDelay
        interval: 200
        onTriggered: journal.restart()
    }

    QQC2.ScrollView {
        id: journalScroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
        // Rows are as wide with the scrollbar as without it (as the chat's
        // are), so its coming and going can't change their height, and so
        // whether it's needed: at the edge that looped, every frame, and
        // froze the window (2026-12-03, a tab's journal on showing it).
        readonly property real scrollBarRoom: QQC2.ScrollBar.vertical ? QQC2.ScrollBar.vertical.implicitWidth : 0

        ListView {
            id: list
            objectName: "journalList"
            model: journal.rows
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            spacing: Kirigami.Units.smallSpacing
            bottomMargin: Kirigami.Units.smallSpacing

            // The list holds a page at a time: a long journal stays quick.
            // (No width: one the list's would loop through the scroll view.)
            footer: Item {
                height: more.visible ? more.implicitHeight + Kirigami.Units.largeSpacing * 2 : 0

                QQC2.Button {
                    id: more
                    objectName: "journalMore"
                    readonly property int remaining: journal.found - journal.entries.length
                    x: Math.round((list.width - width) / 2)
                    y: Kirigami.Units.largeSpacing
                    visible: remaining > 0
                    icon.name: "go-down"
                    text: i18np("Show 1 Older Entry", "Show %1 Older Entries", Math.min(remaining, journal.pageSize))
                    onClicked: {
                        journal.shown += journal.pageSize;
                        journal.refresh();
                    }
                    QQC2.ToolTip.text: i18np("1 older entry in all", "%1 older entries in all", remaining)
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                }
            }

            delegate: Loader {
                id: rowLoader
                required property var modelData
                width: journalScroll.width - journalScroll.scrollBarRoom
                sourceComponent: modelData.type === "day" ? dayComponent : modelData.type === "pins" ? pinsComponent : entryComponent

                Component {
                    id: dayComponent
                    QQC2.Label {
                        text: rowLoader.modelData.label
                        color: Kirigami.Theme.highlightColor
                        font.weight: Font.DemiBold
                        leftPadding: Kirigami.Units.largeSpacing
                        topPadding: Kirigami.Units.smallSpacing
                    }
                }

                // "Pinned", what's sent, and a button to fold the notes away.
                Component {
                    id: pinsComponent
                    RowLayout {
                        objectName: "journalPinsHeading"
                        spacing: Kirigami.Units.smallSpacing

                        QQC2.ToolButton {
                            objectName: "journalPinsFold"
                            Layout.leftMargin: Kirigami.Units.smallSpacing
                            icon.name: journal.pinsFolded ? "go-next-symbolic" : "go-down-symbolic"
                            display: QQC2.AbstractButton.IconOnly
                            text: journal.pinsFolded ? i18n("Show the pinned notes") : i18n("Fold the pinned notes away")
                            onClicked: journal.pinsFolded = !journal.pinsFolded
                            QQC2.ToolTip.text: text
                            QQC2.ToolTip.visible: hovered
                            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                        }
                        QQC2.Label {
                            text: i18nc("the journal's pinned notes", "Pinned")
                            color: Kirigami.Theme.highlightColor
                            font.weight: Font.DemiBold
                        }
                        QQC2.Label {
                            id: pinsSent
                            objectName: "journalPinsSent"
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignRight
                            rightPadding: Kirigami.Units.largeSpacing
                            elide: Text.ElideRight
                            opacity: 0.7
                            text: journal.tickedCount === 0 ? i18n("none sent")
                                : i18np("1 of %2 sent · about %3 tokens", "%1 of %2 sent · about %3 tokens", journal.tickedCount,
                                        journal.pinData.pins.length, Math.ceil(journal.pinData.tickedChars / 4))
                            HoverHandler {
                                id: sentHover
                            }
                            QQC2.ToolTip.text: i18n("Ticked notes go to every agent in this project after each compaction and with each new chat's first message, up to about %1 tokens. Unticked ones are kept but not sent.",
                                                    Math.round(journal.pinData.maxTickedChars / 4))
                            QQC2.ToolTip.visible: sentHover.hovered
                            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                        }
                    }
                }

                Component {
                    id: entryComponent
                    Rectangle {
                        id: entryRow
                        readonly property var entry: rowLoader.modelData
                        readonly property bool pin: entry.type === "pin"
                        readonly property color base: Kirigami.Theme.textColor

                        // Shows it in its day's file; a link in it opens itself instead.
                        function open() {
                            if (entryText.hoveredLink === "") {
                                journal.openRequested(entry.file, entry.line);
                            }
                        }

                        implicitHeight: entryLayout.implicitHeight + Kirigami.Units.smallSpacing * 2
                        radius: Kirigami.Units.cornerRadius
                        color: entryHover.hovered ? Qt.rgba(base.r, base.g, base.b, 0.06) : "transparent"

                        RowLayout {
                            id: entryLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Kirigami.Units.smallSpacing
                            anchors.leftMargin: Kirigami.Units.largeSpacing
                            spacing: Kirigami.Units.smallSpacing

                            Kirigami.Icon {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                                visible: !entryRow.pin
                                source: "view-pim-journal-symbolic"
                                isMask: true
                                color: Kirigami.Theme.neutralTextColor
                            }
                            // Ticked: sent to every chat here.
                            QQC2.CheckBox {
                                objectName: "journalPinTick"
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: -Kirigami.Units.smallSpacing
                                visible: entryRow.pin
                                checked: entryRow.pin && entryRow.entry.ticked
                                onToggled: journal.setTicked(entryRow.entry.number, checked)
                                QQC2.ToolTip.text: checked ? i18n("Sent to every chat in this project: untick to keep it without sending it")
                                                           : i18n("Kept, not sent: tick to send it to every chat in this project")
                                QQC2.ToolTip.visible: hovered
                                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 0

                                    QQC2.Label {
                                        Layout.fillWidth: true
                                        text: entryRow.pin ? journal.pinHeading(entryRow.entry)
                                            : [entryRow.entry.time].concat(journal.allProjects ? [entryRow.entry.project] : [])
                                                .concat(entryRow.entry.source ? [entryRow.entry.source] : []).join(" · ")
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                    }
                                    QQC2.ToolButton {
                                        id: pinMenuButton
                                        objectName: "journalPinMenu"
                                        visible: entryRow.pin
                                        Layout.preferredHeight: Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing * 2
                                        Layout.preferredWidth: Layout.preferredHeight
                                        icon.name: "overflow-menu"
                                        display: QQC2.AbstractButton.IconOnly
                                        text: i18n("More for this note")
                                        onClicked: pinMenu.popup(pinMenuButton, 0, pinMenuButton.height)
                                        QQC2.ToolTip.text: text
                                        QQC2.ToolTip.visible: hovered
                                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                                        QQC2.Menu {
                                            id: pinMenu
                                            QQC2.MenuItem {
                                                icon.name: "document-preview"
                                                text: i18n("Show It in the Viewer")
                                                onTriggered: journal.openRequested(entryRow.entry.file, entryRow.entry.line)
                                            }
                                            QQC2.MenuItem {
                                                icon.name: "document-edit"
                                                text: i18n("Edit the Pinned Notes' File")
                                                onTriggered: FileUtils.openExternally(entryRow.entry.file)
                                            }
                                            QQC2.MenuSeparator {}
                                            QQC2.MenuItem {
                                                objectName: "journalPinRemove"
                                                icon.name: "edit-delete"
                                                text: i18n("Remove…")
                                                onTriggered: removeDialog.ask(entryRow.entry.number, entryRow.entry.text)
                                            }
                                        }
                                    }
                                }
                                // About its first 6 lines: the whole entry is a click away, in the Viewer.
                                Item {
                                    id: textBox
                                    Layout.fillWidth: true
                                    // Cut at the top of the line 6 lines down, so it falls between
                                    // two lines (Markdown's lines aren't all one height).
                                    readonly property real foldedHeight: {
                                        const limit = metrics.lineSpacing * 6;
                                        if (entryText.contentHeight <= limit + metrics.lineSpacing / 2 || entryText.width <= 0) {
                                            return entryText.implicitHeight;
                                        }
                                        const top = entryText.positionToRectangle(entryText.positionAt(0, limit)).y;
                                        return top > metrics.lineSpacing * 2 && top <= limit ? top : limit;
                                    }
                                    readonly property bool cut: foldedHeight < entryText.implicitHeight - 1
                                    implicitHeight: cut ? foldedHeight : entryText.implicitHeight
                                    clip: true

                                    FontMetrics {
                                        id: metrics
                                        font: entryText.font
                                    }
                                    // Selectable, to copy from; a click (not a drag) still shows it in the Viewer.
                                    TextEdit {
                                        id: entryText
                                        objectName: "journalText"
                                        width: parent.width
                                        text: journal.markdown(entryRow.entry.text)
                                        textFormat: TextEdit.MarkdownText
                                        wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                                        readOnly: true
                                        selectByMouse: true
                                        color: Kirigami.Theme.textColor
                                        selectionColor: Kirigami.Theme.highlightColor
                                        selectedTextColor: Kirigami.Theme.highlightedTextColor
                                        font: Kirigami.Theme.defaultFont
                                        // An unticked note is kept, not sent: fainter.
                                        opacity: entryRow.pin && !entryRow.entry.ticked ? 0.5 : 0.85
                                        onLinkActivated: link => Qt.openUrlExternally(link)
                                        // Lists indented by a grid unit, not Qt's 40 px.
                                        Component.onCompleted: FileUtils.setIndentWidth(textDocument, Kirigami.Units.gridUnit)

                                        HoverHandler {
                                            cursorShape: entryText.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.IBeamCursor
                                        }
                                        // The text takes the press (to select), so the row's own
                                        // TapHandler doesn't see it: this one does.
                                        TapHandler {
                                            onTapped: entryRow.open()
                                        }
                                    }
                                    // A long one fades out where it's cut.
                                    Rectangle {
                                        id: fade
                                        objectName: "journalCut"
                                        // The row's color as drawn: its hover tint over the panel.
                                        readonly property color under: Qt.tint(Kirigami.Theme.backgroundColor, entryRow.color)
                                        visible: textBox.cut
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: Math.ceil(metrics.lineSpacing * 1.5)
                                        gradient: Gradient {
                                            GradientStop {
                                                position: 0
                                                color: Qt.rgba(fade.under.r, fade.under.g, fade.under.b, 0)
                                            }
                                            GradientStop {
                                                position: 1
                                                color: fade.under
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        HoverHandler {
                            id: entryHover
                            cursorShape: Qt.PointingHandCursor
                        }
                        TapHandler {
                            onTapped: entryRow.open()
                        }
                        QQC2.ToolTip.text: entryRow.pin ? i18n("Show it in the Viewer, in the pinned notes' file")
                                                        : i18n("Show it in the Viewer, in its day's file")
                        QQC2.ToolTip.visible: entryHover.hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay * 2
                    }
                }
            }

            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.gridUnit * 2
                visible: list.count === 0
                icon.name: "view-pim-journal"
                text: searchField.text.trim() !== "" ? i18n("No entry has every word of “%1”", searchField.text.trim())
                    : journal.allProjects ? i18n("No project has a journal entry yet")
                    : i18n("No journal entries in this project yet")
                explanation: searchField.text.trim() !== "" ? ""
                    : i18n("The agents write where they are here with journal_write: what's done and what's next. A compacted chat gets its last entries back, and a new chat the newest ones. Pinned notes go to every chat.")
            }
        }
    }

    Flow {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        QQC2.Button {
            objectName: "journalPinAdd"
            icon.name: "pin"
            text: i18n("Pin a Note…")
            enabled: journal.folder !== ""
            onClicked: pinDialog.open()
            QQC2.ToolTip.text: i18n("A decision or rule for every chat in this project, sent while it's ticked. Agents pin one when you ask them to.")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        QQC2.Button {
            icon.name: "document-edit"
            text: journal.hasToday || journal.editFile === "" ? i18n("Edit Today's File") : i18n("Edit the Newest Day's File")
            enabled: journal.editFile !== ""
            onClicked: FileUtils.openExternally(journal.editFile)
            QQC2.ToolTip.text: i18n("Opens it in your text editor: the journal's files are yours to change")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        QQC2.Button {
            icon.name: "folder-open"
            text: i18n("Open the Folder")
            enabled: journal.folder !== "" && journal.entries.length >= 0 && FileUtils.isDir(journal.folder)
            onClicked: FileUtils.openExternally(journal.folder)
            QQC2.ToolTip.text: FileUtils.displayPath(journal.folder)
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }

    // The user's own note, pinned as written (private details taken out).
    Kirigami.Dialog {
        id: pinDialog
        objectName: "journalPinDialog"
        parent: QQC2.Overlay.overlay
        title: i18n("Pin a Note")
        preferredWidth: Kirigami.Units.gridUnit * 26
        padding: Kirigami.Units.largeSpacing
        standardButtons: Kirigami.Dialog.Cancel
        property string error: ""

        // Cleared before it shows, so nothing typed while it opens is lost.
        onAboutToShow: {
            error = "";
            pinText.text = "";
        }
        onOpened: pinText.forceActiveFocus()

        function pin() {
            const text = pinText.text.trim();
            if (text === "") {
                return;
            }
            error = journal.session.addJournalPin(text);
            if (error === "") {
                journal.refresh();
                close();
            }
        }

        customFooterActions: [
            Kirigami.Action {
                icon.name: "pin"
                text: i18n("Pin")
                enabled: pinText.text.trim() !== "" && pinText.text.length <= journal.pinData.maxPinChars
                onTriggered: pinDialog.pin()
            }
        ]

        ColumnLayout {
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: i18n("A decision or rule, in a few lines. While it's ticked, every agent in this project gets it after each compaction and with each new chat's first message.")
            }
            QQC2.TextArea {
                id: pinText
                objectName: "journalPinText"
                Layout.fillWidth: true
                Layout.preferredHeight: Kirigami.Units.gridUnit * 7
                wrapMode: TextEdit.Wrap
                placeholderText: i18n("For example: Keep the backend Qt-only, no KDE Frameworks in src/.")
            }
            QQC2.Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                opacity: 0.7
                color: pinText.text.length > journal.pinData.maxPinChars ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.textColor
                text: i18n("%1 of %2 characters", pinText.text.length, journal.pinData.maxPinChars)
            }
            Kirigami.InlineMessage {
                Layout.fillWidth: true
                type: Kirigami.MessageType.Warning
                visible: pinDialog.error !== ""
                text: pinDialog.error !== "" ? i18n("Not pinned: %1.", pinDialog.error) : ""
            }
        }
    }

    // Removing is the user's alone, and asked: unticking keeps a note unsent.
    Kirigami.PromptDialog {
        id: removeDialog
        objectName: "journalPinRemoveDialog"
        parent: QQC2.Overlay.overlay
        property int number: 0
        property string noteText: ""
        preferredWidth: Kirigami.Units.gridUnit * 24
        padding: Kirigami.Units.largeSpacing
        title: i18n("Remove Pinned Note #%1?", number)
        subtitle: i18n("“%1”\n\nIt's taken out of the pinned notes' file. To stop sending it but keep it, untick it instead.",
                       noteText.length > 200 ? noteText.slice(0, 200) + "…" : noteText)
        standardButtons: Kirigami.Dialog.Cancel

        function ask(number, text) {
            removeDialog.number = number;
            removeDialog.noteText = text;
            open();
        }

        customFooterActions: [
            Kirigami.Action {
                icon.name: "edit-delete"
                text: i18n("Remove")
                onTriggered: {
                    journal.removePin(removeDialog.number);
                    removeDialog.close();
                }
            }
        ]
    }
}
