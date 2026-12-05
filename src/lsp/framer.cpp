#include "framer.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QList>

using namespace Qt::StringLiterals;

namespace Lsp
{

void Framer::append(const QByteArray &bytes)
{
    if (m_error.isEmpty()) {
        m_buffer.append(bytes);
    }
}

bool Framer::readHeader()
{
    const qsizetype end = m_buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (m_buffer.size() > MaxHeaderBytes) {
            m_error = u"the server sent something that isn't a language-server message"_s;
        }
        return false;
    }
    if (end > MaxHeaderBytes) {
        m_error = u"the server sent a message header that is far too long"_s;
        return false;
    }
    qsizetype length = -1;
    // Header lines are "Name: value". Only Content-Length matters;
    // Content-Type, the one other header LSP has, is always UTF-8 JSON.
    const QList<QByteArray> lines = m_buffer.left(end).split('\n');
    for (const QByteArray &line : lines) {
        const qsizetype colon = line.indexOf(':');
        if (colon < 0) {
            continue;
        }
        if (line.left(colon).trimmed().toLower() != "content-length") {
            continue;
        }
        bool ok = false;
        length = line.mid(colon + 1).trimmed().toLongLong(&ok);
        if (!ok || length < 0) {
            m_error = u"the server sent a message with an unreadable Content-Length"_s;
            return false;
        }
    }
    if (length < 0) {
        m_error = u"the server sent a message without a Content-Length"_s;
        return false;
    }
    if (length > MaxMessageBytes) {
        m_error = u"the server sent a message of %1 MB, too large to read"_s.arg(length / (1024 * 1024));
        return false;
    }
    m_buffer.remove(0, end + 4);
    m_bodyLength = length;
    return true;
}

bool Framer::next(QJsonObject *message)
{
    if (!m_error.isEmpty()) {
        return false;
    }
    if (m_bodyLength < 0 && !readHeader()) {
        return false;
    }
    if (m_buffer.size() < m_bodyLength) {
        return false; // the rest of the body hasn't arrived yet
    }
    const QByteArray body = m_buffer.left(m_bodyLength);
    m_buffer.remove(0, m_bodyLength);
    m_bodyLength = -1;

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        m_error = u"the server sent a message that isn't JSON (%1)"_s.arg(parseError.errorString());
        return false;
    }
    if (!document.isObject()) {
        // JSON-RPC's batches (arrays) aren't part of LSP.
        m_error = u"the server sent a message that isn't a JSON object"_s;
        return false;
    }
    *message = document.object();
    return true;
}

QByteArray Framer::frame(const QJsonObject &message)
{
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    // The length counts bytes of UTF-8, not characters.
    return "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

}
