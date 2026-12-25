// run_tests (docs/run-tests.md): a project's tests run with the command
// the user approved, their results read from what the runner printed (or
// the JUnit XML files it wrote), and compared with the last run, so an
// agent hears what is newly failing, what was failing already, what was
// fixed and what was skipped. Qt Core only.
//
// The readers are a port of Kognit's (crates/kognit-app/src/testrun.rs and
// parse_cargo_test in shell.rs), with the passes and skips kept as well,
// since "fixed" can only be said of a test seen to pass.
//
// What isn't here, the app's side: where a setup and the last result are
// kept, the approval, taking turns across tabs, the wake, and Git.

#pragma once

#include <QDateTime>
#include <QDebug>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

class QThread;

#include <optional>

class QProcess;
class QTimer;
class QFile;

namespace TestRun
{

// How a run's results are read.
enum class Reader {
    // cargo's text if the output has it, else JUnit files if the setup
    // names a folder and fresh ones are there, else the text's marks.
    Auto,
    // cargo test's text: every test binary's "test result:" line added up.
    Cargo,
    // JUnit XML files written during the run, under `junitFolder`.
    JUnit,
    // The marks test runners share: `ok NAME`, `FAIL NAME`, `skip NAME`,
    // pytest's `FAILED file::test`, Jest's `●`, Go's `--- FAIL:`, TAP's
    // `not ok`, and the like.
    Text,
    // Only the exit code and the last lines.
    ExitCode,
};

QString readerName(Reader reader);
std::optional<Reader> readerNamed(const QString &name);

// What the user approved for a project: no shell, a program and its
// arguments as they are.
struct Setup {
    QString program;
    QStringList arguments;
    // For named tests: the arguments, with `{names}` where the names go.
    // An argument that is just `{names}` becomes one argument per name
    // (`pytest tests/a.py::t tests/b.py::u`); one with more around it is
    // written once per name (`--tests={names}` gives `--tests=A
    // --tests=B`). Empty: no named runs.
    QStringList onlyArguments;
    // Run before the tests, when given; its failure is a failed build,
    // not failing tests.
    QString buildProgram;
    QStringList buildArguments;
    // Run before the build, only when the app asks for it (in its copy of a
    // commit, the first time and when the command or one of the
    // `prepareWhen` files changed): what a fresh folder lacks, such as
    // `cmake -B build`, `npm ci` or `uv sync`. Its failure is a failed
    // prepare. The files are from the project's folder; the app hashes them.
    QString prepareProgram;
    QStringList prepareArguments;
    QStringList prepareWhen;
    Reader results = Reader::Auto;
    // Where the runner writes JUnit XML, from the run's folder; read
    // through, only files written during the run.
    QString junitFolder;
    // Regular expressions: a line matching `watch` always means a problem
    // (a script that stops halfway and still exits with 0); one matching
    // `show` is shown after every run.
    QStringList watch;
    QStringList show;
    int timeoutSeconds = 600;

    QJsonObject toJson() const;
    static Setup fromJson(const QJsonObject &json);
    bool operator==(const Setup &other) const;
    bool operator!=(const Setup &other) const
    {
        return !(*this == other);
    }
};

constexpr int DefaultTimeout = 600;
constexpr int MostTimeout = 3600;

// What is wrong with a setup, in a sentence for the agent, or empty. A
// shell given a command line (`sh -c`, `bash -lc`, `cmd /c`, `pwsh
// -Command`) is refused, for the tests and the build alike, so that "no
// shell" stays true; a shell running a script file in the project is not.
QString problem(const Setup &setup);

// The arguments for a run: all the tests, or the `names` (checked: letters,
// digits and `_ . : / * - ^ $ | [ ]`, not starting with `-`; no shell sees
// them, and `^$|` let a Go name be a pattern). Empty, with `why` set,
// when they can't be run.
std::optional<QStringList> argumentsFor(const Setup &setup, const QStringList &names, QString *why);

struct Test {
    enum class Status { Passed, Failed, Skipped };
    QString name;
    // The test binary or file it ran in, when the runner says and two
    // could have the same name (cargo's "unittests src/lib.rs").
    QString suite;
    Status status = Status::Failed;
    // Where it failed, from the project's folder; line 0 when unknown.
    QString file;
    int line = 0;
    // Why it failed or was skipped, as the runner put it; may be empty.
    QString message;

