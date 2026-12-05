#include "server.h"

#include "connection.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QMetaObject>
#include <QPointer>
#include <QProcessEnvironment>
#include <QTcpServer>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace Lsp
{

static QTimer *singleShotTimer(QObject *parent)
{
    auto *timer = new QTimer(parent);
    timer->setSingleShot(true);
    return timer;
}

// "10 minutes", or "0.3 s" for the tests' short times.
static QString duration(int ms)
{
    if (ms >= 60 * 1000) {
        return u"%1 minutes"_s.arg(ms / (60 * 1000));
    }
    return u"%1 s"_s.arg(ms / 1000.0);
}

// Whether two paths name one folder: written out in full (links and `..`
// resolved), and with case ignored where the disk usually ignores it.
static bool sameFolder(const QString &a, const QString &b)
{
    auto full = [](const QString &path) {
        const QFileInfo info(path);
        const QString canonical = info.canonicalFilePath();
        return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
    };
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return full(a).compare(full(b), Qt::CaseInsensitive) == 0;
#else
    return full(a) == full(b);
#endif
}

// The last `count` lines of a text.
static QString lastLines(const QString &text, int count)
{
    const QStringList lines = text.split(u'\n');
    return lines.size() > count ? lines.mid(lines.size() - count).join(u'\n') : text;
}

Server::Server(const ServerSpec &spec, const QString &root, const Timing &timing, QObject *parent)
    : QObject(parent)
    , m_spec(spec)
    , m_root(root)
    , m_timing(timing)
{
    m_readyTimer = singleShotTimer(this);
    connect(m_readyTimer, &QTimer::timeout, this, &Server::checkReady);

    m_startTimer = singleShotTimer(this);
    connect(m_startTimer, &QTimer::timeout, this, [this]() {
        if (m_state == State::Starting && m_connection) {
            m_connection->close(u"%1 didn't answer within %2 of starting"_s.arg(name(), duration(m_timing.startTimeoutMs)));
        }
    });

    m_idleTimer = singleShotTimer(this);
    connect(m_idleTimer, &QTimer::timeout, this, &Server::idle);

    // The polite stop's steps: `exit` if `shutdown` went unanswered, then a
    // kill if `exit` didn't end it.
    m_stopTimer = singleShotTimer(this);
    connect(m_stopTimer, &QTimer::timeout, this, [this]() {
        if (m_state != State::Stopping || !m_connection) {
            return;
        }
        if (!m_exitSent) {
            sendExit();
        } else {
            m_connection->close(m_stopReason);
        }
    });

    m_failedTimer = singleShotTimer(this);
    connect(m_failedTimer, &QTimer::timeout, this, [this]() {
        if (m_state == State::Failed) {
            m_failure.clear();
            setState(State::Stopped);
        }
    });
}

Server::~Server()
{
    // Quietly: nobody is told (see the header).
    m_queue.clear();
    m_sent.clear();
    if (m_connection) {
        m_connection->disconnect(this);
        // A Connection may be deleted even from inside its own handlers.
        delete std::exchange(m_connection, nullptr);
    }
}

qint64 Server::nowMs() const
{
    return m_startedAt.isValid() ? m_startedAt.elapsed() : 0;
}

void Server::setState(State state)
{
    if (state != m_state) {
        m_state = state;
        Q_EMIT stateChanged(state);
    }
}

void Server::start()
{
    if (m_killing) {
        return;
    }
    if (m_state == State::Stopped) {
        launch();
    } else if (m_state == State::Stopping) {
        m_startAgain = true;
    }
}

// A port nothing listens on now, other than `avoid`, or 0.
static quint16 freePort(quint16 avoid)
{
    for (int i = 0; i < 5; ++i) {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0) && probe.serverPort() != avoid) {
            return probe.serverPort();
        }
    }
    return 0;
}

