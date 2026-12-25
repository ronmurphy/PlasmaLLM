// run_tests and test_setup in the app (docs/run-tests.md): the agent runs the
// project's tests with a command the user approved once, and hears what
// changed since the last run. src/testrun/ runs them and reads the results,
// TestQueue has the tabs take turns, TestSetups keeps the command and the
// last result; here are the tools, the approval, the chat's card, and the
// result that comes after the call was answered ("still running").

#include "agentsession.h"
#include "chatmodel.h"
#include "fileutils.h"
#include "mcpserver.h"
#include "testqueue.h"
#include "testsetups.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace
{
// The chat folds this message under the card (MessageDelegate's testsTold):
// change the two together.
const QString FromApp = u"[From Plasma LLM] The tests you started with run_tests "_s;

// How long a call waits for its run before it's answered "still running".
// Most projects' whole runs take 7 to 57 s here (measured, 2026-12-24); past
// this, the agent had better go on.
int answerAfterMs()
{
    bool ok = false;
    const int ms = qEnvironmentVariableIntValue("PLASMALLM_TESTS_ANSWER_MS", &ok); // for the tests
    return ok && ms > 0 ? ms : 20000;
}

constexpr qsizetype FilesNamed = 8;

QString duration(qint64 ms)
{
    const qint64 seconds = qMax<qint64>(1, qRound64(double(ms) / 1000));
    return seconds < 90 ? u"%1 s"_s.arg(seconds) : seconds % 60 == 0 ? u"%1 min"_s.arg(seconds / 60) : u"%1 min %2 s"_s.arg(seconds / 60).arg(seconds % 60);
}

QStringList strings(const QJsonValue &value)
{
    if (value.isString()) {
        return {value.toString()};
    }
    QStringList out;
    for (const QJsonValue &item : value.toArray()) {
        out.append(item.toString());
    }
    return out;
}

// A command as an argument gives it: a list of words, or (some agents) one
// string, split as a shell would without running one.
QStringList words(const QJsonValue &value)
{
    return value.isString() ? QProcess::splitCommand(value.toString()) : strings(value);
}

int countOf(const TestRun::Result &result)
{
    return result.passed + result.failed + result.skipped;
}

QVariantList cardTests(const QList<TestRun::Test> &tests, const QString &folder)
{
    QVariantList out;
    for (const TestRun::Test &test : tests) {
        out.append(QVariantMap{
            {u"name"_s, test.key()},
            {u"rel"_s, test.file},
            {u"path"_s, test.file.isEmpty() ? QString() : QDir(folder).filePath(test.file)},
            {u"line"_s, test.line},
            {u"message"_s, test.message.section(u'\n', 0, 0)},
        });
    }
    return out;
}
}

// A run under way: one for a tab.
struct AgentSession::Tests {
    QPointer<TestJob> job;
    QString sessionId;
    QString card; // its row in the chat
    QString folder;
    QString note; // which worktree, when it isn't the tab's folder
    QStringList names;
    TestSetups::Last last;
    QList<int> calls; // waiting for the result
    int done = 0;
    int failed = 0;
    int total = 0; // 0 when not known
    bool thisTurn = true; // started in the turn that runs
    bool quiet = false; // the agent isn't told: it stopped them, or its turn was
    bool byUser = false; // stopped with the card's button
};

void AgentSession::setUpTests()
{
    connect(this, &AgentSession::turnFinished, this, [this](const QString &stopReason) {
        if (!m_tests) {
            return;
        }
        // The user's Stop ends what the turn started, as it does a command.
        if (stopReason == u"cancelled"_s && m_tests->thisTurn && m_tests->job) {
            m_tests->quiet = true;
            m_tests->job->stop();
            return;
        }
        m_tests->thisTurn = false;
    });
    connect(this, &AgentSession::statusChanged, this, [this] {
        if (m_status == Ready && !m_testsMessage.isEmpty()) {
            QTimer::singleShot(0, this, &AgentSession::deliverTests);
        }
    });
    // Another chat was opened: nobody is left to tell, and the card is gone.
    connect(this, &AgentSession::sessionChanged, this, [this] {
        if (m_sessionId.isEmpty()) {
            return;
        }
        if (m_tests && m_tests->sessionId != m_sessionId) {
            dropTests();
        }
        if (m_testsMessageFor != m_sessionId) {
            m_testsMessage.clear();
        }
    });
}

