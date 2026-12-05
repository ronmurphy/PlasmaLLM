pragma ComponentBehavior: Bound

import QtQuick
import QtQml
import QtQuick.Window
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// The tabs' agents as pixel people, as DroidACP draws them on the phone (the
// same sprites, src/pixelsprites.*): each posed by what it's doing, this tab's
// highlighted. A click on another brings its tab to the front. In the window,
// a right-click or a long press sends one to the break room at the strip's
// end (TASKLIST item 31): only where it's shown, its agent works on; the room
// lists who's there, and picking one brings it back. As on DroidACP, a
// person's menu and the room's ✕ also close the tab (item 61).
Item {
    id: strip

    required property AgentSession session
    // Every tab's agent in the window (phone access knows them).
    property var sessions: []
    // The window's tabs (see FullRepresentation.chatTabs); null without tabs.
    property var chatTabs: null
    // A person's "Send a Message to …": that tab's chip in the message box.
    signal messageWanted(string tabId)
    // The people move a little (thinking dots, a Zzz, a blink), in step
    // with DroidACP's: the "Show animations" setting.
    property bool animated: false
    // "Pixel people only" (no tab bar): each carries its tab's name, and a
    // "+" at the end opens a new tab.
    property bool named: false
    // The clock for the cache meters (item 60): their minutes, a few times a minute.
    property double now: Date.now()
    Timer {
        interval: 20000
        repeat: true
        running: strip.visible
        triggeredOnStart: true
        onTriggered: strip.now = Date.now()
    }

    readonly property var all: sessions.length > 0 ? sessions : [session]
    // The window's tabs only: one chat alone has no room.
    readonly property bool hasRoom: chatTabs !== null && sessions.length > 0
    readonly property var people: hasRoom ? all.filter(s => !s.onBreak) : all
    readonly property var onBreak: hasRoom ? all.filter(s => s.onBreak) : []
    // The window's only tab can't be closed, as its tab bar shows no ✕ then.
    readonly property bool canClose: hasRoom && all.length > 1

    function personName(look) {
        return look.agentLabel ? i18n("%1 (%2)", look.name, look.agentLabel) : look.name;
    }

    // Opens a menu just above an item (the strip is at the bottom). Bound to
    // its height, which isn't known before it first shows: placing it by
    // implicitHeight left it over the item the first time.
    function popupAbove(menu, item) {
        menu.parent = item;
        menu.x = 0;
        menu.y = Qt.binding(() => -menu.height);
        menu.open();
    }

    // Does a menu's action once the menu has faded out: changing who it
    // lists while it fades left only the break room's heading showing.
    function afterMenu(menu, action) {
        if (menu.visible) {
            menu.afterClose = action;
        } else {
            action();
        }
    }

    // The break room and the "+" stay in sight at the end, and only the people
    // scroll, sliding under the room's edge (DroidACP's "A3",
    // item 62): before, many tabs pushed the room off the strip.
    readonly property real fixedWidth: fixed.implicitWidth
    readonly property real gap: fixedWidth > 0 ? Kirigami.Units.smallSpacing : 0
    readonly property bool crowded: row.implicitWidth + gap + fixedWidth > width

    implicitHeight: Math.max(row.implicitHeight, fixed.implicitHeight)

    Flickable {
        id: peopleView
        width: strip.crowded ? Math.max(0, strip.width - strip.fixedWidth) : row.implicitWidth
        height: parent.height
        contentWidth: row.implicitWidth
        contentHeight: height
        // Scrolled to the end, the last person stops short of the room.
        rightMargin: strip.crowded && strip.fixedWidth > 0 ? Kirigami.Units.smallSpacing * 2 : 0
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        // This tab's person stays in sight when the people don't all fit:
        // a new tab's person is the last, under the room otherwise.
        function showHere() {
            const cell = cells.itemAt(strip.people.indexOf(strip.session));
            if (!cell || !strip.crowded) {
                return;
            }
            const right = cell.x + cell.width + rightMargin - width;
            contentX = Math.max(0, Math.min(cell.x, Math.max(contentX, right)));
        }
        onWidthChanged: Qt.callLater(showHere)
        Connections {
            target: row
            function onImplicitWidthChanged() { Qt.callLater(peopleView.showHere); }
        }

        Row {
            id: row
            spacing: Kirigami.Units.smallSpacing

            Repeater {
                id: cells
                model: strip.people

                delegate: Item {
                    id: cell
                    required property AgentSession modelData
                    readonly property bool here: modelData === strip.session
                    readonly property var look: modelData.pixelLook
                    // Its tab in the window (ProjectTab), for the marks the tab bar has.
                    readonly property var tabItem: strip.chatTabs && strip.chatTabs.tabOf ? strip.chatTabs.tabOf(modelData) : null
                    readonly property var devices: tabItem ? tabItem.devices : []
                    readonly property bool finished: tabItem !== null && tabItem.activity === "finished"
                    // Its prompt cache: warm, cooling or cold (item 60).
                    // (Read again on the strip's clock, and at the time of a change.)
                    readonly property var cache: Utils.cacheState(modelData.promptCache, Math.max(strip.now, Date.now()),
                                                                  modelData.compactBeforeCold, i18n)
                    readonly property string label: {
                        const who = strip.personName(look);
                        const what = modelData.activityDetail ? i18n("%1: %2", modelData.activityText, modelData.activityDetail) : modelData.activityText;
                        let text = i18n("%1: %2", who, what);
                        if (strip.named && tabItem) {
                            text += "\n" + FileUtils.displayPath(tabItem.folder) + (tabItem.title ? "\n" + tabItem.title : "");
                        }
                        if (finished) {
                            text += "\n" + i18n("Finished, not seen yet");
                        }
                        if (tabItem && tabItem.devicesText) {
                            text += "\n" + tabItem.devicesText;
                        }
                        if (cache) {
                            text += "\n" + cache.lines.join("\n");
                        }
                        return text;
                    }

                    function activate() {
                        if (!here && strip.chatTabs) {
                            strip.chatTabs.showSession(modelData);
                        }
                    }

                    // Wider for a long name, up to about 14 letters (item 62).
                    width: Math.max(person.width, strip.named ? Math.min(nameLabel.implicitWidth, Kirigami.Units.gridUnit * 7) : 0)
                           + Kirigami.Units.smallSpacing * 2
                    height: person.height + Kirigami.Units.smallSpacing * 2 + (strip.named ? nameLabel.implicitHeight : 0)

                    Rectangle {
                        anchors.fill: parent
                        radius: Kirigami.Units.cornerRadius
                        color: Kirigami.Theme.highlightColor
                        opacity: cell.here ? 0.22 : mouse.containsMouse ? 0.1 : 0
                    }
                    PixelPerson {
                        id: person
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: Kirigami.Units.smallSpacing
                        width: 64
                        height: 72
                        look: cell.look
                        activity: cell.modelData.activity
                        // As phone access names the tab, so DroidACP shows the
                        // same frame.
                        personId: cell.modelData.tabId
                        animated: strip.animated
                    }
                    // A phone or tablet is on its tab's chat, as on the tab bar
                    // (items 61, 62): one icon for both, with a green dot.
                    Rectangle {
                        visible: cell.devices.length > 0
                        x: 2
                        y: 2
                        width: Kirigami.Units.iconSizes.small + 6
                        height: width
                        radius: width / 2
                        color: Kirigami.Theme.backgroundColor
                        border.color: Kirigami.ColorUtils.linearInterpolation(Kirigami.Theme.backgroundColor, Kirigami.Theme.textColor, 0.6)
                        Kirigami.Icon {
                            anchors.centerIn: parent
                            width: Kirigami.Units.iconSizes.small
                            height: width
                            source: "smartphone"
                        }
                        Rectangle {
                            objectName: "deviceDot"
                            width: Kirigami.Units.smallSpacing * 2
                            height: width
                            radius: width / 2
                            x: parent.width - width * 0.75
                            y: parent.height - height * 0.75
                            color: Kirigami.Theme.positiveTextColor
                            border.color: Kirigami.Theme.backgroundColor
                        }
                    }
                    // Its prompt cache's meter (item 60), over the
                    // top row of the agent's bar under the person (PixelSprites::bar:
                    // 22 x 4 sprite pixels, outlined, the inner 20 in the agent's
                    // colours): six blocks of 10 minutes, the spent ones dark, so the
                    // agent's colours show through what's left; iced over, with frost
                    // above, once cold. The bar's bottom row stays the agent's. Placed
                    // as PixelPersonItem::paint draws the sprite: whole device pixels
                    // per sprite pixel, centred, standing on the bottom. Drawn here,
                    // not in the sprite, which DroidACP draws too.
                    Item {
                        id: meter
                        objectName: "cacheMeter"
                        // For tests: the blocks left, or "cold".
                        readonly property string text: !cell.cache ? "" : cell.cache.tone === "cold" ? "cold" : String(lit)
                        readonly property int lit: cell.cache ? Math.min(6, Math.ceil(cell.cache.minutes / 10)) : 0
                        readonly property bool cold: text === "cold"
                        readonly property real dpr: Screen.devicePixelRatio
                        readonly property int deviceWidth: Math.floor(person.width * dpr)
                        readonly property int deviceHeight: Math.floor(person.height * dpr)
                        readonly property int spriteScale: Math.max(1, Math.min(Math.floor(deviceWidth / 32), Math.floor(deviceHeight / 36)))
                        readonly property real px: spriteScale / dpr // one sprite pixel
                        // A block's left edge, in whole device pixels.
                        function edge(i) {
                            return Math.round(i * 20 * spriteScale / 6) / dpr;
                        }
                        visible: cell.cache !== null
                        x: person.x + (Math.floor((deviceWidth - 32 * spriteScale) / 2) + 6 * spriteScale) / dpr
                        y: person.y + (deviceHeight - 36 * spriteScale + 33 * spriteScale) / dpr
                        width: 20 * px
                        height: px

                        Repeater {
                            model: 6
                            Rectangle {
                                required property int index
                                visible: !meter.cold && index >= meter.lit
                                x: meter.edge(index)
                                width: meter.edge(index + 1) - x
                                height: meter.height
                                color: "#3e3e46"
                            }
                        }
                        // The gaps between blocks: a device pixel.
                        Repeater {
                            model: 5
                            Rectangle {
                                required property int index
                                visible: !meter.cold
                                x: meter.edge(index + 1) - width
                                width: 1 / meter.dpr
                                height: meter.height
                                color: "#26262c"
                            }
                        }
                        Rectangle {
                            visible: meter.cold
                            anchors.fill: parent
                            color: "#c8e6ff"
                        }
                        // Frost: three sparkles just above the bar.
                        Repeater {
                            model: meter.cold ? [3, 10, 17] : []
                            Item {
                                required property int modelData
                                x: modelData * meter.px
                                y: -3 * meter.px
                                Repeater {
                                    model: [[0, 0], [-1, 0], [1, 0], [0, -1], [0, 1]]
                                    Rectangle {
                                        required property var modelData
                                        x: modelData[0] * meter.px - width / 2
                                        y: modelData[1] * meter.px - height / 2
                                        width: meter.px / 2
                                        height: width
                                        color: "#6fb7ec" // a blue that shows on light and dark themes
                                    }
                                }
                            }
                        }
                    }
                    // A turn finished in its tab, not seen yet: the tab bar's green dot.
                    Rectangle {
                        visible: cell.finished
                        width: Kirigami.Units.smallSpacing * 2.5
                        height: width
                        radius: width / 2
                        x: parent.width - width - 3
                        y: person.y + person.height - height - 3
                        color: Kirigami.Theme.positiveTextColor
                    }
                    QQC2.Label {
                        id: nameLabel
                        visible: strip.named
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Kirigami.Units.smallSpacing / 2
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: cell.tabItem ? cell.tabItem.projectName : ""
                        font: Kirigami.Theme.smallFont
                        opacity: cell.here ? 1 : 0.7
                    }
                    MouseArea {
                        id: mouse
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        cursorShape: cell.here || !strip.chatTabs ? Qt.ArrowCursor : Qt.PointingHandCursor
                        onClicked: mouseEvent => {
                            if (mouseEvent.button === Qt.RightButton) {
                                cell.offerBreak();
                            } else {
                                cell.activate();
                            }
                        }
                        onPressAndHold: cell.offerBreak()
                    }
                    function offerBreak() {
                        if (strip.hasRoom) {
                            strip.popupAbove(breakMenu, cell);
                        }
                    }
                    QQC2.Menu {
                        id: breakMenu
                        property var afterClose: null
                        onClosed: if (breakMenu.afterClose) { const action = breakMenu.afterClose; breakMenu.afterClose = null; action(); }
                        QQC2.MenuItem {
                            text: i18n("Take a Break")
                            icon.name: "im-user-away"
                            onTriggered: {
                                const session = cell.modelData;
                                strip.afterMenu(breakMenu, () => session.onBreak = true);
                            }
                        }
                        // /msg's chip for that tab, in this tab's message box.
                        QQC2.MenuItem {
                            objectName: "messageTab"
                            visible: strip.session.noteBoard !== null && strip.sessions.length > 1
                            height: visible ? implicitHeight : 0
                            text: {
                                const tab = strip.session.tabsToMessage().find(t => t.tabId === cell.modelData.tabId);
                                return i18n("Send a Message to %1", tab ? tab.name : "");
                            }
                            icon.name: "mail-forward"
                            onTriggered: {
                                const tabId = cell.modelData.tabId;
                                strip.afterMenu(breakMenu, () => strip.messageWanted(tabId));
                            }
                        }
                        QQC2.MenuItem {
                            objectName: "closeTab"
                            visible: strip.canClose
                            height: visible ? implicitHeight : 0 // a menu keeps room for hidden items
                            text: i18n("Close the Tab")
                            icon.name: "tab-close"
                            onTriggered: {
                                const session = cell.modelData;
                                strip.afterMenu(breakMenu, () => strip.chatTabs.close(session));
                            }
                        }
                    }
                    QQC2.ToolTip.text: label
                    QQC2.ToolTip.visible: mouse.containsMouse && !breakMenu.visible // not over the menu's items
                    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                    Accessible.role: Accessible.Button
                    Accessible.name: label
                    Accessible.onPressAction: cell.activate()
                }
            }
        }
    }

    Row {
        id: fixed
        x: peopleView.width + (strip.crowded ? 0 : strip.gap)
        spacing: Kirigami.Units.smallSpacing

        // The break room, once someone is in it: a click lists who's there.
        Item {
            id: room
            visible: strip.onBreak.length > 0
            readonly property string label: i18np("Break room: %1 agent", "Break room: %1 agents", strip.onBreak.length)
            width: 64 + Kirigami.Units.smallSpacing * 2
            height: 72 + Kirigami.Units.smallSpacing * 2

            Rectangle {
                anchors.fill: parent
                radius: Kirigami.Units.cornerRadius
                color: Kirigami.Theme.backgroundColor
                border.color: Kirigami.ColorUtils.linearInterpolation(Kirigami.Theme.backgroundColor, Kirigami.Theme.textColor, 0.2)
                opacity: roomMouse.containsMouse ? 1 : 0.8
            }
            Column {
                anchors.centerIn: parent
                spacing: Kirigami.Units.smallSpacing
                Kirigami.Icon {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Kirigami.Units.iconSizes.medium
                    height: width
                    source: "im-user-away"
                }
                QQC2.Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: strip.onBreak.length
                }
            }
            MouseArea {
                id: roomMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: room.openMenu()
            }
            QQC2.ToolTip.text: label
            QQC2.ToolTip.visible: roomMouse.containsMouse && !roomMenu.visible
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            Accessible.role: Accessible.Button
            Accessible.name: label
            Accessible.onPressAction: room.openMenu()
            function openMenu() {
                strip.popupAbove(roomMenu, room);
            }

            QQC2.Menu {
                id: roomMenu
                property var afterClose: null
                onClosed: if (roomMenu.afterClose) { const action = roomMenu.afterClose; roomMenu.afterClose = null; action(); }
                QQC2.MenuItem {
                    text: i18n("In the break room:")
                    enabled: false
                }
                Instantiator {
                    model: strip.onBreak
                    delegate: QQC2.MenuItem {
                        id: away
                        required property AgentSession modelData
                        text: i18n("Back to Work: %1", strip.personName(modelData.pixelLook))
                        icon.name: "go-previous"
                        rightPadding: closeAway.visible ? closeAway.width + Kirigami.Units.smallSpacing * 2 : Kirigami.Units.smallSpacing
                        onTriggered: {
                            const session = away.modelData;
                            strip.afterMenu(roomMenu, () => session.onBreak = false);
                        }

                        // DroidACP's ✕ beside each person: closes the tab instead.
                        QQC2.ToolButton {
                            id: closeAway
                            objectName: "closeTab"
                            anchors.right: parent.right
                            anchors.rightMargin: Kirigami.Units.smallSpacing
                            anchors.verticalCenter: parent.verticalCenter
                            visible: strip.canClose
                            icon.name: "window-close-symbolic"
                            display: QQC2.AbstractButton.IconOnly
                            text: i18n("Close the Tab: %1", strip.personName(away.modelData.pixelLook))
                            QQC2.ToolTip.text: i18n("Close the Tab")
                            QQC2.ToolTip.visible: hovered
                            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                            onClicked: {
                                const session = away.modelData;
                                if (roomMenu.visible) {
                                    roomMenu.afterClose = () => strip.chatTabs.close(session);
                                    roomMenu.close();
                                } else {
                                    strip.chatTabs.close(session); // gone with its tab: nothing after this
                                }
                            }
                        }
                    }
                    onObjectAdded: (index, object) => roomMenu.insertItem(index + 1, object)
                    onObjectRemoved: (index, object) => roomMenu.removeItem(object)
                }
            }
        }

        // With no tab bar, its "new tab" button.
        QQC2.ToolButton {
            id: newTab
            visible: strip.named && !!strip.chatTabs.newTab
            height: 72 + Kirigami.Units.smallSpacing * 2
            icon.name: "tab-new"
            display: QQC2.AbstractButton.IconOnly
            text: i18n("Open a Project in a New Tab")
            QQC2.ToolTip.text: text
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            onClicked: strip.chatTabs.newTab(newTab)
        }
    }
}
