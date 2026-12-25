// Reading what a test run printed: cargo's text exactly, JUnit XML files,
// and the marks test runners share. Ported from Kognit's testrun.rs and
// shell.rs (parse_cargo_test), with the passes and skips kept too.

#include "testrun.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

using namespace Qt::StringLiterals;

namespace TestRun
{

namespace
{

// How many summary lines are kept, and how much of the end of the output.
constexpr qsizetype SummaryLines = 4;
constexpr qsizetype TailLines = 40;

// `src/lib.rs:12:9` (read from the right: a path may hold a `:`) into the
// test's file and line.
void placeFrom(Test &test, const QString &location)
{
    static const QRegularExpression at(u"^(.+?):(\\d+)(?::\\d+)?$"_s);
    const QRegularExpressionMatch found = at.match(location.trimmed());
    if (found.hasMatch()) {
        test.file = found.captured(1);
        test.line = found.captured(2).toInt();
    }
}

// ---- cargo -----------------------------------------------------------------

// The binary's hashed path is noise: `unittests src/lib.rs (target/…)`
// becomes `unittests src/lib.rs`.
QString withoutBinary(const QString &running)
{
    const qsizetype open = running.lastIndexOf(u" ("_s);
    return open > 0 && running.endsWith(u')') ? running.left(open) : running;
}

struct Panic {
    QString location;
    QString message;
};

// The place and the message in a failing test's section. Rust 1.73 and
// later write `panicked at src/lib.rs:12:9:` and the message on the lines
// after; older ones `panicked at 'message', src/lib.rs:12:9`, the message
// perhaps over several lines.
Panic panicIn(const QStringList &body)
{
    static const QString marker = u"panicked at "_s;
    static const QRegularExpression oldStyle(u"^'(.*?)', (\\S+:\\d+:\\d+)$"_s,
                                             QRegularExpression::DotMatchesEverythingOption | QRegularExpression::MultilineOption);
    for (qsizetype i = 0; i < body.size(); ++i) {
        const qsizetype pos = body.at(i).indexOf(marker);
        if (pos < 0) {
            continue;
        }
        const QString rest = body.at(i).mid(pos + marker.size());
        if (rest.startsWith(u'\'')) {
            const QString joined = QStringList{rest}.join(u'\n') + u'\n' + body.mid(i + 1).join(u'\n');
            const QRegularExpressionMatch found = oldStyle.match(joined);
            if (found.hasMatch()) {
                return {found.captured(2), found.captured(1).trimmed()};
            }
        } else if (rest.endsWith(u':')) {
            QStringList message;
            for (qsizetype j = i + 1; j < body.size(); ++j) {
                const QString &l = body.at(j);
                if (l.startsWith(u"note: "_s) || l.startsWith(u"stack backtrace:"_s) || l.contains(marker)) {
                    break;
                }
                message.append(l);
            }
            return {rest.chopped(1), message.join(u'\n').trimmed()};
        }
    }
    // No panic line (a should_panic test that didn't): the section says why.
    return {QString(), body.join(u'\n').trimmed()};
}

// ---- the marks runners share -------------------------------------------------

bool isSummary(const QString &line)
{
    static const QRegularExpression counts(
        u"\\b\\d+\\s+(?:\\w+\\s+)?(passed|passing|failed|failing|failures?|skipped|pending|errors?|ignored|tests?|suites?)\\b"_s,
        QRegularExpression::CaseInsensitiveOption);
    // Node's own runner puts the word first: `ℹ pass 1`.
    static const QRegularExpression node(u"^ℹ (tests|pass|fail|skipped) \\d+$"_s);
    return counts.match(line).hasMatch() || node.match(line.trimmed()).hasMatch();
}

// The place a stack line points at: `at fn (src/x.test.js:5:21)`, Vitest's
// `❯ src/x.test.ts:5:18`; the runner's own lines (node_modules, node:) are
// passed over.
bool stackPlace(const QString &raw, Test &test)
{
    const QString line = raw.trimmed();
    const bool frame = line.startsWith(u"at "_s) || line.startsWith(u'❯');
    if (!frame || line.contains(u"node_modules"_s) || line.contains(u"(node:"_s)) {
        return false;
    }
    static const QRegularExpression at(u"([^\\s()]+):(\\d+):(\\d+)\\)?$"_s);
    const QRegularExpressionMatch found = at.match(line);
    if (!found.hasMatch()) {
        return false;
    }
    QString file = found.captured(1);
    if (file.startsWith(u"file://"_s)) {
        file = file.mid(7);
    }
    test.file = file;
    test.line = found.captured(2).toInt();
    return true;
}

// Any other `file.ext:line` in a failure's lines: a C++ check's `failed at
// src/a.cpp:12: …`, a Python `tests/x.py:5: AssertionError`. The message
// is what follows it, when the test has none.
bool plainPlace(const QString &line, Test &test)
{
    static const QRegularExpression at(u"(?:^|[\\s(])(/?(?:[\\w.+-]+/)*[\\w.+-]+\\.[A-Za-z]\\w*):(\\d+)(?::\\d+)?(?::\\s*(.*)|\\)|\\s|$)"_s);
    const QRegularExpressionMatch found = at.match(line);
    if (!found.hasMatch()) {
        return false;
    }
    test.file = found.captured(1);
    test.line = found.captured(2).toInt();
    if (test.message.isEmpty()) {
        test.message = found.captured(3).trimmed();
    }
    return true;
}

// The first line or two of a failure's block that say something.
QString firstWords(const QStringList &block)
{
    QStringList said;
    for (const QString &raw : block) {
        const QString l = raw.trimmed();
        if (l.isEmpty() || l.startsWith(u"at "_s) || l.startsWith(u'❯') || isSummary(l)) {
            continue;
        }
        said.append(l);
        if (said.size() == 2) {
            break;
        }
    }
    return said.join(u' ');
}

// Where pytest says `name` (`tests/test_x.py::TestA::test_b`) failed: the
// last `file:line:` line of its section, headed `____ TestA.test_b ____`.
void pytestPlace(const QStringList &lines, Test &test)
{
    const qsizetype colons = test.name.indexOf(u"::"_s);
    if (colons < 0) {
        return;
    }
    const QString file = test.name.left(colons);
    QString heading = test.name.mid(colons + 2);
    heading.replace(u"::"_s, u"."_s);
    test.file = file;
    test.line = 1;
    static const QRegularExpression located(u"^(\\S+\\.py):(\\d+): "_s);
    bool inside = false;
    for (const QString &l : lines) {
        if (l.startsWith(u"___"_s)) {
            // `____ TestA.test_b ____`: the underscores around it only.
            qsizetype from = 0, to = l.size();
            while (from < to && (l.at(from) == u'_' || l.at(from) == u' ')) {
                ++from;
            }
            while (to > from && (l.at(to - 1) == u'_' || l.at(to - 1) == u' ')) {
                --to;
            }
            inside = l.mid(from, to - from) == heading;
            continue;
        }
        if (l.startsWith(u"==="_s)) {
            inside = false;
            continue;
        }
        if (inside) {
            const QRegularExpressionMatch found = located.match(l);
            if (found.hasMatch() && found.captured(1) == file) {
                test.line = found.captured(2).toInt();
            }
        }
    }
}

// `name   why` (two spaces or more between them), with a time `(3 ms)`,
// an `(exit 1)` or a count after it taken off.
std::pair<QString, QString> nameAndWhy(const QString &said)
{
    static const QRegularExpression took(u"\\s*\\((?:\\d+(?:\\.\\d+)?\\s*m?s|exit -?\\d+)\\)$"_s);
    static const QRegularExpression gap(u"\\s{2,}|\\t"_s);
    QString text = said.trimmed();
    text.remove(took);
    const QRegularExpressionMatch found = gap.match(text);
    if (!found.hasMatch()) {
        return {text, QString()};
    }
    QString why = text.mid(found.capturedEnd()).trimmed();
    why.remove(took);
    // A runner's columns before the reason, `4s  exit 1  text`: the time
    // and the exit code aren't why.
    static const QRegularExpression column(u"^(?:\\(?\\d+(?:\\.\\d+)?\\s*m?s\\)?|\\(?exit -?\\d+\\)?)(?:\\s{2,}|\\t|$)"_s);
    for (QRegularExpressionMatch c; (c = column.match(why)).hasMatch() && c.capturedLength() > 0;) {
        why = why.mid(c.capturedEnd()).trimmed();
    }
    return {text.left(found.capturedStart()).trimmed(), why};
}

// A run's numbers from its summary lines, when the tests aren't all
// listed: the last count of each kind.
void countFromSummary(Result &r, const QStringList &lines)
{
    static const QRegularExpression word(u"(\\d+)\\s+(?:tests?\\s+)?(passed|passing|failed|failing|skipped|ignored|pending)\\b"_s,
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression ofFailed(u"(\\d+) of (\\d+) (?:\\w+ )?failed"_s);
    static const QRegularExpression allPassed(u"^All (\\d+) (?:\\w+ )?passed"_s);
    int passed = -1, failed = -1, skipped = -1;
    for (const QString &line : lines) {
        QRegularExpressionMatchIterator it = word.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const int n = m.captured(1).toInt();
            const QString kind = m.captured(2).toLower();
            if (kind.startsWith(u"pass"_s)) {
                passed = n;
            } else if (kind.startsWith(u"fail"_s)) {
                failed = n;
            } else {
                skipped = n;
            }
        }
        const QRegularExpressionMatch of = ofFailed.match(line);
        if (of.hasMatch()) {
            failed = of.captured(1).toInt();
            passed = of.captured(2).toInt() - failed - std::max(skipped, 0);
        }
        const QRegularExpressionMatch all = allPassed.match(line.trimmed());
        if (all.hasMatch()) {
            passed = all.captured(1).toInt();
            failed = std::max(failed, 0);
        }
    }
    // A listed count wins when the summary says less (a summary of part).
    r.passed = std::max(r.passed, passed);
    r.failed = std::max(r.failed, failed);
    r.skipped = std::max(r.skipped, skipped);
}

void countTests(Result &r)
{
    r.passed = r.failed = r.skipped = 0;
    for (const Test &t : std::as_const(r.tests)) {
        switch (t.status) {
        case Test::Status::Passed:
            ++r.passed;
            break;
        case Test::Status::Failed:
            ++r.failed;
            break;
        case Test::Status::Skipped:
            ++r.skipped;
            break;
        }
    }
}

// A test told twice (in a runner's list and again with its reason) is
qsizetype indentOf(const QString &line)
{
    qsizetype n = 0;
    while (n < line.size() && line.at(n).isSpace()) {
        ++n;
    }
    return n;
}

// Where the lines indented deeper than line `at` end (blank lines among
// them count in, not at their end).
qsizetype nestedEnd(const QStringList &lines, qsizetype at)
{
    const qsizetype depth = indentOf(lines.at(at));
    qsizetype end = at + 1;
    for (qsizetype j = at + 1; j < lines.size(); ++j) {
        if (lines.at(j).trimmed().isEmpty()) {
            continue;
        }
        if (indentOf(lines.at(j)) <= depth) {
            break;
        }
        end = j + 1;
    }
    return end;
}

// A mark's words that aren't a test: nothing, a heading, a file (Jest's
// `FAIL src/a.test.js`), or a summary's counts.
bool notATestName(const QString &name, const QString &said)
{
    const bool fileOnly = !name.contains(u' ') && (name.contains(u'/') || name.contains(u'\\'));
    return name.isEmpty() || name.endsWith(u':') || fileOnly || isSummary(said);
}

// kept once: a failure over a pass, and the telling that says where.
void keepOnce(QList<Test> &tests)
{
    QList<Test> kept;
    QHash<QString, qsizetype> at;
    for (const Test &t : std::as_const(tests)) {
        const auto found = at.constFind(t.key());
        if (found == at.constEnd()) {
            at.insert(t.key(), kept.size());
            kept.append(t);
            continue;
        }
        Test &first = kept[*found];
        const bool worse = t.status == Test::Status::Failed && first.status != Test::Status::Failed;
        const bool says = t.status == first.status && first.file.isEmpty() && !t.file.isEmpty();
        if (worse || says) {
            first = t;
        } else if (t.status == first.status && first.message.isEmpty()) {
            first.message = t.message;
        }
    }
    tests = kept;
}

QStringList matching(const QStringList &patterns, const QStringList &lines)
{
    QList<QRegularExpression> wanted;
    for (const QString &p : patterns) {
        QRegularExpression re(p);
        if (re.isValid()) {
            wanted.append(re);
        }
    }
    QStringList out;
    if (wanted.isEmpty()) {
        return out;
    }
    for (const QString &line : lines) {
        for (const QRegularExpression &re : std::as_const(wanted)) {
            if (re.match(line).hasMatch()) {
                out.append(line.trimmed());
                break;
            }
        }
    }
    return out;
}

} // namespace

QString asShown(const QString &text)
{
    static const QRegularExpression escape(u"\\x1b\\[[0-9;?]*[A-Za-z]"_s);
    QString plain = text;
    plain.remove(escape);
    QStringList shown;
    for (QString line : plain.split(u'\n')) {
        while (line.endsWith(u'\r')) {
            line.chop(1);
        }
        const qsizetype cr = line.lastIndexOf(u'\r');
        shown.append(cr >= 0 ? line.mid(cr + 1) : line);
    }
    return shown.join(u'\n');
}

Result readCargo(const QString &output)
{
    static const QRegularExpression testLine(u"^test (.+?) \\.\\.\\. (ok|FAILED|ignored)(?:, (.*))?"_s);
    static const QRegularExpression summary(
        u"^test result: \\w+\\. (\\d+) passed; (\\d+) failed; (\\d+) ignored; \\d+ measured; (\\d+) filtered out"_s);
    static const QRegularExpression section(u"^---- (.+) std(?:out|err) ----$"_s);

    Result r;
    r.passesListed = true;
    int suites = 0;
    QString suite;
    // Counts from a binary's own `test` lines, used only when it crashed
    // before its summary.
    int tallyPassed = 0, tallyFailed = 0, tallySkipped = 0;
    int passed = 0, failed = 0, skipped = 0;
    auto addTally = [&] {
        passed += tallyPassed;
        failed += tallyFailed;
        skipped += tallySkipped;
        tallyPassed = tallyFailed = tallySkipped = 0;
    };
    struct Section {
        QString key;
        QStringList body;
    };
    QList<Section> sections;
    bool inSection = false;
    const QStringList lines = asShown(output).split(u'\n');
    for (const QString &line : lines) {
        const QRegularExpressionMatch head = section.match(line);
        if (head.hasMatch()) {
            Test probe{head.captured(1), suite, Test::Status::Failed, {}, 0, {}};
            sections.append({probe.key(), {}});
            inSection = true;
            continue;
        }
        if (inSection) {
            if (line == u"failures:"_s || line.startsWith(u"test result:"_s)) {
                inSection = false;
            } else {
                sections.last().body.append(line);
                continue;
            }
        }
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(u"Running "_s)) {
            addTally();
            suite = withoutBinary(trimmed.mid(8));
            continue;
        }
        if (trimmed.startsWith(u"Doc-tests "_s)) {
            addTally();
            suite = trimmed;
            continue;
        }
        const QRegularExpressionMatch t = testLine.match(line);
        if (t.hasMatch()) {
            Test test;
            test.suite = suite;
            const QString status = t.captured(2);
            QString name = t.captured(1);
            if (status == u"ok"_s) {
                test.status = Test::Status::Passed;
                ++tallyPassed;
            } else if (status == u"FAILED"_s) {
                test.status = Test::Status::Failed;
                ++tallyFailed;
                // `x - should panic ... FAILED` has a section of just `x`.
                if (name.endsWith(u" - should panic"_s)) {
                    name.chop(15);
                }
            } else {
                test.status = Test::Status::Skipped;
                test.message = t.captured(3).trimmed();
                ++tallySkipped;
            }
            test.name = name;
            r.tests.append(test);
            continue;
        }
        const QRegularExpressionMatch s = summary.match(line);
        if (s.hasMatch()) {
            passed += s.captured(1).toInt();
            failed += s.captured(2).toInt();
            skipped += s.captured(3).toInt();
            ++suites;
            tallyPassed = tallyFailed = tallySkipped = 0;
        }
    }
    addTally();