void Server::launch(bool own)
{
    m_own = m_spec.listens && !m_spec.program.isEmpty() && (own || m_spec.port == 0);
    m_capabilities = QJsonObject();
    m_work.clear();
    m_quiescent = -1;
    m_statusMessage.clear();
    m_exitSent = false;
    m_startAgain = false;
    m_refused = false;
    m_opened = false;
    m_stopReason.clear();
    m_startedAt.start();
    m_lastChangeMs = 0;

    auto *connection = new Connection(this);
    m_connection = connection;
    connection->setName(name());
    connection->setSettings(m_spec.settings);
    connection->setWorkspaceFolders(QJsonArray{workspaceFolder()});
    connect(connection, &Connection::opened, this, [this]() {
        m_opened = true;
    });
    connect(connection, &Connection::notification, this, &Server::noted);
    connect(connection, &Connection::closed, this, &Server::connectionClosed);
    setState(State::Starting);

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const auto &[name, value] : std::as_const(m_spec.environment)) {
        environment.insert(name, value);
    }
    QPointer<Connection> alive(connection);
    if (m_own) {
        // Its time to answer `initialize` counts once it listens.
        connect(connection, &Connection::opened, this, [this, connection]() {
            if (m_connection == connection && m_state == State::Starting) {
                m_startTimer->start(m_timing.startTimeoutMs);
            }
        });
        const quint16 port = freePort(m_spec.port);
        if (port == 0) {
            connection->close(u"%1 couldn't be started: no free port to listen on"_s.arg(name()));
        } else {
            QStringList arguments = m_spec.arguments;
            for (QString &argument : arguments) {
                argument.replace(u"{port}"_s, QString::number(port));
            }
            connection->startListening(m_spec.program, arguments, m_root, environment, port, m_timing.listenWaitMs);
        }
    } else if (!m_spec.program.isEmpty() && !m_spec.listens) {
        connection->startProcess(m_spec.program, m_spec.arguments, m_root, environment);
    } else {
        connection->connectToPort(u"127.0.0.1"_s, m_spec.port);
    }
    if (!alive || m_connection != connection) {
        return; // it failed at once, and connectionClosed() has dealt with it
    }
    initialize();
    if (!m_own) {
        m_startTimer->start(m_timing.startTimeoutMs);
    }
}

QJsonObject Server::workspaceFolder() const
{
    return QJsonObject{{u"uri"_s, QUrl::fromLocalFile(m_root).toString()}, {u"name"_s, QFileInfo(m_root).fileName()}};
}

void Server::initialize()
{
    // What this client can do: ask where things are defined, used and
    // implemented. Not completion, hovers or edits: it only answers the
    // agent's tools.
    const QJsonObject capabilities{
        // A QString is UTF-16, so columns need no converting.
        {u"general"_s, QJsonObject{{u"positionEncodings"_s, QJsonArray{u"utf-16"_s}}}},
        {u"textDocument"_s,
         QJsonObject{
             {u"synchronization"_s, QJsonObject{{u"dynamicRegistration"_s, false}}},
             {u"definition"_s, QJsonObject{{u"dynamicRegistration"_s, false}, {u"linkSupport"_s, true}}},
             {u"references"_s, QJsonObject{{u"dynamicRegistration"_s, false}}},
             {u"implementation"_s, QJsonObject{{u"dynamicRegistration"_s, false}, {u"linkSupport"_s, true}}},
         }},
        {u"workspace"_s,
         QJsonObject{
             {u"configuration"_s, true},
             {u"workspaceFolders"_s, true},
             // Files changed on disk are sent as they're noticed.
             {u"didChangeWatchedFiles"_s, QJsonObject{{u"dynamicRegistration"_s, false}}},
         }},
        // "Tell me when you're working": what readiness is read from.
        {u"window"_s, QJsonObject{{u"workDoneProgress"_s, true}}},
        // rust-analyzer says it's idle only when asked to.
        {u"experimental"_s, QJsonObject{{u"serverStatusNotification"_s, true}}},
    };
    QJsonObject params{
        {u"processId"_s, QCoreApplication::applicationPid()},
        {u"clientInfo"_s, QJsonObject{{u"name"_s, u"Plasma LLM"_s}}},
        {u"rootUri"_s, QUrl::fromLocalFile(m_root).toString()},
        // The old way of saying it, which Godot reads first.
        {u"rootPath"_s, QDir::toNativeSeparators(m_root)},
        {u"workspaceFolders"_s, QJsonArray{workspaceFolder()}},
        {u"capabilities"_s, capabilities},
        {u"trace"_s, u"off"_s},
    };
    if (!m_spec.initializationOptions.isEmpty()) {
        params.insert(u"initializationOptions"_s, m_spec.initializationOptions);
    }

    QPointer<Server> self(this);
    Connection *connection = m_connection;
    connection->request(
        u"initialize"_s,
        params,
        [self, connection](const QJsonValue &result) {
            if (self && self->m_connection == connection) {
                self->initialized(result);
            }
        },
        [self, connection](int code, const QString &message) {
            if (!self || self->m_connection != connection || code == Connection::ConnectionClosed) {
                return; // a closed connection is dealt with by connectionClosed()
            }
            connection->close(u"%1 refused to start: %2"_s.arg(self->name(), message));
        });
}