void AgentSession::dropTests()
{
    if (const std::shared_ptr<Tests> tests = std::exchange(m_tests, nullptr); tests && tests->job) {
        tests->job->disconnect(this);
        TestQueue::instance()->drop(tests->job);
    }
}

void AgentSession::appendTestTools(QJsonArray &tools, const QJsonObject &worktreeArgument) const
{
    const auto list = [](const QString &description) {
        return QJsonObject{{u"type"_s, u"array"_s}, {u"items"_s, QJsonObject{{u"type"_s, u"string"_s}}}, {u"description"_s, description}};
    };
    tools.append(QJsonObject{
        {u"name"_s, u"run_tests"_s},
        {u"title"_s, u"Run the project's tests"_s},
        {u"description"_s,
         u"Run this project's tests with the command the user approved, and hear what matters: the failures first, each with its "
         "file, line and reason; which of them are new since the last run and which failed already; what was fixed; what was "
         "skipped, by name; and the files changed since the last run. Use it instead of the test command in your shell: no "
         "approval each time, no tail or grep that might cut off the part that counts, and the whole output is kept in a file it "
         "names. It says \"passed\" only when tests ran and none was skipped. A run of more than about 20 seconds goes on in the "
         "background: carry on, or end your turn, and Plasma LLM sends you the result (it doesn't use up your wake_me). Whole "
         "runs take turns with the other tabs'; runs of named tests start at once. When no command is set up yet, it says so: "
         "give one with test_setup."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"only"_s,
                   list(u"Run only these tests, by the names the project's runner takes (a file, a suite, a test). Left out: all of them."_s)},
                  {u"last"_s,
                   QJsonObject{{u"type"_s, u"boolean"_s},
                               {u"description"_s, u"Give the last result again without running anything, or how far a run has got."_s}}},
                  {u"stop"_s, QJsonObject{{u"type"_s, u"boolean"_s}, {u"description"_s, u"Stop your run, and hear what it found until then."_s}}},
                  {u"worktree"_s, worktreeArgument},
              }},
             {u"additionalProperties"_s, false},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"test_setup"_s},
        {u"title"_s, u"Set up the project's tests"_s},
        {u"description"_s,
         u"Say which command run_tests runs in this project. You know the project, so propose its own test runner. The user is "
         "asked once, by Plasma LLM itself, with the exact commands; after that no run needs approval, and only a changed command "
         "asks again. No shell is used: a program and its arguments as they are, from the project's folder. Tests that need a "
         "phone or tablet don't belong here. If the runner works in parallel, have it leave two threads free for the user. Only "
         "what you give is changed; with no arguments, it says what is set up."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"command"_s, list(u"What runs all the tests: the program, then its arguments, e.g. [\"python3\", \"tests/run_all.py\"]."_s)},
                  {u"only_arguments"_s,
                   list(u"The arguments instead, to run tests by name, with {names} where the names go, e.g. [\"tests/run_all.py\", "
                        "\"{names}\"]. An argument that is just {names} becomes one per name; one with more around it is repeated for "
                        "each (\"--tests={names}\")."_s)},
                  {u"build"_s,
                   list(u"A command to run first, e.g. [\"cmake\", \"--build\", \"build\"]. If it fails, that's reported as a failed "
                        "build, not as failed tests. An empty list: none."_s)},
                  {u"results"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray{u"auto"_s, u"text"_s, u"cargo"_s, u"junit"_s, u"exit-code"_s}},
                               {u"description"_s,
                                u"How to read the results. \"auto\" (the default) knows cargo, pytest, Jest, Vitest, Node, Go, TAP, and "
                                "lines like `ok NAME`, `FAIL NAME` and `skip NAME`; \"junit\" reads the XML files the run writes in "
                                "junit_folder (Gradle and others); \"exit-code\" uses only the exit code."_s}}},
                  {u"junit_folder"_s,
                   QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"Where the runner writes JUnit XML, from the project's folder."_s}}},
                  {u"watch"_s,
                   list(u"Regular expressions for lines that always mean a problem, even when the run says it passed (an engine's "
                        "\"SCRIPT ERROR\")."_s)},
                  {u"show"_s, list(u"Regular expressions for lines to show after every run (a score, a coverage figure)."_s)},
                  {u"timeout"_s,
                   QJsonObject{{u"type"_s, u"integer"_s},
                               {u"minimum"_s, 1},
                               {u"maximum"_s, TestRun::MostTimeout},
                               {u"description"_s, u"The most seconds a run may take (default %1)."_s.arg(TestRun::DefaultTimeout)}}},
                  {u"remove"_s, QJsonObject{{u"type"_s, u"boolean"_s}, {u"description"_s, u"Forget this project's test command."_s}}},
              }},
             {u"additionalProperties"_s, false},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}},
    });
}

