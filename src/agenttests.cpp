// run_tests and test_setup in the app (docs/run-tests.md): the agent runs the
// project's tests with a command the user approved once, and hears what
// changed since the last run. src/testrun/ runs them and reads the results,
// TestQueue has the tabs take turns, TestSetups keeps the command and the
// last result; here are the tools, the approval, the chat's card, and the
// result that comes after the call was answered ("still running").

#include "agentsession.h"
#include "chatmodel.h"
#include "fileutils.h"
#include "git/commitcopy.h"
#include "git/worktrees.h"
#include "mcpserver.h"
#include "testqueue.h"
#include "testsetups.h"
#include "workplaces.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QSet>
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
// More failures than this run again as the whole set: that many names are no
// quicker, and a commit that breaks them all is one thing to find.
constexpr qsizetype MostNamed = 20;
// A copy's first build is a whole one.
constexpr int FreshCopySeconds = 1800;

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

QString verdictName(TestRun::Verdict verdict)
{
    switch (verdict) {
    case TestRun::Verdict::Broken:
        return u"broken"_s;
    case TestRun::Verdict::FailedThere:
        return u"failedThere"_s;
    case TestRun::Verdict::NowAndThen:
        return u"nowAndThen"_s;
    case TestRun::Verdict::NotThere:
        return u"notThere"_s;
    case TestRun::Verdict::CouldNotRun:
        return u"couldNotRun"_s;
    case TestRun::Verdict::DidNotFailThere:
        return u"didNotFailThere"_s;
    }
    return {};
}

// How a test did the second time here, for the card's mark: "failed",
// "passed", or nothing when it wasn't seen to run then. (On the commit, the
// verdict says it.)
QString secondTry(const TestRun::Judged &one, const TestRun::Result &again, const TestRun::Setup &setup)
{
    if (one.verdict == TestRun::Verdict::NowAndThen) {
        return u"passed"_s;
    }
    // Only a second run that got to its end is compared at all.
    if (setup.results == TestRun::Reader::ExitCode) {
        return u"failed"_s;
    }
    for (const TestRun::Test &test : again.tests) {
        if (test.key() == one.test.key()) {
            return test.status == TestRun::Test::Status::Failed ? u"failed"_s : QString();
        }
    }
    return {};
}

// Whether a run got as far as its tests and to their end.
bool complete(const TestRun::Result &result)
{
    return result.readable && !result.stopped && !result.timedOut && !result.buildFailed && !result.couldNotStart;
}

// A line for the report, or nothing.
QString editedMeanwhile(const QStringList &files)
{
    return files.isEmpty() ? QString()
                           : u"\nEdited while they ran, so this may be of a mix of old and new code: %1%2"_s.arg(
                                 files.first(qMin(files.size(), FilesNamed)).join(u", "_s),
                                 files.size() > FilesNamed ? u" and %1 more"_s.arg(files.size() - FilesNamed) : QString());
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

// The names to run these tests by; none for all the tests.
QStringList namesAgain(const QList<TestRun::Test> &failing, const TestRun::Setup &setup)
{
    const TestRun::Names names = TestRun::namesFor(setup, failing);
    return names.whole || failing.size() > MostNamed ? QStringList() : names.names;
}

// What failed in a run, for "did I break it?". One that failed without naming
// a test (an exit code, a line it watches for) is asked about as one test, the
// whole command: `setup` is then read that way.
QList<TestRun::Test> failuresOf(const TestRun::Result &result, TestRun::Setup &setup)
{
    const QList<TestRun::Test> failures = result.failures();
    if (!failures.isEmpty() || result.passedWhole() || !result.names.isEmpty() || result.stopped || result.timedOut || result.buildFailed
        || result.couldNotStart) {
        return failures;
    }
    setup.results = TestRun::Reader::ExitCode;
    return {TestRun::wholeCommand(setup)};
}

// The worktree of a repository inside the tab's folder (`base`) that the agent
// names, or last edited in or went to. The tab's own worktrees are followed by
// Git::Tracker, which only knows the repository the tab's folder is in.
Git::Picked pickInside(const QString &base, const QString &worktree, const QList<WorkPlaces::Place> &newestFirst)
{
    const QString repository = Git::placeOf(base).repository;
    QString following;
    for (const WorkPlaces::Place &place : newestFirst) {
        const Git::Place at = Git::placeOf(place.path);
        if (at.inGit() && at.repository == repository) {
            following = at.top;
            break;
        }
    }
    return Git::pickFolder(base, worktree, {}, following);
}
}

