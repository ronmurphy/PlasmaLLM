// The readers, with samples of what runners print (most from Kognit's
// tests of the same readers, crates/kognit-app/src/testrun.rs and shell.rs).

#include "check.h"
#include "testrun.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

using namespace Qt::StringLiterals;
using TestRun::Test;

namespace
{

QStringList names(const QList<Test> &tests)
{
    QStringList out;
    for (const Test &t : tests) {
        out.append(t.key());
    }
    return out;
}

Test failed(const QString &name, const QString &file, int line, const QString &message, const QString &suite = {})
{
    return Test{name, suite, Test::Status::Failed, file, line, message};
}

const QString CargoOutput = uR"(   Compiling demo v0.1.0 (/tmp/demo)
    Finished `test` profile [unoptimized + debuginfo] target(s) in 0.21s
     Running unittests src/lib.rs (target/debug/deps/demo-ad4d69ea7a7074c3)

running 6 tests
test tests::eq_fails ... FAILED
test tests::custom_msg ... FAILED
test tests::no_panic - should panic ... FAILED
test tests::skipped ... ignored, slow
test tests::prints_then_panics ... FAILED
test tests::passes ... ok

failures:

---- tests::eq_fails stdout ----

thread 'tests::eq_fails' (104219) panicked at src/lib.rs:12:29:
assertion `left == right` failed
  left: 4
 right: 5

---- tests::custom_msg stdout ----

thread 'tests::custom_msg' (104218) panicked at src/lib.rs:13:31:
math is broken: 2
note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace

---- tests::no_panic stdout ----
note: test did not panic as expected at src/lib.rs:16:32
---- tests::prints_then_panics stdout ----
some captured output

thread 'tests::prints_then_panics' (104222) panicked at src/lib.rs:14:73:
boom


failures:
    tests::custom_msg
    tests::eq_fails
    tests::no_panic
    tests::prints_then_panics

test result: FAILED. 1 passed; 4 failed; 1 ignored; 0 measured; 0 filtered out; finished in 0.00s

error: test failed, to rerun pass `--lib`
     Running tests/integ.rs (target/debug/deps/integ-7d3308c60006065d)

running 2 tests
test integ_fail ... FAILED
test integ_ok ... ok

failures:

---- integ_fail stdout ----

thread 'integ_fail' (104224) panicked at tests/integ.rs:2:27:
assertion `left != right` failed: should differ
  left: 1
 right: 1
note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace


failures:
    integ_fail

test result: FAILED. 1 passed; 1 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s

error: test failed, to rerun pass `--test integ`
   Doc-tests demo

running 1 test
test src/lib.rs - add (line 3) ... FAILED

failures:

---- src/lib.rs - add (line 3) stdout ----
Test executable failed (exit status: 101).

stderr:

thread 'main' (104253) panicked at /tmp/rustdoctestxCvKFy/doctest_bundle_2024.rs:6:1:
assertion `left == right` failed
  left: 2
 right: 3
note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace



failures:
    src/lib.rs - add (line 3)

test result: FAILED. 0 passed; 1 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s
)"_s;

}

TEST(cargo_counts_add_up_over_its_test_binaries)
{
    const TestRun::Result r = TestRun::readCargo(CargoOutput);
    CHECK(r.readable);
    CHECK(r.passesListed);
    CHECK_EQ((QList<int>{r.passed, r.failed, r.skipped}), (QList<int>{2, 6, 1}));
    const QList<Test> f = r.failures();
    CHECK_EQ(names(f), (QStringList{
                           u"unittests src/lib.rs > tests::eq_fails"_s,
                           u"unittests src/lib.rs > tests::custom_msg"_s,
                           u"unittests src/lib.rs > tests::no_panic"_s,
                           u"unittests src/lib.rs > tests::prints_then_panics"_s,
                           u"tests/integ.rs > integ_fail"_s,
                           u"Doc-tests demo > src/lib.rs - add (line 3)"_s,
                       }));
    CHECK_EQ(f.at(0), failed(u"tests::eq_fails"_s, u"src/lib.rs"_s, 12, u"assertion `left == right` failed\n  left: 4\n right: 5"_s, u"unittests src/lib.rs"_s));
    CHECK_EQ(f.at(1).message, u"math is broken: 2"_s);
    // should_panic without a panic: the note is the reason, with no place.
    CHECK_EQ(f.at(2).file, QString());
    CHECK_EQ(f.at(2).message, u"note: test did not panic as expected at src/lib.rs:16:32"_s);
    CHECK_EQ(f.at(3).message, u"boom"_s);
    CHECK_EQ(f.at(4).file, u"tests/integ.rs"_s);
    CHECK_EQ(f.at(4).line, 2);
    // The passes and the skip are named too.
    CHECK_EQ(names(r.skips()), QStringList{u"unittests src/lib.rs > tests::skipped"_s});
    CHECK_EQ(r.skips().first().message, u"slow"_s);
}

