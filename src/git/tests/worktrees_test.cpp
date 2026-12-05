// Worktrees (worktrees.h), on real repositories made by git in a folder of
// the test's own: where a file is in git, git's list, which folder a code
// tool reads, and following the agent.

#include "check.h"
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

void write(const QString &path, const QString &text = u"x\n"_s)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text.toUtf8());
}

// Runs git in `folder`, away from the user's own settings; its output.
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
    const bool done = process.waitForFinished(20000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!done) {
        Check::fail(__FILE__, __LINE__, u"git %1: %2"_s.arg(arguments.join(u' '), QString::fromUtf8(process.readAllStandardError())));
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

// app (main), app-coop (branch coop-save), app-gate (detached),
// app/.claude/worktrees/inner (branch inner), a clone, and a plain folder.
struct Repos {
    QTemporaryDir dir;
    QString app = path(u"app"_s);
    QString coop = path(u"app-coop"_s);
    QString gate = path(u"app-gate"_s);
    QString inner = path(u"app/.claude/worktrees/inner"_s);
    QString clone = path(u"clone"_s);
    QString plain = path(u"plain"_s);
    QString gateHash;

    Repos()
    {
        write(QDir(app).filePath(u"main.gd"_s));
        write(QDir(app).filePath(u"client/ui.gd"_s));
        write(QDir(app).filePath(u".gitignore"_s), u".claude/\n"_s);
        git(app, {u"init"_s, u"-q"_s, u"-b"_s, u"main"_s});
        git(app, {u"add"_s, u"."_s});
        git(app, {u"commit"_s, u"-q"_s, u"-m"_s, u"first"_s});
        git(app, {u"worktree"_s, u"add"_s, u"-q"_s, u"-b"_s, u"coop-save"_s, coop});
        git(app, {u"worktree"_s, u"add"_s, u"-q"_s, u"--detach"_s, gate});
        git(app, {u"worktree"_s, u"add"_s, u"-q"_s, u"-b"_s, u"inner"_s, inner});
        git(dir.path(), {u"clone"_s, u"-q"_s, app, clone});
        QDir().mkpath(plain);
        gateHash = git(gate, {u"rev-parse"_s, u"HEAD"_s});
    }
    QString path(const QString &rel) const
    {
        return QDir::cleanPath(dir.filePath(rel));
    }
};

QString canonical(const QString &path)
{
    return QFileInfo(path).canonicalFilePath();
}

}

TEST(git_lists_its_worktrees_so)
{
    // Main, a branch, detached, gone, then a bare one's, as git writes them
    // with -z: a NUL after each line, and an empty line after each worktree.
    QByteArray text;
    const auto line = [&text](const char *field) {
        text.append(field);
        text.append('\0');
    };
    line("worktree /home/u/app");
    line("HEAD 1111111111111111111111111111111111111111");
    line("branch refs/heads/main");
    line("");
    line("worktree /home/u/app-coop");
    line("HEAD 2222222222222222222222222222222222222222");
    line("branch refs/heads/coop-save");
    line("");
    line("worktree /home/u/app gate");
    line("HEAD 3333333333333333333333333333333333333333");
    line("detached");
    line("");
    line("worktree /home/u/gone");
    line("HEAD 4444444444444444444444444444444444444444");
    line("detached");
    line("prunable gitdir file points to non-existent location");
    line("");
    line("worktree /home/u/new");
    line("HEAD 0000000000000000000000000000000000000000");
    line("branch refs/heads/new");
    line("");
    const QList<Worktree> list = parseWorktrees(text);
    CHECK_EQ(list.size(), qsizetype(5));
    if (list.size() != 5) {
        return;
    }
    CHECK_EQ(list.at(0).path, u"/home/u/app"_s);
    CHECK(list.at(0).main);
    CHECK_EQ(list.at(0).checkedOut(), u"branch main"_s);
    CHECK(!list.at(1).main);
    CHECK_EQ(list.at(1).branch, u"coop-save"_s);
    CHECK_EQ(list.at(1).head, u"2222222222222222222222222222222222222222"_s);
    // A space in a path is kept.
    CHECK_EQ(list.at(2).path, u"/home/u/app gate"_s);
    CHECK(list.at(2).branch.isEmpty());
    CHECK_EQ(list.at(2).checkedOut(), u"detached at 3333333"_s);
    CHECK(!list.at(2).prunable);
    CHECK(list.at(3).prunable);
    // No commit yet: no hash.
    CHECK(list.at(4).head.isEmpty());
    CHECK_EQ(list.at(4).checkedOut(), u"branch new"_s);
    // A bare repository's comes first, as itself.
    QByteArray bare;
    bare.append("worktree /srv/app.git");
    bare.append('\0');
    bare.append("bare");
    bare.append('\0');
    bare.append('\0');
    const QList<Worktree> bareList = parseWorktrees(bare);
    CHECK_EQ(bareList.size(), qsizetype(1));
    CHECK(bareList.value(0).bare && bareList.value(0).main);
    CHECK(parseWorktrees(QByteArray()).isEmpty());
}

