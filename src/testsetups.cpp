#include "testsetups.h"

#include "git/commitcopy.h"
#include "git/worktrees.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMutex>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace
{
// A run's whole output is worth looking at for a while, not for ever.
constexpr qsizetype LogsKept = 10;
constexpr int CopyKeptDays = 28;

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
    return u"%1/%2-%3"_s.arg(Git::copiesFolder(), QFileInfo(path).fileName(), QString::fromLatin1(hash));
}

// The copy of a commit is in here, with what's known of it (info.json).
QString copyDir(const QString &key)
{
    return resultsDir(key) + u"/base"_s;
}

// One at a time makes, moves or removes a copy: two tabs can share one.
QMutex copyMutex;

// Off the window's thread, with the mutex held.
void removeCopies(const QString &dir)
{
    for (const QFileInfo &copy : QDir(dir).entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
        if (!Git::removeCopy(copy.filePath())) {
            qWarning().noquote() << u"Could not remove the copy in %1"_s.arg(copy.filePath());
            return;
        }
    }
    QFile::remove(dir + u"/info.json"_s);
    QDir().rmdir(dir);
}

// What a prepare command's work depends on: the command, and the files the
// setup names for it, as they are in the copy.
QString prepareKey(const TestRun::Setup &setup, const QString &folder)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const QString &word : QStringList{setup.prepareProgram} + setup.prepareArguments) {
        hash.addData(word.toUtf8().append('\0'));
    }
    for (const QString &name : setup.prepareWhen) {
        QFile file(QDir(folder).filePath(name));
        hash.addData(name.toUtf8().append('\0'));
        if (file.open(QIODevice::ReadOnly)) {
            hash.addData(&file);
        }
        hash.addData(QByteArrayView("\0", 1));
    }
    return QString::fromLatin1(hash.result().toHex());
}
}

