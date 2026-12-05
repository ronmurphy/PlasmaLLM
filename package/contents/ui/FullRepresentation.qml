import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// A tab's whole UI: header, chat (agent first) and a side panel with the
// project's files, a code/image viewer, changed files, the plan and a log.
Item {
    id: full

    required property AgentSession session
    // The window's settings (Preview.qml's config).
    required property var config
    // Phone access (DroidACP over Tailscale), shown in the header.
    property PhoneHost phoneHost: null
    // The window's other tabs, so History brings a chat open in one of them to
    // the front instead of opening it twice: show(sessionId, fromSession) is
    // true when it did; showSession(session) brings that agent's tab to the
    // front (the pixel people). Null without tabs (a test's harness).
    property var chatTabs: null

    signal configureRequested()

    // What the agent's screenshot tool captures as "window".
    Binding {
        target: full.session
        property: "screenshotItem"
        value: full
    }
    Binding {
        target: full.session
        property: "screenshotBackground"
        value: Kirigami.Theme.backgroundColor
    }
    // The agent gets the terminal tools only when the terminal works.
    Binding {
        target: full.session
        property: "terminalAvailable"
        value: sidePanel.terminalAvailable
    }

    Layout.minimumWidth: Kirigami.Units.gridUnit * 22
    Layout.minimumHeight: Kirigami.Units.gridUnit * 18
    Layout.preferredWidth: Kirigami.Units.gridUnit * 52
    Layout.preferredHeight: Kirigami.Units.gridUnit * 36

    readonly property bool narrow: width < Kirigami.Units.gridUnit * 36
    // Wide: chat and panel side by side (remembered). Narrow: the panel
    // temporarily replaces the chat and starts closed.
    property bool widePanelOpen: config.sidePanelVisible
    property bool narrowPanelOpen: false
    readonly property bool sidePanelOpen: narrow ? narrowPanelOpen : widePanelOpen

    function setSidePanelOpen(open) {
        if (narrow) {
            narrowPanelOpen = open;
        } else {
            widePanelOpen = open;
            config.sidePanelVisible = open;
        }
    }

    function openFile(path, line) {
        if (!path) {
            return;
        }
        setSidePanelOpen(true);
        sidePanel.openFile(FileUtils.absolutePath(path, session.workingDirectory), line || 0);
    }

    // A long tool card's details, in the Viewer.
    function openText(title, text, language) {
        setSidePanelOpen(true);
        sidePanel.openText(title, text, language);
    }

    function chooseFolder(path) {
        if (!path || path === session.workingDirectory) {
            return;
        }
        // concat: a saved one-item list can come back as a plain string.
        const recent = [].concat(config.recentDirectories || []).filter(p => p && p !== path);
        recent.unshift(path);
        config.recentDirectories = recent.slice(0, 8);
        config.workingDirectory = path;
        session.workingDirectory = path;
        // The folder's last chat when "reopen" is on, else a new one.
        session.startChat();
    }

    function showHistory() {
        setSidePanelOpen(true);
        sidePanel.currentTab = sidePanel.historyTab;
    }

    // The agent's show tool: open the panel at what it points to. Unlike the
    // terminal's reveal, this opens even when narrow (covering the chat),
    // since showing it is the whole point.
    Connections {
        target: full.session
        function onShowRequested(what) {
            full.setSidePanelOpen(true);
            sidePanel.show(what);
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        HeaderBar {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing
            session: full.session
            config: full.config
            phoneHost: full.phoneHost
            chatTabs: full.chatTabs
            sidePanelOpen: full.sidePanelOpen
            onToggleSidePanel: full.setSidePanelOpen(!full.sidePanelOpen)
            onFolderChosen: path => full.chooseFolder(path)
            onConfigureRequested: full.configureRequested()
            onHistoryRequested: {
                // Toggle: a second click goes back to what was there.
                if (full.sidePanelOpen && sidePanel.currentTab === sidePanel.historyTab) {
                    if (full.narrow) {
                        full.setSidePanelOpen(false);
                    }
                } else {
                    full.showHistory();
                }
            }
        }

        Kirigami.Separator {
            Layout.fillWidth: true
        }

        QQC2.SplitView {
            id: split
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            handle: Item {
                id: handleItem
                readonly property bool active: QQC2.SplitHandle.hovered || QQC2.SplitHandle.pressed
                implicitWidth: Kirigami.Units.smallSpacing * 2
                Kirigami.Separator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    height: parent.height
                    opacity: handleItem.active ? 1 : 0.6
                }
            }

            ChatPane {
                id: chatPane
                visible: !(full.narrow && full.sidePanelOpen)
                QQC2.SplitView.fillWidth: !full.narrow || !full.sidePanelOpen
                QQC2.SplitView.minimumWidth: Kirigami.Units.gridUnit * 18
                session: full.session
                config: full.config
                chatTabs: full.chatTabs
                onOpenFileRequested: (path, line) => full.openFile(path, line)
                onOpenTextRequested: (title, text, language) => full.openText(title, text, language)
                onShowPlanRequested: {
                    full.setSidePanelOpen(true);
                    sidePanel.currentTab = sidePanel.planTab;
                }
                onConfigureRequested: full.configureRequested()
            }

            SidePanel {
                id: sidePanel
                visible: full.sidePanelOpen
                QQC2.SplitView.fillWidth: full.narrow
                QQC2.SplitView.preferredWidth: full.config.sidePanelWidth
                QQC2.SplitView.minimumWidth: Kirigami.Units.gridUnit * 14
                session: full.session
                config: full.config
                chatTabs: full.chatTabs
                onAttachRequested: path => chatPane.addAttachment(path)
                // In narrow layouts the panel covers the chat: go back to it.
                onChatOpened: if (full.narrow) full.setSidePanelOpen(false)
                // Narrow, the panel would cover the chat: leave it closed.
                onRevealRequested: if (!full.narrow) full.setSidePanelOpen(true)
                onWidthChanged: {
                    if (visible && !full.narrow) {
                        saveWidthTimer.restart();
                    }
                }
            }
        }
    }

    Timer {
        id: saveWidthTimer
        interval: 600
        onTriggered: full.config.sidePanelWidth = Math.round(sidePanel.width)
    }
}
