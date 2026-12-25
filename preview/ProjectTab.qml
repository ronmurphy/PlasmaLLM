import QtQuick
import io.github.plasmallm.backend

// One tab of the window: a project folder with its own agent (its own
// claude-agent-acp and Claude), chat and side panel. Preview.qml keeps the
// list of tabs, the tab bar and what the tabs share (settings, phone access).
Item {
    id: tab

    required property var config
    property PhoneHost phoneHost: null
    // The tab's agent (an AgentCatalog id), chosen when the tab opens and
    // saved with it: one agent per tab, Claude unless chosen otherwise.
    required property string agentId
    property AgentCatalog catalog: null
    readonly property bool otherAgent: agentId.length > 0 && agentId !== "claude-acp"
    readonly property string agentName: otherAgent && catalog ? catalog.name(agentId) || agentId : ""
    property NoteBoard noteBoard: null
    // The chat lists of all tabs, for History: see FullRepresentation.chatTabs.
    property var chatTabs: null

    // The tab's chat, saved with the list of tabs: reopened when the agent
    // starts. Empty: the folder's last chat (if reopenFolderChat), or a new one.
    required property string chatId
    required property bool reopenFolderChat
    // Shown in the tab bar until the agent has said the chat's title.
    required property string savedTitle
    // Remote Control was on for chatId: turned on again when that chat is
    // back (after a restart). Saved with the tabs.
    required property bool remoteWanted
    // The user's scheduled restart cut this chat's turn: once it's back, the
    // agent is told to carry on.
    required property bool interrupted
    property string remoteRestoredFor // once per chat, should it fail

    readonly property alias session: agent
    // The agent's window screenshots show the whole window, tab bar included.
    Binding {
        target: agent
        property: "screenshotFrame"
        value: tab.Window.contentItem
    }
    Binding {
        target: agent
        property: "savedTitle"
        value: tab.savedTitle
    }
    readonly property var view: loader.item
    readonly property string folder: agent.workingDirectory
    readonly property string projectName: FileUtils.fileName(folder) || folder
    readonly property string title: agent.sessionTitle || savedTitle
    // A turn finished while the tab was in the back, not seen yet.
    property bool unread: false
    property bool front: false
    // The phones and tablets following this tab (TASKLIST item 61), as
    // [{name, tablet}]: marked on its tab and its pixel person.
    readonly property var devices: phoneHost ? (phoneHost.tabDevices[agent.tabId] || []) : []
    readonly property bool followed: devices.length > 0
    readonly property string devicesText: devices.length === 0 ? ""
        : devices.length === 1 ? i18n("%1 follows this tab", devices[0].name)
        : i18n("%1 follow this tab", devices.map(d => d.name).join(", "))
    // For the tab bar: "approval", "working", "error", "finished" or "".
    readonly property string activity: agent.pendingPermissionCount > 0 ? "approval"
        : agent.status === AgentSession.Prompting ? "working"
        : agent.status === AgentSession.Error || agent.status === AgentSession.AuthRequired ? "error"
        : unread ? "finished" : ""

    signal saveNeeded()
    signal permissionAsked(string requestKey, string title)
    signal turnEnded(string stopReason)
    signal restartRequested(string sessionId, string workingDirectory)
    // /restart in the message box (Preview's adminRestartCommand).
    signal adminRestartAsked(string what)

    onFrontChanged: if (front) unread = false
    // A device opening this tab has seen how its turn ended.
    onFollowedChanged: if (followed) unread = false
    onTitleChanged: saveNeeded()
    Connections {
        target: tab.session
        function onOnBreakChanged() {
            tab.saveNeeded();
        }
    }

    // Starts the tab in `folder`: "load" opens chatId as it is (after a
    // restart, or --resume), "start" starts the agent (reopening chatId or the
    // folder's chat as above), "" leaves it stopped (autoStart off).
    function begin(folder, how) {
        agent.workingDirectory = folder;
        knownFolder = folder;
        const problem = otherAgent && catalog ? catalog.problem(agentId) : "";
        if (how !== "" && problem.length > 0) {
            agent.showProblem(problem);
        } else if (how === "load" && chatId.length > 0) {
            agent.loadSession(chatId);
        } else if (how === "load" || how === "start") {
            agent.start();
        }
    }
    property string knownFolder

    function restoreRemoteControl() {
        if (remoteWanted && !agent.remoteControl && agent.remoteControlAvailable && agent.ready && !agent.replaying
                && agent.sessionId.length > 0 && agent.sessionId === chatId && remoteRestoredFor !== chatId) {
            if (agent.setRemoteControl(true)) {
                remoteRestoredFor = chatId;
            }
        }
    }

    AgentSession {
        id: agent
        agentId: tab.agentId
        // Another agent runs as the catalog says; the default as the setting
        // (or --command) says.
        command: tab.otherAgent && tab.catalog ? tab.catalog.command(tab.agentId) : (previewCommand || tab.config.agentCommand)
        environment: tab.config.agentEnvironment
        resumeLastChat: tab.chatId.length > 0 || (tab.reopenFolderChat && (previewResume === "last" || tab.config.resumeLastChat))
        resumeChatId: tab.chatId
        screenshotAccess: tab.config.agentScreenshots
        screenshotFrugal: tab.config.agentScreenshotsFrugal
        agentTerminal: tab.config.agentTerminal
        blastRadius: tab.config.blastRadius || "agent"
        searchAnswers: tab.config.searchAnswers !== false
        lookReminders: tab.config.lookReminders !== false
        lspThreads: tab.config.lspThreads || "half"
        lspServersOff: tab.config.lspServersOff || ""
        welcomeAgents: tab.config.welcomeAgents !== false
        tellLastChat: tab.config.tellLastChat !== false
        dailyClothes: tab.config.dailyClothes !== false
        onAgentTerminalChosen: choice => tab.config.agentTerminal = choice
        extraAgentPaths: tab.config.extraAgentPaths
        compactAt: tab.config.compactAt
        compactBeforeCold: tab.config.compactBeforeCold
        compactInstructions: tab.config.compactInstructions
        onExtraAgentPathsChosen: paths => tab.config.extraAgentPaths = paths
        // The window can rebuild and restart itself (the agent's restart_app).
        canRestartApp: true
        noteBoard: tab.noteBoard
        phoneHost: tab.phoneHost

        onSessionChanged: {
            if (sessionId.length > 0 && sessionId !== tab.chatId) {
                tab.chatId = sessionId;
                tab.savedTitle = ""; // the other chat's too: a new one shows none until it has its own
                tab.remoteWanted = false; // that was the other chat's
                tab.saveNeeded();
            }
        }
        onDiagnosticLogChanged: tab.saveNeeded()
        onRemoteControlSwitched: on => {
            if (tab.remoteWanted !== on) {
                tab.remoteWanted = on;
                tab.saveNeeded();
            }
        }
        // Later, so the message after a restart goes first.
        onAvailableCommandsChanged: Qt.callLater(tab.restoreRemoteControl)
        onReplayingChanged: Qt.callLater(tab.restoreRemoteControl)
        // Another folder (the header's folder menu, or a phone): its own chats.
        onWorkingDirectoryChanged: {
            if (tab.knownFolder.length > 0 && workingDirectory !== tab.knownFolder) {
                tab.knownFolder = workingDirectory;
                tab.chatId = "";
                tab.savedTitle = "";
                tab.saveNeeded();
            }
        }
        onAppRestartRequested: (sessionId, workingDirectory) => tab.restartRequested(sessionId, workingDirectory)
        onAdminRestartRequested: what => tab.adminRestartAsked(what)
        onPermissionRequested: (requestKey, title) => tab.permissionAsked(requestKey, title)
        onTurnFinished: stopReason => {
            // A turn a note started is the agents' own: no mark for it; nor
            // when a phone or tablet following the tab saw it end.
            if (!tab.front && !tab.followed && stopReason !== "cancelled" && !turnStartedByNote()) {
                tab.unread = true;
            }
            tab.turnEnded(stopReason);
        }

        // After restart_app: tell the agent that asked that it is back.
        property bool restartNoticeSent: false
        onStatusChanged: {
            Qt.callLater(tab.restoreRemoteControl);
            if (status === AgentSession.Ready && previewAfterRestart && !restartNoticeSent && sessionId === previewResume) {
                restartNoticeSent = true;
                sendAppPrompt(i18n("Plasma LLM restarted, as you asked with restart_app (this message was sent automatically), and is now %1. Carry on where you left off; if you changed the app, check the change, for example with the screenshot tool.", previewVersion));
            }
            if (status === AgentSession.Ready && previewAdminRestart && tab.interrupted && !restartNoticeSent && sessionId.length > 0) {
                restartNoticeSent = true;
                // In English, like the warnings before it (AdminRestart).
                sendAppPrompt("[From Plasma LLM] Plasma LLM restarted, as the user scheduled (this message was sent automatically), and the restart cut your turn. Carry on where you left off.");
            }
        }
    }

    // Restart the agent when its command or environment changes in Settings.
    Connections {
        target: tab.config
        function onAgentCommandChanged() {
            if (agent.running && previewCommand.length === 0) {
                agent.restart();
            }
        }
        function onAgentEnvironmentChanged() {
            if (agent.running) {
                agent.restart();
            }
        }
    }

    // A brief notice before the agent captures the desktop.
    Loader {
        Component.onCompleted: setSource(packageUiUrl + "/ScreenshotNotice.qml", { session: agent })
    }

    Loader {
        id: loader
        anchors.fill: parent
        Component.onCompleted: setSource(packageUiUrl + "/FullRepresentation.qml",
                                         { session: agent, config: tab.config, phoneHost: tab.phoneHost, chatTabs: tab.chatTabs })
        onStatusChanged: if (status === Loader.Error) console.error("PREVIEW failed to load FullRepresentation.qml")
    }
}
