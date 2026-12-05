import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// One entry of a tool call's content: diff, terminal, text, image or resource.
Item {
    id: view

    property var entry: ({})
    property AgentSession session

    signal openFileRequested(string path, int line)
    // A diff with lines cut short, in full in the Viewer.
    signal openTextRequested(string title, string text, string language)

    implicitHeight: entryLoader.item ? entryLoader.item.implicitHeight : 0

    Loader {
        id: entryLoader
        width: parent.width
        sourceComponent: {
            switch (view.entry.type) {
            case "diff":
                return diffComponent;
            case "terminal":
                return terminalComponent;
            case "text":
                return textComponent;
            case "image":
                return imageComponent;
            case "resource":
                return resourceComponent;
            case "link":
                return linkComponent;
            }
            return null;
        }
    }

    Component {
        id: diffComponent
        DiffView {
            path: view.entry.path
            lines: view.entry.lines
            isNew: view.entry.isNew
            added: view.entry.added
            removed: view.entry.removed
            truncated: view.entry.truncated
            root: view.session ? view.session.workingDirectory : ""
            onOpenRequested: line => view.openFileRequested(view.entry.path, line)
            onFullDiffRequested: view.openTextRequested(FileUtils.displayPath(view.entry.path, view.session ? view.session.workingDirectory : ""),
                                                        Utils.diffText(view.entry.path, view.entry.lines, view.entry.truncated,
                                                                       n => i18np("%1 unchanged line", "%1 unchanged lines", n),
                                                                       i18n("(The diff is too long to show in full.)")),
                                                        "diff")
        }
    }

    Component {
        id: terminalComponent
        TerminalView {
            output: view.entry.output || ""
            exitCode: view.entry.exitCode === undefined ? -1 : view.entry.exitCode
            exited: !!view.entry.exited
        }
    }

    Component {
        id: textComponent
        MarkdownView {
            text: view.entry.text || ""
            onLinkActivated: link => link.startsWith("file:") ? view.openFileRequested(FileUtils.localPath(link), 0) : Qt.openUrlExternally(link)
        }
    }

    Component {
        id: imageComponent
        // An Item around the Image: the card sizes itself from implicitHeight,
        // and an Image's own (read-only) one is the picture's full height.
        Item {
            implicitHeight: image.sourceSize.width > 0
                            ? Math.min(image.sourceSize.height, width * image.sourceSize.height / image.sourceSize.width, Kirigami.Units.gridUnit * 28)
                            : 0
            Image {
                id: image
                anchors.fill: parent
                source: view.entry.source
                asynchronous: true
                fillMode: Image.PreserveAspectFit
                horizontalAlignment: Image.AlignLeft
                TapHandler {
                    onTapped: view.openFileRequested(FileUtils.localPath(view.entry.source), 0)
                }
                HoverHandler {
                    id: imageHover
                    cursorShape: Qt.PointingHandCursor
                }
                QQC2.ToolTip.text: i18n("Open in the viewer")
                QQC2.ToolTip.visible: imageHover.hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
        }
    }

    Component {
        id: resourceComponent
        ColumnLayout {
            spacing: Kirigami.Units.smallSpacing
            QQC2.Label {
                text: FileUtils.displayPath(FileUtils.localPath(view.entry.uri), view.session ? view.session.workingDirectory : "")
                font: Kirigami.Theme.smallFont
                opacity: 0.7
            }
            CodeBlock {
                Layout.fillWidth: true
                code: view.entry.text || ""
                language: (view.entry.uri || "").split(".").pop()
                showHeader: false
            }
        }
    }

    Component {
        id: linkComponent
        RowLayout {
            QQC2.ToolButton {
                text: view.entry.name || view.entry.uri
                icon.name: "document-open"
                onClicked: {
                    const uri = view.entry.uri || "";
                    if (uri.startsWith("file:")) {
                        view.openFileRequested(FileUtils.localPath(uri), 0);
                    } else {
                        Qt.openUrlExternally(uri);
                    }
                }
            }
            Item {
                Layout.fillWidth: true
            }
        }
    }
}
