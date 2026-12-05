import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

Rectangle {
    id: chip

    property string path
    property bool removable: false

    signal clicked()
    signal removeClicked()

    readonly property bool isImage: FileUtils.fileKind(path) === "image"
    readonly property color base: Kirigami.Theme.textColor

    radius: Kirigami.Units.cornerRadius
    color: Qt.rgba(base.r, base.g, base.b, 0.07)
    border.width: 1
    border.color: Qt.rgba(base.r, base.g, base.b, 0.15)
    implicitWidth: row.implicitWidth + Kirigami.Units.smallSpacing * 2
    implicitHeight: row.implicitHeight + Kirigami.Units.smallSpacing

    QQC2.ToolTip.text: FileUtils.displayPath(path)
    QQC2.ToolTip.visible: chipHover.hovered
    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

    HoverHandler {
        id: chipHover
        cursorShape: Qt.PointingHandCursor
    }
    TapHandler {
        onTapped: chip.clicked()
    }

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: Kirigami.Units.smallSpacing

        Image {
            visible: chip.isImage
            source: chip.isImage ? FileUtils.fileUrl(chip.path) : ""
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
            sourceSize.height: Kirigami.Units.gridUnit * 3
            Layout.preferredWidth: Kirigami.Units.gridUnit * 2
            Layout.preferredHeight: Kirigami.Units.gridUnit * 1.5
        }
        Kirigami.Icon {
            visible: !chip.isImage
            source: FileUtils.iconName(chip.path)
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
        }
        QQC2.Label {
            text: FileUtils.fileName(chip.path)
            elide: Text.ElideMiddle
            Layout.maximumWidth: Kirigami.Units.gridUnit * 12
        }
        QQC2.ToolButton {
            visible: chip.removable
            icon.name: "edit-delete-remove"
            text: i18n("Remove")
            display: QQC2.AbstractButton.IconOnly
            implicitHeight: Kirigami.Units.gridUnit * 1.2
            implicitWidth: implicitHeight
            onClicked: chip.removeClicked()
        }
    }
}