void Server::initialized(const QJsonValue &result)
{
    m_startTimer->stop();
    m_capabilities = result.toObject().value(u"capabilities").toObject();
    m_connection->notify(u"initialized"_s, QJsonObject());
    setState(State::Loading);
    flushQueue();
    touch();
    checkReady();
}

int Server::request(const QString &method, const QJsonValue &params, ResultHandler onResult, ErrorHandler onError)
{
    const int ticket = m_nextTicket++;
    if (m_state == State::Failed || m_killing) {
        failLater(onError, m_killing ? u"%1 was stopped"_s.arg(name()) : m_failure);
        return ticket;
    }
    Queued item{ticket, method, params, std::move(onResult), std::move(onError)};
    if (m_state == State::Loading || m_state == State::Ready) {
        send(item);
        touch();
    } else {
        m_queue.append(std::move(item));
        start();
    }
    return ticket;
}

void Server::notify(const QString &method, const QJsonValue &params)
{
    if (m_state == State::Loading || m_state == State::Ready) {
        m_connection->notify(method, params);
    } else {
        // For the next start, with the request that will start it. While
        // Failed too: the generation doesn't change when that ends, so a
        // document shown now must still reach the next start.
        m_queue.append(Queued{0, method, params, nullptr, nullptr});
    }
}

void Server::failLater(const ErrorHandler &onError, const QString &why)
{
    if (!onError) {
        return;
    }
    // Later, not now: a caller doesn't expect its handler to run before
    // request() has returned.
    QMetaObject::invokeMethod(
        this,
        [onError, why]() {
            onError(Connection::ConnectionClosed, why);
        },
        Qt::QueuedConnection);
}

void Server::cancel(int ticket)
{
    for (int i = 0; i < m_queue.size(); ++i) {
        if (m_queue.at(i).ticket == ticket) {
            m_queue.removeAt(i);
            return;
        }
    }
    if (const auto it = m_sent.constFind(ticket); it != m_sent.constEnd()) {
        if (m_connection) {
            m_connection->cancel(it.value());
        }
        m_sent.erase(it);
    }
}

