#include "worktrees.h"

#include "commitcopy.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStringList>

using namespace Qt::StringLiterals;

namespace Git
{

// `path` in full, symbolic links followed when it exists.
static QString full(const QString &path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(QDir(path).absolutePath()) : canonical;
}

static bool samePath(const QString &a, const QString &b)
{
    return !a.isEmpty() && !b.isEmpty() && full(a) == full(b);
}

// Whether `path` is `folder` or inside it.
static bool inside(const QString &path, const QString &folder)
{
    const QString p = full(path);
    const QString f = full(folder);
    return p == f || p.startsWith(f.endsWith(u'/') ? f : QString(f + u'/'));
}

// `path` from ~ or from `from`, in full.
static QString resolved(const QString &path, const QString &from)
{
    QString p = path;
    if (p == u"~"_s) {
        p = QDir::homePath();
    } else if (p.startsWith(u"~/"_s)) {
        p = QString(QDir::homePath() + p.mid(1));
    }
    return QDir::cleanPath(QDir::isAbsolutePath(p) ? p : QDir(from).filePath(p));
}

static QString firstLine(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readLine(4096)).trimmed();
}

Place placeOf(const QString &path)
{
    if (path.isEmpty()) {
        return Place();
    }
    // The nearest folder that exists.
    QString folder = QDir::cleanPath(QDir(path).absolutePath());
    while (!QFileInfo(folder).isDir()) {
        const QString up = QFileInfo(folder).absolutePath();
        if (up == folder) {
            return Place();
        }
        folder = up;
    }
    while (true) {
        const QString dotGit = QDir(folder).filePath(u".git"_s);
        const QFileInfo git(dotGit);
        if (git.isDir()) {
            // The repository's own folder.
            Place place;
            place.top = folder;
            place.gitDir = full(dotGit);
            place.repository = place.gitDir;
            return place;
        }
        if (git.isFile()) {
            // A worktree added, or a submodule: "gitdir: <its git folder>".
            // A worktree's git folder names the repository's in `commondir`;
            // a submodule's is a repository of its own.
            const QString line = firstLine(dotGit);
            if (!line.startsWith(u"gitdir:"_s)) {
                return Place();
            }
            QString dir = line.mid(7).trimmed();
            if (QDir::isRelativePath(dir)) {
                dir = QDir(folder).filePath(dir);
            }
            if (!QFileInfo(dir).isDir()) {
                return Place();
            }
            Place place;
            place.top = folder;
            place.gitDir = full(dir);
            const QString common = firstLine(QDir(place.gitDir).filePath(u"commondir"_s));
            place.repository = common.isEmpty() ? place.gitDir : full(QDir::isRelativePath(common) ? QDir(place.gitDir).filePath(common) : common);
            return place;
        }
        const QString up = QFileInfo(folder).absolutePath();
        if (up == folder) {
            return Place();
        }
        folder = up;
    }
}

QString checkedOut(const Place &place)
{
    if (place.gitDir.isEmpty()) {
        return QString();
    }
    const QString head = firstLine(QDir(place.gitDir).filePath(u"HEAD"_s));
    if (head.startsWith(u"ref:"_s)) {
        const QString ref = head.mid(4).trimmed();
        return ref.startsWith(u"refs/heads/"_s) ? QString(u"branch "_s + ref.mid(11)) : QString(u"on "_s + ref);
    }
    if (head.size() >= 7) {
        return u"detached at "_s + head.left(7);
    }
    return QString();
}

QString Worktree::checkedOut() const
{
    if (!branch.isEmpty()) {
        return u"branch "_s + branch;
    }
    if (!head.isEmpty()) {
        return u"detached at "_s + head.left(7);
    }
    return bare ? u"bare"_s : QString();
}

QList<Worktree> parseWorktrees(const QByteArray &porcelain)
{
    // One line per field, each ended by a NUL, and an empty one after each
    // worktree.
    QList<Worktree> list;
    Worktree current;
    bool open = false;
    const auto close = [&]() {
        if (open) {
            list.append(current);
        }
        current = Worktree();
        open = false;
    };
    for (const QByteArray &field : porcelain.split('\0')) {
        if (field.isEmpty()) {
            close();
            continue;
        }
        const QString line = QString::fromUtf8(field);
        if (line.startsWith(u"worktree "_s)) {
            close();
            current.path = QDir::cleanPath(line.mid(9));
            open = true;
        } else if (!open) {
            continue;
        } else if (line.startsWith(u"HEAD "_s)) {
            const QString hash = line.mid(5).trimmed();
            // All zeros: no commit yet.
            current.head = hash.count(u'0') == hash.size() ? QString() : hash;
        } else if (line.startsWith(u"branch "_s)) {
            const QString ref = line.mid(7).trimmed();
            current.branch = ref.startsWith(u"refs/heads/"_s) ? ref.mid(11) : ref;
        } else if (line == u"bare"_s) {
            current.bare = true;
        } else if (line == u"prunable"_s || line.startsWith(u"prunable "_s)) {
            current.prunable = true;
        }
    }
    close();
    if (!list.isEmpty()) {
        list.first().main = true;
    }
    return list;
}

