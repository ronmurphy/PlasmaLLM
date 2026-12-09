import QtQuick
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

RowLayout {
    id: header

    required property AgentSession session
    required property var config
    property bool sidePanelOpen: true
    // Phone access (null where there is none).
    property PhoneHost phoneHost: null
    // The window's tabs (see FullRepresentation.chatTabs); null without tabs.
    property var chatTabs: null
    // "Pixel people only" hides the tab bar and its restart button: here instead.
    readonly property string tabTitle: {
        const tab = chatTabs && chatTabs.tabOf ? chatTabs.tabOf(session) : null;
        return tab ? tab.title : "";
    }
    readonly property bool restartHere: !!chatTabs && !!chatTabs.restart && config.showTabBar === false

    signal toggleSidePanel()
    signal folderChosen(string path)
    signal configureRequested()
    signal historyRequested()

    readonly property bool roomy: width > Kirigami.Units.gridUnit * 30

    AllowRules {
        id: allowRules
        property int revision: 0
        readonly property AgentSession session: header.session
        onChanged: revision++
    }

    // "Plan 12% · week 15%", as claude.ai's usage page has it.
    function planText(plan) {
        const parts = [];
        if (plan.session !== undefined) {
            parts.push(i18n("Plan %1%", plan.session));
        }
        if (plan.week !== undefined) {
            parts.push(i18n("week %1%", plan.week));
        }
        return parts.join(" · ");
    }

    function resetText(ms) {
        if (!ms) {
            return "";
        }
        const when = new Date(ms);
        const today = new Date();
        return when.toDateString() === today.toDateString()
            ? i18n("resets at %1", when.toLocaleTimeString(Qt.locale(), Locale.ShortFormat))
            : i18n("resets %1", when.toLocaleString(Qt.locale(), "ddd " + Qt.locale().timeFormat(Locale.ShortFormat)));
    }

    function usageTooltip(plan, hasPlan) {
        const s = header.session;
        const lines = [];
        if (s.compactPointBy === "app") {
            lines.push(i18n("Context: %1 of %2 tokens; after a turn past %2, Plasma LLM has the agent compact the chat (Settings).",
                            Utils.formatTokens(s.contextUsed), Utils.formatTokens(s.compactPoint)));
        } else if (s.compactPointBy === "agent") {
            lines.push(i18n("Context: %1 of %2 tokens, where the agent compacts the chat by itself.",
                            Utils.formatTokens(s.contextUsed), Utils.formatTokens(s.compactPoint)));
        } else {
            lines.push(i18n("Context window: %1 of %2 tokens used.", Utils.formatTokens(s.contextUsed), Utils.formatTokens(s.contextSize)));
        }
        if (s.compactPoint !== s.contextSize && s.contextSize > 0) {
            lines.push(i18n("The model's whole window: %1.", Utils.formatTokens(s.contextSize)));
        }
        if (hasPlan) {
            lines.push("", i18n("Your Claude plan, as claude.ai shows it (all your Claude use, not only this chat):"));
            if (plan.session !== undefined) {
                lines.push(i18n("%1% of this 5-hour session, %2", plan.session, header.resetText(plan.sessionResetsAt)));
            }
            if (plan.week !== undefined) {
                lines.push(i18n("%1% of the week, %2", plan.week, header.resetText(plan.weekResetsAt)));
            }
            if (s.costText) {
                lines.push("", i18n("This chat so far: %1 at API prices (an estimate, not your bill).", s.costText));
            }
        } else if (s.costText) {
            lines.push(i18n("This chat so far: %1, as the agent estimates it.", s.costText));
        }
        return lines.join("\n");
    }

    // The session's permission mode, from its "mode" option or legacy modes.
    readonly property var modeOption: session.configOptions.find(o => o.category === "mode" && o.type === "select") || null
    readonly property string modeId: modeOption ? String(modeOption.currentValue) : session.currentModeId
    readonly property string modeName: {
        if (modeOption) {
            const choice = modeOption.options[modeOption.currentIndex];
            return choice ? choice.name : modeId;
        }
        const mode = session.modes.find(m => m.id === session.currentModeId);
        return mode ? mode.name : modeId;
    }
    // Modes in which the agent acts without asking first (Claude's acceptEdits,
    // Antigravity's accept-edits, auto, dontAsk, bypassPermissions).
    readonly property bool permissiveMode: ["acceptEdits", "accept-edits", "auto", "dontAsk", "bypassPermissions"].indexOf(modeId) !== -1

    readonly property color statusColor: {
        switch (session.status) {
        case AgentSession.Ready:
            return Kirigami.Theme.positiveTextColor;
        case AgentSession.Error:
        case AgentSession.AuthRequired:
            return Kirigami.Theme.negativeTextColor;
        case AgentSession.Stopped:
            return Kirigami.Theme.disabledTextColor;
        default:
            return Kirigami.Theme.neutralTextColor;
        }
    }

    spacing: Kirigami.Units.smallSpacing

    Kirigami.Icon {
        source: "dialog-messages"
        Layout.preferredWidth: Kirigami.Units.iconSizes.medium
        Layout.preferredHeight: Kirigami.Units.iconSizes.medium
        Layout.leftMargin: Kirigami.Units.smallSpacing
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 0

        QQC2.Label {
            Layout.fillWidth: true
            // A reopened chat's saved title until the agent says it again, as its tab shows.
            text: header.session.sessionTitle || header.tabTitle || header.session.agentName || i18n("Agent")
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Rectangle {
                implicitWidth: Kirigami.Units.smallSpacing * 2
                implicitHeight: implicitWidth
                radius: width / 2
                color: header.statusColor
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: header.session.statusMessage
                font: Kirigami.Theme.smallFont
                opacity: 0.8
                elide: Text.ElideRight
                maximumLineCount: 1
            }
        }
    }

    Rectangle {
        id: modeBadge
        visible: header.permissiveMode
        readonly property color tone: header.modeId === "bypassPermissions" ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.neutralTextColor
        implicitWidth: badgeRow.implicitWidth + Kirigami.Units.smallSpacing * 2
        implicitHeight: badgeRow.implicitHeight + Kirigami.Units.smallSpacing
        radius: height / 2
        color: Qt.rgba(tone.r, tone.g, tone.b, 0.15)
        border.width: 1
        border.color: tone

        RowLayout {
            id: badgeRow
            anchors.centerIn: parent
            spacing: Kirigami.Units.smallSpacing / 2
            Kirigami.Icon {
                source: "security-medium"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }
            QQC2.Label {
                visible: header.roomy
                text: header.modeName
                font: Kirigami.Theme.smallFont
                color: modeBadge.tone
            }
        }

        QQC2.ToolTip.text: header.modeId === "bypassPermissions"
                          ? i18n("“%1” mode: the agent edits files and runs commands without asking.", header.modeName)
                          : i18n("“%1” mode: the agent does some things without asking first.", header.modeName)
        QQC2.ToolTip.visible: badgeHover.hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        HoverHandler {
            id: badgeHover
        }
    }

    // The context up to where it gets compacted, and the Claude plan's use
    // (as claude.ai shows it) or, for other agents, the chat's cost.
    QQC2.Label {
        readonly property var plan: header.session.planUsage
        readonly property bool hasPlan: plan.session !== undefined || plan.week !== undefined
        visible: header.session.contextSize > 0 && header.roomy
        text: Utils.formatTokens(header.session.contextUsed) + " / " + Utils.formatTokens(header.session.compactPoint)
              + (hasPlan ? " · " + header.planText(plan)
                 : header.session.costText ? " · " + header.session.costText : "")
        font: Kirigami.Theme.smallFont
        opacity: 0.7

        QQC2.ToolTip.text: header.usageTooltip(plan, hasPlan)
        QQC2.ToolTip.visible: usageHover.hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        HoverHandler {
            id: usageHover
        }
    }

    // The prompt cache's minutes (item 60), here when the pixel people, which
    // show it for every tab, are hidden.
    QQC2.Label {
        id: cacheLabel
        objectName: "cacheLabel"
        property double now: Date.now()
        // (Read again on its clock, and at the time of a change.)
        readonly property var cache: header.config.showPixelPeople === false
            ? Utils.cacheState(header.session.promptCache, Math.max(now, Date.now()), header.session.compactBeforeCold, i18n) : null
        visible: cache !== null && header.roomy && header.session.contextSize > 0
        text: !cache ? "" : cache.tone === "cold" ? i18n("cache cold")
            : cache.tone === "cooling" ? i18np("cold in 1 min", "cold in %1 min", cache.minutes)
            : i18n("cache %1 min", cache.minutes)
        color: Utils.cacheColor(cache ? cache.tone : "")
        font: Kirigami.Theme.smallFont

        Timer {
            interval: 20000
            repeat: true
            running: header.config.showPixelPeople === false
            triggeredOnStart: true
            onTriggered: cacheLabel.now = Date.now()
        }
        QQC2.ToolTip.text: cacheLabel.cache ? cacheLabel.cache.lines.join("\n") : ""
        QQC2.ToolTip.visible: cacheHover.hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        HoverHandler {
            id: cacheHover
        }
    }

    // Phone access: who is connected, or why nobody can be.
    QQC2.ToolButton {
        id: phoneButton
        readonly property var devices: header.phoneHost ? header.phoneHost.devices : []
        readonly property bool listening: !!header.phoneHost && header.phoneHost.listening
        visible: !!header.phoneHost && header.phoneHost.enabled
        icon.name: listening ? "smartphone" : "dialog-warning"
        opacity: devices.length > 0 || !listening ? 1 : 0.5
        text: devices.join(", ")
        display: header.roomy && devices.length > 0 ? QQC2.AbstractButton.TextBesideIcon : QQC2.AbstractButton.IconOnly
        onClicked: header.configureRequested()

        QQC2.ToolTip.text: (devices.length > 0 ? i18n("On the phone too: %1", devices.join(", ")) + "\n" : "")
                          + (header.phoneHost ? header.phoneHost.status : "")
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
    }

    QQC2.ToolButton {
        id: folderButton
        icon.name: "folder"
        text: FileUtils.fileName(header.session.workingDirectory)
        display: header.roomy ? QQC2.AbstractButton.TextBesideIcon : QQC2.AbstractButton.IconOnly
        Layout.maximumWidth: Kirigami.Units.gridUnit * 12

        QQC2.ToolTip.text: i18n("Project folder: %1", FileUtils.displayPath(header.session.workingDirectory))
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

        onClicked: folderMenu.popup(folderButton, 0, folderButton.height)

        QQC2.Menu {
            id: folderMenu

            Instantiator {
                model: [].concat(header.config.recentDirectories || []).filter(p => p && p !== header.session.workingDirectory)
                delegate: QQC2.MenuItem {
                    required property string modelData
                    text: FileUtils.displayPath(modelData)
                    icon.name: "folder"
                    onTriggered: {
                        folderMenu.close(); // first: the change replaces this item (see Preview's new-tab menu)
                        header.folderChosen(modelData);
                    }
                }
                onObjectAdded: (index, object) => folderMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => folderMenu.removeItem(object)
            }

            QQC2.MenuSeparator {}

            QQC2.MenuItem {
                text: i18n("Choose Folder…")
                icon.name: "document-open-folder"
                onTriggered: folderDialog.open()
            }
            QQC2.MenuItem {
                text: i18n("Open in File Manager")
                icon.name: "system-file-manager"
                onTriggered: FileUtils.openExternally(header.session.workingDirectory)
            }
        }
    }

    QQC2.ToolButton {
        icon.name: "list-add"
        text: i18n("New Chat")
        display: QQC2.AbstractButton.IconOnly
        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        onClicked: header.session.newSession()
    }

    QQC2.ToolButton {
        icon.name: "view-history"
        text: i18n("Chat History")
        display: QQC2.AbstractButton.IconOnly
        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        onClicked: header.historyRequested()
    }

    QQC2.ToolButton {
        icon.name: header.sidePanelOpen ? "sidebar-collapse-right" : "sidebar-expand-right"
        text: header.sidePanelOpen ? i18n("Hide Files Panel") : i18n("Show Files Panel")
        display: QQC2.AbstractButton.IconOnly
        QQC2.ToolTip.text: text
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        onClicked: header.toggleSidePanel()
    }

    QQC2.ToolButton {
        id: moreButton
        icon.name: "overflow-menu"
        text: i18n("More")
        display: QQC2.AbstractButton.IconOnly
        Layout.rightMargin: Kirigami.Units.smallSpacing
        onClicked: moreMenu.popup(moreButton, 0, moreButton.height)

        QQC2.Menu {
            id: moreMenu

            QQC2.MenuItem {
                text: header.session.running ? i18n("Restart Agent") : i18n("Start Agent")
                icon.name: header.session.running ? "view-refresh" : "media-playback-start"
                onTriggered: header.session.running ? header.session.restart() : header.session.start()
            }
            QQC2.MenuItem {
                text: i18n("Stop Agent")
                icon.name: "media-playback-stop"
                enabled: header.session.running
                onTriggered: header.session.stop()
            }
            QQC2.MenuItem {
                text: i18n("Copy Conversation")
                icon.name: "edit-copy"
                enabled: header.session.chat.count > 0
                onTriggered: FileUtils.copyToClipboard(header.session.chat.transcript())
            }
            // The user's switch for this chat's diagnostic log; the chat
            // says where it is, and the agent is told.
            QQC2.MenuItem {
                text: header.session.diagnosticLog ? i18n("Stop the Diagnostic Log") : i18n("Start a Diagnostic Log")
                icon.name: header.session.diagnosticLog ? "process-stop" : "media-record"
                onTriggered: header.session.diagnosticLog = !header.session.diagnosticLog
            }
            QQC2.MenuItem {
                text: i18n("Always allowed here…")
                icon.name: "security-high"
                onTriggered: allowedDialog.open()
            }
            QQC2.MenuItem {
                visible: header.restartHere
                height: visible ? implicitHeight : 0 // a menu keeps room for hidden items
                enabled: visible && !header.chatTabs.restarting()
                text: i18n("Restart Plasma LLM in 5 Minutes")
                icon.name: "chronometer"
                onTriggered: header.chatTabs.restart(5)
            }
            QQC2.MenuItem {
                visible: header.restartHere
                height: visible ? implicitHeight : 0
                enabled: visible && !header.chatTabs.restarting()
                text: i18n("Restart Plasma LLM in 1 Minute")
                icon.name: "chronometer"
                onTriggered: header.chatTabs.restart(1)
            }
            QQC2.MenuSeparator {}
            QQC2.MenuItem {
                text: i18n("Configure…")
                icon.name: "configure"
                onTriggered: header.configureRequested()
            }
        }
    }

    Kirigami.Dialog {
        id: allowedDialog
        // Sized against the window, not the header bar it's declared in, which
        // left no height for its list.
        parent: QQC2.Overlay.overlay
        title: i18n("Always allowed here")
        standardButtons: Kirigami.Dialog.Close
        preferredWidth: Kirigami.Units.gridUnit * 24
        padding: Kirigami.Units.largeSpacing

        readonly property var chatRules: {
            void allowRules.revision;
            return allowRules.rulesForChat(allowRules.session.sessionId);
        }
        readonly property var projectRules: {
            void allowRules.revision;
            return allowRules.rulesForProject(allowRules.session.projectDir, allowRules.session.agentId);
        }

        ColumnLayout {
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                visible: allowedDialog.chatRules.length === 0 && allowedDialog.projectRules.length === 0
                text: i18n("Nothing is always allowed here yet.")
                opacity: 0.7
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            QQC2.Label {
                visible: allowedDialog.chatRules.length > 0
                text: i18n("In this chat")
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }

            Repeater {
                model: allowedDialog.chatRules
                delegate: RowLayout {
                    id: chatRuleRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: chatRuleRow.modelData.label
                        font: Kirigami.Theme.fixedWidthFont
                        elide: Text.ElideMiddle
                    }
                    QQC2.Button {
                        icon.name: "edit-delete"
                        text: i18n("Remove")
                        onClicked: allowRules.removeChat(allowRules.session.sessionId, chatRuleRow.modelData.key)
                    }
                }
            }

            QQC2.Label {
                visible: allowedDialog.projectRules.length > 0
                text: i18n("In this project (%1)", allowRules.session.agentName || allowRules.session.agentId)
                font.weight: Font.DemiBold
                Layout.fillWidth: true
                Layout.topMargin: allowedDialog.chatRules.length > 0 ? Kirigami.Units.smallSpacing : 0
            }

            Repeater {
                model: allowedDialog.projectRules
                delegate: RowLayout {
                    id: projectRuleRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: projectRuleRow.modelData.label
                        font: Kirigami.Theme.fixedWidthFont
                        elide: Text.ElideMiddle
                    }
                    QQC2.Button {
                        icon.name: "edit-delete"
                        text: i18n("Remove")
                        onClicked: allowRules.removeProject(allowRules.session.projectDir, allowRules.session.agentId, projectRuleRow.modelData.key)
                    }
                }
            }
        }
    }

    Dialogs.FolderDialog {
        id: folderDialog
        title: i18n("Choose the project folder")
        currentFolder: FileUtils.fileUrl(header.session.workingDirectory)
        onAccepted: header.folderChosen(FileUtils.localPath(selectedFolder))
    }
}
