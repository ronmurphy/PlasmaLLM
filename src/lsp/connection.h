// A connection to one language server: JSON-RPC over the server's stdin and
// stdout (clangd, rust-analyzer, qmlls), or over TCP (Godot's editor, which
// serves on a port while it's open, or a Godot we start, which serves on a
// port of its own).
//
// It sends requests and notifications, matches each answer to its request
// by id, and answers the requests a server sends us. A server left waiting
// for an answer can stall, so every one is answered (see answerServer() for
// the list). It knows nothing of what the messages mean: starting the
// server properly, readiness and stopping it politely belong to the code
// above it (docs/lsp-tools.md).

#pragma once

#include "framer.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcessEnvironment>

#include <functional>

class QProcess;
class QTcpSocket;

namespace Lsp
{

class Connection : public QObject
{
    Q_OBJECT

public:
    // Our own error code, for a request that can't be answered because the
    // connection closed (JSON-RPC leaves -32000 to -32099 to implementations).
    static constexpr int ConnectionClosed = -32099;

    using ResultHandler = std::function<void(const QJsonValue &result)>;
    using ErrorHandler = std::function<void(int code, const QString &message)>;

    explicit Connection(QObject *parent = nullptr);
    // Kills the server if it's still running. Handlers still waiting are
    // dropped without being called: call close() first to have them told.
    ~Connection() override;

    // Start a server program and talk to it over its stdin and stdout. On
    // Unix it gets a session of its own, so close() also stops whatever it
    // started (rust-analyzer runs cargo, for one).
    void startProcess(const QString &program,
                      const QStringList &arguments,
                      const QString &workingDirectory,
                      const QProcessEnvironment &environment = QProcessEnvironment::systemEnvironment());
    // Connect to a server already listening on a port.
    void connectToPort(const QString &host, quint16 port);
    // Start a server program that listens on `port` of 127.0.0.1 (Godot
    // without its editor), then connect to it once it does: tried every
    // fifth of a second for at most `waitMs`, while it reads the project.
    // Its stdout and stderr both go to errorTail(). A session of its own
    // and the end of it, as startProcess(); its connection closing stops
    // it, and its stopping closes the connection.
    void startListening(const QString &program,
                        const QStringList &arguments,
                        const QString &workingDirectory,
                        const QProcessEnvironment &environment,
                        quint16 port,
                        int waitMs);
    // Asks a program started here to stop (SIGTERM, not its session):
    // Godot saves its editor's state then. The connection closes once it
    // has; close() still kills it at once.
    void terminate();

    // Messages may be sent before the server has started or the connection
    // is made: they wait and go out in order once it's open.
    // Returns the request's id, for cancel().
    int request(const QString &method, const QJsonValue &params, ResultHandler onResult, ErrorHandler onError);
    // params may be QJsonValue::Undefined, for messages that have none.
    void notify(const QString &method, const QJsonValue &params = QJsonValue(QJsonValue::Undefined));
    // Tells the server we no longer want the answer ($/cancelRequest), and
    // forgets the request: neither of its handlers is called.
    void cancel(int id);

    // The name its messages use ("clangd crashed"), in place of the
    // program's path or the host and port.
    void setName(const QString &name);

    // What workspace/configuration answers, by section ("rust-analyzer").
    // A section not given is answered with null: "no setting, use your own".
    void setSettings(const QJsonObject &bySection);
    // What workspace/workspaceFolders answers.
    void setWorkspaceFolders(const QJsonArray &folders);

    // At once: kills the server (its whole session on Unix) or drops the
    // socket. Every request still waiting gets its error handler called
    // with ConnectionClosed, and closed() is emitted, if it wasn't already.
    void close(const QString &why = QString());

    bool isOpen() const
    {
        return m_open;
    }
    bool isClosed() const
    {
        return m_closed;
    }
    // The server's process id (0 for a port, or before it has started).
    qint64 processId() const;
    // The end of what the server wrote to stderr: its log, which explains a
    // crash better than an exit code does.
    QString errorTail() const;

Q_SIGNALS:
    void opened();
    // A notification from the server: $/progress, window/logMessage,
    // textDocument/publishDiagnostics, Godot's gdscript_client/changeWorkspace…
    void notification(const QString &method, const QJsonValue &params);
    // Emitted once, whatever the reason: the server stopped or crashed, the
    // socket closed, the program couldn't start, the stream broke, or
    // close() was called.
    void closed(const QString &why);

private:
    struct Pending {
        ResultHandler onResult;
        ErrorHandler onError;
    };

    QProcess *m_process = nullptr;
    QTcpSocket *m_socket = nullptr;
    // startListening(): the socket trying the port, until it connects.
    QTcpSocket *m_trying = nullptr;
    quint16 m_listenPort = 0;
    int m_listenWaitMs = 0;
    qint64 m_listenStartedMs = 0;
    qint64 m_pid = 0;
    QString m_program; // the program, or host:port
    QString m_name; // for messages, when given
    Framer m_framer;
    QByteArray m_outbox; // messages written before the connection opened
    QHash<int, Pending> m_pending;
    int m_nextId = 1;
    QJsonObject m_settings;
    QJsonArray m_workspaceFolders;
    QByteArray m_stderrTail;
    bool m_open = false;
    bool m_closed = false;

    void send(const QJsonObject &message);
    void write(const QByteArray &bytes);
    void received(const QByteArray &bytes);
    void handle(const QJsonObject &message);
    void answerServer(const QJsonObject &message);
    void becameOpen();
    void finish(const QString &why);
    void stopProcess();
    QProcess *newProcess(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &environment);
    void keepTail(const QByteArray &bytes);
    void watchSocket(QTcpSocket *socket);
    void tryPort();
    QString label() const;
};

}
