import QtQuick
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend

// The window's scheduled restart (AdminRestart, under the tabs): its
// countdown, or why it was called off.
Banner {
    id: strip

    required property AdminRestart restart
    property bool motion: true

    readonly property bool failed: strip.restart.failure.length > 0
    shown: strip.restart.active || strip.failed
    animate: strip.motion
    fromTop: true
    type: strip.failed ? "error" : "warning"
    iconName: strip.failed ? "" : "chronometer"
    text: strip.failed
          ? i18n("Not restarting: Plasma LLM's build failed (the agents were told).\n%1", strip.restart.failure.split("\n").slice(-6).join("\n"))
          : strip.restart.secondsLeft > 0
          ? i18n("Plasma LLM restarts in %1, at %2. The agents were told, so they can get to a safe place to stop; a turn still running then is cut, and carries on after the restart.",
                 Math.floor(strip.restart.secondsLeft / 60) + ":" + String(strip.restart.secondsLeft % 60).padStart(2, "0"),
                 Qt.formatTime(strip.restart.restartAt, Qt.locale().timeFormat(Locale.ShortFormat)))
          : strip.restart.building ? i18n("Rebuilding Plasma LLM; it restarts once that's done…") : i18n("Restarting…")

    QQC2.Button {
        visible: !strip.failed
        enabled: strip.restart.secondsLeft > 0
        text: i18n("Restart Now")
        icon.name: "view-refresh"
        onClicked: strip.restart.restartNow()
    }
    QQC2.Button {
        visible: !strip.failed
        text: i18n("Cancel")
        icon.name: "dialog-cancel"
        onClicked: strip.restart.cancel()
    }
    QQC2.Button {
        visible: strip.failed
        text: i18n("Close")
        icon.name: "dialog-close"
        onClicked: strip.restart.clearFailure()
    }
}
