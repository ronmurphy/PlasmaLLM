#include "testsetups.h"

#include "git/worktrees.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
// A run's whole output is worth looking at for a while, not for ever.
constexpr qsizetype LogsKept = 10;

QJsonObject load(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool save(const QString &path, const QJsonObject &object)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << u"Could not open %1 for writing: %2"_s.arg(path, file.errorString());
        return false;
    }
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner); // commands and output can hold secrets
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        qWarning().noquote() << u"Could not save %1: %2"_s.arg(path, file.errorString());
        return false;
    }
    return true;
}

QString resolved(const QString &folder)
{
    const QString real = QFileInfo(folder).canonicalFilePath();
    return real.isEmpty() ? QDir::cleanPath(folder) : real;
}

// Where a folder's results are: its name, to find it by hand, and a hash of
// its path, as two projects can share a name.
QString resultsDir(const QString &folder)
{
    const QString path = resolved(folder);
    const QByteArray hash = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex().left(8);
    return u"%1/plasmallm/tests/%2-%3"_s.arg(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation),
                                              QFileInfo(path).fileName(),
                                              QString::fromLatin1(hash));
}
}

TestSetups::TestSetups(QObject *parent)
    : QObject(parent)
{
    connect(notifier(), &TestSetups::changed, this, &TestSetups::changed);
}

TestSetups::TestSetups(NotifierTag)
{
}

// Every TestSetups in the window (each tab's, the settings') hears of a change.
TestSetups *TestSetups::notifier()
{
    static TestSetups instance{NotifierTag{}};
    return &instance;
}

QString TestSetups::filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/test-setups.json"_s;
}

QString TestSetups::keyFor(const QString &folder)
{
    const QString path = resolved(folder);
    const Git::Place place = Git::placeOf(path);
    // A worktree added to a repository: its `.git` folder is the main one's.
    if (!place.inGit() || !place.repository.endsWith(u"/.git"_s)) {
        return path;
    }
    const QString main = place.repository.chopped(5);
    const QString inside = QDir(resolved(place.top)).relativeFilePath(path);
    return inside == u"."_s || inside.startsWith(u"../"_s) ? main : QDir(main).filePath(inside);
}

std::optional<TestRun::Setup> TestSetups::setupFor(const QString &folder)
{
    const QJsonObject entry = load(filePath()).value(keyFor(folder)).toObject();
    const QJsonObject setup = entry.value(u"setup").toObject();
    if (setup.isEmpty()) {
        return {};
    }
    TestRun::Setup found = TestRun::Setup::fromJson(setup);
    // Edited by hand into something that can't run, or an older format.
    return TestRun::problem(found).isEmpty() ? std::optional(found) : std::nullopt;
}

void TestSetups::approve(const QString &folder, const TestRun::Setup &setup)
{
    QJsonObject all = load(filePath());
    all.insert(keyFor(folder),
               QJsonObject{{u"setup"_s, setup.toJson()}, {u"approvedAt"_s, QDateTime::currentDateTime().toString(Qt::ISODate)}});
    save(filePath(), all);
    Q_EMIT notifier()->changed();
}

bool TestSetups::forget(const QString &folder)
{
    QJsonObject all = load(filePath());
    const QString key = keyFor(folder);
    if (!all.contains(key)) {
        return false;
    }
    all.remove(key);
    save(filePath(), all);
    Q_EMIT notifier()->changed();
    return true;
}

QString TestSetups::commandText(const QString &program, const QStringList &arguments)
{
    const auto quoted = [](const QString &word) {
        const bool plain = !word.isEmpty() && std::all_of(word.cbegin(), word.cend(), [](QChar c) {
            return c.isLetterOrNumber() || u"_-./:=@%+,{}"_s.contains(c);
        });
        return plain ? word : QString(u'\'' + QString(word).replace(u"'"_s, u"'\\''"_s) + u'\'');
    };
    QStringList words{quoted(program)};
    for (const QString &argument : arguments) {
        words.append(quoted(argument));
    }
    return words.join(u' ');
}

QString TestSetups::describe(const TestRun::Setup &setup)
{
    QStringList lines;
    if (!setup.buildProgram.isEmpty()) {
        lines << u"# First, the build"_s << commandText(setup.buildProgram, setup.buildArguments);
    }
    lines << u"# All the tests"_s << commandText(setup.program, setup.arguments);
    if (!setup.onlyArguments.isEmpty()) {
        lines << u"# Some of them, by name"_s << commandText(setup.program, setup.onlyArguments);
    }
    return lines.join(u'\n');
}

TestSetups::Last TestSetups::last(const QString &folder)
{
    const QJsonObject json = load(resultsDir(folder) + u"/last.json"_s);
    Last last;
    last.finishedAt = QDateTime::fromString(json.value(u"finishedAt").toString(), Qt::ISODate);
    last.report = json.value(u"report").toString();
    if (json.value(u"known").isObject()) {
        last.known = TestRun::Result::fromJson(json.value(u"known").toObject());
    }
    return last;
}

void TestSetups::setLast(const QString &folder, const Last &last)
{
    QJsonObject json{{u"folder"_s, resolved(folder)}, {u"finishedAt"_s, last.finishedAt.toString(Qt::ISODate)}, {u"report"_s, last.report}};
    if (last.known) {
        json.insert(u"known"_s, last.known->toJson());
    }
    save(resultsDir(folder) + u"/last.json"_s, json);
}

QString TestSetups::newLog(const QString &folder)
{
    QDir dir(resultsDir(folder));
    dir.mkpath(u"."_s);
    // Named by the time, so by name is oldest first; room for the new one.
    QStringList logs = dir.entryList({u"*.log"_s}, QDir::Files, QDir::Name);
    while (logs.size() >= LogsKept) {
        dir.remove(logs.takeFirst());
    }
    return dir.filePath(QDateTime::currentDateTime().toString(u"yyyy-MM-dd_HH-mm-ss-zzz"_s) + u".log"_s);
}

QVariantList TestSetups::setups() const
{
    QVariantList out;
    const QJsonObject all = load(filePath());
    for (auto it = all.begin(); it != all.end(); ++it) {
        const TestRun::Setup setup = TestRun::Setup::fromJson(it.value().toObject().value(u"setup").toObject());
        out.append(QVariantMap{
            {u"key"_s, it.key()},
            {u"folder"_s, it.key()},
            {u"command"_s, commandText(setup.program, setup.arguments)},
            {u"all"_s, describe(setup)},
        });
    }
    return out;
}

void TestSetups::remove(const QString &key)
{
    QJsonObject all = load(filePath());
    if (all.contains(key)) {
        all.remove(key);
        save(filePath(), all);
        Q_EMIT notifier()->changed();
    }
}
