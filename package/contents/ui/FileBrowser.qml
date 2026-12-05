import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The project folder as an expandable tree.
ColumnLayout {
    id: browser

    required property AgentSession session
    required property var config

    signal openRequested(string path)
    signal attachRequested(string path)

    // The row the agent pointed at (show), tinted until you click a row.
    property string revealedPath

    // Expands the folders down to `path` and scrolls it into view.
    function reveal(path) {
        const row = tree.reveal(path);
        browser.revealedPath = row >= 0 ? path : "";
        if (row >= 0) {
            Qt.callLater(() => list.positionViewAtIndex(row, ListView.Center));
        }
    }

    spacing: 0

    FileTreeModel {
        id: tree
        rootPath: browser.session.workingDirectory
        showHidden: browser.config.showHiddenFiles
    }

    // Keep the scroll position when the tree refreshes after file changes.
    Connections {
        target: tree
        property real savedY: 0
        function onModelAboutToBeReset() {
            savedY = list.contentY;
        }
        function onModelReset() {
            const y = savedY;
            Qt.callLater(() => list.contentY = Math.min(y, Math.max(0, list.contentHeight - list.height)));
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: 0

        Kirigami.Icon {
            source: "folder"
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
            Layout.rightMargin: Kirigami.Units.smallSpacing
        }
        QQC2.Label {
            Layout.fillWidth: true
            text: FileUtils.displayPath(browser.session.workingDirectory)
            elide: Text.ElideLeft
            font.weight: Font.DemiBold
        }
        QQC2.ToolButton {
            icon.name: browser.config.showHiddenFiles ? "view-visible" : "view-hidden"
            text: browser.config.showHiddenFiles ? i18n("Hide hidden files") : i18n("Show hidden files")
            display: QQC2.AbstractButton.IconOnly
            checkable: true
            checked: browser.config.showHiddenFiles
            onToggled: browser.config.showHiddenFiles = checked
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            icon.name: "view-list-tree"
            text: i18n("Collapse all")
            display: QQC2.AbstractButton.IconOnly
            onClicked: tree.collapseAll()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            icon.name: "view-refresh"
            text: i18n("Refresh")
            display: QQC2.AbstractButton.IconOnly
            onClicked: tree.refresh()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
    }

    QQC2.ScrollView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff

        ListView {
            id: list
            model: tree
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true

            delegate: Item {
                id: row

                required property int index
                required property string name
                required property string path
                required property int depth
                required property bool isDir
                required property bool expanded
                required property string iconName

                width: ListView.view.width
                height: Kirigami.Units.gridUnit * 1.5

                Rectangle {
                    anchors.fill: parent
                    color: Kirigami.Theme.highlightColor
                    opacity: row.path === browser.revealedPath ? 0.25 : rowHover.hovered ? 0.15 : 0
                    radius: Kirigami.Units.cornerRadius
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Kirigami.Units.smallSpacing + row.depth * Kirigami.Units.gridUnit
                    anchors.rightMargin: Kirigami.Units.smallSpacing
                    spacing: Kirigami.Units.smallSpacing

                    Kirigami.Icon {
                        source: row.isDir ? (row.expanded ? "arrow-down" : "arrow-right") : ""
                        Layout.preferredWidth: Kirigami.Units.iconSizes.small
                        Layout.preferredHeight: Kirigami.Units.iconSizes.small
                        opacity: 0.7
                    }
                    Kirigami.Icon {
                        source: row.iconName
                        Layout.preferredWidth: Kirigami.Units.iconSizes.small
                        Layout.preferredHeight: Kirigami.Units.iconSizes.small
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: row.name
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                }

                HoverHandler {
                    id: rowHover
                    cursorShape: Qt.PointingHandCursor
                }
                TapHandler {
                    acceptedButtons: Qt.LeftButton
                    onTapped: {
                        browser.revealedPath = "";
                        row.isDir ? tree.toggle(row.index) : browser.openRequested(row.path);
                    }
                }
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: {
                        contextMenu.path = row.path;
                        contextMenu.isDir = row.isDir;
                        contextMenu.popup();
                    }
                }
            }

            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.gridUnit * 2
                visible: list.count === 0
                icon.name: "folder"
                text: i18n("This folder is empty")
            }
        }
    }

    QQC2.Menu {
        id: contextMenu
        property string path
        property bool isDir: false

        QQC2.MenuItem {
            text: i18n("Open in Viewer")
            icon.name: "document-preview"
            visible: !contextMenu.isDir
            onTriggered: browser.openRequested(contextMenu.path)
        }
        QQC2.MenuItem {
            text: i18n("Attach to Message")
            icon.name: "mail-attachment"
            onTriggered: browser.attachRequested(contextMenu.path)
        }
        QQC2.MenuItem {
            text: i18n("Open with Default App")
            icon.name: "document-open"
            onTriggered: FileUtils.openExternally(contextMenu.path)
        }
        QQC2.MenuItem {
            text: i18n("Copy Path")
            icon.name: "edit-copy"
            onTriggered: FileUtils.copyToClipboard(contextMenu.path)
        }
    }
}
