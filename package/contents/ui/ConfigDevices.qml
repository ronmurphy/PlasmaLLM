import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// Settings, Phone and tablet: DroidACP's access to the chat, and the agent's
// use of a tablet.
Kirigami.ScrollablePage {
    topPadding: 0
    id: page

    property alias cfg_phoneAccess: phoneBox.checked
    property alias cfg_phonePort: phonePortBox.value
    property alias cfg_tabletTools: tabletBox.checked
    property alias cfg_tabletApprovalsElsewhere: tabletApprovalBox.checked

    Kirigami.FormLayout {
        QQC2.CheckBox {
            id: phoneBox
            Kirigami.FormData.label: i18n("Phone access:")
            text: i18n("Let DroidACP on my phone or tablet use this chat")
        }
        QQC2.SpinBox {
            id: phonePortBox
            Kirigami.FormData.label: i18n("Port:")
            enabled: phoneBox.checked
            from: 1024
            to: 65535
            editable: true
            textFromValue: value => String(value)
            valueFromText: text => parseInt(text) || 8766
        }
        SettingNote {
            text: i18n("Over Tailscale only: Plasma LLM listens on this computer's Tailscale address and lets in only devices signed in to your Tailscale account, so there is no password to set up. In DroidACP, add a bridge agent with the address ws://<this computer's Tailscale name>:%1 and no token. The phone shows the chat open here, and what either side types shows on both. Opening another chat on the phone opens it here too.", String(phonePortBox.value))
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: tabletBox
            Kirigami.FormData.label: i18n("Tablet:")
            enabled: phoneBox.checked
            text: i18n("Let the agent use a connected tablet")
        }
        QQC2.CheckBox {
            id: tabletApprovalBox
            enabled: phoneBox.checked && tabletBox.checked
            text: i18n("Approve tablet actions only on another device")
        }
        SettingNote {
            text: i18n("With TabDesk and DroidACP on a tablet, the agent can see which apps you allowed there, read the one in front and open them. The tablet decides what is allowed (TabDesk → Customize → Agent). New chats get the tablet's tools. Approving on another device means this computer or your phone, not the tablet the agent is using.")
        }
    }
}
