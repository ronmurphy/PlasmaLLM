#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcess>

#include <functional>

// Newline-delimited JSON-RPC 2.0 over a child process's stdin/stdout,
// which is the ACP stdio transport. The child gets its own session/process
// group so stopping it also stops anything it spawned (e.g. the Claude CLI).
class JsonRpcPeer : public QObject
{
    Q_OBJECT

public:
    using ResultHandler = std::function<void(const QJsonValue &result)>;
    using ErrorHandler = std::function<void(int code, const QString &message, const QJsonValue &data)>;

    explicit JsonRpcPeer(QObject *parent = nullptr);
    ~JsonRpcPeer() override;

    void start(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &environment);
    // Stops the process. Pending requests are dropped without calling their handlers.
    void stop();
    bool isRunning() const;
    qint64 processId() const;

    qint64 sendRequest(const QString &method, const QJsonObject &params, ResultHandler onResult, ErrorHandler onError = {});
    void sendNotification(const QString &method, const QJsonObject &params);
    void sendResult(const QJsonValue &id, const QJsonValue &result);
    void sendError(const QJsonValue &id, int code, const QString &message);

Q_SIGNALS:
    void started();
    void startFailed(const QString &message);
    // Only for exits we did not ask for.
    void exited(int exitCode, bool crashed);
    void requestReceived(const QJsonValue &id, const QString &method, const QJsonObject &params);
    void notificationReceived(const QString &method, const QJsonObject &params);
    void stderrLine(const QString &line);
    void traffic(bool outgoing, const QString &line);

private:
    void readStdout();
    void readStderr();
    void handleMessage(const QByteArray &line);
    void write(const QJsonObject &message);
    void failPending(const QString &reason);
    void signalProcessGroup(int signal);

    struct Pending {
        QString method;
        ResultHandler onResult;
        ErrorHandler onError;
    };

    QProcess *m_process = nullptr;
    QByteArray m_stdoutBuffer;
    QByteArray m_stderrBuffer;
    qint64 m_nextId = 1;
    QHash<qint64, Pending> m_pending;
    bool m_stopping = false;
};
