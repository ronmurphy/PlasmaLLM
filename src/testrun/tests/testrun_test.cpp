// A setup's checks, the comparison with the last run, and the report.

#include "check.h"
#include "testrun.h"

#include <QJsonDocument>

using namespace Qt::StringLiterals;
using TestRun::Result;
using TestRun::Test;

namespace
{

Test t(const QString &name, Test::Status status, const QString &file = {}, int line = 0, const QString &message = {})
{
    return Test{name, {}, status, file, line, message};
}

constexpr Test::Status Pass = Test::Status::Passed;
constexpr Test::Status Fail = Test::Status::Failed;
constexpr Test::Status Skip = Test::Status::Skipped;

Result result(const QList<Test> &tests, bool passesListed = true)
{
    Result r;
    r.tests = tests;
    r.passesListed = passesListed;
    r.readable = true;
    for (const Test &x : tests) {
        r.passed += x.status == Pass;
        r.failed += x.status == Fail;
        r.skipped += x.status == Skip;
    }
    r.exitCode = r.failed > 0 ? 1 : 0;
    r.startedAt = QDateTime(QDate(2026, 12, 24), QTime(12, 0));
    r.ms = 225000;
    return r;
}

}

TEST(names_for_a_run_are_checked_and_put_in_place)
{
    TestRun::Setup s;
    s.program = u"python3"_s;
    s.arguments = QStringList{u"tests/run_all.py"_s};
    s.onlyArguments = QStringList{u"tests/run_all.py"_s, u"{names}"_s};
    QString why;
    CHECK_EQ(*TestRun::argumentsFor(s, {}, &why), s.arguments);
    CHECK_EQ(*TestRun::argumentsFor(s, {u"blast"_s, u"lsp_tools"_s}, &why), (QStringList{u"tests/run_all.py"_s, u"blast"_s, u"lsp_tools"_s}));
    s.onlyArguments = QStringList{u"test"_s, u"--tests={names}"_s, u"-q"_s};
    CHECK_EQ(*TestRun::argumentsFor(s, {u"app.CartTest"_s, u"app.Io*"_s}, &why),
             (QStringList{u"test"_s, u"--tests=app.CartTest"_s, u"--tests=app.Io*"_s, u"-q"_s}));
    // A flag, or anything a shell or a runner would read as more.
    for (const QString &bad : {u"--ignored"_s, u"a b"_s, u"a;rm"_s, u"$(x)"_s, QString()}) {
        CHECK(!TestRun::argumentsFor(s, {bad}, &why));
    }
    CHECK(why.contains(u"can't be a test's name"_s));
    s.onlyArguments.clear();
    CHECK(!TestRun::argumentsFor(s, {u"a"_s}, &why));
    CHECK(why.contains(u"no way to run named tests"_s));
}

TEST(a_setup_that_cannot_work_is_told)
{
    TestRun::Setup s;
    CHECK(TestRun::problem(s).contains(u"no program"_s));
    s.program = u"cargo"_s;
    CHECK(TestRun::problem(s).isEmpty());
    s.onlyArguments = QStringList{u"test"_s};
    CHECK(TestRun::problem(s).contains(u"{names}"_s));
    s.onlyArguments.clear();
    s.watch = QStringList{u"(unclosed"_s};
    CHECK(TestRun::problem(s).contains(u"isn't a regular expression"_s));
    s.watch.clear();
    s.timeoutSeconds = 4000;
    CHECK(!TestRun::problem(s).isEmpty());
    s.timeoutSeconds = 600;
    s.junitFolder = u"../elsewhere"_s;
    CHECK(TestRun::problem(s).contains(u"inside the project"_s));
}

TEST(a_shell_given_a_command_line_is_refused)
{
    auto refused = [](const QString &program, const QStringList &arguments) {
        TestRun::Setup s;
        s.program = program;
        s.arguments = arguments;
        return TestRun::problem(s).contains(u"shell"_s);
    };
    CHECK(refused(u"sh"_s, {u"-c"_s, u"make test"_s}));
    CHECK(refused(u"/usr/bin/bash"_s, {u"-lc"_s, u"x"_s}));
    CHECK(refused(u"env"_s, {u"A=1"_s, u"zsh"_s, u"-ec"_s, u"x"_s}));
    CHECK(refused(u"python3"_s, {u"-c"_s, u"import os"_s}));
    CHECK(refused(u"cmd.exe"_s, {u"/C"_s, u"x"_s}));
    CHECK(refused(u"pwsh"_s, {u"-Command"_s, u"x"_s}));
    // A script in the project, and arguments that belong to it or a module.
    CHECK(!refused(u"sh"_s, {u"tests/run.sh"_s, u"-c"_s}));
    CHECK(!refused(u"python3"_s, {u"-m"_s, u"pytest"_s, u"-c"_s, u"pytest.ini"_s}));
    CHECK(!refused(u"bash"_s, {u"-e"_s, u"tests/run.sh"_s}));
    CHECK(!refused(u"env"_s, {u"A=1"_s, u"cargo"_s, u"test"_s}));
    CHECK(!refused(u"cargo"_s, {u"test"_s, u"-c"_s}));
    // The build and the named tests' arguments too.
    TestRun::Setup s;
    s.program = u"cargo"_s;
    s.buildProgram = u"sh"_s;
    s.buildArguments = {u"-c"_s, u"x"_s};
    CHECK(TestRun::problem(s).contains(u"shell"_s));
    s.buildProgram.clear();
    s.buildArguments.clear();
    s.program = u"bash"_s;
    s.onlyArguments = {u"-c"_s, u"x {names}"_s};
    CHECK(TestRun::problem(s).contains(u"shell"_s));
}