void Server::send(const Queued &item)
{
    if (item.ticket == 0) {
        m_connection->notify(item.method, item.params);
        return;
    }
    // The server's own bookkeeping comes first, the caller's handler last:
    // that handler may delete this server.
    QPointer<Server> self(this);
    const int ticket = item.ticket;
    auto answered = [self, ticket]() {
        if (self) {
            self->m_sent.remove(ticket);
            self->touch();
        }
    };
    const ResultHandler onResult = item.onResult;
    const ErrorHandler onError = item.onError;
    const int id = m_connection->request(
        item.method,
        item.params,
        [answered, onResult](const QJsonValue &result) {
            answered();
            if (onResult) {
                onResult(result);
            }
        },
        [answered, onError](int code, const QString &message) {
            answered();
            if (onError) {
                onError(code, message);
            }
        });
    m_sent.insert(ticket, id);
}

void Server::flushQueue()
{
    const QList<Queued> queue = std::exchange(m_queue, {});
    for (const Queued &item : queue) {
        send(item);
    }
}

QList<Server::Queued> Server::takeQueue(bool serverLost)
{
    // Taken before anyone is told, so whatever is asked from here on (from
    // a stateChanged slot, or a handler retrying) is for the next start.
    QList<Queued> queue = std::exchange(m_queue, {});
    // The documents queued to be shown are dropped with it. They, or what
    // the server itself was shown, are lost: the manager must show them
    // again, so the generation changes.
    const bool documents = std::any_of(queue.cbegin(), queue.cend(), [](const Queued &item) {
        return item.ticket == 0;
    });
    if (serverLost || documents) {
        ++m_generation;
    }
    return queue;
}

bool Server::failRequests(const QList<Queued> &lost, const QString &why)
{
    // Each request is told, once. A handler may delete this server: then
    // the caller must touch nothing of it.
    QPointer<Server> self(this);
    for (const Queued &item : lost) {
        if (item.ticket != 0 && item.onError) {
            item.onError(Connection::ConnectionClosed, why);
            if (!self) {
                return false;
            }
        }
    }
    return true;
}

void Server::touch()
{
    if (m_state == State::Loading || m_state == State::Ready) {
        m_idleTimer->start(m_timing.idleMs);
    }
}

void Server::idle()
{
    if (!m_sent.isEmpty()) {
        touch(); // still answering: not idle
        return;
    }
    stopWith(u"%1 was stopped after %2 unused"_s.arg(name(), duration(m_timing.idleMs)));
}

void Server::stop()
{
    stopWith(u"%1 was stopped"_s.arg(name()));
}

void Server::stopWith(const QString &why)
{
    switch (m_state) {
    case State::Stopped:
    case State::Failed:
    case State::Stopping:
        return;
    case State::Starting: {
        // Nothing to be polite to yet. What waited for it is for a server
        // that won't now run.
        m_stopReason = why;
        const QList<Queued> lost = takeQueue(true);
        setState(State::Stopping);
        if (!failRequests(lost, why)) {
            return;
        }
        if (m_connection) {
            m_connection->close(why);
        }
        return;
    }
    case State::Loading:
    case State::Ready:
        break;
    }
    m_stopReason = why;
    // What it was shown goes with it; anything asked from now on is for the
    // next start.
    ++m_generation;
    setState(State::Stopping);
    m_idleTimer->stop();
    m_readyTimer->stop();
    QPointer<Server> self(this);
    Connection *connection = m_connection;
    auto then = [self, connection]() {
        if (self && self->m_connection == connection && self->m_state == State::Stopping && !self->m_exitSent) {
            self->sendExit();
        }
    };
    connection->request(
        u"shutdown"_s,
        QJsonValue(QJsonValue::Undefined),
        [then](const QJsonValue &) {
            then();
        },
        [then](int, const QString &) {
            then();
        });
    m_stopTimer->start(m_timing.shutdownMs);
}

void Server::sendExit()
{
    m_exitSent = true;
    m_connection->notify(u"exit"_s);
    // Godot's editor ignores `exit` (and answers that it doesn't know
    // `shutdown`), so ours is asked to stop as a program is. The user's own
    // editor, reached by its port, is never asked.
    if (m_own) {
        m_connection->terminate();
    }
    m_stopTimer->start(m_timing.exitMs);
}