QString AgentSession::testsState() const
{
    if (!m_tests || !m_tests->job) {
        return {};
    }
    return m_tests->job->waiting() ? u"tests waiting for their turn"_s : u"tests running"_s;
}

// "31 of 49 done, 1 failed".
static QString howFar(int done, int failed, int total)
{
    if (done == 0) {
        return u"none done yet"_s;
    }
    return (total >= done ? u"%1 of %2 done"_s.arg(done).arg(total) : u"%1 done"_s.arg(done))
        + (failed > 0 ? u", %1 failed"_s.arg(failed) : QString());
}

QString AgentSession::testsUnderWay() const
{
    const TestJob *job = m_tests->job;
    const QString then = u" Carry on, or end your turn: Plasma LLM sends you the result when they finish. What you edit meanwhile "
                         "may count in it."_s;
    if (job->waiting()) {
        const QString ahead = TestQueue::instance()->aheadOf(job);
        return u"Waiting for %1: whole runs take turns, so they don't slow each other down. Yours start by themselves."_s.arg(
                   ahead.isEmpty() ? u"another run"_s : ahead)
            + then;
    }
    const qint64 ms = job->startedAt().msecsTo(QDateTime::currentDateTime());
    QString text = u"Still running after %1: %2."_s.arg(duration(ms), howFar(m_tests->done, m_tests->failed, m_tests->total));
    if (job->whole() && m_tests->last.known && m_tests->last.known->names.isEmpty() && m_tests->last.known->ms > 0) {
        text += u" Last time they took %1."_s.arg(duration(m_tests->last.known->ms));
    }
    return text + then;
}

