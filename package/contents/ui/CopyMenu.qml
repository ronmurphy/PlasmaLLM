import QtQuick
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// Right-click → Copy, for a text in the chat or the Viewer: put it in the
// (read-only) TextEdit, or in an item whose text can't be selected. It offers
// the selection, the link and the code under the pointer, and the whole text.
// The menu is made when asked for, so a long chat's rows carry none.
TapHandler {
    id: copyMenu

    // The whole text, e.g. a message as written; from `wholeText` when it
    // takes work to put together.
    property string whole
    property var wholeText: () => whole
    property string wholeLabel: i18n("Copy All")
    property string code

    readonly property TextEdit edit: parent as TextEdit

    readonly property Component menuComponent: Component {
        QQC2.Menu {
            id: menu

            property int start: 0
            property int end: 0
            property string link

            function add(name, label, run) {
                addAction(actionComponent.createObject(menu, { objectName: name, text: label, run: run }));
            }

            Component.onCompleted: {
                if (end > start) {
                    add("copySelection", i18n("Copy"), () => {
                        // A reply still being written loses its selection.
                        if (copyMenu.edit.selectedText === "") {
                            copyMenu.edit.select(start, end);
                        }
                        copyMenu.edit.copy();
                    });
                }
                if (link !== "") {
                    add("copyLink", i18n("Copy Link"), () => FileUtils.copyToClipboard(link));
                }
                if (copyMenu.code !== "") {
                    add("copyCode", i18n("Copy Code"), () => FileUtils.copyToClipboard(copyMenu.code));
                }
                const whole = copyMenu.wholeText();
                if (whole !== "") {
                    add("copyWhole", copyMenu.wholeLabel, () => FileUtils.copyToClipboard(whole));
                }
            }
            onClosed: destroy()

            Component {
                id: actionComponent
                QQC2.Action {
                    property var run
                    icon.name: "edit-copy"
                    onTriggered: run()
                }
            }
        }
    }

    acceptedButtons: Qt.RightButton
    onTapped: eventPoint => {
        const menu = menuComponent.createObject(parent, {
            objectName: "copyMenu",
            start: edit ? edit.selectionStart : 0,
            end: edit ? edit.selectionEnd : 0,
            link: edit ? edit.linkAt(eventPoint.position.x, eventPoint.position.y) : ""
        });
        if (menu.count > 0) {
            menu.popup(parent, eventPoint.position.x, eventPoint.position.y);
        } else {
            menu.destroy();
        }
    }
}