QList<Worktree> worktrees(const QString &folder)
{
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        return {};
    }
    QProcess git;
    git.start(u"git"_s, {u"-C"_s, folder, u"worktree"_s, u"list"_s, u"--porcelain"_s, u"-z"_s});
    if (!git.waitForFinished(5000)) {
        git.kill();
        git.waitForFinished(1000);
        return {};
    }
    if (git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) {
        return {};
    }
    QList<Worktree> list = parseWorktrees(git.readAllStandardOutput());
    // The app's own copies, to test a commit in: nobody works there.
    list.removeIf([](const Worktree &worktree) {
        return isCommitCopy(worktree.path);
    });
    return list;
}

QString shortPath(const QString &path)
{
    const QString home = QDir::homePath();
    if (path == home) {
        return u"~"_s;
    }
    if (path.startsWith(QString(home + u'/'))) {
        return QString(u'~' + path.mid(home.size()));
    }
    return path;
}

// "~/Documents/app-coop (branch coop-save)".
static QString described(const Worktree &worktree)
{
    const QString what = worktree.prunable ? u"its folder gone"_s : worktree.checkedOut();
    return what.isEmpty() ? shortPath(worktree.path) : u"%1 (%2)"_s.arg(shortPath(worktree.path), what);
}

// "~/a (branch main), ~/a-coop (branch coop-save)", at most 8.
static QString listed(const QList<const Worktree *> &list)
{
    QStringList parts;
    for (const Worktree *worktree : list) {
        if (parts.size() == 8) {
            parts.append(u"and %1 more"_s.arg(list.size() - 8));
            break;
        }
        parts.append(described(*worktree));
    }
    return parts.join(u", "_s);
}

// In the worktree `place` is in, the folder matching the tab's: the tab's
// own when it's the tab's worktree, else the same folder in it (the tab on
// `app/client` reads `app-coop/client`), else its top.
static QString matching(const QString &tabFolder, const Place &tab, const Place &place)
{
    if (samePath(place.top, tab.top)) {
        return tabFolder;
    }
    const QString tabFull = full(tabFolder);
    const QString topFull = full(tab.top);
    if (tabFull.startsWith(QString(topFull + u'/'))) {
        const QString same = QDir(place.top).filePath(tabFull.mid(topFull.size() + 1));
        if (QFileInfo(same).isDir()) {
            return QDir::cleanPath(same);
        }
    }
    return place.top;
}

Picked pickFolder(const QString &tabFolder, const QString &argument, const QString &path, const QString &following, const QString &elsewhere)
{
    Picked picked;
    picked.folder = tabFolder;
    const Place tab = placeOf(tabFolder);
    const auto ours = [&tab](const Place &place) {
        return tab.inGit() && place.inGit() && place.repository == tab.repository;
    };
    const auto refuse = [&picked](const QString &why) {
        picked.folder.clear();
        picked.error = why;
        return picked;
    };

    QString chosen;
    Place chosenPlace;
    bool byDefault = false;
    const QString wanted = argument.trimmed();
    const QString asked = path.trimmed();
    if (!wanted.isEmpty()) {
        if (!tab.inGit()) {
            return refuse(u"This project's folder isn't in a git repository, so it has no worktrees: leave worktree out."_s);
        }
        const QList<Worktree> list = worktrees(tabFolder);
        QList<const Worktree *> usable;
        for (const Worktree &worktree : list) {
            if (!worktree.bare) {
                usable.append(&worktree);
            }
        }
        const QString theirs = usable.isEmpty() ? QString() : u" Its worktrees: %1."_s.arg(listed(usable));
        if (wanted.startsWith(u'/') || wanted.startsWith(u'~') || wanted.contains(u'/')) {
            // A folder: a worktree's, or one inside it.
            const QString target = resolved(wanted, tabFolder);
            const Place place = placeOf(target);
            if (!QFileInfo(target).isDir() || !ours(place)) {
                return refuse(u"%1 isn't a folder in a worktree of this project.%2"_s.arg(shortPath(target), theirs));
            }
            chosen = target;
            chosenPlace = place;
        } else {
            // A branch, else a worktree's folder name (when only one has it).
            const Worktree *found = nullptr;
            for (const Worktree *worktree : std::as_const(usable)) {
                if (worktree->branch == wanted) {
                    found = worktree;
                    break;
                }
            }
            if (!found) {
                int named = 0;
                for (const Worktree *worktree : std::as_const(usable)) {
                    if (QFileInfo(worktree->path).fileName() == wanted) {
                        found = worktree;
                        ++named;
                    }
                }
                if (named > 1) {
                    return refuse(u"More than one worktree's folder is named \"%1\": give its path.%2"_s.arg(wanted, theirs));
                }
            }
            if (!found) {
                return refuse(u"No worktree of this project is \"%1\" (a branch, or a worktree's folder).%2"_s.arg(wanted, theirs));
            }
            if (found->prunable || !QFileInfo(found->path).isDir()) {
                return refuse(u"The worktree %1 is listed by git, but its folder is gone (git worktree prune forgets it)."_s.arg(shortPath(found->path)));
            }
            chosenPlace = placeOf(found->path);
            if (!ours(chosenPlace)) {
                return refuse(u"The worktree %1 can't be read.%2"_s.arg(shortPath(found->path), theirs));
            }
            chosen = matching(tabFolder, tab, chosenPlace);
        }
    } else if (asked.startsWith(u'/') || asked.startsWith(u"~/"_s)) {
        // The file asked about says which.
        const Place place = placeOf(resolved(asked, tabFolder));
        if (ours(place)) {
            chosenPlace = place;
            chosen = matching(tabFolder, tab, place);
        }
    } else if (!following.isEmpty()) {
        const Place place = placeOf(following);
        if (ours(place)) {
            chosenPlace = place;
            chosen = matching(tabFolder, tab, place);
            byDefault = true;
        }
    }
    if (!chosen.isEmpty()) {
        picked.folder = chosen;
    }
    const bool defaulted = wanted.isEmpty() && !(asked.startsWith(u'/') || asked.startsWith(u"~/"_s));
    QStringList note;
    if (!samePath(picked.folder, tabFolder)) {
        const QString what = checkedOut(chosenPlace);
        QString line = what.isEmpty() ? u"From the worktree %1"_s.arg(shortPath(picked.folder))
                                      : u"From the worktree %1 (%2)"_s.arg(shortPath(picked.folder), what);
        if (byDefault) {
            line += u", where you've been working; the worktree argument picks another"_s;
        }
        note.append(line + u'.');
    }
    if (defaulted && !elsewhere.isEmpty()) {
        note.append(note.isEmpty() ? u"You last edited in %1, which isn't this project or one of its worktrees: this is from %2."_s.arg(
                        shortPath(elsewhere), shortPath(picked.folder))
                                   : u"You last edited in %1, which isn't this project or one of its worktrees."_s.arg(shortPath(elsewhere)));
    }
    picked.note = note.join(u' ');
    return picked;
}

