#include "livesessions.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

using namespace Qt::StringLiterals;

namespace
{
constexpr qint64 MaxEntryBytes = 64 * 1024;
constexpr int PollMs = 200;
constexpr int TmuxTimeoutMs = 1000;

QString sessionsDir()
{
    const QString config = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    return (config.isEmpty() ? QDir::homePath() + u"/.claude"_s : config) + u"/sessions"_s;
}

// The fields of /proc/<pid>/stat after the command name (which may hold
// spaces): index 0 is field 3, the state.
QStringList procStat(qint64 pid)
{
    QFile file(u"/proc/%1/stat"_s.arg(pid));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray data = file.readAll();
    const qsizetype close = data.lastIndexOf(')');
    if (close < 0) {
        return {};
    }
    return QString::fromLatin1(data.mid(close + 2)).split(u' ', Qt::SkipEmptyParts);
}

// The window number tmux's status bar shows, for each pane ("%6" -> "3").
// Claude Code's session file names the window by tmux's own id ("@1" in
// "claude:@1.%6"), which isn't that number, so tmux is asked. Empty when tmux
// can't say (not installed, no server).
QHash<QString, QString> tmuxWindowNumbers()
{
    // Tests stand in a fake for tmux.
    QStringList command = QProcess::splitCommand(qEnvironmentVariable("PLASMALLM_TMUX_COMMAND"));
    if (command.isEmpty()) {
        command = {u"tmux"_s};
    }
    const QString program = command.takeFirst();
    QProcess tmux;
    tmux.start(program, command + QStringList{u"list-panes"_s, u"-a"_s, u"-F"_s, u"#{pane_id} #{window_index}"_s});
    if (!tmux.waitForFinished(TmuxTimeoutMs) || tmux.exitStatus() != QProcess::NormalExit || tmux.exitCode() != 0) {
        tmux.kill();
        tmux.waitForFinished(100);
        return {};
    }
    QHash<QString, QString> out;
    const QStringList lines = QString::fromUtf8(tmux.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList fields = line.split(u' ');
        if (fields.size() == 2) {
            out.insert(fields[0], fields[1]);
        }
    }
    return out;
}

bool descendsFrom(qint64 pid, qint64 ancestor)
{
    if (ancestor <= 0) {
        return false;
    }
    for (int depth = 0; pid > 1 && depth < 64; ++depth) {
        if (pid == ancestor) {
            return true;
        }
        pid = procStat(pid).value(1).toLongLong(); // field 4, the parent
    }
    return false;
}
}

QJsonObject LiveSessions::Session::toJson() const
{
    QJsonObject out{{u"name"_s, name}, {u"status"_s, status}, {u"remoteControl"_s, remoteControl}};
    if (!tmuxWindow.isEmpty()) {
        out.insert(u"tmuxWindow"_s, tmuxWindow);
    }
    return out;
}

QVariantMap LiveSessions::Session::toVariant() const
{
    return QVariantMap{{u"name"_s, name},
                       {u"status"_s, status},
                       {u"busy"_s, busy()},
                       {u"tmuxWindow"_s, tmuxWindow},
                       {u"remoteControl"_s, remoteControl},
                       {u"describe"_s, describe()}};
}

QString LiveSessions::Session::describe() const
{
    QStringList parts;
    if (!name.isEmpty()) {
        parts.append(name);
    }
    if (!tmuxWindow.isEmpty()) {
        parts.append(u"in tmux window %1"_s.arg(tmuxWindow));
    }
    if (remoteControl) {
        parts.append(u"reachable from the Claude app"_s);
    }
    return parts.join(u", "_s);
}

bool LiveSessions::supported()
{
    return QFileInfo::exists(u"/proc/self/stat"_s);
}

QList<LiveSessions::Session> LiveSessions::all(qint64 ownPid)
{
    QList<Session> out;
    if (!supported()) {
        return out;
    }
    static const QRegularExpression tmuxPane(u"%\\d+$"_s);
    std::optional<QHash<QString, QString>> windowNumbers; // asked once, when needed
    const QDir dir(sessionsDir());
    const QStringList files = dir.entryList({u"*.json"_s}, QDir::Files);
    for (const QString &name : files) {
        QFile file(dir.filePath(name));
        if (file.size() > MaxEntryBytes || !file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonObject entry = QJsonDocument::fromJson(file.readAll()).object();
        Session session;
        session.pid = entry.value(u"pid").toInteger();
        session.procStart = entry.value(u"procStart").toString();
        session.sessionId = entry.value(u"sessionId").toString();
        if (session.pid <= 0 || session.procStart.isEmpty() || session.sessionId.isEmpty()) {
            continue;
        }
        if (!isRunning(session) || descendsFrom(session.pid, ownPid)) {
            continue; // left over from a Claude that crashed, or our own agent's
        }
        session.name = entry.value(u"name").toString().simplified().left(80);
        // Anything but idle (busy, waiting for an approval) is mid-turn.
        const QString status = entry.value(u"status").toString();
        session.status = status.isEmpty() || status == u"idle"_s ? u"idle"_s : u"busy"_s;
        const QRegularExpressionMatch pane = tmuxPane.match(entry.value(u"tmux").toString());
        if (pane.hasMatch()) {
            if (!windowNumbers) {
                windowNumbers = tmuxWindowNumbers();
            }
            session.tmuxWindow = windowNumbers->value(pane.captured());
        }
        session.remoteControl = !entry.value(u"bridgeSessionId").toString().isEmpty();
        out.append(session);
    }
    return out;
}

std::optional<LiveSessions::Session> LiveSessions::find(const QString &sessionId, qint64 ownPid)
{
    if (sessionId.isEmpty()) {
        return std::nullopt;
    }
    const QList<Session> sessions = all(ownPid);
    for (const Session &session : sessions) {
        if (session.sessionId == sessionId) {
            return session;
        }
    }
    return std::nullopt;
}

bool LiveSessions::isRunning(const Session &session)
{
    const QStringList stat = procStat(session.pid);
    // Field 22 is the start time; a zombie has exited already.
    return !stat.isEmpty() && stat.value(0) != u"Z"_s && stat.value(19) == session.procStart;
}

void LiveSessions::close(const Session &session, QObject *context, int timeoutMs, std::function<void(bool closed)> done)
{
    // Read again: it must still be the same process, and idle.
    std::optional<Session> now;
    for (const Session &candidate : all(0)) {
        if (candidate.pid == session.pid && candidate.procStart == session.procStart) {
            now = candidate;
        }
    }
    if (!now) {
        done(true); // gone already
        return;
    }
    if (now->busy()) {
        done(false);
        return;
    }
#ifdef Q_OS_UNIX
    ::kill(pid_t(session.pid), SIGTERM);
#endif
    auto *timer = new QTimer(context);
    timer->setInterval(PollMs);
    QElapsedTimer clock;
    clock.start();
    QObject::connect(timer, &QTimer::timeout, context, [timer, session, clock, timeoutMs, done] {
        const bool closed = !isRunning(session);
        if (!closed && clock.elapsed() < timeoutMs) {
            return;
        }
        timer->stop();
        timer->deleteLater();
        done(closed);
    });
    timer->start();
}
