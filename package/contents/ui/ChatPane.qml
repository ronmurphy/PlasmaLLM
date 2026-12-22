import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

Item {
    id: pane

    required property AgentSession session
    required property var config
    // The window's tabs (see FullRepresentation.chatTabs), for the pixel people; null without tabs.
    property var chatTabs: null

    signal openFileRequested(string path, int line)
    signal openTextRequested(string title, string text, string language)
    signal showPlanRequested()
    signal configureRequested()

    function addAttachment(path) {
        composer.addAttachment(path);
    }
    function focusInput() {
        composer.focusInput();
    }

    // Strips slide in and out (the "Show animations" setting; KDE's
    // "Instant" animation speed, which puts Kirigami's lengths at 0, too).
    readonly property bool motion: config.showAnimations !== false && Kirigami.Units.longDuration > 0

    // Rows just added to the chat, which ease in when they are drawn: not a
    // reopened chat's rows (added while it replays), nor rows drawn again
    // when scrolling back (each eases in once). Decided when a row is added:
    // a reopened chat's rows are drawn at once when it is shown.
    property var newRows: ({})
    // Tool cards opened or closed by hand, so they stay so when the list
    // remakes their rows (see ToolCallCard.openState).
    property var openCards: ({})

    readonly property var planEntries: session.planEntries
    readonly property int planDone: planEntries.filter(e => e.status === "completed").length
    readonly property var planCurrent: planEntries.find(e => e.status === "in_progress") || null
    // A finished plan shows ("All done") during the turn that finished it, not
    // again in every later turn.
    property bool planChangedThisTurn: false

    Connections {
        target: pane.session
        function onPromptSent() {
            pane.planChangedThisTurn = false;
        }
        function onPlanChanged() {
            pane.planChangedThisTurn = !pane.session.replaying;
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Kirigami.Units.smallSpacing

        Banner {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing
            shown: pane.session.status === AgentSession.AuthRequired
            animate: pane.motion
            fromTop: true
            type: "warning"
            text: pane.session.authMethods.length > 0
                  ? i18n("%1. Pick a sign-in method (it opens in a terminal), finish the login, then press Retry.", pane.session.statusMessage)
                  : i18n("%1. Run “claude” in a terminal and log in with /login, then press Retry.", pane.session.statusMessage)

            Repeater {
                model: pane.session.authMethods
                delegate: QQC2.Button {
                    required property var modelData
                    text: modelData.name
                    icon.name: modelData.type === "terminal" ? "utilities-terminal" : "dialog-password"
                    QQC2.ToolTip.text: modelData.description || ""
                    QQC2.ToolTip.visible: hovered && (modelData.description || "").length > 0
                    onClicked: modelData.type === "terminal" ? pane.session.runTerminalLogin(modelData.id)
                                                             : pane.session.authenticate(modelData.id)
                }
            }
            QQC2.Button {
                text: i18n("Retry")
                icon.name: "view-refresh"
                onClicked: pane.session.retry()
            }
        }

        Banner {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing
            shown: pane.session.status === AgentSession.Error
            animate: pane.motion
            fromTop: true
            type: "error"
            text: pane.session.statusMessage

            QQC2.Button {
                text: i18n("Retry")
                icon.name: "view-refresh"
                onClicked: pane.session.retry()
            }
            QQC2.Button {
                text: i18n("Settings…")
                icon.name: "configure"
                onClicked: pane.configureRequested()
            }
        }

        QQC2.ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
            // Rows are as wide as with the scrollbar, also without it, so its
            // coming and going can't change their height (and so whether it is
            // needed): at the edge, that looped.
            readonly property real scrollBarRoom: QQC2.ScrollBar.vertical ? QQC2.ScrollBar.vertical.implicitWidth : 0

            ListView {
                id: messages

                property bool stickToEnd: true
                property bool autoScrolling: false

                // While a saved chat is replayed the list stays detached, so the
                // history isn't drawn (and scrolled to) one message at a time;
                // it is shown once, at its end, when the replay is done.
                // Nor before the list has a size: a tab that was never in front
                // has none, and rows laid out at no width are thousands of
                // pixels tall.
                model: pane.session.replaying || !hasSize ? null : pane.session.chat
                property bool hasSize: false
                function checkSize() {
                    // A hidden tab is 0×0, but its list still gets a few pixels of width.
                    if (!hasSize && height > 0 && scroll.width - scroll.scrollBarRoom - leftMargin - rightMargin > 0) {
                        hasSize = true;
                    }
                }
                onWidthChanged: checkSize()
                onModelChanged: if (model) {
                    stickToEnd = true;
                    Qt.callLater(scrollToEnd);
                }
                clip: true
                spacing: Kirigami.Units.largeSpacing
                topMargin: Kirigami.Units.largeSpacing
                bottomMargin: Kirigami.Units.largeSpacing
                leftMargin: Kirigami.Units.largeSpacing
                rightMargin: Kirigami.Units.largeSpacing
                boundsBehavior: Flickable.StopAtBounds
                cacheBuffer: 4000
                reuseItems: false

                delegate: MessageDelegate {
                    width: scroll.width - scroll.scrollBarRoom - ListView.view.leftMargin - ListView.view.rightMargin
                    session: pane.session
                    showThinking: pane.config.showThinking
                    showNotes: pane.config.showAgentNotes === true
                    cardStates: pane.openCards
                    onOpenFileRequested: (path, line) => pane.openFileRequested(path, line)
                    onOpenTextRequested: (title, text, language) => pane.openTextRequested(title, text, language)
                    Component.onCompleted: {
                        if (pane.newRows[index]) {
                            delete pane.newRows[index];
                            // Not when it is first drawn much later (scrolled to).
                            if (timestamp && Date.now() - timestamp.getTime() < 2000) {
                                introduce();
                            }
                        }
                    }
                }

                footer: Item {
                    width: ListView.view.width - ListView.view.leftMargin - ListView.view.rightMargin
                    height: pane.session.busy ? workingRow.implicitHeight + Kirigami.Units.largeSpacing : 0
                    visible: pane.session.busy
                    RowLayout {
                        id: workingRow
                        anchors.bottom: parent.bottom
                        spacing: Kirigami.Units.smallSpacing
                        QQC2.BusyIndicator {
                            implicitWidth: Kirigami.Units.iconSizes.smallMedium
                            implicitHeight: implicitWidth
                            running: parent.visible
                        }
                        QQC2.Label {
                            text: pane.session.pendingPermissionCount > 0 ? i18n("Waiting for your approval…") : pane.session.statusMessage
                            opacity: 0.7
                        }
                    }
                }

                function scrollToEnd() {
                    autoScrolling = true;
                    positionViewAtEnd();
                    autoScrolling = false;
                }

                // Follow new output while the view is at the bottom; stop following
                // when the user scrolls up, resume when they scroll back down.
                //
                // ListView also moves contentY itself when delegates above change
                // height (e.g. a tool card collapsing). Such moves come in the same
                // layout pass as a contentHeight change, so an upward move only
                // counts as the user's once that pass is over and the height held.
                property real lastContentY: 0
                property bool heightChangedThisPass: false

                function isNearEnd() {
                    // The content starts at originY, not 0, once ListView has
                    // estimated the heights of rows it hasn't made.
                    return originY + contentHeight + bottomMargin - (contentY + height) < Kirigami.Units.gridUnit * 3;
                }
                function checkScrolledAway() {
                    if (!heightChangedThisPass && !isNearEnd()) {
                        stickToEnd = false;
                    }
                }
                function endLayoutPass() {
                    heightChangedThisPass = false;
                }

                onContentYChanged: {
                    if (!autoScrolling) {
                        if (isNearEnd()) {
                            stickToEnd = true;
                        } else if (contentY < lastContentY - 1 && !heightChangedThisPass) {
                            Qt.callLater(checkScrolledAway);
                        }
                    }
                    lastContentY = contentY;
                }
                onContentHeightChanged: {
                    heightChangedThisPass = true;
                    Qt.callLater(endLayoutPass); // runs after any pending checkScrolledAway
                    if (stickToEnd) {
                        Qt.callLater(scrollToEnd);
                    }
                }
                onCountChanged: if (stickToEnd) Qt.callLater(scrollToEnd)
                // A strip appearing below makes the chat shorter: keep its end in
                // view (every frame while the strip slides in).
                onHeightChanged: {
                    checkSize();
                    if (stickToEnd && count > 0) {
                        scrollToEnd();
                    }
                }

                Connections {
                    target: pane.session.chat
                    function onRowsInserted(parent, first, last) {
                        if (pane.motion && !pane.session.replaying) {
                            for (let i = first; i <= last; ++i) {
                                pane.newRows[i] = true;
                            }
                        }
                    }
                    function onModelReset() {
                        pane.newRows = {}; // a new chat
                        pane.openCards = {};
                    }
                }
                Connections {
                    target: pane.session
                    function onReplayingChanged() {
                        // A reopened chat starts at its end.
                        messages.stickToEnd = true;
                        Qt.callLater(messages.scrollToEnd);
                    }
                }

                Kirigami.PlaceholderMessage {
                    anchors.centerIn: parent
                    width: parent.width - Kirigami.Units.gridUnit * 4
                    visible: messages.count === 0
                    readonly property bool opening: pane.session.replaying
                    icon.name: opening ? "view-history" : "dialog-messages"
                    text: opening ? i18n("Opening chat…")
                        : pane.session.status === AgentSession.Stopped ? i18n("The agent is not running")
                        : i18n("What should we work on?")
                    explanation: opening ? i18np("%1 message or tool call so far", "%1 messages and tool calls so far", pane.session.chat.count) : i18n("The agent works in %1. It can read and edit files and run commands; you approve actions as they come up. Drop files here to attach them.",
                                                     FileUtils.displayPath(pane.session.workingDirectory))
                    helpfulAction: pane.session.status === AgentSession.Stopped ? startAction : null

                    Kirigami.Action {
                        id: startAction
                        text: i18n("Start Agent")
                        icon.name: "media-playback-start"
                        onTriggered: pane.session.start()
                    }
                }
            }
        }

        // Suggestions for an empty chat.
        Flow {
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            spacing: Kirigami.Units.smallSpacing
            visible: messages.count === 0 && pane.session.status !== AgentSession.Stopped && !pane.session.replaying

            Repeater {
                model: [
                    i18n("Give me an overview of this project"),
                    i18n("Find and fix a bug in this code"),
                    i18n("Run the tests and summarize the results"),
                ]
                delegate: QQC2.Button {
                    required property string modelData
                    text: modelData
                    flat: true
                    icon.name: "dialog-messages"
                    onClicked: composer.setText(modelData)
                }
            }
        }

        // Plan progress strip: what the agent is working on, "3 of 5", and
        // the current step. Shown while a plan is unfinished, or during the
        // turn that finishes it; a click opens the Plan tab.
        Rectangle {
            id: planStrip
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            // Slides up from the message box and back down, like the banners.
            readonly property bool shown: pane.planEntries.length > 0
                     && (pane.planDone < pane.planEntries.length || (pane.session.busy && pane.planChangedThisTurn))
            implicitHeight: planRow.implicitHeight + Kirigami.Units.smallSpacing * 2
            Layout.preferredHeight: shown ? implicitHeight : 0
            Behavior on Layout.preferredHeight {
                enabled: pane.motion
                NumberAnimation { duration: 250; easing.type: Easing.OutCubic }
            }
            opacity: shown ? 1 : 0
            Behavior on opacity {
                enabled: pane.motion
                NumberAnimation { duration: 250 }
            }
            visible: Layout.preferredHeight > 0.5
            clip: true
            radius: Kirigami.Units.cornerRadius
            color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.05)

            readonly property bool allDone: pane.planDone === pane.planEntries.length

            RowLayout {
                id: planRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: Kirigami.Units.smallSpacing
                spacing: Kirigami.Units.smallSpacing

                Kirigami.Icon {
                    source: planStrip.allDone ? "emblem-ok-symbolic" : "format-list-ordered"
                    color: planStrip.allDone ? Kirigami.Theme.positiveTextColor : Kirigami.Theme.textColor
                    isMask: planStrip.allDone
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                }
                QQC2.Label {
                    Layout.maximumWidth: planRow.width * 0.4
                    visible: pane.session.planTitle.length > 0
                    text: pane.session.planTitle
                    elide: Text.ElideRight
                    font.weight: Font.DemiBold
                }
                QQC2.Label {
                    text: i18n("%1 of %2", Math.min(pane.planDone + (planStrip.allDone ? 0 : 1), pane.planEntries.length), pane.planEntries.length)
                    font.weight: pane.session.planTitle.length > 0 ? Font.Normal : Font.DemiBold
                    opacity: pane.session.planTitle.length > 0 ? 0.8 : 1
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: planStrip.allDone ? i18n("All done") : (pane.planCurrent ? pane.planCurrent.content : "")
                    elide: Text.ElideRight
                    opacity: 0.8
                }
                QQC2.ProgressBar {
                    Layout.preferredWidth: Kirigami.Units.gridUnit * 5
                    from: 0
                    to: Math.max(1, pane.planEntries.length)
                    value: pane.planDone
                }
            }
            TapHandler {
                onTapped: pane.showPlanRequested()
            }
            HoverHandler {
                id: planHover
                cursorShape: Qt.PointingHandCursor
            }
            QQC2.ToolTip.text: i18n("Show the agent's plan")
            QQC2.ToolTip.visible: planHover.hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }

        // The agent using the tablet (phone access's tablet tools): from its
        // first tablet call in a turn to the turn's end. Stop ends the turn,
        // and with it the call on the tablet.
        Banner {
            id: tabletStrip
            readonly property var phone: pane.session.phoneHost
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            shown: !!phone && phone.session === pane.session && pane.session.busy && phone.tabletCallsThisTurn > 0
            animate: pane.motion
            type: "info"
            iconName: "tablet"
            text: !phone ? ""
                : phone.tabletCall ? i18n("The agent is using the tablet: %1 (%2 of %3 calls in this turn)", phone.tabletCall,
                                          phone.tabletCallsThisTurn, phone.tabletCallsPerTurn)
                : i18n("The agent is using the tablet (%1 of %2 calls in this turn)", phone.tabletCallsThisTurn, phone.tabletCallsPerTurn)

            QQC2.Button {
                text: i18n("Stop")
                icon.name: "media-playback-stop"
                onClicked: pane.session.cancel()
                QQC2.ToolTip.text: i18n("Stop the agent's turn, and its call on the tablet")
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
        }

        // The agent's suggested switch of model (TASKLIST item 68, the
        // user's sketch A): its card's choices kept in view while it waits,
        // since a long reply pushes the card up out of sight.
        Banner {
            id: switchStrip
            readonly property var pending: pane.session.pendingSwitch
            readonly property string phase: pending.state || ""
            // Not while the card's own buttons are in view: it would only
            // repeat them. Checked again as the chat scrolls or grows.
            readonly property bool cardInView: {
                const top = messages.contentY;
                const bottom = top + messages.height;
                const key = pending.key || "";
                if (key.length === 0 || messages.count < 0) {
                    return false;
                }
                const rows = messages.contentItem.children;
                for (let i = 0; i < rows.length; ++i) {
                    const row = rows[i];
                    if (row.kind === "switch" && row.requestKey === key && row.visible) {
                        const end = row.y + row.height; // where its buttons are
                        return end <= bottom && end - Kirigami.Units.gridUnit * 2 >= top;
                    }
                }
                return false;
            }
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            shown: phase.length > 0 && !cardInView
            animate: pane.motion
            type: "info"
            iconName: "view-refresh"
            text: phase === "ask"
                  ? ((switchStrip.pending.why || "").length > 0
                     ? i18n("%1 suggests going on with %2, after compacting. Why: %3", switchStrip.pending.agent || i18n("The agent"),
                            switchStrip.pending.target, switchStrip.pending.why)
                     : i18n("%1 suggests going on with %2, after compacting.", switchStrip.pending.agent || i18n("The agent"),
                            switchStrip.pending.target))
                : phase === "compacting" ? i18n("Compacting when the turn ends, then switching to %1.", switchStrip.pending.target)
                : phase === "waiting" ? i18n("Switches to %1 at the next compaction.", switchStrip.pending.target)
                : phase === "switching" ? i18n("Switching to %1…", switchStrip.pending.target)
                : ""

            QQC2.Button {
                visible: switchStrip.phase === "ask"
                text: i18n("Compact now and switch")
                highlighted: true
                onClicked: pane.session.answerModelSwitch(switchStrip.pending.key, "now")
            }
            QQC2.Button {
                visible: switchStrip.phase === "ask"
                text: i18n("Later")
                onClicked: pane.session.answerModelSwitch(switchStrip.pending.key, "later")
                QQC2.ToolTip.text: i18n("Switch at the next compaction")
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            QQC2.Button {
                visible: switchStrip.phase === "ask"
                text: i18n("Keep")
                onClicked: pane.session.answerModelSwitch(switchStrip.pending.key, "keep")
                QQC2.ToolTip.text: i18n("Keep %1", switchStrip.pending.current || "")
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            QQC2.Button {
                visible: switchStrip.phase === "waiting"
                text: i18n("Cancel")
                icon.name: "dialog-cancel"
                onClicked: pane.session.answerModelSwitch(switchStrip.pending.key, "keep")
            }
        }

        // The agent's wake_me: it ended its turn and waits to be woken.
        Banner {
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            shown: pane.session.wakeDescription.length > 0
            animate: pane.motion
            type: "info"
            text: i18n("The agent asked to be woken %1.", pane.session.wakeDescription)

            QQC2.Button {
                text: i18n("Wake Now")
                icon.name: "media-playback-start"
                onClicked: pane.session.wakeNow()
            }
            QQC2.Button {
                text: i18n("Cancel")
                icon.name: "dialog-cancel"
                onClicked: pane.session.cancelWake()
            }
        }

        // The tabs' agents as pixel people (DroidACP's), each posed by what it's doing.
        // Only in the tab in front: each strip has every tab's person, so one
        // in every tab made tabs × tabs people, all made again whenever a tab
        // opened or closed (54 tabs froze the window for half a minute).
        Loader {
            id: peopleLoader
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            visible: pane.config.showPixelPeople !== false
            active: visible && pane.visible
            sourceComponent: PeopleStrip {
                session: pane.session
                sessions: pane.session.phoneHost ? pane.session.phoneHost.tabSessions : []
                chatTabs: pane.chatTabs
                onMessageWanted: tabId => composer.messageTab(tabId)
                animated: pane.motion
                // "Pixel people only": they carry the tabs' names and a "+".
                named: pane.chatTabs !== null && pane.config.showTabBar === false
            }
        }

        Composer {
            id: composer
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.largeSpacing
            Layout.rightMargin: Kirigami.Units.largeSpacing
            Layout.bottomMargin: Kirigami.Units.largeSpacing
            session: pane.session
        }
    }

    QQC2.RoundButton {
        anchors.right: parent.right
        anchors.rightMargin: Kirigami.Units.gridUnit
        anchors.bottom: parent.bottom
        anchors.bottomMargin: composer.height + Kirigami.Units.gridUnit * 2
        visible: !messages.stickToEnd && messages.count > 0
        icon.name: "go-bottom"
        QQC2.ToolTip.text: i18n("Jump to latest")
        QQC2.ToolTip.visible: hovered
        onClicked: {
            messages.stickToEnd = true;
            messages.scrollToEnd();
        }
    }

    DropArea {
        id: dropArea
        anchors.fill: parent
        onEntered: drag => drag.accepted = drag.hasUrls
        onDropped: drop => {
            if (!drop.hasUrls) {
                return;
            }
            for (const url of drop.urls) {
                composer.addAttachment(FileUtils.localPath(url));
            }
            drop.accept(Qt.CopyAction);
            composer.focusInput();
        }
    }

    Rectangle {
        anchors.fill: parent
        anchors.margins: Kirigami.Units.smallSpacing
        visible: dropArea.containsDrag
        radius: Kirigami.Units.cornerRadius
        color: Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g, Kirigami.Theme.highlightColor.b, 0.15)
        border.width: 2
        border.color: Kirigami.Theme.highlightColor

        QQC2.Label {
            anchors.centerIn: parent
            text: i18n("Drop files to attach them")
            font.pointSize: Kirigami.Theme.defaultFont.pointSize * 1.3
        }
    }
}