TEST(a_setup_and_a_result_are_kept_and_read_back)
{
    TestRun::Setup s;
    s.program = u"./gradlew"_s;
    s.arguments = QStringList{u"test"_s};
    s.onlyArguments = QStringList{u"test"_s, u"--tests={names}"_s};
    s.buildProgram = u"./gradlew"_s;
    s.buildArguments = QStringList{u"assemble"_s};
    s.results = TestRun::Reader::JUnit;
    s.junitFolder = u"app/build/test-results"_s;
    s.watch = QStringList{u"^PROBLEM"_s};
    s.timeoutSeconds = 900;
    const QByteArray kept = QJsonDocument(s.toJson()).toJson();
    CHECK(TestRun::Setup::fromJson(QJsonDocument::fromJson(kept).object()) == s);

    Result r = result({t(u"a"_s, Fail, u"src/a.cpp"_s, 3, u"why"_s), t(u"b"_s, Skip, {}, 0, u"slow"_s)});
    r.names = QStringList{u"a"_s, u"b"_s};
    r.head = u"98c711b0"_s;
    r.notes = QStringList{u"PROBLEM: x"_s};
    const Result back = Result::fromJson(QJsonDocument::fromJson(QJsonDocument(r.toJson()).toJson()).object());
    CHECK_EQ(back.tests, r.tests);
    CHECK_EQ(back.startedAt, r.startedAt);
    CHECK_EQ(back.names, r.names);
    CHECK_EQ(back.notes, r.notes);
    CHECK_EQ(back.ms, r.ms);
}

TEST(what_changed_since_the_last_run)
{
    const Result last = result({t(u"looks"_s, Pass), t(u"tabs"_s, Fail), t(u"steer"_s, Fail), t(u"gone"_s, Fail)});
    const Result now = result({t(u"looks"_s, Fail), t(u"tabs"_s, Fail), t(u"steer"_s, Pass), t(u"fresh"_s, Fail)});
    const TestRun::Comparison c = TestRun::compare(last, now);
    CHECK_EQ(c.newlyFailing, (QList<Test>{t(u"looks"_s, Fail), t(u"fresh"_s, Fail)}));
    CHECK_EQ(c.stillFailing, QList<Test>{t(u"tabs"_s, Fail)});
    CHECK_EQ(c.fixed, QStringList{u"steer"_s});
    // Gone from a whole run without being seen to pass.
    CHECK_EQ(c.noLongerFailing, QStringList{u"gone"_s});
    CHECK_EQ(c.newTests, QStringList{u"fresh"_s});

    // A run of named tests says nothing about the others.
    Result named = result({t(u"tabs"_s, Pass)});
    named.names = QStringList{u"tabs"_s};
    const TestRun::Comparison n = TestRun::compare(last, named);
    CHECK_EQ(n.fixed, QStringList{u"tabs"_s});
    CHECK(n.noLongerFailing.isEmpty());
    // And the last known state changes only for those.
    const Result m = TestRun::merged(last, named);
    CHECK_EQ(m.tests.size(), 4);
    CHECK_EQ(m.failed, 2);
    CHECK_EQ(m.passed, 2);

    // A runner that lists no passes: a failure gone is "no longer failing",
    // never "fixed"; and a name it didn't list isn't called new.
    const Result quiet = result({t(u"looks"_s, Fail)}, false);
    const TestRun::Comparison q = TestRun::compare(quiet, result({}, false));
    CHECK(q.fixed.isEmpty());
    CHECK_EQ(q.noLongerFailing, QStringList{u"looks"_s});
    CHECK(TestRun::compare(quiet, result({t(u"x"_s, Fail)}, false)).newTests.isEmpty());

    // A build that failed says nothing about the tests.
    Result broken;
    broken.buildFailed = true;
    CHECK(TestRun::compare(last, broken).noLongerFailing.isEmpty());
}

