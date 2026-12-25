// "Did I break it?": the verdicts, their report, and the names that run the
// failing tests again.

#include "check.h"
#include "testrun.h"

using namespace Qt::StringLiterals;
using TestRun::Base;
using TestRun::Judged;
using TestRun::Result;
using TestRun::Test;
using TestRun::Verdict;

namespace
{

Test test(const QString &name, Test::Status status, const QString &file = {}, int line = 0, const QString &message = {})
{
    return Test{name, QString(), status, file, line, message};
}

Test failing(const QString &name, const QString &file = {}, int line = 0, const QString &message = {})
{
    return test(name, Test::Status::Failed, file, line, message);
}

// A run that got to its tests and was read.
Result ran(const QList<Test> &tests, bool passesListed = true)
{
    Result r;
    r.tests = tests;
    r.passesListed = passesListed;
    r.readable = true;
    for (const Test &t : tests) {
        r.passed += t.status == Test::Status::Passed;
        r.failed += t.status == Test::Status::Failed;
        r.skipped += t.status == Test::Status::Skipped;
    }
    r.exitCode = r.failed > 0 ? 1 : 0;
    return r;
}

Base at(const Result &result)
{
    return Base{u"abc1234def5678"_s, true, QString(), result};
}

// The verdicts by name, so that a failed check prints them.
QStringList verdicts(const QList<Judged> &judged)
{
    QStringList out;
    for (const Judged &j : judged) {
        switch (j.verdict) {
        case Verdict::Broken:
            out.append(u"Broken"_s);
            break;
        case Verdict::FailedThere:
            out.append(u"FailedThere"_s);
            break;
        case Verdict::NowAndThen:
            out.append(u"NowAndThen"_s);
            break;
        case Verdict::NotThere:
            out.append(u"NotThere"_s);
            break;
        case Verdict::CouldNotRun:
            out.append(u"CouldNotRun"_s);
            break;
        case Verdict::DidNotFailThere:
            out.append(u"DidNotFailThere"_s);
            break;
        }
    }
    return out;
}

TestRun::Setup pytest()
{
    TestRun::Setup s;
    s.program = u"uv"_s;
    s.arguments = QStringList{u"run"_s, u"pytest"_s, u"-q"_s};
    s.onlyArguments = QStringList{u"run"_s, u"pytest"_s, u"-q"_s, u"{names}"_s};
    return s;
}

}

TEST(a_test_that_passes_on_the_commit_was_broken_since)
{
    const Test t = failing(u"tests/a.py::test_add"_s, u"tests/a.py"_s, 5, u"assert 3 == 4"_s);
    const QList<Judged> j = TestRun::judge({t}, ran({t}), at(ran({test(t.name, Test::Status::Passed)})), pytest());
    CHECK_EQ(verdicts(j), QStringList{u"Broken"_s});
    CHECK_EQ(j.first().test, t);
    CHECK(!j.first().thereToo);
}

TEST(a_test_that_passes_the_second_time_fails_now_and_then)
{
    const Test t = failing(u"tests/a.py::test_net"_s);
    // The commit isn't asked: even a failure there doesn't change it.
    const QList<Judged> j = TestRun::judge({t}, ran({test(t.name, Test::Status::Passed)}), at(ran({t})), pytest());
    CHECK_EQ(verdicts(j), QStringList{u"NowAndThen"_s});

    // A runner that names no passes: not failing in a run with passes.
    Result quiet = ran({}, false);
    quiet.passed = 3;
    CHECK_EQ(verdicts(TestRun::judge({t}, quiet, at(ran({t})), pytest())), QStringList{u"NowAndThen"_s});
    // But a run that read nothing at all says nothing.
    Result nothing = quiet;
    nothing.passed = 0;
    CHECK_EQ(verdicts(TestRun::judge({t}, nothing, at(ran({t})), pytest())), QStringList{u"FailedThere"_s});
}

TEST(a_runner_that_lists_no_passes_says_only_that_it_did_not_fail_there)
{
    const Test t = failing(u"tests/a.py::test_add"_s);
    Result there = ran({failing(u"tests/b.py::test_other"_s)}, false);
    there.passed = 40;
    const QList<Judged> j = TestRun::judge({t}, ran({t}, false), at(there), pytest());
    CHECK_EQ(verdicts(j), QStringList{u"DidNotFailThere"_s});
    const QString text = TestRun::judgedReport(j, at(there), {});
    CHECK(text.contains(u"Didn't fail at abc1234"_s));
    CHECK(text.contains(u"less sure"_s));

    // One that lists them, without the test: it's newer than the commit.
    const QList<Judged> listed = TestRun::judge({t}, ran({t}), at(ran({test(u"tests/b.py::test_other"_s, Test::Status::Passed)})), pytest());
    CHECK_EQ(verdicts(listed), QStringList{u"NotThere"_s});
}

