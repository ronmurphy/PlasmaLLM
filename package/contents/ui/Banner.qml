import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2

// An inline message with a row of buttons (children go into the button row).
// Set `shown` rather than `visible`: with `animate` it then slides in and out,
// growing from the edge it is attached to (its bottom, or its top with
// `fromTop`) and fading, instead of popping.
Rectangle {
    id: banner

    property string type: "info" // "info" | "warning" | "error"
    property string iconName: "" // instead of the type's icon
    property string text
    default property alias buttons: buttonRow.data
    property bool shown: true
    property bool animate: false
    property bool fromTop: false
    readonly property int revealTime: 250

    Layout.preferredHeight: shown ? implicitHeight : 0
    Behavior on Layout.preferredHeight {
        enabled: banner.animate
        NumberAnimation { duration: banner.revealTime; easing.type: Easing.OutCubic }
    }
    opacity: shown ? 1 : 0
    Behavior on opacity {
        enabled: banner.animate
        NumberAnimation { duration: banner.revealTime }
    }
    visible: Layout.preferredHeight > 0.5
    clip: true

    // While it slides away it keeps the text it had: what hides it often
    // clears or changes the text too. Taken a moment later, once `shown` has
    // caught up with the same change.
    property string shownText
    Component.onCompleted: shownText = text
    onTextChanged: Qt.callLater(takeText)
    onShownChanged: Qt.callLater(takeText)
    function takeText() {
        if (shown) {
            shownText = text;
        }
    }

    readonly property color accent: type === "error" ? Kirigami.Theme.negativeTextColor
                                  : type === "warning" ? Kirigami.Theme.neutralTextColor
                                  : Kirigami.Theme.highlightColor

    radius: Kirigami.Units.cornerRadius
    color: Qt.rgba(accent.r, accent.g, accent.b, 0.12)
    border.width: 1
    border.color: Qt.rgba(accent.r, accent.g, accent.b, 0.5)
    implicitHeight: content.implicitHeight + Kirigami.Units.largeSpacing * 2

    ColumnLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: banner.fromTop ? parent.top : undefined
        anchors.bottom: banner.fromTop ? undefined : parent.bottom
        anchors.margins: Kirigami.Units.largeSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: banner.iconName || (banner.type === "error" ? "dialog-error" : banner.type === "warning" ? "dialog-warning" : "dialog-information")
                Layout.preferredWidth: Kirigami.Units.iconSizes.smallMedium
                Layout.preferredHeight: Kirigami.Units.iconSizes.smallMedium
                Layout.alignment: Qt.AlignTop
            }
            TextEdit {
                Layout.fillWidth: true
                text: banner.shownText
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                readOnly: true
                selectByMouse: true
                color: Kirigami.Theme.textColor
                selectionColor: Kirigami.Theme.highlightColor
                selectedTextColor: Kirigami.Theme.highlightedTextColor
                font: Kirigami.Theme.defaultFont
            }
        }

        Flow {
            id: buttonRow
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing
            visible: children.length > 0
        }
    }
}