TEST(cargo_old_style_panics_a_filter_that_matches_nothing_and_a_crash)
{
    const TestRun::Result old = TestRun::readCargo(uR"(running 2 tests
test a ... FAILED
test b ... FAILED

failures:

---- a stdout ----
thread 'a' panicked at 'called `Option::unwrap()` on a `None` value', src/lib.rs:3:5

---- b stdout ----
thread 'b' panicked at 'assertion failed: `(left == right)`
  left: `1`,
 right: `2`', src/lib.rs:8:5
note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace


failures:
    a
    b

test result: FAILED. 0 passed; 2 failed; 0 ignored; 0 measured; 0 filtered out
)"_s);
    CHECK_EQ(old.failed, 2);
    CHECK_EQ(old.failures().at(0), failed(u"a"_s, u"src/lib.rs"_s, 3, u"called `Option::unwrap()` on a `None` value"_s));
    CHECK_EQ(old.failures().at(1).message, u"assertion failed: `(left == right)`\n  left: `1`,\n right: `2`"_s);

    const TestRun::Result none = TestRun::readCargo(uR"(     Running unittests src/lib.rs (target/debug/deps/demo-ad4d69ea7a7074c3)

running 0 tests

test result: ok. 0 passed; 0 failed; 0 ignored; 0 measured; 6 filtered out; finished in 0.00s
)"_s);
    // Read, and nothing ran: never "all passed".
    CHECK(none.readable);
    CHECK(!none.passedWhole());

    const TestRun::Result build = TestRun::readCargo(u"   Compiling demo v0.1.0\nerror[E0308]: mismatched types\n --> src/lib.rs:2:5\n"_s);
    CHECK(!build.readable);

    // A binary that died before its summary: its own lines are counted.
    const TestRun::Result crash = TestRun::readCargo(uR"(     Running unittests src/lib.rs (target/debug/deps/a-1)
test x ... ok
test result: ok. 1 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out; finished in 0.00s
     Running unittests src/main.rs (target/debug/deps/b-2)
test y ... ok
test z ... FAILED
error: test failed, to rerun pass `--bin b`
)"_s);
    CHECK_EQ((QList<int>{crash.passed, crash.failed}), (QList<int>{2, 1}));
    CHECK_EQ(names(crash.failures()), QStringList{u"unittests src/main.rs > z"_s});
}

