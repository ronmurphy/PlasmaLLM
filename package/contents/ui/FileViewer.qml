import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import org.kde.syntaxhighlighting
import io.github.plasmallm.backend
import "utils.js" as Utils

// Read-only viewer for code (syntax highlighted, line numbers) and images,
// with a strip of recently opened files. Reloads when the agent edits a file.
ColumnLayout {
    id: viewer

    required property AgentSession session

    signal attachRequested(string path)

    property var openFiles: []
    property string currentPath
    property string kind: "none" // none | text | image | binary | missing | directory
    property string textContent
    property bool truncated: false
    property bool wrap: false
    property bool fitImage: true
    // The highlighted lines (from 1), when above 0.
    property int highlightLine: 0
    property int highlightEnd: 0
    // You clicked in the text since it loaded (get_selection reports the line).
    property bool userCursor: false

    // Text from the chat (a long tool card's details) instead of a file. It
    // has one place in the strip: the next one replaces it.
    readonly property string chatTextKey: "plasmallm:chat-text"
    property string chatTextTitle
    property string chatText
    property string chatTextLanguage
    readonly property bool showingChatText: currentPath === chatTextKey

    function openText(title, text, language) {
        chatTextTitle = title;
        chatText = text;
        chatTextLanguage = language || "";
        open(chatTextKey, 0);
    }

    readonly property int maxBytes: 1024 * 1024
    readonly property bool darkTheme: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Dark
    readonly property string lineNumbers: {
        if (kind !== "text") {
            return "";
        }
        const count = textContent.length === 0 ? 1 : textContent.split("\n").length;
        const numbers = new Array(count);
        for (let i = 0; i < count; ++i) {
            numbers[i] = i + 1;
        }
        return numbers.join("\n");
    }

    // Opens `path`, scrolled to `line` with `line` to `endLine` highlighted.
    function open(path, line, endLine) {
        if (!path) {
            return;
        }
        const others = openFiles.filter(p => p !== path);
        openFiles = [path].concat(others).slice(0, 12);
        currentPath = path;
        load();
        highlightLine = line > 0 ? line : 0;
        highlightEnd = endLine > highlightLine ? endLine : highlightLine;
        if (line > 0) {
            Qt.callLater(goToLine, line);
        } else {
            textScroll.contentItem.contentY = 0;
        }
    }

    function close(path) {
        openFiles = openFiles.filter(p => p !== path);
        if (path === chatTextKey) {
            chatText = "";
        }
        if (path === currentPath) {
            if (openFiles.length > 0) {
                open(openFiles[0], 0);
            } else {
                currentPath = "";
                kind = "none";
                textContent = "";
                noteSelection();
            }
        }
    }

    function load() {
        userCursor = false;
        if (showingChatText) {
            kind = "text";
            textContent = chatText;
            truncated = false;
            selectionTimer.stop();
            noteSelection();
            return;
        }
        kind = FileUtils.fileKind(currentPath);
        truncated = false;
        if (kind === "text") {
            const result = FileUtils.readTextFile(currentPath, maxBytes);
            textContent = result.ok ? result.text : "";
            truncated = result.ok && result.truncated;
        } else {
            textContent = "";
        }
        if (kind === "image") {
            image.source = "";
            image.source = FileUtils.fileUrl(currentPath);
        }
        selectionTimer.stop();
        noteSelection(); // at once, so get_selection right after show sees the file
    }

    // Where `line` (from 1) starts in the text.
    function lineStart(line) {
        const text = codeEdit.text;
        let pos = 0;
        for (let i = 1; i < line; ++i) {
            const next = text.indexOf("\n", pos);
            if (next < 0) {
                break;
            }
            pos = next + 1;
        }
        return pos;
    }

    function goToLine(line) {
        if (kind !== "text" || line <= 0) {
            return;
        }
        const first = codeEdit.positionToRectangle(lineStart(line));
        const last = highlightEnd > line ? codeEdit.positionToRectangle(lineStart(highlightEnd)) : first;
        lineHighlight.y = first.y;
        lineHighlight.height = last.y + last.height - first.y;
        // The start a third of the way down; a range too long for that starts near the top.
        const top = lineHighlight.height <= textScroll.height * 2 / 3 ? first.y - textScroll.height / 3 : first.y - first.height * 2;
        const flick = textScroll.contentItem;
        flick.contentY = Math.max(0, Math.min(top, flick.contentHeight - flick.height));
    }

    // Tells the session what you selected, for the agent's get_selection.
    function noteSelection() {
        // For the agent: a file's path, or what the chat's text is.
        const shown = showingChatText ? "the details of the tool card \"" + chatTextTitle + "\" in the chat" : currentPath;
        const selected = codeEdit.selectedText.split(String.fromCharCode(0x2029)).join("\n");
        if (kind !== "text" || selected.length === 0) {
            // No selection: the file shown, and the line you last clicked.
            const cursorLine = kind === "text" && userCursor ? codeEdit.text.substring(0, codeEdit.cursorPosition).split("\n").length : 0;
            session.noteSelection("viewer", "", currentPath ? {path: shown, cursorLine: cursorLine} : {});
            return;
        }
        const startLine = codeEdit.text.substring(0, codeEdit.selectionStart).split("\n").length;
        // A selection ending at a line's start doesn't take in that line.
        const breaks = selected.split("\n").length - 1 - (selected.endsWith("\n") ? 1 : 0);
        session.noteSelection("viewer", selected, {path: shown, startLine: startLine, endLine: startLine + Math.max(0, breaks)});
    }

    // Finding the lines counts through the file: wait until the selection rests.
    Timer {
        id: selectionTimer
        interval: 250
        onTriggered: viewer.noteSelection()
    }

    Connections {
        target: viewer.session
        function onFileChanged(path) {
            if (path === viewer.currentPath) {
                const y = textScroll.contentItem.contentY;
                viewer.load();
                Qt.callLater(() => textScroll.contentItem.contentY = y);
            }
        }
    }

    spacing: 0

    // Open files.
    Flickable {
        Layout.fillWidth: true
        Layout.preferredHeight: visible ? fileStrip.implicitHeight + Kirigami.Units.smallSpacing : 0
        visible: viewer.openFiles.length > 1
        contentWidth: fileStrip.implicitWidth
        clip: true
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds

        Row {
            id: fileStrip
            spacing: Kirigami.Units.smallSpacing
            leftPadding: Kirigami.Units.smallSpacing
            topPadding: Kirigami.Units.smallSpacing

            Repeater {
                model: viewer.openFiles
                delegate: Rectangle {
                    required property string modelData
                    readonly property bool current: modelData === viewer.currentPath
                    radius: Kirigami.Units.cornerRadius
                    color: current ? Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g, Kirigami.Theme.highlightColor.b, 0.25)
                                   : Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.06)
                    implicitWidth: tabRow.implicitWidth + Kirigami.Units.smallSpacing * 2
                    implicitHeight: tabRow.implicitHeight
                    width: implicitWidth
                    height: implicitHeight

                    RowLayout {
                        id: tabRow
                        anchors.centerIn: parent
                        spacing: 0
                        QQC2.Label {
                            text: modelData === viewer.chatTextKey ? viewer.chatTextTitle : FileUtils.fileName(modelData)
                            Layout.maximumWidth: Kirigami.Units.gridUnit * 9
                            elide: Text.ElideMiddle
                            Layout.leftMargin: Kirigami.Units.smallSpacing
                        }
                        QQC2.ToolButton {
                            icon.name: "tab-close"
                            text: i18n("Close")
                            display: QQC2.AbstractButton.IconOnly
                            implicitHeight: Kirigami.Units.gridUnit * 1.3
                            implicitWidth: implicitHeight
                            onClicked: viewer.close(modelData)
                        }
                    }
                    TapHandler {
                        onTapped: viewer.open(modelData, 0)
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        visible: viewer.currentPath.length > 0
        spacing: 0

        Kirigami.Icon {
            source: viewer.showingChatText ? "view-list-text" : FileUtils.iconName(viewer.currentPath)
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
            Layout.rightMargin: Kirigami.Units.smallSpacing
        }
        QQC2.Label {
            Layout.fillWidth: true
            text: viewer.showingChatText ? viewer.chatTextTitle : FileUtils.displayPath(viewer.currentPath, viewer.session.workingDirectory)
            elide: Text.ElideLeft
            font.weight: Font.DemiBold
            QQC2.ToolTip.text: viewer.showingChatText ? i18n("From the chat: %1", viewer.chatTextTitle) : viewer.currentPath
            QQC2.ToolTip.visible: pathHover.hovered
            HoverHandler {
                id: pathHover
            }
        }
        QQC2.Label {
            visible: viewer.kind === "image" && image.status === Image.Ready
            text: image.sourceSize.width + "×" + image.sourceSize.height
            font: Kirigami.Theme.smallFont
            opacity: 0.7
            Layout.rightMargin: Kirigami.Units.smallSpacing
        }
        QQC2.ToolButton {
            visible: viewer.kind === "text"
            icon.name: "text-wrap"
            text: i18n("Wrap lines")
            display: QQC2.AbstractButton.IconOnly
            checkable: true
            checked: viewer.wrap
            onToggled: viewer.wrap = checked
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            visible: viewer.kind === "image"
            icon.name: viewer.fitImage ? "zoom-original" : "zoom-fit-best"
            text: viewer.fitImage ? i18n("Actual size") : i18n("Fit to panel")
            display: QQC2.AbstractButton.IconOnly
            onClicked: viewer.fitImage = !viewer.fitImage
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            visible: !viewer.showingChatText
            icon.name: "view-refresh"
            text: i18n("Reload")
            display: QQC2.AbstractButton.IconOnly
            onClicked: viewer.load()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            visible: !viewer.showingChatText
            icon.name: "mail-attachment"
            text: i18n("Attach to message")
            display: QQC2.AbstractButton.IconOnly
            onClicked: viewer.attachRequested(viewer.currentPath)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        QQC2.ToolButton {
            visible: !viewer.showingChatText
            icon.name: "document-open"
            text: i18n("Open with default app")
            display: QQC2.AbstractButton.IconOnly
            onClicked: FileUtils.openExternally(viewer.currentPath)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
        // The strip above, with its own ones, only shows with several files.
        QQC2.ToolButton {
            objectName: "viewerClose"
            icon.name: "window-close-symbolic"
            text: i18n("Close")
            display: QQC2.AbstractButton.IconOnly
            onClicked: viewer.close(viewer.currentPath)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
        }
    }

    Kirigami.Separator {
        Layout.fillWidth: true
        visible: viewer.currentPath.length > 0
    }

    QQC2.Label {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        visible: viewer.truncated
        text: i18n("Showing the first %1 of this file.", FileUtils.formatSize(viewer.maxBytes))
        font: Kirigami.Theme.smallFont
        opacity: 0.7
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        currentIndex: viewer.kind === "text" ? 1 : viewer.kind === "image" ? 2 : 0

        // 0: nothing to show
        Item {
            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.gridUnit * 2
                icon.name: viewer.kind === "none" ? "document-preview" : "documentinfo"
                text: viewer.kind === "none" ? i18n("No file open")
                    : viewer.kind === "missing" ? i18n("This file no longer exists")
                    : viewer.kind === "directory" ? i18n("This is a folder")
                    : i18n("This file can't be previewed")
                explanation: viewer.kind === "none" ? i18n("Pick a file in the Files tab, or click a file in the chat.") : ""
                helpfulAction: viewer.kind === "binary" ? openExternalAction : null

                Kirigami.Action {
                    id: openExternalAction
                    text: i18n("Open with Default App")
                    icon.name: "document-open"
                    onTriggered: FileUtils.openExternally(viewer.currentPath)
                }
            }
        }

        // 1: code
        QQC2.ScrollView {
            id: textScroll
            contentWidth: viewer.wrap ? availableWidth : codeRow.implicitWidth
            contentHeight: codeRow.implicitHeight

            Row {
                id: codeRow
                width: viewer.wrap ? textScroll.availableWidth : implicitWidth

                Text {
                    id: gutter
                    visible: !viewer.wrap
                    text: viewer.lineNumbers
                    font: Kirigami.Theme.fixedWidthFont
                    color: Kirigami.Theme.textColor
                    opacity: 0.4
                    horizontalAlignment: Text.AlignRight
                    leftPadding: Kirigami.Units.smallSpacing
                    rightPadding: Kirigami.Units.smallSpacing * 2
                    topPadding: codeEdit.topPadding
                }

                TextEdit {
                    id: codeEdit
                    width: viewer.wrap ? codeRow.width : implicitWidth
                    text: viewer.textContent
                    textFormat: TextEdit.PlainText
                    wrapMode: viewer.wrap ? TextEdit.WrapAtWordBoundaryOrAnywhere : TextEdit.NoWrap
                    readOnly: true
                    selectByMouse: true
                    persistentSelection: true
                    onSelectedTextChanged: selectionTimer.restart()
                    onCursorPositionChanged: {
                        // Only your clicks count, not the cursor moving as a file loads.
                        if (activeFocus) {
                            viewer.userCursor = true;
                            selectionTimer.restart();
                        }
                    }
                    font: Kirigami.Theme.fixedWidthFont
                    color: Kirigami.Theme.textColor
                    selectionColor: Kirigami.Theme.highlightColor
                    selectedTextColor: Kirigami.Theme.highlightedTextColor
                    topPadding: Kirigami.Units.smallSpacing
                    rightPadding: Kirigami.Units.largeSpacing
                    bottomPadding: Kirigami.Units.largeSpacing

                    CopyMenu {
                        whole: viewer.textContent
                    }

                    Rectangle {
                        id: lineHighlight
                        z: -1
                        x: 0
                        width: Math.max(codeEdit.width, textScroll.availableWidth)
                        visible: viewer.highlightLine > 0
                        color: Kirigami.Theme.highlightColor
                        opacity: 0.18
                    }
                }
            }
        }

        // 2: image
        QQC2.ScrollView {
            id: imageScroll
            QQC2.ScrollBar.horizontal.policy: viewer.fitImage ? QQC2.ScrollBar.AlwaysOff : QQC2.ScrollBar.AsNeeded
            QQC2.ScrollBar.vertical.policy: viewer.fitImage ? QQC2.ScrollBar.AlwaysOff : QQC2.ScrollBar.AsNeeded
            contentWidth: viewer.fitImage ? availableWidth : Math.max(image.sourceSize.width, availableWidth)
            contentHeight: viewer.fitImage ? availableHeight : Math.max(image.sourceSize.height, availableHeight)

            Item {
                width: imageScroll.contentWidth
                height: imageScroll.contentHeight

                // Checkerboard-ish backdrop so transparent images stay visible.
                Rectangle {
                    anchors.centerIn: image
                    width: image.paintedWidth
                    height: image.paintedHeight
                    visible: image.status === Image.Ready
                    color: Qt.rgba(0.5, 0.5, 0.5, 0.15)
                }
                Image {
                    id: image
                    anchors.centerIn: parent
                    asynchronous: true
                    cache: false
                    fillMode: Image.PreserveAspectFit
                    width: viewer.fitImage ? Math.min(sourceSize.width, parent.width - Kirigami.Units.largeSpacing * 2) : sourceSize.width
                    height: viewer.fitImage ? Math.min(sourceSize.height, parent.height - Kirigami.Units.largeSpacing * 2) : sourceSize.height
                }
                QQC2.Label {
                    anchors.centerIn: parent
                    visible: image.status === Image.Error
                    text: i18n("This image could not be loaded.")
                }
            }
        }
    }

    SyntaxHighlighter {
        textEdit: codeEdit
        // Skip highlighting for very large files to keep the shell responsive.
        definition: viewer.kind !== "text" || viewer.textContent.length >= 400000 ? ""
                  : viewer.showingChatText ? Utils.syntaxName(viewer.chatTextLanguage)
                  : Repository.definitionForFileName(viewer.currentPath)
        theme: Repository.defaultTheme(viewer.darkTheme ? Repository.DarkTheme : Repository.LightTheme)
    }
}