TEST(a_files_place_in_git_is_read_from_its_files)
{
    Repos r;
    const Place app = placeOf(QDir(r.app).filePath(u"main.gd"_s));
    CHECK_EQ(app.top, r.app);
    CHECK_EQ(app.repository, canonical(QDir(r.app).filePath(u".git"_s)));
    CHECK_EQ(app.gitDir, app.repository);
    // A file not written yet, in a folder not made yet, of a worktree added.
    const Place coop = placeOf(QDir(r.coop).filePath(u"new/later.gd"_s));
    CHECK_EQ(coop.top, r.coop);
    CHECK_EQ(coop.repository, app.repository);
    CHECK(coop.gitDir.endsWith(u"/.git/worktrees/app-coop"_s));
    // The deepest: a worktree inside the main one's folder.
    const Place inner = placeOf(QDir(r.inner).filePath(u"main.gd"_s));
    CHECK_EQ(inner.top, r.inner);
    CHECK_EQ(inner.repository, app.repository);
    // A clone is a repository of its own.
    const Place clone = placeOf(r.clone);
    CHECK_EQ(clone.top, r.clone);
    CHECK(clone.repository != app.repository);
    CHECK(!placeOf(r.plain).inGit());
    CHECK(!placeOf(QString()).inGit());
    CHECK_EQ(checkedOut(app), u"branch main"_s);
    CHECK_EQ(checkedOut(coop), u"branch coop-save"_s);
    CHECK_EQ(checkedOut(placeOf(r.gate)), u"detached at "_s + r.gateHash.left(7));
    CHECK(checkedOut(Place()).isEmpty());
}

TEST(git_lists_every_worktree_the_main_one_first)
{
    Repos r;
    // From any of them, the same list.
    for (const QString &from : {r.app, r.coop, QDir(r.app).filePath(u"client"_s)}) {
        const QList<Worktree> list = worktrees(from);
        CHECK_EQ(list.size(), qsizetype(4));
        if (list.size() != 4) {
            continue;
        }
        CHECK_EQ(canonical(list.at(0).path), canonical(r.app));
        CHECK(list.at(0).main);
        QStringList branches;
        for (const Worktree &worktree : list) {
            branches.append(worktree.checkedOut());
        }
        CHECK_EQ(branches, (QStringList{u"branch main"_s, u"branch coop-save"_s, u"detached at "_s + r.gateHash.left(7), u"branch inner"_s}));
    }
    CHECK(worktrees(r.plain).isEmpty());
    CHECK(worktrees(r.path(u"nowhere"_s)).isEmpty());
}

TEST(a_tool_reads_the_tabs_folder_unless_told_otherwise)
{
    Repos r;
    const Picked plain = pickFolder(r.app, QString(), QString(), QString());
    CHECK_EQ(plain.folder, r.app);
    CHECK(plain.note.isEmpty());
    CHECK(plain.error.isEmpty());
    // A file asked about from the project's folder says nothing of which.
    CHECK_EQ(pickFolder(r.app, QString(), u"client/ui.gd"_s, QString()).folder, r.app);
    // Working in the tab's own worktree: the tab's folder, no note.
    const Picked home = pickFolder(r.app, QString(), QString(), QDir(r.app).filePath(u"client"_s));
    CHECK_EQ(home.folder, r.app);
    CHECK(home.note.isEmpty());
}