TEST(pytest_gives_the_failing_tests_and_their_lines)
{
    const TestRun::Result r = TestRun::readText(uR"(F.E                                                                      [100%]
=================================== FAILURES ===================================
___________________________________ test_add ___________________________________

    def test_add():
>       assert add(1, 2) == 4
E       assert 3 == 4

tests/test_math.py:5: AssertionError
______________________________ TestIo.test_read ________________________________

    def test_read(self):
>       open('nope')
E       FileNotFoundError: [Errno 2] No such file or directory: 'nope'

tests/test_io.py:9: FileNotFoundError
=========================== short test summary info ============================
SKIPPED [1] tests/test_pdf.py:12: needs the sample files
FAILED tests/test_math.py::test_add - assert 3 == 4
FAILED tests/test_io.py::TestIo::test_read - FileNotFoundError: [Errno 2] No such file
==================== 2 failed, 1 passed, 1 skipped in 0.03s ====================
)"_s);
    CHECK_EQ(r.failures(), (QList<Test>{
                               failed(u"tests/test_math.py::test_add"_s, u"tests/test_math.py"_s, 5, u"assert 3 == 4"_s),
                               failed(u"tests/test_io.py::TestIo::test_read"_s, u"tests/test_io.py"_s, 9, u"FileNotFoundError: [Errno 2] No such file"_s),
                           }));
    CHECK_EQ(r.summary, QStringList{u"2 failed, 1 passed, 1 skipped in 0.03s"_s});
    // Passes aren't named, so the counts come from the summary.
    CHECK(!r.passesListed);
    CHECK_EQ((QList<int>{r.passed, r.failed, r.skipped}), (QList<int>{1, 2, 1}));
    CHECK_EQ(r.skips().first().message, u"needs the sample files"_s);

    // pytest -v names every test.
    const TestRun::Result v = TestRun::readText(u"tests/test_a.py::test_one PASSED  [ 50%]\ntests/test_a.py::test_two SKIPPED [100%]\n"_s);
    CHECK(v.passesListed);
    CHECK_EQ((QList<int>{v.passed, v.skipped}), (QList<int>{1, 1}));
}

