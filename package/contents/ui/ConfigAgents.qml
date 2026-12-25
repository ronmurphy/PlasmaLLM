pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import QtQuick.Dialogs as Dialogs
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// Settings, Agents: which agent runs, with what, where, and how agents
// start and work together.
Kirigami.ScrollablePage {
    topPadding: 0
    id: page

    property alias cfg_agentCommand: commandField.text
    property alias cfg_agentEnvironment: environmentField.text
    property alias cfg_workingDirectory: folderField.text
    property alias cfg_autoStart: autoStartBox.checked
    property alias cfg_resumeLastChat: resumeBox.checked
    property alias cfg_tellLastChat: tellLastChatBox.checked
    property alias cfg_welcomeAgents: welcomeBox.checked
    property alias cfg_notesStartTurns: notesTurnsBox.checked
    property alias cfg_showAgentNotes: showNotesBox.checked
    property alias cfg_extraAgentPaths: extraPathsField.text

    readonly property var presets: [
        { name: i18n("Claude (claude-agent-acp)"), command: "claude-agent-acp" },
        { name: i18n("Claude via npx (no global install)"), command: "npx -y @agentclientprotocol/claude-agent-acp" },
        { name: i18n("Custom ACP agent"), command: "" },
    ]

    Kirigami.FormLayout {
        QQC2.ComboBox {
            id: presetBox
            Kirigami.FormData.label: i18n("Agent:")
            model: page.presets
            textRole: "name"
            currentIndex: {
                const i = page.presets.findIndex(p => p.command.length > 0 && p.command === commandField.text.trim());
                return i >= 0 ? i : page.presets.length - 1;
            }
            onActivated: index => {
                const preset = page.presets[index];
                if (preset.command.length > 0) {
                    commandField.text = preset.command;
                }
            }
        }

        QQC2.TextField {
            id: commandField
            Kirigami.FormData.label: i18n("Command:")
            Layout.fillWidth: true
            placeholderText: "claude-agent-acp"
        }

        SettingNote {
            text: i18n("Any agent that speaks the Agent Client Protocol (ACP) over stdio works. For Claude, install the adapter with “npm install -g @agentclientprotocol/claude-agent-acp”. It uses your Claude Code login, or an ANTHROPIC_API_KEY you add under Keys.")
        }

        QQC2.TextArea {
            id: environmentField
            Kirigami.FormData.label: i18n("Environment:")
            Layout.fillWidth: true
            Layout.minimumHeight: Kirigami.Units.gridUnit * 4
            placeholderText: "# one KEY=VALUE per line, for every agent"
            font: Kirigami.Theme.fixedWidthFont
        }

        // API keys, kept apart from the settings (keys.json, readable only by
        // you) and given to one agent or to all. A value never comes back
        // out: the list shows names, and adding a name again replaces it.
        AgentKeys {
            id: agentKeys
        }
        TestSetups {
            id: testSetups
        }
        AllowRules {
            id: allowRules
        }
        AgentCatalog {
            id: keyAgents
        }
        ColumnLayout {
            id: keysColumn
            Kirigami.FormData.label: i18n("Keys:")
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            spacing: Kirigami.Units.smallSpacing

            function agentName(id) {
                if (id === "all") {
                    return i18n("every agent");
                }
                const name = keyAgents.name(id);
                return name.length > 0 ? name : id;
            }

            Repeater {
                model: agentKeys.keys
                delegate: RowLayout {
                    id: keyRow
                    required property var modelData
                    Layout.fillWidth: true
                    QQC2.Label {
                        Layout.fillWidth: true
                        elide: Text.ElideMiddle
                        text: i18n("%1 for %2", keyRow.modelData.name, keysColumn.agentName(keyRow.modelData.agent))
                        font: Kirigami.Theme.fixedWidthFont
                    }
                    QQC2.Button {
                        icon.name: "edit-delete"
                        text: i18n("Remove")
                        onClicked: agentKeys.remove(keyRow.modelData.agent, keyRow.modelData.name)
                    }
                }
            }
            RowLayout {
                id: newKeyRow
                Layout.fillWidth: true
                // "every agent" first, then the agents a tab can run.
                readonly property var agents: [{ id: "all", name: i18n("Every agent") }].concat(keyAgents.agents.map(a => ({ id: a.id, name: a.name })))
                function add() {
                    const agent = newKeyRow.agents[keyAgentBox.currentIndex].id;
                    if (agentKeys.set(agent, keyNameField.text.trim(), keyValueField.text)) {
                        keyNameField.text = "";
                        keyValueField.text = "";
                    }
                }
                QQC2.ComboBox {
                    id: keyAgentBox
                    model: newKeyRow.agents
                    textRole: "name"
                    Layout.preferredWidth: Kirigami.Units.gridUnit * 8
                }
                QQC2.TextField {
                    id: keyNameField
                    Layout.preferredWidth: Kirigami.Units.gridUnit * 9
                    placeholderText: "OPENAI_API_KEY"
                    font: Kirigami.Theme.fixedWidthFont
                    validator: RegularExpressionValidator { regularExpression: /[A-Za-z_][A-Za-z0-9_]*/ }
                    onAccepted: keyValueField.forceActiveFocus()
                }
                QQC2.TextField {
                    id: keyValueField
                    Layout.fillWidth: true
                    placeholderText: i18n("value")
                    echoMode: TextInput.Password
                    onAccepted: newKeyRow.add()
                }
                QQC2.Button {
                    icon.name: "list-add"
                    text: i18n("Add")
                    enabled: keyNameField.text.trim().length > 0 && keyValueField.text.length > 0
                    onClicked: newKeyRow.add()
                }
            }
            SettingNote {
                text: i18n("A key goes to that agent as an environment variable when it next starts (open a new tab, or restart the app). It's kept in %1, readable only by you, and isn't shown again here: add the same name to replace it.", FileUtils.displayPath(agentKeys.path()))
            }
        }

        ColumnLayout {
            Kirigami.FormData.label: i18n("Always allowed:")
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            spacing: Kirigami.Units.smallSpacing

            Repeater {
                model: allowRules.projectRules
                delegate: RowLayout {
                    id: allowRow
                    required property var modelData
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        QQC2.Label {
                            Layout.fillWidth: true
                            elide: Text.ElideMiddle
                            text: allowRow.modelData.label
                            font: Kirigami.Theme.fixedWidthFont
                        }
                        QQC2.Label {
                            Layout.fillWidth: true
                            elide: Text.ElideMiddle
                            text: i18n("%1 (%2)", FileUtils.displayPath(allowRow.modelData.folder), keysColumn.agentName(allowRow.modelData.agent))
                            font: Kirigami.Theme.smallFont
                            opacity: 0.7
                        }
                    }
                    QQC2.Button {
                        icon.name: "edit-delete"
                        text: i18n("Remove")
                        onClicked: allowRules.removeProject(allowRow.modelData.folder, allowRow.modelData.agent, allowRow.modelData.key)
                    }
                }
            }
            SettingNote {
                text: allowRules.projectRules.length === 0
                    ? i18n("Tools or commands you allow with “in this project (every chat)” appear here, kept in %1. Chat-only rules are in the chat's menu under “Always allowed here…”.", FileUtils.displayPath(allowRules.path()))
                    : i18n("Kept in %1. Chat-only rules are in each chat's menu under “Always allowed here…”.", FileUtils.displayPath(allowRules.path()))
            }
        }

        // run_tests' commands: approved once for a project (TestSetups).
        ColumnLayout {
            Kirigami.FormData.label: i18n("Test commands:")
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            spacing: Kirigami.Units.smallSpacing

            Repeater {
                model: testSetups.setups
                delegate: RowLayout {
                    id: setupRow
                    required property var modelData
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        QQC2.Label {
                            Layout.fillWidth: true
                            elide: Text.ElideMiddle
                            text: setupRow.modelData.command
                            font: Kirigami.Theme.fixedWidthFont
                            QQC2.ToolTip.text: setupRow.modelData.all
                            QQC2.ToolTip.visible: setupHover.hovered
                            HoverHandler {
                                id: setupHover
                            }
                        }
                        QQC2.Label {
                            Layout.fillWidth: true
                            elide: Text.ElideMiddle
                            // Its copy of an older commit goes with Remove, or after four weeks unused.
                            text: FileUtils.displayPath(setupRow.modelData.folder)
                                + (setupRow.modelData.copySize ? i18n(" · copy of an older version: %1", setupRow.modelData.copySize) : "")
                            font: Kirigami.Theme.smallFont
                            opacity: 0.7
                        }
                    }
                    QQC2.Button {
                        icon.name: "edit-delete"
                        text: i18n("Remove")
                        onClicked: testSetups.remove(setupRow.modelData.key)
                    }
                }
            }
            SettingNote {
                text: i18n("What agents may run as a project's tests, once you allowed it. A changed command asks you again.")
            }
        }

        RowLayout {
            Kirigami.FormData.label: i18n("Project folder:")
            Layout.fillWidth: true
            QQC2.TextField {
                id: folderField
                Layout.fillWidth: true
                placeholderText: i18n("Home folder")
            }
            QQC2.Button {
                icon.name: "document-open-folder"
                text: i18n("Browse…")
                onClicked: folderDialog.open()
            }
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: autoStartBox
            Kirigami.FormData.label: i18n("Starting:")
            text: i18n("Start the agent when a tab opens")
        }
        QQC2.CheckBox {
            id: resumeBox
            text: i18n("Reopen the folder's last chat")
        }
        QQC2.CheckBox {
            id: tellLastChatBox
            text: i18n("Tell a new chat how the last one here ended")
            QQC2.ToolTip.text: i18n("With its first message, the agent gets the last chat's final few messages and what's uncommitted in the folder, a few hundred tokens. Off: a new chat starts with nothing of the last one.")
            QQC2.ToolTip.visible: hovered
        }
        QQC2.CheckBox {
            id: welcomeBox
            Kirigami.FormData.label: i18n("New agents:")
            text: i18n("Give an agent new to a project a short tour")
            QQC2.ToolTip.text: i18n("Its first message in a project, sent once for each agent: Plasma LLM's tools, the other tabs' agents, pixel people.")
            QQC2.ToolTip.visible: hovered
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: notesTurnsBox
            Kirigami.FormData.label: i18n("Notes between agents:")
            text: i18n("A note wakes an idle agent")
        }
        QQC2.CheckBox {
            id: showNotesBox
            text: i18n("Show the agents' notes in the chat")
        }
        SettingNote {
            text: i18n("In the window, each tab's agent can leave notes for the others, for example to say what it changed that affects another project. Notes are the agents' own: the chat leaves them out (you see the agent's reply), and a turn a note starts doesn't notify you. A note to an idle agent starts a turn for it, at most 8 in a row until you write to that agent; with that off, notes wait (a mark on the tab) until the agent reads them.")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.TextField {
            id: extraPathsField
            Kirigami.FormData.label: i18n("Extra agent paths:")
            Layout.fillWidth: true
            placeholderText: "~/.gemini/antigravity-cli/brain;./out"
            font: Kirigami.Theme.fixedWidthFont
        }
        SettingNote {
            text: i18n("Folders (or files) outside the project where agents keep things, such as pictures they generate, separated by “;”. ~ is your home folder, and ./ the project's. A picture an agent names in a reply reaches your phone or tablet from these too, not only from the project. Agents can add their own.")
        }
    }

    Dialogs.FolderDialog {
        id: folderDialog
        onAccepted: {
            const url = selectedFolder.toString();
            folderField.text = decodeURIComponent(url.replace(/^file:\/\//, ""));
        }
    }
}
