#include "qtmessages.h"

#include "agentsession.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QPointer>
#include <QUrl>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace
{
// The same message again within this long is left out (a binding loop in a
// list's rows says it for each row).
constexpr qint64 RepeatMs = 5000;
// Messages from before a session started, given to it when it does.
constexpr int BacklogSize = 100;

QtMessageHandler s_previous = nullptr;
bool s_installed = false;
// Shared with the handler, which any thread may call.
QMutex s_mutex;
QStringList s_pending;
QHash<QString, qint64> s_lastSeen;
bool s_flushQueued = false;
// Main thread only.
QList<QPointer<AgentSession>> s_sessions;
QStringList s_backlog;
// A message logged while handling one (e.g. by the log itself) is left out.
thread_local bool t_inside = false;

void flush()
{
    QStringList lines;
    {
        QMutexLocker lock(&s_mutex);
        lines.swap(s_pending);
        s_flushQueued = false;
    }
    for (const QString &line : std::as_const(lines)) {
        for (const QPointer<AgentSession> &session : std::as_const(s_sessions)) {
            if (session) {
                session->logNote(line);
            }
        }
        s_backlog.append(line);
    }
    while (s_backlog.size() > BacklogSize) {
        s_backlog.removeFirst();
    }
}

void handler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (s_previous) {
        s_previous(type, context, message);
    } else {
        std::fprintf(stderr, "%s\n", qPrintable(qFormatLogMessage(type, context, message)));
    }
    // console.log, console.info and debug output stay out: the window's
    // --verbose output alone is a lot. Without the app (at exit, when this
    // file's lists may be gone already) messages only go on.
    if (t_inside || type == QtDebugMsg || type == QtInfoMsg || !QCoreApplication::instance()) {
        return;
    }
    t_inside = true;
    QString text = (type == QtWarningMsg ? u"warning: "_s : u"error: "_s) + message;
    // console.warn and console.error say where they were called from.
    if (context.file && context.line > 0) {
        const QString file = QFileInfo(QUrl(QString::fromUtf8(context.file)).path()).fileName();
        if (!file.isEmpty() && !message.contains(file)) {
            text += u" (%1:%2)"_s.arg(file).arg(context.line);
        }
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool queue = false;
    {
        QMutexLocker lock(&s_mutex);
        const auto seen = s_lastSeen.constFind(text);
        const bool repeat = seen != s_lastSeen.cend() && now - *seen < RepeatMs;
        if (s_lastSeen.size() > 1000) {
            s_lastSeen.clear();
        }
        s_lastSeen.insert(text, now);
        if (!repeat) {
            s_pending.append(u"qml  "_s + text);
            queue = !s_flushQueued;
            s_flushQueued = true;
        }
    }
    if (queue) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), &flush, Qt::QueuedConnection);
    }
    t_inside = false;
}
}

namespace QtMessages
{
void follow(AgentSession *session)
{
    if (QCoreApplication::applicationName() != u"plasmallm-preview"_s) {
        return;
    }
    if (!s_installed) {
        s_installed = true;
        s_previous = qInstallMessageHandler(handler);
    }
    for (const QString &line : std::as_const(s_backlog)) {
        session->logNote(u"qml  (before this tab started) "_s + line.mid(5));
    }
    s_sessions.append(session);
}

void unfollow(AgentSession *session)
{
    s_sessions.removeAll(session);
}
}
