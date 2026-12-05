#include "connection.h"

#include <QDateTime>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QTimer>

#include <utility>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/types.h>
#endif

using namespace Qt::StringLiterals;

namespace Lsp
{

// How much of the server's stderr is kept: its last words are what explain
// a crash.
static constexpr qsizetype StderrTailBytes = 16 * 1024;

Connection::Connection(QObject *parent)
    : QObject(parent)
{
}

Connection::~Connection()
{
    m_closed = true;
    m_pending.clear();
    stopProcess();
    for (QTcpSocket *socket : {m_socket, m_trying}) {
        if (socket) {
            socket->disconnect(this);
            socket->abort();
            // Not deleted with us: we may be deleted from inside one of its
            // own signals, which it must outlive.
            socket->setParent(nullptr);
            socket->deleteLater();
        }
    }
}

// A server's process, in a session of its own, not started yet.
QProcess *Connection::newProcess(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &environment)
{
    m_program = program;
    auto *proc = new QProcess(this);
    m_process = proc;
    proc->setProgram(program);
    proc->setArguments(arguments);
    proc->setWorkingDirectory(workingDirectory);
    proc->setProcessEnvironment(environment);
#ifdef Q_OS_UNIX
    // A session of its own, so the server and everything it starts can be
    // stopped together; default signal handlers, and none of our files open.
    QProcess::UnixProcessParameters params;
    params.flags = QProcess::UnixProcessFlag::CreateNewSession | QProcess::UnixProcessFlag::ResetSignalHandlers
        | QProcess::UnixProcessFlag::CloseFileDescriptors;
    proc->setUnixProcessParameters(params);
#endif
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(u"couldn't start %1: %2"_s.arg(m_program, proc->errorString()));
        }
    });
    return proc;
}

void Connection::keepTail(const QByteArray &bytes)
{
    m_stderrTail.append(bytes);
    if (m_stderrTail.size() > StderrTailBytes) {
        m_stderrTail.remove(0, m_stderrTail.size() - StderrTailBytes);
    }
}

void Connection::startProcess(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &environment)
{
    if (m_process || m_socket || m_closed) {
        return; // a Connection is used once; make a new one to start again
    }
    QProcess *proc = newProcess(program, arguments, workingDirectory, environment);
    proc->setProcessChannelMode(QProcess::SeparateChannels);

    connect(proc, &QProcess::started, this, [this, proc]() {
        // processId() is 0 again once it has stopped, and the session must
        // still be stopped then, so it's kept.
        m_pid = proc->processId();
        becameOpen();
    });
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        received(proc->readAllStandardOutput());
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
        keepTail(proc->readAllStandardError());
    });
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus status) {
        QPointer<Connection> self(this);
        keepTail(proc->readAllStandardError());
        received(proc->readAllStandardOutput());
        if (!self) {
            return;
        }
        finish(status == QProcess::CrashExit ? u"%1 crashed"_s.arg(label()) : u"%1 stopped (exit code %2)"_s.arg(label()).arg(exitCode));
    });
    proc->start();
}

void Connection::connectToPort(const QString &host, quint16 port)
{
    if (m_process || m_socket || m_closed) {
        return;
    }
    m_program = u"%1:%2"_s.arg(host).arg(port);
    auto *socket = new QTcpSocket(this);
    connect(socket, &QTcpSocket::connected, this, &Connection::becameOpen);
    watchSocket(socket);
    socket->connectToHost(host, port);
}

// The socket the messages go over, from now on.
void Connection::watchSocket(QTcpSocket *socket)
{
    m_socket = socket;
    connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        received(socket->readAll());
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError error) {
        if (!m_open) {
            finish(u"couldn't connect to %1: %2"_s.arg(m_program, socket->errorString()));
        } else if (error == QAbstractSocket::RemoteHostClosedError) {
            finish(u"%1 closed the connection"_s.arg(label()));
        } else {
            finish(u"%1: %2"_s.arg(label(), socket->errorString()));
        }
    });
    connect(socket, &QTcpSocket::disconnected, this, [this]() {
        finish(u"%1 closed the connection"_s.arg(label()));
    });
}

void Connection::startListening(const QString &program,
                                const QStringList &arguments,
                                const QString &workingDirectory,
                                const QProcessEnvironment &environment,
                                quint16 port,
                                int waitMs)
{
    if (m_process || m_socket || m_closed) {
        return;
    }
    QProcess *proc = newProcess(program, arguments, workingDirectory, environment);
    // Its log, on either, is only for errorTail(): the messages come by
    // the port.
    proc->setProcessChannelMode(QProcess::MergedChannels);
    m_listenPort = port;
    m_listenWaitMs = waitMs;
    connect(proc, &QProcess::started, this, [this, proc]() {
        m_pid = proc->processId();
        m_listenStartedMs = QDateTime::currentMSecsSinceEpoch();
        tryPort();
    });
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        keepTail(proc->readAllStandardOutput());
    });
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus status) {
        keepTail(proc->readAllStandardOutput());
        finish(status == QProcess::CrashExit ? u"%1 crashed"_s.arg(label()) : u"%1 stopped (exit code %2)"_s.arg(label()).arg(exitCode));
    });
    proc->start();
}

