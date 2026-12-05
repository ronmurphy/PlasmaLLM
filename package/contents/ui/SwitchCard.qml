import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The agent suggests going on with another model and effort after compacting
// (TASKLIST item 68, the user's sketch B, src/agentswitch.cpp): nothing
// changes until the user picks, and afterwards the card is one line.
Rectangle {
    id: card

    property AgentSession session
    property string requestKey
    property string agent
    property var details: ({})
    property string phase: "ask" // ask, compacting, waiting, switching, done, kept, replaced, failed
    property string outcome
    property bool resolved: false

    readonly property bool asking: phase === "ask"
    readonly property string target: details.target || ""
    readonly property color accent: Kirigami.Theme.neutralTextColor
    readonly property color base: Kirigami.Theme.textColor

    radius: Kirigami.Units.cornerRadius
    color: asking ? Qt.rgba(accent.r, accent.g, accent.b, 0.10) : "transparent"
    border.width: asking ? 2 : 1
    border.color: asking ? accent : Qt.rgba(base.r, base.g, base.b, 0.15)
    implicitHeight: column.implicitHeight + (asking ? Kirigami.Units.largeSpacing : Kirigami.Units.smallSpacing) * 2

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: card.asking ? Kirigami.Units.largeSpacing : Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: card.phase === "done" ? "emblem-ok-symbolic"
                        : card.phase === "failed" ? "dialog-warning"
                        : card.phase === "kept" || card.phase === "replaced" ? "dialog-cancel"
                        : "view-refresh"
                color: card.phase === "done" ? Kirigami.Theme.positiveTextColor : Kirigami.Theme.textColor
                isMask: card.phase === "done"
                Layout.preferredWidth: card.asking ? Kirigami.Units.iconSizes.smallMedium : Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Layout.preferredWidth
                Layout.leftMargin: card.asking ? 0 : Kirigami.Units.smallSpacing
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: card.asking ? i18n("%1 suggests going on with another model", card.agent || i18n("The agent"))
                      : card.phase === "compacting" ? i18n("Compacting when the turn ends, then switching to %1.", card.target)
                      : card.phase === "waiting" ? i18n("Switches to %1 at the next compaction.", card.target)
                      : card.phase === "switching" ? i18n("Switching to %1…", card.target)
                      : card.outcome
                font.weight: card.asking ? Font.DemiBold : Font.Normal
                opacity: card.resolved ? 0.7 : 1
                wrapMode: Text.Wrap
            }
            QQC2.ToolButton {
                visible: card.phase === "waiting"
                text: i18n("Cancel")
                icon.name: "dialog-cancel"
                onClicked: card.session.answerModelSwitch(card.requestKey, "keep")
            }
        }

        QQC2.Label {
            Layout.fillWidth: true
            visible: card.asking
            text: i18n("<b>%1</b>, from the next compaction", card.target)
            textFormat: Text.StyledText
            wrapMode: Text.Wrap
        }
        QQC2.Label {
            Layout.fillWidth: true
            visible: card.asking && (card.details.why || "").length > 0
            text: i18n("Why: %1", card.details.why || "")
            wrapMode: Text.Wrap
        }
        QQC2.Label {
            Layout.fillWidth: true
            visible: card.asking && card.details.tokens > 0
            text: i18n("Switching now would read the whole chat again (%1 tokens) at full price; after compacting, only its summary.",
                       Math.round(card.details.tokens / 1000) + "k")
            font: Kirigami.Theme.smallFont
            opacity: 0.75
            wrapMode: Text.Wrap
        }

        Flow {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing
            visible: card.asking

            QQC2.Button {
                text: i18n("Compact now and switch")
                icon.name: "view-refresh"
                highlighted: true
                onClicked: card.session.answerModelSwitch(card.requestKey, "now")
            }
            QQC2.Button {
                text: i18n("Switch at the next compaction")
                onClicked: card.session.answerModelSwitch(card.requestKey, "later")
            }
            QQC2.Button {
                text: i18n("Keep %1", card.details.current || "")
                onClicked: card.session.answerModelSwitch(card.requestKey, "keep")
            }
        }
    }
}
