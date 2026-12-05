import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// The small explanation under a setting, on the Settings pages.
QQC2.Label {
    Layout.fillWidth: true
    Layout.maximumWidth: Kirigami.Units.gridUnit * 28
    wrapMode: Text.Wrap
    font: Kirigami.Theme.smallFont
    opacity: 0.8
}
