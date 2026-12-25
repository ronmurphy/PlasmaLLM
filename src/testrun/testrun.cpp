// A setup's checks, the comparison with the last run, and the agent's
// report (docs/run-tests.md, "What the agent gets").

#include "testrun.h"

#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

namespace TestRun
{

namespace
{

const QString Placeholder = u"{names}"_s;

// How many failing tests a report lists, and how many of a failure's
// lines it shows.
constexpr qsizetype MostFailures = 30;
constexpr qsizetype MessageLines = 3;
constexpr qsizetype ClosingLines = 12;

QJsonArray toArray(const QStringList &list)
{
    return QJsonArray::fromStringList(list);
}

QStringList fromArray(const QJsonValue &value)
{
    QStringList list;
    for (const QJsonValue &v : value.toArray()) {
        list.append(v.toString());
    }
    return list;
}

QString statusName(Test::Status status)
{
    switch (status) {
    case Test::Status::Passed:
        return u"passed"_s;
    case Test::Status::Skipped:
        return u"skipped"_s;
    case Test::Status::Failed:
        break;
    }
    return u"failed"_s;
}

Test::Status statusNamed(const QString &name)
{
    if (name == u"passed"_s) {
        return Test::Status::Passed;
    }
    return name == u"skipped"_s ? Test::Status::Skipped : Test::Status::Failed;
}

QString seconds(qint64 ms)
{
    if (ms < 50) {
        return u"under 0.1 s"_s;
    }
    if (ms < 10000) {
        return QString::number(ms / 1000.0, 'f', 1) + u" s";
    }
    return QString::number((ms + 500) / 1000) + u" s";
}

QString ago(const QDateTime &then, const QDateTime &now)
{
    const qint64 s = then.secsTo(now);
    if (s < 60) {
        return u"under a minute ago"_s;
    }
    if (s < 3600) {
        return QString::number(s / 60) + u" min ago";
    }
    if (s < 2 * 86400) {
        return QString::number(s / 3600) + u" h ago";
    }
    return QString::number(s / 86400) + u" days ago";
}

QString plural(qsizetype n, const QString &one, const QString &many)
{
    return QString::number(n) + u' ' + (n == 1 ? one : many);
}

// `name > file:line > why`, and up to two more lines of why, indented.
QStringList failureLines(const Test &t, bool isNew)
{
    QString line = u"  "_s + t.key();
    if (isNew) {
        line += u" (new test)"_s;
    }
    if (!t.file.isEmpty()) {
        line += u" > "_s + t.file + (t.line > 0 ? u':' + QString::number(t.line) : QString());
    }
    QStringList why;
    for (const QString &l : t.message.split(u'\n')) {
        if (!l.trimmed().isEmpty()) {
            why.append(l.trimmed());
        }
    }
    if (!why.isEmpty()) {
        line += u" > "_s + why.first();
    }
    QStringList out{line};
    for (qsizetype i = 1; i < why.size() && i < MessageLines; ++i) {
        out.append(u"      "_s + why.at(i));
    }
    return out;
}

QString lastLines(const QString &tail, qsizetype count)
{
    const QStringList lines = tail.split(u'\n');
    return lines.mid(std::max<qsizetype>(0, lines.size() - count)).join(u'\n');
}

} // namespace

QString readerName(Reader reader)
{
    switch (reader) {
    case Reader::Cargo:
        return u"cargo"_s;
    case Reader::JUnit:
        return u"junit"_s;
    case Reader::Text:
        return u"text"_s;
    case Reader::ExitCode:
        return u"exit-code"_s;
    case Reader::Auto:
        break;
    }
    return u"auto"_s;
}

std::optional<Reader> readerNamed(const QString &name)
{
    for (const Reader r : {Reader::Auto, Reader::Cargo, Reader::JUnit, Reader::Text, Reader::ExitCode}) {
        if (readerName(r) == name) {
            return r;
        }
    }
    return std::nullopt;
}

QJsonObject Setup::toJson() const
{
    QJsonObject o{
        {u"program"_s, program},
        {u"arguments"_s, toArray(arguments)},
        {u"onlyArguments"_s, toArray(onlyArguments)},
        {u"results"_s, readerName(results)},
        {u"timeoutSeconds"_s, timeoutSeconds},
    };
    if (!buildProgram.isEmpty()) {
        o.insert(u"buildProgram"_s, buildProgram);
        o.insert(u"buildArguments"_s, toArray(buildArguments));
    }
    if (!prepareProgram.isEmpty()) {
        o.insert(u"prepareProgram"_s, prepareProgram);
        o.insert(u"prepareArguments"_s, toArray(prepareArguments));
    }
    if (!prepareWhen.isEmpty()) {
        o.insert(u"prepareWhen"_s, toArray(prepareWhen));
    }
    if (!junitFolder.isEmpty()) {
        o.insert(u"junitFolder"_s, junitFolder);
    }
    if (!watch.isEmpty()) {
        o.insert(u"watch"_s, toArray(watch));
    }
    if (!show.isEmpty()) {
        o.insert(u"show"_s, toArray(show));
    }
    return o;
}

Setup Setup::fromJson(const QJsonObject &json)
{
    Setup s;
    s.program = json.value(u"program"_s).toString();
    s.arguments = fromArray(json.value(u"arguments"_s));
    s.onlyArguments = fromArray(json.value(u"onlyArguments"_s));
    s.buildProgram = json.value(u"buildProgram"_s).toString();
    s.buildArguments = fromArray(json.value(u"buildArguments"_s));
    s.prepareProgram = json.value(u"prepareProgram"_s).toString();
    s.prepareArguments = fromArray(json.value(u"prepareArguments"_s));
    s.prepareWhen = fromArray(json.value(u"prepareWhen"_s));
    s.results = readerNamed(json.value(u"results"_s).toString()).value_or(Reader::Auto);
    s.junitFolder = json.value(u"junitFolder"_s).toString();
    s.watch = fromArray(json.value(u"watch"_s));
    s.show = fromArray(json.value(u"show"_s));
    s.timeoutSeconds = json.value(u"timeoutSeconds"_s).toInt(DefaultTimeout);
    return s;
}

bool Setup::operator==(const Setup &o) const
{
    return program == o.program && arguments == o.arguments && onlyArguments == o.onlyArguments && buildProgram == o.buildProgram
        && buildArguments == o.buildArguments && prepareProgram == o.prepareProgram && prepareArguments == o.prepareArguments
        && prepareWhen == o.prepareWhen && results == o.results && junitFolder == o.junitFolder && watch == o.watch && show == o.show
        && timeoutSeconds == o.timeoutSeconds;
}

namespace
{

// A shell told to run the command line in its arguments.
bool runsACommandLine(const QString &program, const QStringList &arguments)
{
    QString name = program.section(u'/', -1).section(u'\\', -1).toLower();
    if (name.endsWith(u".exe"_s)) {
        name.chop(4);
    }
    static const QStringList unixShells{u"sh"_s,  u"bash"_s, u"zsh"_s,  u"dash"_s, u"ksh"_s, u"mksh"_s,
                                        u"ash"_s, u"fish"_s, u"tcsh"_s, u"csh"_s,  u"busybox"_s};
    static const QRegularExpression dashC(u"^-[A-Za-z]*c[A-Za-z]*$"_s);
    if (unixShells.contains(name) || name.startsWith(u"python"_s) || name == u"env"_s) {
        // Only the options before the first other word: after it come a
        // script's own arguments (`sh run.sh -c x`), or a module's
        // (`python -m pytest -c pytest.ini`).
        for (qsizetype i = 0; i < arguments.size(); ++i) {
            const QString &a = arguments.at(i);
            if (a == u"--"_s || a == u"-m"_s) {
                return false;
            }
            if (!a.startsWith(u'-')) {
                // `env sh -c`, `busybox sh -c`: the word is the program.
                if (name == u"env"_s && a.contains(u'=')) {
                    continue; // env's NAME=value
                }
                if (name == u"env"_s || name == u"busybox"_s) {
                    return runsACommandLine(a, arguments.mid(i + 1));
                }
                return false;
            }
            if (dashC.match(a).hasMatch()) {
                return true;
            }
        }
        return false;
    }
    if (name == u"cmd"_s) {
        for (const QString &a : arguments) {
            if (a.compare(u"/c"_s, Qt::CaseInsensitive) == 0 || a.compare(u"/k"_s, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
        return false;
    }
    if (name == u"powershell"_s || name == u"pwsh"_s) {
        for (const QString &a : arguments) {
            const QString l = a.toLower();
            if (l == u"-c"_s || l == u"-command"_s || l == u"-encodedcommand"_s || l == u"-ec"_s) {
                return true;
            }
        }
        return false;
    }
    return false;
}

}

QString problem(const Setup &s)
{
    if (s.program.trimmed().isEmpty()) {
        return u"The setup names no program to run."_s;
    }
    if (s.buildProgram.trimmed().isEmpty() && !s.buildArguments.isEmpty()) {
        return u"The setup has build arguments but no build program."_s;
    }
    if (s.prepareProgram.trimmed().isEmpty() && !s.prepareArguments.isEmpty()) {
        return u"The setup has prepare arguments but no prepare program."_s;
    }
    if (runsACommandLine(s.program, s.arguments) || runsACommandLine(s.program, s.onlyArguments)
        || runsACommandLine(s.buildProgram, s.buildArguments) || runsACommandLine(s.prepareProgram, s.prepareArguments)) {
        return u"The setup runs a shell on a command line; name the program and its arguments, or a script in the project, instead."_s;
    }
    if (s.timeoutSeconds < 1 || s.timeoutSeconds > MostTimeout) {
        return u"The time limit must be from 1 to %1 seconds."_s.arg(MostTimeout);
    }
    if (!s.onlyArguments.isEmpty() && !s.onlyArguments.join(u'\n').contains(Placeholder)) {
        return u"The arguments for named tests need %1 where the names go."_s.arg(Placeholder);
    }
    if (s.results == Reader::JUnit && s.junitFolder.isEmpty()) {
        return u"JUnit results need the folder the runner writes them to."_s;
    }
    if (s.junitFolder.startsWith(u'/') || s.junitFolder.split(u'/').contains(u".."_s)) {
        return u"The JUnit folder must be inside the project, written from its folder."_s;
    }
    for (const QString &f : s.prepareWhen) {
        if (f.isEmpty() || f.startsWith(u'/') || f.split(u'/').contains(u".."_s)) {
            return u"The files the prepare command depends on must be inside the project, written from its folder (`%1` isn't)."_s.arg(f);
        }
    }
    for (const QStringList *list : {&s.watch, &s.show}) {
        for (const QString &p : *list) {
            const QRegularExpression re(p);
            if (!re.isValid()) {
                return u"`%1` isn't a regular expression: %2."_s.arg(p, re.errorString());
            }
        }
    }
    return {};
}

std::optional<QStringList> argumentsFor(const Setup &setup, const QStringList &names, QString *why)
{
    auto refuse = [why](const QString &text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    if (names.isEmpty()) {
        return setup.arguments;
    }
    if (setup.onlyArguments.isEmpty()) {
        return refuse(u"This project's setup has no way to run named tests: run them all, or ask for a setup with arguments for named tests."_s);
    }
    static const QRegularExpression allowed(u"^[A-Za-z0-9_.:/*^$|\\[\\]-]+$"_s);
    for (const QString &n : names) {
        if (n.startsWith(u'-') || !allowed.match(n).hasMatch()) {
            return refuse(u"`%1` can't be a test's name here: letters, digits and _ . : / * - ^ $ | [ ] only, not starting with -."_s.arg(n));
        }
    }
    QStringList out;
    for (const QString &a : setup.onlyArguments) {
        if (a == Placeholder) {
            out.append(names);
        } else if (a.contains(Placeholder)) {
            for (const QString &n : names) {
                out.append(QString(a).replace(Placeholder, n));
            }
        } else {
            out.append(a);
        }
    }
    return out;
}

bool Test::operator==(const Test &o) const
{
    return name == o.name && suite == o.suite && status == o.status && file == o.file && line == o.line && message == o.message;
}

QDebug operator<<(QDebug debug, const Test &t)
{
    QDebugStateSaver saver(debug);
    debug.nospace().noquote() << '{' << t.key() << ' ' << statusName(t.status) << ' ' << t.file << ':' << t.line << ' ' << t.message << '}';
    return debug;
}

bool Result::passedWhole() const
{
    return readable && !couldNotStart && !buildFailed && !prepareFailed && !timedOut && !stopped && !crashed && exitCode == 0 && failed == 0 && notes.isEmpty()
        && passed + skipped > 0;
}

QList<Test> Result::failures() const
{
    QList<Test> out;
    for (const Test &t : tests) {
        if (t.status == Test::Status::Failed) {
            out.append(t);
        }
    }
    return out;
}

QList<Test> Result::skips() const
{
    QList<Test> out;
    for (const Test &t : tests) {
        if (t.status == Test::Status::Skipped) {
            out.append(t);
        }
    }
    return out;
}

QJsonObject Result::toJson() const
{
    QJsonArray list;
    for (const Test &t : tests) {
        QJsonObject o{{u"name"_s, t.name}, {u"status"_s, statusName(t.status)}};
        if (!t.suite.isEmpty()) {
            o.insert(u"suite"_s, t.suite);
        }
        if (!t.file.isEmpty()) {
            o.insert(u"file"_s, t.file);
            o.insert(u"line"_s, t.line);
        }
        if (!t.message.isEmpty()) {
            o.insert(u"message"_s, t.message);
        }
        list.append(o);
    }
    return QJsonObject{
        {u"tests"_s, list},
        {u"passesListed"_s, passesListed},
        {u"passed"_s, passed},
        {u"failed"_s, failed},
        {u"skipped"_s, skipped},
        {u"readable"_s, readable},
        {u"summary"_s, toArray(summary)},
        {u"notes"_s, toArray(notes)},
        {u"shown"_s, toArray(shown)},
        {u"exitCode"_s, exitCode},
        {u"crashed"_s, crashed},
        {u"timedOut"_s, timedOut},
        {u"stopped"_s, stopped},
        {u"buildFailed"_s, buildFailed},
        {u"prepareFailed"_s, prepareFailed},
        {u"couldNotStart"_s, couldNotStart},
        {u"error"_s, error},
        {u"tail"_s, tail},
        {u"startedAt"_s, startedAt.toString(Qt::ISODateWithMs)},
        {u"ms"_s, ms},
        {u"names"_s, toArray(names)},
        {u"head"_s, head},
    };
}

Result Result::fromJson(const QJsonObject &json)
{
    Result r;
    for (const QJsonValue &v : json.value(u"tests"_s).toArray()) {
        const QJsonObject o = v.toObject();
        Test t;
        t.name = o.value(u"name"_s).toString();
        t.suite = o.value(u"suite"_s).toString();
        t.status = statusNamed(o.value(u"status"_s).toString());
        t.file = o.value(u"file"_s).toString();
        t.line = o.value(u"line"_s).toInt();
        t.message = o.value(u"message"_s).toString();
        r.tests.append(t);
    }
    r.passesListed = json.value(u"passesListed"_s).toBool();
    r.passed = json.value(u"passed"_s).toInt();
    r.failed = json.value(u"failed"_s).toInt();
    r.skipped = json.value(u"skipped"_s).toInt();
    r.readable = json.value(u"readable"_s).toBool();
    r.summary = fromArray(json.value(u"summary"_s));
    r.notes = fromArray(json.value(u"notes"_s));
    r.shown = fromArray(json.value(u"shown"_s));
    r.exitCode = json.value(u"exitCode"_s).toInt();
    r.crashed = json.value(u"crashed"_s).toBool();
    r.timedOut = json.value(u"timedOut"_s).toBool();
    r.stopped = json.value(u"stopped"_s).toBool();
    r.buildFailed = json.value(u"buildFailed"_s).toBool();
    r.prepareFailed = json.value(u"prepareFailed"_s).toBool();
    r.couldNotStart = json.value(u"couldNotStart"_s).toBool();
    r.error = json.value(u"error"_s).toString();
    r.tail = json.value(u"tail"_s).toString();
    r.startedAt = QDateTime::fromString(json.value(u"startedAt"_s).toString(), Qt::ISODateWithMs);
    r.ms = qint64(json.value(u"ms"_s).toDouble());
    r.names = fromArray(json.value(u"names"_s));
    r.head = json.value(u"head"_s).toString();
    return r;
}

Comparison compare(const Result &last, const Result &now)
{
    Comparison c;
    QHash<QString, Test::Status> was;
    for (const Test &t : last.tests) {
        was.insert(t.key(), t.status);
    }
    QHash<QString, Test::Status> is;
    for (const Test &t : now.tests) {
        is.insert(t.key(), t.status);
        if (t.status != Test::Status::Failed) {
            continue;
        }
        const auto before = was.constFind(t.key());
        if (before != was.constEnd() && *before == Test::Status::Failed) {
            c.stillFailing.append(t);
            continue;
        }
        c.newlyFailing.append(t);
        // New only when the last run listed all its tests, passes too.
        if (before == was.constEnd() && last.passesListed && last.names.isEmpty()) {
            c.newTests.append(t.key());
        }
    }
    // A run that didn't get to its tests says nothing about them.
    const bool ranWhole = now.names.isEmpty() && now.readable && !now.buildFailed && !now.prepareFailed && !now.couldNotStart && !now.timedOut && !now.stopped;
    for (const Test &t : last.tests) {
        if (t.status != Test::Status::Failed) {
            continue;
        }
        const auto after = is.constFind(t.key());
        if (after == is.constEnd()) {
            if (ranWhole) {
                c.noLongerFailing.append(t.key());
            }
        } else if (*after == Test::Status::Passed) {
            c.fixed.append(t.key());
        } else if (*after == Test::Status::Skipped) {
            c.noLongerFailing.append(t.key());
        }
    }
    return c;
}

Result merged(const Result &last, const Result &now)
{
    if (now.names.isEmpty() || !last.readable || !now.readable) {
        return now;
    }
    Result m = last;
    QHash<QString, qsizetype> at;
    for (qsizetype i = 0; i < m.tests.size(); ++i) {
        at.insert(m.tests.at(i).key(), i);
    }
    for (const Test &t : now.tests) {
        const auto found = at.constFind(t.key());
        if (found != at.constEnd()) {
            m.tests[*found] = t;
        } else {
            at.insert(t.key(), m.tests.size());
            m.tests.append(t);
        }
    }
    // The counts: from the list where it's whole, else the failures known.
    int passed = 0, failed = 0, skipped = 0;
    for (const Test &t : std::as_const(m.tests)) {
        passed += t.status == Test::Status::Passed;
        failed += t.status == Test::Status::Failed;
        skipped += t.status == Test::Status::Skipped;
    }
    if (m.passesListed) {
        m.passed = passed;
        m.skipped = skipped;
    }
    m.failed = failed;
    m.startedAt = now.startedAt;
    m.head = now.head;
    return m;
}

QString report(const Result &now, const Result *last, const QStringList &changedFiles, const QString &logPath, const QDateTime &currentTime)
{
    QStringList out;
    const QString only = now.names.isEmpty() ? QString() : u" (only "_s + now.names.join(u", "_s) + u')';
    QString since;
    if (last && last->startedAt.isValid()) {
        since = u" Last run: "_s + ago(last->startedAt, currentTime) + (last->head.isEmpty() ? QString() : u", at "_s + last->head.left(7)) + u'.';
    }
    bool showTail = false;
    qsizetype tailLines = ClosingLines;
    if (now.couldNotStart) {
        out.append(u"The tests couldn't start: "_s + now.error);
        return out.join(u'\n');
    }
    if (now.prepareFailed) {
        out.append(u"The prepare command failed (exit %1), so nothing was built and no tests ran%2. Its last lines:"_s.arg(now.exitCode).arg(only));
        out.append(lastLines(now.tail, 20));
        if (!logPath.isEmpty()) {
            out.append(u"Full output: "_s + logPath);
        }
        return out.join(u'\n');
    }
    if (now.buildFailed) {
        out.append(u"The build failed (exit %1), so no tests ran%2. Its last lines:"_s.arg(now.exitCode).arg(only));
        out.append(lastLines(now.tail, 20));
        if (!logPath.isEmpty()) {
            out.append(u"Full output: "_s + logPath);
        }
        return out.join(u'\n');
    }
    const int total = now.passed + now.failed + now.skipped;
    // A run cut short: what had ended until then, and no word on the exit
    // code, which is only the signal that stopped it.
    if (now.timedOut || now.stopped) {
        const QString cut = now.timedOut ? u"Out of time after %1%2"_s.arg(seconds(now.ms), only)
                                         : u"Stopped after %1, before the end%2"_s.arg(seconds(now.ms), only);
        if (!now.readable || total == 0) {
            out.append(cut + u": no test had ended by then that could be read. The last lines of the output:"_s);
            out.append(lastLines(now.tail, 40));
        } else {
            QStringList counts{u"%1 passed"_s.arg(now.passed),
                               now.failed > 0 ? u"%1 failed"_s.arg(now.failed) : u"none failed"_s};
            if (now.skipped > 0) {
                counts.append(u"%1 skipped"_s.arg(now.skipped));
            }
            out.append(cut + u": until then "_s + counts.join(u", "_s) + u'.' + since);
        }
    } else {
        const QString ending = now.crashed ? u" The runner crashed."_s : QString();
        if (!now.readable) {
            out.append(u"The results couldn't be read (exit %1, %2)%3.%4 The last lines of the output:"_s.arg(now.exitCode).arg(seconds(now.ms), only, ending));
            out.append(lastLines(now.tail, 40));
        } else if (total == 0) {
            out.append(u"No tests ran (exit %1, in %2)%3.%4%5"_s.arg(now.exitCode).arg(seconds(now.ms), only, ending, since));
            showTail = true;
        } else if (now.passedWhole() && now.skipped == 0) {
            const QString all = total == 1 ? u"1 passed"_s : u"All %1 passed"_s.arg(total);
            out.append(u"%1 in %2%3.%4"_s.arg(all, seconds(now.ms), only, since));
        } else {
            QString head = now.failed > 0 ? u"%1 of %2 failed"_s.arg(now.failed).arg(total) : u"None of %1 failed"_s.arg(total);
            if (now.skipped > 0) {
                head += u", %1 skipped"_s.arg(now.skipped);
            }
            out.append(head + u", in "_s + seconds(now.ms) + only + u'.' + ending + since);
            if (now.failed == 0 && now.exitCode != 0) {
                out.append(u"It exited with %1, though no failing test was read."_s.arg(now.exitCode));
                showTail = true;
            }
        }
    }
    if (!now.notes.isEmpty()) {
        out.append(u"Lines the setup watches for, so it failed:"_s);
        for (const QString &n : now.notes.mid(0, MostFailures)) {
            out.append(u"  "_s + n);
        }
    }
    const QList<Test> failures = now.failures();
    // Failing, but no name was read: say how many, from the counts.
    if (failures.isEmpty() && now.failed > 0) {
        out.append(u"Which tests failed couldn't be read."_s);
        showTail = true;
    }
    qsizetype listed = 0;
    auto list = [&](const QString &title, const QList<Test> &tests, const QStringList &isNew) {
        if (tests.isEmpty()) {
            return;
        }
        out.append(title);
        for (const Test &t : tests) {
            if (listed++ == MostFailures) {
                out.append(u"  … and %1 more"_s.arg(failures.size() - MostFailures));
                return;
            }
            out.append(failureLines(t, isNew.contains(t.key())));
            if (t.file.isEmpty() && t.message.isEmpty()) {
                showTail = true;
            }
        }
    };
    Comparison c;
    if (last && last->readable) {
        c = compare(*last, now);
        list(u"Newly failing:"_s, c.newlyFailing, c.newTests);
        list(u"Already failing last time:"_s, c.stillFailing, {});
        if (!c.fixed.isEmpty()) {
            out.append(u"Fixed since then: "_s + c.fixed.join(u", "_s));
        }
        if (!c.noLongerFailing.isEmpty()) {
            out.append(u"No longer failing (not seen to pass; renamed or removed?): "_s + c.noLongerFailing.join(u", "_s));
        }
    } else {
        list(u"Failing:"_s, failures, {});
    }
    const QList<Test> skips = now.skips();
    if (!skips.isEmpty()) {
        QStringList named;
        for (const Test &t : skips) {
            named.append(t.message.isEmpty() ? t.key() : t.key() + u" (" + t.message.section(u'\n', 0, 0) + u')');
        }
        out.append(u"Skipped: "_s + named.join(u", "_s));
    } else if (now.skipped > 0) {
        out.append(u"%1 couldn't be named from the output."_s.arg(plural(now.skipped, u"skipped test"_s, u"skipped tests"_s)));
    }
    if (!now.shown.isEmpty()) {
        out.append(now.shown);
    }
    if (showTail && !now.tail.isEmpty()) {
        out.append(u"Last lines of the output:"_s);
        out.append(lastLines(now.tail, tailLines));
    }
    if (last && !changedFiles.isEmpty()) {
        out.append(u"Changed since the last run: "_s + changedFiles.join(u", "_s));
    }
    if (!logPath.isEmpty()) {
        out.append(u"Full output: "_s + logPath);
    }
    return out.join(u'\n');
}

}