    QHash<QString, qsizetype> sectionOf;
    for (qsizetype i = 0; i < sections.size(); ++i) {
        sectionOf.insert(sections.at(i).key, i);
    }
    QSet<QString> told;
    for (Test &test : r.tests) {
        if (test.status != Test::Status::Failed) {
            continue;
        }
        told.insert(test.key());
        const auto found = sectionOf.constFind(test.key());
        const Panic panic = panicIn(found == sectionOf.constEnd() ? QStringList() : sections.at(*found).body);
        placeFrom(test, panic.location);
        test.message = panic.message;
    }
    // A section whose FAILED line was missed (another test's output landed
    // in it) is a failure all the same.
    for (const Section &s : std::as_const(sections)) {
        if (told.contains(s.key)) {
            continue;
        }
        Test test;
        const qsizetype gt = s.key.indexOf(u" > "_s);
        test.suite = gt >= 0 ? s.key.left(gt) : QString();
        test.name = gt >= 0 ? s.key.mid(gt + 3) : s.key;
        const Panic panic = panicIn(s.body);
        placeFrom(test, panic.location);
        test.message = panic.message;
        r.tests.append(test);
        ++failed;
    }
    r.passed = passed;
    r.failed = failed;
    r.skipped = skipped;
    r.readable = suites > 0 || !r.tests.isEmpty();
    return r;
}

