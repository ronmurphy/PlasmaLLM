import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// Unified diff hunks computed by the backend: [{op, o, n, t, skipped}].
ColumnLayout {
    id: diff

    property string path
    property var lines: []
    property bool isNew: false
    property int added: 0
    property int removed: 0
    property bool truncated: false
    property string root
    property int collapsedLimit: 40
    property bool showAll: false
    // Longer lines are cut; "Show the full diff" shows them in the Viewer.
    property int maxLineLength: Utils.diffLineLimit
    readonly property bool cutLines: lines.some(l => (l.t || "").length > maxLineLength)

    signal openRequested(int line)
    signal fullDiffRequested()

    // Every line of it, as in a .diff file.
    function fullText() {
        return Utils.diffText(path, lines, truncated, n => i18np("%1 unchanged line", "%1 unchanged lines", n),
                              i18n("(The diff is too long to show in full.)"));
    }

    readonly property int firstChangedLine: {
        for (const l of lines) {
            if (l.op === "+" || l.op === "-") {
                return l.n || l.o || 1;
            }
        }
        return 1;
    }
    readonly property color base: Kirigami.Theme.textColor
    readonly property color plus: Kirigami.Theme.positiveTextColor
    readonly property color minus: Kirigami.Theme.negativeTextColor

    spacing: 0

    RowLayout {
        Layout.fillWidth: true
        spacing: Kirigami.Units.smallSpacing

        QQC2.ToolButton {
            Layout.fillWidth: true
            Layout.maximumWidth: implicitWidth
            icon.name: FileUtils.iconName(diff.path)
            text: FileUtils.displayPath(diff.path, diff.root)
            font: Kirigami.Theme.smallFont
            QQC2.ToolTip.text: i18n("Open in viewer")
            QQC2.ToolTip.visible: hovered
            onClicked: diff.openRequested(diff.firstChangedLine)
        }
        QQC2.Label {
            visible: diff.isNew
            text: i18n("new file")
            font: Kirigami.Theme.smallFont
            color: diff.plus
        }
        Item {
            Layout.fillWidth: true
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight
        radius: Kirigami.Units.cornerRadius
        color: Qt.rgba(diff.base.r, diff.base.g, diff.base.b, 0.04)
        clip: true

        CopyMenu {
            wholeText: () => diff.fullText()
            wholeLabel: i18n("Copy Diff")
        }

        Column {
            id: body
            width: parent.width

            Repeater {
                model: diff.showAll ? diff.lines : diff.lines.slice(0, diff.collapsedLimit)

                delegate: Rectangle {
                    required property var modelData
                    readonly property bool isGap: modelData.op === "~"

                    width: body.width
                    height: lineText.implicitHeight
                    color: modelData.op === "+" ? Qt.rgba(diff.plus.r, diff.plus.g, diff.plus.b, 0.16)
                         : modelData.op === "-" ? Qt.rgba(diff.minus.r, diff.minus.g, diff.minus.b, 0.16)
                         : isGap ? Qt.rgba(diff.base.r, diff.base.g, diff.base.b, 0.05)
                         : "transparent"

                    Text {
                        id: lineNumber
                        width: Kirigami.Units.gridUnit * 2.5
                        anchors.top: parent.top
                        text: parent.isGap ? "" : String(parent.modelData.op === "-" ? parent.modelData.o : parent.modelData.n)
                        horizontalAlignment: Text.AlignRight
                        font: Kirigami.Theme.fixedWidthFont
                        color: Kirigami.Theme.textColor
                        opacity: 0.45
                    }
                    Text {
                        id: lineText
                        anchors.left: lineNumber.right
                        anchors.leftMargin: Kirigami.Units.smallSpacing
                        anchors.right: parent.right
                        anchors.rightMargin: Kirigami.Units.smallSpacing
                        text: parent.isGap ? i18np("⋯ %1 unchanged line", "⋯ %1 unchanged lines", parent.modelData.skipped)
                                           : (parent.modelData.op === " " ? "  " : parent.modelData.op + " ")
                                             + ((parent.modelData.t || "").length <= diff.maxLineLength ? parent.modelData.t
                                                : parent.modelData.t.slice(0, diff.maxLineLength) + " … "
                                                  + i18np("(%1 more character)", "(%1 more characters)", parent.modelData.t.length - diff.maxLineLength))
                        textFormat: Text.PlainText
                        wrapMode: Text.WrapAnywhere
                        font: Kirigami.Theme.fixedWidthFont
                        color: Kirigami.Theme.textColor
                        opacity: parent.isGap ? 0.6 : 1
                    }
                }
            }
        }
    }

    QQC2.ToolButton {
        visible: diff.cutLines
        text: i18n("Show the full diff")
        icon.name: "view-right-new"
        font: Kirigami.Theme.smallFont
        onClicked: diff.fullDiffRequested()
    }
    QQC2.ToolButton {
        visible: !diff.showAll && diff.lines.length > diff.collapsedLimit
        text: i18np("Show %1 more line", "Show %1 more lines", diff.lines.length - diff.collapsedLimit)
        icon.name: "arrow-down"
        font: Kirigami.Theme.smallFont
        onClicked: diff.showAll = true
    }
    QQC2.Label {
        visible: diff.truncated && (diff.showAll || diff.lines.length <= diff.collapsedLimit)
        text: i18n("The diff is too long to show in full; open the file to see everything.")
        font: Kirigami.Theme.smallFont
        opacity: 0.7
    }
}
