import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import QtQuick.Controls as QQC2
import io.github.plasmallm.backend
import "utils.js" as Utils

// A run of the project's tests by the agent (run_tests, src/agenttests.cpp;
// the user's pick, 2026-12-24): while it runs, how far it is, a bar that
// fills up and a Stop; then what failed, new ones first, each with a link to
// its line; one line when all passed, opened by a click. "Did I break it?"
// (run_tests with since) says the answer in the headline, then has a row for
// each test with a mark for each try (the user's pick, 2026-12-25).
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
    readonly property bool quiet: !ended || good || phase === "stopped" || phase === "judged" && broken + maybeBroken === 0
    // "Did I break it?": the failing tests compared with a commit, each with
    // its verdict (AgentSession::testsAsked), what matters most first.
    readonly property var verdicts: ["broken", "didNotFailThere", "notThere", "couldNotRun", "failedThere", "nowAndThen"]
    readonly property var judged: (details.judged || []).slice().sort((a, b) => verdicts.indexOf(a.verdict) - verdicts.indexOf(b.verdict))
    readonly property int broken: judged.filter(one => one.verdict === "broken").length
    readonly property int maybeBroken: judged.filter(one => one.verdict === "didNotFailThere").length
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
            const what = details.step === "again" ? (which ? i18n("Running %1 a second time", which) : i18n("Running the tests a second time"))
                : details.step === "there" ? (which ? i18n("Running %1 on %2", which, details.commit) : i18n("Running the tests on %1", details.commit))
                : which ? i18n("Running %1", which) : i18n("Running the tests");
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
        case "judged":
            if (broken > 0) {
                return i18np("The changes since %2 broke %1 test", "The changes since %2 broke %1 tests", broken, details.commit);
            }
            if (maybeBroken > 0) {
                return i18np("The changes since %2 probably broke %1 test", "The changes since %2 probably broke %1 tests", maybeBroken, details.commit);
            }
            if (judged.length === 0) {
                return i18n("What failed passes now");
            }
            if (judged.every(one => one.verdict === "notThere")) {
                return i18np("The failing test is newer than %2", "The %1 failing tests are newer than %2", judged.length, details.commit);
            }
            return judged.every(one => one.verdict === "failedThere" || one.verdict === "nowAndThen")
                ? i18np("The failing test isn't from the changes since %2", "The %1 failing tests aren't from the changes since %2", judged.length, details.commit)
                : i18n("Couldn't tell for every test whether the changes since %1 broke it", details.commit);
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
        if ((details.passNow || []).length > 0) {
            parts.push(i18n("Passed this time, with files changed since it failed: %1", some(details.passNow)));
        }
        if ((details.onlyAgain || []).length > 0) {
            parts.push(i18n("Failed only the second time, so not compared: %1", some(details.onlyAgain)));
        }
        return parts.join(" · ");
    }
    // What the run printed that says why, when it isn't a test's failure.
    readonly property string why: {
        if (!ended || good || phase === "stopped") {
            return "";
        }
        if (phase === "judged") {
            // The same reason for many (a copy that didn't build) is said once.
            const reasons = judged.filter(one => one.verdict === "couldNotRun" && one.why).map(one => one.why);
            return reasons.filter((reason, i) => reasons.indexOf(reason) === i).slice(0, 3)
                .map(reason => i18n("Couldn't be checked on %1: %2", details.commit, reason)).join("\n");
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

    // One try of a test: a cross, a tick, or a dash when it wasn't seen to run.
    component Mark: Item {
        id: mark
        property string how // "failed", "passed" or ""
        property string where
        Layout.alignment: Qt.AlignHCenter | Qt.AlignTop
        implicitWidth: Kirigami.Units.iconSizes.small
        implicitHeight: verdictMetrics.height
        Accessible.role: Accessible.StaticText
        Accessible.name: how === "failed" ? i18n("%1: failed", where) : how === "passed" ? i18n("%1: passed", where) : i18n("%1: not known", where)

        Kirigami.Icon {
            anchors.centerIn: parent
            visible: mark.how.length > 0
            width: Kirigami.Units.iconSizes.small
            height: width
            source: mark.how === "failed" ? "dialog-close" : "dialog-ok"
            color: mark.how === "failed" ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.positiveTextColor
            isMask: true
        }
        QQC2.Label {
            anchors.centerIn: parent
            visible: mark.how.length === 0
            text: "–"
            opacity: 0.7
        }
    }
    FontMetrics {
        id: verdictMetrics
        font: Kirigami.Theme.defaultFont
    }

    // "Did I break it?": a row for each test, a mark for each try.
    component Verdicts: GridLayout {
        id: grid
        readonly property var shown: card.judged.slice(0, card.most)
        readonly property var tries: [i18n("Here"), i18n("Again"), String(card.details.commit || "")]

        function words(verdict) {
            switch (verdict) {
            case "broken":
                return i18n("broken by the changes");
            case "didNotFailThere":
                return i18n("didn't fail there, so probably the changes");
            case "notThere":
                return i18n("newer than that commit");
            case "couldNotRun":
                return i18n("couldn't be checked there");
            case "failedThere":
                return i18n("failed there too");
            case "nowAndThen":
                return i18n("fails now and then");
            }
            return "";
        }

        objectName: "testsVerdicts"
        Layout.fillWidth: true
        visible: shown.length > 0
        columns: 5
        columnSpacing: Kirigami.Units.largeSpacing
        rowSpacing: Kirigami.Units.smallSpacing

        QQC2.Label {
            Layout.row: 0
            Layout.column: 0
            text: i18n("Test")
            opacity: 0.7
        }
        Repeater {
            model: grid.tries
            delegate: QQC2.Label {
                required property int index
                required property string modelData
                Layout.row: 0
                Layout.column: 1 + index
                Layout.alignment: Qt.AlignHCenter
                text: modelData
                textFormat: Text.PlainText
                opacity: 0.7
            }
        }
        Repeater {
            model: grid.shown
            delegate: Text {
                id: name
                required property int index
                required property var modelData
                readonly property bool linked: !!modelData.rel
                Layout.row: 1 + index
                Layout.column: 0
                Layout.alignment: Qt.AlignTop
                // A long name leaves room for its verdict; hovering tells it.
                Layout.maximumWidth: Math.max(Kirigami.Units.gridUnit * 6, grid.width * 0.45)
                text: modelData.name
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: linked ? Kirigami.Theme.linkColor : Kirigami.Theme.textColor
                font.family: Kirigami.Theme.defaultFont.family
                font.pointSize: Kirigami.Theme.defaultFont.pointSize
                font.underline: linked
                Accessible.role: linked ? Accessible.Link : Accessible.StaticText
                Accessible.name: text
                QQC2.ToolTip.visible: nameHover.hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
                QQC2.ToolTip.text: [modelData.name, modelData.rel ? modelData.rel + (modelData.line > 0 ? ":" + modelData.line : "") : "", modelData.message || ""]
                    .filter(part => part.length > 0).join("\n")
                HoverHandler {
                    id: nameHover
                    cursorShape: name.linked ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
                TapHandler {
                    enabled: name.linked
                    onTapped: card.openFileRequested(name.modelData.path, Math.max(1, name.modelData.line))
                }
            }
        }
        Repeater {
            model: grid.shown.length * 3
            delegate: Mark {
                required property int index
                readonly property var one: grid.shown[Math.floor(index / 3)] || ({})
                readonly property int nth: index % 3
                Layout.row: 1 + Math.floor(index / 3)
                Layout.column: 1 + nth
                where: grid.tries[nth]
                how: nth === 0 ? "failed" : nth === 1 ? one.again || ""
                    : one.verdict === "broken" ? "passed" : one.verdict === "failedThere" ? "failed" : ""
            }
        }
        Repeater {
            model: grid.shown
            delegate: QQC2.Label {
                required property int index
                required property var modelData
                Layout.row: 1 + index
                Layout.column: 4
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                text: grid.words(modelData.verdict)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: modelData.verdict === "broken" || modelData.verdict === "didNotFailThere" ? Kirigami.Theme.negativeTextColor
                    : modelData.verdict === "nowAndThen" ? Kirigami.Theme.neutralTextColor : Kirigami.Theme.textColor
            }
        }
        QQC2.Label {
            Layout.row: 1 + grid.shown.length
            Layout.column: 0
            Layout.columnSpan: 5
            visible: card.judged.length > card.most
            text: i18n("and %1 more", card.judged.length - card.most)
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
            Verdicts {
                visible: card.phase === "judged" && card.judged.length > 0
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