Result readText(const QString &output)
{
    static const QRegularExpression pytest(u"^(?:FAILED|ERROR) (\\S+::\\S+)(?: - (.*))?$"_s);
    static const QRegularExpression pytestVerbose(u"^(\\S+::\\S+) (PASSED|FAILED|SKIPPED|ERROR|XFAIL|XPASS)\\b"_s);
    static const QRegularExpression pytestSkip(u"^SKIPPED \\[\\d+\\] (\\S+?):(\\d+): (.*)$"_s);
    static const QRegularExpression jest(u"^\\s*● (.+)$"_s);
    // A runner that gathers several logs says whose line it is first:
    // `shard 3: FAIL  name   why`.
    static const QRegularExpression failMark(u"^\\s*(?:(\\w[\\w .#-]{0,23}):\\s+)?(?:FAIL|FAILED|✕|✗|✖|×)\\s+(.+)$"_s);
    static const QRegularExpression passMark(u"^\\s*(?:(\\w[\\w .#-]{0,23}):\\s+)?(?:ok|PASS|PASSED|✓|✔)\\s+(.+)$"_s);
    static const QRegularExpression skipMark(u"^\\s*(?:(\\w[\\w .#-]{0,23}):\\s+)?(?:skip|SKIP|SKIPPED|skipped|○|﹣)\\s+(.+)$"_s);
    // A line about another test or the run: where a failure's lines end.
    static const QRegularExpression other(u"^\\s*(?:\\w[\\w .#-]{0,23}:\\s+)?(?:FAIL|FAILED|PASS|ok|skip|SKIP|✕|✗|✖|×|✔|✓|ℹ)\\s"_s);
    static const QRegularExpression goMark(u"^\\s*--- (FAIL|PASS|SKIP): (\\S+)"_s);
    static const QRegularExpression goLine(u"^\\s+(\\S+\\.go):(\\d+): (.*)$"_s);
    static const QRegularExpression tapNot(u"^not ok\\b\\s*\\d*\\s*-?\\s*(.*)$"_s);
    static const QRegularExpression tapOk(u"^ok\\s+\\d+\\s*-?\\s*(.*)$"_s);
    static const QRegularExpression tapSkip(u"\\s*#\\s*(SKIP|TODO)\\b\\s*(.*)$"_s, QRegularExpression::CaseInsensitiveOption);

    Result r;
    const QStringList lines = asShown(output).split(u'\n');
    bool jestBlocks = false;
    for (const QString &l : lines) {
        jestBlocks = jestBlocks || l.trimmed().startsWith(u"● "_s);
    }
    // The lines after line i, up to the next mark.
    auto blockAfter = [&](qsizetype i, const QRegularExpression &end, int most) {
        QStringList block;
        for (qsizetype j = i + 1; j < lines.size() && block.size() < most; ++j) {
            if (end.match(lines.at(j)).hasMatch()) {
                break;
            }
            block.append(lines.at(j));
        }
        return block;
    };
    // A file-only name (`FAIL src/sum.test.js`) names a file whose tests
    // are told one by one elsewhere; `✖ failing tests:` heads a list.
    auto notATest = notATestName;
    auto withLabel = [](const QString &name, const QRegularExpressionMatch &m) {
        const QString label = m.captured(1).trimmed();
        return label.isEmpty() ? name : name + u" (" + label + u')';
    };
    bool passesSeen = false;
    QSet<qsizetype> nested; // lines inside a failed suite's
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        QRegularExpressionMatch m;
        if ((m = pytest.match(line)).hasMatch()) {
            Test t;
            t.name = m.captured(1);
            t.message = m.captured(2);
            pytestPlace(lines, t);
            r.tests.append(t);
        } else if ((m = pytestVerbose.match(line)).hasMatch()) {
            const QString status = m.captured(2);
            Test t;
            t.name = m.captured(1);
            if (status == u"PASSED"_s || status == u"XFAIL"_s) {
                t.status = Test::Status::Passed;
                passesSeen = true;
            } else if (status == u"SKIPPED"_s) {
                t.status = Test::Status::Skipped;
            } else {
                pytestPlace(lines, t);
            }
            r.tests.append(t);
        } else if ((m = pytestSkip.match(line)).hasMatch()) {
            Test t;
            t.name = m.captured(1);
            t.status = Test::Status::Skipped;
            t.file = m.captured(1);
            t.line = m.captured(2).toInt();
            t.message = m.captured(3);
            r.tests.append(t);
        } else if ((m = jest.match(line)).hasMatch()) {
            static const QRegularExpression nextBlock(u"^\\s*● "_s);
            const QStringList block = blockAfter(i, nextBlock, 60);
            Test t;
            t.name = m.captured(1).trimmed();
            for (const QString &b : block) {
                if (stackPlace(b, t)) {
                    break;
                }
            }
            t.message = firstWords(block);
            r.tests.append(t);
        } else if ((m = goMark.match(line)).hasMatch()) {
            Test t;
            t.name = m.captured(2);
            const QString status = m.captured(1);
            if (status == u"PASS"_s) {
                t.status = Test::Status::Passed;
                passesSeen = true;
            } else if (status == u"SKIP"_s) {
                t.status = Test::Status::Skipped;
            } else if (i + 1 < lines.size()) {
                const QRegularExpressionMatch said = goLine.match(lines.at(i + 1));
                if (said.hasMatch()) {
                    t.file = said.captured(1);
                    t.line = said.captured(2).toInt();
                    t.message = said.captured(3);
                }
            }
            r.tests.append(t);
        } else if ((m = tapNot.match(line)).hasMatch()) {
            Test t;
            QString name = m.captured(1).trimmed();
            const QRegularExpressionMatch skip = tapSkip.match(name);
            if (skip.hasMatch()) {
                // `not ok 3 - x # TODO`: not a failure.
                t.status = Test::Status::Skipped;
                t.message = skip.captured(2).trimmed();
                name = name.left(skip.capturedStart()).trimmed();
            }
            t.name = name;
            r.tests.append(t);
        } else if ((m = tapOk.match(line)).hasMatch()) {
            Test t;
            QString name = m.captured(1).trimmed();
            const QRegularExpressionMatch skip = tapSkip.match(name);
            t.status = skip.hasMatch() ? Test::Status::Skipped : Test::Status::Passed;
            if (skip.hasMatch()) {
                t.message = skip.captured(2).trimmed();
                name = name.left(skip.capturedStart()).trimmed();
            } else {
                passesSeen = true;
            }
            t.name = name;
            if (!name.isEmpty()) {
                r.tests.append(t);
            }
        } else if ((m = failMark.match(line)).hasMatch()) {
            if (jestBlocks) {
                continue;
            }
            const auto [name, why] = nameAndWhy(m.captured(2));
            if (notATest(name, m.captured(2))) {
                continue;
            }
            Test t;
            t.name = withLabel(name, m);
            t.message = why;
            const QStringList block = blockAfter(i, other, 30);
            for (const QString &b : block) {
                if (stackPlace(b, t)) {
                    break;
                }
            }
            // Our C++ checks print `  failed at FILE:LINE: …` just before
            // their `FAIL name`.
            for (qsizetype j = i - 1; t.file.isEmpty() && j >= 0 && j >= i - 30; --j) {
                const QString &before = lines.at(j);
                if (before.isEmpty() || !before.at(0).isSpace() || other.match(before).hasMatch()) {
                    break;
                }
                if (before.contains(u"failed at "_s)) {
                    plainPlace(before.mid(before.indexOf(u"failed at "_s) + 10), t);
                }
            }
            for (const QString &b : block) {
                if (!t.file.isEmpty()) {
                    break;
                }
                plainPlace(b, t);
            }
            if (t.message.isEmpty()) {
                t.message = firstWords(block);
            }
            // A runner of suites (run_all.py) prints a failed suite's own
            // last lines under it, deeper in: they're part of it, not
            // tests of their own, and its first failure says why.
            const qsizetype end = nestedEnd(lines, i);
            if (end > i + 1) {
                const Result inner = readText(lines.mid(i + 1, end - i - 1).join(u'\n'));
                const QList<Test> failing = inner.failures();
                if (!failing.isEmpty()) {
                    const Test &first = failing.first();
                    t.file = first.file;
                    t.line = first.line;
                    t.message = first.message.isEmpty() ? first.name : first.name + u": "_s + first.message;
                } else {
                    // No failure of its own under it: the lines are its
                    // reason (`FAIL  NAME  4s  text`, then `    expected 4,
                    // got 3`), after the text the FAIL line had.
                    QStringList reason;
                    if (!why.isEmpty()) {
                        reason.append(why);
                    }
                    for (qsizetype j = i + 1; j < end && reason.size() < 5; ++j) {
                        const QString l = lines.at(j).trimmed();
                        if (!l.isEmpty() && lineMark(l) != LineMark::Passed) {
                            reason.append(l);
                        }
                    }
                    t.message = reason.join(u'\n');
                }
                for (qsizetype j = i + 1; j < end; ++j) {
                    nested.insert(j);
                }
                i = end - 1;
            }
            r.tests.append(t);
        } else if ((m = passMark.match(line)).hasMatch()) {
            const auto [name, why] = nameAndWhy(m.captured(2));
            Q_UNUSED(why);
            // Go's `ok  \texample.com/pkg\t0.01s` names a package, a path: no test.
            if (notATest(name, m.captured(2))) {
                continue;
            }
            Test t;
            t.name = withLabel(name, m);
            t.status = Test::Status::Passed;
            passesSeen = true;
            r.tests.append(t);
        } else if ((m = skipMark.match(line)).hasMatch()) {
            const auto [name, why] = nameAndWhy(m.captured(2));
            if (notATest(name, m.captured(2))) {
                continue;
            }
            Test t;
            t.name = withLabel(name, m);
            t.status = Test::Status::Skipped;
            t.message = why;
            r.tests.append(t);
        }
    }
    keepOnce(r.tests);
    countTests(r);
    r.passesListed = passesSeen;

    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString &l = lines.at(i);
        if (nested.contains(i) || !isSummary(l)) {
            continue;
        }
        QString s = l.trimmed();
        while (s.startsWith(u'=')) {
            s.remove(0, 1);
        }
        while (s.endsWith(u'=')) {
            s.chop(1);
        }
        s = s.trimmed();
        if (s.startsWith(u"ℹ"_s)) {
            s = s.mid(1).trimmed();
        }
        r.summary.append(s);
    }
    if (r.summary.size() > SummaryLines) {
        r.summary = r.summary.mid(r.summary.size() - SummaryLines);
    }
    if (!r.passesListed) {
        countFromSummary(r, r.summary);
    }
    r.readable = !r.tests.isEmpty() || !r.summary.isEmpty();
    return r;
}

