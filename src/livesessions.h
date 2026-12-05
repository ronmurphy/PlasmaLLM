#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

// The Claude Code sessions running on this computer, so Plasma LLM doesn't
// start a second Claude on a chat another one has open (in a terminal, say).
// Claude Code keeps a file per running session, ~/.claude/sessions/<pid>.json,
// with its chat id, idle or busy, its tmux pane and its name. That format is
// Claude Code's own and undocumented, so this fails open: when it can't be
// read (or on systems without /proc), no chat counts as open elsewhere.
namespace LiveSessions
{
struct Session {
    qint64 pid = 0;
    QString procStart; // the process's start time, so a reused pid doesn't count
    QString sessionId;
    QString name;
    QString status; // "idle" or "busy"
    QString tmuxWindow; // its number in tmux's status bar, e.g. "3"; empty outside tmux
    bool remoteControl = false; // also reachable from the Claude app

    bool busy() const
    {
        return status == QLatin1String("busy");
    }
    // {name, status, tmuxWindow?, remoteControl}, as phone access sends it.
    QJsonObject toJson() const;
    QVariantMap toVariant() const;
    // "DroidACP, in tmux window 3", for messages.
    QString describe() const;
};

// False when this system can't tell (no /proc).
bool supported();
// Every live session, leaving out the processes under `ownPid` (the agent this
// app runs, whose own Claudes aren't "elsewhere").
QList<Session> all(qint64 ownPid);
std::optional<Session> find(const QString &sessionId, qint64 ownPid);
// Whether that same process still runs.
bool isRunning(const Session &session);
// Asks it to end (SIGTERM, as closing its terminal would), if it is still the
// same idle process, and calls `done` once it has exited (true) or after
// `timeoutMs` (false). `context` going away cancels the call.
void close(const Session &session, QObject *context, int timeoutMs, std::function<void(bool closed)> done);
}
