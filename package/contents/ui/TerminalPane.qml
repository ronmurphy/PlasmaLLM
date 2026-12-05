import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The Terminal tab: your shells in the project folder, and the agent's own
// tab, in tabs. The agent reads and types in them with its terminal tools
// (AgentSession::terminalToolCalled), in the terminal you chose for it.
ColumnLayout {
    id: pane

    required property AgentSession session
    // True while this tab is the one shown: the first time, a shell starts.
    property bool active: false
    // Settings → Tools: the shell new terminals start ("" for your usual
    // one), and whether plain. Open ones keep theirs.
    property string shellChoice: ""
    property bool shellPlain: false

    // TerminalShell.qml loads only where the terminal module is built (not
    // on Windows).
    readonly property Component shellComponent: Qt.createComponent("TerminalShell.qml")
    readonly property bool available: shellComponent !== null && shellComponent.status === Component.Ready

    property int current: 0
    property int nextUid: 1
    property string externalError: ""

    // The agent typed in your terminal: show it to you.
    signal showRequested()

    function newTab(agent) {
        let userTabs = 0;
        for (let i = 0; i < tabsModel.count; ++i) {
            userTabs += tabsModel.get(i).agent ? 0 : 1;
        }
        tabsModel.append({
            uid: nextUid++,
            title: agent ? i18n("Agent") : (userTabs === 0 ? i18n("Terminal") : i18n("Terminal %1", userTabs + 1)),
            agent: agent,
            folder: session.workingDirectory,
            shellChoice: pane.shellChoice,
            shellPlain: pane.shellPlain,
        });
        return tabsModel.count - 1;
    }

    function closeTab(index) {
        if (index < 0 || index >= tabsModel.count) {
            return;
        }
        tabsModel.remove(index);
        if (current >= tabsModel.count) {
            current = Math.max(0, tabsModel.count - 1);
        } else if (current > index) {
            current--;
        }
    }

    function indexOfUid(uid) {
        for (let i = 0; i < tabsModel.count; ++i) {
            if (tabsModel.get(i).uid === uid) {
                return i;
            }
        }
        return -1;
    }

    function focusCurrent() {
        const shell = shells.itemAt(current);
        if (shell) {
            shell.forceActiveFocus();
        }
    }

    // The agent's tab, or yours: the one in front, else your newest.
    function tabFor(agent) {
        if (!agent && current < tabsModel.count && !tabsModel.get(current).agent) {
            return current;
        }
        for (let i = tabsModel.count - 1; i >= 0; --i) {
            if (tabsModel.get(i).agent === agent) {
                return i;
            }
        }
        return -1;
    }

    function describe(index, lines) {
        const tab = tabsModel.get(index);
        const term = shells.itemAt(index);
        const running = term.shell.hasActiveProcess
            ? "Running: " + term.shell.foregroundProcessName + "."
            : "The shell is waiting for a command.";
        const whose = tab.agent ? "your own tab" : "the user's tab";
        return `Terminal "${tab.title}" (${whose}), in ${term.shell.currentDir}. ${running}\n\n${term.lastLines(lines)}`;
    }

    // Tool calls waiting for their output to settle.
    property var pendingCalls: []
    // wake_me's terminal: {callId, uid, title, since, started}, or null.
    property var wakeWatch: null

    function runTool(callId, tool, args) {
        if (!available) {
            session.replyTerminalTool(callId, "Plasma LLM's terminal isn't available on this system.", true);
            return;
        }
        const agent = args.terminal === "own";
        let index = tabFor(agent);
        if (tool === "watch") {
            if (index < 0) {
                session.replyTerminalTool(callId, agent ? "You have no terminal tab: start the command there with terminal_send first."
                                                        : "The user has no terminal tab open.", true);
                return;
            }
            wakeWatch = {callId: callId, uid: tabsModel.get(index).uid, title: tabsModel.get(index).title, since: Date.now(), started: false};
            pollTimer.start();
            return;
        }
        if (tool === "read") {
            if (index < 0) {
                session.replyTerminalTool(callId, agent ? "You have no terminal tab yet; terminal_send opens one."
                                                        : "The user has no terminal tab open.", false);
            } else {
                session.replyTerminalTool(callId, describe(index, args.lines), false);
            }
            return;
        }
        const fresh = index < 0;
        if (fresh) {
            index = newTab(agent);
        }
        if (!agent) {
            // You see what it types (without the keyboard leaving where you are).
            current = index;
            showRequested();
        }
        pendingCalls.push({
            callId: callId,
            uid: tabsModel.get(index).uid,
            text: args.text,
            wait: args.waitSeconds * 1000,
            lines: args.lines,
            fresh: fresh,
            createdAt: Date.now(),
            sentAt: 0,
        });
        pollTimer.start();
    }

    // wake_me: has a command started, and then finished?
    function pollWake(now) {
        const watch = wakeWatch;
        const index = indexOfUid(watch.uid);
        const term = index >= 0 ? shells.itemAt(index) : null;
        if (!watch.started) {
            if (!term) {
                session.replyTerminalTool(watch.callId, "That terminal tab was closed.", true);
                wakeWatch = null;
            } else if (term.shell.hasActiveProcess) {
                watch.started = true;
                wakeWatch = watch; // stored again, in case reading it gave a copy
                session.terminalWakeStarted(watch.callId, watch.title);
            } else if (now - watch.since > 2000) {
                // A moment's grace for a command typed just before.
                session.replyTerminalTool(watch.callId, `Nothing is running in the terminal tab "${watch.title}" now: start the command first (terminal_send), then call wake_me.`, true);
                wakeWatch = null;
            }
            return;
        }
        if (session.wakeTerminal === "") {
            wakeWatch = null; // woken another way, or cancelled
        } else if (!term) {
            session.terminalWakeFinished(watch.title, "The tab was closed.");
            wakeWatch = null;
        } else if (!term.shell.hasActiveProcess && now - term.lastOutputAt >= 1000) {
            session.terminalWakeFinished(watch.title, describe(index, 40));
            wakeWatch = null;
        }
    }

    function poll() {
        const now = Date.now();
        if (wakeWatch) {
            pollWake(now);
        }
        const still = [];
        for (const call of pendingCalls) {
            const index = indexOfUid(call.uid);
            const term = index >= 0 ? shells.itemAt(index) : null;
            if (!term) {
                session.replyTerminalTool(call.callId, "That terminal tab was closed.", true);
                continue;
            }
            if (call.sentAt === 0) {
                // A new shell: type once its prompt is there.
                if (call.fresh && term.lastLines(1) === "" && now - call.createdAt < 3000) {
                    still.push(call);
                    continue;
                }
                term.type(call.text);
                call.sentAt = now;
                still.push(call);
                continue;
            }
            // Done when the command has finished and the output stopped, or
            // when the wait is over (e.g. a server that keeps running).
            const quietSince = Math.max(call.sentAt, term.lastOutputAt);
            const settled = now - call.sentAt >= 500 && now - quietSince >= 1000 && !term.shell.hasActiveProcess;
            if (settled || now - call.sentAt >= call.wait) {
                session.replyTerminalTool(call.callId, describe(index, call.lines), false);
            } else {
                still.push(call);
            }
        }
        pendingCalls = still;
        if (still.length === 0 && !wakeWatch) {
            pollTimer.stop();
        }
    }

    function openExternal() {
        externalError = FileUtils.openTerminal(session.workingDirectory);
    }

    onActiveChanged: {
        if (active && available && tabsModel.count === 0) {
            current = newTab(false);
            Qt.callLater(focusCurrent);
        }
    }

    ListModel {
        id: tabsModel
    }

    Timer {
        id: pollTimer
        interval: 250
        repeat: true
        onTriggered: pane.poll()
    }

    Connections {
        target: pane.session
        function onTerminalToolCalled(callId, tool, args) {
            pane.runTool(callId, tool, args);
        }
    }

    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing
        visible: pane.available

        ListView {
            id: tabStrip
            Layout.fillWidth: true
            Layout.preferredHeight: newButton.implicitHeight
            orientation: ListView.Horizontal
            spacing: Kirigami.Units.smallSpacing
            clip: true
            model: tabsModel
            delegate: RowLayout {
                id: tabButton
                required property int index
                required property string title
                required property bool agent
                spacing: 0
                height: tabStrip.height

                QQC2.ToolButton {
                    checkable: true
                    checked: tabButton.index === pane.current
                    icon.name: tabButton.agent ? "code-context" : "utilities-terminal"
                    text: tabButton.title
                    onClicked: {
                        pane.current = tabButton.index;
                        pane.focusCurrent();
                    }
                    QQC2.ToolTip.text: tabButton.agent ? i18n("The agent's own terminal") : i18n("Your terminal")
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                }
                QQC2.ToolButton {
                    icon.name: "tab-close"
                    display: QQC2.AbstractButton.IconOnly
                    text: i18n("Close")
                    onClicked: pane.closeTab(tabButton.index)
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                }
            }
        }

        QQC2.ToolButton {
            id: newButton
            icon.name: "tab-new"
            display: QQC2.AbstractButton.IconOnly
            text: i18n("New terminal")
            onClicked: {
                pane.current = pane.newTab(false);
                Qt.callLater(pane.focusCurrent);
            }
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }

        QQC2.ToolButton {
            id: agentButton
            icon.name: "code-context"
            display: QQC2.AbstractButton.IconOnly
            text: i18n("Where the agent types")
            onClicked: agentMenu.open()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered && !agentMenu.visible
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

            QQC2.Menu {
                id: agentMenu
                y: agentButton.height
                readonly property string choice: pane.session.effectiveAgentTerminal

                QQC2.MenuItem {
                    enabled: false
                    text: i18n("In this project, the agent:")
                }
                QQC2.MenuItem {
                    checkable: true
                    checked: agentMenu.choice === "yours"
                    text: i18n("Types in your terminal")
                    onTriggered: pane.session.setProjectAgentTerminal("yours")
                }
                QQC2.MenuItem {
                    checkable: true
                    checked: agentMenu.choice === "own"
                    text: i18n("Uses its own terminal")
                    onTriggered: pane.session.setProjectAgentTerminal("own")
                }
                QQC2.MenuItem {
                    checkable: true
                    checked: agentMenu.choice === "ask"
                    text: i18n("Asks you first")
                    onTriggered: pane.session.setProjectAgentTerminal("ask")
                }
            }
        }

        QQC2.ToolButton {
            icon.name: "utilities-terminal"
            display: QQC2.AbstractButton.IconOnly
            text: i18n("Open in Terminal")
            onClicked: pane.openExternal()
            QQC2.ToolTip.text: i18n("Open the system's terminal in the project folder")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }

    Kirigami.Separator {
        Layout.fillWidth: true
        visible: pane.available
    }

    // The terminal's background, around it too (its text would touch the edge).
    Rectangle {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: pane.available && tabsModel.count > 0
        Kirigami.Theme.colorSet: Kirigami.Theme.View
        Kirigami.Theme.inherit: false
        color: Kirigami.Theme.backgroundColor

        // Not a StackLayout: that shrinks the hidden tabs to nothing, and
        // their shells would see a terminal one character wide.
        Item {
            id: shellArea
            anchors.fill: parent
            anchors.margins: Kirigami.Units.smallSpacing

            Repeater {
                id: shells
                model: pane.available ? tabsModel : null
                delegate: pane.shellComponent
                onItemAdded: (index, item) => {
                    const uid = item.uid;
                    item.anchors.fill = shellArea;
                    item.visible = Qt.binding(() => pane.current === pane.indexOfUid(uid));
                    // `exit` in the shell closes its tab.
                    item.finished.connect(() => pane.closeTab(pane.indexOfUid(uid)));
                    // What you select, for the agent's get_selection.
                    item.copyAvailable.connect(() => {
                        const index = pane.indexOfUid(uid);
                        if (index >= 0) {
                            pane.session.noteSelection("terminal:" + uid, item.selectedText(),
                                                       {title: tabsModel.get(index).title, folder: item.shell.currentDir});
                        }
                    });
                }
                onItemRemoved: (index, item) => pane.session.noteSelection("terminal:" + item.uid, "")
            }
        }
    }

    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        visible: !pane.available || tabsModel.count === 0

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 2
            icon.name: "utilities-terminal"
            text: pane.available ? i18n("No terminal open") : i18n("No built-in terminal on this system yet")
            explanation: pane.externalError
                ? pane.externalError
                : pane.available ? ""
                : i18n("You can open your system's terminal in the project folder instead.")
            helpfulAction: Kirigami.Action {
                icon.name: pane.available ? "tab-new" : "utilities-terminal"
                text: pane.available ? i18n("New terminal") : i18n("Open in Terminal")
                onTriggered: {
                    if (pane.available) {
                        pane.current = pane.newTab(false);
                        Qt.callLater(pane.focusCurrent);
                    } else {
                        pane.openExternal();
                    }
                }
            }
        }
    }
}