Result readJUnit(const QString &folder, const QDateTime &since)
{
    Result r;
    r.passesListed = true;
    QStringList files;
    QDirIterator it(folder, {u"*.xml"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        // An older file is an earlier run's: never read as this one's.
        if (!since.isValid() || QFileInfo(path).lastModified() >= since.addSecs(-1)) {
            files.append(path);
        }
    }
    files.sort();
    static const QRegularExpression frame(u"\\(([\\w$.-]+\\.(?:kt|java|scala|groovy|py|js|ts|cs|cpp|rs|go)):(\\d+)\\)"_s);
    for (const QString &path : std::as_const(files)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        QXmlStreamReader xml(&file);
        Test current;
        bool inCase = false;
        while (!xml.atEnd()) {
            const QXmlStreamReader::TokenType token = xml.readNext();
            if (token == QXmlStreamReader::StartElement) {
                const QStringView name = xml.name();
                const QXmlStreamAttributes a = xml.attributes();
                if (name == u"testcase"_s) {
                    current = Test();
                    const QString cls = a.value(u"classname"_s).toString();
                    const QString test = a.value(u"name"_s).toString();
                    current.name = cls.isEmpty() ? test : cls + u'.' + test;
                    current.status = Test::Status::Passed;
                    current.file = a.value(u"file"_s).toString();
                    current.line = a.value(u"line"_s).toInt();
                    inCase = true;
                } else if (inCase && (name == u"failure"_s || name == u"error"_s)) {
                    current.status = Test::Status::Failed;
                    const QString message = a.value(u"message"_s).toString();
                    const QString text = xml.readElementText(QXmlStreamReader::IncludeChildElements);
                    current.message = message.isEmpty() ? text.trimmed().section(u'\n', 0, 2) : message;
                    if (current.file.isEmpty()) {
                        const QRegularExpressionMatch m = frame.match(text);
                        if (m.hasMatch()) {
                            current.file = m.captured(1);
                            current.line = m.captured(2).toInt();
                        }
                    }
                } else if (inCase && name == u"skipped"_s) {
                    if (current.status != Test::Status::Failed) {
                        current.status = Test::Status::Skipped;
                        current.message = a.value(u"message"_s).toString();
                    }
                }
            } else if (token == QXmlStreamReader::EndElement && xml.name() == u"testcase"_s && inCase) {
                if (current.status == Test::Status::Passed) {
                    current.file.clear();
                    current.line = 0;
                }
                r.tests.append(current);
                inCase = false;
            }
        }
    }
    keepOnce(r.tests);
    countTests(r);
    r.readable = !r.tests.isEmpty();
    return r;
}

void read(Result &into, const QString &output, const Setup &setup, const QString &folder)
{
    Result found;
    switch (setup.results) {
    case Reader::Cargo:
        found = readCargo(output);
        break;
    case Reader::JUnit:
        found = readJUnit(QDir(folder).filePath(setup.junitFolder), into.startedAt);
        break;
    case Reader::Text:
        found = readText(output);
        break;
    case Reader::ExitCode:
        break;
    case Reader::Auto:
        found = readCargo(output);
        if (!found.readable && !setup.junitFolder.isEmpty()) {
            found = readJUnit(QDir(folder).filePath(setup.junitFolder), into.startedAt);
        }
        if (!found.readable) {
            found = readText(output);
        }
        break;
    }
    into.tests = found.tests;
    into.passesListed = found.passesListed;
    into.passed = found.passed;
    into.failed = found.failed;
    into.skipped = found.skipped;
    into.readable = found.readable;
    into.summary = found.summary;

    const QStringList lines = asShown(output).split(u'\n');
    into.notes = matching(setup.watch, lines);
    into.shown = matching(setup.show, lines);
    // A runner's full paths, named from the project's folder.
    const QString prefix = QDir(folder).absolutePath() + u'/';
    static const QRegularExpression spaces(u"(\\S)[ \\t]{2,}"_s);
    for (Test &t : into.tests) {
        if (t.file.startsWith(prefix)) {
            t.file = t.file.mid(prefix.size());
        }
        t.message.replace(spaces, u"\\1 "_s);
    }
    qsizetype end = lines.size();
    while (end > 0 && lines.at(end - 1).trimmed().isEmpty()) {
        --end;
    }
    into.tail = lines.mid(std::max<qsizetype>(0, end - TailLines), end - std::max<qsizetype>(0, end - TailLines)).join(u'\n');
}

namespace
{

// The mark, and for a home-made FAIL its line's indent (else -1).
LineMark markOf(const QString &raw, qsizetype *failIndent)
{
    *failIndent = -1;
    static const QRegularExpression cargo(u"^test .+ \\.\\.\\. (ok|FAILED)\\b"_s);
    static const QRegularExpression pytestVerbose(u"^\\S+::\\S+ (PASSED|FAILED|ERROR|XFAIL|XPASS)\\b"_s);
    static const QRegularExpression goMark(u"^\\s*--- (FAIL|PASS): \\S"_s);
    static const QRegularExpression tap(u"^(not ok|ok)\\s+\\d+\\b(.*)$"_s);
    static const QRegularExpression tapSkip(u"#\\s*(SKIP|TODO)\\b"_s, QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression failMark(u"^\\s*(?:\\w[\\w .#-]{0,23}:\\s+)?(?:FAIL|FAILED|✕|✗|✖|×)\\s+(.+)$"_s);
    static const QRegularExpression passMark(u"^\\s*(?:\\w[\\w .#-]{0,23}:\\s+)?(?:ok|PASS|PASSED|✓|✔)\\s+(.+)$"_s);

    const QString line = asShown(raw);
    QRegularExpressionMatch m;
    if ((m = cargo.match(line)).hasMatch()) {
        return m.captured(1) == u"ok"_s ? LineMark::Passed : LineMark::Failed;
    }
    if ((m = pytestVerbose.match(line)).hasMatch()) {
        const QString s = m.captured(1);
        return s == u"PASSED"_s || s == u"XFAIL"_s ? LineMark::Passed : LineMark::Failed;
    }
    if ((m = goMark.match(line)).hasMatch()) {
        return m.captured(1) == u"PASS"_s ? LineMark::Passed : LineMark::Failed;
    }
    if ((m = tap.match(line)).hasMatch()) {
        if (tapSkip.match(m.captured(2)).hasMatch()) {
            return LineMark::None;
        }
        return m.captured(1) == u"ok"_s ? LineMark::Passed : LineMark::Failed;
    }
    // pytest's short summary at the end names the failures a second time.
    static const QRegularExpression pytestSummary(u"^(?:FAILED|ERROR) \\S+::"_s);
    if (pytestSummary.match(line).hasMatch()) {
        return LineMark::None;
    }
    for (const auto &[mark, said] : {std::pair{&failMark, LineMark::Failed}, std::pair{&passMark, LineMark::Passed}}) {
        if ((m = mark->match(line)).hasMatch()) {
            const QString words = m.captured(1);
            const QString name = nameAndWhy(words).first;
            if (notATestName(name, words)) {
                return LineMark::None;
            }
            if (said == LineMark::Failed) {
                *failIndent = indentOf(line);
            }
            return said;
        }
    }
    return LineMark::None;
}

}

LineMark lineMark(const QString &line)
{
    qsizetype ignored;
    return markOf(line, &ignored);
}

LineMark LineMarks::next(const QString &line)
{
    if (under >= 0) {
        if (line.trimmed().isEmpty() || indentOf(asShown(line)) > under) {
            return LineMark::None;
        }
        under = -1;
    }
    qsizetype failIndent;
    const LineMark mark = markOf(line, &failIndent);
    under = failIndent;
    return mark;
}

}