// "Did I break it?" (`since`; docs/run-tests.md): up to three runs in turn, one
// answer. Skipped steps: the first when the last run's failures are known,
// the last when all of them pass the second time.
struct Question {
    enum Step { First, Again, There };
    Step step = Again;
    QString commit; // its short hash
    QStringList changed; // the files that differ from it
    QList<TestRun::Test> failing;
    QStringList passNow; // passed the second time, but files were changed in between
    QStringList onlyAgain; // failed only in the second run
    TestRun::Result again;
    QString edited; // a line, when files were edited during it
    QStringList logs;
    qint64 ms = 0;
};

// A run under way: one for a tab.
struct AgentSession::Tests {
    QPointer<TestJob> job;
    TestRun::Setup setup;
    std::optional<Question> question;
    QString since; // as the agent gave it
    QString sessionId;
    QString card; // its row in the chat
    QString folder;
    QString note; // which worktree, when it isn't the tab's folder
    QStringList names; // the agent's `only`
    QStringList running; // those of the run under way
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
    static const bool swept = [] {
        TestSetups::sweepCopies();
        return true;
    }();
    Q_UNUSED(swept)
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
                  {u"since"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"\"Did I break it?\", for certain: a git commit to compare with, e.g. \"HEAD\" for the last one. The last run's "
                                "failures (or those of `only`) run a second time here, then in a separate copy of that commit, and each is told apart: "
                                "it came with the changes since, it failed there too, it fails now and then, or it isn't in that commit. Your files "
                                "aren't touched; no stash or checkout needed."_s}}},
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
                  {u"prepare"_s,
                   list(u"For run_tests' `since`: a command that gets a new copy of an older commit ready before its build, as it has no "
                        "files git ignores, e.g. [\"cmake\", \"-B\", \"build\"], [\"npm\", \"ci\"] or [\"uv\", \"sync\"]. It never runs in the "
                        "project's folder. An empty list: none."_s)},
                  {u"prepare_when"_s,
                   list(u"The files whose change makes `prepare` run again there, e.g. [\"package-lock.json\"]."_s)},
                  {u"folder"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"The folder to run in, when it isn't the project's own but one inside it, e.g. the repository's (\"app\")."_s}}},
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
        const bool there = m_tests->question && m_tests->question->step == Question::There;
        return (there ? u"The failing tests failed a second time here, and run on %1 next. "_s.arg(m_tests->question->commit) : QString())
            + u"Waiting for %1: whole runs take turns, so they don't slow each other down. Yours start by themselves."_s.arg(
                   ahead.isEmpty() ? u"another run"_s : ahead)
            + then;
    }
    const qint64 ms = job->startedAt().msecsTo(QDateTime::currentDateTime());
    QString text = u"Still running after %1: %2."_s.arg(duration(ms), howFar(m_tests->done, m_tests->failed, m_tests->total));
    if (m_tests->question && m_tests->question->step == Question::There) {
        text = u"The failing tests failed a second time here, and run on %1 now, in a separate copy (%2 so far, %3)."_s.arg(
            m_tests->question->commit, duration(ms), howFar(m_tests->done, m_tests->failed, m_tests->total));
    } else if (m_tests->question && m_tests->question->step == Question::Again) {
        text = u"The failing tests run a second time here (%1 so far, %2); those that fail again run on %3 next."_s.arg(
            duration(ms), howFar(m_tests->done, m_tests->failed, m_tests->total), m_tests->question->commit);
    } else if (m_tests->running.isEmpty() && m_tests->last.known && m_tests->last.known->names.isEmpty() && m_tests->last.known->ms > 0) {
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
    const QString since = arguments.value(u"since").toString().trimmed();
    if (m_tests && m_tests->job) {
        if (last || names != m_tests->names || since != m_tests->since) {
            const QString report = m_tests->last.report;
            reply((last ? QString() : u"Your tests are running already, and a tab has one run at a time (`stop: true` ends it). "_s) + testsUnderWay()
                  + (last && !report.isEmpty() ? QString(u"\n\nThe run before it:\n"_s + report) : QString()),
                  !last);
            return;
        }
        waitForTests(callId); // asked again: waits a little more for the same run
        return;
    }
    const QString tabFolder = projectFolder(m_workingDirectory);
    if (tabFolder.isEmpty()) {
        reply(u"This chat has no project folder."_s, true);
        return;
    }
    // The tab's folder, or the one inside it with the command; or the
    // worktree the agent works in or names.
    QString why;
    const QString base = TestSetups::baseFor(tabFolder, &why);
    if (base.isEmpty()) {
        reply(why, true);
        return;
    }
    const Git::Picked picked = base == tabFolder ? pickCodeFolder(arguments, {}) : pickInside(base, arguments.value(u"worktree").toString().trimmed(), workPlaces().places());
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
    std::optional<TestRun::Setup> setup = TestSetups::setupFor(picked.folder);
    if (!setup) {
        reply(u"No test command is set up for this project yet. Give it with test_setup, e.g. {\"command\": [\"python3\", "
              "\"tests/run_all.py\"], \"only_arguments\": [\"tests/run_all.py\", \"{names}\"]}: the user is asked once, then runs "
              "need no approval."_s,
              true);
        return;
    }
    if (!TestRun::argumentsFor(*setup, names, &why)) {
        reply(why, true);
        return;
    }
    std::optional<Question> question;
    if (!since.isEmpty()) {
        question.emplace();
        question->commit = Git::commitNamed(picked.folder, since, &why);
        if (question->commit.isEmpty()) {
            reply(note + why, true);
            return;
        }
        if (const std::optional<QStringList> changed = Git::changedSince(picked.folder, question->commit)) {
            if (changed->isEmpty()) {
                const QString before = Git::commitNamed(picked.folder, since + u"~1"_s);
                reply(note + u"Nothing has changed since %1 (%2), so the tests would only run on the same code twice."_s.arg(since, question->commit)
                          + (before.isEmpty() ? QString() : u" To ask about that commit itself, give the one before it: since: \"%1~1\" (%2)."_s.arg(since, before)),
                      true);
                return;
            }
            question->changed = *changed;
        }
        if (before.known && names.isEmpty()) {
            question->failing = failuresOf(*before.known, *setup);
        }
        question->step = question->failing.isEmpty() ? Question::First : Question::Again;
    }

    auto tests = std::make_shared<Tests>();
    tests->sessionId = m_sessionId;
    tests->card = u"tests-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    tests->folder = picked.folder;
    tests->note = note;
    tests->setup = *setup;
    tests->names = names;
    tests->since = since;
    tests->question = question;
    tests->last = before;
    tests->thisTurn = m_status == Prompting;
    m_tests = tests;
    m_chat->appendTests(tests->card, {});
    if (question && question->step == Question::Again) {
        startTests(namesAgain(question->failing, *setup), before.known->startedAt);
    } else {
        startTests(names, before.known ? before.known->startedAt : QDateTime());
    }
    waitForTests(callId);
}

