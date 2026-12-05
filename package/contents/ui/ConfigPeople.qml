pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// Settings, Pixel people: the agents drawn as little people, and the looks
// they chose.
Kirigami.ScrollablePage {
    topPadding: 0
    id: page

    property bool cfg_showPixelPeople: true
    property bool cfg_showTabBar: true
    property alias cfg_dailyClothes: dailyClothesBox.checked

    // Not a setting: each agent designs its own, and a button here acts at
    // once (src/pixelpeople.cpp).
    PixelPeople {
        id: pixelPeople
    }

    Kirigami.FormLayout {
        // The window: tabs, pixel people or both (never neither).
        QQC2.ComboBox {
            id: switchTabsBox
            Kirigami.FormData.label: i18n("Switch tabs with:")
            model: [i18n("Tab bar and pixel people"), i18n("Tab bar only"), i18n("Pixel people only")]
            currentIndex: !page.cfg_showPixelPeople ? 1 : !page.cfg_showTabBar ? 2 : 0
            onActivated: index => {
                page.cfg_showTabBar = index !== 2;
                page.cfg_showPixelPeople = index !== 1;
            }
        }
        QQC2.CheckBox {
            id: dailyClothesBox
            text: i18n("Let agents choose their clothes each day")
            QQC2.ToolTip.text: i18n("Shirt, accessories and letter, once a day if they like; skin and hair stay. Your first message of the day reminds them.")
            QQC2.ToolTip.visible: hovered
        }
        SettingNote {
            text: i18n("Plasma LLM and DroidACP draw each tab's agent as a pixel person, posed by what it's doing; tap one to open its chat. Each agent designs its own once for each project, as it sees itself, and may change its clothes once a day. If you let it choose again, its next chat offers it the choice.")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        ColumnLayout {
            Kirigami.FormData.label: i18n("Their looks:")
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                visible: pixelPeople.people.length === 0
                text: i18n("No agent has designed one yet.")
            }
            Repeater {
                model: pixelPeople.people
                delegate: RowLayout {
                    id: personRow
                    required property var modelData
                    Layout.fillWidth: true

                    QQC2.Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: i18n("%1 in %2: %3", personRow.modelData.agentTitle, FileUtils.displayPath(personRow.modelData.folder), personRow.modelData.description)
                    }
                    QQC2.Button {
                        text: i18n("Let It Choose Again")
                        onClicked: pixelPeople.forget(personRow.modelData.agent, personRow.modelData.folder)
                    }
                }
            }
        }
    }
}
