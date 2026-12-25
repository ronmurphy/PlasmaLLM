#include "commitcopy.h"

#include "worktrees.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace Git
{

namespace
{
constexpr int QuickMs = 3000;
// Writing a big project's files out can take a while.
constexpr int CopyMs = 5 * 60 * 1000;

struct Ran {
    bool finished = false;
    int exitCode = -1;
    QString output;
    QString error;

    bool ok() const
    {
        return finished && exitCode == 0;
    }
};

Ran run(const QString &folder, const QStringList &arguments, int timeoutMs)
{
    // The repository's hooks are for the user's own checkouts, and a file
    // watcher isn't worth starting for a copy.
    QStringList all{u"-C"_s, folder, u"-c"_s, QString(u"core.hooksPath="_s + QProcess::nullDevice()), u"-c"_s, u"core.fsmonitor=false"_s};
    all += arguments;
    QProcess git;
    git.setStandardInputFile(QProcess::nullDevice());
    git.start(u"git"_s, all);
    Ran ran;
    if (!git.waitForFinished(timeoutMs)) {
        git.kill();
        git.waitForFinished(1000);
        ran.error = git.error() == QProcess::FailedToStart ? u"git can't be run"_s : u"git took too long"_s;
        return ran;
    }
    ran.finished = git.exitStatus() == QProcess::NormalExit;
    ran.exitCode = git.exitCode();
    ran.output = QString::fromUtf8(git.readAllStandardOutput()).trimmed();
    ran.error = QString::fromUtf8(git.readAllStandardError()).trimmed();
    return ran;
}

QString full(const QString &path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(QDir(path).absolutePath()) : canonical;
}
}

QString commitNamed(const QString &folder, const QString &name, QString *why)
{
    const auto refuse = [why](const QString &text) {
        if (why) {
            *why = text;
        }
        return QString();
    };
    if (!placeOf(folder).inGit()) {
        return refuse(u"This folder isn't in a git repository, so there is no commit to compare with."_s);
    }
    // A name starting with a dash would be read as an option by some of git.
    if (name.isEmpty() || name.startsWith(u'-')) {
        return refuse(u"\"%1\" isn't a commit's name."_s.arg(name));
    }
    const Ran ran = run(folder, {u"rev-parse"_s, u"--verify"_s, u"--quiet"_s, u"--short"_s, QString(name + u"^{commit}"_s)}, QuickMs);
    if (!ran.ok() || ran.output.isEmpty()) {
        return refuse(u"There is no commit \"%1\" here."_s.arg(name));
    }
    return ran.output;
}

std::optional<QStringList> changedSince(const QString &folder, const QString &commit)
{
    const Ran changed = run(folder, {u"diff"_s, u"--name-only"_s, u"-z"_s, commit, u"--"_s}, QuickMs);
    const Ran added = run(folder, {u"ls-files"_s, u"-z"_s, u"--full-name"_s, u"--others"_s, u"--exclude-standard"_s, u"--"_s, u":/"_s}, QuickMs);
    if (!changed.ok() || !added.ok()) {
        return {};
    }
    return changed.output.split(u'\0', Qt::SkipEmptyParts) + added.output.split(u'\0', Qt::SkipEmptyParts);
}

CommitCopy copyAt(const QString &folder, const QString &commit, const QString &at)
{
    const Place project = placeOf(folder);
    if (!project.inGit()) {
        return {QString(), u"the project isn't in a git repository"_s, false};
    }
    if (QFileInfo::exists(at)) {
        const Place place = placeOf(at);
        if (full(place.top) == full(at) && place.repository == project.repository) {
            // -ff: a repository a run made inside goes too; without -x, what
            // git ignores stays, as that is what makes the next build quick.
            if (run(at, {u"checkout"_s, u"--quiet"_s, u"--detach"_s, u"--force"_s, commit}, CopyMs).ok()
                && run(at, {u"clean"_s, u"-ffdq"_s}, CopyMs).ok()) {
                return {full(at), QString(), false};
            }
        }
        // Another repository's, or one a stopped git left half done.
        if (!removeCopy(at)) {
            return {QString(), u"%1 is in the way"_s.arg(shortPath(at)), false};
        }
    }
    QDir().mkpath(QFileInfo(at).absolutePath());
    // --force: also when git still lists one there whose folder was deleted.
    const Ran added = run(folder, {u"worktree"_s, u"add"_s, u"--quiet"_s, u"--force"_s, u"--detach"_s, at, commit}, CopyMs);
    if (!added.ok()) {
        removeCopy(at);
        return {QString(), u"git couldn't make a copy of %1: %2"_s.arg(commit, added.error.section(u'\n', -1)), false};
    }
    return {full(at), QString(), true};
}

bool removeCopy(const QString &at)
{
    const QFileInfo info(at);
    if (!info.exists()) {
        return true;
    }
    // A worktree that was added has a `.git` file; a repository, a folder.
    if (!info.isDir() || info.isSymLink() || !QFileInfo(QDir(at).filePath(u".git"_s)).isFile()) {
        return false;
    }
    if (run(at, {u"worktree"_s, u"remove"_s, u"--force"_s, u"--force"_s, full(at)}, CopyMs).ok() && !QFileInfo::exists(at)) {
        return true;
    }
    // Its repository is gone or moved: only the files are left to remove.
    return QDir(at).removeRecursively();
}

QString copiesFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm/tests"_s;
}

bool isCommitCopy(const QString &path)
{
    return full(path).startsWith(full(copiesFolder()) + u'/');
}

}
