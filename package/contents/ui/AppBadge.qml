import QtQuick
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2

// "Plasma LLM" on a message the app sent the agent by itself (a wake-up, a
// restart, a warning, the code map's answer, the tour), so it never reads as
// the user's or the agent's: a pill in the app's own violet, which the
// message's border shares (MessageDelegate's appColor). The user's pick
// (2026-12-01); DroidACP draws the same.
Rectangle {
    implicitWidth: label.implicitWidth + Kirigami.Units.smallSpacing * 3
    implicitHeight: label.implicitHeight + 2
    radius: height / 2

    QQC2.Label {
        id: label
        anchors.centerIn: parent
        text: i18n("Plasma LLM")
        // Dark on the light violet in every colour scheme.
        color: "#1b1530"
        font: Kirigami.Theme.smallFont
    }
}
