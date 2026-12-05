#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>

class QLocalSocket;
class QProcess;
class QTemporaryDir;

// The agent's test window: a second Plasma LLM of its own (the build's
// plasmallm-preview with --agent-tools, offscreen, with the mock agent and a
// throwaway home and project), which the agent reads and drives with the ui_*
// tools to try changes to the app's UI. Never the user's window, never a real
// agent. The window's side is preview/agentinspector.*; this side starts it,
// passes the calls on over a local socket and stops it.
class AgentTestWindow : public QObject
{
    Q_OBJECT

public:
    // The tool's result, and a screenshot when one was asked for.
    using Reply = std::function<void(const QJsonObject &result, const QImage &screenshot, const QString &screenshotSize)>;

    explicit AgentTestWindow(QObject *parent = nullptr);
    ~AgentTestWindow() override;

    // The ui_* tools, for the app's MCP server.
    static QJsonArray toolDefinitions();
    static bool isTool(const QString &name);

    void call(const QString &tool, const QJsonObject &arguments, const Reply &reply);
    bool isRunning() const;

Q_SIGNALS:
    void logLine(const QString &line);

private:
    struct Pending {
        Reply reply;
        QTimer *timer = nullptr;
    };

    void start(const QJsonObject &arguments, const Reply &reply);
    void stop(const Reply &reply, const QString &why = {});
    void forward(const QString &tool, const QJsonObject &arguments, int timeoutMs, const Reply &reply);
    void tryConnect();
    void onConnected();
    void onReadyRead();
    void onOutput();
    void finishAll(const QString &text);
    void cleanUp();
    QString newWarnings();
    QString recentOutput(int lines) const;

    QProcess *m_process = nullptr;
    QLocalSocket *m_socket = nullptr;
    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_socketPath;
    QString m_description; // what was started, for ui_start's answer
    QByteArray m_buffer;
    QByteArray m_outputBuffer;
    QStringList m_output; // the window's last lines of output
    QStringList m_warnings; // QML warnings not yet told to the agent
    QHash<int, Pending> m_pending;
    int m_nextId = 1;
    Reply m_startReply; // ui_start's, while the window starts
    QElapsedTimer m_connecting;
    QTimer m_idle;
};