// One run of m_tests: here, or in the copy of the commit it asks about.
void AgentSession::startTests(const QStringList &names, const QDateTime &changedSince, bool inCopy)
{
    const std::shared_ptr<Tests> tests = m_tests;
    const std::optional<TestRun::Result> &known = tests->last.known;
    tests->running = names;
    tests->done = tests->failed = 0;
    tests->total = !names.isEmpty() ? int(names.size()) : known && known->names.isEmpty() ? countOf(*known) : 0;
    TestPlan plan;
    plan.tab = m_noteBoard ? m_noteBoard->nameOf(this) : QFileInfo(m_workingDirectory).fileName();
    plan.setup = tests->setup;
    plan.folder = inCopy ? TestSetups::copyFor(tests->folder).folder : tests->folder;
    plan.names = names;
    plan.logPath = TestSetups::newLog(tests->folder);
    plan.changedSince = changedSince;
    if (inCopy) {
        plan.before = [folder = tests->folder, commit = tests->question->commit, setup = tests->setup] {
            const TestSetups::CopyMade made = TestSetups::makeCopy(folder, commit, setup);
            return TestPlan::Ready{made.error, made.prepare, made.fresh || made.prepare ? FreshCopySeconds : 0};
        };
    }
    tests->job = TestQueue::instance()->add(plan);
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
    appendLog(u"run_tests: %1 in %2"_s.arg(names.isEmpty() ? u"all the tests"_s : names.join(u", "_s),
                                           inCopy ? u"a copy of %1"_s.arg(tests->question->commit) : FileUtils().displayPath(tests->folder)));
    showTests();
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
                         {u"names"_s, m_tests->running},
                         {u"step"_s, !m_tests->question ? QString() : m_tests->question->step == Question::There ? u"there"_s
                              : m_tests->question->step == Question::Again ? u"again"_s : u"first"_s},
                         {u"commit"_s, m_tests->question ? m_tests->question->commit : QString()},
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
    if (tests->question && tests->question->step != Question::First) {
        testsAsked(tests, result);
        return;
    }
    const TestJob *job = tests->job;
    const TestRun::Result *last = tests->last.known ? &*tests->last.known : nullptr;
    const QString logPath = QFileInfo::exists(job->plan.logPath) ? job->plan.logPath : QString();
    QString report = TestRun::report(result, last, job->changedBefore(), FileUtils().displayPath(logPath));
    if (tests->byUser) {
        report = u"The user stopped the run.\n"_s + report;
    }
    report += editedMeanwhile(job->changedMeanwhile());
    const TestRun::Comparison changes = last ? TestRun::compare(*last, result) : TestRun::Comparison{result.failures(), {}, {}, {}, {}};
    // A run cut short, or one that never got to its tests, says nothing of
    // the tests it didn't reach: what was known of them stays.
    const bool whole = complete(result);
    TestSetups::Last now;
    now.finishedAt = QDateTime::currentDateTime();
    now.known = !whole ? tests->last.known : last ? std::optional(TestRun::merged(*last, result)) : std::optional(result);
    if (tests->question) {
        Question &question = *tests->question;
        question.failing = failuresOf(result, tests->setup);
        if (!question.failing.isEmpty()) {
            now.report = report;
            TestSetups::setLast(tests->folder, now);
            tests->last = now;
            question.step = Question::Again;
            question.ms = result.ms;
            m_tests = tests;
            startTests(namesAgain(question.failing, tests->setup), result.startedAt);
            return;
        }
        report += result.passedWhole() ? u"\nNothing failed here, so there was nothing to compare with %1."_s.arg(question.commit)
                                       : u"\nSo nothing was compared with %1."_s.arg(question.commit);
    }
    now.report = report;
    TestSetups::setLast(tests->folder, now);
    showEndedTests(tests, result, changes, report);
    tellTests(tests, report);
}

