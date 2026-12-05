import QtQuick
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// A ComboBox for an ACP session "select" option (model, mode, effort, …),
// or for the legacy session modes when `useModes` is set.
QQC2.ComboBox {
    id: combo

    property AgentSession session
    property var option: null
    property bool useModes: false

    readonly property var choices: useModes ? session.modes.map(m => ({ value: m.id, name: m.name, description: m.description }))
                                            : (option ? option.options : [])
    readonly property int boundIndex: useModes ? session.modes.findIndex(m => m.id === session.currentModeId)
                                               : (option ? option.currentIndex : -1)

    model: choices
    textRole: "name"
    valueRole: "value"
    currentIndex: boundIndex
    flat: true
    // Qt's own styles size the box by less than the widest name, which cut
    // "Manual" to "Ma", so the width is measured here.
    readonly property real widestName: choices.reduce((w, c) => Math.max(w, metrics.advanceWidth(c.name)), 0)
    implicitWidth: Math.min(Kirigami.Units.gridUnit * 12, widestName + leftPadding + rightPadding + indicator.width + Kirigami.Units.gridUnit)
    FontMetrics {
        id: metrics
        font: combo.font
    }

    QQC2.ToolTip.text: useModes ? i18n("Mode") : (option ? (option.description || option.name) : "")
    QQC2.ToolTip.visible: hovered && !popup.visible
    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

    onActivated: index => {
        const choice = choices[index];
        if (!choice) {
            return;
        }
        if (useModes) {
            session.setMode(choice.value);
        } else {
            session.setConfigOption(option.id, choice.value);
        }
        // Follow the session again (the selection above broke the binding).
        currentIndex = Qt.binding(() => combo.boundIndex);
    }
}