TEST(a_tool_follows_the_worktree_the_agent_works_in)
{
    Repos r;
    const Picked picked = pickFolder(r.app, QString(), QString(), QDir(r.coop).filePath(u"client"_s));
    CHECK_EQ(picked.folder, r.coop);
    CHECK_EQ(picked.note, u"From the worktree %1 (branch coop-save), where you've been working; the worktree argument picks another."_s.arg(r.coop));
    // A file asked about by its full path: its worktree, without "where
    // you've been working".
    const Picked byPath = pickFolder(r.app, QString(), QDir(r.gate).filePath(u"main.gd"_s), r.coop);
    CHECK_EQ(byPath.folder, r.gate);
    CHECK_EQ(byPath.note, u"From the worktree %1 (detached at %2)."_s.arg(r.gate, r.gateHash.left(7)));
    // A full path in the tab's own worktree reads the tab's folder, even
    // while following another.
    const Picked back = pickFolder(r.app, QString(), QDir(r.app).filePath(u"main.gd"_s), r.coop);
    CHECK_EQ(back.folder, r.app);
    CHECK(back.note.isEmpty());
    // A clone isn't a worktree: never followed, and a path in it reads the
    // tab's folder (where the tool then says it's outside the project).
    CHECK_EQ(pickFolder(r.app, QString(), QString(), r.clone).folder, r.app);
    CHECK_EQ(pickFolder(r.app, QString(), QDir(r.clone).filePath(u"main.gd"_s), QString()).folder, r.app);
}

TEST(the_worktree_argument_is_a_branch_a_folders_name_or_a_folder)
{
    Repos r;
    CHECK_EQ(pickFolder(r.app, u"coop-save"_s, QString(), QString()).folder, canonical(r.coop));
    CHECK_EQ(pickFolder(r.app, u"inner"_s, QString(), QString()).folder, canonical(r.inner));
    // The main worktree by its branch, even while following another.
    const Picked main = pickFolder(r.app, u"main"_s, QString(), r.coop);
    CHECK_EQ(main.folder, r.app);
    CHECK(main.note.isEmpty());
    // A folder's name (the detached one has no branch).
    const Picked gate = pickFolder(r.app, u"app-gate"_s, QString(), QString());
    CHECK_EQ(gate.folder, canonical(r.gate));
    CHECK(gate.note.startsWith(u"From the worktree "_s));
    CHECK(gate.note.endsWith(u"(detached at %1)."_s.arg(r.gateHash.left(7))));
    // A folder: full, from the tab's, or one inside a worktree.
    CHECK_EQ(pickFolder(r.app, r.coop, QString(), QString()).folder, r.coop);
    CHECK_EQ(pickFolder(r.app, u"../app-coop"_s, QString(), QString()).folder, r.coop);
    CHECK_EQ(pickFolder(r.app, u"../app-coop/client"_s, QString(), QString()).folder, QDir(r.coop).filePath(u"client"_s));
    // An argument wins over a file's path.
    CHECK_EQ(pickFolder(r.app, u"coop-save"_s, QDir(r.gate).filePath(u"main.gd"_s), QString()).folder, canonical(r.coop));
}

TEST(a_worktree_that_isnt_one_is_refused_with_the_list)
{
    Repos r;
    const Picked none = pickFolder(r.app, u"nope"_s, QString(), QString());
    CHECK(none.folder.isEmpty());
    CHECK(none.error.startsWith(u"No worktree of this project is \"nope\" (a branch, or a worktree's folder). Its worktrees: "_s));
    CHECK(none.error.contains(u"app-coop (branch coop-save)"_s));
    CHECK(none.error.contains(u"(branch main)"_s));
    // A clone, or a folder outside git, is no worktree of this project.
    CHECK(pickFolder(r.app, r.clone, QString(), QString()).error.contains(u"isn't a folder in a worktree of this project"_s));
    CHECK(pickFolder(r.app, r.plain, QString(), QString()).error.contains(u"isn't a folder in a worktree of this project"_s));
    CHECK(!pickFolder(r.app, r.path(u"nowhere/at/all"_s), QString(), QString()).error.isEmpty());
    // A project outside git has none at all.
    const Picked outside = pickFolder(r.plain, u"main"_s, QString(), QString());
    CHECK_EQ(outside.error, u"This project's folder isn't in a git repository, so it has no worktrees: leave worktree out."_s);
    CHECK_EQ(pickFolder(r.plain, QString(), QString(), QString()).folder, r.plain);
}