TEST(the_report_puts_failures_first_and_names_the_skips)
{
    Result last = result({t(u"looks"_s, Pass), t(u"tabs"_s, Fail), t(u"steer"_s, Fail)});
    last.startedAt = QDateTime(QDate(2026, 12, 24), QTime(11, 48));
    last.head = u"98c711b0aa"_s;
    Result now = result({t(u"looks"_s, Fail, u"tests/looks_test.py"_s, 61, u"expected 1 reminder, got 0\nsecond line\nthird\nfourth"_s),
                         t(u"tabs"_s, Fail, u"tests/tabs_test.py"_s, 140, u"timed out"_s), t(u"steer"_s, Pass),
                         t(u"pdf"_s, Skip, {}, 0, u"needs the sample files"_s)});
    for (int i = 0; i < 45; ++i) {
        now.tests.append(t(u"p%1"_s.arg(i), Pass));
        ++now.passed;
    }
    const QString text = TestRun::report(now, &last, {u"src/agentlooks.cpp"_s}, u"~/.cache/plasmallm/tests/x.log"_s,
                                         QDateTime(QDate(2026, 12, 24), QTime(12, 0)));
    CHECK_EQ(text, uR"(2 of 49 failed, 1 skipped, in 225 s. Last run: 12 min ago, at 98c711b.
Newly failing:
  looks > tests/looks_test.py:61 > expected 1 reminder, got 0
      second line
      third
Already failing last time:
  tabs > tests/tabs_test.py:140 > timed out
Fixed since then: steer
Skipped: pdf (needs the sample files)
Changed since the last run: src/agentlooks.cpp
Full output: ~/.cache/plasmallm/tests/x.log)"_s);

    // All passed, said only when nothing was skipped and something ran.
    Result green = result({t(u"a"_s, Pass), t(u"b"_s, Pass)});
    green.ms = 2400;
    CHECK_EQ(TestRun::report(green, nullptr, {}, {}), u"All 2 passed in 2.4 s."_s);
    Result skipped = result({t(u"a"_s, Pass), t(u"b"_s, Skip)});
    CHECK(TestRun::report(skipped, nullptr, {}, {}).startsWith(u"None of 2 failed, 1 skipped"_s));
    Result one = result({t(u"a"_s, Pass)});
    one.ms = 30;
    CHECK_EQ(TestRun::report(one, nullptr, {}, {}), u"1 passed in under 0.1 s."_s);

    // Cut short: what had ended until then, and no word on the exit code.
    Result stopped = result({t(u"a"_s, Pass)});
    stopped.stopped = true;
    stopped.exitCode = 15;
    stopped.ms = 800;
    CHECK_EQ(TestRun::report(stopped, nullptr, {}, {}), u"Stopped after 0.8 s, before the end: until then 1 passed, none failed."_s);
    Result late = result({t(u"a"_s, Pass), t(u"b"_s, Fail), t(u"c"_s, Skip)});
    late.timedOut = true;
    late.exitCode = 143;
    late.ms = 600000;
    CHECK(TestRun::report(late, nullptr, {}, {}).startsWith(u"Out of time after 600 s: until then 1 passed, 1 failed, 1 skipped.\n"_s));
    CHECK(!TestRun::report(late, nullptr, {}, {}).contains(u"exit"_s));
    Result early = result({});
    early.stopped = true;
    early.tail = u"compiling"_s;
    early.ms = 0;
    CHECK_EQ(TestRun::report(early, nullptr, {}, {}),
             u"Stopped after under 0.1 s, before the end: no test had ended by then that could be read. The last lines of the output:\ncompiling"_s);
    Result empty = result({});
    CHECK(TestRun::report(empty, nullptr, {}, {}).startsWith(u"No tests ran"_s));

    // Nothing read: the exit code and the last lines, never a pass.
    Result unread;
    unread.exitCode = 2;
    unread.tail = u"building\nerror: linker failed"_s;
    CHECK_EQ(TestRun::report(unread, nullptr, {}, {}),
             u"The results couldn't be read (exit 2, under 0.1 s). The last lines of the output:\nbuilding\nerror: linker failed"_s);
    // A zero exit with a failure read is still a failure, and a watched line too.
    Result watched = result({t(u"a"_s, Pass)});
    watched.notes = QStringList{u"SCRIPT ERROR: x"_s};
    CHECK(!watched.passedWhole());
    CHECK(TestRun::report(watched, nullptr, {}, {}).contains(u"Lines the setup watches for, so it failed:\n  SCRIPT ERROR: x"_s));
    Result built;
    built.buildFailed = true;
    built.exitCode = 1;
    built.tail = u"error: x"_s;
    CHECK(TestRun::report(built, nullptr, {}, {}).startsWith(u"The build failed (exit 1), so no tests ran."_s));
}
