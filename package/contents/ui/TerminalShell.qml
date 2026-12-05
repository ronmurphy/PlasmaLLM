import QtQuick
import org.kde.kirigami as Kirigami
import io.github.plasmallm.backend
import io.github.plasmallm.terminal

// One shell in a real terminal: qmltermwidget (Konsole's terminal for Qt
// Quick), built into the app as io.github.plasmallm.terminal. The only file
// that imports it, so the app works where it isn't built (Windows):
// TerminalPane then offers the system's terminal instead.
QMLTermWidget {
    id: term

    // From TerminalPane's tab list.
    required property int uid
    required property string folder
    required property bool agent
    // Settings → Tools when the tab was made: the shell ("" for your usual
    // one) and whether it starts plain (FileUtils.shellStart).
    required property string shellChoice
    required property bool shellPlain

    readonly property alias shell: shellSession
    // When the program last wrote something (ms since the epoch).
    property double lastOutputAt: 0

    signal finished()

    // The last `count` lines of text, scrollback and screen.
    function lastLines(count) {
        return shellSession.lastLines(count);
    }

    function type(text) {
        shellSession.sendText(text);
    }

    function applyColors() {
        // The panel's own colours over the scheme's (which gives the 16 others).
        term.setBackgroundColor(Kirigami.Theme.backgroundColor);
        term.setForegroundColor(Kirigami.Theme.textColor);
    }

    Kirigami.Theme.colorSet: Kirigami.Theme.View
    Kirigami.Theme.inherit: false

    font: Kirigami.Theme.fixedWidthFont
    colorScheme: Kirigami.ColorUtils.brightnessForColor(Kirigami.Theme.backgroundColor) === Kirigami.ColorUtils.Dark
        ? "BreezeModified" : "BlackOnWhite"
    onColorSchemeChanged: applyColors()

    session: QMLTermSession {
        id: shellSession
        initialWorkingDirectory: term.folder
        onFinished: term.finished()
        onOutputReceived: term.lastOutputAt = Date.now()
    }

    Component.onCompleted: {
        applyColors();
        const start = FileUtils.shellStart(term.shellChoice, term.shellPlain);
        shellSession.setShellProgram(start.program);
        shellSession.setArgs(start.args);
        shellSession.setEnvironment(start.environment);
        shellSession.startShellProgram();
    }

    // The terminal doesn't take the keyboard by itself when clicked.
    TapHandler {
        gesturePolicy: TapHandler.DragThreshold
        onPressedChanged: if (pressed) term.forceActiveFocus()
    }

    Shortcut {
        sequences: ["Ctrl+Shift+C"]
        enabled: term.activeFocus
        onActivated: term.copyClipboard()
    }
    Shortcut {
        sequences: ["Ctrl+Shift+V"]
        enabled: term.activeFocus
        onActivated: term.pasteClipboard()
    }

    QMLTermScrollbar {
        terminal: term
        width: Kirigami.Units.smallSpacing * 2
        Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            radius: width / 2
            color: Kirigami.Theme.textColor
            opacity: 0.35
        }
    }
}
