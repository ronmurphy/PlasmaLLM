import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// Output of a command the agent ran.
ColumnLayout {
    id: term

    property string output
    property int exitCode: -1
    property bool exited: false
    property int collapsedLines: 14
    property bool showAll: false

    readonly property string cleanOutput: Utils.stripAnsi(output)
    readonly property int totalLines: Utils.lineCount(cleanOutput)
    readonly property color base: Kirigami.Theme.textColor

    spacing: Kirigami.Units.smallSpacing

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: outputText.implicitHeight + Kirigami.Units.smallSpacing * 2
        radius: Kirigami.Units.cornerRadius
        color: Qt.rgba(term.base.r, term.base.g, term.base.b, 0.07)

        TextEdit {
            id: outputText
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Kirigami.Units.smallSpacing
            text: term.cleanOutput.length > 0
                  ? (term.showAll ? term.cleanOutput : Utils.lastLines(term.cleanOutput, term.collapsedLines))
                  : (term.exited ? i18n("(no output)") : i18n("Running…"))
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.WrapAnywhere
            readOnly: true
            selectByMouse: true
            font: Kirigami.Theme.fixedWidthFont
            color: Kirigami.Theme.textColor
            opacity: term.cleanOutput.length > 0 ? 1 : 0.6
            selectionColor: Kirigami.Theme.highlightColor
            selectedTextColor: Kirigami.Theme.highlightedTextColor

            CopyMenu {
                whole: term.cleanOutput
                wholeLabel: i18n("Copy Output")
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Kirigami.Units.smallSpacing

        QQC2.ToolButton {
            visible: !term.showAll && term.totalLines > term.collapsedLines
            text: i18n("Show all %1 lines", term.totalLines)
            icon.name: "arrow-up"
            font: Kirigami.Theme.smallFont
            onClicked: term.showAll = true
        }
        Item {
            Layout.fillWidth: true
        }
        QQC2.ToolButton {
            visible: term.cleanOutput.length > 0
            icon.name: "edit-copy"
            text: i18n("Copy output")
            display: QQC2.AbstractButton.IconOnly
            implicitHeight: Kirigami.Units.gridUnit * 1.4
            implicitWidth: implicitHeight
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            onClicked: FileUtils.copyToClipboard(term.cleanOutput)
        }
        QQC2.Label {
            visible: term.exited
            text: term.exitCode >= 0 ? i18n("exit %1", term.exitCode) : i18n("finished")
            font: Kirigami.Theme.smallFont
            color: term.exitCode === 0 ? Kirigami.Theme.positiveTextColor
                 : term.exitCode > 0 ? Kirigami.Theme.negativeTextColor
                 : Kirigami.Theme.textColor
        }
    }
}
