// Runs of real programs: the build, then the tests; the time limit and a
// stop end the runner's children too.

#include "check.h"
#include "testrun.h"

#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <csignal>

using namespace Qt::StringLiterals;
using TestRun::Result;

namespace
{

// Waits for the run's end (at most `ms`).
Result waitFor(TestRun::Run &run, int ms = 20000)
{
    Result got;
    QEventLoop loop;
    QObject::connect(&run, &TestRun::Run::finished, &loop, [&](const Result &r) {
        got = r;
        loop.quit();
    });
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
    return got;
}

// A script in the run's folder (`sh -c` is refused, as any shell given a
// command line is), run by sh.
QString script(const QTemporaryDir &dir, const QString &name, const QString &text)
{
    QFile file(dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write(text.toUtf8() + '\n');
    return file.fileName();
}

TestRun::Setup sh(const QTemporaryDir &dir, const QString &text)
{
    const QString path = script(dir, u"tests.sh"_s, text);
    TestRun::Setup s;
    s.program = u"sh"_s;
    s.arguments = QStringList{path};
    s.onlyArguments = QStringList{path, u"{names}"_s};
    return s;
}

}

TEST(a_run_reads_its_tests_and_keeps_its_log)
{
    QTemporaryDir dir;
    TestRun::Run run(sh(dir, u"echo 'ok   a'; echo '  failed at src/b.cpp:4: x == 1' >&2; echo 'FAIL b'; exit 1"_s), dir.path());
    run.setLogFile(dir.filePath(u"log"_s));
    CHECK(run.start());
    CHECK(run.running());
    const Result r = waitFor(run);
    CHECK(!run.running());
    CHECK_EQ(r.exitCode, 1);
    CHECK_EQ((QList<int>{r.passed, r.failed}), (QList<int>{1, 1}));
    CHECK_EQ(r.failures().first().file, u"src/b.cpp"_s);
    CHECK(r.startedAt.isValid());
    QFile log(dir.filePath(u"log"_s));
    CHECK(log.open(QIODevice::ReadOnly));
    CHECK(log.readAll().contains("FAIL b"));
}

TEST(named_tests_reach_the_runner_as_arguments)
{
    QTemporaryDir dir;
    // `$@` is the names: each comes back as a passing test.
    TestRun::Run run(sh(dir, u"for n in \"$@\"; do echo \"ok   $n\"; done"_s), dir.path());
    CHECK(run.start({u"one"_s, u"two"_s}));
    const Result r = waitFor(run);
    CHECK_EQ(r.passed, 2);
    CHECK_EQ(r.names, (QStringList{u"one"_s, u"two"_s}));
    QString why;
    CHECK(!run.start({u"--flag"_s}, &why));
    CHECK(!why.isEmpty());
}

TEST(a_failed_build_runs_no_tests)
{
    QTemporaryDir dir;
    TestRun::Setup s = sh(dir, u"echo 'ok   a'"_s);
    s.buildProgram = u"sh"_s;
    s.buildArguments = QStringList{script(dir, u"build.sh"_s, u"echo 'error: it broke'; exit 3"_s)};
    TestRun::Run run(s, dir.path());
    CHECK(run.start());
    const Result r = waitFor(run);
    CHECK(r.buildFailed);
    CHECK_EQ(r.exitCode, 3);
    CHECK(r.tail.contains(u"error: it broke"_s));
    CHECK(r.tests.isEmpty());

    s.buildArguments = QStringList{script(dir, u"build.sh"_s, u"echo built"_s)};
    TestRun::Run good(s, dir.path());
    CHECK(good.start());
    const Result g = waitFor(good);
    CHECK(!g.buildFailed);
    CHECK_EQ(g.passed, 1);
}

TEST(the_progress_counts_tests_as_they_end)
{
    QTemporaryDir dir;
    TestRun::Setup s = sh(dir, u"printf 'ok   a\\nFAIL b\\n'; printf 'test c ... o'; sleep 0.2; printf 'k\\n'; "
                               u"echo '3 of 4 suites passed'; echo 'ok   d'; exit 1"_s);
    s.buildProgram = u"sh"_s;
    // The build's own marks aren't tests.
    s.buildArguments = QStringList{script(dir, u"build.sh"_s, u"echo 'ok   built'"_s)};
    TestRun::Run run(s, dir.path());
    QList<std::pair<int, int>> seen;
    QObject::connect(&run, &TestRun::Run::progress, [&](int done, int failed) {
        seen.append({done, failed});
    });
    CHECK(run.start());
    const Result r = waitFor(run);
    // c's line came in two pieces; the summary line isn't a test.
    const QList<std::pair<int, int>> expected{{1, 0}, {2, 1}, {3, 1}, {4, 1}};
    CHECK_EQ(seen, expected);
    CHECK_EQ(r.exitCode, 1);
    CHECK(!run.running());
}

TEST(a_program_that_is_not_there)
{
    QTemporaryDir dir;
    TestRun::Setup s;
    s.program = u"/nonexistent/runner"_s;
    TestRun::Run run(s, dir.path());
    CHECK(run.start());
    const Result r = waitFor(run);
    CHECK(r.couldNotStart);
    CHECK(TestRun::report(r, nullptr, {}, {}).startsWith(u"The tests couldn't start"_s));
}

TEST(the_time_limit_and_a_stop_end_the_runners_children)
{
    QTemporaryDir dir;
    const QString pidFile = dir.filePath(u"child"_s);
    // The runner starts a child that would outlive it, and waits.
    TestRun::Setup s = sh(dir, u"sleep 300 & echo $! > '%1'; echo 'ok   early'; wait"_s.arg(pidFile));
    s.timeoutSeconds = 1;
    TestRun::Run run(s, dir.path());
    CHECK(run.start());
    const Result r = waitFor(run, 10000);
    CHECK(r.timedOut);
    // What it printed before is still read.
    CHECK_EQ(r.passed, 1);
    CHECK(!r.passedWhole());
    QFile f(pidFile);
    CHECK(f.open(QIODevice::ReadOnly));
    const int child = f.readAll().trimmed().toInt();
    CHECK(child > 0);
    // The child is gone too (kill 0 only asks whether it's there).
    QTimer::singleShot(200, [] {});
    QEventLoop settle;
    QTimer::singleShot(300, &settle, &QEventLoop::quit);
    settle.exec();
    CHECK(::kill(child, 0) != 0);

    TestRun::Setup longer = sh(dir, u"sleep 300"_s);
    TestRun::Run stopped(longer, dir.path());
    CHECK(stopped.start());
    QTimer::singleShot(300, &stopped, &TestRun::Run::stop);
    const Result st = waitFor(stopped, 10000);
    CHECK(st.stopped);
    CHECK(!st.crashed);
    CHECK(TestRun::report(st, nullptr, {}, {}).startsWith(u"Stopped after"_s));
}

TEST(the_prepare_command_runs_only_when_asked)
{
    QTemporaryDir dir;
    TestRun::Setup s = sh(dir, u"test -f prepared && echo 'ok   prepared' || echo 'FAIL prepared'"_s);
    s.prepareProgram = u"sh"_s;
    s.prepareArguments = QStringList{script(dir, u"prepare.sh"_s, u"touch prepared"_s)};
    s.buildProgram = u"sh"_s;
    s.buildArguments = QStringList{script(dir, u"build.sh"_s, u"test -f prepared"_s)};
    {
        // Without it: never run, so the build finds nothing prepared.
        TestRun::Run run(s, dir.path());
        CHECK(run.start());
        const Result r = waitFor(run);
        CHECK(r.buildFailed);
        CHECK(!r.prepareFailed);
        CHECK(!QFile::exists(dir.filePath(u"prepared"_s)));
    }
    TestRun::Run run(s, dir.path());
    CHECK(run.start({}, nullptr, true));
    const Result r = waitFor(run);
    CHECK(!r.buildFailed);
    CHECK(r.passedWhole());
    CHECK_EQ(r.passed, 1);
}

TEST(a_failed_prepare_stops_the_run)
{
    QTemporaryDir dir;
    TestRun::Setup s = sh(dir, u"echo 'ok   a'"_s);
    s.prepareProgram = u"sh"_s;
    s.prepareArguments = QStringList{script(dir, u"prepare.sh"_s, u"echo 'npm ERR! no lockfile'; exit 3"_s)};
    TestRun::Run run(s, dir.path());
    CHECK(run.start({}, nullptr, true));
    const Result r = waitFor(run);
    CHECK(r.prepareFailed);
    CHECK(!r.buildFailed);
    CHECK_EQ(r.exitCode, 3);
    CHECK(r.tail.contains(u"npm ERR! no lockfile"_s));
    CHECK_EQ(r.passed, 0);
}
