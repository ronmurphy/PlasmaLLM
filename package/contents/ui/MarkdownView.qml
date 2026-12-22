import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import "utils.js" as Utils

// Markdown prose rendered by Qt's markdown support, with fenced code blocks
// pulled out into syntax-highlighted CodeBlocks.
ColumnLayout {
    id: md

    property string text
    // What right-click → Copy calls the whole text.
    property string copyLabel: i18n("Copy All")
    readonly property var segments: Utils.splitMarkdown(text)

    signal linkActivated(string link)

    spacing: Kirigami.Units.smallSpacing

    Repeater {
        // Bound to the count so streaming updates keep the existing delegates.
        model: md.segments.length

        delegate: Item {
            id: segmentItem

            required property int index
            readonly property var segment: md.segments[index] || ({ code: false, text: "", lang: "" })

            Layout.fillWidth: true
            implicitHeight: segmentLoader.item ? segmentLoader.item.implicitHeight : 0

            Loader {
                id: segmentLoader
                width: parent.width
                sourceComponent: segmentItem.segment.code ? codeComponent : proseComponent
            }

            Component {
                id: proseComponent
                TextEdit {
                    text: segmentItem.segment.text
                    textFormat: TextEdit.MarkdownText
                    wrapMode: segmentItem.segment.anywhere ? TextEdit.WrapAnywhere : TextEdit.Wrap
                    readOnly: true
                    selectByMouse: true
                    color: Kirigami.Theme.textColor
                    selectionColor: Kirigami.Theme.highlightColor
                    selectedTextColor: Kirigami.Theme.highlightedTextColor
                    font: Kirigami.Theme.defaultFont
                    onLinkActivated: link => md.linkActivated(link)
                    CopyMenu {
                        whole: md.text
                        wholeLabel: md.copyLabel
                    }
                    HoverHandler {
                        cursorShape: parent.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.IBeamCursor
                    }
                }
            }

            Component {
                id: codeComponent
                CodeBlock {
                    code: segmentItem.segment.text
                    language: segmentItem.segment.lang
                    // Only when there's more than this code to copy.
                    message: md.segments.length > 1 ? md.text : ""
                    messageLabel: md.copyLabel
                }
            }
        }
    }
}
