// One language server's life: starting it, knowing when it has finished
// loading the project, stopping it politely, and what to do when it
// crashes (docs/lsp-tools.md, slice 2). Questions and answers, and which
// server serves which file, are the manager's (slice 3).
//
// - It starts on the first request, and requests wait until `initialize` is
//   answered, as LSP requires.
// - Ready means it can answer truly: nothing reported in progress for a
//   moment, rust-analyzer not saying it's busy, and a moment past its start
//   (Kognit's rule, its `Readiness`). It can go back to loading when new
//   work begins.
// - Nobody asking anything for Timing::idleMs stops it, politely:
//   `shutdown`, then `exit`, then a kill, on timers. Nothing waits on the
//   window's thread. Idle counts from the last request answered, even
//   while it's still loading: ten minutes is far longer than any load, and
//   a server stuck "loading" must still go.
// - After a crash it starts again on the next request. A second crash
//   within Timing::crashWindowMs makes it Failed for that long, with why.
// - Don't delete a Server from inside its own signals (stateChanged,
//   notification, ended): use deleteLater(). A request's handler may
//   delete it.

#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QTimer;

namespace Lsp
{

class Connection;

// How to reach one server.
struct ServerSpec {
    QString name; // for messages: "clangd"
    // A program talked to over its stdin and stdout…
    QString program;
    QStringList arguments;
    // …or, with no program, a server already listening on 127.0.0.1 (Godot's
    // editor).
    quint16 port = 0;
    // …or, with `listens`, a program that serves on a port of its own
    // (Godot without its editor): started with "{port}" in its arguments
    // made a free port (never `port`), and talked to there once it
    // listens. With `port` as well, that port is tried first (the user's
    // own Godot editor, when it has this folder open), and the program
    // started only when nothing answers there or what does has another
    // folder open. Each start tries the port first again.
    bool listens = false;
    // Added to the program's environment.
    QList<std::pair<QString, QString>> environment;
    QJsonObject initializationOptions;
    // What workspace/configuration answers, by section (rust-analyzer's).
    QJsonObject settings;
};

// The times, in ms. The tests make them short.
struct Timing {
    // No server counts as ready sooner than this after it started: one that
    // reports its loading needs a moment to begin doing so.
    int earliestReadyMs = 1500;
    // How long nothing must have been in progress: one job often ends a
    // moment before the next begins.
    int settleMs = 500;
    // How long it gets to answer `initialize`.
    int startTimeoutMs = 30 * 1000;
    // How long a program that listens (Godot without its editor) has to
    // open its port first: a project it has never opened has its assets
    // imported before that.
    int listenWaitMs = 3 * 60 * 1000;
    // Nobody asking anything for this long stops it: it holds the whole
    // project in memory.
    int idleMs = 10 * 60 * 1000;
    // The polite stop: how long `shutdown` may take, then `exit`.
    int shutdownMs = 2000;
    int exitMs = 1000;
    // Two crashes this close together make it Failed, for this long.
    int crashWindowMs = 60 * 1000;
    // A refusal (Godot with another project open, or no editor on its port)
    // isn't a crash: it's Failed only this long, so what waited for that
    // start gets the refusal rather than starting it again at once.
    int refusedMs = 2000;
    // The manager's: how long a question waits for its server to be ready
    // before the answer is "still loading", then how long for the answer.
    // Together about a minute, since the agent's tool call can't wait
    // much longer (the plan's "Never wait long").
    int readyWaitMs = 45 * 1000;
    int answerWaitMs = 15 * 1000;
};

class Server : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Stopped, // not running; a request starts it
        Starting, // started, `initialize` not answered yet
        Loading, // answering, but still reading the project
        Ready,
        Stopping, // the polite stop is under way
        Failed, // crashed twice in a row; requests fail at once, for a while
    };
    Q_ENUM(State)

    // How much of its stderr ended() passes on.
    static constexpr int EndedTailLines = 20;

    using ResultHandler = std::function<void(const QJsonValue &result)>;
    using ErrorHandler = std::function<void(int code, const QString &message)>;

    Server(const ServerSpec &spec, const QString &root, const Timing &timing = Timing(), QObject *parent = nullptr);
    // Kills it at once. Requests still waiting are dropped without their
    // handlers being called: the manager keeps its own list of what it owes.
    ~Server() override;

    // Starting is also what a request does; this is for starting early.
    void start();
    // Sent once `initialize` is answered, in the order asked; starts the
    // server if it isn't running. Returns a ticket for cancel().
    int request(const QString &method, const QJsonValue &params, ResultHandler onResult, ErrorHandler onError);
    // didOpen, didChange…: they wait with the requests, in order.
    void notify(const QString &method, const QJsonValue &params = QJsonValue(QJsonValue::Undefined));
    void cancel(int ticket);
    // Politely, on timers.
    void stop();
    // At once, with everything waiting failed ("the server was stopped").
    // For quitting, when there's no time for politeness. What the failed
    // handlers ask for meanwhile fails too, so a retry can't start it again;
    // once kill() has returned, a request starts it as usual.
    void kill();

    State state() const
    {
        return m_state;
    }
    QString name() const
    {
        return m_spec.name;
    }
    // While loading, what it says it's doing: "indexing: 12/80 (45 %)".
    QString busyWith() const;
    // Why it failed, while Failed: what happened, and the end of its stderr.
    QString failure() const
    {
        return m_failure;
    }
    // What the server said it can do, in its answer to `initialize`.
    QJsonObject capabilities() const
    {
        return m_capabilities;
    }
    qint64 processId() const;
    // Whether this start is of the program that listens, ours (Godot without
    // its editor), rather than a port that was already open.
    bool startedHere() const
    {
        return m_own;
    }
    // Changes whenever the documents the server was shown are lost (it
    // stopped, crashed, or is stopping, or those queued to be shown were
    // dropped): the manager opens them again in the next generation.
    // Anything notified meanwhile is kept for the next start, even while
    // Failed.
    int generation() const
    {
        return m_generation;
    }