// A run of "did I break it?" has ended: the second one here, or the one in the
// copy of the commit. What was known of the tests stays as it was.
void AgentSession::testsAsked(const std::shared_ptr<Tests> &tests, const TestRun::Result &result)
{
    Question &question = *tests->question;
    const TestJob *job = tests->job;
    const bool there = question.step == Question::There;
    const bool reached = !result.stopped && !result.timedOut && !result.prepareFailed && !result.buildFailed && !result.couldNotStart;
    question.ms += result.ms;
    if (QFileInfo::exists(job->plan.logPath)) {
        question.logs.append(u"%1: %2"_s.arg(there ? u"on "_s + question.commit : u"here"_s, FileUtils().displayPath(job->plan.logPath)));
    }
    const QString stopped = tests->byUser ? u"The user stopped the run.\n"_s : QString();

    TestRun::Base base{question.commit, false, {}, {}};
    if (!there) {
        question.again = result;
        question.edited = editedMeanwhile(job->changedMeanwhile());
        if (!reached) {
            const QString report = stopped + u"The second run here didn't get to the end, so nothing was compared with %1.\n"_s.arg(question.commit)
                + TestRun::report(result, nullptr, {}, FileUtils().displayPath(job->plan.logPath));
            rememberReport(tests, report);
            showEndedTests(tests, result, {result.failures(), {}, {}, {}, {}}, report);
            tellTests(tests, report);
            return;
        }
        QSet<QString> known;
        for (const TestRun::Test &test : std::as_const(question.failing)) {
            known.insert(test.key());
        }
        for (const TestRun::Test &test : result.failures()) {
            if (!known.contains(test.key()) && tests->setup.results != TestRun::Reader::ExitCode) {
                question.onlyAgain.append(test.key());
            }
        }
        QList<TestRun::Test> still;
        QList<TestRun::Test> passed;
        for (const TestRun::Judged &one : TestRun::judge(question.failing, result, base, tests->setup)) {
            (one.verdict == TestRun::Verdict::NowAndThen ? passed : still).append(one.test);
        }
        // Edited since it was seen failing: that it passes says nothing of
        // failing now and then.
        if (!job->changedBefore().isEmpty()) {
            for (const TestRun::Test &test : std::as_const(passed)) {
                question.passNow.append(test.key());
            }
            question.failing = still;
        }
        if (!still.isEmpty()) {
            base.whyNot = TestSetups::whyNotInCopy(tests->folder, tests->setup);
            if (base.whyNot.isEmpty()) {
                question.step = Question::There;
                m_tests = tests;
                startTests(namesAgain(still, tests->setup), {}, true);
                return;
            }
        }
    } else {
        TestSetups::copyUsed(tests->folder, reached || result.buildFailed);
        // Some runners (pytest) end at once when one of the names isn't
        // there: a test newer than the commit. All of them, then.
        if (reached && !result.readable && job->plan.names.size() > 1) {
            m_tests = tests;
            startTests({}, {}, true);
            return;
        }
        base.ran = !result.couldNotStart;
        base.whyNot = result.error;
        base.result = result;
    }

    const QList<TestRun::Judged> judged = question.failing.isEmpty() ? QList<TestRun::Judged>()
                                                                     : TestRun::judge(question.failing, question.again, base, tests->setup);
    QStringList lines;
    if (!judged.isEmpty()) {
        lines.append(TestRun::judgedReport(judged, base, question.changed));
    }
    if (!question.passNow.isEmpty()) {
        lines.append(u"Passed this time: %1. Files were changed since it was seen failing, so it may be fixed, or fail now and then."_s.arg(
            question.passNow.join(u", "_s)));
    }
    if (!question.onlyAgain.isEmpty()) {
        lines.append(u"Failed only in the second run here, so not compared: %1."_s.arg(question.onlyAgain.join(u", "_s)));
    }
    if (!question.logs.isEmpty()) {
        lines.append(u"Full output "_s + question.logs.join(u"; "_s));
    }
    const QString report = stopped + lines.join(u'\n') + question.edited;
    rememberReport(tests, report);

    QVariantList rows;
    QStringList verdicts;
    for (const TestRun::Judged &one : judged) {
        QVariantMap row = cardTests({one.test}, tests->folder).constFirst().toMap();
        row.insert(u"verdict"_s, verdictName(one.verdict));
        row.insert(u"why"_s, one.why);
        row.insert(u"again"_s, secondTry(one, question.again, tests->setup));
        rows.append(row);
        verdicts.append(verdictName(one.verdict));
    }
    const QString logPath = QFileInfo::exists(job->plan.logPath) ? job->plan.logPath : QString();
    m_chat->updateTests(tests->card,
                        {{u"state"_s, u"judged"_s},
                         {u"commit"_s, question.commit},
                         {u"judged"_s, rows},
                         {u"passNow"_s, question.passNow},
                         {u"onlyAgain"_s, question.onlyAgain},
                         {u"ms"_s, question.ms},
                         {u"log"_s, logPath},
                         {u"text"_s, report}});
    appendLog(u"run_tests since %1: %2 in %3"_s.arg(question.commit, verdicts.isEmpty() ? u"all pass now"_s : verdicts.join(u", "_s), duration(question.ms)));
    tellTests(tests, report);
}

