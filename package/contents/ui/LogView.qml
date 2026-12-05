import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// Raw ACP traffic and the agent's stderr, for debugging.
ColumnLayout {
    id: logView

    required property AgentSession session
    property bool active: false

    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: 0

        QQC2.Label {
            Layout.fillWidth: true
            text: i18n("Protocol log")
            font.weight: Font.DemiBold
        }
        QQC2.ToolButton {
            icon.name: "edit-copy"
            text: i18n("Copy log")
            display: QQC2.AbstractButton.IconOnly
            onClicked: FileUtils.copyToClipboard(logView.session.log)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            icon.name: "edit-clear-all"
            text: i18n("Clear log")
            display: QQC2.AbstractButton.IconOnly
            onClicked: logView.session.clearLog()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
    }

    QQC2.ScrollView {
        id: scroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

        QQC2.TextArea {
            id: logText
            // Only bind while visible: the log can be large and changes often.
            text: logView.active ? logView.session.log : ""
            readOnly: true
            wrapMode: TextEdit.WrapAnywhere
            font: Kirigami.Theme.smallFont
            textFormat: TextEdit.PlainText
            onTextChanged: Qt.callLater(() => logText.cursorPosition = logText.length)
        }
    }
}
