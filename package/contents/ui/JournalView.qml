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
    }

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

    // An entry's Markdown for its row: its own headings as bold lines (each
    // a paragraph, not run into the next line), so they don't outweigh the
    // day's and the entry's; raw HTML escaped, as in the chat.
    function markdown(text) {
        return Utils.escapeOutsideCode(text, prose => prose.replace(/^ {0,3}#{1,6}[ \t]+(.+?)[ \t#]*$/gm, "**$1**\n"));
    }

    // A heading row for each day, then its entries.
    readonly property var rows: {
        const out = [];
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
                sourceComponent: modelData.type === "day" ? dayComponent : entryComponent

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

                Component {
                    id: entryComponent
                    Rectangle {
                        id: entryRow
                        readonly property var entry: rowLoader.modelData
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
                                source: "view-pim-journal-symbolic"
                                isMask: true
                                color: Kirigami.Theme.neutralTextColor
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0

                                QQC2.Label {
                                    Layout.fillWidth: true
                                    text: [entryRow.entry.time].concat(journal.allProjects ? [entryRow.entry.project] : [])
                                        .concat(entryRow.entry.source ? [entryRow.entry.source] : []).join(" · ")
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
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
                                        opacity: 0.85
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
                        QQC2.ToolTip.text: i18n("Show it in the Viewer, in its day's file")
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
                    : i18n("The agents write where they are here with journal_write: what's done and what's next. A compacted chat gets its last entry back, and a new chat the newest one.")
            }
        }
    }

    Flow {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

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
}
