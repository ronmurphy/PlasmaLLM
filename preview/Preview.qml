import QtCore
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs as Dialogs
import org.kde.kirigami as Kirigami
import org.kde.notification
import io.github.plasmallm.backend

// The app's window: FullRepresentation in each tab, with settings saved
// between runs (their keys and defaults are listed in
// package/contents/config/main.xml).
// Each tab is a project with its own agent (ProjectTab.qml); the tabs share
// the settings and phone access, which follows the tab in front.
// Context properties come from main.cpp.
Window {
    id: win

    width: previewWidth > 0 ? previewWidth : windowState.width
    height: previewHeight > 0 ? previewHeight : windowState.height
    minimumWidth: Kirigami.Units.gridUnit * 22
    minimumHeight: Kirigami.Units.gridUnit * 18
    visible: true
    color: Kirigami.Theme.backgroundColor

    Settings {
        id: config
        location: previewConfigUrl
        category: "General"
        property string agentCommand: "claude-agent-acp"
        property string agentEnvironment: ""
        property string workingDirectory: ""
        property var recentDirectories: []
        property bool autoStart: true
        property bool resumeLastChat: true
        property string agentScreenshots: "desktop"
        property bool agentScreenshotsFrugal: false
        property string agentTerminal: "ask"
        property string blastRadius: "agent"
        property bool searchAnswers: true
        property bool lookReminders: true
        property string lspThreads: "half"
        property string lspServersOff: ""
        property string extraAgentPaths: "~/.gemini/antigravity-cli/brain"
        property int compactAt: 250000
        property int compactBeforeCold: 100000
        property string terminalShell: ""
        property bool terminalPlain: false
        // Keep in step with main.xml.
        property string compactInstructions: "Write the older part of this chat as a short list, marked plainly as a summary. Keep the last few exchanges word for word. Plasma LLM keeps the whole chat: for the user's exact words, a decision or a number you left out, search it with the chat_search tool instead of guessing. Before relying on the summary, check the files and the git log. Leave memory files alone unless it's necessary."
        property bool phoneAccess: false
        property int phonePort: 8766
        property bool tabletTools: false
        property bool tabletApprovalsElsewhere: true
        property bool notesStartTurns: true
        property bool welcomeAgents: true
        property bool tellLastChat: true
        property bool dailyClothes: true
        property bool showAgentNotes: false
        property bool showThinking: true
        property bool showAnimations: true
        property bool showPixelPeople: true
        property bool showTabBar: true
        property bool notifyOnPermission: true
        property bool notifyOnFinish: true
        property bool sidePanelVisible: true
        property int sidePanelWidth: 420
        property string sidePanelTab: "files"
        property bool showHiddenFiles: false
    }

    Settings {
        id: windowState
        location: previewConfigUrl
        category: "Window"
        property int width: 1200
        property int height: 820
        // The open tabs, as JSON (see saveTabs), and the one in front.
        property string tabs: "[]"
        property int currentTab: 0
    }

    onClosing: {
        if (previewWidth <= 0) {
            windowState.width = width;
            windowState.height = height;
        }
    }

    readonly property real startedAt: Date.now()
    // Read by main.cpp after the window quits for restart_app.
    property string restartSessionId: ""
    property string restartCwd: ""
    // Read by main.cpp: the window quit for the user's scheduled restart.
    property bool adminRestarted: false

    // For the tabs (ProjectTab has properties of the same names).
    readonly property var settings: config
    readonly property PhoneHost phone: phoneHost

    // The tab in front, and its agent. Devices before companion protocol 25
    // follow it; later ones follow a tab of their own.
    readonly property var currentTab: tabList[tabBar.currentIndex] || null
    readonly property AgentSession session: currentTab ? currentTab.session : null

    // The agent's test window (ui_start) says so, so it's never taken for the user's.
    title: (currentTab ? (currentTab.title ? currentTab.title + " — " : "") + currentTab.projectName + " — Plasma LLM" : "Plasma LLM")
           + (previewAgentTools ? " — test window" : "")

    function log(...args) {
        if (previewVerbose) {
            console.log("PREVIEW", ...args);
        }
    }

    // The tabs' ProjectTab items, in order (kept by tabRepeater).
    property var tabList: []
    function tabs() {
        return tabList;
    }

    // The open tabs, so they come back after a restart: [{folder, chatId,
    // title, remote, interrupted, agent, onBreak, diagnosticLog}] (remote:
    // Remote Control was on for that chat; interrupted: the scheduled restart
    // cut its agent's turn; agent: an AgentCatalog id other than Claude's;
    // onBreak: its pixel person is in the break room; diagnosticLog: its
    // diagnostic log was on, and goes on in a new file).
    property bool restoring: true
    property var cutTabs: []
    function saveTabs() {
        if (restoring) {
            return;
        }
        windowState.tabs = JSON.stringify(tabs().map(t => ({ folder: t.folder, chatId: t.chatId, title: t.title, remote: t.remoteWanted || undefined,
                                                             interrupted: cutTabs.indexOf(t) >= 0 || undefined,
                                                             agent: t.otherAgent ? t.agentId : undefined,
                                                             onBreak: t.session.onBreak || undefined,
                                                             diagnosticLog: t.session.diagnosticLog || undefined })));
        windowState.currentTab = tabBar.currentIndex;
    }

    function showTab(index) {
        if (index >= 0 && index < tabList.length) {
            tabBar.setCurrentIndex(index);
        }
    }

    function samePath(a, b) {
        return (a || "").replace(/\/+$/, "") === (b || "").replace(/\/+$/, "");
    }

    // A new tab on `folder`, in front (in the back when `front` is false: a
    // device's own, companion protocol 25), with the agent `agentId` (Claude
    // when empty). With `how` (see ProjectTab.begin) it starts as the settings say.
    function openTab(folder, chatId, title, how, reopenFolderChat, remote, interrupted, agentId, front) {
        const agent = agentId && agentCatalog.has(agentId) ? agentId : "claude-acp";
        // Another tab on that folder may have its last chat, so this one is a
        // new chat; and another agent's chats aren't Claude's.
        const folderOpen = tabs().some(t => samePath(t.folder, folder));
        const reopen = reopenFolderChat !== false && !folderOpen && previewResume !== "none" && agent === "claude-acp";
        tabModel.append({ agentId: agent, chatId: chatId || "", savedTitle: title || "", reopenFolderChat: reopen,
                          remoteWanted: remote === true && (chatId || "").length > 0,
                          interrupted: interrupted === true && (chatId || "").length > 0 });
        const tab = tabRepeater.itemAt(tabRepeater.count - 1);
        tab.begin(folder, how === undefined ? (config.autoStart || previewVerbose ? "start" : "") : how);
        if (front !== false) {
            tabBar.setCurrentIndex(tabRepeater.count - 1);
        }
        const recent = [].concat(config.recentDirectories || []).filter(p => p && !samePath(p, folder));
        recent.unshift(folder);
        config.recentDirectories = recent.slice(0, 8);
        saveTabs();
        return tab;
    }

    function closeTab(index, sure) {
        const tab = tabRepeater.itemAt(index);
        if (!tab || tabRepeater.count < 2) {
            return;
        }
        if (!sure && tab.session.status === AgentSession.Prompting) {
            closeDialog.index = index;
            closeDialog.projectName = tab.projectName;
            closeDialog.open();
            return;
        }
        // Another tab to the front first, so phone access never follows a closed one.
        if (index === tabBar.currentIndex) {
            tabBar.setCurrentIndex(index > 0 ? index - 1 : 1);
        }
        win.log("closing tab", tab.projectName);
        // The user's /all or /msg still waiting for it isn't kept for a new
        // tab given its name.
        agentNotes.dropFromUser(tab.session);
        tabModel.remove(index);
        saveTabs();
    }

    // History in one tab opening a chat another tab has: that tab comes to the front.
    readonly property var chatTabs: ({
        show: (sessionId, from) => {
            const list = tabs();
            const index = list.findIndex(t => t.session !== from && t.chatId === sessionId);
            if (index < 0) {
                return false;
            }
            win.showTab(index);
            return true;
        },
        // A click on a tab's pixel person.
        showSession: session => {
            const index = win.tabList.findIndex(t => t.session === session);
            if (index >= 0) {
                win.showTab(index);
            }
        },
        // The pixel people's "Close the Tab" and the break room's ✕, as on
        // DroidACP: a working tab asks first.
        close: session => {
            const index = win.tabList.findIndex(t => t.session === session);
            if (index >= 0) {
                win.closeTab(index, false);
            }
        },
        // A person's tab, for its marks (reactive: it reads tabList).
        tabOf: session => win.tabList.find(t => t.session === session) || null,
        // With the tab bar hidden ("Pixel people only"), the strip's "+" and
        // the header's More menu do what its buttons do.
        newTab: anchor => {
            agentCatalog.refresh();
            // Above the "+", bound to the menu's height: it isn't known
            // before the menu first shows, so it covered the "+" then.
            newTabMenu.parent = anchor;
            newTabMenu.x = 0;
            newTabMenu.y = Qt.binding(() => -newTabMenu.height);
            newTabMenu.open();
        },
        restart: previewAgentTools ? null : (minutes => adminRestart.start(minutes)),
        restarting: () => adminRestart.active
    })

    // restart_app from a tab: once the other tabs' agents are idle too, as
    // quitting stops them all.
    property var pendingRestart: null
    readonly property var busyTabs: tabList.filter(t => t.session.status === AgentSession.Prompting)
    onBusyTabsChanged: if (pendingRestart && busyTabs.length === 0) restartNow()

    function requestRestart(sessionId, workingDirectory) {
        pendingRestart = { sessionId: sessionId, workingDirectory: workingDirectory };
        if (busyTabs.length === 0) {
            restartNow();
        } else {
            win.log("restart waits for", busyTabs.map(t => t.projectName).join(", "));
        }
    }
    function restartNow() {
        const restart = pendingRestart;
        pendingRestart = null;
        if (!restart) {
            return;
        }
        win.log("restarting for restart_app:", restart.sessionId);
        if (previewWidth <= 0) {
            windowState.width = win.width;
            windowState.height = win.height;
        }
        saveTabs();
        win.restartCwd = restart.workingDirectory;
        win.restartSessionId = restart.sessionId; // main.cpp starts the new window
        Qt.quit();
    }

    // The user's scheduled restart (/restart, or the button by the tabs): see
    // AdminRestart. When the time is up, the turns still running are
    // stopped, and those tabs saved as cut, so their agents are told to carry
    // on after the restart.
    readonly property alias adminRestart: restartSchedule
    // For tests (tests/settings_test.py).
    readonly property alias settingsDialog: settingsWindow
    AdminRestart {
        id: restartSchedule
        noteBoard: agentNotes
        onDue: {
            win.pendingRestart = null;
            win.cutTabs = win.tabList.filter(t => t.session.prepareToQuit());
            win.log("restarting as the user scheduled; cut:", win.cutTabs.map(t => t.projectName).join(", ") || "none");
            if (previewWidth <= 0) {
                windowState.width = win.width;
                windowState.height = win.height;
            }
            win.saveTabs();
            win.adminRestarted = true;
            // A moment for the agents to end their turns and save the chats.
            adminQuit.start();
        }
    }
    Timer {
        id: adminQuit
        interval: 1500
        onTriggered: {
            win.saveTabs();
            Qt.quit();
        }
    }
    // /restart in a tab's message box: "" or minutes, "now", "cancel".
    function adminRestartCommand(what) {
        if (previewAgentTools) {
            return; // the agent's test window doesn't start itself again
        }
        if (what === "cancel" || what === "off" || what === "stop") {
            adminRestart.cancel();
        } else if (what === "now") {
            adminRestart.restartNow();
        } else {
            adminRestart.start(parseInt(what) || 5);
        }
    }

    // Notes between the tabs' agents (note_send, notes_read).
    NoteBoard {
        id: agentNotes
        startTurns: config.notesStartTurns
        // A window started with settings of its own (--config, as the Next
        // copy beside the usual window) keeps its notes in a file of its own:
        // two windows on one file would each write over the other's notes.
        storePath: {
            const name = decodeURIComponent(previewConfigUrl.toString().split("/").pop()).replace(/\.conf$/, "");
            if (name === "" || name === "plasmallm-preview")
                return "";
            const data = decodeURIComponent(StandardPaths.writableLocation(StandardPaths.AppDataLocation).toString().replace(/^file:\/\//, ""));
            return data + "/agent-notes-" + name + ".json";
        }
    }

    // The agents a tab can run (TASKLIST item 8): Claude, the ACP Registry's,
    // and the user's own. One agent per tab.
    AgentCatalog {
        id: agentCatalog
        defaultCommand: previewCommand || config.agentCommand
    }
    // The agent the next tab opened from the folder dialog gets.
    property string newTabAgent: ""

    // DroidACP on a phone or tablet, over Tailscale (see docs/phone-companion-plan.md).
    PhoneHost {
        id: phoneHost
        session: win.session
        catalog: agentCatalog
        // Every tab's chat goes to the devices, so they know which chats
        // open without stopping a working agent.
        tabSessions: win.tabList.map(t => t.session)
        enabled: config.phoneAccess
        port: config.phonePort
        tabletTools: config.tabletTools
        tabletApprovalsElsewhere: config.tabletApprovalsElsewhere
        onStatusChanged: win.log("phone access:", status)
        onDevicesChanged: win.log("phones:", JSON.stringify(devices))
        // A phone opening a chat another tab has: that tab comes to the front
        // (before companion protocol 25; later ones follow that tab instead).
        onChatWanted: sessionId => {
            const index = win.tabList.findIndex(t => t.session.sessionId === sessionId);
            if (index >= 0) {
                win.showTab(index);
            }
        }
        // Version 15: a device opens a tab with another agent, or brings one
        // to the front, or closes one (it checked the agent isn't working).
        // Version 25: a device's tab opens in the back, maybe with a chat.
        onTabWanted: (agentId, cwd, chatId, front) => win.openTab(cwd, chatId, "", "start", false, false, false, agentId, front)
        onTabShowWanted: tabId => win.showTab(win.tabList.findIndex(t => t.session.tabId === tabId))
        onTabCloseWanted: tabId => {
            const index = win.tabList.findIndex(t => t.session.tabId === tabId);
            if (index >= 0) {
                win.closeTab(index, true);
            }
        }
        onFolderOpened: path => {
            win.log("phone opened folder", path);
            const recent = [].concat(config.recentDirectories || []).filter(p => p && p !== path);
            recent.unshift(path);
            config.recentDirectories = recent.slice(0, 8);
        }
    }

    Notification {
        id: notification
        componentName: "plasma_workspace"
        eventId: "notification"
        iconName: "dialog-messages"
    }

    function notify(title, text, icon) {
        notification.title = title;
        notification.text = text;
        notification.iconName = icon;
        notification.sendEvent();
    }

    Timer {
        id: approveTimer
        property string key
        property AgentSession session
        interval: 400
        onTriggered: session.respondPermission(key, previewAutoApprove)
    }

    Timer {
        id: screenshotTimer
        interval: 1200
        onTriggered: {
            if (previewOpenFile.length > 0 && win.currentTab && win.currentTab.view) {
                win.currentTab.view.openFile(previewOpenFile, 3);
            }
            finalShot.start();
        }
    }

    Timer {
        id: finalShot
        interval: 800
        onTriggered: win.contentItem.grabToImage(result => {
            result.saveToFile(previewScreenshot);
            win.log("screenshot saved:", previewScreenshot);
            Qt.quit();
        })
    }

    // Opaque, so screenshots (grabToImage) look like the window.
    Rectangle {
        anchors.fill: parent
        color: Kirigami.Theme.backgroundColor
    }

    ListModel {
        id: tabModel
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            id: tabRow
            Layout.fillWidth: true
            spacing: 0
            // "Pixel people only" (Settings, Pixel people): the people switch tabs.
            visible: config.showTabBar

            // Only as wide as its tabs, so the new-tab button comes right
            // after the last one, as in a browser, and isn't mistaken for
            // the header's "new chat" button.
            QQC2.TabBar {
                id: tabBar
                readonly property real tabsWidth: contentItem && contentItem.contentWidth !== undefined
                    ? contentItem.contentWidth + leftPadding + rightPadding : implicitWidth
                Layout.preferredWidth: Math.min(tabsWidth, tabRow.width - newTabButton.implicitWidth - (restartButton.visible ? restartButton.implicitWidth : 0))
                onCurrentIndexChanged: {
                    win.tabs().forEach((t, i) => t.front = i === currentIndex);
                    // A tab that comes to the front is back from the break room.
                    const front = win.tabs()[currentIndex];
                    if (!win.restoring && front) {
                        front.session.onBreak = false;
                    }
                    win.saveTabs();
                }
                // The strip scrolls to show the tab in front; one picked before
                // the window had its size left it scrolled for no reason.
                function settle() {
                    contentItem.positionViewAtBeginning();
                    contentItem.positionViewAtIndex(currentIndex, ListView.Contain);
                }
                onWidthChanged: Qt.callLater(settle)

                Repeater {
                    model: tabModel
                    delegate: QQC2.TabButton {
                        id: tabButton
                        required property int index
                        readonly property var tab: win.tabList[index] || null
                        // From the contents: the style's own size and padding count only
                        // `text`, empty here.
                        leftPadding: Kirigami.Units.largeSpacing
                        rightPadding: Kirigami.Units.smallSpacing
                        width: Math.min(tabContent.implicitWidth + leftPadding + rightPadding, Kirigami.Units.gridUnit * 18)

                        QQC2.ToolTip.text: tab ? FileUtils.displayPath(tab.folder) + (tab.agentName ? "\n" + i18n("Agent: %1", tab.agentName) : "")
                                                 + (tab.title ? "\n" + tab.title : "")
                                               + (tab.activity ? "\n" + win.activityText(tab.activity) : "")
                                               + (tab.devicesText ? "\n" + tab.devicesText : "")
                                               + (tab.session.pendingNoteCount > 0 && tab.session.noteBoard && !tab.session.noteBoard.startTurns
                                                  ? "\n" + i18np("A note from another agent is waiting", "%1 notes from other agents are waiting", tab.session.pendingNoteCount) : "")
                                             : ""
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                        contentItem: RowLayout {
                            id: tabContent
                            spacing: Kirigami.Units.smallSpacing

                            // working, waiting for an approval, finished while in the back, stopped
                            Item {
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                                visible: tabButton.tab && tabButton.tab.activity !== ""
                                QQC2.BusyIndicator {
                                    anchors.fill: parent
                                    padding: 0
                                    visible: tabButton.tab && tabButton.tab.activity === "working"
                                    running: visible
                                }
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: Kirigami.Units.smallSpacing * 2.5
                                    height: width
                                    radius: width / 2
                                    visible: tabButton.tab && tabButton.tab.activity !== "working"
                                    color: !tabButton.tab ? "transparent"
                                        : tabButton.tab.activity === "approval" ? Kirigami.Theme.neutralTextColor
                                        : tabButton.tab.activity === "error" ? Kirigami.Theme.negativeTextColor
                                        : Kirigami.Theme.positiveTextColor
                                }
                            }
                            // Notes from other agents waiting for the user: they don't
                            // wake agents (the setting), so the agent sees them only
                            // when it reads its notes or the user asks it to.
                            Kirigami.Icon {
                                visible: !!tabButton.tab && tabButton.tab.session.pendingNoteCount > 0
                                         && !!tabButton.tab.session.noteBoard && !tabButton.tab.session.noteBoard.startTurns
                                source: "mail-unread"
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                            }
                            // A phone or tablet is on this tab's chat (items 61, 62): one
                            // icon for both, with a green dot on its corner.
                            Kirigami.Icon {
                                visible: !!tabButton.tab && tabButton.tab.followed
                                source: "smartphone"
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                                Layout.rightMargin: Kirigami.Units.smallSpacing
                                Rectangle {
                                    objectName: "deviceDot"
                                    width: Kirigami.Units.smallSpacing * 2
                                    height: width
                                    radius: width / 2
                                    x: parent.width - width / 2
                                    y: parent.height - height
                                    color: Kirigami.Theme.positiveTextColor
                                    border.color: Kirigami.Theme.backgroundColor
                                }
                            }
                            QQC2.Label {
                                text: tabButton.tab ? tabButton.tab.projectName : ""
                                font.weight: tabButton.checked ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                                Layout.maximumWidth: Kirigami.Units.gridUnit * 8
                                Layout.fillWidth: !chatTitle.visible
                            }
                            // Another agent than Claude: its name, so tabs aren't mixed up.
                            QQC2.Label {
                                visible: !!tabButton.tab && tabButton.tab.agentName.length > 0
                                text: tabButton.tab ? tabButton.tab.agentName : ""
                                font: Kirigami.Theme.smallFont
                                color: Kirigami.Theme.linkColor
                            }
                            QQC2.Label {
                                id: chatTitle
                                Layout.fillWidth: true
                                text: tabButton.tab && tabButton.tab.title ? tabButton.tab.title : ""
                                visible: text.length > 0
                                opacity: 0.7
                                elide: Text.ElideRight
                            }
                            QQC2.ToolButton {
                                visible: tabModel.count > 1
                                icon.name: "window-close-symbolic"
                                icon.width: Kirigami.Units.iconSizes.small
                                icon.height: Kirigami.Units.iconSizes.small
                                padding: 0
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing
                                Layout.preferredHeight: Layout.preferredWidth
                                QQC2.ToolTip.text: i18n("Close Tab")
                                QQC2.ToolTip.visible: hovered
                                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                                onClicked: win.closeTab(tabButton.index)
                            }
                        }
                    }
                }
            }

            QQC2.ToolButton {
                id: newTabButton
                icon.name: "tab-new"
                QQC2.ToolTip.text: i18n("Open a Project in a New Tab")
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                onClicked: {
                    agentCatalog.refresh(); // a fresher registry, if one is due
                    newTabMenu.parent = newTabButton; // the strip's "+" may have moved it
                    newTabMenu.x = 0;
                    newTabMenu.y = newTabButton.height;
                    newTabMenu.open();
                }

                QQC2.Menu {
                    id: newTabMenu

                    Instantiator {
                        model: [].concat(config.recentDirectories || []).filter(p => p && FileUtils.isDir(p))
                        delegate: QQC2.MenuItem {
                            required property string modelData
                            text: FileUtils.displayPath(modelData)
                            icon.name: "folder"
                            onTriggered: {
                                // First: opening it reorders the recent folders, which
                                // replaces this item before the menu could close itself.
                                newTabMenu.close();
                                win.openTab(modelData);
                            }
                        }
                        onObjectAdded: (index, object) => newTabMenu.insertItem(index, object)
                        onObjectRemoved: (index, object) => newTabMenu.removeItem(object)
                    }

                    QQC2.MenuSeparator {}

                    QQC2.MenuItem {
                        text: i18n("Choose Folder…")
                        icon.name: "document-open-folder"
                        onTriggered: {
                            win.newTabAgent = "";
                            newTabFolder.open();
                        }
                    }

                    // Another agent in the new tab: pick it, then the folder.
                    QQC2.Menu {
                        id: agentMenu
                        title: i18n("With Another Agent")
                        icon.name: "user-identity"
                        Instantiator {
                            // Those being made to work here, and the user's own.
                            model: agentCatalog.agents.filter(a => !a.isDefault && (a.featured || a.kind === "command"))
                            delegate: QQC2.MenuItem {
                                required property var modelData
                                text: modelData.ready ? modelData.name : i18n("%1 (can't start yet)", modelData.name)
                                enabled: modelData.ready
                                QQC2.ToolTip.text: modelData.ready ? (modelData.description || "") : (modelData.why || "")
                                QQC2.ToolTip.visible: hovered && QQC2.ToolTip.text.length > 0
                                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                                onTriggered: {
                                    win.newTabAgent = modelData.id;
                                    newTabFolder.open();
                                }
                            }
                            onObjectAdded: (index, object) => agentMenu.insertItem(index, object)
                            onObjectRemoved: (index, object) => agentMenu.removeItem(object)
                        }
                    }
                }
            }
            Item {
                Layout.fillWidth: true
            }

            // The user's scheduled restart, which tells the agents first.
            QQC2.ToolButton {
                id: restartButton
                visible: !previewAgentTools
                enabled: !adminRestart.active
                icon.name: "view-refresh"
                QQC2.ToolTip.text: i18n("Restart Plasma LLM")
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                Accessible.name: i18n("Restart Plasma LLM")
                onClicked: restartMenu.popup(restartButton, 0, restartButton.height)

                QQC2.Menu {
                    id: restartMenu
                    QQC2.MenuItem {
                        text: i18n("Restart in 5 Minutes")
                        icon.name: "chronometer"
                        onTriggered: adminRestart.start(5)
                    }
                    QQC2.MenuItem {
                        text: i18n("Restart in 1 Minute")
                        icon.name: "chronometer"
                        onTriggered: adminRestart.start(1)
                    }
                }
            }
        }

        // The scheduled restart's countdown, or why it was called off.
        Loader {
            id: restartStrip
            Layout.fillWidth: true
            // From the banner's height, not its `visible`, which is false while this is hidden.
            readonly property bool open: item !== null && item.Layout.preferredHeight > 0.5
            Layout.margins: open ? Kirigami.Units.smallSpacing : 0
            Layout.preferredHeight: item ? item.Layout.preferredHeight : 0
            visible: open
            Component.onCompleted: setSource(packageUiUrl + "/RestartBanner.qml",
                                             { restart: restartSchedule, motion: Qt.binding(() => config.showAnimations !== false && Kirigami.Units.longDuration > 0) })
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            visible: win.pendingRestart !== null
            type: Kirigami.MessageType.Information
            text: i18n("Plasma LLM restarts when the other tabs' agents finish: %1.", win.busyTabs.map(t => t.projectName).join(", "))
            actions: [
                Kirigami.Action {
                    text: i18n("Restart Now")
                    icon.name: "view-refresh"
                    onTriggered: win.restartNow()
                },
                Kirigami.Action {
                    text: i18n("Call Off")
                    icon.name: "dialog-cancel"
                    onTriggered: win.pendingRestart = null
                }
            ]
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabBar.currentIndex

            Repeater {
                id: tabRepeater
                model: tabModel
                onItemAdded: (index, item) => {
                    const list = win.tabList.slice();
                    list.splice(index, 0, item);
                    win.tabList = list;
                }
                onItemRemoved: (index, item) => win.tabList = win.tabList.filter(t => t !== item)
                delegate: ProjectTab {
                    id: tab
                    config: win.settings
                    catalog: agentCatalog
                    phoneHost: win.phone
                    chatTabs: win.chatTabs
                    noteBoard: agentNotes

                    onSaveNeeded: win.saveTabs()
                    onRestartRequested: (sessionId, workingDirectory) => win.requestRestart(sessionId, workingDirectory)
                    onAdminRestartAsked: what => win.adminRestartCommand(what)
                    onPermissionAsked: (requestKey, title) => {
                        win.log("permission requested:", title);
                        if (previewAutoApprove.length > 0) {
                            approveTimer.key = requestKey;
                            approveTimer.session = tab.session;
                            approveTimer.start();
                        } else if (previewScreenshot.length > 0) {
                            screenshotTimer.start(); // capture the pending request
                        } else if (config.notifyOnPermission && !win.active) {
                            win.notify(i18n("The agent in %1 needs your approval", tab.projectName), title, "dialog-question");
                        }
                    }
                    onTurnEnded: stopReason => {
                        win.log("turn finished:", stopReason);
                        if (previewVerbose) {
                            const s = tab.session;
                            win.log("transcript:\n" + s.chat.transcript());
                            win.log("changed files:", JSON.stringify(s.changedFiles));
                            win.log("plan:", JSON.stringify(s.planEntries));
                            win.log("modes:", JSON.stringify(s.modes), "current:", s.currentModeId);
                            win.log("commands:", s.availableCommands.length, "usage:", s.contextUsed, "/", s.contextSize, s.costText);
                            win.log("compaction point:", s.compactPoint, s.compactPointBy, "plan:", JSON.stringify(s.planUsage));
                        }
                        if (previewScreenshot.length > 0) {
                            screenshotTimer.start();
                        } else if (config.notifyOnFinish && !win.active && stopReason !== "cancelled" && !tab.session.turnStartedByNote()) {
                            win.notify(i18n("The agent in %1 finished", tab.projectName), tab.title || FileUtils.displayPath(tab.folder), "dialog-messages");
                        }
                    }
                    Connections {
                        target: tab.session
                        // For tests: the prompt cache and the pixel people's meters (item 60).
                        function onPromptCacheChanged() {
                            if (previewVerbose) {
                                Qt.callLater(() => {
                                    const badges = [];
                                    const walk = item => {
                                        if (item.objectName === "cacheMeter" && item.visible) {
                                            badges.push(item.text);
                                        }
                                        for (const child of item.children) {
                                            walk(child);
                                        }
                                    };
                                    walk(tab);
                                    win.log("prompt cache:", JSON.stringify(tab.session.promptCache), "meters:", JSON.stringify(badges));
                                });
                            }
                        }
                        function onStatusChanged() {
                            if (tab.session.status === AgentSession.Ready) {
                                win.tabReady(tab);
                            }
                        }
                        function onSessionsChanged() {
                            if (!tab.session.sessionsLoading) {
                                win.log("sessions:", JSON.stringify(tab.session.sessions));
                            }
                        }
                    }
                    Connections {
                        target: tab.view
                        function onConfigureRequested() {
                            settingsWindow.show();
                            settingsWindow.raise();
                        }
                    }
                }
            }
        }
    }

    function activityText(activity) {
        return activity === "approval" ? i18n("Waiting for your approval")
            : activity === "working" ? i18n("Working")
            : activity === "error" ? i18n("Stopped")
            : activity === "finished" ? i18n("Finished") : "";
    }

    // Scripted smoke-test mode (--prompt, --screenshot): the tab in front at start.
    property bool promptSent: false
    function tabReady(tab) {
        const s = tab.session;
        win.log("ready after", Date.now() - win.startedAt, "ms: session", s.sessionId, "rows", s.chat.count, "changed files", s.changedFiles.length, "title", JSON.stringify(s.sessionTitle));
        if (tab !== win.currentTab) {
            return;
        }
        // Without a prompt, capture the state once the chat is open.
        // (Instead of the start-up fallback, see Component.onCompleted.)
        if (previewPrompt.length === 0 && previewScreenshot.length > 0 && screenshotTimer.interval > 1500 && !finalShot.running) {
            screenshotTimer.interval = 1500;
            screenshotTimer.restart();
        }
        if (previewPrompt.length > 0 && !promptSent) {
            promptSent = true;
            s.sendPrompt(previewPrompt, previewAttachments);
        }
    }

    // Ctrl+Tab and Ctrl+Shift+Tab (or Ctrl+PgDown/PgUp) go through the tabs;
    // Ctrl+1…8 go to that tab, Ctrl+9 to the last.
    Shortcut {
        sequences: ["Ctrl+Tab", StandardKey.NextChild, "Ctrl+PgDown"]
        enabled: tabRepeater.count > 1
        onActivated: win.showTab((tabBar.currentIndex + 1) % tabRepeater.count)
    }
    Shortcut {
        sequences: ["Ctrl+Shift+Tab", "Ctrl+Backtab", StandardKey.PreviousChild, "Ctrl+PgUp"]
        enabled: tabRepeater.count > 1
        onActivated: win.showTab((tabBar.currentIndex + tabRepeater.count - 1) % tabRepeater.count)
    }
    Instantiator {
        model: 9
        delegate: Shortcut {
            required property int index
            sequence: "Ctrl+" + (index + 1)
            enabled: tabRepeater.count > 1
            onActivated: win.showTab(index === 8 ? tabRepeater.count - 1 : Math.min(index, tabRepeater.count - 1))
        }
    }

    Kirigami.PromptDialog {
        id: closeDialog
        property int index: -1
        property string projectName
        title: i18n("Close the Tab?")
        subtitle: i18n("The agent in %1 is working. Closing the tab stops it.", projectName)
        standardButtons: Kirigami.Dialog.NoButton
        customFooterActions: [
            Kirigami.Action {
                text: i18n("Close and Stop It")
                icon.name: "tab-close"
                onTriggered: {
                    closeDialog.close();
                    win.closeTab(closeDialog.index, true);
                }
            },
            Kirigami.Action {
                text: i18n("Cancel")
                icon.name: "dialog-cancel"
                onTriggered: closeDialog.close()
            }
        ]
    }

    Dialogs.FolderDialog {
        id: newTabFolder
        title: win.newTabAgent ? i18n("Open a project in a new tab with %1", agentCatalog.name(win.newTabAgent)) : i18n("Open a project in a new tab")
        currentFolder: FileUtils.fileUrl(win.currentTab ? win.currentTab.folder : FileUtils.homePath())
        onAccepted: win.openTab(FileUtils.localPath(selectedFolder), "", "", undefined, true, false, false, win.newTabAgent)
    }

    // The settings pages, in a dialog: a list of the pages on the left, and a
    // search.
    Window {
        id: settingsWindow
        title: i18n("Settings — Plasma LLM")
        width: Kirigami.Units.gridUnit * 46
        height: Kirigami.Units.gridUnit * 32
        transientParent: win
        modality: Qt.WindowModal
        color: Kirigami.Theme.backgroundColor

        // The pages, in order (tests/settings_test.py checks it has them all).
        readonly property var pages: [
            { name: i18n("Agents"), icon: "system-users", source: "ConfigAgents.qml" },
            { name: i18n("Chat"), icon: "view-conversation-balloon", source: "ConfigChat.qml" },
            { name: i18n("Tools"), icon: "tools", source: "ConfigTools.qml" },
            { name: i18n("Pixel people"), icon: "preferences-desktop-theme", source: "ConfigPeople.qml" },
            { name: i18n("Phone and tablet"), icon: "smartphone", source: "ConfigDevices.qml" },
        ]
        property int currentPage: 0
        // The pages whose words match the search (all, with no search).
        property var matching: pages.map(() => true)

        readonly property var keys: ["agentCommand", "agentEnvironment", "workingDirectory", "autoStart", "resumeLastChat",
                                     "showThinking", "showAnimations", "showPixelPeople", "showTabBar", "notifyOnPermission", "notifyOnFinish", "agentScreenshots",
                                     "agentScreenshotsFrugal", "agentTerminal", "terminalShell", "terminalPlain", "blastRadius", "searchAnswers", "lookReminders", "lspThreads", "lspServersOff", "phoneAccess", "phonePort", "tabletTools",
                                     "tabletApprovalsElsewhere", "notesStartTurns", "showAgentNotes", "welcomeAgents", "tellLastChat", "dailyClothes",
                                     "extraAgentPaths", "compactAt", "compactBeforeCold", "compactInstructions"]

        function pageItem(i) {
            const view = pageRepeater.itemAt(i);
            return view ? view.page : null;
        }

        function apply() {
            for (let i = 0; i < pages.length; ++i) {
                const page = pageItem(i);
                if (!page) {
                    continue;
                }
                for (const key of keys) {
                    if (!(("cfg_" + key) in page)) {
                        continue; // on another page
                    }
                    const value = page["cfg_" + key];
                    if (key === "workingDirectory") {
                        if (value && win.session && value !== win.session.workingDirectory && win.currentTab.view) {
                            win.currentTab.view.chooseFolder(value);
                        }
                    } else if (config[key] !== value) {
                        config[key] = value;
                    }
                }
            }
        }

        // Every text a page shows (labels, check boxes, notes, hints), for
        // the search.
        function pageWords(item, words) {
            if (!item) {
                return words;
            }
            for (const property of ["text", "placeholderText"]) {
                if (typeof item[property] === "string" && item[property].length > 0) {
                    words.push(item[property].toLowerCase());
                }
            }
            const children = item.children;
            for (let i = 0; children && i < children.length; ++i) {
                pageWords(children[i], words);
            }
            return words;
        }

        function search(text) {
            const query = text.trim().toLowerCase();
            matching = pages.map((p, i) => {
                if (query.length === 0 || p.name.toLowerCase().indexOf(query) >= 0) {
                    return true;
                }
                return pageWords(pageItem(i), []).some(w => w.indexOf(query) >= 0);
            });
            if (!matching[currentPage]) {
                const first = matching.indexOf(true);
                if (first >= 0) {
                    currentPage = first;
                }
            }
        }

        onVisibleChanged: {
            if (!visible) {
                settingsSearch.text = "";
            }
        }

        // The window's colour, also in a grab of its content (the tests'
        // screenshots).
        Rectangle {
            anchors.fill: parent
            color: Kirigami.Theme.backgroundColor
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                ColumnLayout {
                    Layout.preferredWidth: Kirigami.Units.gridUnit * 11
                    Layout.fillWidth: false
                    Layout.fillHeight: true
                    Layout.margins: Kirigami.Units.smallSpacing
                    spacing: Kirigami.Units.smallSpacing

                    Kirigami.SearchField {
                        id: settingsSearch
                        Layout.fillWidth: true
                        placeholderText: i18n("Search…")
                        onTextChanged: settingsWindow.search(text)
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        visible: settingsWindow.matching.indexOf(true) < 0
                        wrapMode: Text.Wrap
                        opacity: 0.7
                        text: i18n("No setting matches “%1”.", settingsSearch.text.trim())
                    }
                    ListView {
                        id: pageList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: settingsWindow.pages
                        currentIndex: settingsWindow.currentPage
                        keyNavigationEnabled: true
                        delegate: QQC2.ItemDelegate {
                            id: pageEntry
                            required property var modelData
                            required property int index
                            readonly property bool matches: settingsWindow.matching[index] === true
                            width: ListView.view.width
                            height: matches ? implicitHeight : 0
                            visible: matches
                            icon.name: modelData.icon
                            text: modelData.name
                            highlighted: index === settingsWindow.currentPage
                            onClicked: settingsWindow.currentPage = index
                        }
                    }
                    // Which build this is (TASKLIST item 54), to compare
                    // two runs or two computers; selectable, to copy.
                    Kirigami.SelectableLabel {
                        objectName: "buildNumber"
                        Layout.fillWidth: true
                        Layout.leftMargin: Kirigami.Units.largeSpacing
                        // "Plasma LLM 0.2.111" over "build b111 c1cfde0".
                        text: i18n("Plasma LLM %1", previewVersion.replace(", build ", "\nbuild "))
                        font: Kirigami.Theme.smallFont
                        opacity: 0.6
                        wrapMode: Text.Wrap
                    }
                }

                Kirigami.Separator {
                    Layout.fillHeight: true
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0

                    Kirigami.Heading {
                        Layout.fillWidth: true
                        Layout.leftMargin: Kirigami.Units.largeSpacing * 2
                        Layout.topMargin: Kirigami.Units.largeSpacing
                        level: 2
                        text: settingsWindow.pages[settingsWindow.currentPage].name
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: settingsWindow.currentPage

                        Repeater {
                            id: pageRepeater
                            model: settingsWindow.pages
                            delegate: QQC2.ScrollView {
                                id: pageScroll
                                required property var modelData
                                readonly property alias page: pageLoader.item
                                padding: Kirigami.Units.largeSpacing
                                QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

                                // All pages are loaded while the window is open,
                                // so Apply saves them all and the search reads
                                // them all.
                                Loader {
                                    id: pageLoader
                                    width: pageScroll.availableWidth
                                    active: settingsWindow.visible
                                    source: packageUiUrl + "/" + pageScroll.modelData.source
                                    onLoaded: {
                                        for (const key of settingsWindow.keys) {
                                            if (("cfg_" + key) in item) {
                                                item["cfg_" + key] = key === "workingDirectory" ? (win.session ? win.session.workingDirectory : "") : config[key];
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Kirigami.Separator {
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: Kirigami.Units.largeSpacing
                spacing: Kirigami.Units.smallSpacing

                QQC2.Label {
                    Layout.fillWidth: true
                    text: i18n("Saved in %1", previewConfigUrl.toString().length > 0 ? FileUtils.localPath(previewConfigUrl) : "~/.config/plasmallm/plasmallm-preview.conf")
                    font: Kirigami.Theme.smallFont
                    opacity: 0.6
                    elide: Text.ElideMiddle
                }
                QQC2.Button {
                    text: i18n("OK")
                    icon.name: "dialog-ok"
                    onClicked: {
                        settingsWindow.apply();
                        settingsWindow.close();
                    }
                }
                QQC2.Button {
                    text: i18n("Apply")
                    icon.name: "dialog-ok-apply"
                    onClicked: settingsWindow.apply()
                }
                QQC2.Button {
                    text: i18n("Cancel")
                    icon.name: "dialog-cancel"
                    onClicked: settingsWindow.close()
                }
            }
        }
    }

    Component.onCompleted: {
        if (previewSideTab !== "") {
            config.sidePanelTab = previewSideTab;
        }
        let saved = [];
        try {
            saved = JSON.parse(windowState.tabs || "[]");
        } catch (e) {
            saved = [];
        }
        saved = (Array.isArray(saved) ? saved : []).filter(t => t && typeof t.folder === "string" && FileUtils.isDir(t.folder));
        // Never two tabs (two Claudes) on one chat.
        saved = saved.filter((t, i) => !t.chatId || saved.findIndex(other => other.chatId === t.chatId) === i);
        let current = Math.max(0, Math.min(windowState.currentTab, saved.length - 1));
        const resumeId = ["", "last", "none"].indexOf(previewResume) === -1 ? previewResume : "";
        if (saved.length === 0) {
            // No saved tabs (a new settings file, or a restart from a window
            // before tabs): one tab, on the chat asked for if any.
            const folder = previewCwd.length > 0 ? previewCwd
                : config.workingDirectory.length > 0 && FileUtils.isDir(config.workingDirectory) ? config.workingDirectory : previewCurrentDir;
            saved = [{ folder: folder, chatId: resumeId }];
            current = 0;
        }
        // --resume ID (restart_app) and --cwd bring that chat's or folder's tab to the front.
        if (resumeId.length > 0) {
            current = saved.findIndex(t => t.chatId === resumeId);
            if (current < 0) {
                saved.push({ folder: previewCwd.length > 0 ? previewCwd : saved[saved.length - 1].folder, chatId: resumeId });
                current = saved.length - 1;
            }
        } else if (previewCwd.length > 0) {
            current = saved.findIndex(t => samePath(t.folder, previewCwd));
            if (current < 0) {
                saved.push({ folder: previewCwd, chatId: "" });
                current = saved.length - 1;
            }
        }
        const run = config.autoStart || previewVerbose;
        saved.forEach((entry, index) => {
            const chatId = previewResume === "none" ? "" : (entry.chatId || "");
            // An explicit chat (--resume, or after a restart, when this
            // window's own Claudes may still be on their way out) opens as it
            // is; otherwise not while another Claude has it.
            const explicit = chatId.length > 0 && (chatId === resumeId || previewAfterRestart || previewAdminRestart);
            // The folder's last chat may be another tab's, opened after this one.
            const shared = saved.some((other, i) => i !== index && samePath(other.folder, entry.folder));
            openTab(entry.folder, chatId, entry.title, explicit ? "load" : (run ? "start" : ""), !shared, entry.remote === true,
                    previewAdminRestart && entry.interrupted === true, typeof entry.agent === "string" ? entry.agent : "");
        });
        tabBar.setCurrentIndex(current);
        // Breaks after the tabs came to the front one by one, which ends them.
        saved.forEach((entry, index) => {
            if (entry.onBreak === true && win.tabList[index]) {
                win.tabList[index].session.onBreak = true;
            }
            if (entry.diagnosticLog === true && win.tabList[index]) {
                win.tabList[index].session.diagnosticLog = true;
            }
        });
        restoring = false;
        saveTabs();
        // Without a prompt the screenshot is taken once the chat is ready;
        // this catches start-up errors, where it never is.
        if (previewPrompt.length === 0 && previewScreenshot.length > 0) {
            screenshotTimer.interval = 30000;
            screenshotTimer.start();
        }
    }
}