void Server::kill()
{
    const QString why = u"%1 was stopped"_s.arg(name());
    QPointer<Server> self(this);
    // Until this is over, what the failed handlers ask for fails too: a
    // manager retrying mustn't start it again behind the kill (at quit).
    m_killing = true;
    m_startAgain = false;
    // A running server loses what it was shown, unless a stop already
    // counted that.
    const QList<Queued> lost = takeQueue(m_connection && m_state != State::Stopping);
    if (m_connection) {
        m_stopReason = why;
        setState(State::Stopping);
    }
    if (!failRequests(lost, why)) {
        return;
    }
    if (m_connection) {
        // Its requests are told, then connectionClosed() makes it Stopped.
        m_connection->close(why);
        if (!self) {
            return;
        }
    }
    m_killing = false;
}

void Server::dropConnection()
{
    m_startTimer->stop();
    m_readyTimer->stop();
    m_idleTimer->stop();
    m_stopTimer->stop();
    if (!m_connection) {
        return;
    }
    Connection *connection = std::exchange(m_connection, nullptr);
    connection->disconnect(this);
    // Later, and not with us: we're likely inside its closed() signal.
    connection->setParent(nullptr);
    connection->deleteLater();
}

void Server::connectionClosed(const QString &why)
{
    const State was = m_state;
    const QString errorTail = m_connection ? m_connection->errorTail().trimmed() : QString();
    // Refused rather than crashed: Godot with another project open, or a
    // port that never opened (its editor isn't open). A Godot that opens and
    // then doesn't answer is still a crash, so questions don't each wait out
    // the start's time limit.
    const bool own = std::exchange(m_own, false);
    const bool refused = std::exchange(m_refused, false) || (!own && (m_spec.program.isEmpty() || m_spec.listens) && !m_opened);
    const QString endedTail = lastLines(errorTail, EndedTailLines);
    dropConnection();
    // Requests sent were each told by the connection (ConnectionClosed).
    m_sent.clear();
    QPointer<Server> self(this);

    if (was == State::Stopping) {
        setState(State::Stopped);
        Q_EMIT ended(m_stopReason.isEmpty() ? why : m_stopReason, endedTail);
        if (!self) {
            return;
        }
        // Asked for while it was stopping: start again for it.
        const bool wanted = std::any_of(m_queue.cbegin(), m_queue.cend(), [](const Queued &item) {
            return item.ticket != 0;
        });
        if (m_startAgain || wanted) {
            launch();
        }
        return;
    }

    // The user's editor doesn't serve this folder (it isn't open, or has
    // another folder open): ours, then, at once, for what waits.
    if (refused && !own && m_spec.listens && !m_spec.program.isEmpty()) {
        launch(true);
        return;
    }

    // A crash: it stopped, couldn't start, refused, didn't answer, or broke
    // the stream. Whatever it had been shown went with it.
    const QList<Queued> lost = takeQueue(true);
    if (refused) {
        // Cheap to try again, and it may be right next time (the user opens
        // the editor, or this project in it), so not counted as a crash.
        m_failure = why;
        m_failedTimer->start(m_timing.refusedMs);
        setState(State::Failed);
        if (!failRequests(lost, why)) {
            return;
        }
        Q_EMIT ended(why, endedTail);
        return;
    }
    const bool again = m_lastCrash.isValid() && m_lastCrash.elapsed() < m_timing.crashWindowMs;
    m_lastCrash.start();
    if (again) {
        // Its stderr usually says why better than an exit code does: its
        // last few lines.
        m_failure = errorTail.isEmpty() ? why : QString(why + u"\n"_s + lastLines(errorTail, 5));
        m_failedTimer->start(m_timing.crashWindowMs);
        setState(State::Failed);
    } else {
        // The next request starts it again.
        setState(State::Stopped);
    }
    // What waited for this start fails.
    if (!failRequests(lost, again ? m_failure : why)) {
        return;
    }
    Q_EMIT ended(why, endedTail);
}

