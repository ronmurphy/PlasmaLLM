#include "mcpserver.h"
#include "appstatus.h"

#include <QJsonDocument>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype MaxRequestBytes = 4 * 1024 * 1024;
const QStringList SupportedProtocolVersions{u"2025-11-25"_s, u"2025-06-18"_s, u"2025-03-26"_s, u"2024-11-05"_s};
const QString DefaultProtocolVersion = u"2025-06-18"_s;
constexpr int MethodNotFound = -32601;
constexpr int InvalidParams = -32602;

QByteArray randomToken()
{
    QByteArray random(16, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(random.data()), random.size() / int(sizeof(quint32)));
    return random.toHex();
}
}

McpServer::McpServer(const QString &name, const QString &title, QObject *parent)
    : QObject(parent)
    , m_name(name)
    , m_title(title)
{
    m_token = QString::fromLatin1(randomToken());
}

bool McpServer::listen()
{
    if (m_server && m_server->isListening()) {
        return true;
    }
    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server->nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    readRequest(socket);
                });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    m_buffers.remove(socket);
                    socket->deleteLater();
                });
            }
        });
    }
    return m_server->listen(QHostAddress::LocalHost, 0);
}

QString McpServer::url() const
{
    return m_server && m_server->isListening() ? u"http://127.0.0.1:%1/mcp"_s.arg(m_server->serverPort()) : QString();
}

QString McpServer::token() const
{
    return m_token;
}

QString McpServer::tokenFor(QObject *client)
{
    for (auto it = m_clientTokens.cbegin(); it != m_clientTokens.cend(); ++it) {
        if (it.value() == client) {
            return QString::fromLatin1(it.key());
        }
    }
    const QByteArray token = randomToken();
    m_clientTokens.insert(token, client);
    connect(client, &QObject::destroyed, this, [this, token] {
        m_clientTokens.remove(token);
    });
    return QString::fromLatin1(token);
}

QObject *McpServer::caller(int callId) const
{
    return m_pending.value(callId).client;
}

void McpServer::setTools(const QJsonArray &tools)
{
    m_tools = tools;
}

void McpServer::setInstructions(const QString &instructions)
{
    m_instructions = instructions;
}

bool McpServer::hasTool(const QString &name) const
{
    for (const QJsonValue &tool : m_tools) {
        if (tool.toObject().value(u"name").toString() == name) {
            return true;
        }
    }
    return false;
}

QJsonObject McpServer::textResult(const QString &text, bool isError)
{
    QJsonObject result{{u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}}};
    if (isError) {
        result.insert(u"isError"_s, true);
    }
    return result;
}

void McpServer::reply(int callId, const QJsonObject &result)
{
    const PendingCall call = m_pending.take(callId);
    if (call.socket) {
        sendResult(call.socket, call.requestId, result);
    }
    Q_EMIT answered(callId, result, false);
}

void McpServer::replyError(int callId, int code, const QString &message, const QJsonValue &data)
{
    const PendingCall call = m_pending.take(callId);
    if (call.socket) {
        sendError(call.socket, call.requestId, code, message, data);
    }
    Q_EMIT answered(callId, QJsonObject{{u"code"_s, code}, {u"message"_s, message}}, true);
}

