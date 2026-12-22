import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import QtQuick.Dialogs as Dialogs
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// Message box with attachments, slash-command completion, session mode/model
// pickers and Send / Stop.
ColumnLayout {
    id: composer

    required property AgentSession session
    property var attachments: []
    property int slashIndex: 0

    readonly property color base: Kirigami.Theme.textColor
    // The colour of a message sent while the agent works (MessageDelegate.qml).
    readonly property color duringTurn: "#9b59b6"

    // A waiting message taken back, to change it.
    Connections {
        target: composer.session
        function onWaitingTakenBack(text, files) {
            composer.setText(input.text.trim().length > 0 ? text + "\n\n" + input.text : text);
            for (const file of files) {
                composer.addAttachment(file);
            }
        }
    }

    function addAttachment(path) {
        if (!path || attachments.indexOf(path) !== -1) {
            return;
        }
        attachments = attachments.concat([path]);
    }
    function removeAttachment(path) {
        attachments = attachments.filter(p => p !== path);
    }
    function focusInput() {
        input.forceActiveFocus();
    }
    function setText(text) {
        input.text = text;
        input.cursorPosition = text.length;
        focusInput();
    }
    // /msg's chips (sketch F): the tabs this message goes to, typed
    // ("/msg name ") or picked (the list, the To button, a person's menu).
    // Names typed before the message's first word become chips; a word that
    // is no tab's, or a colon, ends them (namesDone).
    property var toTabs: []
    // Chips from typing "/msg …": more names typed become chips too, as in
    // step 1. Chips from a click (To…, a person's menu) leave the text
    // alone, so a message can start with a tab's name.
    property bool typedChips: false
    readonly property string typed: input.text // for tests
    property bool namesDone: false
    property int tabCount: 0
    function refreshTabCount() {
        tabCount = session.noteBoard ? session.tabsToMessage().length : 0;
    }
    Component.onCompleted: refreshTabCount()
    Connections {
        target: composer.session.noteBoard
        function onNotesChanged() {
            composer.refreshTabCount();
        }
    }
    function tabInfo(name) {
        return session.tabsToMessage().find(t => t.name === name) || ({ name: name, look: ({}), tabId: "" });
    }
    function addChip(name) {
        if (toTabs.indexOf(name) < 0) {
            toTabs = toTabs.concat([name]);
        }
        namesDone = false;
    }
    function removeChip(name) {
        toTabs = toTabs.filter(n => n !== name);
        if (toTabs.length === 0) {
            namesDone = false;
            typedChips = false;
        }
        focusInput();
    }
    // A person's "Send a Message to …": that tab as a chip, the cursor in the box.
    function messageTab(tabId) {
        const tab = session.tabsToMessage().find(t => t.tabId === tabId);
        if (tab) {
            addChip(tab.name);
            typedChips = false;
            focusInput();
        }
    }
    function absorbNames() {
        if (!session.noteBoard || namesDone) {
            return;
        }
        const text = input.text;
        const command = /^\/msg\s+/.exec(text);
        if (toTabs.length === 0 ? !command : !typedChips) {
            return;
        }
        let rest = toTabs.length === 0 ? text.slice(command[0].length) : text;
        const names = session.tabsToMessage().map(t => t.name).sort((a, b) => b.length - a.length);
        const found = [];
        for (;;) {
            const trimmed = rest.replace(/^[\s,]+/, "");
            const lower = trimmed.toLowerCase();
            const name = names.find(n => lower.startsWith(n.toLowerCase()) && trimmed.length > n.length && /[\s,:]/.test(trimmed[n.length]));
            if (!name) {
                break;
            }
            found.push(name);
            rest = trimmed.slice(name.length);
        }
        if (found.length === 0 && toTabs.length === 0) {
            return; // "/msg " and a name begun: the list offers them
        }
        let done = false;
        if (found.length > 0 || toTabs.length > 0) {
            const colon = /^[\s,]*:\s*/.exec(rest);
            if (colon) {
                rest = rest.slice(colon[0].length);
                done = true;
            } else if (found.length > 0) {
                rest = rest.replace(/^[\s,]+/, "");
            }
            // A word that is no tab's, ended by a space: the message has begun.
            if (/^\S+\s/.test(rest)) {
                done = true;
            }
        }
        for (const name of found) {
            addChip(name);
        }
        if (found.length > 0) {
            typedChips = true;
        }
        namesDone = done;
        if (rest !== text) {
            input.text = rest;
            input.cursorPosition = rest.length;
        }
    }
    function send() {
        // With chips: "/msg a, b: message", the command step 1 reads (a
        // command typed in full goes as typed).
        if (toTabs.length > 0 && !/^\/(all|msg)(?:\s|$)/.test(input.text)) {
            if (input.text.trim().length === 0 && attachments.length === 0) {
                return;
            }
            if (session.sendToTabs("/msg " + toTabs.join(", ") + ": " + input.text, attachments)) {
                input.text = "";
                attachments = [];
                toTabs = [];
                namesDone = false;
                typedChips = false;
            }
            return;
        }
        // "/restart [minutes | now | cancel]": the window's scheduled restart,
        // which tells every tab's agent first (Preview.qml's AdminRestart).
        const restart = appRestart ? /^\/restart(?:\s+(\S+))?\s*$/.exec(input.text) : null;
        if (restart) {
            session.requestAdminRestart((restart[1] || "").toLowerCase());
            input.text = "";
            return;
        }
        // "/clear", "/reset" or "/new": a new chat, as in Claude Code, whose
        // adapter from 0.119 refuses them ("would start a new conversation
        // that this session can't follow"). Sent as typed when it offers them.
        if (/^\/(clear|reset|new)\s*$/.test(input.text) && attachments.length === 0 && !session.busy
                && session.agentId === "claude-acp"
                && !session.availableCommands.some(c => ["clear", "reset", "new"].indexOf(c.name) >= 0)) {
            session.newSession();
            input.text = "";
            return;
        }
        // "/all …": to every tab's agent, even while this one works (it gets
        // it when its turn ends).
        // "/all message" to every tab's agent, "/msg plasmaLLM DroidACP
        // message" to those named (AgentSession::sendToTabs, which also
        // says in the chat who got it).
        if (/^\/(all|msg)(?:\s|$)/.test(input.text)) {
            if (session.sendToTabs(input.text, attachments)) {
                input.text = "";
                attachments = [];
                toTabs = [];
                namesDone = false;
            }
            return;
        }
        // While the agent works it goes into its turn, or waits for the
        // turn to end (AgentSession.sendPrompt).
        const text = input.text;
        if (text.trim().length === 0 && attachments.length === 0) {
            return;
        }
        if (session.sendPrompt(text, attachments)) {
            input.text = "";
            attachments = [];
        }
    }
    function applySlash(command) {
        // A tab picked after "/msg " or among the chips becomes a chip, in
        // place of the word begun.
        if (command.tab) {
            if (input.text.startsWith("/msg")) {
                typedChips = true;
            }
            addChip(command.name);
            setText(input.text.startsWith("/msg") ? "" : input.text.replace(/[^\s,]*$/, ""));
            return;
        }
        setText("/" + command.name + " ");
    }

    readonly property string slashQuery: input.text.startsWith("/") && !/\s/.test(input.text) ? input.text.slice(1).toLowerCase() : ""
    // Plasma LLM's own command, in the window (where the tabs are), with the agent's.
    readonly property bool appRestart: session.noteBoard !== null && session.canRestartApp
    readonly property var appCommands: (session.noteBoard ? [{ name: "all", description: i18n("Send this message to every tab's agent"), hint: "" },
                                                             { name: "msg", description: i18n("Send this message to the tabs you name"), hint: i18n("tab names, then the message") }] : [])
        .concat(appRestart ? [{ name: "restart", description: i18n("Restart Plasma LLM in 5 minutes, telling the agents first (or give minutes, “now” or “cancel”)"), hint: "" }] : [])
    // After "/msg ", the tabs not named yet, while names are typed: a name
    // counts once a space follows it (the longest first, as
    // AgentSession::sendToTabsCommand reads them); a word that is no
    // tab's, or a colon, starts the message.
    readonly property var tabMatches: {
        if (toTabs.length > 0) {
            if (!typedChips || namesDone || input.text.length === 0 || /\s/.test(input.text)) {
                return [];
            }
            const begun = input.text.toLowerCase();
            return session.tabsToMessage().filter(t => toTabs.indexOf(t.name) < 0 && t.name.toLowerCase().startsWith(begun))
                .map(t => ({ tab: true, name: t.name, look: t.look, tabId: t.tabId,
                             description: t.working ? i18n("working: gets it when its turn ends") : i18n("idle"), hint: "" }));
        }
        const msg = session.noteBoard ? /^\/msg\s+([\s\S]*)$/.exec(input.text) : null;
        if (!msg) {
            return [];
        }
        const tabs = session.tabsToMessage();
        const longest = tabs.map(t => t.name).sort((a, b) => b.length - a.length);
        const named = [];
        let rest = msg[1];
        for (;;) {
            rest = rest.replace(/^[\s,]+/, "");
            const lower = rest.toLowerCase();
            const found = longest.find(n => lower.startsWith(n.toLowerCase()) && rest.length > n.length && /[\s,]/.test(rest[n.length]));
            if (!found) {
                break;
            }
            named.push(found);
            rest = rest.slice(found.length);
        }
        if (/[\s:]/.test(rest)) {
            return [];
        }
        const begun = rest.toLowerCase();
        return tabs.filter(t => named.indexOf(t.name) < 0 && t.name.toLowerCase().startsWith(begun))
            .map(t => ({ tab: true, name: t.name, look: t.look, tabId: t.tabId,
                         description: t.working ? i18n("working: gets it when its turn ends") : i18n("idle"), hint: "" }));
    }
    readonly property var slashMatches: tabMatches.length > 0 ? tabMatches
                                        : input.text.startsWith("/") && !/\s/.test(input.text)
                                        ? appCommands.concat(session.availableCommands).filter(c => c.name.toLowerCase().startsWith(slashQuery)).slice(0, 8)
                                        : []
    onSlashMatchesChanged: slashIndex = 0
    onSlashIndexChanged: suggestions.positionViewAtIndex(slashIndex, ListView.Contain)

    readonly property var modeOption: session.configOptions.find(o => o.category === "mode" && o.type === "select") || null
    readonly property var modelOption: session.configOptions.find(o => o.category === "model" && o.type === "select") || null
    readonly property var extraOptions: session.configOptions.filter(o => o.id !== (modeOption ? modeOption.id : "")
                                                                          && o.id !== (modelOption ? modelOption.id : ""))

    spacing: Kirigami.Units.smallSpacing

    // Slash-command suggestions.
    Rectangle {
        Layout.fillWidth: true
        visible: composer.slashMatches.length > 0
        // Many tabs scroll, the box no taller than about six of them.
        implicitHeight: Math.min(suggestions.contentHeight, Kirigami.Units.gridUnit * 15) + Kirigami.Units.smallSpacing * 2
        radius: Kirigami.Units.cornerRadius
        color: Kirigami.Theme.backgroundColor
        border.width: 1
        border.color: Qt.rgba(composer.base.r, composer.base.g, composer.base.b, 0.2)

        ListView {
            id: suggestions
            anchors.fill: parent
            anchors.margins: Kirigami.Units.smallSpacing
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: composer.slashMatches
            QQC2.ScrollBar.vertical: QQC2.ScrollBar {
                id: suggestionsBar
                policy: suggestions.contentHeight > suggestions.height ? QQC2.ScrollBar.AlwaysOn : QQC2.ScrollBar.AlwaysOff
            }
            delegate: QQC2.ItemDelegate {
                required property var modelData
                required property int index
                width: suggestions.width - (suggestionsBar.policy === QQC2.ScrollBar.AlwaysOn ? suggestionsBar.width : 0)
                highlighted: index === composer.slashIndex
                onClicked: composer.applySlash(modelData)
                contentItem: RowLayout {
                    spacing: Kirigami.Units.largeSpacing
                    // A tab after /msg: its pixel person's head, two screen
                    // pixels to each of its own (the whole person is too
                    // small to tell apart in a row).
                    PixelPerson {
                        visible: !!modelData.tab
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 36
                        look: modelData.look || ({})
                        personId: modelData.tabId || ""
                        headOnly: true
                    }
                    QQC2.Label {
                        text: (modelData.tab ? "" : "/") + modelData.name
                        font.weight: Font.DemiBold
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: modelData.description + (modelData.hint ? "  · " + modelData.hint : "")
                        elide: Text.ElideRight
                        opacity: 0.7
                    }
                }
            }
        }
    }

    Flow {
        Layout.fillWidth: true
        spacing: Kirigami.Units.smallSpacing
        visible: composer.attachments.length > 0

        Repeater {
            model: composer.attachments
            delegate: AttachmentChip {
                required property string modelData
                path: modelData
                removable: true
                onRemoveClicked: composer.removeAttachment(modelData)
            }
        }
    }

    // Messages sent while the agent works that wait for its turn to end
    // (its adapter can't take them during the turn, or a command).
    Repeater {
        model: composer.session.waitingMessages
        delegate: Rectangle {
            id: waitingRow
            required property var modelData
            Layout.fillWidth: true
            implicitHeight: waitingLine.implicitHeight + Kirigami.Units.smallSpacing * 2
            radius: Kirigami.Units.cornerRadius
            color: Qt.rgba(composer.duringTurn.r, composer.duringTurn.g, composer.duringTurn.b, 0.10)
            border.width: 1
            border.color: Qt.rgba(composer.duringTurn.r, composer.duringTurn.g, composer.duringTurn.b, 0.30)

            RowLayout {
                id: waitingLine
                anchors.fill: parent
                anchors.leftMargin: Kirigami.Units.largeSpacing
                anchors.rightMargin: Kirigami.Units.smallSpacing
                spacing: Kirigami.Units.smallSpacing

                Kirigami.Icon {
                    source: "chronometer"
                    implicitWidth: Kirigami.Units.iconSizes.small
                    implicitHeight: Kirigami.Units.iconSizes.small
                    opacity: 0.7
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: i18n("Waiting for the turn to end: %1", (waitingRow.modelData.text.trim().replace(/\s+/g, " ")
                                + (waitingRow.modelData.files.length > 0 ? "  (" + waitingRow.modelData.files.join(", ") + ")" : "")))
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }
                QQC2.ToolButton {
                    icon.name: "document-edit"
                    text: i18n("Change")
                    display: QQC2.AbstractButton.IconOnly
                    QQC2.ToolTip.text: i18n("Take it back into the message box to change it")
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    onClicked: composer.session.takeBackWaiting(waitingRow.modelData.id)
                }
                QQC2.ToolButton {
                    icon.name: "edit-delete-remove"
                    text: i18n("Don't send")
                    display: QQC2.AbstractButton.IconOnly
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    onClicked: composer.session.dropWaiting(waitingRow.modelData.id)
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: frame.implicitHeight + Kirigami.Units.smallSpacing * 2
        radius: Kirigami.Units.cornerRadius
        color: Qt.rgba(composer.base.r, composer.base.g, composer.base.b, 0.04)
        border.width: 1
        border.color: input.activeFocus ? Kirigami.Theme.highlightColor : Qt.rgba(composer.base.r, composer.base.g, composer.base.b, 0.2)

        ColumnLayout {
            id: frame
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Kirigami.Units.smallSpacing
            spacing: Kirigami.Units.smallSpacing

            // /msg's chips: who this message goes to, each with × to take it out.
            Flow {
                objectName: "toChips"
                Layout.fillWidth: true
                visible: composer.toTabs.length > 0
                spacing: Kirigami.Units.smallSpacing

                QQC2.Label {
                    height: 36 + 2
                    verticalAlignment: Text.AlignVCenter
                    text: i18n("To:")
                    opacity: 0.7
                }
                Repeater {
                    model: composer.toTabs
                    delegate: Rectangle {
                        id: chip
                        required property string modelData
                        readonly property var tab: composer.tabInfo(modelData)
                        width: chipRow.implicitWidth + Kirigami.Units.smallSpacing * 3
                        height: 36 + 2
                        radius: height / 2
                        color: Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g, Kirigami.Theme.highlightColor.b, 0.15)
                        border.width: 1
                        border.color: Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g, Kirigami.Theme.highlightColor.b, 0.6)

                        RowLayout {
                            id: chipRow
                            anchors.centerIn: parent
                            spacing: Kirigami.Units.smallSpacing
                            PixelPerson {
                                Layout.preferredWidth: 40
                                Layout.preferredHeight: 36
                                look: chip.tab.look || ({})
                                personId: chip.tab.tabId || ""
                                headOnly: true
                            }
                            QQC2.Label {
                                text: chip.modelData
                                font.weight: Font.DemiBold
                            }
                            QQC2.ToolButton {
                                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                                Layout.preferredHeight: Kirigami.Units.iconSizes.small
                                padding: 0
                                icon.name: "window-close"
                                icon.width: Kirigami.Units.iconSizes.small
                                icon.height: Kirigami.Units.iconSizes.small
                                display: QQC2.AbstractButton.IconOnly
                                text: i18n("Don't send it to %1", chip.modelData)
                                onClicked: composer.removeChip(chip.modelData)
                                QQC2.ToolTip.text: text
                                QQC2.ToolTip.visible: hovered
                                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                            }
                        }
                    }
                }
            }

            QQC2.ScrollView {
                Layout.fillWidth: true
                QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
                Layout.preferredHeight: Math.min(Math.max(input.implicitHeight, Kirigami.Units.gridUnit * 2.5), Kirigami.Units.gridUnit * 10)

                QQC2.TextArea {
                    id: input
                    // Named after the project: with several open, which agent this is.
                    readonly property string fullHint: !composer.session.busy
                                     ? i18n("Ask the agent in %1…  (/ for commands · Enter to send · Shift+Enter for a new line)",
                                            FileUtils.fileName(composer.session.workingDirectory))
                                     : composer.session.canSteer
                                     ? i18n("Tell the agent something while it works…  (Enter to send · Esc to stop)")
                                     : i18n("Write your next message…  (it's sent when the turn ends · Esc to stop)")
                    readonly property string shortHint: !composer.session.busy
                                     ? i18n("Ask the agent in %1…", FileUtils.fileName(composer.session.workingDirectory))
                                     : composer.session.canSteer ? i18n("Tell the agent something while it works…")
                                     : i18n("Write your next message…")
                    // The keys' tips only when they fit: in a narrow chat they
                    // made the box's contents wider than the box. Measured
                    // against the box, whose width doesn't follow this text.
                    placeholderText: hintMetrics.advanceWidth <= frame.width - leftPadding - rightPadding ? fullHint : shortHint
                    TextMetrics {
                        id: hintMetrics
                        font: input.font
                        text: input.fullHint
                    }
                    wrapMode: TextEdit.Wrap
                    background: Item {}
                    onTextChanged: composer.absorbNames()
                    Keys.onPressed: event => {
                        const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter;
                        const shift = event.modifiers & Qt.ShiftModifier;
                        if (event.key === Qt.Key_Backspace && input.text.length === 0 && composer.toTabs.length > 0) {
                            composer.removeChip(composer.toTabs[composer.toTabs.length - 1]);
                            event.accepted = true;
                            return;
                        }
                        if (composer.slashMatches.length > 0) {
                            if (event.key === Qt.Key_Down) {
                                composer.slashIndex = (composer.slashIndex + 1) % composer.slashMatches.length;
                                event.accepted = true;
                                return;
                            }
                            if (event.key === Qt.Key_Up) {
                                composer.slashIndex = (composer.slashIndex - 1 + composer.slashMatches.length) % composer.slashMatches.length;
                                event.accepted = true;
                                return;
                            }
                            if (event.key === Qt.Key_Tab || (enter && !shift)) {
                                composer.applySlash(composer.slashMatches[composer.slashIndex]);
                                event.accepted = true;
                                return;
                            }
                        }
                        if (enter && !shift) {
                            composer.send();
                            event.accepted = true;
                        } else if (event.matches(StandardKey.Paste)) {
                            // A picture or copied files become attachments; text pastes as text.
                            const files = FileUtils.pastedFiles();
                            for (const file of files) {
                                composer.addAttachment(file);
                            }
                            event.accepted = files.length > 0;
                        } else if (event.key === Qt.Key_Escape && composer.session.busy) {
                            composer.session.cancel();
                            event.accepted = true;
                        }
                    }
                }
            }

            RowLayout {
                id: buttonRow
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing
                // To…, then Stop and Send, lose their words (tool tips say
                // them) when the row is too narrow for them, and the mode and
                // model boxes shrink, so nothing is drawn outside the box.
                readonly property real wideWidth: {
                    let width = 0;
                    let count = 0;
                    for (const item of [attachButton, modeCombo, modelCombo, remoteButton, moreOptionsButton]) {
                        if (item.visible) {
                            width += item.implicitWidth;
                            ++count;
                        }
                    }
                    for (const pair of [[toButton, toRuler], [stopButton, stopRuler], [sendButton, sendRuler]]) {
                        if (pair[0].visible) {
                            width += pair[1].implicitWidth;
                            ++count;
                        }
                    }
                    return width + spacing * count;
                }
                readonly property real toSaving: toButton.visible ? toRuler.implicitWidth - toIconRuler.implicitWidth : 0
                readonly property bool toIconOnly: frame.width > 0 && frame.width < wideWidth
                readonly property bool iconsOnly: frame.width > 0 && frame.width < wideWidth - toSaving
                readonly property int buttonDisplay: iconsOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon

                // The buttons with their words, never shown: their widths.
                QQC2.Button {
                    id: toRuler
                    visible: false
                    icon.name: toButton.icon.name
                    text: toButton.text
                }
                QQC2.Button {
                    id: toIconRuler
                    visible: false
                    icon.name: toButton.icon.name
                    text: toButton.text
                    display: QQC2.AbstractButton.IconOnly
                }
                QQC2.Button {
                    id: stopRuler
                    visible: false
                    icon.name: stopButton.icon.name
                    text: stopButton.text
                }
                QQC2.Button {
                    id: sendRuler
                    visible: false
                    icon.name: sendButton.icon.name
                    text: sendButton.text
                }

                QQC2.ToolButton {
                    id: attachButton
                    icon.name: "mail-attachment"
                    text: i18n("Attach files")
                    display: QQC2.AbstractButton.IconOnly
                    QQC2.ToolTip.text: composer.session.supportsImages ? i18n("Attach files or images") : i18n("Attach files")
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    onClicked: fileDialog.open()
                }

                ConfigCombo {
                    id: modeCombo
                    visible: composer.modeOption !== null || composer.session.modes.length > 1
                    session: composer.session
                    option: composer.modeOption
                    useModes: composer.modeOption === null
                    Layout.fillWidth: true
                    Layout.maximumWidth: implicitWidth
                    Layout.minimumWidth: Kirigami.Units.gridUnit * 3
                }

                ConfigCombo {
                    id: modelCombo
                    visible: composer.modelOption !== null
                    session: composer.session
                    option: composer.modelOption
                    Layout.fillWidth: true
                    Layout.maximumWidth: implicitWidth
                    Layout.minimumWidth: Kirigami.Units.gridUnit * 3
                }

                // Remote Control is on: this chat can be carried on in the Claude app.
                QQC2.ToolButton {
                    id: remoteButton
                    objectName: "remoteControlOn"
                    visible: composer.session.remoteControl
                    icon.name: "network-connect"
                    text: i18n("Remote Control is on")
                    display: QQC2.AbstractButton.IconOnly
                    QQC2.ToolTip.text: i18n("Remote Control is on: this chat can be carried on in the Claude app or at claude.ai/code")
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    onClicked: optionsPopup.open()
                }

                QQC2.ToolButton {
                    id: moreOptionsButton
                    visible: composer.extraOptions.length > 0 || composer.session.remoteControlAvailable
                    icon.name: "configure"
                    text: i18n("Session options")
                    display: QQC2.AbstractButton.IconOnly
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                    onClicked: optionsPopup.open()

                    QQC2.Popup {
                        id: optionsPopup
                        y: -height - Kirigami.Units.smallSpacing
                        padding: Kirigami.Units.largeSpacing

                        contentItem: ColumnLayout {
                            spacing: Kirigami.Units.smallSpacing
                            Repeater {
                                model: composer.extraOptions
                                delegate: RowLayout {
                                    required property var modelData
                                    spacing: Kirigami.Units.largeSpacing
                                    QQC2.Label {
                                        Layout.fillWidth: true
                                        text: modelData.name
                                    }
                                    QQC2.Switch {
                                        visible: modelData.type === "boolean"
                                        checked: modelData.type === "boolean" && modelData.currentValue === true
                                        onToggled: composer.session.setConfigOption(modelData.id, checked)
                                    }
                                    ConfigCombo {
                                        visible: modelData.type === "select"
                                        session: composer.session
                                        option: modelData.type === "select" ? modelData : null
                                    }
                                }
                            }

                            // Remote Control: the agent's /remote-control, as a switch.
                            RowLayout {
                                visible: composer.session.remoteControlAvailable
                                spacing: Kirigami.Units.largeSpacing
                                QQC2.Label {
                                    Layout.fillWidth: true
                                    text: i18n("Remote Control")
                                }
                                QQC2.Switch {
                                    id: remoteSwitch
                                    objectName: "remoteControlSwitch"
                                    // While it changes, the way it was switched.
                                    property bool wanted
                                    checked: composer.session.remoteControlChanging ? wanted : composer.session.remoteControl
                                    enabled: composer.session.ready && !composer.session.remoteControlChanging
                                    onToggled: {
                                        wanted = checked;
                                        composer.session.setRemoteControl(checked);
                                        checked = Qt.binding(() => composer.session.remoteControlChanging ? wanted : composer.session.remoteControl);
                                    }
                                }
                            }
                            RowLayout {
                                visible: composer.session.remoteControlAvailable
                                spacing: Kirigami.Units.smallSpacing
                                QQC2.Label {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: Kirigami.Units.gridUnit * 16
                                    wrapMode: Text.Wrap
                                    font: Kirigami.Theme.smallFont
                                    opacity: 0.7
                                    textFormat: Text.StyledText
                                    text: composer.session.remoteControlChanging
                                          ? (remoteSwitch.wanted ? i18n("Connecting…") : i18n("Turning off…"))
                                          : composer.session.remoteControl && composer.session.remoteControlUrl.length > 0
                                          ? i18n("Carry on with this chat in the Claude app, or <a href=\"%1\">in your browser</a>.", composer.session.remoteControlUrl)
                                          : composer.session.remoteControl ? i18n("Carry on with this chat in the Claude app.")
                                          : composer.session.busy ? i18n("Can be switched once the agent is done.")
                                          : i18n("Carry on with this chat from the Claude app or claude.ai/code.")
                                    onLinkActivated: link => Qt.openUrlExternally(link)
                                    HoverHandler {
                                        cursorShape: parent.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    }
                                }
                                QQC2.ToolButton {
                                    visible: composer.session.remoteControl && composer.session.remoteControlUrl.length > 0
                                    icon.name: "edit-copy"
                                    text: i18n("Copy link")
                                    display: QQC2.AbstractButton.IconOnly
                                    QQC2.ToolTip.text: text
                                    QQC2.ToolTip.visible: hovered
                                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                                    onClicked: FileUtils.copyToClipboard(composer.session.remoteControlUrl)
                                }
                            }
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                // /msg's To button: the window's tabs, ticked for the chips.
                QQC2.Button {
                    id: toButton
                    objectName: "toButton"
                    visible: composer.session.noteBoard !== null && composer.tabCount > 1
                    icon.name: "mail-forward"
                    text: i18n("To…")
                    display: buttonRow.toIconOnly ? QQC2.AbstractButton.IconOnly : QQC2.AbstractButton.TextBesideIcon
                    onClicked: toPopup.opened ? toPopup.close() : toPopup.open()
                    QQC2.ToolTip.text: i18n("Send this message to other tabs")
                    QQC2.ToolTip.visible: hovered && !toPopup.opened
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                    QQC2.Popup {
                        id: toPopup
                        objectName: "toPopup"
                        property var tabsShown: []
                        x: toButton.width - width
                        y: -height - Kirigami.Units.smallSpacing
                        padding: Kirigami.Units.smallSpacing
                        onAboutToShow: tabsShown = composer.session.tabsToMessage()
                        onClosed: composer.focusInput()

                        contentItem: ColumnLayout {
                            spacing: 0
                            QQC2.Label {
                                Layout.margins: Kirigami.Units.smallSpacing
                                text: i18n("Send this message to:")
                                opacity: 0.7
                            }
                            Repeater {
                                model: toPopup.tabsShown
                                delegate: QQC2.CheckDelegate {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    checked: composer.toTabs.indexOf(modelData.name) >= 0
                                    onToggled: {
                                        if (checked) {
                                            composer.addChip(modelData.name);
                                            composer.typedChips = false;
                                        } else {
                                            composer.removeChip(modelData.name);
                                        }
                                    }
                                    contentItem: RowLayout {
                                        spacing: Kirigami.Units.largeSpacing
                                        PixelPerson {
                                            Layout.preferredWidth: 40
                                            Layout.preferredHeight: 36
                                            look: modelData.look || ({})
                                            personId: modelData.tabId || ""
                                            headOnly: true
                                        }
                                        QQC2.Label {
                                            text: modelData.name
                                            font.weight: Font.DemiBold
                                        }
                                        QQC2.Label {
                                            Layout.fillWidth: true
                                            text: modelData.working ? i18n("working") : ""
                                            opacity: 0.7
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                QQC2.Button {
                    id: stopButton
                    visible: composer.session.busy
                    icon.name: "media-playback-stop"
                    text: i18n("Stop")
                    display: buttonRow.buttonDisplay
                    onClicked: composer.session.cancel()
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered && buttonRow.iconsOnly
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                }
                // While the agent works: into its turn, or for when it ends.
                QQC2.Button {
                    id: sendButton
                    icon.name: "document-send"
                    text: i18n("Send")
                    display: buttonRow.buttonDisplay
                    enabled: input.text.trim().length > 0 || composer.attachments.length > 0
                    onClicked: composer.send()
                    QQC2.ToolTip.text: !composer.session.busy ? (buttonRow.iconsOnly ? text : "")
                                      : composer.session.canSteer ? i18n("Send it into the agent's turn: it reads it before its next step")
                                      : i18n("Send it when the agent's turn ends")
                    QQC2.ToolTip.visible: hovered && QQC2.ToolTip.text.length > 0
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                }
            }
        }
    }

    Dialogs.FileDialog {
        id: fileDialog
        title: i18n("Attach files")
        fileMode: Dialogs.FileDialog.OpenFiles
        currentFolder: FileUtils.fileUrl(composer.session.workingDirectory)
        onAccepted: {
            for (const url of selectedFiles) {
                composer.addAttachment(FileUtils.localPath(url));
            }
        }
    }
}
