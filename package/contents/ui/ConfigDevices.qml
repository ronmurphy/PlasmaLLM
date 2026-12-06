import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// Settings, Phone and tablet: DroidACP's access to the chat, the agent's use
// of a tablet, and the apps on devices that offered the agent their own tools
// (companion protocol 34). The apps' switches and Forget apply at once, like
// the agents' keys: the app asked the user before offering them.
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

        Item {
            Kirigami.FormData.isSection: true
        }

        ColumnLayout {
            Kirigami.FormData.label: i18n("Apps:")
            Kirigami.FormData.labelAlignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                visible: CompanionApps.apps.length === 0
                text: i18n("No app has offered its tools yet.")
                opacity: 0.7
            }

            Repeater {
                model: CompanionApps.apps
                delegate: ColumnLayout {
                    id: appRow
                    required property var modelData
                    property bool showTools: false
                    readonly property int indent: appSwitch.indicator ? appSwitch.indicator.width + appSwitch.spacing : 0
                    Layout.fillWidth: true
                    spacing: 0

                    // What an app sent is shown as text, never as markup.
                    function plain(text) {
                        return String(text).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
                    }

                    QQC2.CheckBox {
                        id: appSwitch
                        objectName: "appSwitch_" + appRow.modelData.kind
                        enabled: phoneBox.checked
                        text: i18n("Let the agent use %1's tools", appRow.modelData.name)
                        checked: appRow.modelData.on
                        onToggled: CompanionApps.setOn(appRow.modelData.kind, checked)
                    }
                    RowLayout {
                        Layout.leftMargin: appRow.indent
                        spacing: Kirigami.Units.smallSpacing
                        QQC2.Label {
                            text: [i18n("On %1", appRow.modelData.device || i18n("a device")),
                                   appRow.modelData.connected ? i18n("connected")
                                                              : i18n("last seen %1", appRow.modelData.lastSeen.toLocaleString(Qt.locale(), Locale.ShortFormat)),
                                   i18np("%1 tool", "%1 tools", appRow.modelData.tools.length)].join(" · ")
                            font: Kirigami.Theme.smallFont
                            opacity: 0.7
                        }
                        QQC2.ToolButton {
                            objectName: "appTools_" + appRow.modelData.kind
                            text: appRow.showTools ? i18n("Hide the tools") : i18n("Show the tools")
                            icon.name: appRow.showTools ? "arrow-up" : "arrow-down"
                            onClicked: appRow.showTools = !appRow.showTools
                        }
                        QQC2.ToolButton {
                            objectName: "appForget_" + appRow.modelData.kind
                            text: i18n("Forget")
                            icon.name: "edit-delete"
                            onClicked: CompanionApps.forget(appRow.modelData.kind)
                        }
                    }
                    Repeater {
                        model: appRow.showTools ? appRow.modelData.tools : []
                        delegate: QQC2.Label {
                            required property var modelData
                            Layout.leftMargin: appRow.indent
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            textFormat: Text.StyledText
                            text: "<b>" + appRow.plain(modelData.name) + "</b>" + (modelData.summary ? ": " + appRow.plain(modelData.summary) : "")
                        }
                    }
                }
            }
        }
        SettingNote {
            text: i18n("An app on your phone or tablet, such as the Character Companion, can offer the agent its own tools once you say yes in the app. Plasma LLM remembers them, and new chats get them. The app describes its own tools; the agent treats what it says as information, not instructions. Untick an app to keep its tools from the agent; Forget removes it until the app offers them again.")
        }
    }
}