TEST(failing_there_too_another_way_gives_both)
{
    const Test here = failing(u"tests/a.py::test_add"_s, u"tests/a.py"_s, 9, u"assert 5 == 4"_s);
    const Test there = failing(u"tests/a.py::test_add"_s, u"tests/a.py"_s, 5, u"assert 3 == 4"_s);
    const Base base = at(ran({there}));
    const QList<Judged> j = TestRun::judge({here}, ran({here}), base, pytest());
    CHECK_EQ(verdicts(j), QStringList{u"FailedThere"_s});
    CHECK(j.first().thereToo);
    CHECK_EQ(*j.first().thereToo, there);
    CHECK_EQ(j.first().why, u"differently"_s);
    CHECK_EQ(TestRun::judgedReport(j, base, {u"src/math.py"_s}),
             u"Checked the failing test against abc1234 (run again here, then there): 1 failed there too.\n"
             "Failed at abc1234 too:\n"
             "  tests/a.py::test_add > tests/a.py:9 > assert 5 == 4\n"
             "      there: tests/a.py:5 > assert 3 == 4\n"
             "Changed since abc1234: src/math.py"_s);

    // The same way: one line.
    const QList<Judged> same = TestRun::judge({there}, ran({there}), base, pytest());
    CHECK_EQ(same.first().why, u"the same way"_s);
    CHECK(!TestRun::judgedReport(same, base, {}).contains(u"there:"_s));
}

TEST(the_second_failure_is_the_one_shown)
{
    const Test first = failing(u"t"_s, u"a.c"_s, 1, u"one"_s);
    const Test second = failing(u"t"_s, u"a.c"_s, 2, u"two"_s);
    const QList<Judged> j = TestRun::judge({first}, ran({second}), at(ran({test(u"t"_s, Test::Status::Passed)})), pytest());
    CHECK_EQ(j.first().test, second);
}

TEST(a_copy_that_could_not_run_says_why)
{
    const Test t = failing(u"t"_s);
    Base none{u"abc1234"_s, false, u"the commit's copy couldn't be checked out"_s, Result()};
    QList<Judged> j = TestRun::judge({t}, ran({t}), none, pytest());
    CHECK_EQ(verdicts(j), QStringList{u"CouldNotRun"_s});
    CHECK_EQ(j.first().why, none.whyNot);

    Result built;
    built.buildFailed = true;
    built.exitCode = 2;
    built.tail = u"error: no member named 'x'"_s;
    j = TestRun::judge({t}, ran({t}), at(built), pytest());
    CHECK_EQ(j.first().why, u"the build failed (exit 2)"_s);
    const QString text = TestRun::judgedReport(j, at(built), {});
    CHECK(text.contains(u"Couldn't run at abc1234:\n  t (the build failed (exit 2))"_s));
    CHECK(text.contains(u"The last lines there:\nerror: no member named 'x'"_s));

    Result prepared;
    prepared.prepareFailed = true;
    prepared.exitCode = 1;
    CHECK_EQ(TestRun::judge({t}, ran({t}), at(prepared), pytest()).first().why, u"the prepare command failed (exit 1)"_s);

    // Skipped there: it didn't run there either.
    const QList<Judged> skipped =
        TestRun::judge({t}, ran({t}), at(ran({test(u"t"_s, Test::Status::Skipped, {}, 0, u"needs the samples"_s)})), pytest());
    CHECK_EQ(verdicts(skipped), QStringList{u"CouldNotRun"_s});
    CHECK_EQ(skipped.first().why, u"it was skipped there: needs the samples"_s);

    // Out of time there, but the test had ended by then: it counts.
    Result late = ran({test(u"t"_s, Test::Status::Passed)});
    late.timedOut = true;
    CHECK_EQ(verdicts(TestRun::judge({t}, ran({t}), at(late), pytest())), QStringList{u"Broken"_s});
    CHECK_EQ(verdicts(TestRun::judge({failing(u"u"_s)}, ran({failing(u"u"_s)}), at(late), pytest())), QStringList{u"CouldNotRun"_s});
}

