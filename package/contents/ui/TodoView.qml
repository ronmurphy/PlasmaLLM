import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The To do tab: the project's to-do list (TASKLIST.md in the project
// folder), which you and the agent share and which lasts across chats. (The
// agent's steps for the task at hand are in the Plan tab.)
ColumnLayout {
    id: todoView

    required property AgentSession session

    signal openRequested(string path, int line)

    property string error: ""
    property bool confirmClear: false
    // The "Show animations" setting.
    property bool animate: true
    // The app's own lengths (ms): Kirigami's follow KDE's animation speed,
    // which many set fast for window effects (a quarter of normal made the
    // slide too quick to see). KDE's "Instant" (Kirigami's at 0) still turns
    // them off.
    readonly property bool motion: animate && Kirigami.Units.longDuration > 0
    readonly property int tickPause: 150
    readonly property int slideTime: 450
    readonly property int glideTime: 250
    readonly property int fadeTime: 300

    // The "Ticked … / Undo" strip shows or hides only once a row has slid
    // away: the list getting shorter or taller at that moment makes Qt drop
    // the slide.
    readonly property bool hasLastChange: todo.lastChange.length > 0
    property bool lastChangeShown: false
    onHasLastChangeChanged: {
        if (motion) {
            lastChangeDelay.restart();
        } else {
            lastChangeShown = hasLastChange;
        }
    }
    Timer {
        id: lastChangeDelay
        interval: todoView.tickPause + todoView.slideTime + todoView.glideTime
        onTriggered: todoView.lastChangeShown = todoView.hasLastChange
    }

    // Shows what went wrong, if anything (the list's methods return it).
    function report(message) {
        error = message || "";
    }

    function addItem() {
        const section = sectionBox.visible && sectionBox.currentIndex > 0 ? todo.sections[sectionBox.currentIndex - 1] : "";
        const message = todo.add(addField.text, section);
        report(message);
        if (!message) {
            addField.clear();
        }
    }

    spacing: 0

    TodoList {
        id: todo
        folder: todoView.session.workingDirectory
        onListChanged: todoView.confirmClear = false
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        Kirigami.Icon {
            source: "view-task"
            Layout.preferredWidth: Kirigami.Units.iconSizes.small
            Layout.preferredHeight: Kirigami.Units.iconSizes.small
        }
        QQC2.Label {
            Layout.fillWidth: true
            text: todo.exists ? i18n("%1 open · %2 done", todo.openCount, todo.doneCount) : i18n("To do")
            elide: Text.ElideRight
            font.weight: Font.DemiBold
        }
        QQC2.CheckBox {
            visible: todo.doneCount > 0
            text: i18n("Hide done")
            checked: todo.hideDone
            onToggled: todo.hideDone = checked
        }
        QQC2.ToolButton {
            visible: todo.doneCount > 0
            icon.name: "edit-clear-history"
            icon.color: todoView.confirmClear ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.textColor
            text: todoView.confirmClear ? i18n("Delete the done items") : i18n("Clear done…")
            display: todoView.confirmClear ? QQC2.AbstractButton.TextBesideIcon : QQC2.AbstractButton.IconOnly
            onClicked: {
                if (todoView.confirmClear) {
                    todoView.confirmClear = false;
                    todoView.report(todo.clearDone());
                } else {
                    todoView.confirmClear = true;
                }
            }
            QQC2.ToolTip.text: todoView.confirmClear ? i18n("Click again to delete every ticked item") : i18n("Delete the ticked items")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        QQC2.ToolButton {
            visible: todo.exists
            icon.name: "document-open"
            text: i18n("Open TASKLIST.md")
            display: QQC2.AbstractButton.IconOnly
            onClicked: todoView.openRequested(todo.filePath, 0)
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        visible: todoView.error.length > 0
        type: Kirigami.MessageType.Error
        text: todoView.error
        showCloseButton: true
        onVisibleChanged: {
            if (!visible) {
                todoView.error = "";
            }
        }
    }

    QQC2.ScrollView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        QQC2.ScrollBar.horizontal.policy: QQC2.ScrollBar.AlwaysOff
        // Room for the scrollbar even when it is hidden: the list getting
        // wider when it goes (e.g. once the done items are hidden) would make
        // Qt drop the rows' slide.
        leftPadding: mirrored && !Kirigami.Settings.isMobile ? QQC2.ScrollBar.vertical.width : 0
        rightPadding: !mirrored && !Kirigami.Settings.isMobile ? QQC2.ScrollBar.vertical.width : 0

        ListView {
            id: listView
            model: todo
            clip: true
            topMargin: Kirigami.Units.smallSpacing
            bottomMargin: Kirigami.Units.smallSpacing
            leftMargin: Kirigami.Units.smallSpacing
            rightMargin: Kirigami.Units.smallSpacing
            boundsBehavior: Flickable.StopAtBounds
            readonly property real rowWidth: width - leftMargin - rightMargin

            // A ticked item (with Hide done on) shows its tick, then slides off
            // to the side while the rows below glide up; new items fade in. The
            // list reports single rows removed or added, which these need.
            // The view must keep its size meanwhile (see lastChangeShown).
            add: todoView.motion ? fadeIn : null
            addDisplaced: todoView.motion ? makeRoom : null
            remove: todoView.motion ? slideOff : null
            removeDisplaced: todoView.motion ? closeGap : null

            // Qt leaves a row where it was when its animation started: a row
            // above it that changes height meanwhile (rewrapped, folded) would
            // end up drawn over it. So the rows are placed again once an
            // animation ends. Changing the spacing makes the list do that;
            // its forceLayout() does nothing then.
            function placeRows() {
                const s = spacing;
                spacing = s + 1;
                spacing = s;
            }

            property Transition fadeIn: Transition {
                onRunningChanged: if (!running) listView.placeRows()
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: todoView.fadeTime }
            }
            property Transition makeRoom: Transition {
                onRunningChanged: if (!running) listView.placeRows()
                NumberAnimation { property: "y"; duration: todoView.glideTime; easing.type: Easing.OutQuad }
                // An item still fading in when it is moved must end up fully shown.
                NumberAnimation { property: "opacity"; to: 1; duration: todoView.glideTime }
            }
            property Transition slideOff: Transition {
                SequentialAnimation {
                    PauseAnimation { duration: todoView.tickPause }
                    ParallelAnimation {
                        NumberAnimation { property: "x"; to: listView.width; duration: todoView.slideTime; easing.type: Easing.InOutCubic }
                        // Fully shown while it moves, so you see it slide; it
                        // fades only on the last stretch.
                        SequentialAnimation {
                            PauseAnimation { duration: todoView.slideTime * 0.6 }
                            NumberAnimation { property: "opacity"; to: 0; duration: todoView.slideTime * 0.4 }
                        }
                    }
                }
            }
            property Transition closeGap: Transition {
                onRunningChanged: if (!running) listView.placeRows()
                SequentialAnimation {
                    // The rows below start up once the item is half gone.
                    PauseAnimation { duration: todoView.tickPause + todoView.slideTime / 2 }
                    NumberAnimation { property: "y"; duration: todoView.glideTime; easing.type: Easing.OutQuad }
                }
                NumberAnimation { property: "opacity"; to: 1; duration: todoView.glideTime }
            }

            delegate: TodoRow {
                width: listView.rowWidth
                list: todo
                onReported: message => todoView.report(message)
            }

            Kirigami.PlaceholderMessage {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.gridUnit * 2
                visible: listView.count === 0
                icon.name: "view-task"
                text: !todo.folder ? i18n("No project folder") : todo.exists ? i18n("Nothing to do") : i18n("No to-do list yet")
                explanation: !todo.folder ? i18n("Open a folder to keep a to-do list for it.")
                    : todo.exists && todo.hideDone ? i18n("Everything on the list is done.")
                    : i18n("Add what is still to be done below, or ask the agent to. The list is kept in TASKLIST.md in the project folder, so it lasts across chats.")
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Kirigami.Units.smallSpacing
        Layout.rightMargin: Kirigami.Units.smallSpacing
        visible: todoView.lastChangeShown
        spacing: Kirigami.Units.smallSpacing

        QQC2.Label {
            Layout.fillWidth: true
            text: todo.lastChange
            elide: Text.ElideRight
            font: Kirigami.Theme.smallFont
            opacity: 0.8
        }
        QQC2.ToolButton {
            icon.name: "edit-undo"
            text: i18n("Undo")
            onClicked: todoView.report(todo.undo())
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.smallSpacing
        visible: todo.folder.length > 0
        spacing: Kirigami.Units.smallSpacing

        QQC2.TextField {
            id: addField
            Layout.fillWidth: true
            placeholderText: i18n("Add an item…")
            onAccepted: todoView.addItem()
        }
        QQC2.ComboBox {
            id: sectionBox
            visible: todo.sections.length > 0
            implicitWidth: Kirigami.Units.gridUnit * 8
            implicitHeight: addField.implicitHeight
            model: [i18n("At the end")].concat(todo.sections)
            QQC2.ToolTip.text: i18n("Where to add it")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
        QQC2.ToolButton {
            icon.name: "list-add"
            text: i18n("Add")
            display: QQC2.AbstractButton.IconOnly
            enabled: addField.text.trim().length > 0
            onClicked: todoView.addItem()
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
        }
    }
}
