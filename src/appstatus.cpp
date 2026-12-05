#include "appstatus.h"
#include "plasmallm-build.h" // made on each build, in the build folder

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
QDateTime s_startedAt;
QString s_startCommit;
// Files listed per kind before "and N more".
constexpr int FilesListed = 8;

// git in the source folder; empty when it fails.
QString git(const QStringList &args)
{
    const QString source = AppStatus::sourceDir();
    if (source.isEmpty() || QStandardPaths::findExecutable(u"git"_s).isEmpty()) {
        return {};
    }
    QProcess process;
    process.setWorkingDirectory(source);
    process.start(u"git"_s, args);
    if (!process.waitForFinished(3000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        process.kill();
        return {};
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

QString home(const QString &path)
{
    const QString h = QDir::homePath();
    return path.startsWith(h + u'/') ? u"~"_s + path.mid(h.size()) : path;
}

QString clock(const QDateTime &when)
{
    return QLocale().toString(when.time(), QLocale::ShortFormat);
}

QString listed(const QStringList &files)
{
    QStringList shown = files.mid(0, FilesListed);
    QString text = shown.join(u", "_s);
    if (files.size() > FilesListed) {
        text += u" and %1 more"_s.arg(files.size() - FilesListed);
    }
    return text;
}

// The newest of the app and the backend's library: when the running code was built.
QDateTime builtAt()
{
    QDateTime newest = QFileInfo(QCoreApplication::applicationFilePath()).lastModified();
    QDirIterator it(QCoreApplication::applicationDirPath(), {u"*.so"_s, u"*.dll"_s, u"*.dylib"_s}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QDateTime modified = it.nextFileInfo().lastModified();
        if (modified > newest) {
            newest = modified;
        }
    }
    return newest;
}
}

namespace AppStatus
{
QString buildDir()
{
    const QString dir = QDir(QCoreApplication::applicationDirPath() + u"/.."_s).absolutePath();
    return QFileInfo::exists(dir + u"/CMakeCache.txt"_s) ? dir : QString();
}

QString sourceDir()
{
    static QString source;
    static bool looked = false;
    if (!looked) {
        looked = true;
        QFile cache(buildDir() + u"/CMakeCache.txt"_s);
        if (!buildDir().isEmpty() && cache.open(QIODevice::ReadOnly)) {
            static const QRegularExpression home(u"^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$"_s, QRegularExpression::MultilineOption);
            const QRegularExpressionMatch match = home.match(QString::fromUtf8(cache.readAll()));
            if (match.hasMatch() && QFileInfo(match.captured(1).trimmed()).isDir()) {
                source = match.captured(1).trimmed();
            }
        }
    }
    return source;
}

void noteStart()
{
    if (s_startedAt.isValid()) {
        return;
    }
    s_startedAt = QDateTime::currentDateTime();
    s_startCommit = git({u"rev-parse"_s, u"--short"_s, u"HEAD"_s});
}

QString buildNumber()
{
    return QStringLiteral(PLASMALLM_BUILD);
}

QString version()
{
    return QStringLiteral(PLASMALLM_VERSION);
}

QString versionText()
{
    return u"%1, build %2"_s.arg(version(), buildNumber());
}

QString describe(int companionProtocol)
{
    const QString source = sourceDir();
    if (source.isEmpty()) {
        return u"This Plasma LLM doesn't run from a CMake build folder, so there is no source to compare it with."_s;
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime built = builtAt();
    const qint64 minutes = s_startedAt.secsTo(now) / 60;
    QStringList lines;
    QString running = u"Plasma LLM %1, running since %2 (%3), built at %4"_s.arg(versionText(),
                                                                                 clock(s_startedAt),
                                                                                 minutes < 1 ? u"under a minute"_s : u"%1 min"_s.arg(minutes),
                                                                                 built.date() == now.date() ? clock(built) : QLocale().toString(built, QLocale::ShortFormat));
    // The commit it was built from, as the build number has it; else the
    // one checked out when it started (which a commit made after the build
    // and before the start would get wrong).
    const QString number = buildNumber();
    const QString runningCommit = number.startsWith(u'b') ? number.section(u' ', 1) : s_startCommit;
    if (!number.startsWith(u'b') && !s_startCommit.isEmpty()) {
        running += u", from commit %1"_s.arg(s_startCommit);
    }
    lines.append(running + u". Companion protocol %1."_s.arg(companionProtocol));

    const QString head = git({u"rev-parse"_s, u"--short"_s, u"HEAD"_s});
    QString state = u"Source folder %1: "_s.arg(home(source));
    if (head.isEmpty()) {
        state += u"not a git repository (or git failed)."_s;
    } else {
        if (runningCommit.isEmpty() || head == runningCommit) {
            state += u"at %1, the same commit"_s.arg(head);
        } else {
            const QString log = git({u"log"_s, u"--oneline"_s, u"-10"_s, runningCommit + u".."_s + head});
            const int count = log.isEmpty() ? 0 : int(log.count(u'\n')) + 1;
            state += u"%1 new commit%2 since: %3"_s.arg(count).arg(count == 1 ? QString() : u"s"_s, log.split(u'\n').join(u"; "_s));
        }
        const QString status = git({u"status"_s, u"--porcelain"_s});
        const int changed = status.isEmpty() ? 0 : int(status.count(u'\n')) + 1;
        state += changed == 0 ? u"; nothing uncommitted."_s : u"; %1 file%2 with uncommitted changes."_s.arg(changed).arg(changed == 1 ? QString() : u"s"_s);
    }
    lines.append(state);

    // Files changed since the start: QML is read at start; C++ is built.
    QStringList qml;
    QStringList unbuilt;
    QStringList builtNotRunning;
    for (const QString &top : {u"package"_s, u"preview"_s, u"src"_s, u"3rdparty"_s}) {
        QDirIterator it(source + u'/' + top, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QFileInfo file = it.nextFileInfo();
            if (file.lastModified() <= s_startedAt) {
                continue;
            }
            const QString suffix = file.suffix().toLower();
            const QString relative = QDir(source).relativeFilePath(file.absoluteFilePath());
            const bool loadedAtStart = (top == u"package"_s || top == u"preview"_s) && (suffix == u"qml"_s || suffix == u"js"_s);
            const bool compiled = suffix == u"cpp"_s || suffix == u"h"_s || suffix == u"qml"_s || suffix == u"js"_s || file.fileName() == u"CMakeLists.txt"_s;
            if (loadedAtStart) {
                qml.append(relative);
            } else if (compiled) {
                (file.lastModified() > built ? unbuilt : builtNotRunning).append(relative);
            }
        }
    }
    const bool newerBuild = built > s_startedAt;
    if (qml.isEmpty() && unbuilt.isEmpty() && builtNotRunning.isEmpty() && !newerBuild) {
        lines.append(u"Nothing changed since it started: a restart would change nothing."_s);
    } else {
        lines.append(u"A restart would pick up:"_s);
        if (!qml.isEmpty()) {
            lines.append(u"- QML and JavaScript changed since the start (a restart is enough): "_s + listed(qml));
        }
        if (!unbuilt.isEmpty()) {
            lines.append(u"- C++ and build files changed since the last build (needs a rebuild; restart_app does both): "_s + listed(unbuilt));
        }
        if (!builtNotRunning.isEmpty() || newerBuild) {
            lines.append(u"- A build newer than the running app (restart_app with rebuild: false runs it)"_s
                         + (builtNotRunning.isEmpty() ? QString() : u", with "_s + listed(builtNotRunning)));
        }
    }
    return lines.join(u'\n');
}
}