QString otherWorktrees(const QString &tabFolder, const QString &folder)
{
    const Place here = placeOf(folder);
    if (!here.inGit()) {
        return QString();
    }
    const QList<Worktree> list = worktrees(tabFolder);
    QList<const Worktree *> others;
    for (const Worktree &worktree : list) {
        if (!worktree.bare && !worktree.prunable && !samePath(worktree.path, here.top)) {
            others.append(&worktree);
        }
    }
    if (others.isEmpty()) {
        return QString();
    }
    const QString what = checkedOut(here);
    const QString read = what.isEmpty() ? u"This is %1."_s.arg(shortPath(folder)) : u"This is %1 (%2)."_s.arg(shortPath(folder), what);
    return others.size() == 1 ? u"%1 The project has another worktree, %2: the worktree argument reads it."_s.arg(read, listed(others))
                              : u"%1 The project has %2 other worktrees, %3: the worktree argument reads one."_s.arg(
                                    read, QString::number(others.size()), listed(others));
}

// ---- Tracker -----------------------------------------------------------------

void Tracker::setTabFolder(const QString &folder)
{
    if (folder == m_tab) {
        return;
    }
    m_tab = folder;
    m_repository = folder.isEmpty() ? QString() : placeOf(folder).repository;
    m_following.clear();
    m_elsewhere.clear();
}

void Tracker::edited(const QString &path)
{
    if (m_tab.isEmpty() || path.trimmed().isEmpty()) {
        return;
    }
    const QString file = resolved(path.trimmed(), m_tab);
    const Place place = placeOf(file);
    if (inside(file, m_tab) || (place.inGit() && !m_repository.isEmpty() && place.repository == m_repository)) {
        m_elsewhere.clear();
        if (place.inGit() && !m_repository.isEmpty() && place.repository == m_repository) {
            m_following = place.top;
        }
        return;
    }
    // Outside any repository (/tmp, notes), or in the home folder's own:
    // not a project.
    if (!place.inGit() || samePath(place.top, QDir::homePath()) || QDir(place.top).isRoot()) {
        return;
    }
    m_elsewhere = place.top;
}

void Tracker::movedTo(const QString &folder)
{
    QString target = folder.trimmed();
    if (target.size() >= 2 && (target.startsWith(u'"') || target.startsWith(u'\'')) && target.endsWith(target.at(0))) {
        target = target.mid(1, target.size() - 2);
    }
    // `cd -`, `cd $DIR`: not known here.
    if (m_tab.isEmpty() || m_repository.isEmpty() || target.isEmpty() || target.startsWith(u'-') || target.contains(u'$') || target.contains(u'`')) {
        return;
    }
    const Place place = placeOf(resolved(target, m_tab));
    if (place.inGit() && place.repository == m_repository) {
        m_following = place.top;
        m_elsewhere.clear();
    }
}

Picked Tracker::pick(const QString &argument, const QString &path) const
{
    return pickFolder(m_tab, argument, path, m_following, m_elsewhere);
}

}
