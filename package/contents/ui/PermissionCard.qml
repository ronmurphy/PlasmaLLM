import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// The agent asks before doing something; the options come from the agent
// (allow once / always, reject once / always).
Rectangle {
    id: card

    property AgentSession session
    property string requestKey
    property string title
    property string kind
    property var content: []
    property string rawInput
    property var options: []
    property bool resolved: false
    property string outcome
    property string outcomeKind

    property bool showDetails: false

    signal openFileRequested(string path, int line)
    signal openTextRequested(string title, string text, string language)

    readonly property string command: Utils.commandFromRawInput(rawInput)
    readonly property bool allowed: outcomeKind.startsWith("allow")
    readonly property bool hasChatAndProjectAllow: options.some(o => o.optionId === "plasmallm-allow-in-chat")
                                                   && options.some(o => o.optionId === "plasmallm-allow-in-project")
    // Desktop folds "in this chat" and "in this project" into one button with a menu.
    readonly property var shownOptions: hasChatAndProjectAllow
                                        ? options.filter(o => o.optionId !== "plasmallm-allow-in-project")
                                        : options
    readonly property color accent: Kirigami.Theme.neutralTextColor
    readonly property color base: Kirigami.Theme.textColor

    radius: Kirigami.Units.cornerRadius
    color: resolved ? "transparent" : Qt.rgba(accent.r, accent.g, accent.b, 0.10)
    border.width: resolved ? 1 : 2
    border.color: resolved ? Qt.rgba(base.r, base.g, base.b, 0.15) : accent
    implicitHeight: column.implicitHeight + (resolved ? Kirigami.Units.smallSpacing : Kirigami.Units.largeSpacing) * 2

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: card.resolved ? Kirigami.Units.smallSpacing : Kirigami.Units.largeSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: !card.resolved ? "dialog-question" : card.allowed ? "emblem-ok-symbolic" : "dialog-cancel"
                color: card.resolved && card.allowed ? Kirigami.Theme.positiveTextColor : Kirigami.Theme.textColor
                isMask: card.resolved && card.allowed
                Layout.preferredWidth: card.resolved ? Kirigami.Units.iconSizes.small : Kirigami.Units.iconSizes.smallMedium
                Layout.preferredHeight: Layout.preferredWidth
                Layout.leftMargin: card.resolved ? Kirigami.Units.smallSpacing : 0
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: card.resolved ? i18nc("tool title — chosen option", "%1 — %2", Utils.oneLine(card.title), card.outcome)
                                    : i18n("Allow the agent to: %1?", card.title)
                font.weight: card.resolved ? Font.Normal : Font.DemiBold
                opacity: card.resolved ? 0.7 : 1
                elide: card.resolved ? Text.ElideMiddle : Text.ElideNone
                wrapMode: card.resolved ? Text.NoWrap : Text.Wrap
                maximumLineCount: card.resolved ? 1 : 4
            }
        }

        CodeBlock {
            Layout.fillWidth: true
            visible: !card.resolved && card.command.length > 0 && card.command !== card.title
            code: card.command
            language: "bash"
            showHeader: false
        }

        QQC2.ToolButton {
            visible: !card.resolved && card.content.length > 0
            text: card.showDetails ? i18n("Hide details") : i18n("Show details")
            icon.name: card.showDetails ? "arrow-down" : "arrow-right"
            font: Kirigami.Theme.smallFont
            onClicked: card.showDetails = !card.showDetails
        }

        Repeater {
            model: !card.resolved && card.showDetails ? card.content : []
            delegate: ToolContentView {
                required property var modelData
                Layout.fillWidth: true
                entry: modelData
                session: card.session
                onOpenFileRequested: (path, line) => card.openFileRequested(path, line)
                onOpenTextRequested: (title, text, language) => card.openTextRequested(title, text, language)
            }
        }

        Flow {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing
            visible: !card.resolved

            Repeater {
                model: card.shownOptions
                delegate: QQC2.Button {
                    id: optionButton
                    required property var modelData
                    readonly property bool isAllowMenu: card.hasChatAndProjectAllow && modelData.optionId === "plasmallm-allow-in-chat"
                    objectName: isAllowMenu ? "alwaysAllowMenuButton" : ""
                    text: isAllowMenu ? i18n("%1 ▾", modelData.menuLabel || modelData.name) : modelData.name
                    icon.name: Utils.optionIcon(modelData.kind)
                    highlighted: modelData.kind === "allow_once"
                    onClicked: {
                        if (optionButton.isAllowMenu) {
                            allowScopeMenu.popup(optionButton, 0, optionButton.height);
                        } else {
                            card.session.respondPermission(card.requestKey, optionButton.modelData.optionId);
                        }
                    }

                    QQC2.Menu {
                        id: allowScopeMenu
                        QQC2.MenuItem {
                            text: i18n("in this chat")
                            onTriggered: card.session.respondPermission(card.requestKey, "plasmallm-allow-in-chat")
                        }
                        QQC2.MenuItem {
                            text: i18n("in this project (every chat)")
                            onTriggered: card.session.respondPermission(card.requestKey, "plasmallm-allow-in-project")
                        }
                    }
                }
            }
        }
    }
}
