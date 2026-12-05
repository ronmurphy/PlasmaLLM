import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The project folder's saved chats, as the agent lists them (session/list):
// bookmarked ones first, then the rest, newest first. Picking one reopens it
// with the agent's full memory (session/load); chats from the `claude` CLI in
// this folder are here too.
ColumnLayout {
    id: history

    required property AgentSession session
    property bool active: false
    // The window's tabs (see FullRepresentation.chatTabs); null without tabs.
    property var chatTabs: null

    // A chat was opened (or the current one picked): the host may switch back
    // to the chat in narrow layouts.
    signal chatOpened()

    // A row open in another Claude, waiting for the user's choice, and what
    // is known about that Claude (session.openElsewhere(), or {guess: true}).
    property string confirmId: ""
    property var confirmInfo: ({})

    onActiveChanged: {
        if (active) {
            session.refreshSessions();
        } else {
            confirmId = "";
        }
    }

    readonly property var rows: {
        const marks = session.bookmarks;
        const marked = [];
        const rest = [];
        for (const s of session.sessions) {
            (marks.indexOf(s.sessionId) !== -1 ? marked : rest).push(s);
        }
        const out = [];
        if (marked.length > 0) {
            out.push({ type: "header", label: i18n("Bookmarked") });
            marked.forEach(s => out.push(Object.assign({ type: "chat", bookmarked: true }, s)));
            if (rest.length > 0) {
                out.push({ type: "header", label: i18n("Recent") });
            }
        }
        rest.forEach(s => out.push(Object.assign({ type: "chat", bookmarked: false }, s)));
        return out;
    }

    function formatWhen(ms) {
        if (!ms) {
            return "";
        }
        const date = new Date(ms);
        const today = new Date();
        today.setHours(0, 0, 0, 0);
        const day = new Date(date);
        day.setHours(0, 0, 0, 0);
        const days = Math.round((today - day) / 86400000);
        const time = Qt.formatTime(date, Qt.locale().timeFormat(Locale.ShortFormat));
        if (days === 0) {
            return i18nc("chat last used today at <time>", "Today %1", time);
        }
        if (days === 1) {
            return i18nc("chat last used yesterday at <time>", "Yesterday %1", time);
        }
        if (days < 7) {
            return Qt.formatDate(date, "dddd") + " " + time;
        }
        return Qt.formatDate(date, Qt.locale().dateFormat(Locale.ShortFormat));
    }

    function open(row) {
        if (row.current || (chatTabs && chatTabs.show(row.sessionId, session))) {
            chatOpened();
            return;
        }
        // Asked now, not from the list: the other Claude may have closed or
        // started working since.
        const info = session.canSeeOtherClaudes() ? session.openElsewhere(row.sessionId) : (row.openElsewhere ? {guess: true} : {});
        if (Object.keys(info).length > 0) {
            confirmInfo = info;
            confirmId = row.sessionId;
            return;
        }
        openHere(row);
    }
    function openHere(row) {
        confirmId = "";
        session.loadSession(row.sessionId);
        chatOpened();
    }
    function takeOver(row) {
        confirmId = "";
        session.takeOverSession(row.sessionId);
        chatOpened();
    }

    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: 0

        Kirigami.Icon {
            source: "view-history"
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
            Layout.rightMargin: Kirigami.Units.smallSpacing
        }
        QQC2.Label {
            Layout.fillWidth: true
            text: i18n("Chats in %1", FileUtils.fileName(history.session.workingDirectory))
            elide: Text.ElideRight
            font.weight: Font.DemiBold
        }
        QQC2.BusyIndicator {
            visible: history.session.sessionsLoading
            running: visible
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
        }
        QQC2.ToolButton {
            icon.name: "view-refresh"
            text: i18n("Refresh")
            display: QQC2.AbstractButton.IconOnly
            enabled: history.session.canListSessions
            onClicked: history.session.refreshSessions()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            icon.name: "list-add"
            text: i18n("New Chat")
            display: QQC2.AbstractButton.IconOnly
            onClicked: {
                history.session.newSession();
                history.chatOpened();
            }
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
    }

    QQC2.ScrollView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

        ListView {
            id: list
            model: history.rows
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            spacing: Kirigami.Units.smallSpacing
            bottomMargin: Kirigami.Units.smallSpacing

            delegate: Loader {
                id: rowLoader
                required property var modelData
                width: ListView.view.width
                sourceComponent: modelData.type === "header" ? headerComponent : chatComponent

                Component {
                    id: headerComponent
                    QQC2.Label {
                        text: rowLoader.modelData.label
                        font: Kirigami.Theme.smallFont
                        opacity: 0.7
                        leftPadding: Kirigami.Units.largeSpacing
                        topPadding: Kirigami.Units.smallSpacing
                    }
                }

                Component {
                    id: chatComponent
                    Rectangle {
                        id: chatRow
                        readonly property var row: rowLoader.modelData
                        readonly property bool confirming: history.confirmId === row.sessionId
                        readonly property color base: Kirigami.Theme.textColor

                        implicitHeight: rowLayout.implicitHeight + Kirigami.Units.smallSpacing * 2
                        radius: Kirigami.Units.cornerRadius
                        color: row.current ? Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g, Kirigami.Theme.highlightColor.b, 0.18)
                             : rowHover.hovered ? Qt.rgba(base.r, base.g, base.b, 0.06)
                             : "transparent"

                        RowLayout {
                            id: rowLayout
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Kirigami.Units.smallSpacing
                            spacing: Kirigami.Units.smallSpacing

                            QQC2.ToolButton {
                                Layout.alignment: Qt.AlignTop
                                icon.name: chatRow.row.bookmarked ? "starred-symbolic" : "non-starred-symbolic"
                                icon.color: chatRow.row.bookmarked ? Kirigami.Theme.neutralTextColor : Kirigami.Theme.textColor
                                text: chatRow.row.bookmarked ? i18n("Remove bookmark") : i18n("Bookmark")
                                display: QQC2.AbstractButton.IconOnly
                                opacity: chatRow.row.bookmarked || rowHover.hovered ? 1 : 0.4
                                onClicked: history.session.toggleBookmark(chatRow.row.sessionId)
                                QQC2.ToolTip.text: text
                                QQC2.ToolTip.visible: hovered
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0

                                QQC2.Label {
                                    Layout.fillWidth: true
                                    text: chatRow.row.title
                                    font.weight: chatRow.row.current ? Font.Bold : Font.DemiBold
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Kirigami.Units.smallSpacing
                                    QQC2.Label {
                                        text: history.formatWhen(chatRow.row.updatedMs) + " · " + chatRow.row.sessionId.slice(0, 8)
                                        font: Kirigami.Theme.smallFont
                                        opacity: 0.7
                                    }
                                    QQC2.Label {
                                        visible: chatRow.row.current
                                        text: i18n("open here")
                                        font: Kirigami.Theme.smallFont
                                        color: Kirigami.Theme.positiveTextColor
                                    }
                                    QQC2.Label {
                                        visible: chatRow.row.openElsewhere
                                        text: history.session.canSeeOtherClaudes() ? i18n("open in another Claude") : i18n("open elsewhere?")
                                        font: Kirigami.Theme.smallFont
                                        color: Kirigami.Theme.neutralTextColor
                                    }
                                    Item {
                                        Layout.fillWidth: true
                                    }
                                }
                                QQC2.Label {
                                    Layout.fillWidth: true
                                    visible: chatRow.row.lastPrompt.length > 0 && chatRow.row.lastPrompt !== chatRow.row.title
                                    text: i18nc("the last thing the user typed in a chat", "You: %1", chatRow.row.lastPrompt)
                                    font: Kirigami.Theme.smallFont
                                    opacity: 0.7
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }

                                // A chat open in another Claude: close that one,
                                // open a second copy, or leave it.
                                ColumnLayout {
                                    id: confirmBox
                                    readonly property var info: chatRow.confirming ? history.confirmInfo : ({})
                                    readonly property string where: info.describe ? " (" + info.describe + ")" : ""
                                    Layout.fillWidth: true
                                    Layout.topMargin: Kirigami.Units.smallSpacing
                                    visible: chatRow.confirming
                                    spacing: Kirigami.Units.smallSpacing
                                    QQC2.Label {
                                        Layout.fillWidth: true
                                        text: confirmBox.info.guess
                                              ? i18n("This chat was active in the last two minutes, probably in a terminal or another window. Opening it here starts a second copy that can't see what the other one does next.")
                                              : confirmBox.info.busy
                                              ? i18n("This chat is working in another Claude%1. Opening it here now would split the conversation in two. Try again when it has finished.", confirmBox.where)
                                              : i18n("This chat is open in another Claude%1. Close that one and open the chat here? Opening it here anyway starts a second copy that can't see what the other one does next.", confirmBox.where)
                                        wrapMode: Text.Wrap
                                        font: Kirigami.Theme.smallFont
                                    }
                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: Kirigami.Units.smallSpacing
                                        QQC2.Button {
                                            visible: !confirmBox.info.guess && !confirmBox.info.busy
                                            text: i18n("Close It There and Open Here")
                                            icon.name: "document-open"
                                            onClicked: history.takeOver(chatRow.row)
                                        }
                                        QQC2.Button {
                                            visible: !confirmBox.info.busy
                                            text: i18n("Open Here Anyway")
                                            icon.name: confirmBox.info.guess ? "document-open" : ""
                                            onClicked: history.openHere(chatRow.row)
                                        }
                                        QQC2.Button {
                                            text: i18n("Cancel")
                                            onClicked: history.confirmId = ""
                                        }
                                    }
                                }
                            }
                        }

                        HoverHandler {
                            id: rowHover
                            cursorShape: Qt.PointingHandCursor
                        }
                        TapHandler {
                            enabled: !chatRow.confirming
                            onTapped: history.open(chatRow.row)
                        }
                        QQC2.ToolTip.text: chatRow.row.lastPrompt.length > 0 ? chatRow.row.title + "\n" + i18n("You: %1", chatRow.row.lastPrompt) : chatRow.row.title
                        QQC2.ToolTip.visible: rowHover.hovered && !chatRow.confirming
                        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay * 2
                    }
                }
            }

            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.gridUnit * 2
                visible: list.count === 0 && !history.session.sessionsLoading
                icon.name: "view-history"
                text: !history.session.running ? i18n("Start the agent to see saved chats")
                    : (history.session.ready || history.session.busy) && !history.session.canListSessions ? i18n("This agent can't list saved chats")
                    : i18n("No saved chats in this folder yet")
                explanation: history.session.running && history.session.canListSessions
                             ? i18n("Chats are saved by the agent once they have a message. Chats you had with the claude command in this folder show up here too.")
                             : ""
            }
        }
    }
}