void AgentSession::runTestsTool(int callId, const QJsonObject &arguments)
{
    const auto reply = [this, callId](const QString &text, bool isError = false) {
        m_toolServer->reply(callId, McpServer::textResult(text, isError));
    };
    if (arguments.value(u"stop").toBool()) {
        if (!m_tests || !m_tests->job) {
            reply(u"You have no tests running."_s);
            return;
        }
        m_tests->calls.append(callId); // answered with what was found until then
        m_tests->job->stop();
        return;
    }
    const bool last = arguments.value(u"last").toBool();
    const QStringList names = strings(arguments.value(u"only"));
    if (m_tests && m_tests->job) {
        if (last || names != m_tests->names) {
            const QString report = m_tests->last.report;
            reply((last ? QString() : u"Your tests are running already, and a tab has one run at a time (`stop: true` ends it). "_s) + testsUnderWay()
                  + (last && !report.isEmpty() ? QString(u"\n\nThe run before it:\n"_s + report) : QString()),
                  !last);
            return;
        }
        waitForTests(callId); // asked again: waits a little more for the same run
        return;
    }
    if (projectFolder(m_workingDirectory).isEmpty()) {
        reply(u"This chat has no project folder."_s, true);
        return;
    }
    // The tab's folder, or the worktree the agent works in or names.
    const Git::Picked picked = pickCodeFolder(arguments, {});
    if (!picked.error.isEmpty()) {
        reply(picked.error, true);
        return;
    }
    const TestSetups::Last before = TestSetups::last(picked.folder);
    const QString note = picked.note.isEmpty() ? QString() : QString(picked.note + u'\n');
    if (last) {
        reply(before.isValid() ? u"%1From %2 ago, not run again.\n%3"_s.arg(note,
                                                                             duration(before.finishedAt.msecsTo(QDateTime::currentDateTime())),
                                                                             before.report)
                               : QString(note + u"No tests were run here with run_tests yet."_s));
        return;
    }
    const std::optional<TestRun::Setup> setup = TestSetups::setupFor(picked.folder);
    if (!setup) {
        reply(u"No test command is set up for this project yet. Give it with test_setup, e.g. {\"command\": [\"python3\", "
              "\"tests/run_all.py\"], \"only_arguments\": [\"tests/run_all.py\", \"{names}\"]}: the user is asked once, then runs "
              "need no approval."_s,
              true);
        return;
    }
    QString why;
    if (!TestRun::argumentsFor(*setup, names, &why)) {
        reply(why, true);
        return;
    }

    auto tests = std::make_shared<Tests>();
    tests->sessionId = m_sessionId;
    tests->card = u"tests-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    tests->folder = picked.folder;
    tests->note = note;
    tests->names = names;
    tests->last = before;
    tests->thisTurn = m_status == Prompting;
    tests->total = !names.isEmpty() ? int(names.size()) : before.known && before.known->names.isEmpty() ? countOf(*before.known) : 0;
    tests->job = TestQueue::instance()->add(m_noteBoard ? m_noteBoard->nameOf(this) : QFileInfo(m_workingDirectory).fileName(),
                                            *setup,
                                            picked.folder,
                                            names,
                                            TestSetups::newLog(picked.folder),
                                            before.known ? before.known->startedAt : QDateTime());
    m_tests = tests;
    connect(tests->job, &TestJob::started, this, &AgentSession::showTests);
    // Whose run is ahead can change while it waits.
    connect(TestQueue::instance(), &TestQueue::changed, tests->job, [self = QPointer(this)] {
        if (self) {
            self->showTests();
        }
    });
    connect(tests->job, &TestJob::progress, this, [this](int done, int failed) {
        if (m_tests) {
            m_tests->done = done;
            m_tests->failed = failed;
            showTests();
        }
    });
    connect(tests->job, &TestJob::finished, this, &AgentSession::testsFinished);
    appendLog(u"run_tests: %1 in %2"_s.arg(names.isEmpty() ? u"all the tests"_s : names.join(u", "_s), FileUtils().displayPath(picked.folder)));
    m_chat->appendTests(tests->card, {});
    showTests();
    waitForTests(callId);
}

// The call is answered with the result, or after a while that they still run.
void AgentSession::waitForTests(int callId)
{
    m_tests->calls.append(callId);
    QTimer::singleShot(answerAfterMs(), this, [this, callId, waiting = std::weak_ptr<Tests>(m_tests)] {
        const std::shared_ptr<Tests> tests = waiting.lock();
        if (tests && tests == m_tests && tests->calls.removeOne(callId)) {
            m_toolServer->reply(callId, McpServer::textResult(tests->note + testsUnderWay()));
        }
    });
}

void AgentSession::showTests()
{
    if (!m_tests || !m_tests->job) {
        return;
    }
    const TestJob *job = m_tests->job;
    m_chat->updateTests(m_tests->card,
                        {{u"state"_s, job->waiting() ? u"waiting"_s : u"running"_s},
                         {u"ahead"_s, job->waiting() ? TestQueue::instance()->aheadOf(job) : QString()},
                         {u"names"_s, m_tests->names},
                         {u"done"_s, m_tests->done},
                         {u"failed"_s, m_tests->failed},
                         {u"total"_s, qMax(m_tests->total, m_tests->done)},
                         {u"startedAt"_s, job->waiting() ? 0 : job->startedAt().toMSecsSinceEpoch()}});
}

