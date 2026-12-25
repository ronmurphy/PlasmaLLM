import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend

// Settings, Tools: what the agent's tools in Plasma LLM may do.
Kirigami.ScrollablePage {
    topPadding: 0
    id: page

    property string cfg_agentScreenshots: "desktop"
    property alias cfg_agentScreenshotsFrugal: frugalBox.checked
    property string cfg_agentTerminal: "ask"
    property string cfg_terminalShell: ""
    property alias cfg_terminalPlain: plainBox.checked
    property string cfg_blastRadius: "agent"
    property alias cfg_searchAnswers: searchAnswersBox.checked
    property alias cfg_lookReminders: lookRemindersBox.checked
    // What came of the code map's answers this week, in every tab
    // (SearchAnswers' file), read when the page opens.
    readonly property var searchCounts: SearchAnswers.counts(7)
    property string cfg_lspThreads: "half"
    property string cfg_lspServersOff: ""

    // Switches one language server on or off in cfg_lspServersOff, the list
    // of those switched off.
    function setLspServer(id, on) {
        const off = page.cfg_lspServersOff.split(",").filter(s => s && s !== id);
        if (!on) {
            off.push(id);
        }
        page.cfg_lspServersOff = off.join(",");
    }

    Kirigami.FormLayout {
        QQC2.ComboBox {
            id: screenshotsBox
            Kirigami.FormData.label: i18n("Agent screenshots:")
            readonly property var choices: [
                { value: "desktop", text: i18n("This window and the whole desktop") },
                { value: "window", text: i18n("Only this window") },
                { value: "off", text: i18n("Off") },
            ]
            model: choices
            textRole: "text"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === page.cfg_agentScreenshots))
            onActivated: index => page.cfg_agentScreenshots = choices[index].value
        }
        QQC2.CheckBox {
            id: frugalBox
            enabled: page.cfg_agentScreenshots !== "off"
            text: i18n("Token frugal: send them smaller")
        }
        SettingNote {
            text: i18n("The agent can take a screenshot to see what you see, for example to check a layout it changed. It asks first unless you let it always, and screenshots go to the model like your messages do. Token frugal sends them at 1024 instead of 1568 pixels, under half the tokens; the agent can still zoom in, or ask for the large size when it needs it. Applies to new chats.")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.ComboBox {
            id: terminalBox
            Kirigami.FormData.label: i18n("Agent in the terminal:")
            readonly property var choices: [
                { value: "ask", text: i18n("Asks me first") },
                { value: "yours", text: i18n("Types in my terminal") },
                { value: "own", text: i18n("Uses its own terminal") },
            ]
            model: choices
            textRole: "text"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === page.cfg_agentTerminal))
            onActivated: index => page.cfg_agentTerminal = choices[index].value
        }
        SettingNote {
            text: i18n("The agent can read the Terminal tab and type in it, for example to start a server you both watch. In your terminal you see each command as it types it; its own terminal is a tab beside yours. Each project can have its own choice (the agent button in the Terminal tab); this one is for the rest.")
        }
        QQC2.ComboBox {
            id: shellBox
            Kirigami.FormData.label: i18n("Shell:")
            readonly property var choices: FileUtils.shells()
            model: choices.map(c => c.usual ? i18n("My usual shell (%1)", c.name) : c.name)
            currentIndex: Math.max(0, choices.findIndex(c => c.value === page.cfg_terminalShell))
            onActivated: index => page.cfg_terminalShell = choices[index].value
        }
        QQC2.CheckBox {
            id: plainBox
            text: i18n("Start it plain")
        }
        SettingNote {
            text: i18n("Plain: without your shell's own startup files, and a short prompt with only the folder. Handy for screenshots, and quicker to start. New terminals use it; open ones keep theirs. The agent's own terminals too.")
        }
        // What a plain prompt looks like.
        Rectangle {
            visible: plainBox.checked
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            implicitHeight: promptLabel.implicitHeight + Kirigami.Units.smallSpacing * 2
            color: Kirigami.Theme.alternateBackgroundColor
            border.color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.2)
            radius: Kirigami.Units.cornerRadius
            QQC2.Label {
                id: promptLabel
                anchors.verticalCenter: parent.verticalCenter
                x: Kirigami.Units.smallSpacing * 2
                text: i18n("<font color=\"%1\">project</font> $ ▌", Kirigami.Theme.linkColor)
                textFormat: Text.StyledText
                font: Kirigami.Theme.fixedWidthFont
            }
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.ComboBox {
            id: blastBox
            Kirigami.FormData.label: i18n("After each turn:")
            readonly property var choices: [
                { value: "agent", text: i18n("Check what it may have broken, and tell the agent") },
                { value: "me", text: i18n("Check what it may have broken, and tell only me") },
                { value: "off", text: i18n("Don't check") },
            ]
            model: choices
            textRole: "text"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === page.cfg_blastRadius))
            onActivated: index => page.cfg_blastRadius = choices[index].value
        }
        SettingNote {
            text: i18n("When a turn changed code, Plasma LLM looks for what the change may have broken: a function removed or renamed but still used, a call that no longer fits, a deleted file still included. It shows what it finds in the chat, or \"No issues found\". The agent hears of each problem once, so it can fix it before you look. It matches names, so it can be wrong, and says so.")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: searchAnswersBox
            Kirigami.FormData.label: i18n("Repeated searches:")
            text: i18n("Answer them with the code map")
        }
        SettingNote {
            text: i18n("When an agent searches a second time for a name the code map knows, Plasma LLM gives it the code map's short answer during its turn: where the name is defined and which files use it. Once per name in a chat, and only for agents that can take a message while they work (Claude). The chat shows it folded, with what came of it.")
        }
        QQC2.Label {
            Layout.fillWidth: true
            Layout.maximumWidth: Kirigami.Units.gridUnit * 28
            Layout.topMargin: Kirigami.Units.smallSpacing
            wrapMode: Text.Wrap
            visible: page.searchCounts.answers > 0 || page.searchCounts.searches > 0
            text: {
                const c = page.searchCounts;
                const lines = [i18np("In the last 7 days, the code map answered for the agents once: %2 followed, %3 searched anyway, %4 not used.",
                                     "In the last 7 days, the code map answered for the agents %1 times: %2 followed, %3 searched anyway, %4 not used.",
                                     c.answers, c.followed, c.searchedAgain, c.notUsed)];
                if (c.answers > 0) {
                    lines.push(i18n("Checked against the agent's own search: %1 agreed, %2 found more. By a language server: %3 agreed, %4 disagreed.",
                                    c.searchAgrees, c.searchMore, c.lspAgrees, c.lspDisagrees));
                }
                lines.push(i18n("The agents asked code_map themselves %1 times, and searched by hand %2 times.", c.codeMap, c.searches));
                return lines.join("\n");
            }
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: lookRemindersBox
            Kirigami.FormData.label: i18n("One look at a time:")
            text: i18n("Remind agents to look at several things at once")
        }
        SettingNote {
            text: i18n("Every step an agent takes reads the whole chat again, so three steps that each read one file cost more than one step that reads all three. When an agent does that in a chat of 80k tokens or more, Plasma LLM reminds it during its turn, at most three times a turn. Only for agents that can take a message while they work (Claude). The chat shows it folded.")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.ComboBox {
            id: lspThreadsBox
            Kirigami.FormData.label: i18n("Language servers:")
            readonly property var choices: [
                { value: "half", text: i18n("Use half of the processor") },
                { value: "allButOneCore", text: i18n("Use all but one core") },
            ]
            model: choices
            textRole: "text"
            currentIndex: Math.max(0, choices.findIndex(c => c.value === page.cfg_lspThreads))
            onActivated: index => page.cfg_lspThreads = choices[index].value
        }
        SettingNote {
            text: i18n("Language servers give agents exact answers about code. The first time an agent asks about a project, its server reads the whole project, which can keep the processor busy for a minute or more. Half leaves the other half free for you; all but one core reads sooner and leaves one core for you. A change starts the running servers again.")
        }
        QQC2.CheckBox {
            text: i18n("C++ (clangd)")
            checked: !page.cfg_lspServersOff.split(",").includes("clangd")
            onToggled: page.setLspServer("clangd", checked)
        }
        QQC2.CheckBox {
            text: i18n("QML (qmlls)")
            checked: !page.cfg_lspServersOff.split(",").includes("qmlls")
            onToggled: page.setLspServer("qmlls", checked)
        }
        QQC2.CheckBox {
            text: i18n("Rust (rust-analyzer)")
            checked: !page.cfg_lspServersOff.split(",").includes("rust-analyzer")
            onToggled: page.setLspServer("rust-analyzer", checked)
        }
        QQC2.CheckBox {
            text: i18n("Godot (its editor's, or one started without its editor)")
            checked: !page.cfg_lspServersOff.split(",").includes("godot")
            onToggled: page.setLspServer("godot", checked)
        }
        SettingNote {
            text: i18n("Each server uses memory while it runs: about 1 to 2 GB for C++, and 3 GB or more for a large Rust project. It stops after 10 minutes unused. Godot started without its editor runs the project's tool scripts and plugins, as its editor would. Switch off the ones you don't need, and agents use the code map instead, which matches names. On a computer with less than 8 GB of memory, the servers are set up to use less.")
        }
    }
}
