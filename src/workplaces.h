#pragma once

#include "worktrees.h"

#include <QList>
#include <QString>

// Where the agent has been working in this chat: the files it edited and the
// folders its commands started in (a leading `cd DIR`), newest first. The
// code tools read the worktree of the project it works in (Git::Tracker
// decides, src/git/), and blast_radius checks each folder a turn worked in
// (since()). Reads don't count: reading a file isn't working there.
class WorkPlaces
{
public:
    struct Place {
        QString path; // absolute: a file edited, or a folder a command went to
        bool edit = false;
        int serial = 0; // counts up through the chat: what came after a mark()
    };

    // Forgets where the agent worked: a new chat, or another tab folder.
    void reset(const QString &tabFolder);
    QString tabFolder() const
    {
        return m_tracker.tabFolder();
    }

    // A file the agent edited: absolute, or relative to the tab's folder.
    void edited(const QString &path);
    // A command the agent ran: its leading `cd DIR`, if it has one.
    void commandRan(const QString &command);

    // The folder a code tool reads: its `worktree` argument, the worktree of
    // a full `path` it asks about, the one the agent works in, or the tab's.
    Git::Picked pick(const QString &argument, const QString &path) const
    {
        return m_tracker.pick(argument, path);
    }

    // Newest first, at most 500 (a long turn's, for since()).
    const QList<Place> &places() const
    {
        return m_places;
    }
    // A mark to ask since(): e.g. a turn's start.
    int mark() const
    {
        return m_serial;
    }
    // The places added after `mark`, newest first.
    QList<Place> since(int mark) const;

    // The folder a command line's leading `cd` goes to ("cd ~/x && make" →
    // the home folder's x), made absolute against `base`; empty when it
    // doesn't start with one, or goes somewhere only the shell knows ($VAR, -).
    static QString leadingCd(const QString &command, const QString &base);

private:
    void add(const QString &path, bool edit);

    QList<Place> m_places;
    int m_serial = 0;
    Git::Tracker m_tracker;
};
