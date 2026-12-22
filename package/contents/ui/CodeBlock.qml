import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import org.kde.syntaxhighlighting
import io.github.plasmallm.backend
import "utils.js" as Utils

Rectangle {
    id: block

    property string code
    property string language
    property bool showHeader: true
    // The message this code is in, for right-click → Copy.
    property string message
    property string messageLabel

    readonly property bool darkTheme: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Dark
    readonly property color base: Kirigami.Theme.textColor

    radius: Kirigami.Units.cornerRadius
    color: Qt.rgba(base.r, base.g, base.b, 0.05)
    border.width: 1
    border.color: Qt.rgba(base.r, base.g, base.b, 0.12)
    implicitHeight: column.implicitHeight

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Kirigami.Units.smallSpacing * 2
            visible: block.showHeader
            spacing: 0

            QQC2.Label {
                text: block.language || i18n("code")
                font: Kirigami.Theme.smallFont
                opacity: 0.6
            }
            Item {
                Layout.fillWidth: true
            }
            QQC2.ToolButton {
                icon.name: "edit-copy"
                text: i18n("Copy")
                display: QQC2.AbstractButton.IconOnly
                implicitHeight: Kirigami.Units.gridUnit * 1.5
                implicitWidth: implicitHeight
                QQC2.ToolTip.text: i18n("Copy code")
                QQC2.ToolTip.visible: hovered
                onClicked: FileUtils.copyToClipboard(block.code)
            }
        }

        Kirigami.Separator {
            Layout.fillWidth: true
            visible: block.showHeader
            opacity: 0.5
        }

        TextEdit {
            id: edit
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing * 2
            text: block.code
            textFormat: TextEdit.PlainText
            // Wrapped anywhere with a very long word, which would freeze
            // the word wrap (Utils.longWordLength).
            wrapMode: Utils.hasLongWord(block.code) ? TextEdit.WrapAnywhere : TextEdit.WrapAtWordBoundaryOrAnywhere
            readOnly: true
            selectByMouse: true
            font: Kirigami.Theme.fixedWidthFont
            color: Kirigami.Theme.textColor
            selectionColor: Kirigami.Theme.highlightColor
            selectedTextColor: Kirigami.Theme.highlightedTextColor

            CopyMenu {
                code: block.code
                whole: block.message
                wholeLabel: block.messageLabel
            }
        }
    }

    SyntaxHighlighter {
        textEdit: edit
        definition: Utils.syntaxName(block.language)
        theme: Repository.defaultTheme(block.darkTheme ? Repository.DarkTheme : Repository.LightTheme)
    }
}
