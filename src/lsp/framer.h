// The Language Server Protocol's framing: each message is a few header lines
// ("Content-Length: 123"), a blank line, then that many bytes of JSON.
//
// ACP's JsonRpcPeer sends one JSON message per line instead, which is why
// this is separate. The Framer only turns bytes into messages and back, with
// no process or socket, so its tests need neither.

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace Lsp
{

class Framer
{
public:
    // Larger messages are taken for a broken stream rather than read: a
    // server's answers are kilobytes, and our own largest message is a file
    // of at most 8 MiB, sent the other way.
    static constexpr qsizetype MaxMessageBytes = 64 * 1024 * 1024;
    // A header longer than this means the stream isn't LSP at all (a server
    // printing its log to stdout, say).
    static constexpr qsizetype MaxHeaderBytes = 8 * 1024;

    // Takes bytes as they arrive: a part of a message, or several at once.
    void append(const QByteArray &bytes);

    // The next whole message, if one has arrived. Returns false when none
    // has yet, or when the stream is broken (then error() says why, and no
    // more messages come: there's no way to find the next one).
    bool next(QJsonObject *message);

    QString error() const
    {
        return m_error;
    }

    // A message as it goes out: the header and the JSON, compact.
    static QByteArray frame(const QJsonObject &message);

private:
    QByteArray m_buffer;
    // The body's length once its header has been read, else -1.
    qsizetype m_bodyLength = -1;
    QString m_error;

    bool readHeader();
};

}