static void dropCopy(const QString &key)
{
    QThreadPool::globalInstance()->start([dir = copyDir(key)] {
        const QMutexLocker lock(&copyMutex);
        removeCopies(dir);
    });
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

QString TestSetups::baseFor(const QString &tabFolder, QString *why)
{
    const QJsonObject all = load(filePath());
    if (all.contains(keyFor(tabFolder))) {
        return tabFolder;
    }
    const QString tab = resolved(tabFolder) + u'/';
    QStringList inside;
    for (const QString &key : all.keys()) {
        if (key.startsWith(tab) && QFileInfo(key).isDir()) {
            inside.append(key.mid(tab.size()));
        }
    }
    if (inside.size() > 1) {
        if (why) {
            *why = u"Several folders in this project have a test command: %1. Keep one: test_setup with `folder` and `remove`."_s.arg(inside.join(u", "_s));
        }
        return {};
    }
    return inside.isEmpty() ? tabFolder : QDir(tabFolder).filePath(inside.constFirst());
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
    dropCopy(key);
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
    if (!setup.prepareProgram.isEmpty()) {
        lines << u"# To get a separate copy of an older commit ready"_s << commandText(setup.prepareProgram, setup.prepareArguments);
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

TestSetups::Copy TestSetups::copyFor(const QString &folder)
{
    const QString key = keyFor(folder);
    const QString path = resolved(folder);
    const Git::Place place = Git::placeOf(path);
    const QString inside = place.inGit() ? QDir(resolved(place.top)).relativeFilePath(path) : u"."_s;
    // Named as the project is, as some runners print their folder's name.
    const QString main = inside == u"."_s ? key : key.chopped(inside.size() + 1);
    const QString top = QDir(copyDir(key)).filePath(QFileInfo(main).fileName());
    return {top, inside == u"."_s ? top : QDir(top).filePath(inside)};
}

QString TestSetups::whyNotInCopy(const QString &folder, const TestRun::Setup &setup)
{
    const QStringList words = QStringList{setup.program, setup.buildProgram, setup.prepareProgram} + setup.arguments + setup.onlyArguments
        + setup.buildArguments + setup.prepareArguments;
    for (const QString &path : {QDir::cleanPath(folder), resolved(folder), Git::placeOf(folder).top, keyFor(folder)}) {
        // Not a folder beside it whose name only starts the same.
        const QRegularExpression named(QRegularExpression::escape(path) + u"(?![\\w.-])"_s);
        if (!path.isEmpty() && std::any_of(words.cbegin(), words.cend(), [&named](const QString &word) {
                return word.contains(named);
            })) {
            return u"the test command names the project's folder by its full path, so it would test the code here instead"_s;
        }
    }
    return {};
}

TestSetups::CopyMade TestSetups::makeCopy(const QString &folder, const QString &commit, const TestRun::Setup &setup)
{
    const QMutexLocker lock(&copyMutex);
    const Copy at = copyFor(folder);
    const Git::CommitCopy copy = Git::copyAt(folder, commit, at.top);
    if (copy.top.isEmpty()) {
        return {copy.error, false, false};
    }
    const QString infoPath = QFileInfo(at.top).path() + u"/info.json"_s;
    QJsonObject info = load(infoPath);
    info.insert(u"project"_s, keyFor(folder));
    info.insert(u"commit"_s, commit);
    info.insert(u"usedAt"_s, QDateTime::currentDateTime().toString(Qt::ISODate));
    CopyMade made{QString(), copy.fresh, false};
    if (!QFileInfo(at.folder).isDir()) {
        made.error = u"this folder isn't in that commit"_s;
    } else if (!setup.prepareProgram.isEmpty()) {
        const QString key = prepareKey(setup, at.folder);
        made.prepare = copy.fresh || info.value(u"prepared").toString() != key;
        if (made.prepare) {
            info.remove(u"prepared"_s); // until it's done
            info.insert(u"preparing"_s, key);
        }
    }
    save(infoPath, info);
    return made;
}

void TestSetups::copyUsed(const QString &folder, bool prepared)
{
    // Its size takes a while to add up: a build is many files.
    QThreadPool::globalInstance()->start([dir = QFileInfo(copyFor(folder).top).path(), prepared] {
        const QMutexLocker lock(&copyMutex);
        const QString infoPath = dir + u"/info.json"_s;
        QJsonObject info = load(infoPath);
        if (info.isEmpty()) {
            return; // removed meanwhile
        }
        if (const QString key = info.take(u"preparing"_s).toString(); prepared && !key.isEmpty()) {
            info.insert(u"prepared"_s, key);
        }
        qint64 bytes = 0;
        QDirIterator files(dir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            bytes += files.nextFileInfo().size();
        }
        info.insert(u"bytes"_s, bytes);
        save(infoPath, info);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [] {
                Q_EMIT notifier()->changed();
            },
            Qt::QueuedConnection);
    });
}

void TestSetups::sweepCopies()
{
    QThreadPool::globalInstance()->start([] {
        const QMutexLocker lock(&copyMutex);
        const QDateTime oldest = QDateTime::currentDateTime().addDays(-CopyKeptDays);
        for (const QFileInfo &results : QDir(Git::copiesFolder()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString dir = results.filePath() + u"/base"_s;
            const QDateTime used = QDateTime::fromString(load(dir + u"/info.json"_s).value(u"usedAt").toString(), Qt::ISODate);
            if (used.isValid() && used < oldest) {
                removeCopies(dir);
            }
        }
    });
}

QVariantList TestSetups::setups() const
{
    QVariantList out;
    const QJsonObject all = load(filePath());
    for (auto it = all.begin(); it != all.end(); ++it) {
        const TestRun::Setup setup = TestRun::Setup::fromJson(it.value().toObject().value(u"setup").toObject());
        const qint64 bytes = load(copyDir(it.key()) + u"/info.json"_s).value(u"bytes").toInteger();
        out.append(QVariantMap{
            {u"key"_s, it.key()},
            {u"folder"_s, it.key()},
            {u"command"_s, commandText(setup.program, setup.arguments)},
            {u"all"_s, describe(setup)},
            {u"copySize"_s, bytes > 0 ? QLocale().formattedDataSize(bytes) : QString()},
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
        dropCopy(key);
        Q_EMIT notifier()->changed();
    }
}