TEST(jest_vitest_and_nodes_runner_tell_a_failure_once)
{
    const TestRun::Result jest = TestRun::readText(uR"(FAIL src/sum.test.js
  ✓ subtracts (1 ms)
  ✕ adds 1 + 2 to equal 3 (3 ms)

  ● adds 1 + 2 to equal 3

    expect(received).toBe(expected) // Object.is equality

    Expected: 4
    Received: 3

      at Object.toBe (node_modules/expect/build/index.js:1:1)
      at Object.<anonymous> (src/sum.test.js:5:21)

Tests:       1 failed, 1 passed, 2 total
)"_s);
    CHECK_EQ(names(jest.failures()), QStringList{u"adds 1 + 2 to equal 3"_s});
    CHECK_EQ(jest.failures().first().file, u"src/sum.test.js"_s);
    CHECK_EQ(jest.failures().first().line, 5);
    CHECK(jest.failures().first().message.startsWith(u"expect(received).toBe(expected)"_s));
    CHECK_EQ(jest.summary, QStringList{u"Tests:       1 failed, 1 passed, 2 total"_s});

    const TestRun::Result vitest = TestRun::readText(u" \x1b[31mFAIL\x1b[39m  src/sum.test.ts > math > adds\n"
                                                     u"AssertionError: expected 3 to be 4 // Object.is equality\n"
                                                     u" ❯ src/sum.test.ts:5:18\n\n"
                                                     u" Test Files  1 failed (1)\n      Tests  1 failed | 1 passed (2)\n"_s);
    CHECK_EQ(vitest.failures(), QList<Test>{failed(u"src/sum.test.ts > math > adds"_s, u"src/sum.test.ts"_s, 5,
                                                   u"AssertionError: expected 3 to be 4 // Object.is equality"_s)});

    const TestRun::Result node = TestRun::readText(uR"(✔ adds (0.448841ms)
✖ adds wrongly (0.59267ms)
ℹ tests 2
ℹ pass 1
ℹ fail 1
ℹ skipped 0

✖ failing tests:

test at sum.test.js:8:1
✖ adds wrongly (0.59267ms)
  AssertionError [ERR_ASSERTION]: Expected values to be strictly equal:

  3 !== 4

      at TestContext.<anonymous> (file:///work/sum.test.js:9:10)
      at Test.runInAsyncScope (node:async_hooks:226:14)
)"_s);
    CHECK_EQ(names(node.failures()), QStringList{u"adds wrongly"_s});
    CHECK_EQ(node.failures().first().file, u"/work/sum.test.js"_s);
    CHECK_EQ(node.failures().first().line, 9);
    CHECK_EQ(names(node.tests), (QStringList{u"adds"_s, u"adds wrongly"_s}));
    CHECK_EQ(node.summary, (QStringList{u"tests 2"_s, u"pass 1"_s, u"fail 1"_s, u"skipped 0"_s}));
}

TEST(go_tap_and_a_home_made_runner)
{
    const TestRun::Result go = TestRun::readText(u"--- FAIL: TestAdd (0.00s)\n    math_test.go:8: got 3, want 4\n--- PASS: TestSub (0.00s)\n"
                                                 u"FAIL\nFAIL\texample.com/m\t0.002s\nok  \texample.com/other\t0.001s\n"_s);
    CHECK_EQ(go.failures(), QList<Test>{failed(u"TestAdd"_s, u"math_test.go"_s, 8, u"got 3, want 4"_s)});
    // The package's `ok` line isn't a test.
    CHECK_EQ(names(go.tests), (QStringList{u"TestAdd"_s, u"TestSub"_s}));

    const TestRun::Result tap = TestRun::readText(u"ok 1 - loads\nnot ok 2 - saves the file\nok 3 - prints # SKIP no printer\n# tests 3\n"_s);
    CHECK_EQ(names(tap.failures()), QStringList{u"saves the file"_s});
    CHECK_EQ(names(tap.skips()), QStringList{u"prints"_s});
    CHECK_EQ(tap.skips().first().message, u"no printer"_s);
    CHECK_EQ(tap.passed, 1);

    const TestRun::Result own = TestRun::readText(u"  ok    the door opens\n  FAIL  a moved item stays near   expected 2, got 5\n\n  41 passed, 1 failed\n"_s);
    CHECK_EQ(own.failures(), QList<Test>{failed(u"a moved item stays near"_s, QString(), 0, u"expected 2, got 5"_s)});
    CHECK_EQ(own.summary, QStringList{u"41 passed, 1 failed"_s});
}

TEST(the_lines_under_a_fail_are_its_reason)
{
    // A home-made runner's columns (time, exit code), then the reason on
    // the line and under it.
    const TestRun::Result r = TestRun::readText(u"  ok    the door opens   1s\n"
                                                u"  FAIL  a moved item stays near  4s  exit 1  the item moved\n"
                                                u"        expected 4, got 3\n"
                                                u"        at tests/items.gd:12\n"
                                                u"  ok    the map loads   2s\n"_s);
    CHECK_EQ(names(r.tests), (QStringList{u"the door opens"_s, u"a moved item stays near"_s, u"the map loads"_s}));
    const Test f = r.failures().first();
    CHECK_EQ(f.message, u"the item moved\nexpected 4, got 3\nat tests/items.gd:12"_s);
    CHECK_EQ(f.file, u"tests/items.gd"_s);
    CHECK_EQ(f.line, 12);
    // Only columns: the lines under it are the whole reason.
    const TestRun::Result bare = TestRun::readText(u"FAIL  saves  0.3s  exit 2\n    no space left\n"_s);
    CHECK_EQ(bare.failures().first().message, u"no space left"_s);
}

TEST(our_cpp_checks_put_the_place_before_the_fail)
{
    // src/codemap/tests/main.cpp's output, stderr and stdout together.
    const TestRun::Result r = TestRun::readText(u"ok   cargo_counts\n"
                                                u"  failed at /work/src/blast/tests/blast_test.cpp:351: checked(before, after).findings.isEmpty()\n"
                                                u"FAIL cpp_defaults_count\n"
                                                u"ok   imports_of_gone_files\n"
                                                u"1 of 3 tests failed.\n"_s);
    CHECK_EQ(r.failures(), QList<Test>{failed(u"cpp_defaults_count"_s, u"/work/src/blast/tests/blast_test.cpp"_s, 351,
                                              u"checked(before, after).findings.isEmpty()"_s)});
    CHECK(r.passesListed);
    CHECK_EQ((QList<int>{r.passed, r.failed}), (QList<int>{2, 1}));
    // Named from the project's folder once read for a run there.
    TestRun::Result into;
    TestRun::read(into, u"  failed at /work/src/a_test.cpp:9: x\nFAIL a\n"_s, TestRun::Setup{}, u"/work"_s);
    CHECK_EQ(into.failures().first().file, u"src/a_test.cpp"_s);
}

TEST(a_runner_of_suites_like_run_all)
{
    // tests/run_all.py: a line per suite, a failed one's last lines after it.
    const TestRun::Result r = TestRun::readText(u"49 suites, 4 at a time; their output in /tmp/x\n"
                                                u"  ok      codemap      106 checks      3 s\n"
                                                u"  FAILED  blast        (exit 1)       5 s\n"
                                                u"ok   since_a_commit\n"
                                                u"1 of 49 tests failed.\n"
                                                u"  ok      lsp          128 checks      9 s\n"
                                                u"1 of 49 failed (blast) in 0.4 min; the output is in /tmp/x\n"_s);
    QStringList failing = names(r.failures());
    CHECK_EQ(failing, QStringList{u"blast"_s});
    CHECK(names(r.tests).contains(u"codemap"_s));
    CHECK(names(r.tests).contains(u"lsp"_s));

    // As it really prints a failed suite's tail: deeper in, with marks of
    // its own, which are part of the suite and say why it failed.
    const QString real = u"  ok      worktrees    14 checks       4 s\n"
                         u"  FAILED  testrun      (exit 1)       2 s\n"
                         u"          ok   a_setup_that_cannot_work_is_told\n"
                         u"            failed at /p/src/testrun/tests/testrun_test.cpp:232: report(early)  ==  x\n"
                         u"          FAIL the_report_names_the_skips\n"
                         u"\n"
                         u"          ok   a_run_keeps_its_log\n"
                         u"          1 of 22 tests failed.\n"
                         u"  ok      history      19 checks      30 s\n"
                         u"All but 1 of 3 suites passed\n"_s;
    TestRun::Result nested;
    TestRun::Setup setup;
    setup.program = u"python3"_s;
    TestRun::read(nested, real, setup, u"/p"_s);
    CHECK_EQ(names(nested.tests), (QStringList{u"worktrees"_s, u"testrun"_s, u"history"_s}));
    CHECK_EQ(nested.failed, 1);
    const TestRun::Test why = nested.failures().first();
    CHECK_EQ(why.file, u"src/testrun/tests/testrun_test.cpp"_s);
    CHECK_EQ(why.line, 232);
    // Runs of spaces become one.
    CHECK_EQ(why.message, u"the_report_names_the_skips: report(early) == x"_s);
    CHECK(!nested.summary.contains(u"1 of 22 tests failed."_s));

    // The progress counts the suites only, too.
    TestRun::LineMarks marks;
    int done = 0, failed = 0;
    for (const QString &line : real.split(u'\n')) {
        const TestRun::LineMark m = marks.next(line);
        done += m != TestRun::LineMark::None;
        failed += m == TestRun::LineMark::Failed;
    }
    CHECK_EQ(done, 3);
    CHECK_EQ(failed, 1);
}

TEST(a_runner_that_gathers_shards_with_lines_its_setup_watches)
{
    // A Godot project's suite, run in parts: each failure behind the part
    // it came from, a progress line written over in place.
    const QString output = u"212 tests in 7 shards (share)\r\n"
                           u"  40 done, 0 FAIL so far\r  212 done, 2 FAIL so far\rshard 3: FAIL    and then the door opens   expected true\n"
                           u"extras: FAIL  the clock starts   got 3, want 4\n"
                           u"PROBLEM: shard 5 died\n"
                           u"files untouched: NO\n"
                           u"  198 passed, 1 failed, 0 SCRIPT ERROR\n"_s;
    TestRun::Setup setup;
    setup.watch = QStringList{u"^PROBLEM: "_s, u"untouched: NO"_s, u"(unclosed"_s};
    setup.show = QStringList{u"^files untouched"_s};
    TestRun::Result r;
    TestRun::read(r, output, setup, u"/work"_s);
    CHECK_EQ(r.failures(), (QList<Test>{
                               failed(u"and then the door opens (shard 3)"_s, QString(), 0, u"expected true"_s),
                               failed(u"the clock starts (extras)"_s, QString(), 0, u"got 3, want 4"_s),
                           }));
    CHECK_EQ(r.notes, (QStringList{u"PROBLEM: shard 5 died"_s, u"files untouched: NO"_s}));
    CHECK_EQ(r.shown, QStringList{u"files untouched: NO"_s});
    CHECK(!r.tail.contains(u"40 done"_s));
    CHECK(!r.passedWhole());
}

TEST(a_line_that_ends_a_test_as_it_comes)
{
    using TestRun::LineMark;
    using TestRun::lineMark;
    CHECK(lineMark(u"test a::b ... ok"_s) == LineMark::Passed);
    CHECK(lineMark(u"test a::b ... FAILED"_s) == LineMark::Failed);
    CHECK(lineMark(u"test a::b ... ignored"_s) == LineMark::None);
    CHECK(lineMark(u"test result: FAILED. 1 passed; 1 failed; 0 ignored"_s) == LineMark::None);
    CHECK(lineMark(u"tests/a_test.py::t PASSED   [ 50%]"_s) == LineMark::Passed);
    CHECK(lineMark(u"tests/a_test.py::t FAILED   [100%]"_s) == LineMark::Failed);
    CHECK(lineMark(u"FAILED tests/a_test.py::t - assert 1 == 2"_s) == LineMark::None);
    CHECK(lineMark(u"    --- FAIL: TestX/sub (0.00s)"_s) == LineMark::Failed);
    CHECK(lineMark(u"ok 3 - adds"_s) == LineMark::Passed);
    CHECK(lineMark(u"not ok 4 - takes"_s) == LineMark::Failed);
    CHECK(lineMark(u"ok 5 - later # SKIP not yet"_s) == LineMark::None);
    CHECK(lineMark(u"ok   names_are_kept"_s) == LineMark::Passed);
    CHECK(lineMark(u"FAIL names_are_kept"_s) == LineMark::Failed);
    CHECK(lineMark(u"  FAILED  blast (exit 1)   2.1 s"_s) == LineMark::Failed);
    CHECK(lineMark(u"\x1b[32m✓\x1b[0m adds two"_s) == LineMark::Passed);
    CHECK(lineMark(u"FAIL src/a.test.js"_s) == LineMark::None);
    CHECK(lineMark(u"Tests: 1 failed, 3 passed, 4 total"_s) == LineMark::None);
    CHECK(lineMark(u"compiling the tests"_s) == LineMark::None);
}

TEST(junit_files_written_during_the_run_only)
{
    QTemporaryDir dir;
    QDir(dir.path()).mkpath(u"build/test-results/test"_s);
    auto write = [&](const QString &rel, const QString &text) {
        QFile f(QDir(dir.path()).filePath(rel));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write(text.toUtf8());
    };
    write(u"build/test-results/test/TEST-app.CartTest.xml"_s, uR"(<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="app.CartTest" tests="3" skipped="1" failures="1" errors="0">
  <testcase name="addsAnItem" classname="app.CartTest" time="0.01"/>
  <testcase name="totals" classname="app.CartTest" time="0.02">
    <failure message="expected:&lt;4&gt; but was:&lt;3&gt;" type="java.lang.AssertionError">java.lang.AssertionError: expected:&lt;4&gt; but was:&lt;3&gt;
	at app.CartTest.totals(CartTest.kt:42)</failure>
  </testcase>
  <testcase name="prints" classname="app.CartTest"><skipped message="no printer"/></testcase>
</testsuite>
)"_s);
    const TestRun::Result r = TestRun::readJUnit(dir.path(), QDateTime::currentDateTime().addSecs(-60));
    CHECK(r.readable);
    CHECK_EQ((QList<int>{r.passed, r.failed, r.skipped}), (QList<int>{1, 1, 1}));
    CHECK_EQ(r.failures(), QList<Test>{failed(u"app.CartTest.totals"_s, u"CartTest.kt"_s, 42, u"expected:<4> but was:<3>"_s)});
    CHECK_EQ(r.skips().first().message, u"no printer"_s);
    // An earlier run's file isn't read as this one's.
    CHECK(!TestRun::readJUnit(dir.path(), QDateTime::currentDateTime().addSecs(60)).readable);

    TestRun::Setup setup;
    setup.junitFolder = u"build/test-results"_s;
    TestRun::Result auto_;
    auto_.startedAt = QDateTime::currentDateTime().addSecs(-60);
    TestRun::read(auto_, u"> Task :test FAILED\n"_s, setup, dir.path());
    CHECK_EQ(auto_.failed, 1);
}
