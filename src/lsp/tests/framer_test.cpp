// The framing alone: bytes in, messages out, whatever way the bytes arrive.

#include "check.h"
#include "framer.h"

#include <QJsonArray>
#include <QJsonDocument>

using namespace Qt::StringLiterals;
using Lsp::Framer;

static QJsonObject sample()
{
    // Not ASCII, so Content-Length (bytes) and the text's length differ.
    return QJsonObject{{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 7}, {u"result"_s, u"Grüße – ✓"_s}};
}

static QList<QJsonObject> readAll(Framer &framer)
{
    QList<QJsonObject> messages;
    QJsonObject message;
    while (framer.next(&message)) {
        messages.append(message);
    }
    return messages;
}

TEST(a_whole_message_is_read)
{
    Framer framer;
    framer.append(Framer::frame(sample()));
    QJsonObject message;
    CHECK(framer.next(&message));
    CHECK_EQ(message, sample());
    CHECK(!framer.next(&message));
    CHECK(framer.error().isEmpty());
}

TEST(a_message_split_anywhere_is_read_whole)
{
    // Every place a read can end: in the header, in the blank line, in the
    // body, even inside a character's UTF-8 bytes.
    const QByteArray bytes = Framer::frame(sample());
    for (qsizetype split = 1; split < bytes.size(); ++split) {
        Framer framer;
        QJsonObject message;
        framer.append(bytes.left(split));
        CHECK(!framer.next(&message));
        framer.append(bytes.mid(split));
        CHECK(framer.next(&message));
        CHECK_EQ(message, sample());
        CHECK(framer.error().isEmpty());
    }
}

TEST(several_messages_in_one_read_are_all_read_in_order)
{
    Framer framer;
    QByteArray bytes;
    for (int n = 0; n < 3; ++n) {
        bytes += Framer::frame(QJsonObject{{u"method"_s, u"tick"_s}, {u"params"_s, n}});
    }
    // And half of a fourth, which waits for the rest.
    const QByteArray fourth = Framer::frame(sample());
    framer.append(bytes + fourth.left(10));
    const QList<QJsonObject> messages = readAll(framer);
    CHECK_EQ(messages.size(), 3);
    for (int n = 0; n < messages.size(); ++n) {
        CHECK_EQ(messages.at(n).value(u"params").toInt(), n);
    }
    framer.append(fourth.mid(10));
    CHECK_EQ(readAll(framer), QList<QJsonObject>{sample()});
}

TEST(content_length_counts_bytes_not_characters)
{
    const QByteArray body = QJsonDocument(sample()).toJson(QJsonDocument::Compact);
    CHECK(body.size() != QString::fromUtf8(body).size());
    Framer framer;
    framer.append("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    CHECK_EQ(readAll(framer), QList<QJsonObject>{sample()});
}

TEST(header_names_in_any_case_and_other_headers)
{
    Framer framer;
    framer.append("content-length: 2\r\nContent-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n{}");
    framer.append("Content-Type: application/vscode-jsonrpc\r\nCONTENT-LENGTH:   2  \r\n\r\n{}");
    CHECK_EQ(readAll(framer).size(), 2);
    CHECK(framer.error().isEmpty());
}

TEST(a_header_without_content_length_breaks_the_stream)
{
    Framer framer;
    framer.append("Content-Type: application/vscode-jsonrpc\r\n\r\n{}");
    QJsonObject message;
    CHECK(!framer.next(&message));
    CHECK(framer.error().contains(u"Content-Length"_s));
}

TEST(a_body_that_isnt_json_breaks_the_stream_for_good)
{
    Framer framer;
    framer.append("Content-Length: 9\r\n\r\nnot json!");
    QJsonObject message;
    CHECK(!framer.next(&message));
    CHECK(framer.error().contains(u"isn't JSON"_s));
    // Nothing after it is read: there's no telling where it would start.
    framer.append(Framer::frame(sample()));
    CHECK(!framer.next(&message));
}

TEST(json_that_isnt_an_object_breaks_the_stream)
{
    Framer framer;
    framer.append("Content-Length: 2\r\n\r\n[]");
    QJsonObject message;
    CHECK(!framer.next(&message));
    CHECK(framer.error().contains(u"isn't a JSON object"_s));
}

TEST(output_with_no_header_at_all_breaks_the_stream)
{
    // A server printing its log to stdout instead of stderr.
    Framer framer;
    QJsonObject message;
    for (int n = 0; n < 1000 && framer.error().isEmpty(); ++n) {
        framer.append("a log line, not a message\n");
        CHECK(!framer.next(&message));
    }
    CHECK(framer.error().contains(u"isn't a language-server message"_s));
}

TEST(a_message_too_large_to_read_breaks_the_stream)
{
    Framer framer;
    framer.append("Content-Length: 1000000000\r\n\r\n{");
    QJsonObject message;
    CHECK(!framer.next(&message));
    CHECK(framer.error().contains(u"too large"_s));
}

TEST(frame_writes_compact_json_after_its_byte_length)
{
    const QByteArray bytes = Framer::frame(QJsonObject{{u"a"_s, u"é"_s}});
    CHECK_EQ(bytes, QByteArray("Content-Length: 10\r\n\r\n{\"a\":\"\xc3\xa9\"}"));
}