TEST(a_second_run_that_did_not_get_there_is_said)
{
    const Test t = failing(u"t"_s);
    Result stopped;
    stopped.stopped = true;
    const QList<Judged> j = TestRun::judge({t}, stopped, at(ran({test(u"t"_s, Test::Status::Passed)})), pytest());
    CHECK_EQ(verdicts(j), QStringList{u"Broken"_s});
    CHECK_EQ(j.first().why, u"it passed there; the second run here didn't get to it: it was stopped before this test ended"_s);
    CHECK(TestRun::judgedReport(j, at(Result()), {}).contains(u"  t (the second run here didn't get to it"_s));
}

TEST(a_test_that_cannot_be_named_is_not_taken_for_a_new_one)
{
    TestRun::Setup s = pytest();
    s.program = u"build/tests"_s;
    s.arguments.clear();
    s.onlyArguments = QStringList{u"{names}"_s};
    const Test spaced = failing(u"adds 1 + 2"_s);
    Result again = ran({failing(u"other"_s)});
    again.names = QStringList{u"other"_s};
    Result there = ran({test(u"other"_s, Test::Status::Passed)});
    there.names = QStringList{u"other"_s};
    const QList<Judged> j = TestRun::judge({spaced}, again, at(there), s);
    CHECK_EQ(verdicts(j), QStringList{u"CouldNotRun"_s});
    CHECK_EQ(j.first().why, u"its runner can't be given its name, and only named tests ran there; so it didn't run again here either"_s);
    // A whole run there does have it.
    there.names.clear();
    there.tests.append(test(u"adds 1 + 2"_s, Test::Status::Passed));
    CHECK_EQ(verdicts(TestRun::judge({spaced}, again, at(there), s)), QStringList{u"Broken"_s});
}

TEST(an_exit_code_setup_is_one_test_the_whole_command)
{
    TestRun::Setup s;
    s.program = u"make"_s;
    s.arguments = QStringList{u"check"_s};
    s.results = TestRun::Reader::ExitCode;
    CHECK_EQ(TestRun::wholeCommand(s).name, u"make check"_s);
    Result failed;
    failed.exitCode = 2;
    Result passed;
    QList<Judged> j = TestRun::judge({}, failed, at(passed), s);
    CHECK_EQ(verdicts(j), QStringList{u"Broken"_s});
    CHECK_EQ(j.first().test.name, u"make check"_s);
    CHECK_EQ(verdicts(TestRun::judge({}, failed, at(failed), s)), QStringList{u"FailedThere"_s});
    CHECK_EQ(verdicts(TestRun::judge({}, passed, at(failed), s)), QStringList{u"NowAndThen"_s});
    Result built;
    built.buildFailed = true;
    CHECK_EQ(verdicts(TestRun::judge({}, failed, at(built), s)), QStringList{u"CouldNotRun"_s});
    CHECK(TestRun::namesFor(s, {}).whole);
}

TEST(the_whole_set_there_may_hold_more_tests)
{
    QList<Test> there;
    for (int i = 0; i < 25; ++i) {
        there.append(test(u"t%1"_s.arg(i), Test::Status::Passed));
    }
    there[3].status = Test::Status::Failed;
    const QList<Test> failing{TestRun::Test{u"t2"_s, {}, Test::Status::Failed, {}, 0, {}}, TestRun::Test{u"t3"_s, {}, Test::Status::Failed, {}, 0, {}}};
    const QList<Judged> j = TestRun::judge(failing, ran(failing), at(ran(there)), pytest());
    CHECK_EQ(verdicts(j), (QStringList{u"Broken"_s, u"FailedThere"_s}));
    CHECK(TestRun::judgedReport(j, at(ran(there)), {})
              .startsWith(u"Checked 2 failing tests against abc1234 (run again here, then there): 1 broken by the changes since, 1 failed there too."_s));
}