// One try at the port; another in a fifth of a second if nothing listens
// there yet.
void Connection::tryPort()
{
    if (m_closed || m_socket || m_trying) {
        return;
    }
    if (QDateTime::currentMSecsSinceEpoch() - m_listenStartedMs > m_listenWaitMs) {
        finish(u"%1 didn't listen on port %2 within %3 s"_s.arg(label()).arg(m_listenPort).arg(m_listenWaitMs / 1000.0, 0, 'g', 3));
        return;
    }
    auto *socket = new QTcpSocket(this);
    m_trying = socket;
    connect(socket, &QTcpSocket::connected, this, [this, socket]() {
        socket->disconnect(this);
        m_trying = nullptr;
        watchSocket(socket);
        becameOpen();
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this, socket]() {
        socket->disconnect(this);
        if (m_trying == socket) {
            m_trying = nullptr;
        }
        // Not from inside its own signal.
        socket->deleteLater();
        QTimer::singleShot(200, this, &Connection::tryPort);
    });
    socket->connectToHost(u"127.0.0.1"_s, m_listenPort);
}

void Connection::terminate()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
    }
}

int Connection::request(const QString &method, const QJsonValue &params, ResultHandler onResult, ErrorHandler onError)
{
    const int id = m_nextId++;
    if (m_closed) {
        // Later, not now: a caller doesn't expect its handler to run before
        // request() has even returned.
        QMetaObject::invokeMethod(
            this,
            [onError]() {
                if (onError) {
                    onError(ConnectionClosed, u"the connection to the language server is closed"_s);
                }
            },
            Qt::QueuedConnection);
        return id;
    }
    m_pending.insert(id, Pending{std::move(onResult), std::move(onError)});
    QJsonObject message{{u"id"_s, id}, {u"method"_s, method}};
    if (!params.isUndefined()) {
        message.insert(u"params"_s, params);
    }
    send(message);
    return id;
}

void Connection::notify(const QString &method, const QJsonValue &params)
{
    QJsonObject message{{u"method"_s, method}};
    if (!params.isUndefined()) {
        message.insert(u"params"_s, params);
    }
    send(message);
}

void Connection::cancel(int id)
{
    if (m_pending.remove(id)) {
        notify(u"$/cancelRequest"_s, QJsonObject{{u"id"_s, id}});
    }
}

void Connection::setName(const QString &name)
{
    m_name = name;
}

QString Connection::label() const
{
    return m_name.isEmpty() ? m_program : m_name;
}

void Connection::setSettings(const QJsonObject &bySection)
{
    m_settings = bySection;
}

void Connection::setWorkspaceFolders(const QJsonArray &folders)
{
    m_workspaceFolders = folders;
}

void Connection::close(const QString &why)
{
    finish(why.isEmpty() ? u"the connection to %1 was closed"_s.arg(label()) : why);
}

qint64 Connection::processId() const
{
    return m_pid;
}

QString Connection::errorTail() const
{
    // Without colours: Godot writes its log with them, even to a pipe.
    static const QRegularExpression colours(u"\x1b\\[[0-9;]*[A-Za-z]"_s);
    return QString::fromUtf8(m_stderrTail).remove(colours);
}

void Connection::send(const QJsonObject &message)
{
    if (m_closed) {
        return;
    }
    QJsonObject withVersion = message;
    withVersion.insert(u"jsonrpc"_s, u"2.0"_s);
    write(Framer::frame(withVersion));
}

void Connection::write(const QByteArray &bytes)
{
    if (!m_open) {
        m_outbox.append(bytes);
    } else if (m_socket) {
        // Over the port, even for a program started here.
        m_socket->write(bytes);
    } else if (m_process) {
        m_process->write(bytes);
    }
}

void Connection::becameOpen()
{
    if (m_closed) {
        return;
    }
    m_open = true;
    if (!m_outbox.isEmpty()) {
        write(std::exchange(m_outbox, {}));
    }
    Q_EMIT opened();
}

void Connection::received(const QByteArray &bytes)
{
    if (m_closed || bytes.isEmpty()) {
        return;
    }
    m_framer.append(bytes);
    // A handler may close this connection, or delete it.
    QPointer<Connection> self(this);
    QJsonObject message;
    while (!m_closed && m_framer.next(&message)) {
        handle(message);
        if (!self) {
            return;
        }
    }
    if (!m_closed && !m_framer.error().isEmpty()) {
        // There's no finding the next message in a broken stream.
        finish(m_framer.error());
    }
}

void Connection::handle(const QJsonObject &message)
{
    const QString method = message.value(u"method").toString();
    if (!method.isEmpty()) {
        if (message.contains(u"id")) {
            answerServer(message);
        } else {
            Q_EMIT notification(method, message.value(u"params"));
        }
        return;
    }
    // An answer. Ours always have a number for an id; anything else isn't
    // an answer to us.
    const QJsonValue id = message.value(u"id");
    if (!id.isDouble()) {
        return;
    }
    const auto it = m_pending.constFind(id.toInt());
    if (it == m_pending.constEnd()) {
        return; // cancelled, or never ours
    }
    const Pending pending = it.value();
    m_pending.erase(it);
    if (message.contains(u"error")) {
        const QJsonObject error = message.value(u"error").toObject();
        if (pending.onError) {
            pending.onError(error.value(u"code").toInt(), error.value(u"message").toString());
        }
    } else if (pending.onResult) {
        pending.onResult(message.value(u"result"));
    }
}