void AgentSession::testsFinished(const TestRun::Result &result)
{
    const std::shared_ptr<Tests> tests = std::exchange(m_tests, nullptr);
    if (!tests) {
        return;
    }
    const TestJob *job = tests->job;
    const TestRun::Result *last = tests->last.known ? &*tests->last.known : nullptr;
    const QString logPath = QFileInfo::exists(job->logPath) ? job->logPath : QString();
    QString report = TestRun::report(result, last, job->changedBefore(), FileUtils().displayPath(logPath));
    if (tests->byUser) {
        report = u"The user stopped the run.\n"_s + report;
    }
    if (const QStringList meanwhile = job->changedMeanwhile(); !meanwhile.isEmpty()) {
        report += u"\nEdited while they ran, so this may be of a mix of old and new code: %1%2"_s.arg(
            meanwhile.first(qMin(meanwhile.size(), FilesNamed)).join(u", "_s),
            meanwhile.size() > FilesNamed ? u" and %1 more"_s.arg(meanwhile.size() - FilesNamed) : QString());
    }
    // A run cut short, or one that never got to its tests, says nothing of
    // the tests it didn't reach: what was known of them stays.
    const bool complete = result.readable && !result.stopped && !result.timedOut && !result.buildFailed && !result.couldNotStart;
    const TestRun::Comparison changes = last ? TestRun::compare(*last, result) : TestRun::Comparison{result.failures(), {}, {}, {}, {}};
    TestSetups::Last now;
    now.finishedAt = QDateTime::currentDateTime();
    now.report = report;
    now.known = !complete ? tests->last.known : last ? std::optional(TestRun::merged(*last, result)) : std::optional(result);
    TestSetups::setLast(tests->folder, now);

    QStringList skipped;
    for (const TestRun::Test &test : result.skips()) {
        skipped.append(test.message.isEmpty() ? test.key() : u"%1 (%2)"_s.arg(test.key(), test.message.section(u'\n', 0, 0)));
    }
    const QString state = result.stopped       ? u"stopped"_s
        : result.timedOut                      ? u"timedOut"_s
        : result.couldNotStart                 ? u"couldNotStart"_s
        : result.buildFailed                   ? u"buildFailed"_s
        : result.failed > 0                    ? u"failed"_s
        : result.passedWhole() && skipped.isEmpty() ? u"passed"_s
        : result.passedWhole()                 ? u"skipped"_s
        : result.readable                      ? u"problem"_s // a watched line, or an exit code that says no
        : result.exitCode == 0                 ? u"unread"_s
                                               : u"unreadFailed"_s;
    m_chat->updateTests(tests->card,
                        {{u"state"_s, state},
                         {u"names"_s, tests->names},
                         {u"passed"_s, result.passed},
                         {u"failed"_s, result.failed},
                         {u"skipped"_s, result.skipped},
                         {u"total"_s, countOf(result)},
                         {u"ms"_s, result.ms},
                         {u"compared"_s, last != nullptr},
                         {u"newlyFailing"_s, cardTests(changes.newlyFailing, tests->folder)},
                         {u"stillFailing"_s, cardTests(changes.stillFailing, tests->folder)},
                         {u"fixed"_s, changes.fixed + changes.noLongerFailing},
                         {u"skippedNames"_s, skipped},
                         {u"notes"_s, result.notes},
                         {u"error"_s, result.error},
                         {u"tail"_s, result.tail},
                         {u"log"_s, logPath},
                         {u"text"_s, report}});
    appendLog(u"run_tests: %1, %2 passed, %3 failed, %4 skipped in %5"_s.arg(state,
                                                                              QString::number(result.passed),
                                                                              QString::number(result.failed),
                                                                              QString::number(result.skipped),
                                                                              duration(result.ms)));
    if (!tests->calls.isEmpty()) {
        for (const int callId : std::as_const(tests->calls)) {
            m_toolServer->reply(callId, McpServer::textResult(tests->note + report));
        }
        return;
    }
    if (tests->quiet || tests->sessionId != m_sessionId) {
        return;
    }
    const QString message =
        FromApp + u"have ended. Sent automatically: not the user's message or approval.\n\n"_s + tests->note + report;
    // Into the turn that runs, when the agent takes that; not into a
    // /compact, which would lose it.
    if (m_status == Prompting && m_supportsSteering && !m_compacting) {
        sendUrgent(message);
        return;
    }
    m_testsMessage = message;
    m_testsMessageFor = m_sessionId;
    deliverTests();
}