TEST(names_for_each_runner)
{
    // pytest: the node id; a parameter that can't be passed gives its function.
    TestRun::Names n = TestRun::namesFor(pytest(), {failing(u"tests/a.py::TestIo::test_read"_s), failing(u"tests/a.py::test_x[1-2]"_s),
                                                    failing(u"tests/a.py::test_y[a b]"_s), failing(u"tests/a.py::test_y[c d]"_s)});
    CHECK_EQ(n.names, (QStringList{u"tests/a.py::TestIo::test_read"_s, u"tests/a.py::test_x[1-2]"_s, u"tests/a.py::test_y"_s}));
    CHECK(n.cannot.isEmpty());
    CHECK(!n.whole);
    // What it gives goes through to the runner.
    QString why;
    CHECK(TestRun::argumentsFor(pytest(), n.names, &why));

    // cargo: the path; a doc test can't be named.
    TestRun::Setup cargo;
    cargo.program = u"cargo"_s;
    cargo.arguments = QStringList{u"test"_s};
    cargo.onlyArguments = QStringList{u"test"_s, u"--"_s, u"{names}"_s};
    const Test doc{u"src/lib.rs - add (line 3)"_s, u"Doc-tests demo"_s, Test::Status::Failed, {}, 0, {}};
    n = TestRun::namesFor(cargo, {Test{u"tests::eq_fails"_s, u"unittests src/lib.rs"_s, Test::Status::Failed, {}, 0, {}}, doc});
    CHECK_EQ(n.names, QStringList{u"tests::eq_fails"_s});
    CHECK_EQ(n.cannot, QList<Test>{doc});

    // Go: one pattern, a subtest by its top test.
    TestRun::Setup go;
    go.program = u"go"_s;
    go.arguments = QStringList{u"test"_s, u"./..."_s};
    go.onlyArguments = QStringList{u"test"_s, u"./..."_s, u"-run"_s, u"{names}"_s};
    n = TestRun::namesFor(go, {failing(u"TestAdd"_s), failing(u"TestParse/empty input"_s), failing(u"TestParse/one"_s)});
    CHECK_EQ(n.names, QStringList{u"^TestAdd$|^TestParse$"_s});
    CHECK_EQ(TestRun::argumentsFor(go, n.names, &why).value_or(QStringList()),
             (QStringList{u"test"_s, u"./..."_s, u"-run"_s, u"^TestAdd$|^TestParse$"_s}));

    // Others: the name as read, when it can be passed.
    TestRun::Setup own;
    own.program = u"build/tests"_s;
    own.onlyArguments = QStringList{u"{names}"_s};
    const Test jest = failing(u"adds 1 + 2 to equal 3"_s);
    n = TestRun::namesFor(own, {failing(u"cpp_defaults_count"_s), jest});
    CHECK_EQ(n.names, QStringList{u"cpp_defaults_count"_s});
    CHECK_EQ(n.cannot, QList<Test>{jest});

    // No arguments for named tests: only a whole run will do.
    own.onlyArguments.clear();
    CHECK(TestRun::namesFor(own, {failing(u"a"_s)}).whole);
}

TEST(a_setup_keeps_its_prepare_command_and_checks_it)
{
    TestRun::Setup s = pytest();
    s.prepareProgram = u"uv"_s;
    s.prepareArguments = QStringList{u"sync"_s};
    s.prepareWhen = QStringList{u"uv.lock"_s, u"pyproject.toml"_s};
    CHECK(TestRun::Setup::fromJson(s.toJson()) == s);
    TestRun::Setup other = s;
    other.prepareWhen.removeLast();
    CHECK(other != s);
    CHECK(TestRun::problem(s).isEmpty());

    TestRun::Setup shell = s;
    shell.prepareProgram = u"bash"_s;
    shell.prepareArguments = QStringList{u"-lc"_s, u"npm ci"_s};
    CHECK(TestRun::problem(shell).contains(u"shell"_s));
    TestRun::Setup outside = s;
    outside.prepareWhen = QStringList{u"../other/uv.lock"_s};
    CHECK(!TestRun::problem(outside).isEmpty());
    TestRun::Setup noProgram = s;
    noProgram.prepareProgram.clear();
    CHECK(!TestRun::problem(noProgram).isEmpty());
}

TEST(a_failed_prepare_is_reported_on_its_own)
{
    Result r;
    r.prepareFailed = true;
    r.exitCode = 1;
    r.tail = u"npm ERR! missing lockfile"_s;
    CHECK(!r.passedWhole());
    CHECK_EQ(TestRun::report(r, nullptr, {}, {}),
             u"The prepare command failed (exit 1), so nothing was built and no tests ran. Its last lines:\nnpm ERR! missing lockfile"_s);
    CHECK(Result::fromJson(r.toJson()).prepareFailed);
}