Q_SIGNALS:
    void stateChanged(Lsp::Server::State state);
    // Every notification it sends, readiness's included.
    void notification(const QString &method, const QJsonValue &params);
    // It has gone: stopped (by us, or for being idle) or crashed. errorTail:
    // the last lines it wrote to stderr (at most Server::EndedTailLines), for
    // the app's log, since a crash's cause is usually there; empty if it
    // wrote none (Godot, reached by its port, never does).
    void ended(const QString &why, const QString &errorTail);

private:
    struct Queued {
        int ticket = 0; // 0 for a notification
        QString method;
        QJsonValue params;
        ResultHandler onResult;
        ErrorHandler onError;
    };
    struct Work {
        QString title;
        QString message;
        int percentage = -1;
    };

    ServerSpec m_spec;
    QString m_root;
    Timing m_timing;
    State m_state = State::Stopped;
    Connection *m_connection = nullptr;
    QList<Queued> m_queue; // waiting for `initialize`'s answer, or for a new start
    QHash<int, int> m_sent; // ticket -> the connection's request id
    int m_nextTicket = 1;
    int m_generation = 1;
    QJsonObject m_capabilities;
    QString m_failure;
    bool m_startAgain = false; // a request came while stopping
    QString m_stopReason; // what ended() says when this stop is over
    bool m_exitSent = false;
    bool m_killing = false; // inside kill(): requests fail, nothing starts

    // Readiness.
    QElapsedTimer m_startedAt;
    qint64 m_lastChangeMs = 0; // since m_startedAt
    QHash<QString, Work> m_work; // reported as begun and not yet ended, by token
    int m_quiescent = -1; // rust-analyzer's word: -1 unsaid, 0 busy, 1 idle
    QString m_statusMessage;

    // Crashes, and refusals, which aren't counted as crashes.
    QElapsedTimer m_lastCrash;
    bool m_refused = false; // this connection was refused, not crashed
    bool m_opened = false; // this connection opened (Connection forgets as it closes)
    // This connection is to the program started here, which listens
    // (ServerSpec::listens), not to a port that was already open.
    bool m_own = false;

    QTimer *m_readyTimer = nullptr;
    QTimer *m_startTimer = nullptr;
    QTimer *m_idleTimer = nullptr;
    QTimer *m_stopTimer = nullptr;
    QTimer *m_failedTimer = nullptr;

    void setState(State state);
    // own: the program that listens (ServerSpec::listens), not the port.
    void launch(bool own = false);
    void initialize();
    void initialized(const QJsonValue &result);
    void send(const Queued &item);
    void flushQueue();
    QList<Queued> takeQueue(bool serverLost);
    [[nodiscard]] bool failRequests(const QList<Queued> &lost, const QString &why);
    void failLater(const ErrorHandler &onError, const QString &why);
    void touch();
    void idle();
    void stopWith(const QString &why);
    QJsonObject workspaceFolder() const;
    void sendExit();
    void connectionClosed(const QString &why);
    void dropConnection();
    void noted(const QString &method, const QJsonValue &params);
    void checkReady();
    qint64 nowMs() const;
};

}