void Connection::answerServer(const QJsonObject &message)
{
    // Kognit's list (answer_server in its lsp.rs). This client only asks
    // questions: it shows nothing, edits nothing and has no settings of its
    // own beyond setSettings().
    const QString method = message.value(u"method").toString();
    const QJsonObject params = message.value(u"params").toObject();
    QJsonValue result(QJsonValue::Null);
    bool known = true;
    if (method == u"workspace/configuration") {
        // One answer per item asked for, in order.
        QJsonArray answers;
        const QJsonArray items = params.value(u"items").toArray();
        for (const QJsonValue &item : items) {
            const QString section = item.toObject().value(u"section").toString();
            answers.append(m_settings.contains(section) ? m_settings.value(section) : QJsonValue(QJsonValue::Null));
        }
        result = answers;
    } else if (method == u"workspace/workspaceFolders") {
        result = m_workspaceFolders;
    } else if (method == u"window/workDoneProgress/create" || method == u"client/registerCapability" || method == u"client/unregisterCapability"
               || method == u"window/showMessageRequest") {
        // null: noted, no choice made.
    } else if (method == u"window/showDocument") {
        result = QJsonObject{{u"success"_s, false}};
    } else if (method == u"workspace/applyEdit") {
        result = QJsonObject{{u"applied"_s, false}, {u"failureReason"_s, u"this client only asks questions"_s}};
    } else if (method.startsWith(u"workspace/") && method.endsWith(u"/refresh")) {
        // codeLens, semanticTokens, inlayHint, diagnostic…: nothing is
        // shown here, so there's nothing to redraw.
    } else {
        known = false;
    }

    QJsonObject answer{{u"id"_s, message.value(u"id")}};
    if (known) {
        answer.insert(u"result"_s, result);
    } else {
        answer.insert(u"error"_s, QJsonObject{{u"code"_s, -32601}, {u"message"_s, QString(u"Method not found: "_s + method)}});
    }
    send(answer);
}

void Connection::finish(const QString &why)
{
    if (m_closed) {
        return;
    }
    m_closed = true;
    m_open = false;
    m_outbox.clear();
    stopProcess();
    for (QTcpSocket **socket : {&m_socket, &m_trying}) {
        if (*socket) {
            (*socket)->disconnect(this);
            (*socket)->abort();
            // A handler told below may delete us, maybe from inside one of
            // the socket's own signals: it mustn't go with us then.
            (*socket)->setParent(nullptr);
            (*socket)->deleteLater();
            *socket = nullptr;
        }
    }
    // Every request still waiting is told, once; a handler may delete us.
    const QHash<int, Pending> pending = std::exchange(m_pending, {});
    QPointer<Connection> self(this);
    for (const Pending &p : pending) {
        if (p.onError) {
            p.onError(ConnectionClosed, why);
        }
        if (!self) {
            return;
        }
    }
    Q_EMIT closed(why);
}

void Connection::stopProcess()
{
    if (!m_process) {
        return;
    }
    QProcess *proc = std::exchange(m_process, nullptr);
    proc->disconnect(this);
#ifdef Q_OS_UNIX
    // The whole session, even when the server itself has already stopped:
    // what it started (cargo, say) would otherwise keep running. Its session
    // id is its pid. Never signal pid <= 1: kill(0) or kill(-1) would reach
    // this app or everything.
    //
    // This must stay synchronous: run straight from `finished`, or while the
    // server runs, never queued for later. Once the server and everything it
    // started have ended, the number is free again, and a late kill could
    // reach a new process group that happened to get it. While anything in
    // the session still runs, the number can't be reused.
    //
    // It reaches what stayed in the session: a child that makes a session or
    // group of its own (setsid, setpgid) escapes it. cargo, rustc and clangd
    // don't.
    if (m_pid > 1) {
        ::kill(static_cast<pid_t>(-m_pid), SIGKILL);
    }
#endif
    // Not deleted with us, and not waited for. We may be stopping from inside
    // one of its own signals (a handler deleting the connection), which it
    // must outlive. And a wait would hold up the window: a process stuck on
    // a slow disk can take a while to die, and the app may be stopping
    // several servers at once. Killed, it's deleted once it has ended (if the
    // app is quitting by then, it simply goes with the app).
    proc->setParent(nullptr);
    if (proc->state() == QProcess::NotRunning) {
        proc->deleteLater();
        return;
    }
    connect(proc, &QProcess::finished, proc, &QObject::deleteLater);
    connect(proc, &QProcess::errorOccurred, proc, [proc](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            proc->deleteLater(); // killed while still starting: no `finished` comes
        }
    });
    proc->kill();
}

}
