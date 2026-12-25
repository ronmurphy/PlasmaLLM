// A copy of a project as it was at one commit, to build and test it beside
// the user's folder, which is never stashed or checked out for it
// (docs/run-tests.md, "Did I break it?").
//
// The copy is a git worktree, detached. It stays between uses and moves from
// commit to commit, keeping what git ignores there (build/, target/), so only
// its first build is slow.
//
// Everything here runs git and waits for it: off the window's thread, but for
// commitNamed and changedSince, which take milliseconds.

#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace Git
{

// The commit `name` means ("HEAD~1", a branch, a hash), as its short hash.
// Empty, with a sentence in `why`, when it means none.
QString commitNamed(const QString &folder, const QString &name, QString *why = nullptr);

// The repository's files that differ from the commit's: changed, deleted or
// new ones git doesn't ignore, by their paths from its top folder. Nothing
// when git can't say in time.
std::optional<QStringList> changedSince(const QString &folder, const QString &commit);

struct CommitCopy {
    // The copy's top folder; empty when it couldn't be made, with why.
    QString top;
    QString error;
    // Made now, so nothing git ignores is in it yet.
    bool fresh = false;
};
// The copy at `at`, moved to `commit` or made there. What a run left in it is
// gone, but for ignored files. The repository's hooks don't run.
CommitCopy copyAt(const QString &folder, const QString &commit, const QString &at);

// Removes a copy, from git's list too. Refuses (false) what isn't a worktree
// that was added: a folder of the user's, or a repository of its own.
bool removeCopy(const QString &at);

// Where the app keeps such copies, with the tests' results; and whether
// `path` is in there: git lists them as worktrees, but nobody works in them.
QString copiesFolder();
bool isCommitCopy(const QString &path);

}
