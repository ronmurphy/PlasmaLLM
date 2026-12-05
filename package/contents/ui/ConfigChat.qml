import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// Settings, Chat: what the chat shows, when it tells you, and compacting.
Kirigami.ScrollablePage {
    topPadding: 0
    id: page

    property alias cfg_showThinking: showThinkingBox.checked
    property alias cfg_showAnimations: showAnimationsBox.checked
    property alias cfg_notifyOnPermission: notifyPermissionBox.checked
    property alias cfg_notifyOnFinish: notifyFinishBox.checked
    property int cfg_compactAt: 250000
    property alias cfg_compactInstructions: compactInstructionsField.text
    property int cfg_compactBeforeCold: 100000

    Kirigami.FormLayout {
        QQC2.CheckBox {
            id: showThinkingBox
            Kirigami.FormData.label: i18n("Show:")
            text: i18n("The agent's thinking")
        }
        QQC2.CheckBox {
            id: showAnimationsBox
            text: i18n("Animations")
        }

        QQC2.CheckBox {
            id: notifyPermissionBox
            Kirigami.FormData.label: i18n("Notify me:")
            text: i18n("When the agent asks for permission")
        }
        QQC2.CheckBox {
            id: notifyFinishBox
            text: i18n("When the agent finishes")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        RowLayout {
            Kirigami.FormData.label: i18n("Compacting:")
            QQC2.CheckBox {
                id: compactBox
                text: i18n("After a turn, compact the chat once it passes")
                checked: page.cfg_compactAt > 0
                onToggled: page.cfg_compactAt = checked ? compactSpin.value * 1000 : 0
            }
            QQC2.SpinBox {
                id: compactSpin
                enabled: compactBox.checked
                from: 50
                to: 1000
                stepSize: 25
                value: page.cfg_compactAt > 0 ? page.cfg_compactAt / 1000 : 250
                editable: true
                textFromValue: (value, locale) => i18n("%1k tokens", value)
                valueFromText: (text, locale) => parseInt(text) || 250
                onValueModified: page.cfg_compactAt = value * 1000
            }
        }
        QQC2.TextArea {
            id: compactInstructionsField
            Layout.fillWidth: true
            Layout.minimumHeight: Kirigami.Units.gridUnit * 5
            enabled: compactBox.checked
            wrapMode: TextEdit.Wrap
            placeholderText: i18n("Instructions for the summary (none: the agent's own way)")
        }
        RowLayout {
            QQC2.CheckBox {
                id: coldBox
                objectName: "compactBeforeColdBox"
                text: i18n("Before its cache goes cold, compact a chat past")
                checked: page.cfg_compactBeforeCold > 0
                onToggled: page.cfg_compactBeforeCold = checked ? coldSpin.value * 1000 : 0
            }
            QQC2.SpinBox {
                id: coldSpin
                enabled: coldBox.checked
                from: 20
                to: 1000
                stepSize: 10
                value: page.cfg_compactBeforeCold > 0 ? page.cfg_compactBeforeCold / 1000 : 100
                editable: true
                textFromValue: (value, locale) => i18n("%1k tokens", value)
                valueFromText: (text, locale) => parseInt(text) || 100
                onValueModified: page.cfg_compactBeforeCold = value * 1000
            }
        }
        SettingNote {
            text: i18n("Claude keeps a chat in a cache for an hour after its last message, and reads it from there at about a tenth of the price. Once the cache is cold, the next message sends the whole chat again at about twice the price: about 20 times as much. This compacts an idle chat five minutes before that, while the cache still holds it, so you come back to a small chat. The pixel people show how long each chat's cache has left.")
        }
        SettingNote {
            text: i18n("Every message the agent reads goes with the whole chat, so a smaller chat costs less on every turn. Plasma LLM sends /compact between turns, never in the middle of one, with these instructions to agents that take them (Claude). Claude also compacts by itself near its own limit (set with /autocompact in Claude), in the middle of a turn if need be; this only helps below that. The context bar shows the nearer of the two. A compaction takes a minute or two and reads the chat once, so compacting too often costs more than it saves.")
        }
    }
}