void AgentSession::deliverTests()
{
    if (m_testsMessage.isEmpty() || m_status != Ready || m_sessionId.isEmpty() || m_queuedPrompt || m_restartPending || m_replaying
        || m_quitting) {
        return;
    }
    // What couldn't wait, what blast_radius found and what the user sent
    // go first; this is called again after their turn.
    if (!m_urgentText.isEmpty() || !m_blastMessage.isEmpty() || !m_waiting.isEmpty()) {
        return;
    }
    const QString text = std::exchange(m_testsMessage, QString());
    if (sendAppPrompt(text)) {
        appendLog(u"Told the agent how its tests went"_s);
    } else {
        m_testsMessage = text;
    }
}

void AgentSession::stopTests()
{
    if (m_tests && m_tests->job) {
        m_tests->byUser = true;
        m_tests->job->stop();
    }
}

void AgentSession::testSetupTool(int callId, const QJsonObject &arguments)
{
    const auto reply = [this, callId](const QString &text, bool isError = false) {
        m_toolServer->reply(callId, McpServer::textResult(text, isError));
    };
    const QString folder = projectFolder(m_workingDirectory);
    if (folder.isEmpty()) {
        reply(u"This chat has no project folder."_s, true);
        return;
    }
    const auto details = [](const TestRun::Setup &setup) {
        QStringList lines{TestSetups::describe(setup)};
        lines << u"Results read as: %1%2. Time limit: %3 s."_s.arg(TestRun::readerName(setup.results),
                                                                    setup.junitFolder.isEmpty() ? QString() : u", from "_s + setup.junitFolder,
                                                                    QString::number(setup.timeoutSeconds));
        if (!setup.watch.isEmpty()) {
            lines << u"Always a problem: "_s + setup.watch.join(u" | "_s);
        }
        if (!setup.show.isEmpty()) {
            lines << u"Always shown: "_s + setup.show.join(u" | "_s);
        }
        return lines.join(u'\n');
    };
    const std::optional<TestRun::Setup> now = TestSetups::setupFor(folder);
    if (arguments.isEmpty()) {
        reply(now ? u"run_tests runs this here:\n"_s + details(*now)
                  : u"No test command is set up for this project yet. Give `command`, and `only_arguments` if the runner takes names."_s);
        return;
    }
    if (arguments.value(u"remove").toBool()) {
        reply(TestSetups::forget(folder) ? u"Forgotten. A new command needs the user's approval."_s : u"There was no test command here."_s);
        return;
    }
    TestRun::Setup wanted = now.value_or(TestRun::Setup());
    if (arguments.contains(u"command"_s)) {
        const QStringList command = words(arguments.value(u"command"));
        wanted.program = command.value(0);
        wanted.arguments = command.mid(1);
    }
    if (wanted.program.isEmpty()) {
        reply(u"Give `command`: the program that runs the tests, then its arguments."_s, true);
        return;
    }
    if (arguments.contains(u"only_arguments"_s)) {
        wanted.onlyArguments = words(arguments.value(u"only_arguments"));
        if (wanted.onlyArguments.value(0) == wanted.program) {
            wanted.onlyArguments.removeFirst(); // the whole command was given
        }
    }
    if (arguments.contains(u"build"_s)) {
        const QStringList build = words(arguments.value(u"build"));
        wanted.buildProgram = build.value(0);
        wanted.buildArguments = build.mid(1);
    }
    if (arguments.contains(u"results"_s)) {
        const std::optional<TestRun::Reader> reader = TestRun::readerNamed(arguments.value(u"results").toString());
        if (!reader) {
            reply(u"`results` is one of: auto, text, cargo, junit, exit-code."_s, true);
            return;
        }
        wanted.results = *reader;
    }
    if (arguments.contains(u"junit_folder"_s)) {
        wanted.junitFolder = arguments.value(u"junit_folder").toString().trimmed();
    }
    if (arguments.contains(u"watch"_s)) {
        wanted.watch = strings(arguments.value(u"watch"));
    }
    if (arguments.contains(u"show"_s)) {
        wanted.show = strings(arguments.value(u"show"));
    }
    if (arguments.contains(u"timeout"_s)) {
        wanted.timeoutSeconds = arguments.value(u"timeout").toInt();
    }
    if (const QString wrong = TestRun::problem(wanted); !wrong.isEmpty()) {
        reply(wrong, true);
        return;
    }
    // Only what runs needs the user; how its output is read doesn't.
    if (now && now->program == wanted.program && now->arguments == wanted.arguments && now->onlyArguments == wanted.onlyArguments
        && now->buildProgram == wanted.buildProgram && now->buildArguments == wanted.buildArguments) {
        if (*now != wanted) {
            TestSetups::approve(folder, wanted);
        }
        reply((*now == wanted ? u"That's what is set up already:\n"_s : u"Changed; the commands are the ones the user approved:\n"_s) + details(wanted));
        return;
    }
    const QString title = now ? u"run this project's tests with a changed command, whenever it wants to"_s
                              : u"run this project's tests with this command, whenever it wants to"_s;
    askUser(title, TestSetups::describe(wanted), [this, callId, folder, wanted, details](bool allowed, bool answered) {
        if (allowed) {
            TestSetups::approve(folder, wanted);
            appendLog(u"The user approved run_tests' command: %1"_s.arg(TestSetups::commandText(wanted.program, wanted.arguments)));
        }
        m_toolServer->reply(callId,
                            McpServer::textResult(allowed        ? u"The user approved it, for this project and its worktrees. run_tests runs:\n"_s + details(wanted)
                                                      : answered ? u"The user didn't allow that command. Ask them what they'd like instead."_s
                                                                 : u"The turn ended before the user answered, so nothing was set up."_s,
                                                  !allowed));
    });
}

