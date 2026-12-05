#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPointer>

class QTcpServer;
class QTcpSocket;

// A small MCP server, so the agent can use tools the app provides (screenshots
// of the app, its log, ...). It speaks MCP's Streamable HTTP transport with
// plain JSON responses (no SSE), on 127.0.0.1 only. Every request must carry
// `Authorization: Bearer <token>`, a random token made per run; the URL and
// the token reach the agent through ACP's `mcpServers` in session/new and
// session/load, so only the agent this app started knows them.
//
// Tool calls are answered asynchronously: toolCalled() is emitted and the
// owner answers with reply() when the work is done.
class McpServer : public QObject
{
    Q_OBJECT

public:
    explicit McpServer(const QString &name, const QString &title, QObject *parent = nullptr);

    // Starts listening on a free port; does nothing when already listening.
    bool listen();
    QString url() const;
    QString token() const;
    // A token of its own for `client`, made once and dropped with it, so a
    // call made with it is known to be its (the window's tabs share the
    // tablet's server).
    QString tokenFor(QObject *client);
    // Whose token made a call still waiting for its reply: a client given to
    // tokenFor(), or null for token()'s.
    QObject *caller(int callId) const;

    // MCP tool definitions (name, title, description, inputSchema, annotations).
    void setTools(const QJsonArray &tools);
    // Shown to the model as the server's instructions.
    void setInstructions(const QString &instructions);
    const QJsonArray &tools() const
    {
        return m_tools;
    }
    QString instructions() const
    {
        return m_instructions;
    }

    // Answers a toolCalled() call with an MCP CallToolResult.
    void reply(int callId, const QJsonObject &result);
    // Answers it with a JSON-RPC error instead (e.g. one passed on unchanged).
    void replyError(int callId, int code, const QString &message, const QJsonValue &data = QJsonValue::Undefined);
    static QJsonObject textResult(const QString &text, bool isError = false);

Q_SIGNALS:
    // `meta` is the call's `_meta`; Claude Code puts its tool use id there
    // ("claudecode/toolUseId"), which is also the ACP tool call's id.
    void toolCalled(int callId, const QString &tool, const QJsonObject &arguments, const QJsonObject &meta);
    // The agent gave up on that call (MCP's notifications/cancelled); a reply
    // is no longer needed.
    void callCancelled(int callId);
    // A call was answered: with a CallToolResult, or (error) a JSON-RPC
    // error's {code, message}.
    void answered(int callId, const QJsonObject &result, bool error);

private:
    struct PendingCall {
        QPointer<QTcpSocket> socket;
        QJsonValue requestId;
        QPointer<QObject> client;
    };

    void readRequest(QTcpSocket *socket);
    void handleMessage(QTcpSocket *socket, const QJsonObject &message, QObject *client);
    void sendHttp(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &body = {}, const QByteArray &extraHeaders = {});
    void sendResult(QTcpSocket *socket, const QJsonValue &id, const QJsonValue &result);
    void sendError(QTcpSocket *socket, const QJsonValue &id, int code, const QString &message, const QJsonValue &data = QJsonValue::Undefined);
    bool hasTool(const QString &name) const;

    QString m_name;
    QString m_title;
    QTcpServer *m_server = nullptr;
    QString m_token;
    QHash<QByteArray, QPointer<QObject>> m_clientTokens;
    QJsonArray m_tools;
    QString m_instructions;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<int, PendingCall> m_pending;
    int m_nextCallId = 1;
};
