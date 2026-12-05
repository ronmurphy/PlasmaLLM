// blast_radius (docs/blast-radius.md): what a turn's changes may have
// broken, found by comparing the code map from the turn's start with the one
// from its end. Only what looks broken is listed, not everything touched:
//
// - a function or type removed or renamed whose name is still used;
// - a function whose parameters changed, called in a way that no longer fits
//   (or, in C and C++, declared with other parameters than it's defined
//   with);
// - a deleted or moved file still imported or included;
// - what a program looks up only as it runs (runtime.h): a Godot function
//   or signal named in a string or a scene, a path Godot loads, a C++
//   property or signal QML uses;
// - a doc (the project's Markdown) still naming a definition removed or
//   renamed, or a file deleted or moved, as code (in backticks, or written
//   `Owner::name`): listed after everything else.
//
// It matches names, as the code map does, so each finding says "by name";
// a language server's exact check is confirm.h's (slice 2). Qt Core only, and
// no disk: the two maps hold everything it reads. Since a git commit
// (checkSince), the map from the start is made from git's copy of the files.

#pragma once

#include "codemap.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>

namespace Blast
{

// One thing that looks broken: "file > name > line - reason (how)".
struct Finding {
    enum class Kind {
        // A removed or renamed definition's name, still used here.
        StillUsed,
        // A call whose arguments no longer fit the function's parameters.
        Arguments,
        // A C or C++ declaration whose parameters differ from the definition's.
        Declaration,
        // An import or include of a file that was deleted or moved (or a
        // path Godot loads, `preload("res://enemy.gd")`).
        Import,
        // A doc's line still naming a definition removed or renamed, or a
        // file deleted or moved: `rel` is the Markdown file. No language
        // server reads docs, so none checks it. Not on the wire: phones see
        // it as any finding.
        InDocs,
    };
    Kind kind = Kind::StillUsed;
    // Where it is: the file, the name (or the import, as written), and the
    // 1-based line.
    QString rel;
    QString name;
    int line = 0;
    QString reason;
    // How it was checked: "by name" (the code map), or a language server's
    // name once one has confirmed it.
    QString how;
    // Where the removed or changed thing was defined, for a server's check:
    // in the map from the turn's start for something removed, else in the
    // one from its end. Empty for an import.
    QString definedIn;
    int definedLine = 0;
    // Found where the program looks the name up only as it runs: a string
    // Godot calls (`connect("hit", self, "_on_hit")`), a scene's
    // connection, QML reading a C++ property. No compiler sees these, and
    // no language server can check them (confirm.h leaves them as they are).
    bool atRunTime = false;

    // The same finding after the code around it moved: its file, name and
    // reason, not its line, as `rel + "\n" + name + "\n" + reason`. For "the
    // same finding never twice" and "Not a problem". Keep it so: the
    // companion protocol (24) promises phones this form, and the marks kept
    // in blast-not-a-problem.json are keyed by it. A reason worded anew
    // forgets the marks made on it.
    QString key() const;
    // "src/main.rs > alpha > 12 - alpha() was removed from src/lib.rs;
    // still called here (by name)".
    QString text() const;
};

// No more are listed; the rest are counted. Each name's places stop at
// MaxPerName: a renamed function used in 80 files is one problem, not 80.
constexpr int MaxFindings = 30;
constexpr int MaxPerName = 5;

struct Report {
    // The files the turn changed, added or deleted, sorted.
    QStringList changed;
    // What looks broken, by file and line: at most MaxFindings, and
    // MaxPerName for each name and reason.
    QList<Finding> findings;
    // How many more were found, and of which names, the most first.
    int more = 0;
    QList<std::pair<QString, int>> moreOf;
    // The changed file most used by other files, and by how many.
    QString mostUsed;
    int mostUsedBy = 0;
    // The git commit compared with, when it wasn't the turn's start:
    // "HEAD (2c63989)". Empty for a turn.
    QString since;
    // Why it couldn't compare at all ("There's no commit …"), or empty.
    QString error;
    // How many findings a language server showed to be fine (confirm.h,
    // slice 2), left out of `findings`, and the servers' names.
    int cleared = 0;
    QStringList clearedBy;

    // The answer's first line, when it checked a worktree other than the
    // tab's folder: Git::Picked::note ("From the worktree
    // ~/Documents/app-coop (branch coop-save)."). Else empty.
    QString note;

    // What the chat shows: nothing if no code changed, "No issues found for
    // blast radius" if nothing looks broken, else "blast radius has found:"
    // and a line for each finding, then what changed. Since a commit, each
    // says which, and "No code changed since HEAD (2c63989)." stands for
    // nothing. The error alone, if there is one. The note first, if there's
    // one and anything else to say.
    QString text() const;
    // What was checked, for the tool's answer, so an answer with nothing in
    // it says whether a language was covered: "Checked by name: 12 changed
    // files (GDScript 10, Godot scenes 2)." The most first. Empty when no
    // code changed, or there's an error.
    QString checked() const;

private:
    QString bodyText() const;
};

// What the changes between the two maps may have broken.
Report check(const CodeMap &before, const CodeMap &after);

// ---- Since a git commit (slice 4) ------------------------------------------

// The project's map as it was at the git commit `ref` ("HEAD", "HEAD~3", a
// branch, a hash), made from `now`, the map of `root` as it is:
// - the files changed since are read from git, and those added since are
//   left out;
// - those deleted since are put back from git, if `now` would have read
//   them;
// - every other file is `now`'s, so what `now` leaves out (too big, ignored,
//   not code) is left out of both.
// Runs git in `root` and waits for it (a few, each at most 30 s), so never
// on the window's thread.
struct AtCommit {
    // Empty when it can't be done; `error` says why.
    std::optional<CodeMap> map;
    // The commit's full hash.
    QString hash;
    QString error;
};
AtCommit mapAtCommit(const QString &root, const QString &ref, const CodeMap &now);

// blast_radius since a commit: what the changes since `ref` may have
// broken, `now` being the map of `root` as it is (CodeMap::shared(root)).
// The report's `since` names the commit, or its `error` says why it can't.
// On a worker thread, as mapAtCommit.
Report checkSince(const QString &root, const QString &ref, const CodeMap &now);

// ---- The pieces, for the tests ----------------------------------------

// The arguments a function takes, from its signature (`rel` says the
// language): at least `least`, at most `most` (-1 for no limit), not
// counting `self` and the like. Not `known` when the signature can't be
// read so.
struct Parameters {
    bool known = false;
    int least = 0;
    int most = -1;
};
Parameters parametersOf(const QString &signature, const QString &rel, bool method);

// How many arguments each call of `name` on the line `code` (of the file
// `rel`, for its language) has, in order: -1 for one that isn't clear (it
// doesn't close on the line, has named or spread arguments, or a bracket
// left open).
QList<int> argumentsAt(const QString &code, const QString &name, const QString &rel = QString());

// Whether the language of `rel` makes a call with the wrong number of
// arguments an error, so a mismatch is worth listing (not JavaScript's).
bool countsArguments(const QString &rel);

}
