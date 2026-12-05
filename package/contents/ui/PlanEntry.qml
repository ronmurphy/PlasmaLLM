import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2

// One step of the agent's plan for the current task (ACP's plan entries).
RowLayout {
    required property var modelData

    Layout.fillWidth: true
    spacing: Kirigami.Units.smallSpacing

    Item {
        Layout.preferredWidth: Kirigami.Units.iconSizes.small
        Layout.preferredHeight: Kirigami.Units.iconSizes.small
        Layout.alignment: Qt.AlignTop

        Kirigami.Icon {
            anchors.fill: parent
            visible: modelData.status === "completed"
            source: "emblem-ok-symbolic"
            color: Kirigami.Theme.positiveTextColor
            isMask: true
        }
        QQC2.BusyIndicator {
            anchors.fill: parent
            visible: modelData.status === "in_progress"
            running: visible
        }
        Rectangle {
            anchors.centerIn: parent
            visible: modelData.status !== "completed" && modelData.status !== "in_progress"
            width: parent.width * 0.7
            height: width
            radius: width / 2
            color: "transparent"
            border.width: 1.5
            border.color: modelData.priority === "high" ? Kirigami.Theme.negativeTextColor
                        : modelData.priority === "medium" ? Kirigami.Theme.neutralTextColor
                        : Kirigami.Theme.disabledTextColor
        }
    }
    QQC2.Label {
        Layout.fillWidth: true
        text: modelData.content
        wrapMode: Text.Wrap
        font.strikeout: modelData.status === "completed"
        font.weight: modelData.status === "in_progress" ? Font.DemiBold : Font.Normal
        opacity: modelData.status === "completed" ? 0.6 : 1
    }
}
