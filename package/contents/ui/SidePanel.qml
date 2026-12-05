import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

ColumnLayout {
    id: side

    required property AgentSession session
    required property var config
    property var chatTabs: null // see FullRepresentation

    property alias currentTab: tabs.currentIndex
    // The built-in terminal works (qmltermwidget is installed).
    readonly property bool terminalAvailable: terminal.available

    signal attachRequested(string path)
    // A chat was opened from History (narrow layouts switch back to the chat).
    signal chatOpened()
    // The agent typed in your terminal: the panel should be shown.
    signal revealRequested()

    // Tab indices.
    readonly property int filesTab: 0
    readonly property int viewerTab: 1
    readonly property int changesTab: 2
    readonly property int planTab: 3
    readonly property int todoTab: 4
    readonly property int journalTab: 5
    readonly property int historyTab: 6
    readonly property int logTab: 7
    readonly property int terminalTab: 8
    // Their names, in that order: the settings keep the name, so a tab added
    // later doesn't move the one shown at start.
    readonly property var tabNames: ["files", "viewer", "changes", "plan", "todo", "journal", "history", "log", "terminal"]

    // A name, or a number kept before 2026-12-02 (read in today's order, as
    // the build that added Journal already did).
    function tabIndex(name) {
        const index = /^\d+$/.test(String(name)) ? Number(name) : tabNames.indexOf(name);
        return index >= 0 && index < tabNames.length ? index : filesTab;
    }

    // An old number becomes its name once, after the binding has set the tab.
    Component.onCompleted: {
        if (/^\d+$/.test(String(config.sidePanelTab))) {
            config.sidePanelTab = tabNames[tabIndex(config.sidePanelTab)];
        }
    }

    function openFile(path, line) {
        viewer.open(path, line);
        tabs.currentIndex = viewerTab;
    }

    function openText(title, text, language) {
        viewer.openText(title, text, language);
        tabs.currentIndex = viewerTab;
    }

    // The agent's show: {tab, path, line, endLine} (AgentSession::showRequested).
    function show(what) {
        const index = tabNames.indexOf(what.tab);
        if (index < 0) {
            return;
        }
        if (what.tab === "viewer" && what.path) {
            viewer.open(what.path, what.line, what.endLine);
        } else if (what.tab === "files" && what.path) {
            files.reveal(what.path);
        }
        tabs.currentIndex = index;
    }

    spacing: 0

    QQC2.TabBar {
        id: tabs
        Layout.fillWidth: true
        background: Item {}
        spacing: 0
        currentIndex: side.tabIndex(side.config.sidePanelTab)
        // Only a change of tab is written: writing while the binding sets the
        // tab (an old number becoming its name) would loop.
        onCurrentIndexChanged: {
            if (side.tabIndex(side.config.sidePanelTab) !== currentIndex) {
                side.config.sidePanelTab = side.tabNames[currentIndex];
            }
        }

        readonly property bool iconsOnly: side.width < Kirigami.Units.gridUnit * 56

        // Static buttons: recreating them (e.g. from a Repeater whose model
        // changes) would reset the current tab.
        SideTabButton {
            icon.name: "folder"
            readonly property string title: i18n("Files")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "document-preview"
            readonly property string title: i18n("Viewer")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "document-edit"
            readonly property string title: side.session.changedFiles.length > 0 ? i18n("Changes (%1)", side.session.changedFiles.length) : i18n("Changes")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "format-list-ordered"
            readonly property string title: i18n("Plan")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "view-task"
            readonly property string title: i18n("To do")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "view-pim-journal"
            readonly property string title: i18n("Journal")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "view-history"
            readonly property string title: i18n("History")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "text-x-log"
            readonly property string title: i18n("Log")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        SideTabButton {
            icon.name: "utilities-terminal"
            readonly property string title: i18n("Terminal")
            text: tabs.iconsOnly ? "" : title
            Accessible.name: title
            display: tabs.iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
            QQC2.ToolTip.text: title
            QQC2.ToolTip.visible: tabs.iconsOnly && hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        currentIndex: tabs.currentIndex

        FileBrowser {
            id: files
            session: side.session
            config: side.config
            onOpenRequested: path => side.openFile(path, 0)
            onAttachRequested: path => side.attachRequested(path)
        }
        FileViewer {
            id: viewer
            session: side.session
            onAttachRequested: path => side.attachRequested(path)
        }
        ChangesView {
            session: side.session
            onOpenRequested: path => side.openFile(path, 0)
        }
        PlanView {
            session: side.session
        }
        TodoView {
            session: side.session
            animate: side.config.showAnimations !== false
            onOpenRequested: (path, line) => side.openFile(path, line)
        }
        JournalView {
            session: side.session
            active: tabs.currentIndex === side.journalTab && side.visible
            onOpenRequested: (path, line) => side.openFile(path, line)
        }
        HistoryView {
            session: side.session
            chatTabs: side.chatTabs
            active: tabs.currentIndex === side.historyTab && side.visible
            onChatOpened: side.chatOpened()
        }
        LogView {
            session: side.session
            active: tabs.currentIndex === side.logTab && side.visible
        }
        TerminalPane {
            id: terminal
            session: side.session
            active: tabs.currentIndex === side.terminalTab && side.visible
            shellChoice: side.config.terminalShell || ""
            shellPlain: side.config.terminalPlain === true
            onShowRequested: {
                tabs.currentIndex = side.terminalTab;
                side.revealRequested();
            }
        }
    }
}