void AgentSession::rememberReport(const std::shared_ptr<Tests> &tests, const QString &report)
{
    TestSetups::Last now = tests->last;
    now.finishedAt = QDateTime::currentDateTime();
    now.report = report;
    TestSetups::setLast(tests->folder, now);
}

void AgentSession::showEndedTests(const std::shared_ptr<Tests> &tests, const TestRun::Result &result, const TestRun::Comparison &changes, const QString &report)
{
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
    const QString logPath = tests->job->plan.logPath;
    m_chat->updateTests(tests->card,
                        {{u"state"_s, state},
                         {u"names"_s, tests->running},
                         {u"passed"_s, result.passed},
                         {u"failed"_s, result.failed},
                         {u"skipped"_s, result.skipped},
                         {u"total"_s, countOf(result)},
                         {u"ms"_s, result.ms},
                         {u"compared"_s, tests->last.known.has_value()},
                         {u"newlyFailing"_s, cardTests(changes.newlyFailing, tests->folder)},
                         {u"stillFailing"_s, cardTests(changes.stillFailing, tests->folder)},
                         {u"fixed"_s, changes.fixed + changes.noLongerFailing},
                         {u"skippedNames"_s, skipped},
                         {u"notes"_s, result.notes},
                         {u"error"_s, result.error},
                         {u"tail"_s, result.tail},
                         {u"log"_s, QFileInfo::exists(logPath) ? logPath : QString()},
                         {u"text"_s, report}});
    appendLog(u"run_tests: %1, %2 passed, %3 failed, %4 skipped in %5"_s.arg(state,
                                                                              QString::number(result.passed),
                                                                              QString::number(result.failed),
                                                                              QString::number(result.skipped),
                                                                              duration(result.ms)));
}

