import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// One row of the to-do list: a section heading, or an item with its
// checkbox and text (long items folded to a few lines), and edit and delete
// on hover.
Item {
    id: row

    required property int index
    required property bool heading
    required property int level
    required property bool done
    required property string text
    required property TodoList list

    // What went wrong, or "" (the list's methods return it).
    signal reported(string message)

    // Ticked here: with Hide done on, the row is removed at once and keeps its
    // old data, so this keeps the tick showing while it slides away.
    property bool ticked: false
    readonly property bool shownDone: done || ticked
    onDoneChanged: ticked = false

    property bool editing: false
    property bool expanded: false

    function startEditing() {
        editor.text = row.text;
        editing = true;
        editor.forceActiveFocus();
        editor.cursorPosition = editor.length;
    }

    function save() {
        const message = row.list.edit(row.index, editor.text);
        row.reported(message);
        if (!message) {
            editing = false;
        }
    }

    implicitHeight: heading ? headingLabel.implicitHeight : itemRow.implicitHeight + Kirigami.Units.smallSpacing
    height: implicitHeight

    HoverHandler {
        id: hover
    }

    QQC2.Label {
        id: headingLabel
        visible: row.heading
        width: parent.width
        topPadding: row.index > 0 ? Kirigami.Units.largeSpacing : 0
        bottomPadding: Kirigami.Units.smallSpacing
        text: row.text
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.weight: Font.DemiBold
        font.pointSize: Kirigami.Theme.defaultFont.pointSize * (row.level <= 2 ? 1.1 : 1)
    }

    RowLayout {
        id: itemRow
        visible: !row.heading
        width: parent.width
        y: Kirigami.Units.smallSpacing / 2
        spacing: Kirigami.Units.smallSpacing

        QQC2.CheckBox {
            Layout.alignment: Qt.AlignTop
            checked: row.shownDone
            onToggled: {
                const message = row.list.setDone(row.index, checked);
                row.ticked = checked && !message;
                row.reported(message);
                checked = Qt.binding(() => row.shownDone);
            }
            QQC2.ToolTip.text: row.shownDone ? i18n("Mark as not done") : i18n("Mark as done")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: 0

            // Long items are folded to a few lines (Qt's line limit doesn't
            // apply to Markdown, so this clips by height).
            Item {
                id: textBox
                Layout.fillWidth: true
                // Lines up with the checkbox's label.
                Layout.topMargin: Kirigami.Units.smallSpacing / 2
                visible: !row.editing
                readonly property real foldedHeight: Math.ceil(metrics.lineSpacing * 3)
                readonly property bool foldable: itemText.implicitHeight > foldedHeight + metrics.lineSpacing / 2
                implicitHeight: row.expanded || !foldable ? itemText.implicitHeight : foldedHeight
                clip: true

                FontMetrics {
                    id: metrics
                    font: itemText.font
                }

                Text {
                    id: itemText
                    width: parent.width
                    text: row.text
                    textFormat: Text.MarkdownText
                    wrapMode: Text.Wrap
                    color: Kirigami.Theme.textColor
                    linkColor: Kirigami.Theme.linkColor
                    font.strikeout: row.shownDone
                    opacity: row.shownDone ? 0.6 : 1
                    onLinkActivated: link => Qt.openUrlExternally(link)

                    HoverHandler {
                        cursorShape: itemText.hoveredLink.length > 0 || textBox.foldable ? Qt.PointingHandCursor : Qt.ArrowCursor
                    }
                    TapHandler {
                        enabled: textBox.foldable
                        onTapped: row.expanded = !row.expanded
                    }
                }
            }
            QQC2.Label {
                visible: !row.editing && textBox.foldable
                text: row.expanded ? i18n("Show less") : i18n("Show more")
                color: Kirigami.Theme.linkColor
                font: Kirigami.Theme.smallFont

                HoverHandler {
                    cursorShape: Qt.PointingHandCursor
                }
                TapHandler {
                    onTapped: row.expanded = !row.expanded
                }
            }

            QQC2.TextArea {
                id: editor
                Layout.fillWidth: true
                visible: row.editing
                wrapMode: TextEdit.Wrap
                Keys.onReturnPressed: event => {
                    if (event.modifiers & Qt.ControlModifier) {
                        row.save();
                    } else {
                        event.accepted = false;
                    }
                }
                Keys.onEnterPressed: event => {
                    if (event.modifiers & Qt.ControlModifier) {
                        row.save();
                    } else {
                        event.accepted = false;
                    }
                }
                Keys.onEscapePressed: row.editing = false
            }
            RowLayout {
                visible: row.editing
                Layout.topMargin: Kirigami.Units.smallSpacing
                spacing: Kirigami.Units.smallSpacing

                QQC2.Button {
                    icon.name: "document-save"
                    text: i18n("Save")
                    onClicked: row.save()
                }
                QQC2.Button {
                    icon.name: "dialog-cancel"
                    text: i18n("Cancel")
                    onClicked: row.editing = false
                }
                QQC2.Label {
                    Layout.fillWidth: true
                    text: i18n("Ctrl+Enter saves, Esc cancels")
                    elide: Text.ElideRight
                    font: Kirigami.Theme.smallFont
                    opacity: 0.7
                }
            }
        }
    }

    // Over the end of the text, so showing them doesn't reflow it.
    Rectangle {
        anchors.top: itemRow.top
        anchors.right: itemRow.right
        visible: !row.heading && !row.editing && hover.hovered
        width: actions.implicitWidth
        height: actions.implicitHeight
        radius: Kirigami.Units.cornerRadius
        color: Kirigami.Theme.backgroundColor

        Row {
            id: actions
            QQC2.ToolButton {
                icon.name: "document-edit"
                text: i18n("Edit")
                display: QQC2.AbstractButton.IconOnly
                onClicked: row.startEditing()
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            QQC2.ToolButton {
                icon.name: "edit-delete"
                text: i18n("Delete")
                display: QQC2.AbstractButton.IconOnly
                onClicked: row.reported(row.list.remove(row.index))
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
        }
    }
}