// The app's own question, shown and answered as an agent's permission request
// is, here and on devices. For what the user must decide whatever mode the
// agent is in, and whatever it's always allowed.
void AgentSession::askUser(const QString &title, const QString &command, std::function<void(bool allowed, bool answered)> then)
{
    const QString key = QString::number(++m_permissionCounter);
    const QJsonObject rawInput{{u"command"_s, command}};
    const QJsonArray options{
        QJsonObject{{u"optionId"_s, u"allow"_s}, {u"name"_s, u"Allow"_s}, {u"kind"_s, u"allow_once"_s}},
        QJsonObject{{u"optionId"_s, u"reject"_s}, {u"name"_s, u"Don't allow"_s}, {u"kind"_s, u"reject_once"_s}},
    };
    const QString toolCallId = u"plasmallm-question-"_s + key;
    const QJsonObject params{
        {u"sessionId"_s, m_sessionId},
        {u"toolCall"_s, QJsonObject{{u"toolCallId"_s, toolCallId}, {u"title"_s, title}, {u"kind"_s, u"execute"_s}, {u"rawInput"_s, rawInput}}},
        {u"options"_s, options},
    };
    m_pendingPermissions.insert(key, QJsonValue());
    m_appQuestions.insert(key, std::move(then));
    m_permissionParams.insert(key, params);
    m_chat->addPermission(key, toolCallId, title, u"execute"_s, {}, QString::fromUtf8(QJsonDocument(rawInput).toJson(QJsonDocument::Indented)), options.toVariantList());
    Q_EMIT pendingPermissionCountChanged();
    Q_EMIT permissionRequested(key, title);
    Q_EMIT permissionAsked(key, params);
    setOnBreak(false); // it needs the user: back from the break room
}