void Server::noted(const QString &method, const QJsonValue &params)
{
    const QJsonObject p = params.toObject();
    if (method == u"$/progress") {
        // A token is a string or a number; as text either will do.
        const QJsonValue tokenValue = p.value(u"token");
        const QString token = tokenValue.isString() ? tokenValue.toString() : QString::number(tokenValue.toInteger());
        const QJsonObject value = p.value(u"value").toObject();
        const QString kind = value.value(u"kind").toString();
        if (kind == u"begin") {
            Work work;
            work.title = value.value(u"title").toString();
            work.message = value.value(u"message").toString();
            work.percentage = value.contains(u"percentage") ? value.value(u"percentage").toInt() : -1;
            m_work.insert(token, work);
            m_lastChangeMs = nowMs();
        } else if (kind == u"report") {
            // In between: what it says changes, not whether it's busy.
            if (auto it = m_work.find(token); it != m_work.end()) {
                if (value.contains(u"message")) {
                    it->message = value.value(u"message").toString();
                }
                if (value.contains(u"percentage")) {
                    it->percentage = value.value(u"percentage").toInt();
                }
            }
        } else if (kind == u"end") {
            m_work.remove(token);
            m_lastChangeMs = nowMs();
        }
        checkReady();
    } else if (method == u"experimental/serverStatus") {
        // rust-analyzer's own word on whether it's idle.
        m_quiescent = p.value(u"quiescent").toBool() ? 1 : 0;
        m_statusMessage = p.value(u"message").toString();
        m_lastChangeMs = nowMs();
        checkReady();
    } else if (method == u"gdscript_client/changeWorkspace") {
        // Godot's editor serves the one project it has open, whatever it's
        // asked, and names it (before answering `initialize`) when that isn't
        // the one asked about. Its answers would be about another project's
        // files, so that's a refusal, not a server.
        const QString theirs = p.value(u"path").toString();
        if (m_connection && !theirs.isEmpty() && !sameFolder(theirs, m_root)) {
            m_refused = true;
            m_connection->close(u"%1 has another project open (%2), not this one: open this project in the Godot editor, or close the other one"_s
                                    .arg(name(), QDir::toNativeSeparators(theirs)));
            return; // and this may be gone
        }
    }
    Q_EMIT notification(method, params);
}

void Server::checkReady()
{
    if (m_state != State::Loading && m_state != State::Ready) {
        return;
    }
    if (!m_work.isEmpty() || m_quiescent == 0) {
        m_readyTimer->stop();
        setState(State::Loading);
        return;
    }
    // Calm, but maybe not for long enough yet.
    const qint64 now = nowMs();
    const qint64 wait = std::max<qint64>(m_timing.earliestReadyMs - now, m_timing.settleMs - (now - m_lastChangeMs));
    if (wait > 0) {
        setState(State::Loading);
        m_readyTimer->start(static_cast<int>(wait));
        return;
    }
    setState(State::Ready);
}

QString Server::busyWith() const
{
    if (m_state == State::Starting) {
        return u"starting"_s;
    }
    if (m_state != State::Loading) {
        return QString();
    }
    QStringList parts;
    for (const Work &work : m_work) {
        QString part = work.title;
        if (!work.message.isEmpty()) {
            part += part.isEmpty() ? work.message : QString(u": "_s + work.message);
        }
        if (work.percentage >= 0) {
            part += u" (%1 %)"_s.arg(work.percentage);
        }
        parts.append(part);
    }
    parts.sort();
    if (parts.isEmpty() && m_quiescent == 0 && !m_statusMessage.isEmpty()) {
        parts.append(m_statusMessage);
    }
    return parts.isEmpty() ? u"loading the project"_s : parts.join(u"; "_s);
}

qint64 Server::processId() const
{
    return m_connection ? m_connection->processId() : 0;
}

}
