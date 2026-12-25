// A copy of the project at one commit (commitcopy.h), on real repositories
// made by git in a folder of the test's own.

#include "check.h"
#include "commitcopy.h"
#include "worktrees.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

using namespace Qt::StringLiterals;
using namespace Git;

namespace
{

void write(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text.toUtf8());
}

QString read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : u"(none)"_s;
}

QString git(const QString &folder, const QStringList &arguments)
{
    QProcess process;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(u"GIT_CONFIG_GLOBAL"_s, u"/dev/null"_s);
    env.insert(u"GIT_CONFIG_NOSYSTEM"_s, u"1"_s);
    env.insert(u"GIT_AUTHOR_NAME"_s, u"Test"_s);
    env.insert(u"GIT_AUTHOR_EMAIL"_s, u"test@example.com"_s);
    env.insert(u"GIT_COMMITTER_NAME"_s, u"Test"_s);
    env.insert(u"GIT_COMMITTER_EMAIL"_s, u"test@example.com"_s);
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(folder);
    process.start(u"git"_s, arguments);
    if (!process.waitForFinished(20000) || process.exitCode() != 0) {
        Check::fail(__FILE__, __LINE__, u"git %1: %2"_s.arg(arguments.join(u' '), QString::fromUtf8(process.readAllStandardError())));
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

// Two commits: a.txt says "one", then "two", and b.txt comes with the second.
struct Project {
    QTemporaryDir dir;
    QString app = QDir(dir.path()).filePath(u"app"_s);
    QString at = QDir(dir.path()).filePath(u"cache/base/app"_s);

    Project()
    {
        write(file(u"a.txt"_s), u"one"_s);
        write(file(u"sub/c.txt"_s), u"c"_s);
        write(file(u".gitignore"_s), u"build/\n"_s);
        git(app, {u"init"_s, u"-q"_s, u"-b"_s, u"main"_s});
        git(app, {u"add"_s, u"."_s});
        git(app, {u"commit"_s, u"-q"_s, u"-m"_s, u"first"_s});
        write(file(u"a.txt"_s), u"two"_s);
        write(file(u"b.txt"_s), u"b"_s);
        git(app, {u"add"_s, u"."_s});
        git(app, {u"commit"_s, u"-q"_s, u"-m"_s, u"second"_s});
    }
    QString file(const QString &rel) const
    {
        return QDir(app).filePath(rel);
    }
    QString copied(const QString &rel) const
    {
        return QDir(at).filePath(rel);
    }
};

}

TEST(a_commit_is_found_by_any_of_its_names)
{
    const Project p;
    const QString head = git(p.app, {u"rev-parse"_s, u"--short"_s, u"HEAD"_s});
    CHECK_EQ(commitNamed(p.app, u"HEAD"_s), head);
    CHECK_EQ(commitNamed(p.app, u"main"_s), head);
    CHECK_EQ(commitNamed(p.app, head), head);
    CHECK(commitNamed(p.app, u"HEAD~1"_s) != head);
    CHECK(!commitNamed(p.app, u"HEAD~1"_s).isEmpty());
    for (const QString &name : {u"HEAD~9"_s, u"nosuch"_s, QString(), u"--all"_s, u"HEAD:a.txt"_s}) {
        QString why;
        CHECK_EQ(commitNamed(p.app, name, &why), QString());
        CHECK(!why.isEmpty());
    }
    QString why;
    CHECK_EQ(commitNamed(p.dir.path(), u"HEAD"_s, &why), QString());
    CHECK(why.contains(u"isn't in a git repository"_s));
}

TEST(changed_since_counts_edits_deletions_and_new_files)
{
    const Project p;
    const auto changed = [&p](const QString &commit) {
        return changedSince(p.app, commit).value_or(QStringList{u"git can't say"_s});
    };
    CHECK_EQ(changed(u"HEAD"_s), QStringList());
    CHECK(!changed(u"HEAD~1"_s).isEmpty());
    write(p.file(u"build/out.o"_s), u"ignored"_s);
    CHECK_EQ(changed(u"HEAD"_s), QStringList());
    write(p.file(u"new.txt"_s), u"new"_s);
    CHECK_EQ(changed(u"HEAD"_s), QStringList{u"new.txt"_s});
    QFile::remove(p.file(u"new.txt"_s));
    CHECK_EQ(changed(u"HEAD"_s), QStringList());
    QFile::remove(p.file(u"b.txt"_s));
    CHECK_EQ(changed(u"HEAD"_s), QStringList{u"b.txt"_s});
    CHECK(!changedSince(p.app, u"no-such-commit"_s));
    CHECK(!changedSince(p.dir.path(), u"HEAD"_s));
}

TEST(a_copy_has_the_commits_files_and_leaves_the_project_alone)
{
    const Project p;
    write(p.file(u"a.txt"_s), u"three, not committed"_s);
    write(p.file(u"new.txt"_s), u"new"_s);
    const CommitCopy copy = copyAt(p.app, u"HEAD"_s, p.at);
    CHECK_EQ(copy.error, QString());
    CHECK(copy.fresh);
    CHECK_EQ(copy.top, QFileInfo(p.at).canonicalFilePath());
    CHECK_EQ(read(p.copied(u"a.txt"_s)), u"two"_s);
    CHECK(!QFileInfo::exists(p.copied(u"new.txt"_s)));
    CHECK_EQ(read(p.file(u"a.txt"_s)), u"three, not committed"_s);
    CHECK_EQ(read(p.file(u"new.txt"_s)), u"new"_s);
    CHECK_EQ(git(p.app, {u"branch"_s, u"--show-current"_s}), u"main"_s);
    CHECK_EQ(git(p.app, {u"stash"_s, u"list"_s}), QString());
}

TEST(a_copy_moves_to_another_commit_and_keeps_what_git_ignores)
{
    const Project p;
    CHECK(copyAt(p.app, u"HEAD"_s, p.at).fresh);
    // What a build and a run leave: ignored, changed, new, and a repository.
    write(p.copied(u"build/out.o"_s), u"built"_s);
    write(p.copied(u"a.txt"_s), u"a test wrote here"_s);
    write(p.copied(u"left.txt"_s), u"left"_s);
    git(p.at, {u"init"_s, u"-q"_s, p.copied(u"made/repo"_s)});
    const CommitCopy moved = copyAt(p.app, u"HEAD~1"_s, p.at);
    CHECK_EQ(moved.error, QString());
    CHECK(!moved.fresh);
    CHECK_EQ(read(p.copied(u"a.txt"_s)), u"one"_s);
    CHECK(!QFileInfo::exists(p.copied(u"b.txt"_s)));
    CHECK(!QFileInfo::exists(p.copied(u"left.txt"_s)));
    CHECK(!QFileInfo::exists(p.copied(u"made"_s)));
    CHECK_EQ(read(p.copied(u"build/out.o"_s)), u"built"_s);
}

TEST(a_copy_git_left_half_done_is_made_again)
{
    const Project p;
    CHECK(copyAt(p.app, u"HEAD"_s, p.at).fresh);
    // A git that was killed leaves its lock.
    write(QDir(placeOf(p.at).gitDir).filePath(u"index.lock"_s), QString());
    CommitCopy copy = copyAt(p.app, u"HEAD~1"_s, p.at);
    CHECK_EQ(copy.error, QString());
    CHECK(copy.fresh);
    CHECK_EQ(read(p.copied(u"a.txt"_s)), u"one"_s);
    // The cache was emptied by hand: git still lists the copy.
    CHECK(QDir(p.at).removeRecursively());
    copy = copyAt(p.app, u"HEAD"_s, p.at);
    CHECK_EQ(copy.error, QString());
    CHECK(copy.fresh);
}

TEST(the_repositorys_hooks_dont_run_for_a_copy)
{
    const Project p;
    const QString hook = p.file(u".git/hooks/post-checkout"_s);
    const QString ran = QDir(p.dir.path()).filePath(u"hook-ran"_s);
    write(hook, u"#!/bin/sh\ntouch '%1'\n"_s.arg(ran));
    QFile::setPermissions(hook, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    copyAt(p.app, u"HEAD"_s, p.at);
    copyAt(p.app, u"HEAD~1"_s, p.at);
    CHECK(!QFileInfo::exists(ran));
    // It would have: the same without the app's option.
    git(p.at, {u"checkout"_s, u"-q"_s, u"--detach"_s, u"HEAD"_s});
    CHECK(QFileInfo::exists(ran));
}

TEST(only_a_copy_is_ever_removed)
{
    const Project p;
    CHECK(!removeCopy(p.app));
    CHECK(!removeCopy(p.file(u"sub"_s)));
    CHECK(QFileInfo::exists(p.file(u"sub/c.txt"_s)));
    CHECK_EQ(read(p.file(u"a.txt"_s)), u"two"_s);
    // A folder of someone else's where the copy would go.
    write(p.copied(u"mine.txt"_s), u"mine"_s);
    const CommitCopy copy = copyAt(p.app, u"HEAD"_s, p.at);
    CHECK(copy.top.isEmpty());
    CHECK(copy.error.contains(u"in the way"_s));
    CHECK_EQ(read(p.copied(u"mine.txt"_s)), u"mine"_s);

    CHECK(QDir(p.at).removeRecursively());
    CHECK(copyAt(p.app, u"HEAD"_s, p.at).fresh);
    CHECK_EQ(int(worktrees(p.app).size()), 2);
    CHECK(removeCopy(p.at));
    CHECK(!QFileInfo::exists(p.at));
    CHECK_EQ(int(worktrees(p.app).size()), 1);
    CHECK(removeCopy(p.at)); // gone already

    // Its repository was deleted: the files still go.
    CHECK(copyAt(p.app, u"HEAD"_s, p.at).fresh);
    CHECK(QDir(p.app).removeRecursively());
    CHECK(removeCopy(p.at));
    CHECK(!QFileInfo::exists(p.at));
}

TEST(the_apps_own_copies_arent_listed_as_worktrees)
{
    const Project p;
    const QByteArray before = qgetenv("XDG_CACHE_HOME");
    qputenv("XDG_CACHE_HOME", QDir(p.dir.path()).filePath(u"cache"_s).toUtf8());
    const QString at = QDir(copiesFolder()).filePath(u"app-1234/base/app"_s);
    CHECK(copyAt(p.app, u"HEAD"_s, at).fresh);
    CHECK(isCommitCopy(at));
    CHECK(!isCommitCopy(p.app));
    CHECK_EQ(int(worktrees(p.app).size()), 1);
    CHECK(git(p.app, {u"worktree"_s, u"list"_s}).contains(u"app-1234"_s));
    before.isNull() ? qunsetenv("XDG_CACHE_HOME") : qputenv("XDG_CACHE_HOME", before);
}
