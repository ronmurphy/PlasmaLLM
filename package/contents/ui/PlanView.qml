import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The agent's plan: its steps for the task it is working on, as it reports
// them (ACP's plan, or a progress tool's calls). It lasts for that task;
// what lasts across chats is the To do tab.
QQC2.ScrollView {
    id: planView

    required property AgentSession session

    readonly property var entries: session.planEntries
    readonly property int doneCount: entries.filter(e => e.status === "completed").length

    QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

    ListView {
        id: planList
        model: planView.entries
        clip: true
        spacing: Kirigami.Units.smallSpacing
        topMargin: Kirigami.Units.smallSpacing
        leftMargin: Kirigami.Units.smallSpacing
        rightMargin: Kirigami.Units.smallSpacing
        boundsBehavior: Flickable.StopAtBounds
        readonly property real rowWidth: width - leftMargin - rightMargin

        header: ColumnLayout {
            width: planList.rowWidth
            spacing: Kirigami.Units.smallSpacing

            RowLayout {
                Layout.fillWidth: true
                Layout.bottomMargin: Kirigami.Units.smallSpacing
                visible: planView.entries.length > 0
                spacing: Kirigami.Units.smallSpacing

                QQC2.Label {
                    Layout.fillWidth: true
                    text: planView.session.planTitle || i18n("The agent's steps")
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                QQC2.Label {
                    text: i18n("%1 of %2 done", planView.doneCount, planView.entries.length)
                    opacity: 0.8
                }
            }
            MarkdownView {
                Layout.fillWidth: true
                visible: planView.session.planMarkdown.length > 0
                text: planView.session.planMarkdown
            }
        }

        delegate: PlanEntry {
            width: planList.rowWidth
        }

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 2
            visible: planList.count === 0 && planView.session.planMarkdown.length === 0
            icon.name: "format-list-ordered"
            text: i18n("No plan yet")
            explanation: i18n("When the agent breaks a task into steps, they show up here and in the bar above the message box. For what is still to be done across chats, see the To do tab.")
        }
    }
}