TEST(two_worktrees_folders_of_one_name_need_a_path)
{
    Repos r;
    const QString one = r.path(u"x/twin"_s);
    const QString two = r.path(u"y/twin"_s);
    git(r.app, {u"worktree"_s, u"add"_s, u"-q"_s, u"--detach"_s, one});
    git(r.app, {u"worktree"_s, u"add"_s, u"-q"_s, u"--detach"_s, two});
    const Picked both = pickFolder(r.app, u"twin"_s, QString(), QString());
    CHECK(both.folder.isEmpty());
    CHECK(both.error.startsWith(u"More than one worktree's folder is named \"twin\": give its path."_s));
    CHECK_EQ(pickFolder(r.app, two, QString(), QString()).folder, two);
}

TEST(a_worktree_whose_folder_is_gone_is_refused)
{
    Repos r;
    CHECK(QDir(r.gate).removeRecursively());
    const Picked gone = pickFolder(r.app, u"app-gate"_s, QString(), QString());
    CHECK(gone.folder.isEmpty());
    CHECK(gone.error.contains(u"its folder is gone"_s));
}

TEST(the_tab_on_a_subfolder_reads_the_same_subfolder_of_a_worktree)
{
    Repos r;
    const QString client = QDir(r.app).filePath(u"client"_s);
    CHECK_EQ(pickFolder(client, QString(), QString(), r.coop).folder, QDir(r.coop).filePath(u"client"_s));
    CHECK_EQ(pickFolder(client, QString(), QString(), QDir(r.app).filePath(u"main.gd"_s)).folder, client);
    // Without that subfolder, the worktree's top.
    CHECK(QDir(QDir(r.gate).filePath(u"client"_s)).removeRecursively());
    CHECK_EQ(pickFolder(client, QString(), QString(), r.gate).folder, r.gate);
}

TEST(an_answer_that_found_nothing_names_the_other_worktrees)
{
    Repos r;
    const QString others = otherWorktrees(r.app, r.app);
    CHECK(others.startsWith(u"This is %1 (branch main). The project has 3 other worktrees, "_s.arg(r.app)));
    CHECK(others.contains(u"app-coop (branch coop-save)"_s));
    CHECK(others.endsWith(u": the worktree argument reads one."_s));
    CHECK(!others.contains(u"(branch main), "_s));
    // From a worktree, the main one is among the others.
    CHECK(otherWorktrees(r.app, r.coop).contains(u"app (branch main)"_s));
    // One repository with no other worktree, and a folder outside git.
    CHECK(otherWorktrees(r.clone, r.clone).isEmpty());
    CHECK(otherWorktrees(r.plain, r.plain).isEmpty());
    // Exactly one other.
    QTemporaryDir two;
    const QString a = QDir(two.path()).filePath(u"a"_s);
    write(QDir(a).filePath(u"x.gd"_s));
    git(a, {u"init"_s, u"-q"_s, u"-b"_s, u"main"_s});
    git(a, {u"add"_s, u"."_s});
    git(a, {u"commit"_s, u"-q"_s, u"-m"_s, u"first"_s});
    git(a, {u"worktree"_s, u"add"_s, u"-q"_s, u"-b"_s, u"b"_s, QDir(two.path()).filePath(u"b"_s)});
    CHECK(otherWorktrees(a, a).endsWith(u"(branch b): the worktree argument reads it."_s));
}

