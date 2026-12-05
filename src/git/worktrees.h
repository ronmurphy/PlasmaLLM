// Git's worktrees: a repository's other folders, each with its own branch
// checked out (`git worktree add ../app-feature feature`), and which of
// them the agents' code tools read (docs/worktrees.md).
//
// An agent often works in a worktree beside the tab's folder, and code_map,
// blast_radius and the language servers read one folder each. So the app
// follows where the agent edits and where its commands go (Tracker), and
// each tool reads the worktree picked from that (pickFolder), saying so on
// its answer's first line.
//
// Only worktrees of the tab's own repository are read. A language server
// runs some of a project's code (rust-analyzer its build scripts, Godot
// its tool scripts), so a worktree is trusted as the project is, and any
// other folder isn't.
//
// The start of the app's git support, which the Versions view will build
// on. Qt Core only.

#pragma once

#include <QList>
#include <QString>

namespace Git
{

// Where a file or folder is in git, from the files git keeps there; no git
// is run. Safe from any thread: a few file reads.
struct Place {
    // The top of the worktree holding it, where its `.git` is. Empty when
    // it isn't in one.
    QString top;
    // That worktree's own git folder, with its HEAD: `top/.git`, or
    // `.git/worktrees/<name>` in the repository for a worktree added.
    QString gitDir;
    // The repository's git folder, shared by all its worktrees, in full
    // (symbolic links followed): what tells a worktree of this repository
    // from a clone of it.
    QString repository;

    bool inGit() const
    {
        return !top.isEmpty();
    }
};
// The path need not exist yet (a file about to be written): its nearest
// folder that does is looked in, then those above it.
Place placeOf(const QString &path);

// What a worktree has checked out, from its HEAD: "branch coop-save" or
// "detached at 2b89052". Empty when it can't be read.
QString checkedOut(const Place &place);

// One worktree, as `git worktree list` says it.
struct Worktree {
    QString path; // its folder, in full
    QString branch; // "coop-save"; empty when detached
    QString head; // the commit's full hash; empty before the first commit
    bool main = false; // the repository's own folder, which git lists first
    bool bare = false; // a bare repository: no files to read
    bool prunable = false; // its folder is gone

    // "branch coop-save", or "detached at 2b89052".
    QString checkedOut() const;
};
// What `git worktree list --porcelain -z` wrote.
QList<Worktree> parseWorktrees(const QByteArray &porcelain);
// Every worktree of the repository `folder` is in, the main one first; none
// when it isn't in one, or git can't be run. Runs git and waits for it (a
// few milliseconds; at most 5 s).
QList<Worktree> worktrees(const QString &folder);

// `path` with the home folder written as ~, for answers.
QString shortPath(const QString &path);

// The folder a code tool reads, and what its answer says first.
struct Picked {
    // Empty when `error` is set.
    QString folder;
    // The answer's first line: which worktree, when it isn't the tab's
    // folder ("From the worktree ~/Documents/app-coop (branch coop-save).");
    // or that the agent's last edit was outside the project. Else empty.
    QString note;
    // Why the worktree asked for can't be read; the tool answers with it.
    QString error;
};

// Picks the folder for a code tool, the first of:
// 1. `argument`, the tool's `worktree`: a worktree's folder (full, from ~,
//    or from the tab's folder), its folder's name, or its branch;
// 2. the worktree holding `path`, when that's a full path (a file asked
//    about); a path from the project's folder is from the one picked here;
// 3. the worktree holding `following`, the folder the agent last worked in
//    (Tracker::following);
// 4. `tabFolder`, the tab's project folder.
// A worktree is read at the folder that matches the tab's: the tab on
// `app/client` reads `app-coop/client`, when there is one.
// `elsewhere` (Tracker::elsewhere), when set, is said in the note.
Picked pickFolder(const QString &tabFolder, const QString &argument, const QString &path, const QString &following, const QString &elsewhere = QString());

// For an answer that found nothing in `folder`: the project's other
// worktrees, and how to read one ("The project's other worktrees: …"). Empty
// when there are none. Runs git, as worktrees() does.
QString otherWorktrees(const QString &tabFolder, const QString &folder);

// Where an agent works, from what it edits and where its commands go: the
// app tells it each edit's path and each command's leading `cd`. On one
// thread at a time (the window's).
class Tracker
{
public:
    // The tab's project folder; a new one forgets where the agent worked.
    void setTabFolder(const QString &folder);
    QString tabFolder() const
    {
        return m_tab;
    }

    // A file the agent wrote or edited (a full path): a file in the tab's
    // repository is where it works now; one in another repository is
    // `elsewhere`. Files outside any (/tmp, its notes) change nothing.
    void edited(const QString &path);
    // A command's leading `cd`, as written: from the tab's folder unless
    // full; `~` is the home folder. Into the tab's repository, it's where
    // the agent works now; anywhere else changes nothing (a look around).
    void movedTo(const QString &folder);

    // The worktree the agent last worked in, or empty: its top folder.
    QString following() const
    {
        return m_following;
    }
    // The worktree of another repository holding the agent's last edit,
    // when it was there (a clone, another project), else empty. Not the
    // home folder's own repository, if it has one.
    QString elsewhere() const
    {
        return m_elsewhere;
    }

    // pickFolder() with what this knows.
    Picked pick(const QString &argument, const QString &path) const;

private:
    QString m_tab;
    QString m_repository; // the tab's, or empty
    QString m_following;
    QString m_elsewhere;
};

}