// One request per connection (answered with `Connection: close`), which is
// all the agent's HTTP client needs.
void McpServer::readRequest(QTcpSocket *socket)
{
    QByteArray &buffer = m_buffers[socket];
    buffer += socket->readAll();
    if (buffer.size() > MaxRequestBytes) {
        sendHttp(socket, 413, "Payload Too Large");
        return;
    }
    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        return; // headers incomplete
    }
    const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
    const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
    if (requestLine.size() < 3) {
        sendHttp(socket, 400, "Bad Request");
        return;
    }
    QHash<QByteArray, QByteArray> headers;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon > 0) {
            headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
    }
    if (headers.value("transfer-encoding").toLower().contains("chunked")) {
        sendHttp(socket, 411, "Length Required");
        return;
    }
    const qsizetype length = headers.value("content-length", "0").toLongLong();
    if (length < 0 || buffer.size() < headerEnd + 4 + length) {
        return; // body incomplete
    }
    const QByteArray body = buffer.mid(headerEnd + 4, length);
    m_buffers.remove(socket);
    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);

    const QByteArray method = requestLine.at(0);
    const QByteArray path = requestLine.at(1).split('?').value(0);
    if (path != "/mcp") {
        sendHttp(socket, 404, "Not Found");
        return;
    }
    // Browsers send Origin; the agent's client doesn't. Refuse web pages
    // (DNS rebinding), even though they'd also need the token.
    if (headers.contains("origin")) {
        sendHttp(socket, 403, "Forbidden");
        return;
    }
    const QByteArray authorization = headers.value("authorization");
    QObject *client = nullptr;
    if (authorization != "Bearer " + m_token.toLatin1()) {
        const auto it = authorization.startsWith("Bearer ") ? m_clientTokens.constFind(authorization.mid(7)) : m_clientTokens.cend();
        if (it == m_clientTokens.cend() || !it.value()) {
            sendHttp(socket, 401, "Unauthorized");
            return;
        }
        client = it.value();
    }
    if (method != "POST") {
        // No server-initiated stream (GET) and no sessions to end (DELETE).
        sendHttp(socket, 405, "Method Not Allowed", {}, "Allow: POST\r\n");
        return;
    }
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        sendHttp(socket, 400, "Bad Request");
        return;
    }
    const QJsonObject message = doc.object();
    if (!message.contains(u"method") || !message.contains(u"id")) {
        sendHttp(socket, 202, "Accepted"); // a notification or a response
        if (message.value(u"method").toString() == u"notifications/cancelled"_s) {
            const QJsonValue requestId = message.value(u"params").toObject().value(u"requestId");
            for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
                if (it->requestId == requestId) {
                    const int callId = it.key();
                    m_pending.erase(it);
                    Q_EMIT callCancelled(callId);
                    break;
                }
            }
        }
        return;
    }
    handleMessage(socket, message, client);
}

void McpServer::handleMessage(QTcpSocket *socket, const QJsonObject &message, QObject *client)
{
    const QJsonValue id = message.value(u"id");
    const QString method = message.value(u"method").toString();
    const QJsonObject params = message.value(u"params").toObject();

    if (method == u"initialize"_s) {
        const QString requested = params.value(u"protocolVersion").toString();
        QJsonObject result{
            {u"protocolVersion"_s, SupportedProtocolVersions.contains(requested) ? requested : DefaultProtocolVersion},
            {u"capabilities"_s, QJsonObject{{u"tools"_s, QJsonObject{{u"listChanged"_s, false}}}}},
            {u"serverInfo"_s, QJsonObject{{u"name"_s, m_name}, {u"title"_s, m_title}, {u"version"_s, AppStatus::version()}}},
        };
        if (!m_instructions.isEmpty()) {
            result.insert(u"instructions"_s, m_instructions);
        }
        sendResult(socket, id, result);
    } else if (method == u"ping"_s) {
        sendResult(socket, id, QJsonObject());
    } else if (method == u"tools/list"_s) {
        sendResult(socket, id, QJsonObject{{u"tools"_s, m_tools}});
    } else if (method == u"tools/call"_s) {
        const QString name = params.value(u"name").toString();
        if (!hasTool(name)) {
            sendError(socket, id, InvalidParams, u"Unknown tool: %1"_s.arg(name));
            return;
        }
        const int callId = m_nextCallId++;
        m_pending.insert(callId, PendingCall{socket, id, client});
        Q_EMIT toolCalled(callId, name, params.value(u"arguments").toObject(), params.value(u"_meta").toObject());
    } else {
        sendError(socket, id, MethodNotFound, u"Method not found: %1"_s.arg(method));
    }
}

void McpServer::sendResult(QTcpSocket *socket, const QJsonValue &id, const QJsonValue &result)
{
    const QJsonObject response{{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, id}, {u"result"_s, result}};
    sendHttp(socket, 200, "OK", QJsonDocument(response).toJson(QJsonDocument::Compact));
}

void McpServer::sendError(QTcpSocket *socket, const QJsonValue &id, int code, const QString &message, const QJsonValue &data)
{
    QJsonObject error{{u"code"_s, code}, {u"message"_s, message}};
    if (!data.isUndefined()) {
        error.insert(u"data"_s, data);
    }
    const QJsonObject response{
        {u"jsonrpc"_s, u"2.0"_s},
        {u"id"_s, id},
        {u"error"_s, error},
    };
    sendHttp(socket, 200, "OK", QJsonDocument(response).toJson(QJsonDocument::Compact));
}

void McpServer::sendHttp(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &body, const QByteArray &extraHeaders)
{
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
    if (!body.isEmpty()) {
        response += "Content-Type: application/json\r\n";
    }
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += extraHeaders;
    response += "Connection: close\r\n\r\n";
    response += body;
    socket->write(response);
    socket->disconnectFromHost(); // after the data is written
}
