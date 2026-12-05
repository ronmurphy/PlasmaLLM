import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// What blast_radius found after a turn (AgentSession::blastReport): each
// finding in the user's format, "file > name > line - reason (how)". The
// place opens the file at that line; "Not a problem" means it isn't shown or
// told to the agent again in this project, and Undo takes that back.
Rectangle {
    id: card

    property AgentSession session
    // The report's text: its first line is the heading, then one line per
    // finding, then the counts and what changed.
    property string text
    property var findings: []
    // Whether the agent was told, or why not (AgentSession::blastReport).
    property string told

    signal openFileRequested(string path, int line)

    readonly property var extraLines: text.split("\n").slice(1 + findings.length)
    readonly property int marked: findings.filter(f => f.notAProblem).length
    readonly property color accent: Kirigami.Theme.neutralTextColor
    readonly property color base: Kirigami.Theme.textColor

    function escaped(s) {
        return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
    }

    radius: Kirigami.Units.cornerRadius
    color: Qt.rgba(accent.r, accent.g, accent.b, marked === findings.length ? 0.03 : 0.08)
    border.width: 1
    border.color: Qt.rgba(accent.r, accent.g, accent.b, marked === findings.length ? 0.2 : 0.5)
    implicitHeight: column.implicitHeight + Kirigami.Units.largeSpacing * 2

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Kirigami.Units.largeSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: "dialog-warning"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: i18np("blast radius found 1 thing your changes may have broken",
                            "blast radius found %1 things your changes may have broken", card.findings.length)
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            QQC2.ToolButton {
                icon.name: "edit-copy"
                text: i18n("Copy the list")
                display: QQC2.AbstractButton.IconOnly
                implicitHeight: Kirigami.Units.gridUnit * 1.5
                implicitWidth: implicitHeight
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
                onClicked: FileUtils.copyToClipboard(card.text)
            }
        }

        QQC2.Label {
            Layout.fillWidth: true
            text: card.told === "told" ? i18n("Plasma LLM told the agent, below.")
                : card.told === "me" ? i18n("Only shown to you, as set in Settings → Tools.")
                : card.told === "known" ? i18n("Not told to the agent: it heard of these before in this chat.")
                : i18n("Not told to the agent: it already heard from blast radius since your last message.")
            wrapMode: Text.Wrap
            opacity: 0.7
        }

        Repeater {
            model: card.findings

            delegate: RowLayout {
                id: finding
                required property var modelData
                Layout.fillWidth: true
                spacing: Kirigami.Units.smallSpacing

                Text {
                    id: line
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    // The place is a link to the file at that line.
                    text: {
                        const place = "<a href=\"open\">" + card.escaped(finding.modelData.rel + " > " + finding.modelData.name + " > "
                                                                          + finding.modelData.line) + "</a>";
                        const rest = card.escaped(" - " + finding.modelData.reason + " (" + finding.modelData.how + ")");
                        return finding.modelData.notAProblem ? "<s>" + place + rest + "</s>" : place + rest;
                    }
                    textFormat: Text.StyledText
                    wrapMode: Text.Wrap
                    color: Kirigami.Theme.textColor
                    linkColor: Kirigami.Theme.linkColor
                    font: Kirigami.Theme.defaultFont
                    opacity: finding.modelData.notAProblem ? 0.5 : 1
                    onLinkActivated: card.openFileRequested(finding.modelData.path, finding.modelData.line)
                    HoverHandler {
                        cursorShape: line.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                    }
                }
                QQC2.ToolButton {
                    Layout.alignment: Qt.AlignTop
                    text: finding.modelData.notAProblem ? i18n("Undo") : i18n("Not a problem")
                    icon.name: finding.modelData.notAProblem ? "edit-undo" : "dialog-ok"
                    QQC2.ToolTip.text: finding.modelData.notAProblem
                        ? i18n("Show this again and tell the agent of it, if it comes up again")
                        : i18n("Don't show this again in this project, or tell the agent of it")
                    QQC2.ToolTip.visible: hovered
                    enabled: card.session !== null
                    onClicked: card.session.blastNotAProblem(finding.modelData.key, !finding.modelData.notAProblem)
                }
            }
        }

        Repeater {
            model: card.extraLines
            delegate: QQC2.Label {
                required property string modelData
                Layout.fillWidth: true
                text: modelData
                wrapMode: Text.Wrap
                opacity: 0.7
            }
        }
    }
}