TEST(the_tracker_follows_edits_and_cds_into_the_projects_worktrees)
{
    Repos r;
    Tracker tracker;
    tracker.setTabFolder(r.app);
    CHECK(tracker.following().isEmpty());
    tracker.edited(QDir(r.coop).filePath(u"new/later.gd"_s));
    CHECK_EQ(tracker.following(), r.coop);
    CHECK_EQ(tracker.pick(QString(), QString()).folder, r.coop);
    // Files outside any repository change nothing.
    tracker.edited(r.path(u"plain/notes.md"_s));
    tracker.edited(u"/tmp/scratch.txt"_s);
    CHECK_EQ(tracker.following(), r.coop);
    CHECK(tracker.elsewhere().isEmpty());
    // A command's cd, from the tab's folder, quoted or not.
    tracker.movedTo(u"'../app-gate'"_s);
    CHECK_EQ(tracker.following(), r.gate);
    tracker.movedTo(u"../app-coop/client"_s);
    CHECK_EQ(tracker.following(), r.coop);
    // A cd elsewhere, or one not known here, changes nothing.
    tracker.movedTo(r.clone);
    tracker.movedTo(u"$WORK"_s);
    tracker.movedTo(u"-"_s);
    tracker.movedTo(u"/tmp"_s);
    CHECK_EQ(tracker.following(), r.coop);
    // Back in the tab's own worktree.
    tracker.edited(QDir(r.app).filePath(u"main.gd"_s));
    CHECK_EQ(tracker.following(), r.app);
    CHECK(tracker.pick(QString(), QString()).note.isEmpty());
}

TEST(an_edit_in_another_repository_is_said)
{
    Repos r;
    Tracker tracker;
    tracker.setTabFolder(r.app);
    tracker.edited(QDir(r.clone).filePath(u"main.gd"_s));
    CHECK_EQ(tracker.elsewhere(), r.clone);
    CHECK_EQ(tracker.pick(QString(), QString()).note,
             u"You last edited in %1, which isn't this project or one of its worktrees: this is from %2."_s.arg(r.clone, r.app));
    // Not when the agent named what to read.
    CHECK(tracker.pick(u"main"_s, QString()).note.isEmpty());
    CHECK(tracker.pick(QString(), QDir(r.app).filePath(u"main.gd"_s)).note.isEmpty());
    // Following a worktree too: both said.
    tracker.movedTo(r.coop);
    CHECK(tracker.elsewhere().isEmpty());
    tracker.edited(QDir(r.clone).filePath(u"main.gd"_s));
    const QString both = tracker.pick(QString(), QString()).note;
    CHECK(both.startsWith(u"From the worktree %1 (branch coop-save), where you've been working"_s.arg(r.coop)));
    CHECK(both.endsWith(u" You last edited in %1, which isn't this project or one of its worktrees."_s.arg(r.clone)));
    // An edit back in the project clears it.
    tracker.edited(QDir(r.coop).filePath(u"main.gd"_s));
    CHECK(tracker.elsewhere().isEmpty());
    // A new tab folder forgets both.
    tracker.edited(QDir(r.clone).filePath(u"main.gd"_s));
    tracker.setTabFolder(r.coop);
    CHECK(tracker.following().isEmpty());
    CHECK(tracker.elsewhere().isEmpty());
}

TEST(the_home_folders_own_repository_isnt_elsewhere)
{
    // Some keep their home folder in git: its settings and notes are no
    // other project.
    Repos r;
    const QByteArray home = qgetenv("HOME");
    const QString fakeHome = r.path(u"home"_s);
    write(QDir(fakeHome).filePath(u".bashrc"_s));
    git(fakeHome, {u"init"_s, u"-q"_s});
    qputenv("HOME", fakeHome.toUtf8());
    Tracker tracker;
    tracker.setTabFolder(r.app);
    tracker.edited(QDir(fakeHome).filePath(u".config/notes.md"_s));
    CHECK(tracker.elsewhere().isEmpty());
    // A project inside it is.
    tracker.edited(QDir(r.clone).filePath(u"main.gd"_s));
    CHECK_EQ(tracker.elsewhere(), r.clone);
    qputenv("HOME", home);
}

TEST(a_tab_outside_git_still_hears_of_edits_elsewhere)
{
    Repos r;
    Tracker tracker;
    tracker.setTabFolder(r.plain);
    tracker.edited(QDir(r.app).filePath(u"main.gd"_s));
    CHECK_EQ(tracker.elsewhere(), r.app);
    CHECK(tracker.following().isEmpty());
    // An edit in the tab's own folder clears it.
    tracker.edited(QDir(r.plain).filePath(u"notes.txt"_s));
    CHECK(tracker.elsewhere().isEmpty());
    tracker.movedTo(r.app);
    CHECK(tracker.following().isEmpty());
}