    // What two runs' tests are matched by.
    QString key() const
    {
        return suite.isEmpty() ? name : suite + u" > " + name;
    }
    bool operator==(const Test &other) const;
};

// For tests and logs: `{key status file:line message}`.
QDebug operator<<(QDebug debug, const Test &test);

struct Result {
    // The tests read, in the order told. The passes are listed only where
    // the runner names them (`passesListed`); else only counted.
    QList<Test> tests;
    bool passesListed = false;
    int passed = 0;
    int failed = 0;
    int skipped = 0;
    // Anything read at all: tests, counts or a summary.
    bool readable = false;
    // The lines that sum the run up ("2 failed, 5 passed in 0.12s").
    QStringList summary;
    // The lines a setup watches for (each makes the run a failed one), and
    // those it shows.
    QStringList notes;
    QStringList shown;

    int exitCode = 0;
    bool crashed = false; // ended by a signal
    bool timedOut = false;
    bool stopped = false;
    bool buildFailed = false;
    bool prepareFailed = false;
    bool couldNotStart = false;
    QString error; // why it couldn't start, for the agent
    // The output's last lines, as a terminal would show them.
    QString tail;

    QDateTime startedAt;
    qint64 ms = 0;
    // What `only` asked for: empty for a whole run.
    QStringList names;
    // The commit it ran on: the app sets it, from Git.
    QString head;

    // Whether it passed: ran, read, nothing failed, no watched line, a
    // zero exit.
    bool passedWhole() const;
    QList<Test> failures() const;
    QList<Test> skips() const;

