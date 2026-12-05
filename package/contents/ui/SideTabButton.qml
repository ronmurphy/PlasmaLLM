import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami

// A tab of the side panel as the Plasma style drew it: no box, the tabs
// spread evenly over the bar, and the current one marked by an underline.
// (Qt's own style paints a filled, left-packed tab.)
QQC2.TabButton {
    id: tab

    // The bar's parent, not the bar: its own implicit width comes from these.
    implicitWidth: QQC2.TabBar.tabBar ? QQC2.TabBar.tabBar.parent.width / Math.max(1, QQC2.TabBar.tabBar.count) : 0
    icon.width: Kirigami.Units.iconSizes.smallMedium
    icon.height: Kirigami.Units.iconSizes.smallMedium

    contentItem: Row {
        spacing: Kirigami.Units.smallSpacing
        Kirigami.Icon {
            source: tab.icon.name
            width: tab.icon.width
            height: tab.icon.height
            anchors.verticalCenter: parent.verticalCenter
        }
        QQC2.Label {
            visible: text.length > 0
            text: tab.text
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    // The row is centred in the tab by its own width.
    leftPadding: Math.max(0, (width - contentItem.implicitWidth) / 2)
    topPadding: Kirigami.Units.largeSpacing * 1.5
    bottomPadding: Kirigami.Units.largeSpacing * 1.5

    background: Item {
        implicitHeight: Kirigami.Units.iconSizes.smallMedium + Kirigami.Units.largeSpacing * 2
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 2
            color: Kirigami.Theme.highlightColor
            visible: tab.checked
        }
        Rectangle {
            anchors.fill: parent
            color: Kirigami.Theme.highlightColor
            opacity: tab.hovered && !tab.checked ? 0.1 : 0
        }
    }
}