// The result, to the calls that wait for it, or else as a message of its own.
void AgentSession::tellTests(const std::shared_ptr<Tests> &tests, const QString &report)
{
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
    const QString tabFolder = projectFolder(m_workingDirectory);
    if (tabFolder.isEmpty()) {
        reply(u"This chat has no project folder."_s, true);
        return;
    }
    QString why;
    QString folder = TestSetups::baseFor(tabFolder, &why);
    if (arguments.contains(u"folder"_s)) {
        const QString inside = QDir::cleanPath(arguments.value(u"folder").toString().trimmed());
        folder = QDir(tabFolder).filePath(inside);
        if (inside.startsWith(u"../"_s) || inside == u".."_s || QDir::isAbsolutePath(inside) || !QFileInfo(folder).isDir()) {
            reply(u"`folder` is a folder inside the project, written from its own folder."_s, true);
            return;
        }
        folder = QDir::cleanPath(folder);
    }
    if (folder.isEmpty()) {
        reply(why, true);
        return;
    }
    const QString inside = folder == tabFolder ? QString() : QDir(tabFolder).relativeFilePath(folder);
    const auto details = [inside](const TestRun::Setup &setup) {
        QStringList lines{TestSetups::describe(setup)};
        if (!inside.isEmpty()) {
            lines.prepend(u"# In %1/"_s.arg(inside));
        }
        if (!setup.prepareWhen.isEmpty()) {
            lines << u"Prepared again there when one of these changes: "_s + setup.prepareWhen.join(u", "_s);
        }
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
    if (arguments.contains(u"prepare"_s)) {
        const QStringList prepare = words(arguments.value(u"prepare"));
        wanted.prepareProgram = prepare.value(0);
        wanted.prepareArguments = prepare.mid(1);
    }
    if (arguments.contains(u"prepare_when"_s)) {
        wanted.prepareWhen = strings(arguments.value(u"prepare_when"));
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
        && now->buildProgram == wanted.buildProgram && now->buildArguments == wanted.buildArguments
        && now->prepareProgram == wanted.prepareProgram && now->prepareArguments == wanted.prepareArguments) {
        if (*now != wanted) {
            TestSetups::approve(folder, wanted);
        }
        reply((*now == wanted ? u"That's what is set up already:\n"_s : u"Changed; the commands are the ones the user approved:\n"_s) + details(wanted));
        return;
    }
    const QString title = now ? u"run this project's tests with a changed command, whenever it wants to"_s
                              : u"run this project's tests with this command, whenever it wants to"_s;
    const QString commands = (inside.isEmpty() ? QString() : u"# In %1/\n"_s.arg(inside)) + TestSetups::describe(wanted);
    askUser(title, commands, [this, callId, folder, wanted, details](bool allowed, bool answered) {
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