    QJsonObject toJson() const;
    static Result fromJson(const QJsonObject &json);
};

// Reads `output` (and, for JUnit, the files under `folder`) into a result:
// the tests, counts, summary and watched lines. Leaves the run's own
// fields (exit code, times) as they are in `into`.
void read(Result &into, const QString &output, const Setup &setup, const QString &folder);

// The readers on their own, for the tests.
Result readCargo(const QString &output);
Result readText(const QString &output);
Result readJUnit(const QString &folder, const QDateTime &since);

// `text` as a terminal would leave it: no colour codes, and of a line
// written over in place (`3 done\r4 done`), only the last writing.
QString asShown(const QString &text);

// One line of output as it comes, for the progress while a run goes: a
// test that passed, one that failed, or neither (a skip, a summary, any
// other line). Cheap; the real reading is at the end.
enum class LineMark { None, Passed, Failed };
LineMark lineMark(const QString &line);

// The same over a run's lines in turn, knowing which lines are inside a
// failed suite's (deeper in than its FAIL line, as run_all.py prints a
// failed suite's last lines): those aren't tests of their own.
class LineMarks
{
public:
    LineMark next(const QString &line);

private:
    qsizetype under = -1;
};

// What changed between the last known results and this run's.
struct Comparison {
    QList<Test> newlyFailing;
    QList<Test> stillFailing;
    // Ran and passed this time, after failing.
    QStringList fixed;
    // Failed last time, and isn't failing now, but wasn't seen to pass (the
    // runner lists no passes, or the test is gone or renamed).
    QStringList noLongerFailing;
    // Names the last run didn't have (only said when it listed its tests).
    QStringList newTests;
};

Comparison compare(const Result &last, const Result &now);

// The last known state after `now`: a whole run replaces it; a run of
// named tests changes only those tests.
Result merged(const Result &last, const Result &now);

// The agent's answer: how it went, the failures first with file and line,
// what changed since `last` (when given), the skips by name, the files the
// app says changed since the last run, and where the full output is.
QString report(const Result &now, const Result *last, const QStringList &changedFiles, const QString &logPath,
               const QDateTime &currentTime = QDateTime::currentDateTime());

// ---- "Did I break it?" (docs/run-tests.md, slice 3) ----------------------

// What a failing test was found to be, after running it again here and then
// on a commit. The words say only what was seen.
enum class Verdict {
    // Failed twice here, passed on the commit.
    Broken,
    // Failed on the commit too (`thereToo` has how).
    FailedThere,
    // Passed the second time here; the commit wasn't asked. Never a pass.
    NowAndThen,
    // The commit's run lists its passes and hasn't this test: it's newer.
    NotThere,
    // The commit's copy couldn't be prepared, built or run, or skipped it.
    CouldNotRun,
    // A runner that lists no passes didn't name it failing on the commit:
    // it passed there or isn't there. Probably the changes; less sure.
    DidNotFailThere,
};

struct Judged {
    Test test;
    Verdict verdict = Verdict::Broken;
    // What it rests on, in a few words, for the agent; may be empty.
    QString why;
    // The test as it failed on the commit, for FailedThere.
    std::optional<Test> thereToo;
};

// The run on the commit's copy.
struct Base {
    QString commit;
    // False when the copy couldn't be made at all (`whyNot` says why).
    bool ran = false;
    QString whyNot;
    Result result;
};

// The verdict for each of `failing` (known to fail here), from `again`, the
// same tests run a second time here, and `base`, the run on the commit
// (which may be a whole run, holding more tests). For an exit-code-only
// setup the whole command is the one test, and `failing` isn't needed.
QList<Judged> judge(const QList<Test> &failing, const Result &again, const Base &base, const Setup &setup);

// The agent's answer for those verdicts, grouped, with the files changed
// since the commit.
QString judgedReport(const QList<Judged> &judged, const Base &base, const QStringList &changedFiles);

// The names to give the setup's runner (for `only`) to run these tests
// again: a cargo test's path, pytest's node id, a Go pattern (`^TestX$`),
// or the name as read for the other runners. A case that can't be named
// (a pytest parameter with spaces, a Go subtest) gives its nearest outer
// test; one with none is in `cannot`. `whole` when only a whole run will
// do: an exit-code-only setup, or one with no arguments for named tests.
struct Names {
    QStringList names;
    QList<Test> cannot;
    bool whole = false;
};
Names namesFor(const Setup &setup, const QList<Test> &tests);

// The one test an exit-code-only setup has: the whole command.
Test wholeCommand(const Setup &setup);

// One run: the build when the setup has one, then the tests, with the time
// limit and a stop. No shell; the process gets a session of its own, so a
// stop or the time limit ends the runner's children too.
class Run : public QObject
{
    Q_OBJECT
public:
    Run(const Setup &setup, const QString &folder, QObject *parent = nullptr);
    ~Run() override;

    // Where the whole output is written as it comes (optional).
    void setLogFile(const QString &path);
    // Starts the run, of all the tests or the named ones; false (with
    // `why`) when the names can't be run or it's running already. With
    // `prepare`, the setup's prepare command runs first (when it has one);
    // without, it never does, so it can't touch the user's own folder.
    bool start(const QStringList &names = {}, QString *why = nullptr, bool prepare = false);
    void stop();
    bool running() const;

Q_SIGNALS:
    // While the tests run, after a line that ends a test: how many have
    // ended so far and how many of those failed. Not for every runner
    // (JUnit's results come at the end), and not throttled: at most one
    // per line.
    void progress(int done, int failed);
    // The output is read in a thread of its own, so this comes a little
    // after the runner ends, in the Run's own thread.
    void finished(const TestRun::Result &result);

private:
    void startBuildOrTests();
    void startStep(const QString &program, const QStringList &arguments);
    void stepEnded(int exitCode, bool crashed);
    void finish();
    void endGroup(int signal);
    void countLines(const QByteArray &got);

    Setup setup;
    QString folder;
    QString logPath;
    QFile *log = nullptr;
    QProcess *process = nullptr;
    QTimer *limit = nullptr;
    QTimer *hardStop = nullptr;
    QStringList testArguments;
    enum class Step { Prepare, Build, Tests };
    Step step = Step::Tests;
    QByteArray output; // the tests' output, its last 8 MiB
    Result result;
    qint64 groupId = 0;
    QByteArray partLine; // the last line, not ended yet, for the progress
    LineMarks marks;
    int done = 0;
    int failed = 0;
    QThread *reading = nullptr;
};

}
