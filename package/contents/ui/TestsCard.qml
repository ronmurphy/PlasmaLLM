import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// A run of the project's tests by the agent (run_tests, src/agenttests.cpp;
// the user's pick, 2026-12-24): while it runs, how far it is, a bar that
// fills up and a Stop; then what failed, new ones first, each with a link to
// its line; one line when all passed, opened by a click.
Rectangle {
    id: card

    property AgentSession session
    // state (waiting, running, or how it ended), names, done, failed, passed,
    // skipped, total, startedAt, ms, and the lists (AgentSession::testsFinished).
    property var details: ({})
    // Kept by the chat, like a tool card's, while the row is remade.
    property var cardStates: null
    property string stateKey

    signal openFileRequested(string path, int line)

    readonly property string phase: details.state || "running"
    readonly property bool waiting: phase === "waiting"
    readonly property bool running: phase === "running"
    readonly property bool ended: !waiting && !running
    readonly property bool good: phase === "passed" || phase === "skipped"
    // The user's or the agent's own doing, not a problem of the tests.
    readonly property bool quiet: !ended || good || phase === "stopped"
    readonly property int failed: details.failed || 0
    readonly property int total: details.total || 0
    readonly property int passed: ended ? details.passed || 0 : Math.max(0, (details.done || 0) - failed)
    readonly property var names: details.names || []
    readonly property var newlyFailing: details.newlyFailing || []
    readonly property var stillFailing: details.stillFailing || []
    property bool expanded: cardStates && cardStates[stateKey] !== undefined ? cardStates[stateKey] : !quiet

    readonly property color base: Kirigami.Theme.textColor
    readonly property color accent: good ? Kirigami.Theme.positiveTextColor : quiet ? base : Kirigami.Theme.negativeTextColor
    readonly property int most: 8 // failures listed under each heading

    property real now: Date.now()
    readonly property real elapsed: ended ? details.ms || 0 : details.startedAt > 0 ? Math.max(0, now - details.startedAt) : 0
    Timer {
        interval: 1000
        repeat: true
        running: card.running && card.visible
        triggeredOnStart: true
        onTriggered: card.now = Date.now()
    }

    function escaped(s) {
        return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
    }
    // A few names as they are, more as a number.
    readonly property string which: names.length === 0 ? "" : names.length <= 3 ? names.join(", ") : i18np("%1 test", "%1 tests", names.length)
    readonly property string headline: {
        switch (phase) {
        case "waiting":
            return details.ahead ? i18n("The tests start after %1", details.ahead) : i18n("The tests start in a moment");
        case "running": {
            const what = which ? i18n("Running %1", which) : i18n("Running the tests");
            const done = details.done || 0;
            const far = done === 0 ? "" : total > 0 ? i18n("%1 of %2 done", done, total) : i18n("%1 done", done);
            const bad = failed > 0 ? "<font color=\"" + Kirigami.Theme.negativeTextColor + "\">" + i18np("%1 failed", "%1 failed", failed) + "</font>" : "";
            return escaped(what) + (far ? ": " + far : "…") + (bad ? ", " + bad : "");
        }
        case "failed":
            return i18np("%2 of %1 test failed", "%2 of %1 tests failed", total, failed);
        case "passed":
            return which ? escaped(i18n("Passed: %1", which)) : i18np("The test passed", "All %1 tests passed", total);
        case "skipped":
            return i18n("%1 passed, %2 skipped", details.passed, details.skipped);
        case "problem":
            return total > 0 ? i18n("%1 tests passed, but the run ended with a problem", details.passed) : i18n("The run ended with a problem");
        case "unread":
            return i18n("The tests ran, but their results couldn't be read");
        case "unreadFailed":
            return i18n("The tests ended with an error");
        case "stopped":
            return i18n("The tests were stopped");
        case "timedOut":
            return i18n("The tests ran out of time");
        case "buildFailed":
            return i18n("The build failed, so no tests ran");
        case "couldNotStart":
            return i18n("The tests couldn't start");
        }
        return "";
    }
    // Fixed and skipped, on one last line.
    readonly property string rest: {
        const parts = [];
        const some = list => list.slice(0, card.most).join(", ") + (list.length > card.most ? i18n(" and %1 more", list.length - card.most) : "");
        if ((details.fixed || []).length > 0) {
            parts.push(i18n("Fixed since then: %1", some(details.fixed)));
        }
        if ((details.skippedNames || []).length > 0) {
            parts.push(i18n("Skipped: %1", some(details.skippedNames)));
        } else if (details.skipped > 0 && phase !== "skipped") {
            parts.push(i18n("Skipped: %1", details.skipped));
        }
        return parts.join(" · ");
    }
    // What the run printed that says why, when it isn't a test's failure.
    readonly property string why: {
        if (!ended || good || phase === "stopped") {
            return "";
        }
        if ((details.notes || []).length > 0) {
            return details.notes.slice(0, card.most).join("\n");
        }
        return phase === "failed" ? "" : details.error || String(details.tail || "").replace(/\s+$/, "").split("\n").slice(-card.most).join("\n");
    }

    radius: Kirigami.Units.cornerRadius
    color: quiet ? Qt.rgba(base.r, base.g, base.b, 0.03) : Qt.rgba(accent.r, accent.g, accent.b, 0.08)
    border.width: 1
    border.color: Qt.rgba(accent.r, accent.g, accent.b, quiet && !good ? 0.15 : 0.5)
    implicitHeight: column.implicitHeight + Kirigami.Units.smallSpacing * 3

    component Failures: ColumnLayout {
        id: failures
        property string heading
        property color tint
        property var tests: []

        Layout.fillWidth: true
        visible: tests.length > 0
        spacing: 0

        QQC2.Label {
            Layout.fillWidth: true
            text: failures.heading
            color: failures.tint
            font.weight: Font.DemiBold
        }
        Repeater {
            model: failures.tests.slice(0, card.most)
            delegate: Text {
                id: line
                required property var modelData
                Layout.fillWidth: true
                text: {
                    const place = modelData.rel ? "<a href=\"open\">" + card.escaped(modelData.rel + (modelData.line > 0 ? ":" + modelData.line : "")) + "</a> " : "";
                    return place + card.escaped(modelData.name) + (modelData.message ? ": " + card.escaped(modelData.message) : "");
                }
                textFormat: Text.StyledText
                wrapMode: Text.Wrap
                color: Kirigami.Theme.textColor
                linkColor: Kirigami.Theme.linkColor
                font: Kirigami.Theme.defaultFont
                onLinkActivated: card.openFileRequested(modelData.path, Math.max(1, modelData.line))
                HoverHandler {
                    cursorShape: line.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
            }
        }
        QQC2.Label {
            visible: failures.tests.length > card.most
            text: i18n("and %1 more", failures.tests.length - card.most)
            opacity: 0.7
        }
    }

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: Kirigami.Units.largeSpacing
        anchors.rightMargin: Kirigami.Units.largeSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Icon {
                source: !card.ended ? "system-run" : card.good ? "emblem-ok-symbolic" : card.phase === "stopped" ? "media-playback-stop" : "dialog-warning"
                color: card.good ? Kirigami.Theme.positiveTextColor : Kirigami.Theme.textColor
                isMask: card.good
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }
            QQC2.Label {
                Layout.fillWidth: true
                text: card.headline
                textFormat: card.running || card.phase === "passed" ? Text.StyledText : Text.PlainText
                font.weight: card.quiet ? Font.Normal : Font.DemiBold
                wrapMode: Text.Wrap
            }
            QQC2.Label {
                visible: !card.waiting && card.elapsed > 0
                text: Utils.formatDuration(card.elapsed)
                opacity: 0.7
            }
            QQC2.Button {
                visible: !card.ended
                enabled: card.session !== null
                icon.name: "media-playback-stop"
                text: i18n("Stop")
                onClicked: card.session.stopTests()
            }
            Kirigami.Icon {
                visible: card.ended
                source: card.expanded ? "arrow-down" : "arrow-right"
                Layout.preferredWidth: Kirigami.Units.iconSizes.small
                Layout.preferredHeight: Kirigami.Units.iconSizes.small
            }

            TapHandler {
                enabled: card.ended
                onTapped: {
                    card.expanded = !card.expanded;
                    if (card.cardStates) {
                        card.cardStates[card.stateKey] = card.expanded;
                    }
                }
            }
            HoverHandler {
                cursorShape: card.ended ? Qt.PointingHandCursor : Qt.ArrowCursor
            }
        }

        // The bar: a part of its width for each test, as they end.
        Rectangle {
            id: bar
            objectName: "testsBar"
            Layout.fillWidth: true
            visible: card.total > 0 && !card.waiting && card.phase !== "passed" && !(card.phase === "skipped" && !card.expanded)
            implicitHeight: Math.round(Kirigami.Units.smallSpacing * 1.5)
            radius: height / 2
            color: Qt.rgba(card.base.r, card.base.g, card.base.b, 0.15)
            clip: true

            Row {
                anchors.fill: parent
                Repeater {
                    model: [
                        {count: card.passed, color: Kirigami.Theme.positiveTextColor},
                        {count: card.failed, color: Kirigami.Theme.negativeTextColor},
                        {count: card.ended ? card.details.skipped || 0 : 0, color: Kirigami.Theme.neutralTextColor},
                    ]
                    delegate: Rectangle {
                        required property var modelData
                        height: bar.height
                        // One failure among hundreds must still be seen.
                        width: modelData.count > 0 ? Math.max(3, bar.width * modelData.count / Math.max(1, card.total)) : 0
                        color: modelData.color
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: card.ended && card.expanded
            spacing: Kirigami.Units.smallSpacing

            Failures {
                // Without an earlier run, nobody knows which are new.
                heading: card.details.compared ? i18n("Newly failing") : i18n("Failing")
                tint: Kirigami.Theme.negativeTextColor
                tests: card.newlyFailing
            }
            Failures {
                heading: i18n("Already failing last time")
                tint: Kirigami.Theme.neutralTextColor
                tests: card.stillFailing
            }
            QQC2.Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: card.why
                textFormat: Text.PlainText
                font: Kirigami.Theme.fixedWidthFont
                wrapMode: Text.Wrap
            }
            QQC2.Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: card.rest
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                opacity: 0.7
            }
            RowLayout {
                spacing: Kirigami.Units.smallSpacing
                QQC2.ToolButton {
                    visible: !!card.details.log
                    icon.name: "document-open"
                    text: i18n("The whole output")
                    onClicked: card.openFileRequested(card.details.log, 1)
                }
                QQC2.ToolButton {
                    icon.name: "edit-copy"
                    text: i18n("Copy what the agent was told")
                    onClicked: FileUtils.copyToClipboard(card.details.text || "")
                }
            }
        }
    }
}
