import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// Files the agent changed in this session, most recent first.
QQC2.ScrollView {
    id: changes

    required property AgentSession session

    signal openRequested(string path)

    QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

    ListView {
        id: list
        model: changes.session.changedFiles
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        delegate: QQC2.ItemDelegate {
            required property var modelData
            width: ListView.view.width
            onClicked: changes.openRequested(modelData.path)

            contentItem: RowLayout {
                spacing: Kirigami.Units.smallSpacing
                Kirigami.Icon {
                    source: FileUtils.iconName(modelData.path)
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: FileUtils.fileName(modelData.path)
                        elide: Text.ElideRight
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        // Folder relative to the project; nothing for files at its root.
                        visible: text.length > 0 && text !== "."
                        text: FileUtils.displayPath(FileUtils.parentDir(modelData.path), changes.session.workingDirectory)
                        elide: Text.ElideLeft
                        font: Kirigami.Theme.smallFont
                        opacity: 0.6
                    }
                }
                QQC2.Label {
                    text: "<font color=\"" + Kirigami.Theme.positiveTextColor + "\">+" + modelData.added + "</font> "
                          + "<font color=\"" + Kirigami.Theme.negativeTextColor + "\">−" + modelData.removed + "</font>"
                    textFormat: Text.StyledText
                    font: Kirigami.Theme.smallFont
                }
            }
        }

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 2
            visible: list.count === 0
            icon.name: "document-edit"
            text: i18n("No changes yet")
            explanation: i18n("Files the agent edits in this chat show up here.")
        }
    }
}
