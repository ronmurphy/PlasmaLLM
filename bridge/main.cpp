// plasmallm-mcp-bridge: Plasma LLM's tools for an agent that takes MCP
// servers only over stdio, the transport every ACP agent must take (HTTP is
// optional, and some don't take it, e.g. Antigravity's `agy acp`). The agent
// starts this as its stdio MCP server; each JSON-RPC message it reads on
// stdin goes to the app's own MCP server over HTTP (src/mcpserver.cpp, on
// 127.0.0.1), and each answer comes back on stdout, one per line.
//
//     plasmallm-mcp-bridge <url>        PLASMALLM_MCP_TOKEN=<token> in the environment
//
// The token comes in the environment, not the arguments, so other users'
// process lists don't show it. Qt Core and Network only, so it builds
// wherever the app does.

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QUrl>

#include <cstdio>
#include <iostream>
#include <string>

using namespace Qt::StringLiterals;

namespace
{
constexpr int InternalError = -32603;

class Bridge : public QObject
{
public:
    Bridge(const QUrl &url, const QByteArray &token)
        : m_url(url)
        , m_token(token)
    {
        // The app is on this computer: never through a proxy the agent's environment names.
        m_network.setProxy(QNetworkProxy::NoProxy);
        if (!m_out.open(stdout, QIODevice::WriteOnly)) {
            std::fprintf(stderr, "plasmallm-mcp-bridge: can't write to stdout\n");
        }
    }

    // One line from the agent: a message, or (MCP 2025-03-26) a batch of them.
    void received(const QByteArray &line)
    {
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject()) {
            post(doc.object());
        } else if (doc.isArray()) {
            for (const QJsonValue &message : doc.array()) {
                post(message.toObject());
            }
        } else if (!line.trimmed().isEmpty()) {
            std::fprintf(stderr, "plasmallm-mcp-bridge: not JSON: %s\n", line.left(200).constData());
        }
    }

    // The agent closed stdin: quit once the answers still on their way are written.
    void finish()
    {
        m_finishing = true;
        quitIfDone();
    }

private:
    void post(const QJsonObject &message)
    {
        QNetworkRequest request(m_url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json"_ba);
        request.setRawHeader("Accept", "application/json, text/event-stream");
        request.setRawHeader("Authorization", "Bearer " + m_token);
        QNetworkReply *reply = m_network.post(request, QJsonDocument(message).toJson(QJsonDocument::Compact));
        ++m_pending;
        const QJsonValue id = message.value(u"id");
        const bool isRequest = message.contains(u"method") && !id.isUndefined();
        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, id, isRequest] {
            reply->deleteLater();
            --m_pending;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray body = reply->readAll();
            const QJsonDocument answer = QJsonDocument::fromJson(body);
            if (status == 200 && answer.isObject()) {
                write(answer.object());
            } else if (status == 202 || !isRequest) {
                // A notification or a response: nothing comes back.
            } else {
                // The agent would wait for its answer forever: say what went wrong.
                const QString why = reply->error() != QNetworkReply::NoError ? reply->errorString() : u"HTTP %1"_s.arg(status);
                std::fprintf(stderr, "plasmallm-mcp-bridge: %s\n", qPrintable(why));
                write(QJsonObject{
                    {u"jsonrpc"_s, u"2.0"_s},
                    {u"id"_s, id},
                    {u"error"_s, QJsonObject{{u"code"_s, InternalError}, {u"message"_s, QString(u"Plasma LLM's tools didn't answer: "_s + why)}}},
                });
            }
            quitIfDone();
        });
    }

    void quitIfDone()
    {
        if (m_finishing && m_pending == 0) {
            QCoreApplication::quit();
        }
    }

    void write(const QJsonObject &message)
    {
        m_out.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        m_out.flush();
    }

    QUrl m_url;
    QByteArray m_token;
    QNetworkAccessManager m_network;
    QFile m_out;
    int m_pending = 0;
    bool m_finishing = false;
};
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QUrl url(args.value(1));
    const QByteArray token = qgetenv("PLASMALLM_MCP_TOKEN");
    if (args.size() != 2 || !url.isValid() || url.scheme() != u"http"_s || token.isEmpty()) {
        std::fprintf(stderr, "Usage: plasmallm-mcp-bridge <url of Plasma LLM's MCP server>, with PLASMALLM_MCP_TOKEN set.\n"
                             "Plasma LLM starts it for agents that take MCP servers only over stdio.\n");
        return 2;
    }
    Bridge bridge(url, token);

    // Reading stdin blocks, and Windows has no notifier for it: a thread
    // reads the lines and hands each to the bridge. The agent closing stdin
    // ends the bridge, once it has written the answers still to come.
    QThread *reader = QThread::create([&bridge, &app] {
        std::string line;
        while (std::getline(std::cin, line)) {
            const QByteArray bytes = QByteArray::fromStdString(line);
            QMetaObject::invokeMethod(&app, [&bridge, bytes] {
                bridge.received(bytes);
            }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(&app, [&bridge] {
            bridge.finish();
        }, Qt::QueuedConnection);
    });
    reader->start();
    const int code = app.exec();
    // Still blocked reading when the app quits some other way; it ends with the process.
    if (reader->isFinished()) {
        delete reader;
    }
    return code;
}
