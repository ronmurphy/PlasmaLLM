// "Did I break it?" (docs/run-tests.md, slice 3): the failing tests run a
// second time here, then on a commit's copy, and a verdict for each from
// what was seen; the agent's answer; and the names that run them again.

#include "testrun.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

namespace TestRun
{

namespace
{

constexpr qsizetype MostListed = 30;
constexpr qsizetype MostFiles = 30;

// The runners namesFor knows the names of.
enum class Runner { Cargo, Pytest, Go, Other };

QString baseName(const QString &program)
{
    QString name = program.section(u'/', -1).section(u'\\', -1).toLower();
    if (name.endsWith(u".exe"_s)) {
        name.chop(4);
    }
    return name;
}

Runner runnerOf(const Setup &setup)
{
    const QString program = baseName(setup.program);
    if (program == u"cargo"_s || setup.results == Reader::Cargo) {
        return Runner::Cargo;
    }
    if (program == u"go"_s) {
        return Runner::Go;
    }
    // `pytest`, `python -m pytest`, `uv run pytest`, `py.test`.
    QStringList words{program};
    words += setup.arguments;
    for (const QString &w : std::as_const(words)) {
        const QString b = baseName(w);
        if (b == u"pytest"_s || b == u"py.test"_s) {
            return Runner::Pytest;
        }
    }
    return Runner::Other;
}

// What argumentsFor lets through.
bool passable(const QString &name)
{
    static const QRegularExpression allowed(u"^[A-Za-z0-9_.:/*^$|\\[\\]-]+$"_s);
    return !name.isEmpty() && !name.startsWith(u'-') && allowed.match(name).hasMatch();
}

// The test's name for its runner, its nearest outer one, or empty.
QString nameFor(Runner runner, const Test &t)
{
    switch (runner) {
    case Runner::Pytest: {
        // `tests/a.py::test_x[some case]`: the parameter, else the function.
        if (passable(t.name)) {
            return t.name;
        }
        const qsizetype bracket = t.name.indexOf(u'[');
        if (bracket > 0 && passable(t.name.left(bracket))) {
            return t.name.left(bracket);
        }
        return {};
    }
    case Runner::Go: {
        // A subtest's name is rewritten by Go (spaces become `_`), and `/`
        // splits the pattern by level: the top test is the sure name.
        const QString top = t.name.section(u'/', 0, 0);
        static const QRegularExpression goName(u"^[A-Za-z_][A-Za-z0-9_]*$"_s);
        return goName.match(top).hasMatch() ? top : QString();
    }
    case Runner::Cargo:
    case Runner::Other:
        break;
    }
    // cargo's `tests::eq_fails` is its filter as it is; a doc test's
    // `src/lib.rs - add (line 3)` can't be one.
    return passable(t.name) ? t.name : QString();
}

// Whether the run got to its tests at all.
bool ranTests(const Result &r)
{
    return !r.couldNotStart && !r.prepareFailed && !r.buildFailed && !r.timedOut && !r.stopped;
}

// Why a run didn't get to its tests, in a few words.
QString whyNotRan(const Result &r)
{
    if (r.couldNotStart) {
        return u"it couldn't start: "_s + r.error;
    }
    if (r.prepareFailed) {
        return u"the prepare command failed (exit %1)"_s.arg(r.exitCode);
    }
    if (r.buildFailed) {
        return u"the build failed (exit %1)"_s.arg(r.exitCode);
    }
    if (r.timedOut) {
        return u"it ran out of time before this test ended"_s;
    }
    if (r.stopped) {
        return u"it was stopped before this test ended"_s;
    }
    return u"its results couldn't be read"_s;
}

// An exit-code-only run's one test: whether it failed, or nothing known.
std::optional<bool> wholeFailed(const Result &r)
{
    if (!ranTests(r)) {
        return std::nullopt;
    }
    return r.exitCode != 0 || r.crashed || !r.notes.isEmpty();
}

QString place(const Test &t)
{
    if (t.file.isEmpty()) {
        return {};
    }
    return t.file + (t.line > 0 ? u':' + QString::number(t.line) : QString());
}

QString firstLine(const QString &message)
{
    for (const QString &l : message.split(u'\n')) {
        if (!l.trimmed().isEmpty()) {
            return l.trimmed();
        }
    }
    return {};
}

// `file:line > message`, either may be missing.
QString how(const Test &t)
{
    QStringList parts;
    if (!place(t).isEmpty()) {
        parts.append(place(t));
    }
    if (!firstLine(t.message).isEmpty()) {
        parts.append(firstLine(t.message));
    }
    return parts.join(u" > "_s);
}

QString shortCommit(const QString &commit)
{
    static const QRegularExpression hash(u"^[0-9a-f]{8,}$"_s);
    return hash.match(commit).hasMatch() ? commit.left(7) : commit;
}

Judged judgedOne(const Test &t, const Result &again, const Base &base, bool exitCodeOnly, bool unnamed)
{
    Judged j{t, Verdict::Broken, {}, std::nullopt};

    // Here, a second time.
    QString notAgain;
    if (exitCodeOnly) {
        const std::optional<bool> failed = wholeFailed(again);
        if (failed && !*failed) {
            j.verdict = Verdict::NowAndThen;
            j.why = u"it exited with 0 the second time"_s;
            return j;
        }
        if (!failed) {
            notAgain = u"the second run here didn't end: "_s + whyNotRan(again);
        }
    } else {
        const auto seen = std::find_if(again.tests.cbegin(), again.tests.cend(), [&](const Test &a) {
            return a.key() == t.key();
        });
        if (seen != again.tests.cend() && seen->status == Test::Status::Passed) {
            j.verdict = Verdict::NowAndThen;
            j.why = u"it passed the second time"_s;
            return j;
        }
        // A runner that names no passes: not failing in a run that read
        // and passed some is the nearest there is to a pass.
        if (seen == again.tests.cend() && ranTests(again) && again.readable && !again.passesListed && again.passed > 0) {
            j.verdict = Verdict::NowAndThen;
            j.why = u"it didn't fail the second time (this runner doesn't name its passes)"_s;
            return j;
        }
        if (seen == again.tests.cend() || seen->status != Test::Status::Failed) {
            notAgain = !ranTests(again)                  ? u"the second run here didn't get to it: "_s + whyNotRan(again)
                : (seen == again.tests.cend() && unnamed && !again.names.isEmpty()) ? u"so it didn't run again here either"_s
                                        : (seen == again.tests.cend() ? u"the second run here didn't name it"_s
                                                                      : u"it was skipped the second time here"_s);
        } else {
            // The second failure is the one to show: the newest.
            j.test = *seen;
        }
    }
    // The reason, then "; " and what the second run here lacked, if it did.
    auto withAgain = [&](const QString &why) {
        return notAgain.isEmpty() ? why : why + u"; "_s + notAgain;
    };

    // On the commit.
    const Result &there = base.result;
    if (!base.ran) {
        j.verdict = Verdict::CouldNotRun;
        j.why = withAgain(base.whyNot.isEmpty() ? u"the commit's copy couldn't be made"_s : base.whyNot);
        return j;
    }
    if (exitCodeOnly) {
        const std::optional<bool> failed = wholeFailed(there);
        if (!failed) {
            j.verdict = Verdict::CouldNotRun;
            j.why = withAgain(whyNotRan(there));
        } else if (*failed) {
            j.verdict = Verdict::FailedThere;
            j.why = withAgain(u"it exited with %1 there"_s.arg(there.exitCode));
            Test thereTest = t;
            thereTest.message = there.tail.section(u'\n', -1).trimmed();
            j.thereToo = thereTest;
        } else {
            j.verdict = Verdict::Broken;
            j.why = withAgain(u"it exited with 0 there"_s);
        }
        return j;
    }
    const auto found = std::find_if(there.tests.cbegin(), there.tests.cend(), [&](const Test &b) {
        return b.key() == t.key();
    });
    if (found != there.tests.cend()) {
        switch (found->status) {
        case Test::Status::Passed:
            j.verdict = Verdict::Broken;
            j.why = withAgain(u"it passed there"_s);
            return j;
        case Test::Status::Failed:
            j.verdict = Verdict::FailedThere;
            j.thereToo = *found;
            j.why = withAgain(how(*found) == how(j.test) ? u"the same way"_s : u"differently"_s);
            return j;
        case Test::Status::Skipped:
            j.verdict = Verdict::CouldNotRun;
            j.why = withAgain(found->message.isEmpty() ? u"it was skipped there"_s : u"it was skipped there: "_s + firstLine(found->message));
            return j;
        }
    }
    if (!ranTests(there) || !there.readable) {
        j.verdict = Verdict::CouldNotRun;
        j.why = withAgain(whyNotRan(there));
        return j;
    }
    // Only named tests ran there, and this one can't be named.
    if (unnamed && !there.names.isEmpty()) {
        j.verdict = Verdict::CouldNotRun;
        j.why = withAgain(u"its runner can't be given its name, and only named tests ran there"_s);
        return j;
    }
    if (there.passesListed) {
        j.verdict = Verdict::NotThere;
        j.why = withAgain(u"the run there names its tests, and not this one"_s);
    } else {
        j.verdict = Verdict::DidNotFailThere;
        j.why = withAgain(u"the runner names only failures, so it passed there or isn't there"_s);
    }
    return j;
}

} // namespace

Test wholeCommand(const Setup &setup)
{
    Test t;
    t.name = (QStringList{setup.program} + setup.arguments).join(u' ');
    t.status = Test::Status::Failed;
    return t;
}

QList<Judged> judge(const QList<Test> &failing, const Result &again, const Base &base, const Setup &setup)
{
    QList<Judged> out;
    if (setup.results == Reader::ExitCode) {
        out.append(judgedOne(wholeCommand(setup), again, base, true, false));
        return out;
    }
    QSet<QString> seen;
    for (const Test &t : failing) {
        if (seen.contains(t.key())) {
            continue;
        }
        seen.insert(t.key());
        out.append(judgedOne(t, again, base, false, !namesFor(setup, {t}).cannot.isEmpty()));
    }
    return out;
}

QString judgedReport(const QList<Judged> &judged, const Base &base, const QStringList &changedFiles)
{
    const QString at = shortCommit(base.commit);
    QStringList out;
    if (judged.isEmpty()) {
        out.append(u"No failing tests to check against %1."_s.arg(at));
    }

    struct Group {
        Verdict verdict;
        QString title;
        QString counted;
    };
    const QList<Group> groups{
        {Verdict::Broken, u"Passes on %1, fails with the changes since:"_s.arg(at), u"%1 broken by the changes since"_s},
        {Verdict::DidNotFailThere,
         u"Didn't fail at %1 (its runner names only failures, so it passed there or isn't there; probably the changes, less sure):"_s.arg(at),
         u"%1 didn't fail there"_s},
        {Verdict::NotThere, u"Not in %1 (newer than the commit):"_s.arg(at), u"%1 not there"_s},
        {Verdict::FailedThere, u"Failed at %1 too:"_s.arg(at), u"%1 failed there too"_s},
        {Verdict::NowAndThen, u"Fails now and then (passed the second time here; not a pass, and %1 wasn't asked):"_s.arg(at),
         u"%1 fails now and then"_s},
        {Verdict::CouldNotRun, u"Couldn't run at %1:"_s.arg(at), u"%1 couldn't run there"_s},
    };

    QStringList counts;
    for (const Group &g : groups) {
        const auto n = std::count_if(judged.cbegin(), judged.cend(), [&](const Judged &j) {
            return j.verdict == g.verdict;
        });
        if (n > 0) {
            counts.append(g.counted.arg(n));
        }
    }
    if (!judged.isEmpty()) {
        const QString tests = judged.size() == 1 ? u"the failing test"_s : u"%1 failing tests"_s.arg(judged.size());
        out.append(u"Checked %1 against %2 (run again here, then there): %3."_s.arg(tests, at, counts.join(u", "_s)));
    }

    for (const Group &g : groups) {
        QStringList lines;
        qsizetype n = 0;
        for (const Judged &j : judged) {
            if (j.verdict != g.verdict) {
                continue;
            }
            if (n++ == MostListed) {
                lines.append(u"  … and more"_s);
                break;
            }
            QString line = u"  "_s + j.test.key();
            const QString here = how(j.test);
            if (!here.isEmpty()) {
                line += u" > "_s + here;
            }
            // The group's title says the reason, except why it couldn't run
            // (or, for an exit code, what it exited with); what the second
            // run here lacked is said for all.
            const QString reason = j.why.section(u"; "_s, 0, 0);
            const QString extra = j.why.section(u"; "_s, 1);
            QStringList said;
            if (g.verdict == Verdict::CouldNotRun) {
                said.append(reason);
            }
            if (!extra.isEmpty()) {
                said.append(extra);
            }
            if (!said.isEmpty()) {
                line += u" (" + said.join(u"; "_s) + u')';
            }
            lines.append(line);
            if (g.verdict == Verdict::FailedThere && j.thereToo && how(*j.thereToo) != here) {
                const QString there = how(*j.thereToo);
                lines.append(u"      there: "_s + (there.isEmpty() ? u"(no place or message read)"_s : there));
            }
        }
        if (!lines.isEmpty()) {
            out.append(g.title);
            out.append(lines);
        }
    }

    // When the copy itself failed, its last lines, once.
    const Result &there = base.result;
    if (base.ran && (there.prepareFailed || there.buildFailed || there.couldNotStart || !there.readable) && !there.tail.isEmpty()
        && std::any_of(judged.cbegin(), judged.cend(), [](const Judged &j) {
               return j.verdict == Verdict::CouldNotRun;
           })) {
        out.append(u"The last lines there:"_s);
        const QStringList tail = there.tail.split(u'\n');
        out.append(tail.mid(std::max<qsizetype>(0, tail.size() - 20)).join(u'\n'));
    }

    if (!changedFiles.isEmpty()) {
        QString files = changedFiles.mid(0, MostFiles).join(u", "_s);
        if (changedFiles.size() > MostFiles) {
            files += u" and %1 more"_s.arg(changedFiles.size() - MostFiles);
        }
        out.append(u"Changed since %1: "_s.arg(at) + files);
    }
    return out.join(u'\n');
}

Names namesFor(const Setup &setup, const QList<Test> &tests)
{
    Names out;
    if (setup.results == Reader::ExitCode || setup.onlyArguments.isEmpty()) {
        out.whole = true;
        return out;
    }
    const Runner runner = runnerOf(setup);
    QStringList names;
    for (const Test &t : tests) {
        const QString n = nameFor(runner, t);
        if (n.isEmpty()) {
            out.cannot.append(t);
        } else if (!names.contains(n)) {
            names.append(n);
        }
    }
    if (runner == Runner::Go && !names.isEmpty()) {
        // One pattern for `-run`, which takes only one: `^TestA$|^TestB$`.
        QStringList anchored;
        for (const QString &n : std::as_const(names)) {
            anchored.append(u'^' + n + u'$');
        }
        names = QStringList{anchored.join(u'|')};
    }
    out.names = names;
    return out;
}

}
