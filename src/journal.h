#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QFileSystemWatcher;
class QTimer;

// The project journal, the shared memory's second stage (TASKLIST item 59):
// "where I am", written by the agents themselves with journal_write, so a
// compacted chat and the next new chat start from the agent's own words
// instead of a file of its choosing that nobody reads back.
//
// ~/.local/share/plasmallm/journal/<project>-<hash>/, one Markdown file per
// day. Outside the project, so it never reaches a repository or git status,
// and keyed by the repository, so its worktrees share one.
namespace Journal
{
struct Entry {
    QString project; // the journal's project, "plasmaLLM"
    QString day; // "2026-12-02"
    QString time; // "14:32"
    QString source; // "tab plasmaLLM · Claude", as written
    QString chatId; // the chat that wrote it, in full; empty when unknown
    QString text;
    QString file; // its day's file
    int line = 0; // its heading's line there, from 1
};

// Longer entries are refused: a few lines are what's handed back.
constexpr qsizetype MaxEntryChars = 4000;

// Every project's journals.
QString root();
// The journal folder for a project folder, keyed by its repository's first
// commit, so worktrees, clones and a moved or renamed project share one
// (git processes the first time for a folder, a few milliseconds; kept
// after); without git or a commit, by its path. A journal whose first commit
// changed is found by the project folder it recorded (folders.txt) and
// renamed, if its commits are still in the repository (a rewritten history);
// if they aren't (another project made in the same folder), it's left as it
// was and the project starts its own. Made by write(), not here.
QString folderFor(const QString &cwd);
// Records the project's folder in its journal, once the journal is there.
void record(const QString &cwd);
// What folderFor() did for this folder that the user should hear of (a
// journal found by its record, or one set aside), once; empty if nothing.
QString takeNews(const QString &cwd);
// The project's name a journal folder stands for.
QString projectOf(const QString &folder);
// Every project's journal folder.
QStringList allFolders();

// Private details out: the home folder as ~, emails, keys, the computer's
// user name and git's user.name (the global one, and `folder`'s
// repository's own) replaced.
QString clean(const QString &text, const QString &folder = {});

// Adds an entry to its day's file; false with `error` when it couldn't.
bool write(const QString &folder, const Entry &entry, QString *error = nullptr);
// A journal's entries, oldest first.
QList<Entry> read(const QString &folder);
// The newest entry, of one chat or (empty `chatId`) of any.
std::optional<Entry> newest(const QString &folder, const QString &chatId = QString());
// The newest `count` entries for which `keep` is true, oldest first.
QList<Entry> newest(const QString &folder, int count, const std::function<bool(const Entry &)> &keep);

// The entries of `folders` with every word of `query` (any case; all of
// them for an empty one), newest first; `total` counts every entry read.
QList<Entry> find(const QStringList &folders, const QString &query, int *total = nullptr);

// journal_read's answer: the newest `limit` entries of `folders`, or those
// with every word of `query` (any case). `withProject` names each one's project.
QString search(const QStringList &folders, const QString &query, int limit, bool withProject);

// Pinned notes (TASKLIST item 64): decisions and rules the user wants every
// chat in the project to keep, however many compactions and new chats
// later. In the journal's pinned.md, the user's to edit:
// "## [x] 3 · 2026-12-09 10:20 · tab plasmaLLM · Claude · chat …", then the
// note. Ticked ones go back with the journal's entries after a compaction
// and with a new chat's first message; unticked ones are kept, not sent.
struct Pin {
    int number = 0; // stays the note's while it's there
    bool ticked = true;
    QString day; // when pinned
    QString time;
    QString source; // "tab plasmaLLM · Claude", or "the user"
    QString chatId;
    QString text;
    QString file;
    int line = 0; // its heading's line, from 1
};

// A note is a few lines; what's ticked is sent again and again, so it has a
// ceiling too (about 2,000 tokens).
constexpr qsizetype MaxPinChars = 1200;
constexpr qsizetype MaxTickedChars = 8000;

QString pinsFile(const QString &folder);
// The journal's pinned notes, in the file's order.
QList<Pin> pins(const QString &folder);
// What the ticked ones come to, in characters.
qsizetype tickedChars(const QList<Pin> &pins);
// Adds a ticked note; its number, or 0 with `error` (too long, past the
// ticked ceiling, already pinned, or the file couldn't be written).
int addPin(const QString &folder, const QString &project, const Pin &pin, QString *error = nullptr);
// Ticks or unticks note `number`; false with `error` (not there, or ticking
// it would pass the ceiling).
bool setPinTicked(const QString &folder, int number, bool ticked, QString *error = nullptr);
bool removePin(const QString &folder, int number, QString *error = nullptr);
// The ticked notes as handed to an agent, oldest first, as many as fit
// under the ceiling; `count` and `left` (those that didn't fit) if wanted.
QString pinnedText(const QList<Pin> &pins, int *count = nullptr, int *left = nullptr);

// For the Journal side tab: changed() when an entry is written here, or a
// journal's files change on disk (the user's edits, another copy of the app),
// for the journals watch() was given. One for the app.
class Notifier : public QObject
{
    Q_OBJECT

public:
    static Notifier *instance();
    // Follows these journal folders and their day files (and the root, for
    // journals begun later). Up to a few hundred files.
    void watch(const QStringList &folders);
    // An entry was written by this app.
    void written();

Q_SIGNALS:
    void changed();

private:
    Notifier();
    void follow(const QString &folder);
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_settle = nullptr;
};
}
